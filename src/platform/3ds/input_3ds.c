// 3DS buttons -> SNES joypad (see settings_3ds.h).
//
// - Remapping: each SNES button is pressed by any of its 3DS keys (g_settings.map).
// - Circle Pad: read as an analog position with a dead zone, in 8 directions (45-degree
//   sectors), so it doesn't depend on libctru's fixed digital threshold.
// - Hotkeys (save states): a button alone (ZL on New 3DS), or held modifier keys plus a
//   button (SELECT+R). A hotkey's button never reaches the game while the hotkey can
//   fire (always for a button alone, while the modifier is held otherwise). So that the
//   game doesn't see a modifier (SELECT drops the reserve item), modifier keys only reach
//   it when they are released without a hotkey having been used, as a short tap.
//   Buttons used for a hotkey reach the game only after they are released.
// - Capture (remapping in the menu): no input reaches the game while it runs.
#include <3ds.h>
#include <math.h>

#include "settings_3ds.h"

enum { kModifierTapFrames = 3 };

static uint32_t g_prev_held;
static uint32_t g_swallowed;      // keys kept from the game until they are released
static uint32_t g_modifier_used;  // modifier keys that were part of a fired hotkey
static uint32_t g_tap;            // modifier keys being delivered as a tap
static int g_tap_frames;
static bool g_capturing, g_capture_done;
static uint32_t g_capture_keys, g_capture_last;

static bool g_capture_starting;
static uint32_t g_capture_ignore;  // keys held when the capture began (the A that started it)

void Input_BeginCapture(void) {
  g_capturing = true;
  g_capture_starting = true;
  g_capture_done = false;
  g_capture_keys = g_capture_last = 0;
}

void Input_SwallowHeld(uint32_t held) {
  g_swallowed |= held & Settings_RemappableKeys();
  g_prev_held = held & Settings_RemappableKeys();
}

void Input_CancelCapture(void) {
  g_capturing = false;
  g_capture_done = false;
}

bool Input_Capturing(void) {
  return g_capturing;
}

bool Input_CaptureDone(uint32_t *keys, uint32_t *last) {
  if (!g_capture_done)
    return false;
  g_capture_done = false;
  *keys = g_capture_keys;
  *last = g_capture_last;
  return true;
}

static uint32_t CirclePadDirections(void) {
  circlePosition cp;
  hidCircleRead(&cp);
  // Full tilt is about 155 in each direction.
  float x = cp.dx, y = cp.dy, mag = sqrtf(x * x + y * y);
  if (mag < g_settings.deadzone * 155.0f / 100.0f)
    return 0;
  // 8 sectors of 45 degrees: an axis counts if it's more than sin(22.5) of the length.
  float t = mag * 0.38268343f;
  uint32_t r = 0;
  if (x > t) r |= 1 << kSnesBtn_Right;
  if (x < -t) r |= 1 << kSnesBtn_Left;
  if (y > t) r |= 1 << kSnesBtn_Up;
  if (y < -t) r |= 1 << kSnesBtn_Down;
  return r;
}

uint32_t Input_Update(uint32_t held, int *hotkey) {
  const Settings *s = &g_settings;
  held &= Settings_RemappableKeys();
  uint32_t down = held & ~g_prev_held;
  uint32_t released = g_prev_held & ~held;
  g_prev_held = held;
  *hotkey = -1;

  if (g_capturing) {
    if (g_capture_starting)
      g_capture_ignore = held, g_capture_starting = false;
    g_capture_ignore &= held;
    held &= ~g_capture_ignore;
    down &= ~g_capture_ignore;
    g_capture_keys |= held;
    if (down)
      g_capture_last = down & -down;  // one of the keys pressed this frame
    if (g_capture_keys && !held) {
      g_capturing = false;
      g_capture_done = true;
    }
    g_swallowed = held;
    return 0;
  }

  // Fire: the button went down while its modifier is held. If several match (R and
  // SELECT+R), the one with the most modifier keys wins.
  int best_mods = -1;
  for (int i = 0; i < kHotkey_Count; i++) {
    uint32_t k = s->hotkey_key[i], m = s->hotkey_mod[i];
    if (k && (down & k) && (held & m) == m) {
      int n = __builtin_popcount(m);
      if (n > best_mods)
        best_mods = n, *hotkey = i;
    }
  }
  if (*hotkey >= 0) {
    g_swallowed |= s->hotkey_key[*hotkey];
    g_modifier_used |= s->hotkey_mod[*hotkey];
  }

  g_swallowed &= held;
  uint32_t game = held & ~g_swallowed;
  uint32_t modifiers = 0;
  for (int i = 0; i < kHotkey_Count; i++) {
    uint32_t k = s->hotkey_key[i], m = s->hotkey_mod[i];
    if (!k)
      continue;
    modifiers |= m;
    if ((held & m) == m)
      game &= ~k;  // the hotkey's button is a hotkey right now, not a game button
  }
  // Modifier keys: held back; released unused, they reach the game as a tap.
  game &= ~modifiers;
  uint32_t tap = released & modifiers & ~g_modifier_used;
  g_modifier_used &= held;
  if (tap)
    g_tap |= tap, g_tap_frames = kModifierTapFrames;
  if (g_tap_frames) {
    game |= g_tap;
    if (--g_tap_frames == 0)
      g_tap = 0;
  }

  uint32_t r = 0;
  for (int b = 0; b < kSnesBtn_Count; b++)
    if (game & s->map[b])
      r |= 1u << b;
  if (s->circle_pad)
    r |= CirclePadDirections();
  // Opposite directions at once confuse the game (Circle Pad + D-pad can do this).
  uint32_t lr = 1 << kSnesBtn_Left | 1 << kSnesBtn_Right, ud = 1 << kSnesBtn_Up | 1 << kSnesBtn_Down;
  if ((r & lr) == lr) r &= ~lr;
  if ((r & ud) == ud) r &= ~ud;
  return r;
}
