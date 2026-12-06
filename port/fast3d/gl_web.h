/**
 * Browser (Emscripten / WebGL2) stand-in for glad/glad.h.
 *
 * glad resolves desktop GL entry points at runtime through
 * SDL_GL_GetProcAddress; under WebGL some come back NULL and the renderer
 * crashes on the first one it calls. WebGL2 is OpenGL ES 3.0, and Emscripten
 * links every ES3 function directly, so this header includes <GLES3/gl3.h>
 * and supplies the few glad-specific names fast3d uses:
 *  - GLVersion and the GLAD_GL_* extension flags (mutable, as glad's are:
 *    gfx_opengl.cpp writes some of them);
 *  - glad_gl* function-pointer variables for the framebuffer calls that
 *    gfx_opengl.cpp tests and reassigns (the *EXT forms are NULL);
 *  - NULL pointers for desktop/GLES 3.1 functions WebGL2 lacks
 *    (multisample textures, KHR_debug), which fast3d already tests for NULL;
 *  - glDepthRange (double) mapped to glDepthRangef;
 *  - gladLoadGLLoader as a no-op that succeeds.
 * Each including translation unit gets its own copies (static); only
 * gfx_opengl.cpp reads them.
 */
#ifndef PORT_GL_WEB_H
#define PORT_GL_WEB_H

#include <stddef.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#ifndef APIENTRY
#define APIENTRY
#endif

/* constants WebGL2 / ES 3.0 do not define (only used behind feature tests) */
#ifndef GL_DEPTH_CLAMP
#define GL_DEPTH_CLAMP 0x864F
#endif
#ifndef GL_MIRROR_CLAMP_TO_EDGE
#define GL_MIRROR_CLAMP_TO_EDGE 0x8743
#endif
#ifndef GL_TEXTURE_2D_MULTISAMPLE
#define GL_TEXTURE_2D_MULTISAMPLE 0x9100
#endif
#ifndef GL_MAX_COLOR_TEXTURE_SAMPLES
#define GL_MAX_COLOR_TEXTURE_SAMPLES 0x910E
#endif
#ifndef GL_DEBUG_OUTPUT
#define GL_DEBUG_OUTPUT 0x92E0
#endif
#ifndef GL_DEBUG_SOURCE_API
#define GL_DEBUG_SOURCE_API 0x8246
#endif
#ifndef GL_DEBUG_TYPE_OTHER
#define GL_DEBUG_TYPE_OTHER 0x8251
#endif

struct gladGLversionStruct { int major; int minor; };
static struct gladGLversionStruct GLVersion = { 3, 0 };

static int GLAD_GL_ARB_depth_clamp = 0;
static int GLAD_GL_EXT_depth_clamp = 0;
static int GLAD_GL_NV_depth_clamp = 0;
static int GLAD_GL_ARB_texture_mirror_clamp_to_edge = 0;
static int GLAD_GL_EXT_texture_mirror_clamp_to_edge = 0;
static int GLAD_GL_ARB_framebuffer_object = 1; /* core in ES 3.0 */
static int GLAD_GL_EXT_framebuffer_object = 1;
static int GLAD_GL_EXT_framebuffer_blit = 1;
static int GLAD_GL_EXT_framebuffer_multisample = 1;
static int GLAD_GL_EXT_gpu_shader4 = 0;
static int GLAD_GL_KHR_debug = 0;

/* framebuffer entry points as glad-style pointers (tested and reassigned) */
static PFNGLGENFRAMEBUFFERSPROC glad_glGenFramebuffers = glGenFramebuffers;
static PFNGLGENRENDERBUFFERSPROC glad_glGenRenderbuffers = glGenRenderbuffers;
static PFNGLDELETEFRAMEBUFFERSPROC glad_glDeleteFramebuffers = glDeleteFramebuffers;
static PFNGLDELETERENDERBUFFERSPROC glad_glDeleteRenderbuffers = glDeleteRenderbuffers;
static PFNGLBINDFRAMEBUFFERPROC glad_glBindFramebuffer = glBindFramebuffer;
static PFNGLBINDRENDERBUFFERPROC glad_glBindRenderbuffer = glBindRenderbuffer;
static PFNGLFRAMEBUFFERRENDERBUFFERPROC glad_glFramebufferRenderbuffer = glFramebufferRenderbuffer;
static PFNGLFRAMEBUFFERTEXTURE2DPROC glad_glFramebufferTexture2D = glFramebufferTexture2D;
static PFNGLRENDERBUFFERSTORAGEPROC glad_glRenderbufferStorage = glRenderbufferStorage;
static PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC glad_glRenderbufferStorageMultisample = glRenderbufferStorageMultisample;
static PFNGLBLITFRAMEBUFFERPROC glad_glBlitFramebuffer = glBlitFramebuffer;
static PFNGLGENFRAMEBUFFERSPROC glad_glGenFramebuffersEXT = NULL;
static PFNGLGENRENDERBUFFERSPROC glad_glGenRenderbuffersEXT = NULL;
static PFNGLDELETEFRAMEBUFFERSPROC glad_glDeleteFramebuffersEXT = NULL;
static PFNGLDELETERENDERBUFFERSPROC glad_glDeleteRenderbuffersEXT = NULL;
static PFNGLBINDFRAMEBUFFERPROC glad_glBindFramebufferEXT = NULL;
static PFNGLBINDRENDERBUFFERPROC glad_glBindRenderbufferEXT = NULL;
static PFNGLFRAMEBUFFERRENDERBUFFERPROC glad_glFramebufferRenderbufferEXT = NULL;
static PFNGLFRAMEBUFFERTEXTURE2DPROC glad_glFramebufferTexture2DEXT = NULL;
static PFNGLRENDERBUFFERSTORAGEPROC glad_glRenderbufferStorageEXT = NULL;
static PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC glad_glRenderbufferStorageMultisampleEXT = NULL;
static PFNGLBLITFRAMEBUFFERPROC glad_glBlitFramebufferEXT = NULL;

/* not in WebGL2: NULL, which fast3d checks before every call */
typedef void (APIENTRY *PORTPFNGLTEXIMAGE2DMULTISAMPLE)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLboolean);
typedef void (APIENTRY *PORTGLDEBUGPROC)(GLenum, GLenum, GLuint, GLenum, GLsizei, const GLchar *, const void *);
typedef void (APIENTRY *PORTPFNGLDEBUGMESSAGECONTROL)(GLenum, GLenum, GLenum, GLsizei, const GLuint *, GLboolean);
typedef void (APIENTRY *PORTPFNGLDEBUGMESSAGECALLBACK)(PORTGLDEBUGPROC, const void *);
static PORTPFNGLTEXIMAGE2DMULTISAMPLE glTexImage2DMultisample = NULL;
static PORTPFNGLDEBUGMESSAGECONTROL glDebugMessageControl = NULL;
static PORTPFNGLDEBUGMESSAGECALLBACK glDebugMessageCallback = NULL;

/* desktop double-precision form */
#define glDepthRange(n, f) glDepthRangef((GLfloat) (n), (GLfloat) (f))

/* nothing to load: every ES3 function is linked directly */
#define gladLoadGLLoader(loader) ((void) (loader), 1)

#endif /* PORT_GL_WEB_H */
