/*
 * OpenGLUtility's parts: glu.c's objects, calls and gl helpers, which
 * glutess.c (tessellators, and the callouts they and NURBS renderers make)
 * and glunurbs.c (NURBS renderers) build on.
 */
#ifndef BLUE_GLU_INT_H
#define BLUE_GLU_INT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "glu.h"
#include "opengl_table.h"

/* gl's functions and glu's, by name (opengl_table.h's order) */
enum {
#define X(name, result, args, offset) G_##name,
	OPENGL_LIBRARY_FUNCTIONS(X)
#undef X
};
enum {
#define X(name, result, args, offset) U_##name,
	OPENGL_UTILITY_FUNCTIONS(X)
#undef X
	U_FUNCTIONS
};

/*
 * Quadrics, tessellators and NURBS renderers: blocks the program's
 * NewPtrClear made, a magic word first (see glu.c's objects). A tessellator
 * or NURBS renderer has a session, kept on the host (below), whose slot
 * and serial its block holds.
 */
#define QUADRIC_MAGIC 0x73795175u       /* 'syQu' */
#define TESS_MAGIC 0x73795473u          /* 'syTs' */
#define NURBS_MAGIC 0x73794E75u         /* 'syNu' */
enum { NURBS_PROPERTIES = 8 };
enum { Q_STYLE = 4, Q_NORMALS = 8, Q_ORIENTATION = 12, Q_TEXTURE = 16, Q_ERROR = 20, QUADRIC_SIZE = 24 };
/* (a tessellator's scratch is where its combine callback's arguments are put: its coordinates, the four vertices'
 * data, the weights, and where the new vertex's data goes) */
enum { T_WINDING = 4, T_BOUNDARY = 8, T_TOLERANCE = 16, T_SLOT = 24, T_SERIAL = 28, T_COORDS = 32, T_DATA = 56,
       T_WEIGHT = 72, T_OUT = 88, TESS_SIZE = 96 };
enum { N_PROPERTY = 4, N_ERROR = N_PROPERTY + 4 * NURBS_PROPERTIES, N_SLOT = N_ERROR + 4, N_SERIAL = N_SLOT + 4,
       NURBS_SIZE = N_SERIAL + 4 };

/* What a call waits for (state word 0; 1: what's being made, or a session's slot, 2: its serial) */
enum { STEP_NONE, STEP_NEW, STEP_DONE, STEP_EVENTS };

/* An object of this kind's address (0 if `at` isn't one), and a word of one */
uint32_t glu_object(struct opengl *o, uint32_t at, uint32_t magic, uint32_t size);
uint32_t glu_word(struct opengl *o, uint32_t at, unsigned offset);
void glu_set_word(struct opengl *o, uint32_t at, unsigned offset, uint32_t v);

/* Big-endian doubles from the program's memory (false if they aren't there), and one to it */
bool glu_doubles_in(struct opengl *o, uint32_t at, double *v, unsigned n);
void glu_double_out(struct opengl *o, uint32_t at, double v);

/* The gl calls glu makes, to a context (NULL: none: nothing is done) */
struct draw {
	struct opengl *o;
	struct opengl_context *x;
};
void glu_begin(const struct draw *d, uint32_t mode);
void glu_end(const struct draw *d);
void glu_vertex(const struct draw *d, float x, float y, float z);
void glu_normal(const struct draw *d, float x, float y, float z);

/*
 * ---- sessions and the callouts they make ----
 *
 * What a tessellator or NURBS renderer keeps between calls is on the host
 * (a session, found from its block's slot and serial, dropped with the
 * block). What its calls make the program do (a callback called, in order)
 * is queued in its events, and a call that has some makes them one at a
 * time as callouts, and finishes when there are no more.
 */
enum { GLU_SESSIONS = 64, GLU_EVENT_ARGS = 5 };

struct glu_event {
	uint32_t tv;                    /* the callback (a TVector) */
	uint32_t a[GLU_EVENT_ARGS];
	unsigned n;                     /* its arguments */
	unsigned refs;                  /* bit k: a[k] is a tessellator's vertex data (see glutess.c), not yet known */
	bool combine;                   /* a combine callback: coords, weight, a[0..3] refs, result's index; then a[4] */
	double coords[3];
	float weight[4];
	size_t result;
};

struct glu_session {
	uint32_t serial, slot, at, magic;       /* (at: its block) */
	struct glu_event *event;
	size_t events, capacity, next;
	void *priv;                             /* glutess.c's or glunurbs.c's */
};

struct glu_state {
	struct glu_session *session[GLU_SESSIONS];
	uint32_t serial;
};

/* The session of the tessellator or NURBS renderer at `at` (made if it has none); NULL if it isn't one */
struct glu_session *glu_session(struct opengl *o, uint32_t at, uint32_t magic, uint32_t size);
void glu_session_drop(struct opengl *o, uint32_t at, uint32_t magic, uint32_t size);

/* An event for the session's call to make (NULL if there's no room) */
struct glu_event *glu_event_add(struct glu_session *s);

/* An error callback's event, if it has one: the code is its argument */
void glu_error_event(struct glu_session *s, uint32_t callback, uint32_t code);

/* The first callout of a call's session, or the call's end if there are none; and the next, as a callout returns */
void glu_events_run(struct opengl *o, struct ndrv_call *c, struct glu_session *s);
void glu_events_resume(struct opengl *o, struct ndrv_call *c);

/* Tessellators (glutess.c): their session's host side made and freed, and a call to one */
bool glu_tess_new(struct glu_session *s);
void glu_tess_free(struct glu_session *s);
void glu_tess_call(struct opengl *o, struct ndrv_call *c, unsigned fn, const union gl_arg *a);

/*
 * A polygon in a plane (z = 0) tessellated for a NURBS surface's trims: contours of (x, y) points, and what
 * the winding rule (a GLU_TESS_WINDING_ number) or boundaries only gives of them. The output is primitives
 * (GL_TRIANGLES, GL_TRIANGLE_FAN, GL_TRIANGLE_STRIP, or GL_LINE_LOOP for boundaries), each a run of
 * points' indexes, clockwise seen from +z (counter-clockwise from -z, the normal given to libtess).
 */
struct glu_loop {
	const double *point;            /* x, y, x, y, ... */
	size_t count;
};
struct glu_mesh {
	double *point;                  /* x, y, x, y, ... */
	size_t points, point_capacity;
	size_t *index;
	size_t indexes, index_capacity;
	struct glu_primitive {
		uint32_t mode;
		size_t first, count;    /* in `index` */
	} *primitive;
	size_t primitives, primitive_capacity;
};
bool glu_tess_region(const struct glu_loop *loop, unsigned loops, unsigned winding, bool boundary, struct glu_mesh *out);
void glu_mesh_free(struct glu_mesh *m);

/* NURBS renderers (glunurbs.c) */
bool glu_nurbs_new(struct glu_session *s);
void glu_nurbs_free(struct glu_session *s);
void glu_nurbs_call(struct opengl *o, struct opengl_context *x, struct ndrv_call *c, unsigned fn,
		    const union gl_arg *a);

#endif
