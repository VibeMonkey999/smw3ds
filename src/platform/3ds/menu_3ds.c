// The bottom-screen menu (see menu_3ds.h).
//
// Layout (320x240), one page at a time:
//   header  [<L]  PAGE NAME  [R>], a dot per page
//   list    six rows of 24 pixels; longer pages scroll (arrows on the right for touch)
//   footer  the message line, the button hints and HIDE
// The selected row has a cursor; up/down move it, left/right change its value, A presses
// it, L/R change pages, B/START hide the menu. Touch works on everything. The colors and
// background come from the theme (menu_theme_3ds.c).
//
// Pages are immediate-mode functions: the same code draws the rows (in a drawing pass)
// and handles input (in an input pass that delivers one event to one row). The screen is
// drawn only after something changed; the debug page draws one changed line per frame.
// Drawing time is measured and shown on the debug page.
#include <3ds.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "menu_3ds.h"
#include "bottom_3ds.h"
#include "menu_theme_3ds.h"
#include "platform_3ds.h"
#include "settings_3ds.h"
#include "smw_rtl.h"  // the character (src/smw_luigi.c)
#include "smw_amk_driver.h"  // AMK DRIVER (g_amk_driver_mode)

#define T (&g_menu_theme)

// Hidden: game running, the bottom screen shows the theme's picture (or is off, with
// the SCREEN OFF option). Peek: game running, a message on that picture (or, with LIVE
// debug stats, the stats). Live: the menu is shown and used by touch while the game runs
// ("PLAY WITH MENU" option). Open: the menu has the buttons and the game is paused.
enum { kMenu_Hidden, kMenu_Peek, kMenu_Live, kMenu_Open };

// (Same order as kMenuPageIniNames in settings_3ds.c.)
enum { kPage_Game, kPage_Video, kPage_Sound, kPage_Pad, kPage_States, kPage_Cheats, kPage_Debug, kPage_Count };
static const char *const kPageNames[kPage_Count] = { "GAME", "VIDEO", "SOUND", "PAD", "SAVE", "CHEATS", "DEBUG" };

enum {
  kPrevX = 4, kNextX = 280, kHeadBtnY = 4, kHeadBtnW = 36, kHeadBtnH = 22,
  kScrollX = 302, kScrollW = 16,             // scroll arrows (pages longer than the screen)
  kMsgY = 200, kMessageChars = 38,           // message: one or two lines
  kHintX = 8, kHintY = 222,
  kHideX = 256, kHideY = 216, kHideW = 60, kHideH = 20,  // (focus frames stay off the last line)
  kDebugY = kMenuListY,                      // debug text, 8 pixels per line
};
enum { kMessageFrames = 180, kConfirmFrames = 180 };

// Splits a message into lines of up to `width` characters, broken at spaces.
enum { kMaxMsgLines = 3, kMaxMsgLine = 40 };
static int WrapMessage(const char *p, int width, char lines[kMaxMsgLines][kMaxMsgLine + 1]) {
  int n_lines = 0;
  while (n_lines < kMaxMsgLines && *p) {
    size_t n = strlen(p);
    if (n > (size_t)width) {
      n = width;
      while (n > 0 && p[n] != ' ')
        n--;
      if (n == 0)
        n = width;
    }
    memcpy(lines[n_lines], p, n);
    lines[n_lines++][n] = 0;
    p += n;
    while (*p == ' ')
      p++;
  }
  return n_lines;
}

// What a running capture is for.
enum { kCapture_None = -1, kCapture_HotkeyBase = 100 };

// Rows of the current pass.
enum RowKind { kKind_Choice, kKind_Slider, kKind_Action, kKind_Header, kKind_Note };
typedef struct Row {
  uint8_t kind;
  bool focusable, fixed, visible;
  int16_t x, y, w, h;
  int16_t list_index;   // among the scrolling rows (-1: fixed)
  int16_t ax, bx;       // choice: the < and > arrows
  int16_t tx, tw;       // slider: the track
  const char *action;   // choice, list opener: what A does ("SET", "LIST"), for the hints
} Row;
enum { kMaxRows = 256 };  // (the item box list: 205)
static Row g_rows[kMaxRows];
static int g_num_rows, g_num_list_rows;

// The event the current input pass delivers (to row g_ev.row).
enum { kEv_None, kEv_Left, kEv_Right, kEv_Press, kEv_Slide, kEv_Back, kEv_Alt };
static struct { int row, kind, x; } g_ev = { -1, kEv_None, 0 };

static struct {
  int page;
  bool redraw;          // draw everything
  bool footer_dirty;
  bool drawing;         // current pass draws
  bool refresh_theme;   // LEVEL theme: rebuild from the screen before drawing
  int focus;            // selected row (index in g_rows)
  int scroll;           // first list row on screen
  int list_rows;        // list rows of the page (last pass)
  bool focus_next;      // Menu_FocusNextRow: the next row takes the cursor
  bool focus_moved;     // ...it did: scroll to it after the pass
  int keep_slot;        // Menu_KeepPlaceOfFocus: 1 + the screen row it scrolls to (0: middle)
  bool sub_list;        // the page is a sub-list (Menu_SubList; last pass)
  const char *sub_action;
  const char *sub_alt;  // what X does in it (Menu_SubListAlt), or NULL
  bool fixed_pending;   // the next row goes at fixed_x.. instead of in the list
  int16_t fixed_x, fixed_y, fixed_w, fixed_h;
  int state;            // kMenu_Hidden / kMenu_Peek / kMenu_Live / kMenu_Open
  int peek_frames;      // frames left of a peek (screen lit without the menu open)
  int key_repeat;       // frames the current D-pad direction has been held
  bool ignore_touch;    // the touch that opened the menu, until it's released
  int held_frames;      // how long the current touch has been held
  int touch_row, touch_event;  // what the held touch repeats
  int game_mode, submap;  // the game's, last frame (LEVEL theme: follow transitions)
  int level_delay;      // frames to wait before rebuilding the LEVEL picture
  bool live;            // LEVEL while playing: the screen is see-through and the GPU
                        // draws the background under it (bottom_3ds.c)
  char msg[2 * kMessageChars + 1];
  int msg_frames;
  bool backlight_off;
  int confirm;          // the row that was pressed once (kConfirm_Reset/Exit)...
  int confirm_frames;   // ...frames left to press it again
  int capture;
  bool special_unlocked;
  bool luigi_pick;      // LUIGI ROM was pressed: the picker opens after the input pass
  bool rom_pick;        // CHANGE ROM was pressed: likewise
  bool rom_row_focus;   // ...and the picker closed: CHANGE ROM keeps the cursor (PageGame)
  char debug[kMenuDebugLines][kMenuDebugCols + 1];
  char debug_shown[kMenuDebugLines][kMenuDebugCols + 1];
  int help_id;          // DEBUG CONTROLS: the text drawn (DebugHelp.id)
  int debug_next;
  uint64_t draw_max;
  aptHookCookie apt_cookie;
} M;

static void Pass(bool drawing);
static int EventFor(int i);
static int RowCount(void);
static void FixFocus(void);
static void ShowFocused(void);

bool Menu_Drawing(void) {
  return M.drawing;
}

void Menu_Redraw(void) {
  M.redraw = true;
}

void Menu_FocusNextRow(void) {
  M.focus_next = true;
}

void Menu_KeepPlaceOfFocus(void) {
  if (M.focus >= 0 && M.focus < g_num_rows && M.focus < kMaxRows && !g_rows[M.focus].fixed)
    M.keep_slot = 1 + g_rows[M.focus].list_index - M.scroll;
}

bool Menu_SubList(const char *action) {
  M.sub_list = true;
  M.sub_action = action;
  return !M.drawing && g_ev.kind == kEv_Back;
}

void Menu_SubListAlt(const char *alt) {
  M.sub_alt = alt;
}

bool Menu_RowAlt(void) {
  return EventFor(g_num_rows - 1) == kEv_Alt;
}

// ---------------------------------------------------------------------------
// Drawing helpers

static bool ShowFocus(void) {
  return M.state == kMenu_Open;
}

static void FocusFrame(int x, int y, int w, int h) {
  uint16_t c = T->highlight == kThemeHl_Invert ? T->hl_fill : T->hl_frame;
  Ui_FrameRect(x - 2, y - 2, w + 4, h + 4, c);
  Ui_FrameRect(x - 1, y - 1, w + 2, h + 2, c);
}

// A button with cut corners (looks rounded at this size).
static void DrawButton(int x, int y, int w, int h, const char *label, bool focused) {
  Ui_FillRect(x, y, w, h, T->btn);
  if (T->btn_outline) {
    Ui_FrameRect(x, y, w, h, T->text);
  } else {
    Ui_FrameRect(x, y, w, h, 0);
    Ui_FillRect(x + 2, y + 1, w - 4, 1, T->btn_hi);
  }
  Ui_ClearRect(x, y, 1, 1);
  Ui_ClearRect(x + w - 1, y, 1, 1);
  Ui_ClearRect(x, y + h - 1, 1, 1);
  Ui_ClearRect(x + w - 1, y + h - 1, 1, 1);
  Ui_Text(x + (w - Ui_TextWidth(label, 1)) / 2, y + (h - kUiCharH) / 2, label, T->btn_text, 1);
  if (focused)
    FocusFrame(x, y, w, h);
}

// Text cut to `max_w` pixels.
static void TextFit(int x, int y, const char *s, uint16_t color, int max_w) {
  char buf[48];
  int n = max_w / kUiCharW;
  if (n < 0) n = 0;
  if (n > (int)sizeof(buf) - 1) n = sizeof(buf) - 1;
  int len = (int)strlen(s);
  if (len > n) len = n;
  memcpy(buf, s, len);
  buf[len] = 0;
  Ui_Text(x, y, buf, color, 1);
}

static void TextRight(int right, int y, const char *s, uint16_t color) {
  Ui_Text(right - Ui_TextWidth(s, 1), y, s, color, 1);
}

// ---------------------------------------------------------------------------
// Rows

// The next row: in the list (scrolling) or at the fixed place set by FixedRow.
static int NewRow(int kind, bool focusable) {
  static Row dummy;
  int i = g_num_rows;
  Row *r = i < kMaxRows ? &g_rows[i] : &dummy;
  g_num_rows++;
  memset(r, 0, sizeof(*r));
  r->kind = (uint8_t)kind;
  r->focusable = focusable;
  if (M.fixed_pending) {
    M.fixed_pending = false;
    r->fixed = r->visible = true;
    r->x = M.fixed_x, r->y = M.fixed_y, r->w = M.fixed_w, r->h = M.fixed_h;
    r->list_index = -1;
  } else {
    int li = g_num_list_rows++, slot = li - M.scroll;
    int left = T->window ? 6 : 4;
    int right = M.list_rows > kMenuVisibleRows ? kScrollX - 2 : kUiW - left;
    r->list_index = (int16_t)li;
    r->visible = slot >= 0 && slot < kMenuVisibleRows;
    r->x = (int16_t)left, r->w = (int16_t)(right - left);
    r->y = (int16_t)(kMenuListY + slot * kMenuRowPitch), r->h = kMenuRowH;
  }
  if (M.focus_next && focusable && i < kMaxRows) {
    M.focus_next = false;
    M.focus = i;
    M.focus_moved = true;
  }
  return i < kMaxRows ? i : -1;
}

bool Menu_RowShown(void) {
  int slot = g_num_list_rows - M.scroll;
  return M.drawing && !M.fixed_pending && slot >= 0 && slot < kMenuVisibleRows;
}

static void FixedRow(int x, int y, int w, int h) {
  M.fixed_pending = true;
  M.fixed_x = (int16_t)x, M.fixed_y = (int16_t)y, M.fixed_w = (int16_t)w, M.fixed_h = (int16_t)h;
}

static int EventFor(int i) {
  return !M.drawing && i >= 0 && g_ev.row == i ? g_ev.kind : kEv_None;
}

static bool Focused(int i) {
  return ShowFocus() && i == M.focus;
}

// The text color on a row: selected rows of the Invert and Cursor styles change it.
static uint16_t RowColor(bool focused, uint16_t base) {
  if (focused && T->highlight == kThemeHl_Invert)
    return T->hl_text;
  if (focused && T->highlight == kThemeHl_Cursor)
    return T->value;
  return base;
}

// The row's background (selection or separator); returns whether it's selected.
static bool RowBack(const Row *r, int i) {
  bool focused = Focused(i);
  if (focused) {
    if (T->highlight != kThemeHl_Cursor) {
      Ui_FillRect(r->x, r->y, r->w, r->h, T->hl_fill);
      if (T->highlight == kThemeHl_Bar)
        Ui_FrameRect(r->x, r->y, r->w, r->h, T->hl_frame);
    }
    Ui_SetOutline(T->highlight != kThemeHl_Invert);
    Ui_Text(r->x + 4, r->y + 8, UI_RIGHT, T->highlight == kThemeHl_Invert ? T->hl_text : T->cursor, 1);
  } else if (T->separator == kThemeSep_Line && !r->fixed) {
    Ui_FillRect(r->x + 8, r->y + r->h + 1, r->w - 16, 1, T->sep);
  }
  return focused;
}

int Menu_RowChoice(const char *label, const char *value, int color, const char *action) {
  int i = NewRow(kKind_Choice, true);
  Row *r = i >= 0 ? &g_rows[i] : NULL;
  if (!r)
    return kRow_None;
  r->action = action;
  int lw = Ui_TextWidth(label, 1), vw = Ui_TextWidth(value, 1);
  r->bx = (int16_t)(r->x + r->w - 16);
  r->ax = (int16_t)(r->x + r->w - 144);
  if (r->bx - (r->ax + 8) - 8 < vw)
    r->ax = (int16_t)(r->bx - vw - 16);
  if (r->ax < r->x + 18 + lw + 8)
    r->ax = (int16_t)(r->x + 18 + lw + 8);
  if (M.drawing && r->visible) {
    if (r->fixed) {
      char buf[48];
      snprintf(buf, sizeof(buf), *value ? "%s %s" : "%s", label, value);
      DrawButton(r->x, r->y, r->w, r->h, buf, Focused(i));
    } else {
      bool f = RowBack(r, i);
      uint16_t vc = color == kRowValueColor ? T->value : (uint16_t)color;
      Ui_Text(r->x + 18, r->y + 8, label, RowColor(f, T->text), 1);
      uint16_t ac = RowColor(f, f ? T->text : T->arrows);
      Ui_Text(r->ax, r->y + 8, UI_LEFT, ac, 1);
      int room = r->bx - (r->ax + 8) - 4;
      int shown = vw < room ? vw : room / kUiCharW * kUiCharW;
      TextFit(r->ax + 8 + (r->bx - (r->ax + 8) - shown) / 2, r->y + 8, value, RowColor(f, vc), room);
      Ui_Text(r->bx, r->y + 8, UI_RIGHT, ac, 1);
      Ui_SetOutline(true);
    }
  }
  switch (EventFor(i)) {
  case kEv_Left: return kRow_Left;
  case kEv_Right: return kRow_Right;
  case kEv_Press: return kRow_Press;
  }
  return kRow_None;
}

bool Menu_RowSlider(const char *label, int *value) {
  int i = NewRow(kKind_Slider, true);
  Row *r = i >= 0 ? &g_rows[i] : NULL;
  if (!r)
    return false;
  r->tx = (int16_t)(r->x + r->w - 156), r->tw = 104;
  if (M.drawing && r->visible) {
    bool f = RowBack(r, i);
    Ui_Text(r->x + 18, r->y + 8, label, RowColor(f, T->text), 1);
    int fw = (r->tw - 2) * *value / 100;
    Ui_FillRect(r->tx, r->y + 7, r->tw, 10, 0);
    Ui_FillRect(r->tx + 1, r->y + 8, r->tw - 2, 8, T->track);
    Ui_FillRect(r->tx + 1, r->y + 8, fw, 8, T->accent);
    Ui_FillRect(r->tx + 1, r->y + 8, fw, 1, T->accent_hi);
    char pct[8];
    snprintf(pct, sizeof(pct), "%d%%", *value);
    TextRight(r->x + r->w - 4, r->y + 8, pct, RowColor(f, T->value));
    Ui_SetOutline(true);
  }
  int v = *value;
  switch (EventFor(i)) {
  case kEv_Left: v = v >= 5 ? v - 5 : 0; break;
  case kEv_Right: case kEv_Press: v = v <= 95 ? v + 5 : 100; break;
  case kEv_Slide:
    v = (g_ev.x - r->tx - 1) * 100 / (r->tw - 2);
    v = v < 0 ? 0 : v > 100 ? 100 : (v + 2) / 5 * 5;
    break;
  }
  if (v == *value)
    return false;
  *value = v;
  return true;
}

static bool ActionRow(const char *label, const char *right, int right_color, int style, const char *action) {
  int i = NewRow(kKind_Action, style != kWidget_Disabled);
  Row *r = i >= 0 ? &g_rows[i] : NULL;
  if (!r)
    return false;
  r->action = action;
  if (M.drawing && r->visible) {
    if (r->fixed) {
      DrawButton(r->x, r->y, r->w, r->h, label, Focused(i));
    } else {
      bool f = RowBack(r, i);
      uint16_t lc = style == kWidget_Disabled ? T->dim : style == kWidget_Danger ? T->danger : T->text;
      Ui_Text(r->x + 18, r->y + 8, label, RowColor(f, lc), 1);
      if (right && *right) {
        uint16_t rc = right_color == kRowValueColor ? T->value : (uint16_t)right_color;
        TextRight(r->x + r->w - 4, r->y + 8, right, RowColor(f, rc));
      }
      Ui_SetOutline(true);
    }
  }
  return style != kWidget_Disabled && EventFor(i) == kEv_Press;
}

bool Menu_RowAction(const char *label, const char *right, int right_color, int style) {
  return ActionRow(label, right, right_color, style, NULL);
}

bool Menu_RowOpen(const char *label, const char *value, int color, const char *action) {
  return ActionRow(label, value, color, kWidget_Normal, action);
}

void Menu_RowHeader(const char *text) {
  int i = NewRow(kKind_Header, false);
  Row *r = i >= 0 ? &g_rows[i] : NULL;
  if (r && M.drawing && r->visible) {
    int x = Ui_Text(r->x + 4, r->y + 10, text, T->title, 1);
    Ui_FillRect(x + 6, r->y + 13, r->x + r->w - 4 - (x + 6), 1, T->rule);
  }
}

void Menu_RowNote(const char *text) {
  int i = NewRow(kKind_Note, false);
  Row *r = i >= 0 ? &g_rows[i] : NULL;
  if (r && M.drawing && r->visible)
    TextFit(r->x + 18, r->y + 8, text, T->dim, r->w - 22);
}

static bool ToggleRow(const char *label, bool *v) {
  if (Menu_RowChoice(label, *v ? "ON" : "OFF", kRowValueColor, NULL) == kRow_None)
    return false;
  *v = !*v;
  return true;
}

// Steps through n values: left/right, A = next.
static bool CycleRow(const char *label, const char *value, int *v, int n) {
  int e = Menu_RowChoice(label, value, kRowValueColor, NULL);
  if (e == kRow_None)
    return false;
  *v = (*v + (e == kRow_Left ? n - 1 : 1)) % n;
  return true;
}

// ---------------------------------------------------------------------------
// Pages

static void Changed(void) {
  Settings_Changed();
  M.redraw = true;
}

static bool g_quit_requested;

// Rows that act only when pressed twice within a few seconds (they lose the game).
enum { kConfirm_None, kConfirm_Reset, kConfirm_Exit };
static bool ConfirmRow(int what, const char *label, const char *again_label, const char *msg) {
  bool armed = M.confirm == what && M.confirm_frames;
  if (!Menu_RowAction(armed ? again_label : label, NULL, 0, kWidget_Danger))
    return false;
  M.redraw = true;
  if (armed) {
    M.confirm_frames = 0;
    return true;
  }
  M.confirm = what, M.confirm_frames = kConfirmFrames;
  Menu_ShowMessage(msg);
  return false;
}

// The character of the 1-player game being played (src/smw_luigi.c); changes the look at
// once and is remembered for the save file. Also chosen on the game's player screen.
// Not shown in a hack without the player select (one player, Mario, as the hack has it).
static void PlayerRow(void) {
  int c = SmwLuigi_MenuCharacter();
  if (c == -3)
    return;
  if (c < 0) {
    Menu_RowAction("PLAYER", c == -2 ? "2 PLAYERS" : "PICK AT START", T->dim, kWidget_Disabled);
    return;
  }
  if (CycleRow("PLAYER", c ? "LUIGI" : "MARIO", &c, 2)) {
    SmwLuigi_SetCharacter(c);
    M.redraw = true;
  }
}

// LUIGI ROM: the picker takes the bottom screen until the player picks or goes back (the
// game paused; with PLAY WITH MENU the menu opens for it), then the page again.
static void LuigiPicker(void) {
  M.luigi_pick = false;
  if (M.state != kMenu_Open)
    Menu_Open();
  char msg[2 * kMessageChars + 1];
  if (LuigiRom_Pick(msg, sizeof(msg))) {
    g_settings.allstars_luigi = true;  // (picked for that look: shown at once)
    Changed();
  }
  M.redraw = true;
  if (msg[0])
    Menu_ShowMessage(msg);
}

// CHANGE ROM: the picker takes the bottom screen like LUIGI ROM's (main_3ds.c); another
// game picked: the game restarted with it, and the menu hides as after RESET GAME.
// The SAVE page's LOAD STATE value: the slot's date, read again when the slot or its file
// changes (PageStates).
static char g_slot_info[24];
static int g_slot_info_for = -1;

static void RomPicker(void) {
  M.rom_pick = false;
  // Another game may show other rows above CHANGE ROM (a hack hides the Luigi rows and
  // HALLOWEEN PALETTE): the cursor follows the row, not its number (PageGame), on the
  // same screen row.
  Menu_KeepPlaceOfFocus();
  M.rom_row_focus = true;
  if (M.state != kMenu_Open)
    Menu_Open();
  char msg[2 * kMessageChars + 1];
  bool changed = Main_ChangeRom(msg, sizeof(msg));
  if (changed)
    g_slot_info_for = -1;  // the save states may be another ROM's folder now (saves_3ds.c)
  M.redraw = true;
  if (changed && M.state == kMenu_Open)
    Menu_Hide();
  if (msg[0])
    Menu_ShowMessage(msg);
}

// General things: the character, how the menu behaves and looks, unlocked extras,
// changing the ROM, resetting and quitting.
// With a ROM hack loaded (Main_IsRomHack), rows that can't be used with one aren't shown
// at all (rather than greyed out): LUIGI ROM (no extraction for a hack, luigi_rom_3ds.c),
// LUIGI LOOK and HALLOWEEN PALETTE: a hack plays as its own ROM, with its own Luigi and
// the Special World's look as on the SNES, whatever those settings say (main_3ds.c,
// ApplyGameOptions; the user, 2026-12-05: "Luigi turned off in rom hacks. Same with
// halloween palette.").
// Hidden rows simply aren't made; FixFocus and the scroll follow the rows of each pass.
static void PageGame(void) {
  Settings *s = &g_settings;
  bool hack = Main_IsRomHack();
  PlayerRow();
  // Luigi's All-Stars art, if luigi_assets.dat is there (docs/SETUP.md); not in a hack.
  if (hack) {
  } else if (SmwLuigi_HasAllStarsData()) {
    int v = !s->allstars_luigi;
    static const char *const kLooks[] = { "ALL-STARS", "ORIGINAL" };
    if (CycleRow("LUIGI LOOK", kLooks[v], &v, 2)) {
      s->allstars_luigi = !v;
      Changed();
    }
  } else {
    Menu_RowAction("LUIGI LOOK", "ORIGINAL", T->dim, kWidget_Disabled);
  }
  // The All-Stars ROM that look is made from: the ROM picker (luigi_rom_3ds.c), opened
  // after this pass (LuigiPicker). READY: the look's data is loaded.
  if (!hack && Menu_RowOpen("LUIGI ROM", SmwLuigi_HasAllStarsData() ? "READY" : "NONE", kRowValueColor, "PICK"))
    M.luigi_pick = true;
  // The Special World's autumn look (the "Halloween" palettes), only once the loaded
  // save has beaten it: hidden before that, and in a hack.
  if (!hack && M.special_unlocked && ToggleRow("HALLOWEEN PALETTE", &s->special_look))
    Changed();
  // The menu while the game runs (touch only), instead of pausing it.
  if (ToggleRow("PLAY WITH MENU", &s->menu_while_playing))
    Changed();
  // While playing: the theme's picture on the bottom screen, or the screen off.
  int off = s->screen_off;
  if (CycleRow("WHILE PLAYING", off ? "SCREEN OFF" : "BACKGROUND", &off, 2))
    s->screen_off = off, Changed();
  if (CycleRow("MENU THEME", MenuTheme_Name(s->menu_theme), &s->menu_theme, kMenuThemes)) {
    MenuTheme_Select(s->menu_theme);
    Changed();
  }
  // Another ROM (or game data) without a restart of the program: the ROM picker, opened
  // after this pass (RomPicker). Picking one restarts the game; B or START goes back.
  // Back from the picker, the cursor is on this row again (RomPicker).
  if (M.rom_row_focus) {
    M.rom_row_focus = false;
    Menu_FocusNextRow();
  }
  if (Menu_RowOpen("CHANGE ROM", Main_RomSourceName(), kRowValueColor, "PICK"))
    M.rom_pick = true;
  // Back to the title screen (the save files stay); then the game runs again. The SAVE
  // page's UNDO brings back the game from before the reset.
  if (ConfirmRow(kConfirm_Reset, "RESET GAME", "RESET: PRESS AGAIN", "PRESS AGAIN TO RESET")) {
    char msg[40];
    if (States_Reset(msg, sizeof(msg)) && M.state == kMenu_Open)
      Menu_Hide();
    Menu_ShowMessage(msg);
  }
  if (ConfirmRow(kConfirm_Exit, "EXIT GAME", "EXIT: PRESS AGAIN", "PRESS AGAIN TO QUIT"))
    g_quit_requested = true;
}

static void PageVideo(void) {
  Settings *s = &g_settings;
  static const char *const kModes[] = { "ORIGINAL", "STRETCHED", "WIDESCREEN" };
  if (CycleRow("DISPLAY", kModes[s->display_mode], &s->display_mode, kDisplayMode_Count))
    Changed();
  if (ToggleRow("SMOOTHING", &s->smooth))
    Video_SetSmooth(s->smooth), Changed();
  // 3D: takes effect with the 3D slider up; the slider alone sets how deep.
  if (ToggleRow("3D", &s->stereo))
    Changed();
  // Depth cues in 3D: backgrounds dimmed / blurred the deeper they appear (with the slider).
  if (ToggleRow("3D DIMMING", &s->depth_dim))
    Changed();
  if (ToggleRow("3D BLUR", &s->depth_blur))
    Changed();
}

static void PageSound(void) {
  Settings *s = &g_settings;
  if (ToggleRow("SOUND", &s->sound))
    Audio_SetVolume(s->sound ? s->volume : 0), Changed();
  if (Menu_RowSlider("VOLUME", &s->volume)) {
    if (s->sound)
      Audio_SetVolume(s->volume);
    Changed();
  }
  bool mix = Menu_RowSlider("MUSIC", &s->music_volume);
  mix |= Menu_RowSlider("EFFECTS", &s->sfx_volume);
  if (mix)
    Audio_SetMix(s->music_volume, s->sfx_volume), Changed();
}

static void StartCapture(int what, const char *msg) {
  M.capture = what;
  Input_BeginCapture();
  Menu_ShowMessage(msg);
  M.redraw = true;
}

static void FinishCapture(uint32_t keys, uint32_t last) {
  Settings *s = &g_settings;
  if (M.capture >= 0 && M.capture < kSnesBtn_Count) {
    s->map[M.capture] = keys;
  } else if (M.capture >= kCapture_HotkeyBase && M.capture < kCapture_HotkeyBase + kHotkey_Count) {
    // The button pressed last is the hotkey; any held before it are its modifier.
    int h = M.capture - kCapture_HotkeyBase;
    s->hotkey_key[h] = last;
    s->hotkey_mod[h] = keys & ~last;
  }
  M.capture = kCapture_None;
  M.msg_frames = 1;  // the "press" message goes
  Changed();
}

static void PagePad(void) {
  Settings *s = &g_settings;
  static const int kOrder[kSnesBtn_Count] = {
    kSnesBtn_A, kSnesBtn_B, kSnesBtn_X, kSnesBtn_Y, kSnesBtn_L, kSnesBtn_R,
    kSnesBtn_Start, kSnesBtn_Select, kSnesBtn_Up, kSnesBtn_Down, kSnesBtn_Left, kSnesBtn_Right,
  };
  for (int k = 0; k < kSnesBtn_Count; k++) {
    int b = kOrder[k];
    char label[24], keys[40];
    snprintf(label, sizeof(label), "SNES %s", kSnesButtonNames[b]);
    if (M.capture == b)
      snprintf(keys, sizeof(keys), "PRESS...");
    else
      Settings_KeysToText(s->map[b], ",", keys, sizeof(keys));
    if (Menu_RowAction(label, keys, kRowValueColor, kWidget_Normal))
      StartCapture(b, "PRESS THE 3DS BUTTONS FOR IT");
  }
  if (ToggleRow("CIRCLE PAD", &s->circle_pad))
    Changed();
  char dz[16];
  snprintf(dz, sizeof(dz), "%d%%", s->deadzone);
  int e = Menu_RowChoice("DEAD ZONE", dz, kRowValueColor, NULL);
  if (e == kRow_Left && s->deadzone > 5)
    s->deadzone -= 5, Changed();
  else if ((e == kRow_Right || e == kRow_Press) && s->deadzone < 90)
    s->deadzone += 5, Changed();
  if (Menu_RowAction("DEFAULT CONTROLS", NULL, 0, kWidget_Normal)) {
    Settings_DefaultButtons(s);  // buttons and Circle Pad; hotkeys are on the SAVE page
    Changed();
    Menu_ShowMessage("DEFAULT CONTROLS");
  }
}

static void PageStates(void) {
  Settings *s = &g_settings;
  char buf[48];
  snprintf(buf, sizeof(buf), "%d", s->state_slot);
  int e = Menu_RowChoice("SLOT", buf, kRowValueColor, NULL);
  if (e == kRow_Left)
    s->state_slot = s->state_slot > 1 ? s->state_slot - 1 : kStateSlots, Changed();
  else if (e != kRow_None)
    s->state_slot = s->state_slot < kStateSlots ? s->state_slot + 1 : 1, Changed();
  if (g_slot_info_for != s->state_slot) {
    States_Describe(s->state_slot, g_slot_info, sizeof(g_slot_info));
    g_slot_info_for = s->state_slot;
  }
  if (Menu_RowAction("SAVE STATE", NULL, 0, kWidget_Normal)) {
    States_Save(s->state_slot, buf, sizeof(buf));
    Menu_ShowMessage(buf);
    g_slot_info_for = -1;
    M.redraw = true;
  }
  if (Menu_RowAction("LOAD STATE", g_slot_info, T->dim, kWidget_Normal)) {
    States_Load(s->state_slot, buf, sizeof(buf));
    Menu_ShowMessage(buf);
    M.redraw = true;
  }
  if (Menu_RowAction(States_UndoIsReset() ? "UNDO RESET" : "UNDO LOAD", NULL, 0,
                     States_CanUndoLoad() ? kWidget_Normal : kWidget_Disabled)) {
    States_UndoLoad(buf, sizeof(buf));
    Menu_ShowMessage(buf);
    M.redraw = true;
  }
  Menu_RowHeader("HOTKEYS");
  char keys[40];
  for (int i = 0; i < kHotkey_Count; i++) {
    int what = kCapture_HotkeyBase + i;
    if (M.capture == what)
      snprintf(keys, sizeof(keys), "PRESS...");
    else
      Settings_HotkeyText(s, i, keys, sizeof(keys));
    if (Menu_RowAction(kHotkeyNames[i], keys, kRowValueColor, kWidget_Normal))
      StartCapture(what, "HOLD ANY MODIFIER, THEN PRESS");
  }
  if (Menu_RowAction("DEFAULT HOTKEYS", NULL, 0, kWidget_Normal)) {
    Settings_DefaultHotkeys(s);
    Changed();
    Menu_ShowMessage("DEFAULT HOTKEYS");
  }
}

static bool Bare(void);

// While playing, the screen shows the theme's picture (or nothing: SCREEN OFF).
static bool ScreenLitWhilePlaying(void) {
  return !g_settings.screen_off;
}

static void BareClear(int x, int y, int w, int h) {
  if (M.live)
    Ui_FillRect(x, y, w, h, kUiTransparent);  // the live background shows through
  else
    Ui_CopyRect(ScreenLitWhilePlaying() ? MenuTheme_Idle() : NULL, x, y, w, h);
}

// LEVEL while playing (menu hidden, screen lit): the screen is see-through and the GPU
// draws the background under it, live or the CPU picture, with the game's fades
// (bottom_3ds.c). A change redraws the screen.
static void UpdateBackground(bool lit) {
  bool on = lit && MenuTheme_IsLevel() && (M.state == kMenu_Hidden || Bare());
  BottomBg bg;
  MenuTheme_Background(&bg);
  Bottom_SetBackground(on, &bg);
  if (on != M.live)
    M.live = on, M.redraw = true;
}

static void DrawDebugLine(int row) {
  int y = kDebugY + row * 8;
  if (Bare())
    BareClear(0, y, kUiW, 8);
  else
    Ui_ClearRect(0, y, kUiW, 8);
  Ui_Text(4, y, M.debug[row], Bare() ? UI_RGB(255, 255, 255) : T->text, 1);
  memcpy(M.debug_shown[row], M.debug[row], sizeof(M.debug[row]));
}

static void PageDebug(void) {
  if (M.drawing)
    for (int i = 0; i < kMenuDebugLines; i++)
      DrawDebugLine(i);
  // In the footer (the text fills the list area). The CPU renderer is the reference
  // (pixel-exact upstream PPU), for checking the GPU one.
  Settings *s = &g_settings;
  FixedRow(4, kHideY, 104, kHideH);
  // (GPU > TEST: the GPU test, see main_3ds.c; it runs when the game does.)
  const char *r = !s->gpu_renderer ? "CPU" : GpuTest_Running() ? "TEST" : "GPU";
  int e = Menu_RowChoice("RENDERER", r, kRowValueColor, NULL);
  if (e != kRow_None && !GpuTest_Running()) {
    if (s->gpu_renderer && e != kRow_Left)
      GpuTest_Start(), M.redraw = true;
    else
      s->gpu_renderer = !s->gpu_renderer, Changed();
  }
  // LIVE: hiding the menu (from any page) keeps these numbers on screen while playing.
  FixedRow(112, kHideY, 72, kHideH);
  if (ToggleRow("LIVE", &s->debug_live))
    Changed();
  // C1: where audio is generated and, on an Old 3DS's core 1, audio's share of it (tests,
  // not saved: at every start core 1 at 50 %, or smw.ini's [Sound] AudioCore). Watch line
  // 4 (AUDIO, MAX, UND, Q), line 8's WAKE and SPC/DSP, line 10's first S (starting the idle
  // GPU) and the FPS, listen for crackling. Right / A: 80 70 60 50 40 30 % on core 1, then
  // MAIN (the main core above the game: the share goes back to 50, so only the core differs
  // from the start), then 80 again; left the other way. A New 3DS (no share): C2 and MAIN.
  // (No room in the footer for a row of its own: the 19 lines of stats fill the list area.)
  static const int kShares[] = { 80, 70, 60, 50, 40, 30 };
  enum { kNumShares = sizeof(kShares) / sizeof(kShares[0]), kAtMain = kNumShares,
         kNumAt, kStartShare = 50 };
  int core = Audio_GetCore(), cur = Audio_GetCore1Limit(), at = 0;
  for (int k = 0; k < kNumShares; k++)
    if (kShares[k] == cur)
      at = k;
  bool on_main = core == 0;
  if (on_main)
    at = kAtMain;
  char label[12] = "--", share[8] = "";
  if (on_main)
    snprintf(label, sizeof(label), "MAIN");
  else if (core > 0)
    snprintf(label, sizeof(label), "C%d", core);
  if (core == 1 && cur)
    snprintf(share, sizeof(share), "%d%%", cur);
  FixedRow(188, kHideY, 64, kHideH);
  e = Menu_RowChoice(label, share, kRowValueColor, NULL);
  if (e != kRow_None && core >= 0) {
    if (!cur) {  // C2 <-> MAIN
      Audio_SetCoreChoice(on_main ? kAudioCore_Auto : kAudioCore_Main);
    } else {
      // Down (left) or up (right / A, wrapping) to the next one the system accepts.
      for (int tries = 0; tries < kNumAt; tries++) {
        at = (at + (e == kRow_Left ? kNumAt - 1 : 1)) % kNumAt;
        if (at == kAtMain) {
          Audio_SetCore1Limit(kStartShare);
          if (Audio_SetCoreChoice(kAudioCore_Main))
            break;
        } else if (Audio_SetCore1Limit(kShares[at]) && (!on_main || Audio_SetCoreChoice(kAudioCore_Auto))) {
          break;
        }
      }
    }
    M.redraw = true;
  }
}

// Hidden with LIVE on: the screen stays lit with the stats, whichever page the menu was
// on when it was hidden.
static bool LiveStats(void) {
  return g_settings.debug_live;
}

// Hidden with DEBUG CONTROLS on (CHEATS page, DEBUG MODE on): the screen stays lit with
// the debug controls; the LIVE stats come first.
static bool HelpShown(void) {
  return !LiveStats() && Cheats_DebugHelpOn();
}

// Hiding the menu keeps the screen lit (a peek that doesn't time out).
static bool StaysLit(void) {
  return LiveStats() || Cheats_DebugHelpOn();
}

bool Menu_StatsShown(void) {
  bool menu_shown = M.state == kMenu_Open || M.state == kMenu_Live;
  return (M.page == kPage_Debug && menu_shown) || (Bare() && LiveStats());
}

// While playing (menu hidden), the screen only lights up with text on black: a message
// ("SAVED STATE 3"), and with LIVE (DEBUG page) on, the stats.
static bool Bare(void) {
  return M.state == kMenu_Peek;
}

static void BareMessage(void) {
  if (LiveStats() || HelpShown()) {
    // Under the stats or the debug controls, small.
    BareClear(0, kMenuRuleBottom, kUiW, kUiH - kMenuRuleBottom);
    if (M.msg[0])
      Ui_Text((kUiW - Ui_TextWidth(M.msg, 1)) / 2, kMsgY + 5, M.msg, UI_RGB(248, 208, 0), 1);
    return;
  }
  // Alone: large, in the middle of the screen.
  BareClear(0, 0, kUiW, kUiH);
  char lines[kMaxMsgLines][kMaxMsgLine + 1];
  int n = WrapMessage(M.msg, kUiW / 16, lines);
  for (int i = 0; i < n; i++)
    Ui_Text((kUiW - Ui_TextWidth(lines[i], 2)) / 2, kUiH / 2 - n * 12 + i * 24 + 4, lines[i], UI_RGB(248, 208, 0), 2);
}

// DEBUG CONTROLS: a title, where the game is, each control (the buttons large, what they
// do small under them), a note; above the message line (kMenuRuleBottom).
static void DrawDebugHelp(void) {
  DebugHelp h;
  Cheats_DebugHelp(&h);
  M.help_id = h.id;
  const uint16_t yellow = UI_RGB(248, 208, 0), white = UI_RGB(255, 255, 255), dim = UI_RGB(184, 184, 184);
  Ui_Text((kUiW - Ui_TextWidth("DEBUG MODE", 2)) / 2, 8, "DEBUG MODE", yellow, 2);
  if (h.where[0])
    Ui_Text((kUiW - Ui_TextWidth(h.where, 1)) / 2, 30, h.where, dim, 1);
  int y = 48;
  for (int i = 0; i < h.n; i++, y += 32) {
    Ui_Text(16, y, h.key[i], yellow, 2);
    Ui_Text(16, y + 18, h.what[i], white, 1);
  }
  if (h.note)
    Ui_Text((kUiW - Ui_TextWidth(h.note, 1)) / 2, y + 4, h.note, dim, 1);
}

static void BareDraw(void) {
  BareClear(0, 0, kUiW, kUiH);
  if (LiveStats())
    for (int i = 0; i < kMenuDebugLines; i++)
      DrawDebugLine(i);
  else if (HelpShown())
    DrawDebugHelp();
  BareMessage();
}

// ---------------------------------------------------------------------------
// Header, footer, scrolling

static void Header(void) {
  DrawButton(kPrevX, kHeadBtnY, kHeadBtnW, kHeadBtnH, UI_LEFT "L", false);
  DrawButton(kNextX, kHeadBtnY, kHeadBtnW, kHeadBtnH, "R" UI_RIGHT, false);
  const char *name = kPageNames[M.page];
  Ui_Text((kUiW - Ui_TextWidth(name, 2)) / 2, 6, name, T->title, 2);
  int x0 = kUiW / 2 - (kPage_Count * 8 - 4) / 2;
  for (int i = 0; i < kPage_Count; i++)
    Ui_FillRect(x0 + i * 8, 26, 4, 4, i == M.page ? T->dot_on : T->dot_off);
}

static bool Scrolls(void) {
  return M.list_rows > kMenuVisibleRows;
}

static int MaxScroll(void) {
  return Scrolls() ? M.list_rows - kMenuVisibleRows : 0;
}

static void ScrollColumn(void) {
  if (!Scrolls())
    return;
  int y_up = kMenuListY, y_down = kMenuListY + (kMenuVisibleRows - 1) * kMenuRowPitch;
  Ui_Text(kScrollX + 4, y_up + 8, UI_UP, M.scroll > 0 ? T->text : T->dot_off, 1);
  Ui_Text(kScrollX + 4, y_down + 8, UI_DOWN, M.scroll < MaxScroll() ? T->text : T->dot_off, 1);
  int top = y_up + kMenuRowH + 2, h = y_down - 2 - top;
  Ui_FillRect(kScrollX + 7, top, 2, h, T->track);
  int th = h * kMenuVisibleRows / M.list_rows;
  Ui_FillRect(kScrollX + 7, top + (h - th) * M.scroll / MaxScroll(), 2, th, T->dot_on);
}

static void FooterMessage(void) {
  Ui_ClearRect(0, kMenuRuleBottom + 1, kUiW, kHideY - 1 - (kMenuRuleBottom + 1));
  char lines[kMaxMsgLines][kMaxMsgLine + 1];
  int n = WrapMessage(M.msg, kMessageChars, lines);
  n = n > 2 ? 2 : n;
  for (int i = 0; i < n; i++) {
    int y = n == 2 ? kMsgY - 1 + i * 9 : kMsgY + 3;
    Ui_Text((kUiW - Ui_TextWidth(lines[i], 1)) / 2, y, lines[i], T->msg, 1);
  }
}

// The button hints for the selected row.
static void Hints(void) {
  if (M.state != kMenu_Open || M.page == kPage_Debug)
    return;
  const Row *r = M.focus >= 0 && M.focus < g_num_rows && M.focus < kMaxRows ? &g_rows[M.focus] : NULL;
  char buf[48];
  if (M.sub_list && M.sub_alt && (!r || r->kind == kKind_Action))
    snprintf(buf, sizeof(buf), UI_UP UI_DOWN " MOVE  A %s  X %s  B BACK", M.sub_action ? M.sub_action : "OK", M.sub_alt);
  else if (M.sub_list && (!r || r->kind == kKind_Action))
    snprintf(buf, sizeof(buf), UI_UP UI_DOWN UI_LEFT UI_RIGHT " MOVE  A %s  B BACK", M.sub_action ? M.sub_action : "OK");
  else if (!r || r->kind == kKind_Action)
    snprintf(buf, sizeof(buf), UI_UP UI_DOWN " MOVE  A %s  B HIDE", r && r->action ? r->action : "OK");
  else if (r->kind == kKind_Choice && r->action)
    snprintf(buf, sizeof(buf), UI_LEFT UI_RIGHT " CHANGE  A %s  B HIDE", r->action);
  else
    snprintf(buf, sizeof(buf), UI_UP UI_DOWN " MOVE  " UI_LEFT UI_RIGHT " CHANGE  B HIDE");
  TextFit(kHintX, kHintY, buf, T->hint, kHideX - 4 - kHintX);
}

static void Footer(void) {
  FooterMessage();
  Hints();
  DrawButton(kHideX, kHideY, kHideW, kHideH, "HIDE", false);
}

static void Page(void) {
  switch (M.page) {
  case kPage_Game: PageGame(); break;
  case kPage_Video: PageVideo(); break;
  case kPage_Sound: PageSound(); break;
  case kPage_Pad: PagePad(); break;
  case kPage_States: PageStates(); break;
  case kPage_Cheats: CheatsPage(); break;
  case kPage_Debug: PageDebug(); break;
  }
}

static void Pass(bool drawing) {
  M.drawing = drawing;
  g_num_rows = g_num_list_rows = 0;
  M.fixed_pending = false;
  M.sub_list = false;
  M.sub_alt = NULL;
  if (drawing) {
    Ui_ClearRect(0, 0, kUiW, kUiH);
    Header();
  }
  Page();
  M.focus_next = false;
  M.list_rows = g_num_list_rows;
  if (M.focus_moved && M.focus < RowCount() && !g_rows[M.focus].fixed) {
    // A list opened on its chosen row: that row in the middle of the screen (or the
    // list's top, when the row is on its first screen).
    // (Menu_KeepPlaceOfFocus: on the screen row the cursor was on.)
    M.focus_moved = false;
    int li = g_rows[M.focus].list_index;
    if (M.keep_slot)
      M.scroll = li - (M.keep_slot - 1) < 0 ? 0 : li - (M.keep_slot - 1);
    else
      M.scroll = li < kMenuVisibleRows ? 0 : li - (kMenuVisibleRows - 1) / 2;
    M.keep_slot = 0;
    M.redraw = true;
  }
  if (M.scroll > MaxScroll())
    M.scroll = MaxScroll();
  if (drawing) {
    ScrollColumn();
    Footer();
  }
  M.drawing = false;
}

// The page's rows as they are now (no drawing, no event).
static void Collect(void) {
  g_ev.row = -1, g_ev.kind = kEv_None;
  Pass(false);
}

static void Draw(void) {
  Collect();  // (the row count decides the layout)
  // The rows may have changed since the last input (a list closed, a row disabled).
  int focus = M.focus;
  FixFocus();
  if (M.focus != focus)
    ShowFocused();
  Pass(true);
}

static void Deliver(int row, int kind, int x) {
  g_ev.row = row, g_ev.kind = kind, g_ev.x = x;
  Pass(false);
  g_ev.row = -1, g_ev.kind = kEv_None;
}

static int RowCount(void) {
  return g_num_rows < kMaxRows ? g_num_rows : kMaxRows;
}

// Scrolls so that the selected row is on screen.
static void ShowFocused(void) {
  if (M.focus < 0 || M.focus >= RowCount() || g_rows[M.focus].fixed)
    return;
  int li = g_rows[M.focus].list_index;
  if (li < M.scroll)
    M.scroll = li, M.redraw = true;
  else if (li >= M.scroll + kMenuVisibleRows)
    M.scroll = li - kMenuVisibleRows + 1, M.redraw = true;
}

// The selected row must be selectable (rows come and go, e.g. UNDO LOAD).
static void FixFocus(void) {
  int n = RowCount();
  if (M.focus >= 0 && M.focus < n && g_rows[M.focus].focusable)
    return;
  int start = M.focus < 0 ? 0 : M.focus >= n ? n - 1 : M.focus;
  for (int d = 0; d < n; d++) {
    if (start + d < n && g_rows[start + d].focusable) { M.focus = start + d; return; }
    if (start - d >= 0 && g_rows[start - d].focusable) { M.focus = start - d; return; }
  }
  M.focus = 0;
}

static void SwitchPage(int delta) {
  M.page = (M.page + delta + kPage_Count) % kPage_Count;
  M.focus = 0;
  M.rom_row_focus = false;
  M.scroll = 0;
  M.list_rows = 0;
  M.confirm_frames = 0;
  M.redraw = true;
  g_settings.menu_page = M.page;
  Settings_Changed();
  Collect();
  FixFocus();
}

// ---------------------------------------------------------------------------
// Showing and hiding

// Opens the gsp::Lcd service only for the call, like other homebrew (ftpd) does. A session
// kept open for the whole run is the suspect for the console freezing on HOME.
static void SetBottomBacklight(bool on) {
  if (R_FAILED(gspLcdInit()))
    return;
  if (on)
    GSPLCD_PowerOnBacklight(GSPLCD_SCREEN_BOTTOM);
  else
    GSPLCD_PowerOffBacklight(GSPLCD_SCREEN_BOTTOM);
  gspLcdExit();
}

static void Backlight(bool on) {
  if (on == !M.backlight_off)
    return;
  SetBottomBacklight(on);
  M.backlight_off = !on;
}

bool Menu_IsOpen(void) {
  return M.state == kMenu_Open;
}

void Menu_Open(void) {
  if (M.state == kMenu_Open)
    return;
  M.state = kMenu_Open;
  M.redraw = true;
  M.refresh_theme = true;
  Collect();
  FixFocus();
  Backlight(true);
  Audio_SetPaused(true);
  Menu_ShowMessage("L/R: PAGES  START: BACK TO THE GAME");
}

// The menu without pausing (PLAY WITH MENU): touch only, the buttons stay with the game.
static void ShowLive(void) {
  M.state = kMenu_Live;
  M.redraw = true;
  M.refresh_theme = true;
  Backlight(true);
}

void Menu_Hide(void) {
  if (M.capture != kCapture_None) {
    Input_CancelCapture();
    M.capture = kCapture_None;
  }
  M.confirm_frames = 0;
  M.state = StaysLit() ? kMenu_Peek : kMenu_Hidden;  // (LIVE stats, DEBUG CONTROLS: stays a peek)
  M.redraw = true;
  Backlight(M.state == kMenu_Peek || ScreenLitWhilePlaying());
  Audio_SetPaused(false);
}

// ---------------------------------------------------------------------------

static void AptHook(APT_HookType hook, void *param) {
  (void)param;
  // The HOME Menu and other apps get the bottom screen lit; turn it off again after.
  if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONEXIT) {
    if (M.backlight_off)
      SetBottomBacklight(true);
  } else if (hook == APTHOOK_ONRESTORE || hook == APTHOOK_ONWAKEUP) {
    if (M.backlight_off)
      SetBottomBacklight(false);
  }
}

void Menu_Init(void) {
  memset(&M, 0, sizeof(M));
  M.capture = kCapture_None;
  M.redraw = true;
  M.touch_row = -1;
  M.page = g_settings.menu_page >= 0 && g_settings.menu_page < kPage_Count ? g_settings.menu_page : 0;
  aptHook(&M.apt_cookie, AptHook, NULL);
  Ui_TakeScreen();
  MenuTheme_Select(g_settings.menu_theme);
  if (g_settings.menu_while_playing) {
    ShowLive();
  } else {
    // Start hidden, with a hint on the screen for a moment.
    M.state = kMenu_Hidden;
    Menu_ShowMessage("TOUCH THE SCREEN FOR THE MENU");
  }
}

void Menu_Shutdown(void) {
  Backlight(true);
  aptUnhook(&M.apt_cookie);
}

void Menu_ShowMessage(const char *msg) {
  snprintf(M.msg, sizeof(M.msg), "%s", msg);
  M.msg_frames = kMessageFrames;
  M.footer_dirty = true;
  if (M.state == kMenu_Hidden || M.state == kMenu_Peek) {
    // Hidden: light the screen for a moment to show it (the game keeps running).
    if (M.state == kMenu_Hidden)
      M.redraw = true;
    M.state = kMenu_Peek;
    M.peek_frames = kMessageFrames;
    Backlight(true);
  }
}

void Menu_DebugLine(int row, const char *fmt, ...) {
  if (row < 0 || row >= kMenuDebugLines)
    return;
  va_list va;
  va_start(va, fmt);
  vsnprintf(M.debug[row], sizeof(M.debug[row]), fmt, va);
  va_end(va);
}

void Menu_SetGameMode(uint8_t mode, uint8_t submap, bool layer2_level, uint8_t rollcall_screen) {
  // LEVEL theme: a new picture after each transition, once the new level, room or map
  // is on screen (the title screen: mode 0x07; a level or room has finished loading:
  // 0x14; the overworld, or another of its maps: 0x0E).
  bool arrived = (mode == 0x07 || mode == 0x14 || mode == 0x0E) &&
                 (mode != M.game_mode || (mode == 0x0E && submap != M.submap));
  if (arrived)
    M.level_delay = 8;
  M.game_mode = mode, M.submap = submap;
  // The overworld from loading it (0x0C) through its fade-in (0x0D) and the map (0x0E):
  // the bottom shows the map's part of the screen all along, not the whole screen in the
  // fades.
  bool overworld = mode >= 0x0C && mode <= 0x0E;
  // The enemy roll call: loading a screen (0x23), its fade-in (0x24), showing it (0x25),
  // its fade-out (0x26).
  bool roll_call = mode >= 0x23 && mode <= 0x26;
  // 0x0B fades out whatever is on screen: a level going to the overworld, or the
  // overworld itself going through a pipe or star to another map (Vanilla Dome): keep
  // the view it had. 0x0F likewise: the map's mosaic fade into a level, but also a level
  // fading out through a pipe or door into another room (taken for the overworld, the
  // bottom zoomed in on the map's part of the screen and showed BG2, the gameplay layer
  // in a layer-2 level).
  // Roll call screen 12 is Bowser and the Koopalings (InitializeEnemyRollcallLayerPositions
  // in smw_0c.c): black there.
  if (mode != 0x0B && mode != 0x0F)
    MenuTheme_SetScene(overworld ? kThemeScene_Overworld :
                       roll_call ? (rollcall_screen == 12 ? kThemeScene_Black : kThemeScene_RollCall) :
                       layer2_level ? kThemeScene_Layer2Level : kThemeScene_Level);
}

void Menu_SetSpecialWorldUnlocked(bool unlocked) {
  if (unlocked != M.special_unlocked) {
    M.special_unlocked = unlocked;
    if (M.page == kPage_Game)
      M.redraw = true;
  }
}

float Menu_TakeDrawMaxMs(void) {
  float ms = M.draw_max * 1000.0f / SYSCLOCK_ARM11;
  M.draw_max = 0;
  return ms;
}

// ---------------------------------------------------------------------------
// Input

static bool InBox(int tx, int ty, int x, int y, int w, int h) {
  return tx >= x && tx < x + w && ty >= y && ty < y + h;
}

// What a touch at (tx, ty) does to row i.
static int TouchEvent(const Row *r, int tx) {
  switch (r->kind) {
  case kKind_Choice:
    if (r->fixed)
      return kEv_Press;
    if (tx >= r->ax - 8 && tx < r->ax + 16)
      return kEv_Left;
    if (tx >= r->bx - 8 && tx < r->bx + 16)
      return kEv_Right;
    return kEv_Press;
  case kKind_Slider:
    return tx >= r->tx - 6 && tx < r->tx + r->tw + 6 ? kEv_Slide : kEv_None;
  case kKind_Action:
    return kEv_Press;
  }
  return kEv_None;
}

static void Scroll(int delta) {
  int s = M.scroll + delta;
  s = s < 0 ? 0 : s > MaxScroll() ? MaxScroll() : s;
  if (s == M.scroll)
    return;
  M.scroll = s;
  M.redraw = true;
  // Keep the selection on screen.
  Collect();
  int n = RowCount();
  if (M.focus < n && !g_rows[M.focus].fixed && !g_rows[M.focus].visible) {
    for (int i = 0; i < n; i++)
      if (g_rows[i].visible && g_rows[i].focusable && !g_rows[i].fixed) {
        M.focus = i;
        break;
      }
  }
}

static void TouchDown(int tx, int ty) {
  M.touch_row = -1;
  if (InBox(tx, ty, kPrevX - 4, 0, kHeadBtnW + 8, kMenuRuleTop)) {
    SwitchPage(-1);
    return;
  }
  if (InBox(tx, ty, kNextX - 4, 0, kHeadBtnW + 8, kMenuRuleTop)) {
    SwitchPage(1);
    return;
  }
  if (InBox(tx, ty, kHideX - 4, kHideY - 4, kHideW + 8, kHideH + 8)) {
    Menu_Hide();
    return;
  }
  Collect();
  if (Scrolls() && tx >= kScrollX - 2) {
    if (ty < kMenuListY + kMenuVisibleRows * kMenuRowPitch / 2)
      Scroll(-(kMenuVisibleRows - 1));
    else
      Scroll(kMenuVisibleRows - 1);
    return;
  }
  int n = RowCount();
  for (int i = 0; i < n; i++) {
    const Row *r = &g_rows[i];
    if (!r->visible || !r->focusable || !InBox(tx, ty, r->x, r->y - 1, r->w, r->h + 2))
      continue;
    if (M.focus != i)
      M.focus = i, M.redraw = true;
    int ev = TouchEvent(r, tx);
    M.touch_row = i, M.touch_event = ev;
    if (ev != kEv_None)
      Deliver(i, ev, tx);
    return;
  }
}

// A held touch repeats the arrows (after a moment) and drags sliders.
static void TouchHeld(int tx) {
  if (M.touch_row < 0)
    return;
  if (M.touch_event == kEv_Slide)
    Deliver(M.touch_row, kEv_Slide, tx);
  else if ((M.touch_event == kEv_Left || M.touch_event == kEv_Right) && M.held_frames > 20 && M.held_frames % 3 == 0)
    Deliver(M.touch_row, M.touch_event, tx);
}

static void MoveFocus(int dir) {
  int n = RowCount();
  for (int i = M.focus + dir; i >= 0 && i < n; i += dir) {
    if (g_rows[i].focusable) {
      M.focus = i;
      M.redraw = true;
      ShowFocused();
      return;
    }
  }
}

// A screen up or down a sub-list (left/right there).
static void PageFocus(int dir) {
  int n = RowCount();
  if (M.focus < 0 || M.focus >= n || g_rows[M.focus].fixed)
    return;
  int from = g_rows[M.focus].list_index, to = M.focus;
  for (int i = M.focus + dir; i >= 0 && i < n; i += dir) {
    if (!g_rows[i].focusable || g_rows[i].fixed)
      continue;
    to = i;
    if (abs(g_rows[i].list_index - from) >= kMenuVisibleRows - 1)
      break;
  }
  if (to == M.focus)
    return;
  // The page moves with the cursor, which keeps its place on the screen.
  M.scroll += g_rows[to].list_index - from;
  M.scroll = M.scroll < 0 ? 0 : M.scroll > MaxScroll() ? MaxScroll() : M.scroll;
  M.focus = to;
  M.redraw = true;
  ShowFocused();
}

static void HandleButtons(uint32_t down, uint32_t held) {
  if (down & KEY_B) {
    Collect();
    if (M.sub_list) {
      Deliver(-1, kEv_Back, 0);
      M.redraw = true;
      return;
    }
  }
  if (down & (KEY_START | KEY_B)) {
    Menu_Hide();
    return;
  }
  if (down & KEY_L) { SwitchPage(-1); return; }
  if (down & KEY_R) { SwitchPage(1); return; }

  Collect();
  FixFocus();

  // Directions, repeating while held.
  uint32_t dirs = held & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT);
  bool step = false;
  if (down & dirs) {
    M.key_repeat = 0;
    step = true;
  } else if (dirs) {
    M.key_repeat++;
    step = M.key_repeat > 18 && M.key_repeat % 4 == 0;
  }
  if (step) {
    if (dirs & KEY_UP)
      MoveFocus(-1);
    else if (dirs & KEY_DOWN)
      MoveFocus(1);
    else if (M.sub_list)
      PageFocus(dirs & KEY_LEFT ? -1 : 1);
    else if (M.focus < RowCount())
      Deliver(M.focus, dirs & KEY_LEFT ? kEv_Left : kEv_Right, 0);
  }
  if ((down & KEY_A) && M.focus < RowCount())
    Deliver(M.focus, kEv_Press, 0);
  else if ((down & KEY_X) && M.sub_list && M.focus < RowCount())
    Deliver(M.focus, kEv_Alt, 0);
}

bool Menu_Update(uint32_t down, uint32_t held) {
  if (M.state == kMenu_Hidden || M.state == kMenu_Peek) {
    if (down & KEY_TOUCH) {
      if (g_settings.menu_while_playing)
        ShowLive();
      else
        Menu_Open();
      M.ignore_touch = true;  // this touch only opens the menu
    } else if (M.state == kMenu_Peek && --M.peek_frames <= 0 && !StaysLit()) {
      M.state = kMenu_Hidden;
      M.redraw = true;
      Backlight(ScreenLitWhilePlaying());
    }
  }

  uint32_t keys, last;
  if (Input_CaptureDone(&keys, &last))
    FinishCapture(keys, last);

  if (M.msg_frames && --M.msg_frames == 0) {
    M.msg[0] = 0;
    M.footer_dirty = true;
  }
  if (M.confirm_frames && --M.confirm_frames == 0)
    M.redraw = true;

  if (!(held & KEY_TOUCH))
    M.ignore_touch = false, M.touch_row = -1;
  if ((M.state == kMenu_Open || M.state == kMenu_Live) && !M.ignore_touch) {
    bool touch_down = (down & KEY_TOUCH) != 0, touch_held = !touch_down && (held & KEY_TOUCH) != 0;
    if (touch_down || touch_held) {
      M.held_frames = touch_held ? M.held_frames + 1 : 0;
      touchPosition t;
      hidTouchRead(&t);
      if (touch_down && M.capture != kCapture_None) {
        // Touching anything stops assigning a button.
        Input_CancelCapture();
        M.capture = kCapture_None;
        M.redraw = true;
        Menu_ShowMessage("CANCELLED");
      } else if (touch_down) {
        TouchDown(t.px, t.py);
      } else {
        TouchHeld(t.px);
      }
    } else if (M.capture == kCapture_None && M.state == kMenu_Open) {
      HandleButtons(down, held);  // (while assigning, the buttons are being captured)
    }
  }
  if (M.luigi_pick)
    LuigiPicker();
  if (M.rom_pick)
    RomPicker();

  bool lit = M.state != kMenu_Hidden || ScreenLitWhilePlaying();
  if (!lit) {
    UpdateBackground(false);
    bool quit = g_quit_requested;
    g_quit_requested = false;
    return quit;  // the screen is off: nothing to draw
  }

  uint64_t t0 = svcGetSystemTick();
  if (M.refresh_theme) {
    // The menu opened: the LEVEL picture of what's on screen now, at once (paused).
    M.refresh_theme = false;
    if (M.state == kMenu_Open && MenuTheme_IsLevel()) {
      MenuTheme_Refresh();
      M.redraw = true;
    }
  }
  // LEVEL theme while playing: after a transition, a new picture, built a step per
  // frame (the game runs). With the menu hidden the picture fades and pixelates with
  // the top screen, and is black after a black screen until the next one is built:
  // then steps until about 3 ms have gone (the game is only fading in). With the
  // background drawn live by the GPU, the picture is only the fallback and the menu's
  // colors: no hurry. Under a see-through screen, a new picture needs no redraw.
  if (M.state != kMenu_Open && MenuTheme_IsLevel()) {
    if (M.state == kMenu_Hidden || Bare())
      MenuTheme_FollowScreen();
    if (M.level_delay && --M.level_delay == 0)
      MenuTheme_StartRefresh();
    uint64_t start = svcGetSystemTick();
    while (MenuTheme_Refreshing()) {
      if (MenuTheme_RefreshStep() && !M.live)
        M.redraw = true;
      if (!MenuTheme_Waiting() || Bottom_LiveAvailable() || svcGetSystemTick() - start > SYSCLOCK_ARM11 * 3 / 1000)
        break;
    }
  }
  UpdateBackground(true);
  if (Bare() && HelpShown()) {  // the debug controls for where the game is now
    DebugHelp h;
    Cheats_DebugHelp(&h);
    if (h.id != M.help_id)
      M.redraw = true;
  }
  if (M.redraw) {
    M.redraw = false;
    M.footer_dirty = false;
    if (M.state == kMenu_Hidden)
      BareClear(0, 0, kUiW, kUiH);
    else if (Bare())
      BareDraw();
    else
      Draw();
  } else {
    bool menu_shown = M.state == kMenu_Open || M.state == kMenu_Live;
    if (M.footer_dirty) {
      M.footer_dirty = false;
      M.drawing = true;
      if (Bare())
        BareMessage();
      else if (menu_shown)
        FooterMessage();
      M.drawing = false;
    }
    if (Menu_StatsShown()) {
      for (int k = 0; k < kMenuDebugLines; k++) {
        int row = M.debug_next;
        M.debug_next = (M.debug_next + 1) % kMenuDebugLines;
        if (strcmp(M.debug[row], M.debug_shown[row]) != 0) {
          DrawDebugLine(row);
          break;
        }
      }
    }
  }
  uint64_t dt = svcGetSystemTick() - t0;
  if (dt > M.draw_max)
    M.draw_max = dt;

  bool quit = g_quit_requested;
  g_quit_requested = false;
  return quit;
}
