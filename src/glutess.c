/*
 * OpenGLUtility's tessellators, and the callouts they and the NURBS
 * renderers make. SGI's libtess (third_party/libtess, unchanged: GLU's
 * tessellator, which Mesa's libGLU has too) does the tessellating on the
 * host, so the results are SGI's: the same triangles, fans and strips in
 * the same order, the same combine callbacks. What it would call back is
 * queued as events, and the call's callouts make them one at a time once
 * the host call is done (glu.h: a callback is guest code, called with a
 * callout, and a call can't wait in the middle of libtess).
 *
 * A vertex's data (a pointer the program gave) goes through libtess as a
 * reference to a table of values, since a new vertex's data is what the
 * program's combine callback gives, and that isn't known until it has been
 * called, which is after tessellating: the values of vertices made by
 * combine callbacks are filled in as each one returns, and the callbacks
 * that follow get them.
 */
#include "glu_int.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "be.h"

/* libtess's entry points (third_party/libtess/GL/glu.h renames them), with its types as C's */
typedef struct GLUtesselator GLUtesselator;
GLUtesselator *blue_gluNewTess(void);
void blue_gluDeleteTess(GLUtesselator *tess);
void blue_gluTessProperty(GLUtesselator *tess, unsigned which, double value);
void blue_gluTessNormal(GLUtesselator *tess, double x, double y, double z);
void blue_gluTessCallback(GLUtesselator *tess, unsigned which, void (*fn)(void));
void blue_gluTessVertex(GLUtesselator *tess, double *coords, void *data);
void blue_gluTessBeginPolygon(GLUtesselator *tess, void *data);
void blue_gluTessBeginContour(GLUtesselator *tess);
void blue_gluTessEndContour(GLUtesselator *tess);
void blue_gluTessEndPolygon(GLUtesselator *tess);

/* GLU's numbers (glu.h) */
enum { GLU_TESS_BEGIN = 100100, GLU_TESS_VERTEX, GLU_TESS_END, GLU_TESS_ERROR, GLU_TESS_EDGE_FLAG, GLU_TESS_COMBINE,
       GLU_TESS_BEGIN_DATA, GLU_TESS_VERTEX_DATA, GLU_TESS_END_DATA, GLU_TESS_ERROR_DATA, GLU_TESS_EDGE_FLAG_DATA,
       GLU_TESS_COMBINE_DATA, TESS_CALLBACKS = 12 };
enum { GLU_TESS_WINDING_ODD = 100130, GLU_TESS_WINDING_ABS_GEQ_TWO = 100134 };
enum { GLU_TESS_WINDING_RULE = 100140, GLU_TESS_BOUNDARY_ONLY, GLU_TESS_TOLERANCE };
enum { GLU_INVALID_ENUM = 100900, GLU_INVALID_VALUE, GLU_OUT_OF_MEMORY };
enum { MAX_EVENTS = 1 << 22 };

/* A vertex's data: the program's, or the result of combine callback k (a reference to one is its index + 1; 0: NULL) */
struct value {
	uint32_t guest;
	int32_t combined;
};

struct tess {
	GLUtesselator *tess;
	uint32_t callback[TESS_CALLBACKS];      /* the program's (TVectors), by GLU_TESS_BEGIN's order */
	uint32_t polygon;                       /* the polygon data */
	struct value *value;
	size_t values, value_capacity;
	uint32_t *combined;                     /* the results of the combine callbacks */
	size_t combineds, combined_capacity;
};

/* The session whose call is in libtess (its callbacks are host functions, with no way to be told) */
static _Thread_local struct glu_session *active;

/* ---- events ---------------------------------------------------------------------------- */

struct glu_event *glu_event_add(struct glu_session *s)
{
	if (s->events == s->capacity) {
		size_t n = s->capacity ? s->capacity * 2 : 32;
		struct glu_event *e = n <= MAX_EVENTS ? realloc(s->event, n * sizeof *e) : NULL;
		if (!e)
			return NULL;
		s->event = e;
		s->capacity = n;
	}
	struct glu_event *e = &s->event[s->events++];
	memset(e, 0, sizeof *e);
	return e;
}

void glu_error_event(struct glu_session *s, uint32_t callback, uint32_t code)
{
	struct glu_event *e = callback ? glu_event_add(s) : NULL;
	if (e) {
		e->tv = callback;
		e->n = 1;
		e->a[0] = code;
	}
}

/* A vertex's data, as the program is to be given it (a combine callback's, once it has been called) */
static uint32_t value_of(const struct glu_session *s, uint32_t ref)
{
	const struct tess *t = s->priv;
	if (s->magic != TESS_MAGIC || !ref || ref > t->values)
		return 0;
	const struct value *v = &t->value[ref - 1];
	return v->combined >= 0 && (size_t)v->combined < t->combineds ? t->combined[v->combined] : v->guest;
}

/* A combine callback's arguments put in the tessellator's block, to be called with (the block is where they are) */
static void combine_arguments(struct opengl *o, const struct glu_session *s, const struct glu_event *e)
{
	uint8_t *p = opengl_out(o, s->at + T_COORDS, T_OUT + 4 - T_COORDS);
	if (!p)
		return;
	for (unsigned k = 0; k < 3; k++) {
		uint64_t b;
		memcpy(&b, &e->coords[k], 8);
		put_be64(p + 8 * k, b);
	}
	for (unsigned k = 0; k < 4; k++) {
		uint32_t w;
		memcpy(&w, &e->weight[k], 4);
		put_be32(p + (T_DATA - T_COORDS) + 4 * k, value_of(s, e->a[k]));
		put_be32(p + (T_WEIGHT - T_COORDS) + 4 * k, w);
	}
	put_be32(p + (T_OUT - T_COORDS), 0);
}

void glu_events_run(struct opengl *o, struct ndrv_call *c, struct glu_session *s)
{
	if (s->next >= s->events) {
		s->events = s->next = 0;
		ndrv_finish(c, 0);
		return;
	}
	const struct glu_event *e = &s->event[s->next];
	uint32_t a[8] = { 0 };
	if (e->combine) {
		combine_arguments(o, s, e);
		a[0] = s->at + T_COORDS;
		a[1] = s->at + T_DATA;
		a[2] = s->at + T_WEIGHT;
		a[3] = s->at + T_OUT;
		if (e->n > 4)
			a[4] = e->a[4];
	} else {
		for (unsigned k = 0; k < e->n && k < GLU_EVENT_ARGS; k++)
			a[k] = e->refs >> k & 1 ? value_of(s, e->a[k]) : e->a[k];
	}
	ndrv_set_state(c, 0, STEP_EVENTS);
	ndrv_set_state(c, 1, s->slot);
	ndrv_set_state(c, 2, s->serial);
	ndrv_callout(c, e->tv, a[0], a[1], a[2], a[3]);
	for (unsigned k = 4; k < 8; k++)
		c->out[k] = a[k];
}

void glu_events_resume(struct opengl *o, struct ndrv_call *c)
{
	uint32_t slot = ndrv_state(c, 1), serial = ndrv_state(c, 2);
	struct glu_session *s = o->glu && slot < GLU_SESSIONS ? o->glu->session[slot] : NULL;
	if (!s || s->serial != serial || s->next >= s->events) {
		ndrv_finish(c, 0);              /* (its block deleted in the callback) */
		return;
	}
	const struct glu_event *e = &s->event[s->next];
	if (e->combine) {
		struct tess *t = s->priv;
		const uint8_t *p = opengl_in(o, s->at + T_OUT, 4);
		if (e->result < t->combineds)
			t->combined[e->result] = p ? be32(p) : 0;
	}
	s->next++;
	glu_events_run(o, c, s);
}

/* ---- libtess's callbacks: events ------------------------------------------------------- */

/* The event for a tessellator's callback `plain` (or its data version, if the program gave that: called with the polygon data too) */
static struct glu_event *callback_event(struct glu_session *s, unsigned plain, unsigned n)
{
	struct tess *t = s->priv;
	uint32_t tv = t->callback[plain + 6];
	bool data = tv != 0;
	if (!data)
		tv = t->callback[plain];
	struct glu_event *e = tv ? glu_event_add(s) : NULL;
	if (e) {
		e->tv = tv;
		e->n = n + data;
		e->a[n] = t->polygon;
	}
	return e;
}

static void host_begin(unsigned type, void *unused)
{
	(void)unused;
	struct glu_event *e = active ? callback_event(active, 0, 1) : NULL;
	if (e)
		e->a[0] = type;
}

static void host_vertex(void *data, void *unused)
{
	(void)unused;
	struct glu_event *e = active ? callback_event(active, 1, 1) : NULL;
	if (e) {
		e->a[0] = (uint32_t)(uintptr_t)data;
		e->refs = 1;
	}
}

static void host_end(void *unused)
{
	(void)unused;
	if (active)
		callback_event(active, 2, 0);
}

static void host_error(unsigned code, void *unused)
{
	(void)unused;
	struct glu_event *e = active ? callback_event(active, 3, 1) : NULL;
	if (e)
		e->a[0] = code;
}

static void host_edge_flag(unsigned char flag, void *unused)
{
	(void)unused;
	struct glu_event *e = active ? callback_event(active, 4, 1) : NULL;
	if (e)
		e->a[0] = flag;
}

static bool push_value(struct tess *t, uint32_t guest, int32_t combined, uint32_t *ref)
{
	if (t->values == t->value_capacity) {
		size_t n = t->value_capacity ? t->value_capacity * 2 : 64;
		struct value *v = realloc(t->value, n * sizeof *v);
		if (!v)
			return false;
		t->value = v;
		t->value_capacity = n;
	}
	t->value[t->values] = (struct value){ guest, combined };
	*ref = (uint32_t)++t->values;
	return true;
}

/* A new vertex: the program's combine callback is to say what its data is, so it's a result to come */
static void host_combine(double coords[3], void *data[4], float weight[4], void **out, void *unused)
{
	(void)unused;
	struct glu_session *s = active;
	struct tess *t = s ? s->priv : NULL;
	*out = data[0];
	if (!t)
		return;
	struct glu_event *e = callback_event(s, 5, 4);
	if (!e)
		return;
	if (t->combineds == t->combined_capacity) {
		size_t n = t->combined_capacity ? t->combined_capacity * 2 : 16;
		uint32_t *r = realloc(t->combined, n * sizeof *r);
		if (!r) {
			s->events--;
			return;
		}
		t->combined = r;
		t->combined_capacity = n;
	}
	uint32_t ref;
	if (!push_value(t, 0, (int32_t)t->combineds, &ref)) {
		s->events--;
		return;
	}
	t->combined[t->combineds] = 0;
	e->combine = true;
	e->result = t->combineds++;
	memcpy(e->coords, coords, sizeof e->coords);
	memcpy(e->weight, weight, sizeof e->weight);
	for (unsigned k = 0; k < 4; k++)
		e->a[k] = (uint32_t)(uintptr_t)data[k];
	*out = (void *)(uintptr_t)ref;
}

/* libtess's callbacks (by the pairs of GLU_TESS_BEGIN's order): its data versions are what it's given, whichever the program gave */
static void (*const host[6])(void) = {
	(void (*)(void))host_begin, (void (*)(void))host_vertex, (void (*)(void))host_end,
	(void (*)(void))host_error, (void (*)(void))host_edge_flag, (void (*)(void))host_combine,
};

static void sync_callbacks(struct tess *t)
{
	for (unsigned k = 0; k < 6; k++)
		blue_gluTessCallback(t->tess, GLU_TESS_BEGIN_DATA + k, t->callback[k] || t->callback[k + 6] ? host[k] : NULL);
}

/* An error as libtess would give it, outside of it */
static void tess_error(uint32_t code)
{
	host_error(code, NULL);
}

/* ---- tessellators ---------------------------------------------------------------------- */

bool glu_tess_new(struct glu_session *s)
{
	struct tess *t = calloc(1, sizeof *t);
	if (!t)
		return false;
	t->tess = blue_gluNewTess();
	if (!t->tess) {
		free(t);
		return false;
	}
	s->priv = t;
	return true;
}

void glu_tess_free(struct glu_session *s)
{
	struct tess *t = s->priv;
	if (!t)
		return;
	if (t->tess)
		blue_gluDeleteTess(t->tess);
	free(t->value);
	free(t->combined);
	free(t);
	s->priv = NULL;
}

/* gluTessProperty, as libtess does it but for a winding rule that isn't one (which it takes for a boundary) */
static void tess_property(struct opengl *o, struct glu_session *s, uint32_t which, double v)
{
	struct tess *t = s->priv;
	switch (which) {
	case GLU_TESS_WINDING_RULE:
		if (v != floor(v) || v < GLU_TESS_WINDING_ODD || v > GLU_TESS_WINDING_ABS_GEQ_TWO) {
			tess_error(GLU_INVALID_VALUE);
			return;
		}
		glu_set_word(o, s->at, T_WINDING, (uint32_t)v);
		break;
	case GLU_TESS_BOUNDARY_ONLY: glu_set_word(o, s->at, T_BOUNDARY, v != 0); break;
	case GLU_TESS_TOLERANCE: {
		uint64_t b;
		if (!(v >= 0 && v <= 1)) {
			tess_error(GLU_INVALID_VALUE);
			return;
		}
		memcpy(&b, &v, 8);
		put_be64(opengl_out(o, s->at + T_TOLERANCE, 8), b);
		break;
	}
	default:
		tess_error(GLU_INVALID_ENUM);
		return;
	}
	blue_gluTessProperty(t->tess, which, v);
}

/* The polygon begun: its vertices' data and combine callbacks' results are new, and its properties are the block's */
static void begin_polygon(struct opengl *o, struct glu_session *s, uint32_t polygon)
{
	struct tess *t = s->priv;
	double tolerance = 0;
	t->values = 0;
	t->combineds = 0;
	t->polygon = polygon;
	glu_doubles_in(o, s->at + T_TOLERANCE, &tolerance, 1);
	blue_gluTessProperty(t->tess, GLU_TESS_WINDING_RULE, glu_word(o, s->at, T_WINDING));
	blue_gluTessProperty(t->tess, GLU_TESS_BOUNDARY_ONLY, glu_word(o, s->at, T_BOUNDARY));
	blue_gluTessProperty(t->tess, GLU_TESS_TOLERANCE, tolerance);
	sync_callbacks(t);
	blue_gluTessBeginPolygon(t->tess, NULL);
}

void glu_tess_call(struct opengl *o, struct ndrv_call *c, unsigned fn, const union gl_arg *a)
{
	if (fn == U_gluGetTessProperty) {
		uint32_t t = glu_object(o, a[0].u, TESS_MAGIC, TESS_SIZE);
		double v = 0;
		if (t && a[1].u == GLU_TESS_WINDING_RULE)
			v = glu_word(o, t, T_WINDING);
		else if (t && a[1].u == GLU_TESS_BOUNDARY_ONLY)
			v = glu_word(o, t, T_BOUNDARY);
		else if (t && a[1].u == GLU_TESS_TOLERANCE)
			glu_doubles_in(o, t + T_TOLERANCE, &v, 1);
		glu_double_out(o, a[2].u, v);
		ndrv_finish(c, 0);
		return;
	}
	struct glu_session *s = glu_session(o, a[0].u, TESS_MAGIC, TESS_SIZE);
	struct tess *t = s ? s->priv : NULL;
	if (!t) {
		ndrv_finish(c, 0);
		return;
	}
	s->events = s->next = 0;
	active = s;
	switch (fn) {
	case U_gluTessProperty: tess_property(o, s, a[1].u, a[2].d); break;
	case U_gluTessCallback:
		if (a[1].u >= GLU_TESS_BEGIN && a[1].u < GLU_TESS_BEGIN + TESS_CALLBACKS) {
			t->callback[a[1].u - GLU_TESS_BEGIN] = a[2].u;
			sync_callbacks(t);
		} else {
			tess_error(GLU_INVALID_ENUM);
		}
		break;
	case U_gluTessNormal: blue_gluTessNormal(t->tess, a[1].d, a[2].d, a[3].d); break;
	case U_gluTessBeginPolygon: begin_polygon(o, s, a[1].u); break;
	case U_gluTessBeginContour: blue_gluTessBeginContour(t->tess); break;
	case U_gluTessEndContour: blue_gluTessEndContour(t->tess); break;
	case U_gluTessEndPolygon: blue_gluTessEndPolygon(t->tess); break;
	case U_gluTessVertex: {
		double coords[3];
		uint32_t ref = 0;
		if (glu_doubles_in(o, a[1].u, coords, 3)) {
			push_value(t, a[2].u, -1, &ref);
			blue_gluTessVertex(t->tess, coords, (void *)(uintptr_t)ref);
		}
		break;
	}
	case U_gluBeginPolygon:
		begin_polygon(o, s, 0);
		blue_gluTessBeginContour(t->tess);
		break;
	case U_gluNextContour:
		blue_gluTessEndContour(t->tess);
		blue_gluTessBeginContour(t->tess);
		break;
	default:                                /* (gluEndPolygon) */
		blue_gluTessEndContour(t->tess);
		blue_gluTessEndPolygon(t->tess);
		break;
	}
	active = NULL;
	glu_events_run(o, c, s);
}

/* ---- polygons in a plane, for NURBS surfaces' trims --------------------------------------- */

static _Thread_local struct glu_mesh *region;   /* (the one libtess is giving) */

static bool mesh_point(struct glu_mesh *m, double x, double y, size_t *at)
{
	if (m->points == m->point_capacity) {
		size_t n = m->point_capacity ? m->point_capacity * 2 : 64;
		double *p = realloc(m->point, n * 2 * sizeof *p);
		if (!p)
			return false;
		m->point = p;
		m->point_capacity = n;
	}
	m->point[2 * m->points] = x;
	m->point[2 * m->points + 1] = y;
	*at = m->points++;
	return true;
}

static void region_begin(unsigned mode)
{
	struct glu_mesh *m = region;
	if (m->primitives == m->primitive_capacity) {
		size_t n = m->primitive_capacity ? m->primitive_capacity * 2 : 16;
		struct glu_primitive *p = realloc(m->primitive, n * sizeof *p);
		if (!p)
			return;
		m->primitive = p;
		m->primitive_capacity = n;
	}
	m->primitive[m->primitives++] = (struct glu_primitive){ mode, m->indexes, 0 };
}

static void region_vertex(void *data)
{
	struct glu_mesh *m = region;
	if (!m->primitives)
		return;
	if (m->indexes == m->index_capacity) {
		size_t n = m->index_capacity ? m->index_capacity * 2 : 64;
		size_t *p = realloc(m->index, n * sizeof *p);
		if (!p)
			return;
		m->index = p;
		m->index_capacity = n;
	}
	m->index[m->indexes++] = (size_t)(uintptr_t)data - 1;
	m->primitive[m->primitives - 1].count++;
}

static void region_end(void)
{
}

/* (a new vertex's data is its own point's: where libtess says it is) */
static void region_combine(double coords[3], void *data[4], float weight[4], void **out)
{
	(void)data;
	(void)weight;
	size_t at;
	*out = mesh_point(region, coords[0], coords[1], &at) ? (void *)(uintptr_t)(at + 1) : NULL;
}

bool glu_tess_region(const struct glu_loop *loop, unsigned loops, unsigned winding, bool boundary, struct glu_mesh *out)
{
	memset(out, 0, sizeof *out);
	GLUtesselator *t = blue_gluNewTess();
	if (!t)
		return false;
	region = out;
	blue_gluTessCallback(t, GLU_TESS_BEGIN, (void (*)(void))region_begin);
	blue_gluTessCallback(t, GLU_TESS_VERTEX, (void (*)(void))region_vertex);
	blue_gluTessCallback(t, GLU_TESS_END, (void (*)(void))region_end);
	blue_gluTessCallback(t, GLU_TESS_COMBINE, (void (*)(void))region_combine);
	blue_gluTessProperty(t, GLU_TESS_WINDING_RULE, winding);
	blue_gluTessProperty(t, GLU_TESS_BOUNDARY_ONLY, boundary);
	blue_gluTessNormal(t, 0, 0, -1);
	/* (the input points first, so a vertex's data is its index + 1) */
	bool ok = true;
	for (unsigned k = 0; k < loops; k++)
		for (size_t j = 0; j < loop[k].count && ok; j++) {
			size_t at;
			ok = mesh_point(out, loop[k].point[2 * j], loop[k].point[2 * j + 1], &at);
		}
	size_t first = 0;
	blue_gluTessBeginPolygon(t, NULL);
	for (unsigned k = 0; k < loops && ok; k++) {
		blue_gluTessBeginContour(t);
		for (size_t j = 0; j < loop[k].count; j++) {
			double v[3] = { out->point[2 * (first + j)], out->point[2 * (first + j) + 1], 0 };
			blue_gluTessVertex(t, v, (void *)(uintptr_t)(first + j + 1));
		}
		first += loop[k].count;
		blue_gluTessEndContour(t);
	}
	blue_gluTessEndPolygon(t);
	blue_gluDeleteTess(t);
	region = NULL;
	return ok;
}

void glu_mesh_free(struct glu_mesh *m)
{
	free(m->point);
	free(m->index);
	free(m->primitive);
	memset(m, 0, sizeof *m);
}
