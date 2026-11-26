// Looks for the bottom-screen menu (the GAME page's THEME option).
//
// A theme is a set of colors and a background picture, built once when the theme is
// chosen (and, for LEVEL, each time the menu opens and after each transition). Redrawing
// the menu copies the picture, so a theme costs nothing per frame (LEVEL while playing:
// the GPU draws the background every frame, see bottom_3ds.c).
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Layout of the list menu (menu_3ds.c), which the backgrounds follow.
enum {
  kMenuRuleTop = 33,      // line under the header
  kMenuListY = 36,        // first row
  kMenuRowPitch = 26,
  kMenuRowH = 24,
  kMenuVisibleRows = 6,
  kMenuRuleBottom = 196,  // line over the footer
};

enum ThemeBackground { kThemeBg_Solid, kThemeBg_Gradient, kThemeBg_Stars, kThemeBg_Planks, kThemeBg_Level };
enum ThemeHighlight { kThemeHl_Bar, kThemeHl_Invert, kThemeHl_Cursor };
enum ThemeSeparator { kThemeSep_Line, kThemeSep_Zebra, kThemeSep_None };

// Colors are RGB565.
typedef struct MenuTheme {
  uint8_t background, highlight, separator;
  bool banner;       // the header on a band of banner_color
  bool window;       // the list in a frame like SMW's message box (no rules)
  bool btn_outline;  // buttons drawn as an outline in the text color
  uint16_t bg0, bg1, banner_color, rule;
  uint16_t title, text, dim, value, arrows, danger;
  uint16_t hl_fill, hl_frame, hl_text, cursor;  // the selected row
  uint16_t sep, zebra0, zebra1;
  uint16_t accent, accent_hi, track;            // sliders
  uint16_t btn, btn_hi, btn_text;
  uint16_t msg, hint, dot_on, dot_off;
} MenuTheme;

enum { kMenuThemes = 11, kMenuTheme_Level = 10 };

extern MenuTheme g_menu_theme;
const char *MenuTheme_Name(int i);
// Makes theme i current: its colors and background (Ui_SetBackground). Needs Ui_Init.
void MenuTheme_Select(int i);
bool MenuTheme_IsLevel(void);
// What's on screen, for LEVEL: a level (its background is BG2), a level whose BG2 is
// part of the level itself (moving ground; the background is BG3, if any), the overworld
// (only the map inside its border), the ending's enemy roll call (BG2 as one continuous
// picture, see BottomBg.continuous).
enum ThemeScene { kThemeScene_Level, kThemeScene_Layer2Level, kThemeScene_Overworld, kThemeScene_RollCall,
                  kThemeScene_Black };  // black: the roll call's Bowser and Koopalings screen
void MenuTheme_SetScene(int scene);
// In a level outside its goal transition, on the overworld outside a map switch, while a
// message box is open (opening, closing), a castle's or ghost house's entrance scene
// fades out (its open doorway) or a spotlight sprite is active (Bowser's castle's dark
// room): the live background isn't masked by the top screen's black (see
// BottomBg.unmasked).
void MenuTheme_SetUnmasked(bool on);
// A path being revealed on the overworld: the live background stays as it was (see
// BottomBg.held).
void MenuTheme_SetHeld(bool on);
// A level's end (end-level timer): in a level whose layer 2 is part of the level, the
// picture layer (BG3) holds COURSE CLEAR and the tally, so only the backdrop is shown
// (see BottomBg.no_layer).
void MenuTheme_SetLevelEnd(bool on);
// Bowser's battle still going (its end-of-battle flag $190D clear): the bottom screen
// flashes with the lightning, not with the fireworks after the battle.
void MenuTheme_SetSkyFlash(bool on);
// LEVEL: colors and pictures from the background layer on screen now, at once (a few
// milliseconds; when the game is paused, e.g. the menu opens).
void MenuTheme_Refresh(void);
// The same in steps, for while the game runs: Start, then one Step per frame (a few
// milliseconds at most) until a Step returns true (the new pictures are in place).
void MenuTheme_StartRefresh(void);
bool MenuTheme_RefreshStep(void);
bool MenuTheme_Refreshing(void);
// The theme's picture without the menu (rules, bands, stripes): what the bottom screen
// shows while playing (LEVEL: see MenuTheme_Background).
const uint16_t *MenuTheme_Idle(void);
// LEVEL while playing (menu hidden), once per frame: follows the top screen's fades
// (brightness, mosaic); after a black screen, starts the new scene's picture as the
// screen comes back.
void MenuTheme_FollowScreen(void);
// The picture is of the scene before a black screen and its replacement is being built
// (until then the bottom screen is black, unless the background is live: step faster).
bool MenuTheme_Waiting(void);
// LEVEL while playing: the bottom screen's background (bottom_3ds.c), live or g_idle,
// with the fades MenuTheme_FollowScreen saw.
struct BottomBg;
void MenuTheme_Background(struct BottomBg *bg);
