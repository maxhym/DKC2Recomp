#ifndef SNES_ANDROID_TOUCH_H
#define SNES_ANDROID_TOUCH_H

/* On-screen SNES controller for touch screens (Android).
 *
 * The pad is laid out from the drawable size: a D-pad on the left, the four
 * face buttons in the SNES diamond on the right, L and R in the top corners,
 * Select and Start at the bottom centre. Each finger presses the button it
 * rests on; sliding a finger moves the press. The result is a SNES joypad
 * word in the order RtlRunFrame expects (bit 0 B, 1 Y, 2 Select, 3 Start,
 * 4 Up, 5 Down, 6 Left, 7 Right, 8 A, 9 X, 10 L, 11 R). */

#include <stdbool.h>
#include <stdint.h>

union SDL_Event;

/* Feeds one SDL event; returns true when it was a touch event. */
bool SnesTouchHandleEvent(const union SDL_Event *event);
/* The buttons held right now. */
uint32_t SnesTouchButtons(void);
/* True once a finger has touched the screen: the pad is then drawn. A game
 * controller press hides it again (SnesTouchSetVisible). */
bool SnesTouchVisible(void);
void SnesTouchSetVisible(bool visible);
/* Draws the pad over the current OpenGL ES 2 framebuffer. */
void SnesTouchDraw(int width, int height);
/* Frees the GL objects (call with the context current). */
void SnesTouchDestroy(void);

/* Pure layout helpers, exposed for tests. */
typedef struct SnesTouchLayout {
  float dpad_x, dpad_y, dpad_radius;
  float face_x, face_y, face_radius, face_button_radius;
  float shoulder_w, shoulder_h;
  float small_w, small_h, select_x, start_x, small_y;
} SnesTouchLayout;
void SnesTouchComputeLayout(int width, int height, SnesTouchLayout *layout);
/* Buttons under one point of the screen, in pixels. */
uint32_t SnesTouchButtonsAt(const SnesTouchLayout *layout, int width,
                            int height, float x, float y);

#endif
