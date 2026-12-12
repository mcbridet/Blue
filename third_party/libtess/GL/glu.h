/*
 * What libtess (SGI's GLU tessellator, here unchanged) takes from GL/glu.h:
 * its types, the numbers it uses and its entry points, which are renamed
 * (blue_gluNewTess and so on) so they can't meet a libGLU Blue loads. Blue's
 * own, not SGI's; src/glutess.c calls them.
 */
#ifndef BLUE_LIBTESS_GLU_H
#define BLUE_LIBTESS_GLU_H

#ifndef GLAPIENTRY
#define GLAPIENTRY
#endif

typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef int GLint;
typedef unsigned int GLuint;
typedef float GLfloat;
typedef double GLdouble;

#define GL_FALSE 0
#define GL_TRUE 1
#define GL_LINE_LOOP 0x0002
#define GL_TRIANGLES 0x0004
#define GL_TRIANGLE_STRIP 0x0005
#define GL_TRIANGLE_FAN 0x0006

#define GLU_INVALID_ENUM 100900
#define GLU_INVALID_VALUE 100901
#define GLU_OUT_OF_MEMORY 100902

#define GLU_TESS_BEGIN 100100
#define GLU_TESS_VERTEX 100101
#define GLU_TESS_END 100102
#define GLU_TESS_ERROR 100103
#define GLU_TESS_EDGE_FLAG 100104
#define GLU_TESS_COMBINE 100105
#define GLU_TESS_BEGIN_DATA 100106
#define GLU_TESS_VERTEX_DATA 100107
#define GLU_TESS_END_DATA 100108
#define GLU_TESS_ERROR_DATA 100109
#define GLU_TESS_EDGE_FLAG_DATA 100110
#define GLU_TESS_COMBINE_DATA 100111

#define GLU_TESS_WINDING_ODD 100130
#define GLU_TESS_WINDING_NONZERO 100131
#define GLU_TESS_WINDING_POSITIVE 100132
#define GLU_TESS_WINDING_NEGATIVE 100133
#define GLU_TESS_WINDING_ABS_GEQ_TWO 100134
#define GLU_TESS_WINDING_RULE 100140
#define GLU_TESS_BOUNDARY_ONLY 100141
#define GLU_TESS_TOLERANCE 100142

#define GLU_TESS_MISSING_BEGIN_POLYGON 100151
#define GLU_TESS_MISSING_BEGIN_CONTOUR 100152
#define GLU_TESS_MISSING_END_POLYGON 100153
#define GLU_TESS_MISSING_END_CONTOUR 100154
#define GLU_TESS_COORD_TOO_LARGE 100155
#define GLU_TESS_NEED_COMBINE_CALLBACK 100156

#define GLU_TESS_MAX_COORD 1.0e150

typedef struct GLUtesselator GLUtesselator;
typedef struct GLUmesh GLUmesh;
typedef void (*_GLUfuncptr)(void);

#define gluNewTess blue_gluNewTess
#define gluDeleteTess blue_gluDeleteTess
#define gluTessProperty blue_gluTessProperty
#define gluGetTessProperty blue_gluGetTessProperty
#define gluTessNormal blue_gluTessNormal
#define gluTessCallback blue_gluTessCallback
#define gluTessVertex blue_gluTessVertex
#define gluTessBeginPolygon blue_gluTessBeginPolygon
#define gluTessBeginContour blue_gluTessBeginContour
#define gluTessEndContour blue_gluTessEndContour
#define gluTessEndPolygon blue_gluTessEndPolygon
#define gluBeginPolygon blue_gluBeginPolygon
#define gluNextContour blue_gluNextContour
#define gluEndPolygon blue_gluEndPolygon
#define gluDeleteMesh blue_gluDeleteMesh

#ifdef __cplusplus
extern "C" {
#endif

GLUtesselator *gluNewTess(void);
void gluDeleteTess(GLUtesselator *tess);
void gluTessProperty(GLUtesselator *tess, GLenum which, GLdouble value);
void gluGetTessProperty(GLUtesselator *tess, GLenum which, GLdouble *value);
void gluTessNormal(GLUtesselator *tess, GLdouble x, GLdouble y, GLdouble z);
void gluTessCallback(GLUtesselator *tess, GLenum which, _GLUfuncptr fn);
void gluTessVertex(GLUtesselator *tess, GLdouble *coords, void *data);
void gluTessBeginPolygon(GLUtesselator *tess, void *data);
void gluTessBeginContour(GLUtesselator *tess);
void gluTessEndContour(GLUtesselator *tess);
void gluTessEndPolygon(GLUtesselator *tess);
void gluBeginPolygon(GLUtesselator *tess);
void gluNextContour(GLUtesselator *tess, GLenum type);
void gluEndPolygon(GLUtesselator *tess);
void gluDeleteMesh(GLUmesh *mesh);

#ifdef __cplusplus
}
#endif

#endif
