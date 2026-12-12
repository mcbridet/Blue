/*
 * OpenGLUtility's NURBS renderers: curves and surfaces drawn as gl calls
 * (lines and quad strips, with the normals, colours and texture
 * coordinates their data gives, and normals worked out where it doesn't), a
 * surface's trim curves cutting out what isn't to be drawn. SGI's own
 * (libnurbs, C++ and some forty thousand lines) isn't ported, so what is
 * drawn is the same curves and surfaces but not the same polygons: each
 * span between knots is sampled by the renderer's sampling method (the
 * bounds on the control points' pixels' lengths and second differences that
 * SGI's work out from each piece's Bezier form, taken from the B-spline's own
 * control points of the span), the samples of neighbouring spans agree
 * where they meet, and the cells of the grid a trim curve cuts are
 * tessellated by libtess (glutess.c) to the part inside the trims.
 *
 * What a renderer is given (gluNurbsCurve, gluNurbsSurface, gluPwlCurve) is
 * copied into its session as it comes, and drawn at gluEndCurve or
 * gluEndSurface. Mistakes (gluEndCurve without a gluBeginCurve, knots that
 * decrease, and so on) are errors given to the error callback, with SGI's
 * numbers (GLU_NURBS_ERROR1 on), and what they spoil isn't drawn.
 */
#include "glu_int.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "be.h"

/* GLU's numbers (glu.h), and OpenGL's maps' */
enum { GLU_ERROR = 100103 };
enum { GLU_FILL = 100012 };
enum { GLU_MAP1_TRIM_2 = 100210, GLU_MAP1_TRIM_3 };
enum { GLU_PATH_LENGTH = 100215, GLU_PARAMETRIC_ERROR, GLU_DOMAIN_DISTANCE };
enum { GLU_OUTLINE_POLYGON = 100240, GLU_OUTLINE_PATCH };
enum { GLU_NURBS_ERROR1 = 100251 };
enum { GLU_AUTO_LOAD_MATRIX = 100200, GLU_CULLING, GLU_PARAMETRIC_TOLERANCE, GLU_SAMPLING_TOLERANCE,
       GLU_DISPLAY_MODE, GLU_SAMPLING_METHOD, GLU_U_STEP, GLU_V_STEP };
enum { GLU_TESS_WINDING_ABS_GEQ_TWO = 100134 };
enum { GL_MAP1_COLOR_4_ = 0x0D90, GL_MAP2_COLOR_4_ = 0x0DB0 };
enum { K_COLOR, K_INDEX, K_NORMAL, K_TEX1, K_TEX2, K_TEX3, K_TEX4, K_VERTEX3, K_VERTEX4, KINDS };

/* SGI's error numbers (gluErrorString's strings, from GLU_NURBS_ERROR1 on) */
enum { E_ORDER = 1, E_FEW_KNOTS, E_EMPTY_RANGE, E_DECREASING, E_MULTIPLICITY, E_END_CURVE, E_BEGIN_CURVE,
       E_GEOMETRY, E_PWL, E_DOMAIN1, E_DOMAIN2, E_END_TRIM_FIRST, E_BEGIN_SURFACE, E_TRIM_TYPE, E_BEGIN_SURFACE_TRIM,
       E_END_TRIM, E_BEGIN_TRIM, E_TRIM_CURVE, E_BEGIN_TRIM_PWL, E_PWL_TWICE, E_PWL_MIXED, E_TRIM_DATA,
       E_CURVE_TWICE, E_CURVE_MIXED, E_SURFACE_TWICE, E_PROPERTY, E_END_SURFACE, E_MISORIENTED, E_INTERSECTING,
       E_UNUSED, E_UNCONNECTED, E_KNOT, E_VERTEX_COUNT, E_STRIDE, E_TYPE, E_NULL, E_DUPLICATE };

#define MAX_ORDER 24
#define MAX_SEGMENTS 128                /* a span's samples, in each direction */
#define MAX_DATA (1u << 24)             /* floats in a surface's control points */

/* One kind of data of a curve or surface (or a trim curve): its knots and control points, copied */
struct spline {
	uint32_t type;
	unsigned dim;                   /* a control point's floats */
	int order[2], count[2], knots[2];       /* in s (u) and t (v): a curve's t has order 1, a point, no knots */
	double *knot[2];
	float *point;                   /* count[0] x count[1]: (i, j) at (i * count[1] + j) * dim */
};

/* A trim curve: a piecewise linear one (its (u, v) points) or a NURBS one, a piece of a loop */
struct piece {
	bool pwl;
	size_t points;
	double *point;
	struct spline curve;
};

struct loop {
	struct piece *piece;
	unsigned pieces, capacity;
};

enum { MODE_NONE, MODE_CURVE, MODE_SURFACE };

struct nurbs {
	int mode;
	bool valid, in_trim;
	struct spline *spline;                  /* this curve's or surface's */
	unsigned splines, spline_capacity;
	struct loop *loop;                      /* this surface's trims */
	unsigned loops, loop_capacity;
	bool loaded;                            /* gluLoadSamplingMatrices'  */
	double model[16], projection[16];
	int32_t view[4];
};

/* ---- the data ----------------------------------------------------------------------------- */

static void spline_clear(struct spline *sp)
{
	free(sp->knot[0]);
	free(sp->knot[1]);
	free(sp->point);
	memset(sp, 0, sizeof *sp);
}

static void loops_clear(struct nurbs *n)
{
	for (unsigned k = 0; k < n->loops; k++) {
		for (unsigned j = 0; j < n->loop[k].pieces; j++) {
			free(n->loop[k].piece[j].point);
			spline_clear(&n->loop[k].piece[j].curve);
		}
		free(n->loop[k].piece);
	}
	free(n->loop);
	n->loop = NULL;
	n->loops = n->loop_capacity = 0;
	n->in_trim = false;
}

/* What a curve or surface has been given, discarded */
static void clear(struct nurbs *n)
{
	for (unsigned k = 0; k < n->splines; k++)
		spline_clear(&n->spline[k]);
	free(n->spline);
	n->spline = NULL;
	n->splines = n->spline_capacity = 0;
	loops_clear(n);
	n->mode = MODE_NONE;
	n->valid = true;
}

bool glu_nurbs_new(struct glu_session *s)
{
	struct nurbs *n = calloc(1, sizeof *n);
	if (!n)
		return false;
	n->valid = true;
	s->priv = n;
	return true;
}

void glu_nurbs_free(struct glu_session *s)
{
	struct nurbs *n = s->priv;
	if (n) {
		clear(n);
		free(n);
	}
	s->priv = NULL;
}

static void report(struct opengl *o, struct glu_session *s, unsigned number)
{
	glu_error_event(s, glu_word(o, s->at, N_ERROR), GLU_NURBS_ERROR1 + number - 1);
}

/* A map type's kind (K_COLOR...), and the floats a control point of it has; false if it isn't one of the curves' (dims 1) or surfaces' (2) */
static bool map_kind(uint32_t type, unsigned dims, unsigned *kind, unsigned *dim)
{
	static const unsigned floats[KINDS] = { 4, 1, 3, 1, 2, 3, 4, 3, 4 };
	uint32_t base = dims == 1 ? GL_MAP1_COLOR_4_ : GL_MAP2_COLOR_4_;
	if (type < base || type >= base + KINDS)
		return false;
	*kind = type - base;
	*dim = floats[*kind];
	return true;
}

/* A knot sequence's error, SGI's checks in its order (0: none) */
static unsigned knots_error(int order, int count, const double *knot)
{
	if (order < 1 || order > MAX_ORDER)
		return E_ORDER;
	if (count < 2 * order)
		return E_FEW_KNOTS;
	if (knot[order - 1] == knot[count - order])
		return E_EMPTY_RANGE;
	for (int k = 1; k < count; k++)
		if (knot[k] < knot[k - 1])
			return E_DECREASING;
	for (int k = 0, run = 1; k < count - 1; k++) {
		run = knot[k + 1] == knot[k] ? run + 1 : 1;
		if (run > order)
			return E_MULTIPLICITY;
	}
	return 0;
}

static double *knots_in(struct opengl *o, uint32_t at, int count)
{
	const uint8_t *p = count > 0 && count <= (1 << 20) ? opengl_in(o, at, 4 * (size_t)count) : NULL;
	double *k = p ? malloc((size_t)count * sizeof *k) : NULL;
	for (int i = 0; k && i < count; i++) {
		uint32_t w = be32(p + 4 * i);
		float f;
		memcpy(&f, &w, 4);
		k[i] = f;
	}
	return k;
}

/*
 * The data of a curve (dims 1) or surface (2) copied into sp: its knots (their counts and where they are, in s and
 * in t), orders and control points (at `points`, strides in floats); the number of SGI's error if it's no good (0
 * if it's good, -1 if it can't be read or there's no room)
 */
static int spline_in(struct opengl *o, struct spline *sp, unsigned dims, uint32_t type, unsigned dim,
		     const int order[2], const int knots[2], const uint32_t knot_at[2], uint32_t points,
		     const int stride[2])
{
	memset(sp, 0, sizeof *sp);
	sp->type = type;
	sp->dim = dim;
	for (unsigned d = 0; d < dims; d++) {
		if (knots[d] < 0)
			return E_VERTEX_COUNT;
		if (order[d] < 1 || order[d] > MAX_ORDER)
			return E_ORDER;
		if (knots[d] < 2 * order[d])
			return E_FEW_KNOTS;
		sp->knot[d] = knots_in(o, knot_at[d], knots[d]);
		if (!sp->knot[d]) {
			spline_clear(sp);
			return -1;
		}
		sp->order[d] = order[d];
		sp->knots[d] = knots[d];
		sp->count[d] = knots[d] - order[d];
		unsigned e = knots_error(order[d], knots[d], sp->knot[d]);
		if (e) {
			spline_clear(sp);
			return (int)e;
		}
	}
	if (dims == 1) {
		sp->order[1] = 1;
		sp->count[1] = 1;
	}
	if (stride[0] < 0 || (dims == 2 && stride[1] < 0)) {
		spline_clear(sp);
		return E_STRIDE;
	}
	if (!points) {
		spline_clear(sp);
		return E_NULL;
	}
	size_t ns = (size_t)sp->count[0], nt = (size_t)sp->count[1];
	size_t extent = (ns - 1) * (size_t)stride[0] + (nt - 1) * (size_t)(dims == 2 ? stride[1] : 0) + dim;
	const uint8_t *p = ns * nt * dim <= MAX_DATA && extent <= MAX_DATA ? opengl_in(o, points, 4 * extent) : NULL;
	sp->point = p ? malloc(ns * nt * dim * sizeof(float)) : NULL;
	if (!sp->point) {
		spline_clear(sp);
		return -1;
	}
	for (size_t i = 0; i < ns; i++)
		for (size_t j = 0; j < nt; j++)
			for (unsigned c = 0; c < dim; c++) {
				uint32_t w = be32(p + 4 * (i * (size_t)stride[0] + j * (size_t)(dims == 2 ? stride[1] : 0) + c));
				memcpy(&sp->point[(i * nt + j) * dim + c], &w, 4);
			}
	return 0;
}

static struct spline *spline_add(struct nurbs *n)
{
	if (n->splines == n->spline_capacity) {
		unsigned c = n->spline_capacity ? n->spline_capacity * 2 : 4;
		struct spline *s = realloc(n->spline, c * sizeof *s);
		if (!s)
			return NULL;
		n->spline = s;
		n->spline_capacity = c;
	}
	return &n->spline[n->splines++];
}

/* ---- evaluating splines -------------------------------------------------------------------- */

/* The span of a knot sequence (count control points, an order) that u falls in: the last one that isn't empty, if it's at the end */
static int find_span(const double *knot, int count, int order, double u)
{
	int p = order - 1, lo = p, hi = count;
	if (u >= knot[count]) {
		lo = count - 1;
		while (lo > p && knot[lo] >= knot[lo + 1])
			lo--;
		return lo;
	}
	if (u <= knot[p]) {
		while (lo < count - 1 && knot[lo + 1] <= knot[lo])
			lo++;
		return lo;
	}
	while (hi - lo > 1) {
		int mid = (lo + hi) / 2;
		if (u >= knot[mid])
			lo = mid;
		else
			hi = mid;
	}
	return lo;
}

/* The p + 1 basis functions of degree p that aren't 0 in span i at u (The NURBS Book's A2.2) */
static void basis(const double *knot, int i, int p, double u, double *n)
{
	double left[MAX_ORDER + 1], right[MAX_ORDER + 1];
	n[0] = 1;
	for (int j = 1; j <= p; j++) {
		double saved = 0;
		left[j] = u - knot[i + 1 - j];
		right[j] = knot[i + j] - u;
		for (int r = 0; r < j; r++) {
			double t = n[r] / (right[r + 1] + left[j - r]);
			n[r] = saved + right[r + 1] * t;
			saved = left[j - r] * t;
		}
		n[j] = saved;
	}
}

/* ... and their derivatives */
static void basis_derivatives(const double *knot, int i, int p, double u, double *n, double *d)
{
	basis(knot, i, p, u, n);
	if (p == 0) {
		d[0] = 0;
		return;
	}
	double m[MAX_ORDER + 1];
	basis(knot, i, p - 1, u, m);
	for (int k = 0; k <= p; k++) {
		double v = 0;
		if (k >= 1 && knot[i + k] > knot[i - p + k])
			v += m[k - 1] / (knot[i + k] - knot[i - p + k]);
		if (k <= p - 1 && knot[i + k + 1] > knot[i - p + k + 1])
			v -= m[k] / (knot[i + k + 1] - knot[i - p + k + 1]);
		d[k] = p * v;
	}
}

/* A spline's point at (u, v) in spans (iu, iv) of its knots, and (if du isn't NULL) its derivatives, a control point's floats each */
static void spline_eval(const struct spline *sp, int iu, int iv, double u, double v, double *out, double *du,
			double *dv)
{
	int p = sp->order[0] - 1, q = sp->order[1] - 1;
	double nu[MAX_ORDER + 1], nv[MAX_ORDER + 1], dnu[MAX_ORDER + 1], dnv[MAX_ORDER + 1];
	if (du) {
		basis_derivatives(sp->knot[0], iu, p, u, nu, dnu);
		if (q > 0)
			basis_derivatives(sp->knot[1], iv, q, v, nv, dnv);
	} else {
		basis(sp->knot[0], iu, p, u, nu);
		if (q > 0)
			basis(sp->knot[1], iv, q, v, nv);
	}
	if (q == 0) {
		nv[0] = 1;
		dnv[0] = 0;
		iv = 0;
	}
	for (unsigned c = 0; c < sp->dim; c++) {
		out[c] = 0;
		if (du)
			du[c] = dv[c] = 0;
	}
	for (int a = 0; a <= p; a++)
		for (int b = 0; b <= q; b++) {
			const float *pt = &sp->point[((size_t)(iu - p + a) * (size_t)sp->count[1] + (size_t)(iv - q + b)) *
						     sp->dim];
			for (unsigned c = 0; c < sp->dim; c++) {
				out[c] += nu[a] * nv[b] * pt[c];
				if (du) {
					du[c] += dnu[a] * nv[b] * pt[c];
					dv[c] += nu[a] * dnv[b] * pt[c];
				}
			}
		}
}

/* A rational point's position, and the derivatives of it (if du isn't NULL) */
static void position(const struct spline *sp, int iu, int iv, double u, double v, double xyz[3], double dxyz_u[3],
		     double dxyz_v[3])
{
	double p[4], du[4], dv[4];
	spline_eval(sp, iu, iv, u, v, p, dxyz_u ? du : NULL, dv);
	if (sp->dim == 4 && p[3] != 0) {
		double w = p[3];
		for (int c = 0; c < 3; c++) {
			xyz[c] = p[c] / w;
			if (dxyz_u) {
				dxyz_u[c] = (du[c] * w - p[c] * du[3]) / (w * w);
				dxyz_v[c] = (dv[c] * w - p[c] * dv[3]) / (w * w);
			}
		}
		return;
	}
	for (int c = 0; c < 3; c++) {
		xyz[c] = p[c];
		if (dxyz_u) {
			dxyz_u[c] = du[c];
			dxyz_v[c] = dv[c];
		}
	}
}

/* ---- the sampling's view ------------------------------------------------------------------- */

struct sampling {
	double mvp[16];
	int32_t view[4];
	bool path, parametric;                  /* by pixels' lengths, by pixels' deviations (else by steps in the domain) */
	double path_tolerance, parametric_tolerance, steps[2];
	int display;
};

static float float_of(uint32_t w)
{
	float f;
	memcpy(&f, &w, 4);
	return f;
}

static void sampling_of(struct opengl *o, const struct opengl_context *x, const struct nurbs *n, uint32_t at,
			struct sampling *s)
{
	double model[16], projection[16];
	bool automatic = float_of(glu_word(o, at, N_PROPERTY + 4 * (GLU_AUTO_LOAD_MATRIX - GLU_AUTO_LOAD_MATRIX))) != 0;
	if (n->loaded && !automatic) {
		memcpy(model, n->model, sizeof model);
		memcpy(projection, n->projection, sizeof projection);
		memcpy(s->view, n->view, sizeof s->view);
	} else {
		const struct gl_state *st = &x->st;
		for (int k = 0; k < 16; k++) {
			model[k] = st->modelview.m[st->modelview.depth - 1][k];
			projection[k] = st->projection.m[st->projection.depth - 1][k];
		}
		memcpy(s->view, st->viewport, sizeof s->view);
	}
	for (int c = 0; c < 4; c++)
		for (int r = 0; r < 4; r++) {
			double v = 0;
			for (int k = 0; k < 4; k++)
				v += projection[4 * k + r] * model[4 * c + k];
			s->mvp[4 * c + r] = v;
		}
	unsigned method = (unsigned)float_of(glu_word(o, at, N_PROPERTY + 4 * (GLU_SAMPLING_METHOD - GLU_AUTO_LOAD_MATRIX)));
	s->path = method == GLU_PATH_LENGTH;
	s->parametric = method == GLU_PARAMETRIC_ERROR;
	s->parametric_tolerance = float_of(glu_word(o, at, N_PROPERTY + 4 * (GLU_PARAMETRIC_TOLERANCE - GLU_AUTO_LOAD_MATRIX)));
	s->path_tolerance = float_of(glu_word(o, at, N_PROPERTY + 4 * (GLU_SAMPLING_TOLERANCE - GLU_AUTO_LOAD_MATRIX)));
	s->steps[0] = float_of(glu_word(o, at, N_PROPERTY + 4 * (GLU_U_STEP - GLU_AUTO_LOAD_MATRIX)));
	s->steps[1] = float_of(glu_word(o, at, N_PROPERTY + 4 * (GLU_V_STEP - GLU_AUTO_LOAD_MATRIX)));
	s->display = (int)float_of(glu_word(o, at, N_PROPERTY + 4 * (GLU_DISPLAY_MODE - GLU_AUTO_LOAD_MATRIX)));
}

/* A control point's place on the screen, in pixels */
static void control_pixel(const struct sampling *s, const struct spline *sp, int i, int j, double out[2])
{
	const float *p = &sp->point[((size_t)i * (size_t)sp->count[1] + (size_t)j) * sp->dim];
	double w = sp->dim == 4 && p[3] != 0 ? p[3] : 1, v[4] = { p[0] / w, p[1] / w, p[2] / w, 1 }, c[4];
	for (int r = 0; r < 4; r++)
		c[r] = s->mvp[r] * v[0] + s->mvp[4 + r] * v[1] + s->mvp[8 + r] * v[2] + s->mvp[12 + r] * v[3];
	if (fabs(c[3]) < 1e-9)
		c[3] = c[3] < 0 ? -1e-9 : 1e-9;
	out[0] = s->view[0] + s->view[2] * (c[0] / c[3] * 0.5 + 0.5);
	out[1] = s->view[1] + s->view[3] * (c[1] / c[3] * 0.5 + 0.5);
}

/*
 * How many samples a span has: by the sampling method, from its control points' pixels' length and second
 * difference (or the domain's span). A hair under a whole number of tolerances (float matrices' error) is that many.
 */
static int samples(const struct sampling *s, int degree, double length, double second, double domain, double steps)
{
	double n;
	if (s->parametric)
		n = degree >= 2 && s->parametric_tolerance > 0 ?
		    ceil(sqrt(degree * (degree - 1) * second / (8 * s->parametric_tolerance)) - 1e-4) : 1;
	else if (s->path)
		n = s->path_tolerance > 0 ? ceil(length / s->path_tolerance - 1e-4) : MAX_SEGMENTS;
	else
		n = ceil(steps * domain - 1e-4);
	int least = degree >= 2 ? 2 : 1;
	return !(n >= least) ? least : n > MAX_SEGMENTS ? MAX_SEGMENTS : (int)n;
}

/* ---- vertices ------------------------------------------------------------------------------ */

enum { HAS_COLOR = 1, HAS_NORMAL = 2, HAS_TEX = 4 };

struct vtx {
	float pos[3], normal[3], color[4], tex[4];
	unsigned has, tex_dim;
};

/* What's drawn: the renderer's data, and the vertex map's spline */
struct drawing {
	const struct draw *d;
	const struct nurbs *n;
	const struct spline *vertex;
	bool surface;
};

/* The normal of a surface at (u, v) in spans (iu, iv): its derivatives' cross product (SGI's GL_AUTO_NORMAL's), 0, 0, 0 if it has none */
static void auto_normal(const struct drawing *g, int iu, int iv, double u, double v, double nrm[3])
{
	double p[3], du[3], dv[3];
	position(g->vertex, iu, iv, u, v, p, du, dv);
	nrm[0] = du[1] * dv[2] - du[2] * dv[1];
	nrm[1] = du[2] * dv[0] - du[0] * dv[2];
	nrm[2] = du[0] * dv[1] - du[1] * dv[0];
	double len = sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
	for (int c = 0; c < 3; c++)
		nrm[c] = len > 0 ? nrm[c] / len : 0;
}

/* A map of another kind evaluated at (u, v), its own spans found */
static void attribute(const struct spline *sp, double u, double v, double *out)
{
	double ud = sp->knot[0][sp->order[0] - 1], ue = sp->knot[0][sp->count[0]];
	int iu = find_span(sp->knot[0], sp->count[0], sp->order[0], u < ud ? ud : u > ue ? ue : u), iv = 0;
	if (sp->order[1] > 1) {
		double vd = sp->knot[1][sp->order[1] - 1], ve = sp->knot[1][sp->count[1]];
		iv = find_span(sp->knot[1], sp->count[1], sp->order[1], v < vd ? vd : v > ve ? ve : v);
		v = v < vd ? vd : v > ve ? ve : v;
	}
	spline_eval(sp, iu, iv, u < ud ? ud : u > ue ? ue : u, v, out, NULL, NULL);
}

/*
 * The vertex at (u, v) in the vertex map's spans (iu, iv), and what the other maps give there. A surface with no
 * normal map gets its own, and where that's 0 (a pole or a collapsed edge) a point's a little way in, toward (uc, vc).
 */
static void eval_vertex(const struct drawing *g, int iu, int iv, double u, double v, double uc, double vc,
			struct vtx *out)
{
	double p[3], nrm[3] = { 0, 0, 0 };
	memset(out, 0, sizeof *out);
	position(g->vertex, iu, iv, u, v, p, NULL, NULL);
	for (int c = 0; c < 3; c++)
		out->pos[c] = (float)p[c];
	for (unsigned k = 0; k < g->n->splines; k++) {
		const struct spline *sp = &g->n->spline[k];
		unsigned kind, dim;
		double a[4];
		if (sp == g->vertex || !map_kind(sp->type, g->surface ? 2 : 1, &kind, &dim) || kind == K_INDEX)
			continue;
		attribute(sp, u, v, a);
		if (kind == K_COLOR) {
			for (int c = 0; c < 4; c++)
				out->color[c] = (float)a[c];
			out->has |= HAS_COLOR;
		} else if (kind == K_NORMAL) {
			for (int c = 0; c < 3; c++)
				out->normal[c] = (float)a[c];
			out->has |= HAS_NORMAL;
		} else {
			for (unsigned c = 0; c < dim; c++)
				out->tex[c] = (float)a[c];
			out->tex_dim = dim;
			out->has |= HAS_TEX;
		}
	}
	if (g->surface && !(out->has & HAS_NORMAL)) {
		auto_normal(g, iu, iv, u, v, nrm);
		if (nrm[0] == 0 && nrm[1] == 0 && nrm[2] == 0)
			for (int t = 1; t <= 2 && nrm[0] == 0 && nrm[1] == 0 && nrm[2] == 0; t++)
				auto_normal(g, iu, iv, u + (uc - u) * 0.01 * t, v + (vc - v) * 0.01 * t, nrm);
		for (int c = 0; c < 3; c++)
			out->normal[c] = (float)nrm[c];
		out->has |= HAS_NORMAL;
	}
}

static void gl_floats(const struct draw *d, unsigned fn, const float *f, unsigned n)
{
	union gl_arg a[4];
	for (unsigned k = 0; k < n; k++)
		a[k].f = f[k];
	opengl_gl(d->o, d->x, fn, a);
}

static void emit(const struct draw *d, const struct vtx *v)
{
	static const unsigned texcoord[5] = { 0, G_glTexCoord1f, G_glTexCoord2f, G_glTexCoord3f, G_glTexCoord4f };
	if (v->has & HAS_COLOR)
		gl_floats(d, G_glColor4f, v->color, 4);
	if (v->has & HAS_NORMAL)
		glu_normal(d, v->normal[0], v->normal[1], v->normal[2]);
	if (v->has & HAS_TEX)
		gl_floats(d, texcoord[v->tex_dim], v->tex, v->tex_dim);
	glu_vertex(d, v->pos[0], v->pos[1], v->pos[2]);
}

/* ---- curves -------------------------------------------------------------------------------- */

/* The vertex map: the one data of the kind a curve or surface needs, or NULL (and the error: GEOMETRY) */
static const struct spline *vertex_map(const struct nurbs *n, unsigned dims)
{
	const struct spline *found = NULL;
	for (unsigned k = 0; k < n->splines; k++) {
		unsigned kind, dim;
		if (map_kind(n->spline[k].type, dims, &kind, &dim) && (kind == K_VERTEX3 || kind == K_VERTEX4)) {
			if (found)
				return NULL;
			found = &n->spline[k];
		}
	}
	return found;
}

static void draw_curve(const struct draw *d, const struct nurbs *n, const struct sampling *s,
		       const struct spline *sp)
{
	const struct drawing g = { d, n, sp, false };
	int p = sp->order[0] - 1;
	bool started = false;
	for (int i = p; i < sp->count[0]; i++) {
		const double *u = sp->knot[0];
		if (!(u[i] < u[i + 1]))
			continue;
		double length = 0, second = 0, w[MAX_ORDER + 1][2];
		for (int a = 0; a <= p; a++) {
			control_pixel(s, sp, i - p + a, 0, w[a]);
			if (a > 0)
				length += hypot(w[a][0] - w[a - 1][0], w[a][1] - w[a - 1][1]);
			if (a > 1) {
				double e = hypot(w[a][0] - 2 * w[a - 1][0] + w[a - 2][0], w[a][1] - 2 * w[a - 1][1] + w[a - 2][1]);
				second = e > second ? e : second;
			}
		}
		int segments = samples(s, p, length, second, u[i + 1] - u[i], s->steps[0]);
		if (!started)
			glu_begin(d, GL_LINE_STRIP);
		for (int k = started ? 1 : 0; k <= segments; k++) {
			struct vtx v;
			double t = k == segments ? u[i + 1] : u[i] + (u[i + 1] - u[i]) * k / segments;
			eval_vertex(&g, i, 0, t, 0, t, 0, &v);
			emit(d, &v);
		}
		started = true;
	}
	if (started)
		glu_end(d);
}

/* ---- surfaces ------------------------------------------------------------------------------ */

/* The spans a surface's vertex map has in a direction, and how many samples each has */
struct axis {
	int count;
	int *span;                      /* (knot indexes) */
	int *segments;
};

static bool axis_make(const struct spline *sp, int dir, struct axis *ax)
{
	const double *k = sp->knot[dir];
	size_t most = (size_t)(sp->count[dir] - sp->order[dir] + 1);
	ax->count = 0;
	ax->span = malloc(most * sizeof *ax->span);
	ax->segments = malloc(most * sizeof *ax->segments);
	if (!ax->span || !ax->segments)
		return false;
	for (int i = sp->order[dir] - 1; i < sp->count[dir]; i++)
		if (k[i] < k[i + 1]) {
			ax->span[ax->count] = i;
			ax->segments[ax->count++] = 1;
		}
	return true;
}

static void axis_free(struct axis *ax)
{
	free(ax->span);
	free(ax->segments);
}

/* The window's points of a patch's control points, and the longest line of them in a direction and the biggest second difference */
static void patch_extent(const struct sampling *s, const struct spline *sp, int iu, int iv, double length[2],
			 double second[2])
{
	int p = sp->order[0] - 1, q = sp->order[1] - 1;
	double w[MAX_ORDER][MAX_ORDER][2];
	length[0] = length[1] = second[0] = second[1] = 0;
	for (int x = 0; x <= p; x++)
		for (int y = 0; y <= q; y++)
			control_pixel(s, sp, iu - p + x, iv - q + y, w[x][y]);
	for (int y = 0; y <= q; y++) {
		double l = 0;
		for (int x = 1; x <= p; x++) {
			l += hypot(w[x][y][0] - w[x - 1][y][0], w[x][y][1] - w[x - 1][y][1]);
			if (x > 1)
				second[0] = fmax(second[0], hypot(w[x][y][0] - 2 * w[x - 1][y][0] + w[x - 2][y][0],
								  w[x][y][1] - 2 * w[x - 1][y][1] + w[x - 2][y][1]));
		}
		length[0] = fmax(length[0], l);
	}
	for (int x = 0; x <= p; x++) {
		double l = 0;
		for (int y = 1; y <= q; y++) {
			l += hypot(w[x][y][0] - w[x][y - 1][0], w[x][y][1] - w[x][y - 1][1]);
			if (y > 1)
				second[1] = fmax(second[1], hypot(w[x][y][0] - 2 * w[x][y - 1][0] + w[x][y - 2][0],
								  w[x][y][1] - 2 * w[x][y - 1][1] + w[x][y - 2][1]));
		}
		length[1] = fmax(length[1], l);
	}
}

/* The samples of each span of each direction: the most any patch of it needs, so that the patches meet */
static void surface_samples(const struct sampling *s, const struct spline *sp, struct axis ax[2])
{
	for (int a = 0; a < ax[0].count; a++)
		for (int b = 0; b < ax[1].count; b++) {
			int iu = ax[0].span[a], iv = ax[1].span[b];
			double length[2], second[2];
			patch_extent(s, sp, iu, iv, length, second);
			int nu = samples(s, sp->order[0] - 1, length[0], second[0], sp->knot[0][iu + 1] - sp->knot[0][iu],
					 s->steps[0]);
			int nv = samples(s, sp->order[1] - 1, length[1], second[1], sp->knot[1][iv + 1] - sp->knot[1][iv],
					 s->steps[1]);
			ax[0].segments[a] = nu > ax[0].segments[a] ? nu : ax[0].segments[a];
			ax[1].segments[b] = nv > ax[1].segments[b] ? nv : ax[1].segments[b];
		}
}

/* A patch: the cells of a grid over a span of each direction */
struct patch {
	int iu, iv, nu, nv;
	double u0, u1, v0, v1;
};

static double grid_at(double a, double b, int k, int n)
{
	return k == n ? b : a + (b - a) * k / n;
}

static void patch_vertex(const struct drawing *g, const struct patch *pt, double u, double v, struct vtx *out)
{
	eval_vertex(g, pt->iu, pt->iv, u, v, (pt->u0 + pt->u1) / 2, (pt->v0 + pt->v1) / 2, out);
}

/* A patch's grid of vertices, (nu + 1) x (nv + 1), u fastest; NULL if there's no room */
static struct vtx *patch_grid(const struct drawing *g, const struct patch *pt)
{
	struct vtx *grid = malloc((size_t)(pt->nu + 1) * (size_t)(pt->nv + 1) * sizeof *grid);
	for (int j = 0; grid && j <= pt->nv; j++)
		for (int i = 0; i <= pt->nu; i++)
			patch_vertex(g, pt, grid_at(pt->u0, pt->u1, i, pt->nu), grid_at(pt->v0, pt->v1, j, pt->nv),
				     &grid[(size_t)j * (size_t)(pt->nu + 1) + (size_t)i]);
	return grid;
}

/* Strips of quads over cells i0 to i1 - 1 of row j */
static void quad_strip(const struct draw *d, const struct patch *pt, const struct vtx *grid, int i0, int i1, int j)
{
	size_t row = (size_t)pt->nu + 1;
	glu_begin(d, GL_QUAD_STRIP);
	for (int i = i0; i <= i1; i++) {
		emit(d, &grid[(size_t)j * row + (size_t)i]);
		emit(d, &grid[((size_t)j + 1) * row + (size_t)i]);
	}
	glu_end(d);
}

static void line_strip(const struct draw *d, const struct patch *pt, const struct vtx *grid, int i0, int j0, int di,
		       int dj, int count)
{
	size_t row = (size_t)pt->nu + 1;
	glu_begin(d, GL_LINE_STRIP);
	for (int k = 0; k < count; k++)
		emit(d, &grid[(size_t)(j0 + k * dj) * row + (size_t)(i0 + k * di)]);
	glu_end(d);
}

/* A patch no trim touches: its grid as the display mode has it (filled, or its polygons' outlines) */
static void untrimmed_patch(const struct drawing *g, const struct sampling *s, const struct patch *pt)
{
	struct vtx *grid = patch_grid(g, pt);
	if (!grid)
		return;
	if (s->display == GLU_OUTLINE_POLYGON) {
		for (int j = 0; j <= pt->nv; j++)
			line_strip(g->d, pt, grid, 0, j, 1, 0, pt->nu + 1);
		for (int i = 0; i <= pt->nu; i++)
			line_strip(g->d, pt, grid, i, 0, 0, 1, pt->nv + 1);
	} else {
		for (int j = 0; j < pt->nv; j++)
			quad_strip(g->d, pt, grid, 0, pt->nu, j);
	}
	free(grid);
}

/* How many times a loop of points winds around (x, y): 1 for one counter-clockwise */
static int winding(const struct glu_loop *loop, unsigned loops, double x, double y)
{
	int w = 0;
	for (unsigned k = 0; k < loops; k++)
		for (size_t i = 0; i < loop[k].count; i++) {
			const double *a = &loop[k].point[2 * i], *b = &loop[k].point[2 * ((i + 1) % loop[k].count)];
			double left = (b[0] - a[0]) * (y - a[1]) - (x - a[0]) * (b[1] - a[1]);
			if (a[1] <= y && b[1] > y && left > 0)
				w++;
			else if (a[1] > y && b[1] <= y && left < 0)
				w--;
		}
	return w;
}

/* The cells a trim's segments might touch, marked */
static void mark_cells(const struct patch *pt, const struct glu_loop *loop, unsigned loops, unsigned char *mark)
{
	double du = pt->u1 - pt->u0, dv = pt->v1 - pt->v0;
	for (unsigned k = 0; k < loops; k++)
		for (size_t i = 0; i < loop[k].count; i++) {
			const double *a = &loop[k].point[2 * i], *b = &loop[k].point[2 * ((i + 1) % loop[k].count)];
			double x0 = fmin(a[0], b[0]), x1 = fmax(a[0], b[0]), y0 = fmin(a[1], b[1]), y1 = fmax(a[1], b[1]);
			if (x1 < pt->u0 || x0 > pt->u1 || y1 < pt->v0 || y0 > pt->v1)
				continue;
			int i0 = (int)floor((x0 - pt->u0) / du * pt->nu - 1e-9), i1 = (int)floor((x1 - pt->u0) / du * pt->nu + 1e-9);
			int j0 = (int)floor((y0 - pt->v0) / dv * pt->nv - 1e-9), j1 = (int)floor((y1 - pt->v0) / dv * pt->nv + 1e-9);
			i0 = i0 < 0 ? 0 : i0;
			j0 = j0 < 0 ? 0 : j0;
			i1 = i1 >= pt->nu ? pt->nu - 1 : i1;
			j1 = j1 >= pt->nv ? pt->nv - 1 : j1;
			for (int cj = j0; cj <= j1; cj++)
				for (int ci = i0; ci <= i1; ci++)
					mark[(size_t)cj * (size_t)pt->nu + (size_t)ci] = 1;
		}
}

/* A cell a trim cuts: its square tessellated with the trims, the part in both drawn (or its outline) */
static void clipped_cell(const struct drawing *g, const struct sampling *s, const struct patch *pt, int i, int j,
			 struct glu_loop *loop, unsigned loops)
{
	double ua = grid_at(pt->u0, pt->u1, i, pt->nu), ub = grid_at(pt->u0, pt->u1, i + 1, pt->nu);
	double va = grid_at(pt->v0, pt->v1, j, pt->nv), vb = grid_at(pt->v0, pt->v1, j + 1, pt->nv);
	double square[8] = { ua, va, ub, va, ub, vb, ua, vb };
	struct glu_mesh mesh;
	loop[0] = (struct glu_loop){ square, 4 };
	glu_tess_region(loop, loops + 1, GLU_TESS_WINDING_ABS_GEQ_TWO, s->display == GLU_OUTLINE_POLYGON, &mesh);
	for (size_t k = 0; k < mesh.primitives; k++) {
		const struct glu_primitive *pr = &mesh.primitive[k];
		glu_begin(g->d, pr->mode);
		for (size_t m = 0; m < pr->count; m++) {
			struct vtx v;
			const double *p = &mesh.point[2 * mesh.index[pr->first + m]];
			patch_vertex(g, pt, p[0], p[1], &v);
			emit(g->d, &v);
		}
		glu_end(g->d);
	}
	glu_mesh_free(&mesh);
}

/*
 * A patch cut by trims (loops[1..], with room before them for a square): cells that no trim touches are in or out
 * as their centre is; the others are cut
 */
static void trimmed_patch(const struct drawing *g, const struct sampling *s, const struct patch *pt,
			  struct glu_loop *loop, unsigned loops)
{
	size_t cells = (size_t)pt->nu * (size_t)pt->nv;
	unsigned char *mark = calloc(cells, 1);
	struct vtx *grid = s->display == GLU_OUTLINE_POLYGON ? NULL : patch_grid(g, pt);
	if (!mark || (!grid && s->display != GLU_OUTLINE_POLYGON)) {
		free(mark);
		free(grid);
		return;
	}
	mark_cells(pt, loop + 1, loops, mark);
	for (int j = 0; j < pt->nv; j++) {
		int run = -1;
		for (int i = 0; i <= pt->nu; i++) {
			int state = 0;
			if (i < pt->nu) {
				double uc = (grid_at(pt->u0, pt->u1, i, pt->nu) + grid_at(pt->u0, pt->u1, i + 1, pt->nu)) / 2;
				double vc = (grid_at(pt->v0, pt->v1, j, pt->nv) + grid_at(pt->v0, pt->v1, j + 1, pt->nv)) / 2;
				state = mark[(size_t)j * (size_t)pt->nu + (size_t)i] ? 2 :
					winding(loop + 1, loops, uc, vc) >= 1 ? 1 : 0;
			}
			if (grid && state == 1 && run < 0)
				run = i;
			if (grid && state != 1 && run >= 0) {
				quad_strip(g->d, pt, grid, run, i, j);
				run = -1;
			}
			if (state == 2)
				clipped_cell(g, s, pt, i, j, loop, loops);
			else if (state == 1 && !grid) {
				struct vtx v[4];
				double ua = grid_at(pt->u0, pt->u1, i, pt->nu), ub = grid_at(pt->u0, pt->u1, i + 1, pt->nu);
				double va = grid_at(pt->v0, pt->v1, j, pt->nv), vb = grid_at(pt->v0, pt->v1, j + 1, pt->nv);
				patch_vertex(g, pt, ua, va, &v[0]);
				patch_vertex(g, pt, ua, vb, &v[1]);
				patch_vertex(g, pt, ub, vb, &v[2]);
				patch_vertex(g, pt, ub, va, &v[3]);
				glu_begin(g->d, GL_LINE_LOOP);
				for (int k = 0; k < 4; k++)
					emit(g->d, &v[k]);
				glu_end(g->d);
			}
		}
	}
	free(mark);
	free(grid);
}

/* ---- trims --------------------------------------------------------------------------------- */

struct points {
	double *point;
	size_t count, capacity;
};

static bool points_add(struct points *p, double u, double v)
{
	if (p->count == p->capacity) {
		size_t c = p->capacity ? p->capacity * 2 : 64;
		double *q = realloc(p->point, c * 2 * sizeof *q);
		if (!q)
			return false;
		p->point = q;
		p->capacity = c;
	}
	p->point[2 * p->count] = u;
	p->point[2 * p->count + 1] = v;
	p->count++;
	return true;
}

/* A trim curve sampled into points: finely enough that a segment is half a cell or less */
static bool trim_samples(const struct spline *sp, double cell, struct points *out)
{
	int p = sp->order[0] - 1;
	for (int i = p; i < sp->count[0]; i++) {
		const double *k = sp->knot[0];
		if (!(k[i] < k[i + 1]))
			continue;
		double length = 0, prev[2] = { 0, 0 };
		for (int a = 0; a <= p; a++) {
			const float *c = &sp->point[(size_t)(i - p + a) * sp->dim];
			double w = sp->dim == 3 && c[2] != 0 ? c[2] : 1, q[2] = { c[0] / w, c[1] / w };
			if (a > 0)
				length += hypot(q[0] - prev[0], q[1] - prev[1]);
			prev[0] = q[0];
			prev[1] = q[1];
		}
		double want = cell > 0 ? ceil(length / (cell / 2)) : 1;
		int segments = !(want >= 1) ? 1 : want > 256 ? 256 : (int)want;
		if (p >= 2 && segments < 2 * p)
			segments = 2 * p;
		for (int m = (out->count ? 1 : 0); m <= segments; m++) {
			double t = m == segments ? k[i + 1] : k[i] + (k[i + 1] - k[i]) * m / segments, c[4];
			spline_eval(sp, i, 0, t, 0, c, NULL, NULL);
			double w = sp->dim == 3 && c[2] != 0 ? c[2] : 1;
			if (!points_add(out, c[0] / w, c[1] / w))
				return false;
		}
	}
	return true;
}

/*
 * The trim loops as polygons in the (u, v) plane, in `loop` after room for a square (the first); their points in
 * `store`. How many there are, or -1 if they don't join up (the error's been given) or there's no room.
 */
static int trim_loops(struct opengl *o, struct glu_session *s, const struct nurbs *n, double cell, double eps,
		      struct glu_loop *loop, struct points *store)
{
	int made = 0;
	for (unsigned k = 0; k < n->loops; k++) {
		struct points *pts = &store[k];
		for (unsigned j = 0; j < n->loop[k].pieces; j++) {
			const struct piece *pc = &n->loop[k].piece[j];
			struct points piece = { 0 };
			bool ok = true;
			if (pc->pwl) {
				for (size_t m = 0; ok && m < pc->points; m++)
					ok = points_add(&piece, pc->point[2 * m], pc->point[2 * m + 1]);
			} else {
				ok = trim_samples(&pc->curve, cell, &piece);
			}
			size_t first = 0;
			if (ok && piece.count && pts->count) {
				if (hypot(piece.point[0] - pts->point[2 * pts->count - 2],
					  piece.point[1] - pts->point[2 * pts->count - 1]) > eps) {
					report(o, s, E_UNCONNECTED);
					ok = false;
				}
				first = 1;
			}
			for (size_t m = first; ok && m < piece.count; m++)
				ok = points_add(pts, piece.point[2 * m], piece.point[2 * m + 1]);
			free(piece.point);
			if (!ok)
				return -1;
		}
		if (pts->count > 1 && hypot(pts->point[0] - pts->point[2 * pts->count - 2],
					    pts->point[1] - pts->point[2 * pts->count - 1]) <= eps) {
			pts->count--;
		} else if (pts->count > 1) {
			report(o, s, E_UNCONNECTED);
			return -1;
		}
		if (pts->count >= 3)
			loop[1 + made++] = (struct glu_loop){ pts->point, pts->count };
	}
	return made;
}

/* GLU_OUTLINE_PATCH: the patches' edges (a line along each knot of each direction), or the trims' curves on the surface */
static void outline_patch(const struct drawing *g, const struct axis ax[2], const struct glu_loop *loop, int loops)
{
	const struct spline *sp = g->vertex;
	if (loops) {
		for (int k = 0; k < loops; k++) {
			glu_begin(g->d, GL_LINE_LOOP);
			for (size_t m = 0; m < loop[k + 1].count; m++) {
				double u = loop[k + 1].point[2 * m], v = loop[k + 1].point[2 * m + 1];
				double u0 = sp->knot[0][sp->order[0] - 1], u1 = sp->knot[0][sp->count[0]];
				double v0 = sp->knot[1][sp->order[1] - 1], v1 = sp->knot[1][sp->count[1]];
				struct vtx vx;
				u = u < u0 ? u0 : u > u1 ? u1 : u;
				v = v < v0 ? v0 : v > v1 ? v1 : v;
				eval_vertex(g, find_span(sp->knot[0], sp->count[0], sp->order[0], u),
					    find_span(sp->knot[1], sp->count[1], sp->order[1], v), u, v, u, v, &vx);
				emit(g->d, &vx);
			}
			glu_end(g->d);
		}
		return;
	}
	for (int dir = 0; dir < 2; dir++)
		for (int a = 0; a <= ax[dir].count; a++) {
			int fixed = a < ax[dir].count ? ax[dir].span[a] : ax[dir].span[ax[dir].count - 1];
			double c = sp->knot[dir][a < ax[dir].count ? fixed : fixed + 1];
			glu_begin(g->d, GL_LINE_STRIP);
			for (int b = 0; b < ax[1 - dir].count; b++) {
				int span = ax[1 - dir].span[b], segments = ax[1 - dir].segments[b];
				const double *k = sp->knot[1 - dir];
				for (int m = b ? 1 : 0; m <= segments; m++) {
					double t = m == segments ? k[span + 1] : k[span] + (k[span + 1] - k[span]) * m / segments;
					struct vtx vx;
					if (dir == 0)
						eval_vertex(g, fixed, span, c, t, c, t, &vx);
					else
						eval_vertex(g, span, fixed, t, c, t, c, &vx);
					emit(g->d, &vx);
				}
			}
			glu_end(g->d);
		}
}

static void draw_surface(struct opengl *o, struct glu_session *s, const struct draw *d, const struct nurbs *n,
			 const struct sampling *sm, const struct spline *sp)
{
	const struct drawing g = { d, n, sp, true };
	struct axis ax[2] = { { 0, NULL, NULL }, { 0, NULL, NULL } };
	struct glu_loop *loop = NULL;
	struct points *store = NULL;
	int made = 0;
	if (axis_make(sp, 0, &ax[0]) && axis_make(sp, 1, &ax[1])) {
		surface_samples(sm, sp, ax);
		if (n->loops) {
			double cell = 0, range = 0;
			for (int dir = 0; dir < 2; dir++) {
				range = fmax(range, sp->knot[dir][sp->count[dir]] - sp->knot[dir][sp->order[dir] - 1]);
				for (int a = 0; a < ax[dir].count; a++) {
					int i = ax[dir].span[a];
					double h = (sp->knot[dir][i + 1] - sp->knot[dir][i]) / ax[dir].segments[a];
					cell = cell == 0 || h < cell ? h : cell;
				}
			}
			loop = calloc((size_t)n->loops + 1, sizeof *loop);
			store = calloc(n->loops, sizeof *store);
			made = loop && store ? trim_loops(o, s, n, cell, 1e-4 * range, loop, store) : -1;
		}
		if (made >= 0 && sm->display == GLU_OUTLINE_PATCH) {
			outline_patch(&g, ax, loop, made);
		} else if (made >= 0) {
			for (int a = 0; a < ax[0].count; a++)
				for (int b = 0; b < ax[1].count; b++) {
					int iu = ax[0].span[a], iv = ax[1].span[b];
					const struct patch pt = { iu, iv, ax[0].segments[a], ax[1].segments[b],
								  sp->knot[0][iu], sp->knot[0][iu + 1], sp->knot[1][iv],
								  sp->knot[1][iv + 1] };
					if (made)
						trimmed_patch(&g, sm, &pt, loop, (unsigned)made);
					else
						untrimmed_patch(&g, sm, &pt);
				}
		}
	}
	for (unsigned k = 0; store && k < n->loops; k++)
		free(store[k].point);
	free(store);
	free(loop);
	axis_free(&ax[0]);
	axis_free(&ax[1]);
}

/* ---- calls --------------------------------------------------------------------------------- */

/* A curve or surface ended: drawn if what it was given was good, and what it was given discarded */
static void end_drawing(struct opengl *o, struct opengl_context *x, struct glu_session *s, struct nurbs *n)
{
	bool surface = n->mode == MODE_SURFACE;
	if (n->valid && n->mode != MODE_NONE) {
		const struct spline *vertex = vertex_map(n, surface ? 2 : 1);
		if (!vertex) {
			report(o, s, E_GEOMETRY);
		} else if (x) {
			const struct draw d = { o, x };
			struct sampling sm;
			sampling_of(o, x, n, s->at, &sm);
			if (surface)
				draw_surface(o, s, &d, n, &sm, vertex);
			else
				draw_curve(&d, n, &sm, vertex);
		}
	}
	clear(n);
}

static struct piece *piece_add(struct nurbs *n)
{
	struct loop *l = &n->loop[n->loops - 1];
	if (l->pieces == l->capacity) {
		unsigned c = l->capacity ? l->capacity * 2 : 4;
		struct piece *p = realloc(l->piece, c * sizeof *p);
		if (!p)
			return NULL;
		l->piece = p;
		l->capacity = c;
	}
	memset(&l->piece[l->pieces], 0, sizeof *l->piece);
	return &l->piece[l->pieces++];
}

static void begin_trim(struct nurbs *n)
{
	if (n->loops == n->loop_capacity) {
		unsigned c = n->loop_capacity ? n->loop_capacity * 2 : 4;
		struct loop *l = realloc(n->loop, c * sizeof *l);
		if (!l) {
			n->valid = false;
			return;
		}
		n->loop = l;
		n->loop_capacity = c;
	}
	memset(&n->loop[n->loops++], 0, sizeof *n->loop);
	n->in_trim = true;
}

/* gluNurbsCurve: a curve's data, or a piece of a trim */
static void nurbs_curve(struct opengl *o, struct glu_session *s, struct nurbs *n, const union gl_arg *a)
{
	int nknots = a[1].i, stride = a[3].i, order = a[5].i;
	uint32_t type = a[6].u;
	unsigned kind, dim = 0;
	if (!n->in_trim && n->mode != MODE_CURVE) {
		report(o, s, E_BEGIN_CURVE);
		return;
	}
	if (n->in_trim && type != GLU_MAP1_TRIM_2 && type != GLU_MAP1_TRIM_3) {
		report(o, s, E_TRIM_TYPE);
		n->valid = false;
		return;
	}
	if (n->in_trim)
		dim = type == GLU_MAP1_TRIM_2 ? 2 : 3;
	else if (!map_kind(type, 1, &kind, &dim)) {
		report(o, s, E_TYPE);
		n->valid = false;
		return;
	}
	struct spline sp;
	int e = spline_in(o, &sp, 1, type, dim, (const int[2]){ order, 1 }, (const int[2]){ nknots, 0 },
			  (const uint32_t[2]){ a[2].u, 0 }, a[4].u, (const int[2]){ stride, 0 });
	if (e) {
		if (e > 0)
			report(o, s, (unsigned)e);
		n->valid = false;
		return;
	}
	struct spline *slot = NULL;
	if (n->in_trim) {
		struct piece *pc = piece_add(n);
		if (pc) {
			pc->curve = sp;
			slot = &pc->curve;
		}
	} else {
		for (unsigned k = 0; k < n->splines; k++)
			if (n->spline[k].type == type) {
				report(o, s, E_CURVE_TWICE);
				n->valid = false;
				spline_clear(&sp);
				return;
			}
		slot = spline_add(n);
		if (slot)
			*slot = sp;
	}
	if (!slot) {
		spline_clear(&sp);
		n->valid = false;
	}
}

static void nurbs_surface(struct opengl *o, struct glu_session *s, struct nurbs *n, const union gl_arg *a)
{
	uint32_t type = a[10].u;
	unsigned kind, dim;
	if (n->mode != MODE_SURFACE || n->in_trim) {
		report(o, s, n->in_trim ? E_TRIM_DATA : E_BEGIN_SURFACE);
		return;
	}
	if (!map_kind(type, 2, &kind, &dim)) {
		report(o, s, E_TYPE);
		n->valid = false;
		return;
	}
	struct spline sp;
	int e = spline_in(o, &sp, 2, type, dim, (const int[2]){ a[8].i, a[9].i }, (const int[2]){ a[1].i, a[3].i },
			  (const uint32_t[2]){ a[2].u, a[4].u }, a[7].u, (const int[2]){ a[5].i, a[6].i });
	if (e) {
		if (e > 0)
			report(o, s, (unsigned)e);
		n->valid = false;
		return;
	}
	for (unsigned k = 0; k < n->splines; k++)
		if (n->spline[k].type == type) {
			report(o, s, E_SURFACE_TWICE);
			n->valid = false;
			spline_clear(&sp);
			return;
		}
	struct spline *slot = spline_add(n);
	if (slot) {
		*slot = sp;
	} else {
		spline_clear(&sp);
		n->valid = false;
	}
}

/* gluPwlCurve: a piece of a trim, (u, v) points or (u, v, w) ones */
static void pwl_curve(struct opengl *o, struct glu_session *s, struct nurbs *n, const union gl_arg *a)
{
	int count = a[1].i, stride = a[3].i;
	uint32_t type = a[4].u;
	if (!n->in_trim) {
		report(o, s, E_BEGIN_TRIM_PWL);
		return;
	}
	if (type != GLU_MAP1_TRIM_2 && type != GLU_MAP1_TRIM_3) {
		report(o, s, E_TRIM_DATA);
		n->valid = false;
		return;
	}
	unsigned dim = type == GLU_MAP1_TRIM_2 ? 2 : 3;
	if (count < 0 || stride < 0 || !a[2].u) {
		report(o, s, count < 0 ? E_VERTEX_COUNT : stride < 0 ? E_STRIDE : E_NULL);
		n->valid = false;
		return;
	}
	size_t extent = count ? ((size_t)count - 1) * (size_t)stride + dim : 0;
	const uint8_t *p = extent <= MAX_DATA ? opengl_in(o, a[2].u, 4 * extent) : NULL;
	struct piece *pc = p ? piece_add(n) : NULL;
	if (pc)
		pc->point = malloc(((size_t)count + 1) * 2 * sizeof *pc->point);
	if (!pc || !pc->point) {
		n->valid = false;
		return;
	}
	pc->pwl = true;
	for (int k = 0; k < count; k++) {
		float f[3] = { 0, 0, 1 };
		for (unsigned c = 0; c < dim; c++)
			f[c] = float_of(be32(p + 4 * ((size_t)k * (size_t)stride + c)));
		pc->point[2 * pc->points] = f[0] / f[2];
		pc->point[2 * pc->points + 1] = f[1] / f[2];
		if (k && pc->point[2 * pc->points] == pc->point[2 * pc->points - 2] &&
		    pc->point[2 * pc->points + 1] == pc->point[2 * pc->points - 1]) {
			report(o, s, E_DUPLICATE);
			n->valid = false;
			continue;
		}
		pc->points++;
	}
}

/* gluNurbsProperty: kept in the renderer's block as floats; a value that isn't one the property takes is an error */
static void nurbs_property(struct opengl *o, struct glu_session *s, const union gl_arg *a)
{
	uint32_t k = a[1].u - GLU_AUTO_LOAD_MATRIX;
	float v = a[2].f;
	bool ok = k < NURBS_PROPERTIES;
	if (a[1].u == GLU_DISPLAY_MODE)
		ok = v == GLU_FILL || v == GLU_OUTLINE_POLYGON || v == GLU_OUTLINE_PATCH;
	else if (a[1].u == GLU_SAMPLING_METHOD)
		ok = v == GLU_PATH_LENGTH || v == GLU_PARAMETRIC_ERROR || v == GLU_DOMAIN_DISTANCE;
	if (ok)
		glu_set_word(o, s->at, N_PROPERTY + 4 * k, a[2].u);
	else
		report(o, s, E_PROPERTY);
}

static void load_sampling_matrices(struct opengl *o, struct nurbs *n, const union gl_arg *a)
{
	const uint8_t *m = opengl_in(o, a[1].u, 64), *p = opengl_in(o, a[2].u, 64), *v = opengl_in(o, a[3].u, 16);
	if (!m || !p || !v)
		return;
	for (int k = 0; k < 16; k++) {
		n->model[k] = float_of(be32(m + 4 * k));
		n->projection[k] = float_of(be32(p + 4 * k));
	}
	for (int k = 0; k < 4; k++)
		n->view[k] = (int32_t)be32(v + 4 * k);
	n->loaded = true;
}

void glu_nurbs_call(struct opengl *o, struct opengl_context *x, struct ndrv_call *c, unsigned fn,
		    const union gl_arg *a)
{
	if (fn == U_gluGetNurbsProperty) {
		uint32_t at = glu_object(o, a[0].u, NURBS_MAGIC, NURBS_SIZE), k = a[1].u - GLU_AUTO_LOAD_MATRIX;
		uint8_t *p = at && k < NURBS_PROPERTIES ? opengl_out(o, a[2].u, 4) : NULL;
		if (p)
			put_be32(p, glu_word(o, at, N_PROPERTY + 4 * k));
		ndrv_finish(c, 0);
		return;
	}
	struct glu_session *s = glu_session(o, a[0].u, NURBS_MAGIC, NURBS_SIZE);
	struct nurbs *n = s ? s->priv : NULL;
	if (!n) {
		ndrv_finish(c, 0);
		return;
	}
	s->events = s->next = 0;
	switch (fn) {
	case U_gluNurbsProperty: nurbs_property(o, s, a); break;
	case U_gluNurbsCallback:
		if (a[1].u == GLU_ERROR)
			glu_set_word(o, s->at, N_ERROR, a[2].u);
		break;
	case U_gluLoadSamplingMatrices: load_sampling_matrices(o, n, a); break;
	case U_gluBeginCurve:
	case U_gluBeginSurface:
		if (n->mode != MODE_NONE) {
			report(o, s, n->mode == MODE_CURVE && fn == U_gluBeginCurve ? E_END_CURVE : E_END_SURFACE);
			end_drawing(o, x, s, n);
		}
		n->mode = fn == U_gluBeginCurve ? MODE_CURVE : MODE_SURFACE;
		n->valid = true;
		break;
	case U_gluEndCurve:
		if (n->mode == MODE_CURVE)
			end_drawing(o, x, s, n);
		else
			report(o, s, E_BEGIN_CURVE);
		break;
	case U_gluEndSurface:
		if (n->mode != MODE_SURFACE) {
			report(o, s, E_BEGIN_SURFACE);
			break;
		}
		if (n->in_trim) {
			report(o, s, E_END_TRIM_FIRST);
			n->in_trim = false;
		}
		end_drawing(o, x, s, n);
		break;
	case U_gluBeginTrim:
		if (n->mode != MODE_SURFACE) {
			report(o, s, E_BEGIN_SURFACE_TRIM);
			break;
		}
		if (n->in_trim)
			report(o, s, E_END_TRIM);
		begin_trim(n);
		break;
	case U_gluEndTrim:
		if (n->in_trim)
			n->in_trim = false;
		else
			report(o, s, E_BEGIN_TRIM);
		break;
	case U_gluNurbsCurve: nurbs_curve(o, s, n, a); break;
	case U_gluNurbsSurface: nurbs_surface(o, s, n, a); break;
	default: pwl_curve(o, s, n, a); break;  /* (gluPwlCurve) */
	}
	glu_events_run(o, c, s);
}
