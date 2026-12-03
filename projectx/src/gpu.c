/* GPU picture shaders: draws the game picture with an OpenGL fragment shader on top of SDL's OpenGL renderer.
   Shaders (own designs): sharp bilinear (clean non-integer scaling), CRT (scanlines, beam width that follows
   brightness, aperture mask), CRT curved (adds screen curvature and a soft vignette).
   No GL headers or loaders needed: the few functions used are fetched through SDL. If anything fails, the
   caller falls back to the normal SDL drawing. */
#ifdef RI_SDL_STUB
#include "sdl_stub.h"
#else
#include <SDL.h>
#endif
#include <stdio.h>
#include <string.h>
#include "gpu.h"

#if defined(_WIN32)
#define GLAPI __stdcall
#else
#define GLAPI
#endif
typedef unsigned int GLuint; typedef int GLint; typedef unsigned int GLenum; typedef float GLfloat; typedef char GLchar;
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_CURRENT_PROGRAM 0x8B8D
#define GL_VIEWPORT 0x0BA2
#define GL_BLEND 0x0BE2
#define GL_SCISSOR_TEST 0x0C11
#define GL_TRIANGLE_STRIP 0x0005
#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_LINEAR 0x2601
#define GL_NEAREST 0x2600

static GLuint (GLAPI *glCreateShader_)(GLenum);
static void (GLAPI *glShaderSource_)(GLuint, int, const GLchar *const *, const GLint *);
static void (GLAPI *glCompileShader_)(GLuint);
static void (GLAPI *glGetShaderiv_)(GLuint, GLenum, GLint *);
static void (GLAPI *glGetShaderInfoLog_)(GLuint, int, int *, GLchar *);
static GLuint (GLAPI *glCreateProgram_)(void);
static void (GLAPI *glAttachShader_)(GLuint, GLuint);
static void (GLAPI *glLinkProgram_)(GLuint);
static void (GLAPI *glGetProgramiv_)(GLuint, GLenum, GLint *);
static void (GLAPI *glUseProgram_)(GLuint);
static GLint (GLAPI *glGetUniformLocation_)(GLuint, const GLchar *);
static void (GLAPI *glUniform1i_)(GLint, GLint);
static void (GLAPI *glUniform2f_)(GLint, GLfloat, GLfloat);
static void (GLAPI *glGetIntegerv_)(GLenum, GLint *);
static unsigned char (GLAPI *glIsEnabled_)(GLenum);
static void (GLAPI *glEnable_)(GLenum);
static void (GLAPI *glDisable_)(GLenum);
static void (GLAPI *glViewport_)(GLint, GLint, int, int);
static void (GLAPI *glBegin_)(GLenum);
static void (GLAPI *glEnd_)(void);
static void (GLAPI *glTexCoord2f_)(GLfloat, GLfloat);
static void (GLAPI *glVertex2f_)(GLfloat, GLfloat);
static void (GLAPI *glTexParameteri_)(GLenum, GLenum, GLint);

static const char *VS =
    "varying vec2 uv;\n"
    "void main() { uv = gl_MultiTexCoord0.xy; gl_Position = gl_Vertex; }\n";

static const char *FS =
    "uniform sampler2D tex;\n"
    "uniform vec2 texsize;   /* texture pixels */\n"
    "uniform vec2 uvmax;     /* texture coordinate of the far corner */\n"
    "uniform vec2 outsize;   /* picture size on screen, pixels */\n"
    "uniform int mode;       /* 1 sharp bilinear, 2 CRT, 3 CRT curved */\n"
    "varying vec2 uv;\n"
    "vec3 sharp(vec2 p) {    /* p in 0..1: nearest-looking pixels with smooth (anti-aliased) edges */\n"
    "    vec2 t = p * texsize;\n"
    "    vec2 sc = max(floor(outsize / texsize), vec2(1.0));\n"
    "    vec2 c = fract(t) - 0.5;\n"
    "    vec2 r = 0.5 - 0.5 / sc;\n"
    "    vec2 f = (c - clamp(c, -r, r)) * sc + 0.5;\n"
    "    return texture2D(tex, (floor(t) + f) / texsize * uvmax).rgb;\n"
    "}\n"
    "void main() {\n"
    "    vec2 p = uv / uvmax;\n"
    "    if (mode == 1) { gl_FragColor = vec4(sharp(p), 1.0); return; }\n"
    "    float vig = 1.0;\n"
    "    if (mode == 3) {\n"
    "        vec2 c = p * 2.0 - 1.0;\n"
    "        c *= 1.0 + vec2(0.035, 0.055) * (c.yx * c.yx);\n"
    "        p = c * 0.5 + 0.5;\n"
    "        if (p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0) { gl_FragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
    "        vec2 e = min(p, 1.0 - p) * outsize;\n"
    "        vig = clamp(min(e.x, e.y) / 12.0, 0.0, 1.0) * (1.0 - 0.18 * dot(c, c));\n"
    "    }\n"
    "    /* 256 picture lines: the beam is centred on each line and wider when brighter */\n"
    "    float lines = 256.0;\n"
    "    float ly = p.y * lines;\n"
    "    float y0 = floor(ly) + 0.5;\n"
    "    vec3 a = sharp(vec2(p.x, y0 / lines));\n"
    "    vec3 b = sharp(vec2(p.x, (y0 + (ly > y0 ? 1.0 : -1.0)) / lines));\n"
    "    float da = abs(ly - y0), db = 1.0 - da;\n"
    "    vec3 wa = mix(vec3(9.0), vec3(3.5), a), wb = mix(vec3(9.0), vec3(3.5), b);\n"
    "    vec3 col = a * exp(-da * da * wa * 2.0) + b * exp(-db * db * wb * 2.0);\n"
    "    col *= 1.55;\n"
    "    float m = mod(gl_FragCoord.x, 3.0);\n"
    "    vec3 mask = m < 1.0 ? vec3(1.12, 0.88, 0.88) : m < 2.0 ? vec3(0.88, 1.12, 0.88) : vec3(0.88, 0.88, 1.12);\n"
    "    col *= mask * vig;\n"
    "    gl_FragColor = vec4(pow(col, vec3(0.95)), 1.0);\n"
    "}\n";

static GLuint prog; static GLint u_tex, u_texsize, u_uvmax, u_outsize, u_mode;
static int ready = -1;

#define LOAD(f) (*(void **)&f##_ = SDL_GL_GetProcAddress(#f)) != NULL
static GLuint compile(GLenum type, const char *src, char *log, int logn) {
    GLuint s = glCreateShader_(type); GLint ok = 0;
    glShaderSource_(s, 1, &src, NULL); glCompileShader_(s); glGetShaderiv_(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { glGetShaderInfoLog_(s, logn, NULL, log); return 0; }
    return s;
}

int gpu_init(SDL_Renderer *ren, char *err, int errn) {
    if (ready >= 0) return ready;
    ready = 0;
    SDL_RendererInfo info;
    if (SDL_GetRendererInfo(ren, &info) || strcmp(info.name, "opengl")) { snprintf(err, (size_t)errn, "renderer is %s, not opengl", info.name); return 0; }
    if (!(LOAD(glCreateShader) && LOAD(glShaderSource) && LOAD(glCompileShader) && LOAD(glGetShaderiv) && LOAD(glGetShaderInfoLog) &&
          LOAD(glCreateProgram) && LOAD(glAttachShader) && LOAD(glLinkProgram) && LOAD(glGetProgramiv) && LOAD(glUseProgram) &&
          LOAD(glGetUniformLocation) && LOAD(glUniform1i) && LOAD(glUniform2f) && LOAD(glGetIntegerv) && LOAD(glIsEnabled) &&
          LOAD(glEnable) && LOAD(glDisable) && LOAD(glViewport) && LOAD(glBegin) && LOAD(glEnd) && LOAD(glTexCoord2f) &&
          LOAD(glVertex2f) && LOAD(glTexParameteri))) { snprintf(err, (size_t)errn, "OpenGL 2 functions not available"); return 0; }
    GLuint vs = compile(GL_VERTEX_SHADER, VS, err, errn); if (!vs) return 0;
    GLuint fs = compile(GL_FRAGMENT_SHADER, FS, err, errn); if (!fs) return 0;
    prog = glCreateProgram_(); glAttachShader_(prog, vs); glAttachShader_(prog, fs); glLinkProgram_(prog);
    GLint ok = 0; glGetProgramiv_(prog, GL_LINK_STATUS, &ok);
    if (!ok) { snprintf(err, (size_t)errn, "shader link failed"); return 0; }
    u_tex = glGetUniformLocation_(prog, "tex"); u_texsize = glGetUniformLocation_(prog, "texsize");
    u_uvmax = glGetUniformLocation_(prog, "uvmax"); u_outsize = glGetUniformLocation_(prog, "outsize");
    u_mode = glGetUniformLocation_(prog, "mode");
    ready = 1;
    return 1;
}

int gpu_draw(SDL_Renderer *ren, SDL_Texture *tex, int tex_w, int tex_h, SDL_Rect dst, int mode) {
    if (ready != 1 || mode <= 0) return 0;
    int ow, oh; SDL_GetRendererOutputSize(ren, &ow, &oh);
    SDL_RenderFlush(ren);                                    /* everything SDL queued goes first */
    float tw = 1, th = 1;
    if (SDL_GL_BindTexture(tex, &tw, &th)) return 0;
    if (tw > 1.5f || th > 1.5f) { SDL_GL_UnbindTexture(tex); return 0; }   /* rectangle textures: not handled */
    GLint vp[4], old_prog = 0; glGetIntegerv_(GL_VIEWPORT, vp); glGetIntegerv_(GL_CURRENT_PROGRAM, &old_prog);
    unsigned char blend = glIsEnabled_(GL_BLEND), scis = glIsEnabled_(GL_SCISSOR_TEST);
    glDisable_(GL_BLEND); glDisable_(GL_SCISSOR_TEST);
    glTexParameteri_(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri_(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glViewport_(dst.x, oh - (dst.y + dst.h), dst.w, dst.h);
    glUseProgram_(prog);
    glUniform1i_(u_tex, 0); glUniform2f_(u_texsize, (float)tex_w, (float)tex_h); glUniform2f_(u_uvmax, tw, th);
    glUniform2f_(u_outsize, (float)dst.w, (float)dst.h); glUniform1i_(u_mode, mode);
    glBegin_(GL_TRIANGLE_STRIP);
    glTexCoord2f_(0, th); glVertex2f_(-1, -1);
    glTexCoord2f_(tw, th); glVertex2f_(1, -1);
    glTexCoord2f_(0, 0); glVertex2f_(-1, 1);
    glTexCoord2f_(tw, 0); glVertex2f_(1, 1);
    glEnd_();
    glUseProgram_((GLuint)old_prog);
    glViewport_(vp[0], vp[1], vp[2], vp[3]);
    if (blend) glEnable_(GL_BLEND); if (scis) glEnable_(GL_SCISSOR_TEST);
    SDL_GL_UnbindTexture(tex);
    return 1;
}
