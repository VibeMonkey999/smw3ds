// The CHEATS menu page (docs/CHEATS.md). The cheats themselves are in
// src/cheats.c; the menu runs between frames, so they're applied right away.
//
// One list in two sections. PLAYER: power-up, item box (set, or locked: SELECT drops
// the item and it stays in the box) and Yoshi (with the labelled invalid values), lives,
// the level timer, infinite time and lives, invincibility, moon jump, super speed. WORLD (overworld
// only): unlock all levels and paths, all switch palaces, level select, save the game.
//
// ITEM BOX and GO TO open a list of all their values (A on the row, which shows the
// value set last; it has no left/right): the page then shows that list instead, A picks
// a value (sets the item / goes to the level), B or BACK returns. The page's row has the
// item's short name (sprite_names.c), the list the full one.
//
// Favorites, in both lists (kept in smw.ini, so they stay between playthroughs): X on a
// value adds it or removes it; the list shows them first, in a section of their own, and
// tagged FAV in their usual places.
//
// The page's settings stay between sessions too (smw.ini, g_settings.cheat_*): the
// ON/OFF cheats and the values last picked. The ON/OFF ones are settings, not game state:
// Cheats_BeforeFrame puts them in the game's RAM before every frame, so they also stay
// on after a reset or loading a save state (one saved without them). Not while the title
// screen's demo plays (its recorded input would go astray).
#include <stdio.h>
#include <string.h>

#include "menu_3ds.h"
#include "menu_theme_3ds.h"
#include "settings_3ds.h"
#include "cheats.h"
#include "smw_rtl.h"

static bool g_on_overworld;
static int g_game_mode;  // of the last frame

// The list shown instead of the page, and which row gets the cursor when the page
// changes: a list opens on its current value, and closing it goes back to its row.
enum { kList_None, kList_ItemBox, kList_Levels };
static int g_list, g_shown;  // g_shown: the one this pass draws (g_list may change mid-pass)
static int g_focus_list = -1, g_focus_key;

static void FocusLater(int list, int key) {
  g_focus_list = list, g_focus_key = key;
  Menu_Redraw();
}

// Before each row that may get the cursor.
static void FocusKey(int key) {
  if (g_focus_list == g_shown && g_focus_key == key) {
    Menu_FocusNextRow();
    g_focus_list = -1;
  }
}

static void OpenList(int list, int current) {
  g_list = list;
  FocusLater(list, current);
}

static void CloseList(void) {
  FocusLater(kList_None, g_list);
  g_list = kList_None;
}

void Menu_SetOnOverworld(bool on) {
  if (on != g_on_overworld) {
    g_on_overworld = on;
    Menu_Redraw();
  }
}

// ---------------------------------------------------------------------------
// The ON/OFF cheats: g_settings.cheat_flags -> the game's RAM

// A hand-edited smw.ini may lock an item-box value that would crash the game: no lock.
static void DropBlockedItem(void) {
  int kind;
  Cheat_ItemBoxLabel((uint8)g_settings.cheat_item, &kind);
  if (kind == kCheatValue_Blocked) {
    g_settings.cheat_item = 1;
    g_settings.cheat_flags &= ~kSmwCheat_ItemBoxLock;
    Settings_Changed();
  }
}

// Only writes when the RAM differs (a reset, a save state, the game clearing it, a
// change in the menu), so normally it's two byte compares a frame.
static void ApplyCheatFlags(void) {
  uint8 want = g_game_mode <= 0x07 ? 0 : g_settings.cheat_flags & kCheatSettingFlags;  // 0-7: title, demo
  uint8 others = kCheatSettingFlags & ~kSmwCheat_ItemBoxLock;
  uint8 flags = Cheat_Flags();
  if ((flags & others) != (want & others))
    Cheat_SetFlags((flags & ~others) | (want & others));
  // The lock through Cheat_LockItemBox: it fills the box when it comes on.
  if (want & kSmwCheat_ItemBoxLock) {
    if (!Cheat_ItemBoxLocked() || g_ram[kSmwRam_cheat_item_box] != g_settings.cheat_item)
      Cheat_LockItemBox(true, (uint8)g_settings.cheat_item);
  } else if (Cheat_ItemBoxLocked()) {
    Cheat_LockItemBox(false, 0);
  }
}

void Cheats_BeforeFrame(int game_mode) {
  static bool checked;
  if (!checked)
    DropBlockedItem(), checked = true;
  g_game_mode = game_mode;
  ApplyCheatFlags();
}

static void SetCheatSetting(uint8 flag, bool on) {
  g_settings.cheat_flags = on ? g_settings.cheat_flags | flag : g_settings.cheat_flags & ~flag;
  Settings_Changed();
  ApplyCheatFlags();
  Menu_Redraw();
}

static int KindColor(int kind) {
  return kind == kCheatValue_Normal ? g_menu_theme.text :
         kind == kCheatValue_Invalid ? UI_RGB(248, 208, 0) : g_menu_theme.danger;
}

// "LABEL  < 02 CAPE >": left/right step through lo..hi (wrapping), A applies it. Returns
// true when A was pressed on a value that may be applied.
static bool ValueRow(const char *label, int *v, int lo, int hi, const char *text, int kind,
                     const char *action) {
  int e = Menu_RowChoice(label, text, KindColor(kind), action);
  if (e == kRow_Left)
    *v = *v > lo ? *v - 1 : hi, Settings_Changed(), Menu_Redraw();
  else if (e == kRow_Right)
    *v = *v < hi ? *v + 1 : lo, Settings_Changed(), Menu_Redraw();
  if (e == kRow_Press && kind == kCheatValue_Blocked)
    Menu_ShowMessage("THAT VALUE WOULD CRASH THE GAME");
  return e == kRow_Press && kind != kCheatValue_Blocked;
}

static void FlagRow(const char *label, uint8 flag) {
  bool on = (g_settings.cheat_flags & flag) != 0;
  if (Menu_RowChoice(label, on ? "ON" : "OFF", kRowValueColor, NULL) != kRow_None)
    SetCheatSetting(flag, !on);
}

// ---------------------------------------------------------------------------
// Favorites (g_settings, saved in smw.ini): item-box values and levels

enum { kFavKey = 0x100 };  // focus keys of the FAVORITES rows (the other rows: the value)

typedef struct Favorites { uint8_t *v; int *num; int max; } Favorites;
static const Favorites kItemFavs = { g_settings.item_favorites, &g_settings.num_item_favorites, kItemFavorites };
static const Favorites kLevelFavs = { g_settings.level_favorites, &g_settings.num_level_favorites, kLevelFavorites };

static int FavoriteIndex(const Favorites *f, int v) {
  for (int i = 0; i < *f->num; i++)
    if (f->v[i] == v)
      return i;
  return -1;
}

static void RemoveFavorite(const Favorites *f, int i) {
  (*f->num)--;
  memmove(&f->v[i], &f->v[i + 1], *f->num - i);
  Settings_Changed();
}

// A hand-edited smw.ini may name item-box values that would crash the game: those go.
static void DropBlockedFavorites(void) {
  for (int i = *kItemFavs.num - 1; i >= 0; i--) {
    int kind;
    Cheat_ItemBoxLabel(kItemFavs.v[i], &kind);
    if (kind == kCheatValue_Blocked)
      RemoveFavorite(&kItemFavs, i);
  }
}

// `what` names it in the message ("01", "DONUT PLAINS 1").
static void ToggleFavorite(const Favorites *f, int v, const char *what) {
  int i = FavoriteIndex(f, v);
  char msg[64];
  if (i >= 0) {
    RemoveFavorite(f, i);
    snprintf(msg, sizeof(msg), "%s REMOVED FROM FAVORITES", what);
  } else if (*f->num >= f->max) {
    snprintf(msg, sizeof(msg), "FAVORITES FULL (%d): REMOVE ONE FIRST", f->max);
  } else {
    f->v[(*f->num)++] = (uint8)v;
    Settings_Changed();
    snprintf(msg, sizeof(msg), "%s ADDED TO FAVORITES", what);
  }
  Menu_ShowMessage(msg);
  Menu_Redraw();
}

// After a list row: whether X was pressed on it. In its usual place, the cursor then
// stays on it as the FAVORITES rows above change. (In that section it stays on the same
// row: the next favorite, after a removal.)
static bool FavoriteAlt(int list, int key) {
  if (!Menu_RowAlt())
    return false;
  if (!(key & kFavKey)) {
    Menu_KeepPlaceOfFocus();
    FocusLater(list, key);
  }
  return true;
}

static void Done(int kind, const char *what) {
  char msg[48];
  if (kind == kCheatValue_Invalid)
    snprintf(msg, sizeof(msg), "%s SET (INVALID VALUE: MAY GLITCH)", what);
  else
    snprintf(msg, sizeof(msg), "%s SET", what);
  Menu_ShowMessage(msg);
}

static void SectionPlayer(void) {
  char text[24];
  int kind;
  Menu_RowHeader("PLAYER");
  Settings *s = &g_settings;
  const char *name = Cheat_PowerUpLabel((uint8)s->cheat_power, &kind);
  snprintf(text, sizeof(text), "%02X %s", s->cheat_power, name);
  if (ValueRow("POWER-UP", &s->cheat_power, 0, 255, text, kind, "SET"))
    Cheat_SetPowerUp((uint8)s->cheat_power), Done(kind, "POWER-UP");

  int item = s->cheat_item;
  name = Cheat_ItemBoxLabel((uint8)item, &kind);
  snprintf(text, sizeof(text), "%02X %s", item, name);
  FocusKey(kList_ItemBox);
  if (Menu_RowOpen("ITEM BOX", text, KindColor(kind), "LIST"))
    OpenList(kList_ItemBox, FavoriteIndex(&kItemFavs, item) >= 0 ? kFavKey | item : item);
  // Locks the value above (or unlocks); while locked, SET changes the locked value.
  bool locked = (s->cheat_flags & kSmwCheat_ItemBoxLock) != 0;
  if (Menu_RowChoice("LOCK ITEM BOX", locked ? "ON" : "OFF", kRowValueColor, NULL) != kRow_None) {
    if (locked) {
      SetCheatSetting(kSmwCheat_ItemBoxLock, false);
      Menu_ShowMessage("ITEM BOX UNLOCKED");
    } else if (kind == kCheatValue_Blocked) {
      Menu_ShowMessage("THAT VALUE WOULD CRASH THE GAME");
    } else {
      SetCheatSetting(kSmwCheat_ItemBoxLock, true);
      char msg[48];
      snprintf(msg, sizeof(msg), "ITEM BOX LOCKED: %s", Cheat_ItemBoxFullLabel((uint8)item, &kind));
      Menu_ShowMessage(msg);
    }
  }

  name = Cheat_YoshiLabel((uint8)s->cheat_yoshi, &kind);
  snprintf(text, sizeof(text), "%02X %s", s->cheat_yoshi, name);
  if (ValueRow("YOSHI", &s->cheat_yoshi, 0, 255, text, kind, "GIVE")) {
    Cheat_GiveYoshi((uint8)s->cheat_yoshi);
    Menu_ShowMessage(s->cheat_yoshi ? "YOSHI COMES IN THE NEXT ROOM OR LEVEL" : "NO YOSHI FROM THE NEXT ROOM ON");
  }

  snprintf(text, sizeof(text), "%d", s->cheat_lives);
  if (ValueRow("LIVES", &s->cheat_lives, 1, 99, text, kCheatValue_Normal, "SET"))
    Cheat_SetLives(s->cheat_lives), Done(kCheatValue_Normal, "LIVES");

  if (Menu_RowAction("TIME 999", NULL, 0, kWidget_Normal))
    Cheat_SetTime(999), Menu_ShowMessage("TIME SET TO 999");
  FlagRow("STOP TIME", kSmwCheat_InfiniteTime);
  FlagRow("INFINITE LIVES", kSmwCheat_InfiniteLives);
  FlagRow("INVINCIBLE", kSmwCheat_Invincible);
  FlagRow("MOON JUMP", kSmwCheat_MoonJump);
  FlagRow("SUPER SPEED", kSmwCheat_SuperSpeed);
  // The game's own debug code (the ROM skips it): in a level, L+A steps through its modes
  // (off, flight always full, free movement).
  bool debug = (s->cheat_flags & kSmwCheat_DebugMode) != 0;
  if (Menu_RowChoice("DEBUG MODE", debug ? "ON" : "OFF", kRowValueColor, NULL) != kRow_None) {
    SetCheatSetting(kSmwCheat_DebugMode, !debug);
    Menu_ShowMessage(debug ? "DEBUG MODE OFF" : "IN A LEVEL: HOLD L, PRESS A");
  }
  // Only with DEBUG MODE on: its controls on this screen while playing (menu_3ds.c).
  if (debug && Menu_RowChoice("DEBUG CONTROLS", s->cheat_debug_controls ? "ON" : "OFF", kRowValueColor, NULL) != kRow_None) {
    s->cheat_debug_controls = !s->cheat_debug_controls;
    Settings_Changed();
    Menu_Redraw();
    Menu_ShowMessage(s->cheat_debug_controls ? "SHOWN ON THIS SCREEN WHILE PLAYING" : "DEBUG CONTROLS OFF");
  }
}

// ---------------------------------------------------------------------------
// DEBUG CONTROLS (menu_3ds.h)

bool Cheats_DebugHelpOn(void) {
  return g_settings.cheat_debug_controls && (g_settings.cheat_flags & kSmwCheat_DebugMode);
}

// Where the help is for: it changes only in a level, on the map, in a castle's cutscene
// or before the game (title, file select), so the fades between them keep the last.
enum { kHelp_Other, kHelp_Level, kHelp_Map, kHelp_Cutscene };

void Cheats_DebugHelp(DebugHelp *h) {
  static int where = kHelp_Other;
  uint8 castle = g_ram[0x13C6];  // misc_currently_active_boss_end_cutscene
  if (g_game_mode == 0x14)
    where = kHelp_Level;
  else if (g_game_mode == 0x0E)
    where = kHelp_Map;
  else if (g_game_mode == 0x19 && castle >= 1 && castle <= 7)
    where = kHelp_Cutscene;
  else if (g_game_mode < 0x0B)
    where = kHelp_Other;
  memset(h, 0, sizeof(*h));
  int now = 0;
  switch (where) {
  case kHelp_Level: {
    static const char *const kModes[3] = { "OFF", "FLIGHT", "FREE MOVE" };
    uint8 mode = g_ram[0x1E01];  // debug_free_movement (0-2; the game keeps it there)
    now = mode;
    h->where = "IN A LEVEL";
    h->key[0] = "L+A";
    snprintf(h->what[0], 40, "NEXT MODE (NOW: %s)", mode < 3 ? kModes[mode] : "?");
    h->key[1] = "D-PAD, Y";
    snprintf(h->what[1], 40, "FREE MOVE: FLY, Y FASTER");
    h->key[2] = "SELECT+UP";
    snprintf(h->what[2], 40, "NEXT POWER-UP");
    h->key[3] = "START, SELECT";
    snprintf(h->what[3], 40, "EXIT AS BEATEN (+B: SECRET EXIT)");
    h->n = 4;
    h->note = "TIME RUNNING OUT DOESN'T KILL";
    break;
  }
  case kHelp_Map: {
    uint8 yoshi = g_ram[0x0DBA + (g_ram[0x0DB3] & 1)];  // players_has_yoshi: the current player's
    static const char *const kColors[6] = { "NONE", "?", "YELLOW", "BLUE", "RED", "GREEN" };
    now = yoshi;
    h->where = "ON THE MAP";
    h->key[0] = "D-PAD";
    snprintf(h->what[0], 40, "LEAVE A LEVEL ANY WAY");
    h->key[1] = "SELECT";
    if (!(yoshi & 1) && yoshi <= 10 && yoshi != 2)
      snprintf(h->what[1], 40, "NEXT YOSHI (NOW: %s)", kColors[yoshi >> 1]);
    else
      snprintf(h->what[1], 40, "NEXT YOSHI (NOW: %02X)", yoshi);
    h->n = 2;
    break;
  }
  case kHelp_Cutscene:
    now = castle;
    h->where = "CASTLE CUTSCENE";
    h->key[0] = "L+R";
    snprintf(h->what[0], 40, "PLAY IT AGAIN");
    h->key[1] = "L+R+UP";
    snprintf(h->what[1], 40, castle < 7 ? "NEXT CASTLE (NOW: %d)" : "THE ENDING (NOW: CASTLE %d)", castle);
    h->n = 2;
    break;
  default:
    h->where = "";
    h->note = "IN A LEVEL, ON THE MAP, IN CUTSCENES";
    break;
  }
  h->id = where << 8 | now;
}

static void LevelName(uint8 level, char *name, size_t size) {
  Cheat_LevelName(level, name, size);
  if (!name[0])
    snprintf(name, size, "LEVEL %02X", level);
}

static void SectionWorld(void) {
  Menu_RowHeader("WORLD");
  int style = g_on_overworld ? kWidget_Normal : kWidget_Disabled;
  if (Menu_RowAction("UNLOCK ALL LEVELS AND PATHS", NULL, 0, style)) {
    Cheat_UnlockAllLevels();
    Menu_ShowMessage("ALL LEVELS UNLOCKED");
  }
  if (Menu_RowAction("ALL SWITCH PALACES", NULL, 0, style)) {
    Cheat_AllSwitchPalaces();
    Menu_ShowMessage("ALL SWITCH PALACES ON");
  }

  // Level select: the levels of the overworld, by the names the game shows (A: the list).
  uint8 levels[0x60];
  int n = Cheat_ListLevels(levels, NULL, 0x60);
  char name[40];
  if (n) {
    // The level gone to last if it's on this overworld, else the first.
    uint8 level = levels[0];
    for (int i = 0; i < n; i++)
      if (levels[i] == g_settings.cheat_goto)
        level = levels[i];
    LevelName(level, name, sizeof(name));
    FocusKey(kList_Levels);
    if (Menu_RowOpen("GO TO", name, kRowValueColor, "LIST"))
      OpenList(kList_Levels, FavoriteIndex(&kLevelFavs, level) >= 0 ? kFavKey | level : level);
  } else {
    Menu_RowAction("GO TO", "ONLY ON THE MAP", g_menu_theme.dim, kWidget_Disabled);
  }
  if (Menu_RowAction("SAVE GAME", NULL, 0, Cheat_CanSaveGame() ? kWidget_Normal : kWidget_Disabled)) {
    Cheat_SaveGame();
    Menu_ShowMessage("GAME SAVED");
  }
}

// ---------------------------------------------------------------------------
// The lists

// The first rows of a list: its title and BACK. Returns true when it was closed.
static bool ListTop(const char *title, const char *action) {
  bool back = Menu_SubList(action);
  Menu_RowHeader(title);
  if (Menu_RowAction("BACK", NULL, 0, kWidget_Normal) || back) {
    CloseList();
    return true;
  }
  return false;
}

// One value of the item-box list (its full name). `key`: v, or kFavKey | v in the
// FAVORITES section. A sets it and closes the list, X adds it to the favorites or removes
// it; returns true when either happened (the rows change: the pass stops).
static bool ItemListRow(int v, int key, const char *right) {
  int kind;
  const char *name = Cheat_ItemBoxFullLabel((uint8)v, &kind);
  char label[40] = "";
  if (Menu_RowShown())
    snprintf(label, sizeof(label), "%02X %s", v, name);
  FocusKey(key);
  bool pressed = Menu_RowAction(label, right, g_menu_theme.dim, kWidget_Normal);
  if (FavoriteAlt(kList_ItemBox, key)) {
    char hex[4];
    snprintf(hex, sizeof(hex), "%02X", v);
    ToggleFavorite(&kItemFavs, v, hex);
    return true;
  }
  if (!pressed)
    return false;
  g_settings.cheat_item = v;
  Settings_Changed();
  Cheat_SetItemBox((uint8)v);
  Done(kind, "ITEM BOX");
  CloseList();
  return true;
}

// The favorites, then every value in order: the normal items, then the invalid ones (the
// sprite each drops), with the range that isn't a sprite (blocked) as one line.
static void ItemBoxList(void) {
  if (ListTop("ITEM BOX", "SET"))
    return;
  Menu_SubListAlt("FAV");
  // The favorites first (the list opens there when the current value is one of them).
  if (*kItemFavs.num) {
    Menu_RowHeader("FAVORITES");
    for (int i = 0; i < *kItemFavs.num; i++)
      if (ItemListRow(kItemFavs.v[i], kFavKey | kItemFavs.v[i], NULL))
        return;
  }
  Menu_RowHeader("ITEMS");
  for (int v = 0; v < 256; v++) {
    int kind;
    const char *name = Cheat_ItemBoxLabel((uint8)v, &kind);
    if (kind == kCheatValue_Blocked) {
      int last = v;
      while (last < 255 && (Cheat_ItemBoxLabel((uint8)(last + 1), &kind), kind == kCheatValue_Blocked))
        last++;
      if (g_focus_list == kList_ItemBox && g_focus_key >= v && g_focus_key <= last)
        g_focus_key = last + 1;  // (opened on a blocked value: the cursor goes after them)
      char note[40];
      snprintf(note, sizeof(note), "%02X-%02X NOT A SPRITE (WOULD CRASH)", v, last);
      Menu_RowNote(note);
      v = last;
      continue;
    }
    if (v == 5)
      Menu_RowHeader("INVALID (MAY GLITCH)");
    if (ItemListRow(v, v, Menu_RowShown() && FavoriteIndex(&kItemFavs, v) >= 0 ? "FAV" : NULL))
      return;
  }
}

// One level of the GO TO list: levels[i]. `key`: the level, or kFavKey | level in the
// FAVORITES section. A goes there and closes the list, X adds it to the favorites or
// removes it; returns true when either happened (the pass stops).
static bool LevelListRow(const uint8 *levels, int i, int key) {
  uint8 level = levels[i];
  char name[40] = "", right[12] = "";
  if (Menu_RowShown()) {
    LevelName(level, name, sizeof(name));
    bool tag = !(key & kFavKey) && FavoriteIndex(&kLevelFavs, level) >= 0;
    snprintf(right, sizeof(right), "%s%02X", tag ? "FAV  " : "", level);
  }
  FocusKey(key);
  bool pressed = Menu_RowAction(name, right, g_menu_theme.dim, kWidget_Normal);
  if (FavoriteAlt(kList_Levels, key)) {
    LevelName(level, name, sizeof(name));
    ToggleFavorite(&kLevelFavs, level, name);
    return true;
  }
  if (!pressed)
    return false;
  g_settings.cheat_goto = level;
  Settings_Changed();
  CloseList();
  if (Cheat_GoToLevel(level))
    Menu_ShowMessage(SmwPlayerLook() ? "LUIGI GOES THERE: PRESS A TO ENTER"
                                     : "MARIO GOES THERE: PRESS A TO ENTER");
  return true;
}

// The favorites, then the levels of the loaded overworld, map by map, in the order the
// game visits them.
static void LevelList(void) {
  static const struct { uint8 map; const char *name; } kMaps[] = {
    { kCheatMap_YoshisIsland, "YOSHI'S ISLAND" }, { kCheatMap_Main, "MAIN MAP" },
    { kCheatMap_VanillaDome, "VANILLA DOME" }, { kCheatMap_ForestOfIllusion, "FOREST OF ILLUSION" },
    { kCheatMap_ValleyOfBowser, "VALLEY OF BOWSER" }, { kCheatMap_StarWorld, "STAR WORLD" },
    { kCheatMap_SpecialWorld, "SPECIAL WORLD" },
  };
  uint8 levels[0x60], maps[0x60];
  int n = Cheat_ListLevels(levels, maps, 0x60);
  if (n == 0) {  // left the map (or it's reloading)
    CloseList();
    return;
  }
  if (ListTop("GO TO", "GO"))
    return;
  Menu_SubListAlt("FAV");
  // The favorites first. (One that isn't a level of this overworld, from a hand-edited
  // smw.ini, isn't shown.)
  bool header = false;
  for (int f = 0; f < *kLevelFavs.num; f++) {
    for (int i = 0; i < n; i++) {
      if (levels[i] != kLevelFavs.v[f])
        continue;
      if (!header)
        Menu_RowHeader("FAVORITES"), header = true;
      if (LevelListRow(levels, i, kFavKey | levels[i]))
        return;
    }
  }
  for (size_t m = 0; m < sizeof(kMaps) / sizeof(kMaps[0]); m++) {
    header = false;
    for (int i = 0; i < n; i++) {
      if (maps[i] != kMaps[m].map)
        continue;
      if (!header)
        Menu_RowHeader(kMaps[m].name), header = true;
      if (LevelListRow(levels, i, levels[i]))
        return;
    }
  }
}

void CheatsPage(void) {
  DropBlockedFavorites();
  g_shown = g_list;
  if (g_list == kList_Levels && !g_on_overworld)
    g_shown = g_list = kList_None;
  switch (g_shown) {
  case kList_ItemBox: ItemBoxList(); return;
  case kList_Levels: LevelList(); return;
  }
  SectionPlayer();
  SectionWorld();
}
