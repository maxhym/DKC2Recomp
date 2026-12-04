/* Android presenter: the same interface as desktop_present_sdl.c, drawn with
 * OpenGL ES 2 (phones have no desktop OpenGL). The frame is letterboxed as on
 * the desktop, the HD character over it, then the touch pad and the in-game
 * menu. The reconstruct upscaler and the CRT display are desktop-only. */
#include "desktop_present_sdl.h"

#include "android_touch.h"
#include "desktop_launcher.h"
#include "desktop_viewport.h"

#include <SDL.h>
#include <GLES2/gl2.h>

#include <stdio.h>
#include <string.h>

static GLuint s_program;
static GLint s_attr_pos = -1;
static GLint s_attr_uv = -1;
static GLint s_uniform_source = -1;
static GLint s_uniform_tint = -1;
static GLint s_uniform_swap = -1;

/* The HD character drawn over the game image (dkc2_sprite_overlay.h). */
static Dkc2OverlaySpriteSource s_sprite_source;
static GLuint s_sprite_textures[2];
static uint32_t s_sprite_serials[2];

void Dkc2GlPipelineSetSpriteSource(Dkc2OverlaySpriteSource source) {
  s_sprite_source = source;
}

bool Dkc2GlPipelineCrtAvailable(const Dkc2SdlPresenter *presenter) {
  (void)presenter;
  return false;
}

static void SetError(char *error, size_t capacity, const char *message) {
  if (error && capacity) (void)snprintf(error, capacity, "%s", message);
}

static GLuint Compile(GLenum kind, const char *source) {
  GLuint shader = glCreateShader(kind);
  glShaderSource(shader, 1, &source, NULL);
  glCompileShader(shader);
  GLint ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}

static bool BuildProgram(void) {
  /* The frame arrives as BGRA bytes and is uploaded as RGBA (GL_BGRA is an
   * optional extension on ES 2): the shader swaps red and blue back. The
   * HD sprites are straight RGBA, blended, tinted by the SNES brightness. */
  static const char *kVertex =
      "attribute vec2 pos;\n"
      "attribute vec2 uv;\n"
      "varying vec2 v_uv;\n"
      "void main() { v_uv = uv; gl_Position = vec4(pos, 0.0, 1.0); }\n";
  static const char *kFragment =
      "precision mediump float;\n"
      "uniform sampler2D source;\n"
      "uniform vec3 tint;\n"
      "uniform float swap;\n"
      "varying vec2 v_uv;\n"
      "void main() {\n"
      "  vec4 c = texture2D(source, v_uv);\n"
      "  vec3 rgb = mix(c.rgb, c.bgr, swap);\n"
      "  gl_FragColor = vec4(rgb * tint, mix(c.a, 1.0, swap));\n"
      "}\n";
  GLuint vs = Compile(GL_VERTEX_SHADER, kVertex);
  GLuint fs = Compile(GL_FRAGMENT_SHADER, kFragment);
  if (!vs || !fs) return false;
  s_program = glCreateProgram();
  glAttachShader(s_program, vs);
  glAttachShader(s_program, fs);
  glLinkProgram(s_program);
  glDeleteShader(vs);
  glDeleteShader(fs);
  GLint ok = 0;
  glGetProgramiv(s_program, GL_LINK_STATUS, &ok);
  if (!ok) {
    glDeleteProgram(s_program);
    s_program = 0;
    return false;
  }
  s_attr_pos = glGetAttribLocation(s_program, "pos");
  s_attr_uv = glGetAttribLocation(s_program, "uv");
  s_uniform_source = glGetUniformLocation(s_program, "source");
  s_uniform_tint = glGetUniformLocation(s_program, "tint");
  s_uniform_swap = glGetUniformLocation(s_program, "swap");
  return true;
}

/* Draws the bound texture over a rectangle in clip space (x0,y0 top-left). */
static void DrawQuad(float x0, float y0, float x1, float y1, float tint,
                     bool game_frame) {
  const float quad[16] = {x0, y1, 0.0f, 1.0f, x1, y1, 1.0f, 1.0f,
                          x0, y0, 0.0f, 0.0f, x1, y0, 1.0f, 0.0f};
  glUseProgram(s_program);
  glUniform1i(s_uniform_source, 0);
  glUniform3f(s_uniform_tint, tint, tint, tint);
  glUniform1f(s_uniform_swap, game_frame ? 1.0f : 0.0f);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glEnableVertexAttribArray((GLuint)s_attr_pos);
  glEnableVertexAttribArray((GLuint)s_attr_uv);
  glVertexAttribPointer((GLuint)s_attr_pos, 2, GL_FLOAT, GL_FALSE,
                        4 * sizeof(float), quad);
  glVertexAttribPointer((GLuint)s_attr_uv, 2, GL_FLOAT, GL_FALSE,
                        4 * sizeof(float), quad + 2);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glDisableVertexAttribArray((GLuint)s_attr_pos);
  glDisableVertexAttribArray((GLuint)s_attr_uv);
  glUseProgram(0);
}

/* The HD sprites, in the game's viewport, after the game image. Pixels the
 * game's layers cover were made transparent by the producer, so plain alpha
 * blending keeps scenery and the HUD in front. */
static void DrawSprites(int source_width, int source_height) {
  if (!s_sprite_source) return;
  const Dkc2OverlaySprite *sprites = NULL;
  int count = s_sprite_source(&sprites);
  if (count <= 0 || !sprites) return;
  if (count > 2) count = 2;
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  for (int i = 0; i < count; ++i) {
    const Dkc2OverlaySprite *sprite = &sprites[i];
    if (!sprite->rgba || sprite->width <= 0 || sprite->height <= 0) continue;
    if (!s_sprite_textures[i]) {
      glGenTextures(1, &s_sprite_textures[i]);
      s_sprite_serials[i] = 0;
    }
    glBindTexture(GL_TEXTURE_2D, s_sprite_textures[i]);
    if (s_sprite_serials[i] != sprite->serial) {
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, sprite->width, sprite->height,
                   0, GL_RGBA, GL_UNSIGNED_BYTE, sprite->rgba);
      s_sprite_serials[i] = sprite->serial;
    }
    const float x0 = -1.0f + 2.0f * sprite->x / (float)source_width;
    const float x1 =
        -1.0f + 2.0f * (sprite->x + sprite->w) / (float)source_width;
    const float y0 = 1.0f - 2.0f * sprite->y / (float)source_height;
    const float y1 =
        1.0f - 2.0f * (sprite->y + sprite->h) / (float)source_height;
    DrawQuad(x0, y0, x1, y1, sprite->brightness, false);
  }
  glDisable(GL_BLEND);
}

bool Dkc2SdlPresenterInit(Dkc2SdlPresenter *presenter, int window_scale,
                          int fullscreen, bool hidden, bool linear_filter,
                          int source_width, int source_height,
                          char *error, size_t error_capacity) {
  (void)window_scale;
  (void)fullscreen;
  if (!presenter || source_width <= 0 || source_height <= 0) {
    SetError(error, error_capacity, "invalid SDL presenter settings");
    return false;
  }
  memset(presenter, 0, sizeof *presenter);
  (void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                            SDL_GL_CONTEXT_PROFILE_ES);
  (void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  (void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  (void)SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  /* Landscape only: the game and the pad are laid out for it. */
  (void)SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
  Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN |
                 SDL_WINDOW_ALLOW_HIGHDPI;
  flags |= hidden ? SDL_WINDOW_HIDDEN : SDL_WINDOW_SHOWN;
  SDL_Window *window = SDL_CreateWindow(DKC2_PRODUCT_TITLE, 0, 0, 0, 0, flags);
  if (!window) {
    SetError(error, error_capacity, SDL_GetError());
    return false;
  }
  SDL_GLContext context = SDL_GL_CreateContext(window);
  if (!context || SDL_GL_MakeCurrent(window, context) != 0) {
    SetError(error, error_capacity, SDL_GetError());
    if (context) SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    return false;
  }
  presenter->vsync_status = SDL_GL_SetSwapInterval(1) == 0
                                ? kDkc2DesktopVsyncEnabled
                                : kDkc2DesktopVsyncUnsupported;
  if (!BuildProgram()) {
    SetError(error, error_capacity, "OpenGL ES shader compilation failed");
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    return false;
  }
  GLuint texture = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);
  const GLubyte *version = glGetString(GL_VERSION);
  (void)snprintf(presenter->backend, sizeof presenter->backend,
                 "SDL2/%s", version ? (const char *)version : "OpenGL ES");
  presenter->window = window;
  presenter->gl_context = context;
  presenter->texture = texture;
  presenter->linear_filter = linear_filter;
  presenter->upscaler = linear_filter ? kDkc2UpscalerBilinear
                                      : kDkc2UpscalerNearest;
  return true;
}

bool Dkc2SdlPresenterPresent(Dkc2SdlPresenter *presenter,
                             const uint8_t *pixels, int source_width,
                             int source_height,
                             Dkc2SdlOverlayDraw overlay_draw,
                             void *overlay_user) {
  if (!presenter || !presenter->window || !presenter->gl_context ||
      !pixels || source_width <= 0 || source_height <= 0)
    return false;
  SDL_Window *window = (SDL_Window *)presenter->window;
  if (SDL_GL_MakeCurrent(window, (SDL_GLContext)presenter->gl_context) != 0)
    return false;
  int width = 0, height = 0;
  SDL_GL_GetDrawableSize(window, &width, &height);
  Dkc2DesktopViewport viewport;
  if (!Dkc2DesktopComputeViewport(width, height, source_width, source_height,
                                  &viewport))
    return true;
  glViewport(0, 0, width, height);
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  glViewport(viewport.x, height - viewport.y - viewport.height,
             viewport.width, viewport.height);
  glDisable(GL_BLEND);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, presenter->texture);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  if (presenter->texture_width != source_width ||
      presenter->texture_height != source_height) {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, source_width, source_height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    presenter->texture_width = source_width;
    presenter->texture_height = source_height;
  } else {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, source_width, source_height,
                    GL_RGBA, GL_UNSIGNED_BYTE, pixels);
  }
  GLint sampling = presenter->linear_filter ? GL_LINEAR : GL_NEAREST;
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, sampling);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, sampling);
  DrawQuad(-1.0f, 1.0f, 1.0f, -1.0f, 1.0f, true);
  DrawSprites(source_width, source_height);
  glBindTexture(GL_TEXTURE_2D, 0);
  SnesTouchDraw(width, height);
  if (overlay_draw) {
    glViewport(0, 0, width, height);
    overlay_draw(overlay_user, width, height);
  }
  SDL_GL_SwapWindow(window);
  return true;
}

int Dkc2SdlPresenterSetUpscaler(Dkc2SdlPresenter *presenter, int upscaler,
                                int mode, float strength, float softness,
                                float shading) {
  (void)mode;
  (void)strength;
  (void)softness;
  (void)shading;
  if (!presenter) return kDkc2UpscalerNearest;
  if (upscaler != kDkc2UpscalerBilinear) upscaler = kDkc2UpscalerNearest;
  presenter->upscaler = upscaler;
  presenter->linear_filter = upscaler == kDkc2UpscalerBilinear;
  return upscaler;
}

int Dkc2SdlPresenterSetDisplay(Dkc2SdlPresenter *presenter, int display,
                               const Dkc2CrtSettings *crt) {
  /* The CRT television passes are desktop OpenGL: phones show it flat. */
  (void)display;
  if (!presenter) return kDkc2DisplayFlat;
  if (crt) presenter->crt = *crt;
  presenter->display = kDkc2DisplayFlat;
  return kDkc2DisplayFlat;
}

void Dkc2SdlPresenterSetWindowSize(Dkc2SdlPresenter *presenter, int width,
                                   int height) {
  (void)presenter;
  (void)width;
  (void)height;
}

const char *Dkc2SdlPresenterUpscalerName(int upscaler) {
  switch (upscaler) {
    case kDkc2UpscalerBilinear: return "bilinear";
    case kDkc2UpscalerReconstruct: return "reconstruct";
    default: return "nearest";
  }
}

bool Dkc2SdlPresenterUpscalerFromName(const char *name, int *upscaler) {
  if (!name || !upscaler) return false;
  if (strcmp(name, "nearest") == 0 || strcmp(name, "0") == 0) {
    *upscaler = kDkc2UpscalerNearest;
    return true;
  }
  if (strcmp(name, "bilinear") == 0 || strcmp(name, "linear") == 0 ||
      strcmp(name, "1") == 0) {
    *upscaler = kDkc2UpscalerBilinear;
    return true;
  }
  if (strcmp(name, "reconstruct") == 0 || strcmp(name, "2") == 0) {
    *upscaler = kDkc2UpscalerReconstruct;
    return true;
  }
  return false;
}

void Dkc2SdlPresenterDrawableSize(Dkc2SdlPresenter *presenter, int *width,
                                  int *height) {
  if (width) *width = 0;
  if (height) *height = 0;
  if (!presenter || !presenter->window) return;
  SDL_GL_GetDrawableSize((SDL_Window *)presenter->window, width, height);
}

void Dkc2SdlPresenterArmCapture(Dkc2SdlPresenter *presenter, uint8_t *rgb,
                                int width, int height) {
  /* Captures are a desktop diagnostic; none is taken here. */
  (void)rgb;
  (void)width;
  (void)height;
  if (presenter) presenter->capture_done = true;
}

void Dkc2SdlPresenterSetTitle(Dkc2SdlPresenter *presenter,
                              const char *title) {
  (void)presenter;
  (void)title;
}

bool Dkc2SdlPresenterSetFullscreen(Dkc2SdlPresenter *presenter,
                                   bool fullscreen) {
  (void)fullscreen;
  return presenter && presenter->window;
}

bool Dkc2SdlPresenterIsFullscreen(const Dkc2SdlPresenter *presenter) {
  return presenter && presenter->window;
}

const char *Dkc2SdlPresenterBackend(const Dkc2SdlPresenter *presenter) {
  return presenter && presenter->backend[0] ? presenter->backend : "SDL2";
}

Dkc2DesktopVsyncStatus Dkc2SdlPresenterVsyncStatus(
    const Dkc2SdlPresenter *presenter) {
  return presenter ? presenter->vsync_status
                   : kDkc2DesktopVsyncUnsupported;
}

void *Dkc2SdlPresenterNativeWindow(const Dkc2SdlPresenter *presenter) {
  (void)presenter;
  return NULL;
}

bool Dkc2SdlPresenterUsesSoftwarePacing(const Dkc2SdlPresenter *presenter) {
  (void)presenter;
  return false;
}

void Dkc2SdlPresenterDestroy(Dkc2SdlPresenter *presenter) {
  if (!presenter) return;
  if (presenter->window && presenter->gl_context)
    (void)SDL_GL_MakeCurrent((SDL_Window *)presenter->window,
                            (SDL_GLContext)presenter->gl_context);
  SnesTouchDestroy();
  for (int i = 0; i < 2; ++i) {
    if (s_sprite_textures[i]) glDeleteTextures(1, &s_sprite_textures[i]);
    s_sprite_textures[i] = 0;
    s_sprite_serials[i] = 0;
  }
  if (presenter->texture) glDeleteTextures(1, &presenter->texture);
  if (s_program) glDeleteProgram(s_program);
  s_program = 0;
  if (presenter->gl_context)
    SDL_GL_DeleteContext((SDL_GLContext)presenter->gl_context);
  if (presenter->window) SDL_DestroyWindow((SDL_Window *)presenter->window);
  memset(presenter, 0, sizeof *presenter);
}
