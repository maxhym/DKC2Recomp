#include "android_touch.h"

#include <SDL.h>

#include <math.h>
#include <stddef.h>
#include <string.h>

#ifdef __ANDROID__
#include <GLES2/gl2.h>
#endif

enum {
  kSnesB = 1u << 0,
  kSnesY = 1u << 1,
  kSnesSelect = 1u << 2,
  kSnesStart = 1u << 3,
  kSnesUp = 1u << 4,
  kSnesDown = 1u << 5,
  kSnesLeft = 1u << 6,
  kSnesRight = 1u << 7,
  kSnesA = 1u << 8,
  kSnesX = 1u << 9,
  kSnesL = 1u << 10,
  kSnesR = 1u << 11,
  kMaxFingers = 10,
};

typedef struct Finger {
  SDL_FingerID id;
  bool down;
  float x, y; /* normalised 0..1 */
} Finger;

static Finger s_fingers[kMaxFingers];
static bool s_visible = true;
static int s_width = 1;
static int s_height = 1;

void SnesTouchComputeLayout(int width, int height, SnesTouchLayout *l) {
  float s = (float)(width < height ? width : height);
  float w = (float)width, h = (float)height;
  l->dpad_radius = 0.19f * s;
  l->dpad_x = l->dpad_radius + 0.07f * s;
  l->dpad_y = h - l->dpad_radius - 0.09f * s;
  l->face_button_radius = 0.085f * s;
  l->face_radius = 0.135f * s;
  l->face_x = w - l->face_radius - l->face_button_radius - 0.05f * s;
  l->face_y = h - l->face_radius - l->face_button_radius - 0.07f * s;
  l->shoulder_w = 0.30f * s;
  l->shoulder_h = 0.12f * s;
  l->small_w = 0.17f * s;
  l->small_h = 0.075f * s;
  l->small_y = h - l->small_h - 0.04f * s;
  l->select_x = w * 0.5f - l->small_w - 0.03f * s;
  l->start_x = w * 0.5f + 0.03f * s;
}

static bool InRect(float x, float y, float rx, float ry, float rw, float rh) {
  float mx = rw * 0.15f, my = rh * 0.25f;
  return x >= rx - mx && x <= rx + rw + mx && y >= ry - my &&
         y <= ry + rh + my;
}

uint32_t SnesTouchButtonsAt(const SnesTouchLayout *l, int width, int height,
                            float x, float y) {
  uint32_t buttons = 0;
  float margin = 0.03f * (float)(width < height ? width : height);
  /* D-pad: eight directions around its centre. */
  float dx = x - l->dpad_x, dy = y - l->dpad_y;
  float d = sqrtf(dx * dx + dy * dy);
  if (d <= l->dpad_radius * 1.35f && d >= l->dpad_radius * 0.18f) {
    if (-dy > 0.38f * d) buttons |= kSnesUp;
    if (dy > 0.38f * d) buttons |= kSnesDown;
    if (-dx > 0.38f * d) buttons |= kSnesLeft;
    if (dx > 0.38f * d) buttons |= kSnesRight;
  }
  /* Face buttons: every button the finger covers, so a thumb between B and
   * Y presses both (run and jump). */
  const struct { float ox, oy; uint32_t bit; } face[4] = {
      {0.0f, -1.0f, kSnesX}, {1.0f, 0.0f, kSnesA},
      {0.0f, 1.0f, kSnesB}, {-1.0f, 0.0f, kSnesY}};
  for (int i = 0; i < 4; i++) {
    float bx = l->face_x + face[i].ox * l->face_radius;
    float by = l->face_y + face[i].oy * l->face_radius;
    float fx = x - bx, fy = y - by;
    if (sqrtf(fx * fx + fy * fy) <= l->face_button_radius * 1.3f)
      buttons |= face[i].bit;
  }
  if (InRect(x, y, margin, margin, l->shoulder_w, l->shoulder_h))
    buttons |= kSnesL;
  if (InRect(x, y, (float)width - margin - l->shoulder_w, margin,
             l->shoulder_w, l->shoulder_h))
    buttons |= kSnesR;
  if (InRect(x, y, l->select_x, l->small_y, l->small_w, l->small_h))
    buttons |= kSnesSelect;
  if (InRect(x, y, l->start_x, l->small_y, l->small_w, l->small_h))
    buttons |= kSnesStart;
  return buttons;
}

bool SnesTouchHandleEvent(const SDL_Event *event) {
  if (!event) return false;
  switch (event->type) {
    case SDL_FINGERDOWN:
    case SDL_FINGERMOTION: {
      int free_slot = -1;
      for (int i = 0; i < kMaxFingers; i++) {
        if (s_fingers[i].down && s_fingers[i].id == event->tfinger.fingerId) {
          free_slot = i;
          break;
        }
        if (!s_fingers[i].down && free_slot < 0) free_slot = i;
      }
      if (free_slot < 0) return true;
      s_fingers[free_slot].id = event->tfinger.fingerId;
      s_fingers[free_slot].down = true;
      s_fingers[free_slot].x = event->tfinger.x;
      s_fingers[free_slot].y = event->tfinger.y;
      s_visible = true;
      return true;
    }
    case SDL_FINGERUP:
      for (int i = 0; i < kMaxFingers; i++)
        if (s_fingers[i].down && s_fingers[i].id == event->tfinger.fingerId)
          s_fingers[i].down = false;
      return true;
    default:
      return false;
  }
}

uint32_t SnesTouchButtons(void) {
  SnesTouchLayout layout;
  SnesTouchComputeLayout(s_width, s_height, &layout);
  uint32_t buttons = 0;
  for (int i = 0; i < kMaxFingers; i++) {
    if (!s_fingers[i].down) continue;
    buttons |= SnesTouchButtonsAt(&layout, s_width, s_height,
                                  s_fingers[i].x * (float)s_width,
                                  s_fingers[i].y * (float)s_height);
  }
  /* Opposite directions cancel, as on a real pad. */
  if ((buttons & (kSnesUp | kSnesDown)) == (kSnesUp | kSnesDown))
    buttons &= ~(uint32_t)(kSnesUp | kSnesDown);
  if ((buttons & (kSnesLeft | kSnesRight)) == (kSnesLeft | kSnesRight))
    buttons &= ~(uint32_t)(kSnesLeft | kSnesRight);
  return buttons;
}

bool SnesTouchVisible(void) { return s_visible; }

void SnesTouchSetVisible(bool visible) {
  s_visible = visible;
  if (!visible) memset(s_fingers, 0, sizeof s_fingers);
}

#ifdef __ANDROID__

/* ---- drawing: one flat-colour GLES2 program ------------------------------ */

static GLuint s_program;
static GLint s_attr_pos = -1;
static GLint s_uniform_size = -1;
static GLint s_uniform_color = -1;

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

static bool EnsureProgram(void) {
  if (s_program) return true;
  static const char *kVertex =
      "attribute vec2 pos;\n"
      "uniform vec2 size;\n"
      "void main() {\n"
      "  vec2 clip = pos / size * 2.0 - 1.0;\n"
      "  gl_Position = vec4(clip.x, -clip.y, 0.0, 1.0);\n"
      "}\n";
  static const char *kFragment =
      "precision mediump float;\n"
      "uniform vec4 color;\n"
      "void main() { gl_FragColor = color; }\n";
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
  s_uniform_size = glGetUniformLocation(s_program, "size");
  s_uniform_color = glGetUniformLocation(s_program, "color");
  return true;
}

static void Color(float r, float g, float b, float a) {
  glUniform4f(s_uniform_color, r, g, b, a);
}

static void Triangles(const float *xy, int count, GLenum mode) {
  glVertexAttribPointer((GLuint)s_attr_pos, 2, GL_FLOAT, GL_FALSE, 0, xy);
  glDrawArrays(mode, 0, count);
}

static void Circle(float cx, float cy, float r) {
  enum { kSegments = 40 };
  float xy[(kSegments + 2) * 2];
  xy[0] = cx;
  xy[1] = cy;
  for (int i = 0; i <= kSegments; i++) {
    float a = (float)i * 6.2831853f / (float)kSegments;
    xy[2 + i * 2] = cx + cosf(a) * r;
    xy[3 + i * 2] = cy + sinf(a) * r;
  }
  Triangles(xy, kSegments + 2, GL_TRIANGLE_FAN);
}

static void Rect(float x, float y, float w, float h) {
  float xy[8] = {x, y, x + w, y, x, y + h, x + w, y + h};
  Triangles(xy, 4, GL_TRIANGLE_STRIP);
}

/* A rectangle with round ends. */
static void Pill(float x, float y, float w, float h) {
  float r = h * 0.5f;
  Rect(x + r, y, w - 2.0f * r, h);
  Circle(x + r, y + r, r);
  Circle(x + w - r, y + r, r);
}

/* 5x7 glyphs for the labels; one byte per row, high bit first. */
static const struct { char c; uint8_t rows[7]; } kGlyphs[] = {
    {'A', {0x70, 0x88, 0x88, 0xF8, 0x88, 0x88, 0x88}},
    {'B', {0xF0, 0x88, 0x88, 0xF0, 0x88, 0x88, 0xF0}},
    {'C', {0x70, 0x88, 0x80, 0x80, 0x80, 0x88, 0x70}},
    {'E', {0xF8, 0x80, 0x80, 0xF0, 0x80, 0x80, 0xF8}},
    {'L', {0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0xF8}},
    {'R', {0xF0, 0x88, 0x88, 0xF0, 0xA0, 0x90, 0x88}},
    {'S', {0x78, 0x80, 0x80, 0x70, 0x08, 0x08, 0xF0}},
    {'T', {0xF8, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20}},
    {'X', {0x88, 0x88, 0x50, 0x20, 0x50, 0x88, 0x88}},
    {'Y', {0x88, 0x88, 0x50, 0x20, 0x20, 0x20, 0x20}},
};

static void Text(const char *text, float cx, float cy, float pixel) {
  size_t n = strlen(text);
  float x0 = cx - ((float)n * 6.0f - 1.0f) * pixel * 0.5f;
  float y0 = cy - 3.5f * pixel;
  for (size_t i = 0; i < n; i++) {
    const uint8_t *rows = NULL;
    for (size_t g = 0; g < sizeof kGlyphs / sizeof kGlyphs[0]; g++)
      if (kGlyphs[g].c == text[i]) rows = kGlyphs[g].rows;
    if (!rows) continue;
    for (int row = 0; row < 7; row++)
      for (int col = 0; col < 5; col++)
        if (rows[row] & (0x80 >> col))
          Rect(x0 + ((float)i * 6.0f + (float)col) * pixel,
               y0 + (float)row * pixel, pixel, pixel);
  }
}

static void Fill(bool pressed) {
  if (pressed)
    Color(1.0f, 1.0f, 1.0f, 0.42f);
  else
    Color(0.08f, 0.08f, 0.08f, 0.34f);
}

void SnesTouchDraw(int width, int height) {
  if (width > 0 && height > 0) {
    s_width = width;
    s_height = height;
  }
  if (!s_visible || !EnsureProgram()) return;
  SnesTouchLayout l;
  SnesTouchComputeLayout(width, height, &l);
  uint32_t held = SnesTouchButtons();
  float s = (float)(width < height ? width : height);
  float margin = 0.03f * s;

  glViewport(0, 0, width, height);
  glUseProgram(s_program);
  glUniform2f(s_uniform_size, (float)width, (float)height);
  glEnableVertexAttribArray((GLuint)s_attr_pos);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  /* D-pad: a disc with a cross; held arms light up. */
  Color(0.08f, 0.08f, 0.08f, 0.22f);
  Circle(l.dpad_x, l.dpad_y, l.dpad_radius);
  float arm = l.dpad_radius * 0.36f, reach = l.dpad_radius * 0.92f;
  Fill(held & kSnesUp);
  Rect(l.dpad_x - arm * 0.5f, l.dpad_y - reach, arm, reach - arm * 0.5f);
  Fill(held & kSnesDown);
  Rect(l.dpad_x - arm * 0.5f, l.dpad_y + arm * 0.5f, arm, reach - arm * 0.5f);
  Fill(held & kSnesLeft);
  Rect(l.dpad_x - reach, l.dpad_y - arm * 0.5f, reach - arm * 0.5f, arm);
  Fill(held & kSnesRight);
  Rect(l.dpad_x + arm * 0.5f, l.dpad_y - arm * 0.5f, reach - arm * 0.5f, arm);
  Color(0.08f, 0.08f, 0.08f, 0.34f);
  Rect(l.dpad_x - arm * 0.5f, l.dpad_y - arm * 0.5f, arm, arm);

  const struct { float ox, oy; uint32_t bit; const char *label; } face[4] = {
      {0.0f, -1.0f, kSnesX, "X"}, {1.0f, 0.0f, kSnesA, "A"},
      {0.0f, 1.0f, kSnesB, "B"}, {-1.0f, 0.0f, kSnesY, "Y"}};
  float label_pixel = l.face_button_radius * 0.16f;
  for (int i = 0; i < 4; i++) {
    float bx = l.face_x + face[i].ox * l.face_radius;
    float by = l.face_y + face[i].oy * l.face_radius;
    Fill(held & face[i].bit);
    Circle(bx, by, l.face_button_radius);
    Color(1.0f, 1.0f, 1.0f, 0.75f);
    Text(face[i].label, bx, by, label_pixel);
  }

  float rx = (float)width - margin - l.shoulder_w;
  Fill(held & kSnesL);
  Pill(margin, margin, l.shoulder_w, l.shoulder_h);
  Fill(held & kSnesR);
  Pill(rx, margin, l.shoulder_w, l.shoulder_h);
  Color(1.0f, 1.0f, 1.0f, 0.75f);
  Text("L", margin + l.shoulder_w * 0.5f, margin + l.shoulder_h * 0.5f,
       label_pixel);
  Text("R", rx + l.shoulder_w * 0.5f, margin + l.shoulder_h * 0.5f,
       label_pixel);

  Fill(held & kSnesSelect);
  Pill(l.select_x, l.small_y, l.small_w, l.small_h);
  Fill(held & kSnesStart);
  Pill(l.start_x, l.small_y, l.small_w, l.small_h);
  Color(1.0f, 1.0f, 1.0f, 0.7f);
  float small_pixel = l.small_w / 40.0f; /* "SELECT" fits the pill */
  Text("SELECT", l.select_x + l.small_w * 0.5f, l.small_y + l.small_h * 0.5f,
       small_pixel);
  Text("START", l.start_x + l.small_w * 0.5f, l.small_y + l.small_h * 0.5f,
       small_pixel);

  glDisable(GL_BLEND);
  glDisableVertexAttribArray((GLuint)s_attr_pos);
  glUseProgram(0);
}

void SnesTouchDestroy(void) {
  if (s_program) glDeleteProgram(s_program);
  s_program = 0;
}

#else

void SnesTouchDraw(int width, int height) {
  if (width > 0 && height > 0) {
    s_width = width;
    s_height = height;
  }
}
void SnesTouchDestroy(void) {}

#endif
