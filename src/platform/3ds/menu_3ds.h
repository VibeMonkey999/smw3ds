// The bottom-screen menu.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "ui_3ds.h"

// It is hidden (game running; the bottom screen shows the theme's picture, or is off
// with the SCREEN OFF option) until the screen is touched; then it is open: the game is
// paused and the buttons drive the menu (D-pad, A, L/R pages, START/B or HIDE to go
// back). Touch works too.
void Menu_Init(void);       // after the assets and settings are loaded; takes the screen
void Menu_Shutdown(void);   // backlight back on
// Once per loop: touch, buttons (when open) and drawing. `down`/`held` are
// hidKeysDown/hidKeysHeld. Returns true when the player chose Exit.
bool Menu_Update(uint32_t down, uint32_t held);
bool Menu_IsOpen(void);     // the game is paused
bool Menu_StatsShown(void);  // the DEBUG page's stats are on the bottom screen
void Menu_Open(void);
void Menu_Hide(void);
// A short message in the footer, e.g. "SAVED STATE 3" (shown for a few seconds; when
// hidden, the screen lights up for that long, without pausing).
void Menu_ShowMessage(const char *msg);
// Debug page text, one line per row (formatted once a second by the caller).
enum { kMenuDebugLines = 19, kMenuDebugCols = 39 };
void Menu_DebugLine(int row, const char *fmt, ...);
// The game mode ($0100) and overworld submap ($1F11), every frame: the LEVEL theme
// rebuilds its picture after each transition (level, room, map).
// `layer2_level`: the level's layer 2 is part of the level (moving ground), not its
// background.
void Menu_SetGameMode(uint8_t mode, uint8_t submap, bool layer2_level, uint8_t rollcall_screen);
// Whether the loaded save has beaten the Special World (shows the look option).
void Menu_SetSpecialWorldUnlocked(bool unlocked);
// Time spent drawing the menu (ms, maximum since the last call), for the debug page.
float Menu_TakeDrawMaxMs(void);

// Pages are lists of rows (menu_3ds.c, cheats_3ds.c). A page function calls the row
// functions in order, both to draw the page and for each input; in an input pass a row
// returns what happened to it. Six rows are on screen; longer pages scroll.
enum RowEvent { kRow_None, kRow_Left, kRow_Right, kRow_Press };
enum WidgetStyle { kWidget_Normal, kWidget_Disabled, kWidget_Danger };
enum { kRowValueColor = -1 };  // the theme's color for values
// "LABEL      < VALUE >": left/right change it (repeating while held). A gives kRow_Press;
// with an `action` ("SET") the hints say "A SET", otherwise A means the next value.
// `color`: RGB565 or kRowValueColor.
int Menu_RowChoice(const char *label, const char *value, int color, const char *action);
// "LABEL   [=====    ] 80%": 0..100 in steps of 5. Returns true when it changed.
bool Menu_RowSlider(const char *label, int *value);
// "LABEL          RIGHT": returns true when pressed (A or a touch). Disabled rows can't
// be selected.
bool Menu_RowAction(const char *label, const char *right, int right_color, int style);
// "LABEL          VALUE", a row that opens a list of values (the page shows that list
// instead): returns true when pressed; the hints say "A <action>" ("LIST").
bool Menu_RowOpen(const char *label, const char *value, int color, const char *action);
void Menu_RowHeader(const char *text);  // a section title (not selectable)
void Menu_RowNote(const char *text);    // a line of dim text (not selectable)
bool Menu_Drawing(void);
void Menu_Redraw(void);   // ask for the page to be drawn again (state changed)
// Long lists (cheats_3ds.c: item box values, levels):
// Whether the next list row is drawn now (a drawing pass, on screen): only those need
// their text formatted.
bool Menu_RowShown(void);
// The next row gets the cursor, scrolled into view (call once, when a list opens).
void Menu_FocusNextRow(void);
// Call in a pass of a page that is a list picked from another row: B goes back (this
// returns true in that pass) instead of hiding the menu, left/right jump a screen, and
// the hints say "A <action>".
bool Menu_SubList(const char *action);
// In such a list, X on a row too (the hints say "X <alt>"); Menu_RowAlt after a row:
// whether X was pressed on it.
void Menu_SubListAlt(const char *alt);
bool Menu_RowAlt(void);
// The next row that takes the cursor (Menu_FocusNextRow) stays on the screen row the
// cursor is on now, instead of the middle (rows were added or removed above it).
void Menu_KeepPlaceOfFocus(void);

// cheats_3ds.c (the menu runs between frames, so cheats apply there directly)
void CheatsPage(void);
void Menu_SetOnOverworld(bool on);  // the WORLD cheats only work on the overworld
// Before every game frame (game mode $0100): the ON/OFF cheats of the CHEATS page are
// settings (smw.ini); this puts them in the game's RAM.
void Cheats_BeforeFrame(int game_mode);
// DEBUG CONTROLS: with DEBUG MODE on, the debug controls on the bottom screen while
// playing (menu_3ds.c draws them), those of where the game is: a level, the map or a
// castle's cutscene, with what's on now (the L+A mode, Yoshi's color, the castle).
enum { kDebugHelpRows = 4 };
typedef struct DebugHelp {
  const char *where;                 // "IN A LEVEL"...
  int n;                             // rows
  const char *key[kDebugHelpRows];   // the buttons
  char what[kDebugHelpRows][40];     // what they do
  const char *note;                  // a line under them, or NULL
  int id;                            // changes when the text does
} DebugHelp;
bool Cheats_DebugHelpOn(void);
void Cheats_DebugHelp(DebugHelp *h);
