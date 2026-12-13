// Player settings, kept in smw.ini in the data folder (sdmc:/3ds/smw3ds/).
//
// Read once at start-up; written (in the background, see bgwrite_3ds.c) about a second
// after the last change in the menu, and at exit. Unknown or broken lines are ignored
// and missing settings keep their defaults, so an old or hand-edited file always works.
#include <3ds.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "settings_3ds.h"
#include "menu_theme_3ds.h"
#include "smw_rtl.h"
#include "util.h"

Settings g_settings;

static const char kIniPath[] = "smw.ini";
enum { kSaveDelayFrames = 60 };
static int g_save_countdown;  // frames until the file is written; 0 = nothing to write

const char *const kSnesButtonNames[kSnesBtn_Count] = {
  "B", "Y", "SELECT", "START", "UP", "DOWN", "LEFT", "RIGHT", "A", "X", "L", "R",
};
// Names in smw.ini (section [Controls]).
static const char *const kSnesButtonIniNames[kSnesBtn_Count] = {
  "B", "Y", "Select", "Start", "Up", "Down", "Left", "Right", "A", "X", "L", "R",
};
const char *const kHotkeyNames[kHotkey_Count] = {
  "SAVE STATE", "LOAD STATE", "SLOT -", "SLOT +",
};
static const char *const kHotkeyIniNames[kHotkey_Count] = {
  "SaveState", "LoadState", "SlotDown", "SlotUp",
};

// The menu pages, in menu_3ds.c's order.
static const char *const kMenuPageIniNames[kMenuPages] = {
  "game", "video", "sound", "pad", "states", "cheats", "debug",
};

static const struct { uint32_t key; const char *name; } kKeys[] = {
  { KEY_A, "A" }, { KEY_B, "B" }, { KEY_X, "X" }, { KEY_Y, "Y" },
  { KEY_L, "L" }, { KEY_R, "R" }, { KEY_ZL, "ZL" }, { KEY_ZR, "ZR" },
  { KEY_START, "START" }, { KEY_SELECT, "SELECT" },
  { KEY_DUP, "D-UP" }, { KEY_DDOWN, "D-DOWN" }, { KEY_DLEFT, "D-LEFT" }, { KEY_DRIGHT, "D-RIGHT" },
  { KEY_CSTICK_UP, "C-UP" }, { KEY_CSTICK_DOWN, "C-DOWN" },
  { KEY_CSTICK_LEFT, "C-LEFT" }, { KEY_CSTICK_RIGHT, "C-RIGHT" },
};
enum { kNumKeys = sizeof(kKeys) / sizeof(kKeys[0]) };

uint32_t Settings_RemappableKeys(void) {
  uint32_t m = 0;
  for (int i = 0; i < kNumKeys; i++)
    m |= kKeys[i].key;
  return m;
}

const char *Settings_KeyName(uint32_t key) {
  for (int i = 0; i < kNumKeys; i++)
    if (kKeys[i].key == key)
      return kKeys[i].name;
  return "?";
}

void Settings_KeysToText(uint32_t keys, const char *sep, char *out, size_t n) {
  size_t len = 0;
  out[0] = 0;
  for (int i = 0; i < kNumKeys; i++) {
    if (!(keys & kKeys[i].key))
      continue;
    int w = snprintf(out + len, n - len, "%s%s", len ? sep : "", kKeys[i].name);
    if (w < 0 || (size_t)w >= n - len)
      break;
    len += w;
  }
  if (!len)
    snprintf(out, n, "-");
}

// "L, ZL", "SELECT+R", "none": any of , + and spaces separate names.
static uint32_t ParseKeys(const char *s) {
  uint32_t keys = 0;
  char name[16];
  while (*s) {
    while (*s == ',' || *s == '+' || *s == ' ' || *s == '\t')
      s++;
    size_t n = 0;
    while (*s && *s != ',' && *s != '+' && *s != ' ' && *s != '\t') {
      if (n < sizeof(name) - 1)
        name[n++] = *s;
      s++;
    }
    name[n] = 0;
    if (!n)
      break;
    for (int i = 0; i < kNumKeys; i++)
      if (strcasecmp(name, kKeys[i].name) == 0)
        keys |= kKeys[i].key;
  }
  return keys;
}

// New 3DS: ZL/ZR are free for save states (they don't touch the game); Old 3DS has no
// ZL/ZR, so it uses SELECT combos.
static bool g_is_new3ds;

void Settings_SetNew3ds(bool is_new3ds) {
  g_is_new3ds = is_new3ds;
}

bool Settings_IsNew3ds(void) {
  return g_is_new3ds;
}

void Settings_DefaultButtons(Settings *s) {
  static const uint32_t kDefaultMap[kSnesBtn_Count] = {
    [kSnesBtn_B] = KEY_B, [kSnesBtn_Y] = KEY_Y, [kSnesBtn_A] = KEY_A, [kSnesBtn_X] = KEY_X,
    [kSnesBtn_L] = KEY_L, [kSnesBtn_R] = KEY_R,
    [kSnesBtn_Select] = KEY_SELECT, [kSnesBtn_Start] = KEY_START,
    [kSnesBtn_Up] = KEY_DUP, [kSnesBtn_Down] = KEY_DDOWN,
    [kSnesBtn_Left] = KEY_DLEFT, [kSnesBtn_Right] = KEY_DRIGHT,
  };
  memcpy(s->map, kDefaultMap, sizeof(s->map));
  s->circle_pad = true;
  s->deadzone = 25;
}

void Settings_DefaultHotkeys(Settings *s) {
  if (g_is_new3ds) {
    s->hotkey_mod[kHotkey_SaveState] = 0, s->hotkey_key[kHotkey_SaveState] = KEY_ZL;
    s->hotkey_mod[kHotkey_LoadState] = 0, s->hotkey_key[kHotkey_LoadState] = KEY_ZR;
  } else {
    s->hotkey_mod[kHotkey_SaveState] = KEY_SELECT, s->hotkey_key[kHotkey_SaveState] = KEY_R;
    s->hotkey_mod[kHotkey_LoadState] = KEY_SELECT, s->hotkey_key[kHotkey_LoadState] = KEY_L;
  }
  s->hotkey_mod[kHotkey_SlotDown] = KEY_SELECT, s->hotkey_key[kHotkey_SlotDown] = KEY_DLEFT;
  s->hotkey_mod[kHotkey_SlotUp] = KEY_SELECT, s->hotkey_key[kHotkey_SlotUp] = KEY_DRIGHT;
}

void Settings_HotkeyText(const Settings *s, int hotkey, char *out, size_t n) {
  char mod[48];
  if (!s->hotkey_key[hotkey]) {
    snprintf(out, n, "-");
  } else if (s->hotkey_mod[hotkey]) {
    Settings_KeysToText(s->hotkey_mod[hotkey], "+", mod, sizeof(mod));
    snprintf(out, n, "%s+%s", mod, Settings_KeyName(s->hotkey_key[hotkey]));
  } else {
    snprintf(out, n, "%s", Settings_KeyName(s->hotkey_key[hotkey]));
  }
}

// "SELECT+R": the last key is the button, the ones before it the modifier.
static void ParseHotkey(const char *v, uint32_t *mod, uint32_t *key) {
  char buf[64];
  snprintf(buf, sizeof(buf), "%s", v);
  char *plus = strrchr(buf, '+');
  if (plus) {
    *plus = 0;
    *key = ParseKeys(plus + 1);
    *mod = ParseKeys(buf);
  } else {
    *key = ParseKeys(buf);
    *mod = 0;
  }
  if (*key & (*key - 1))  // more than one key: not a valid button
    *key = 0;
}

void Settings_Defaults(Settings *s) {
  memset(s, 0, sizeof(*s));
  s->display_mode = kDisplayMode_Widescreen;  // ORIGINAL until 2026-11-22
  s->smooth = true;
  s->stereo = true;
  s->depth_dim = s->depth_blur = true;
  s->gpu_renderer = true;
  s->sound = true;
  s->volume = 100;
  s->music_volume = 100;
  s->sfx_volume = 100;
  s->apu_code = kApuCode_Auto;
  s->amk_driver_c = true;
  Settings_DefaultButtons(s);
  Settings_DefaultHotkeys(s);
  s->state_slot = 1;
  s->special_look = true;
  s->allstars_luigi = true;
  s->menu_theme = kMenuTheme_Level;
  // ITEM BOX favorites until the player changes them: goal sphere (orb), Lakitu's cloud,
  // Yoshi, blue Koopa (the box drops sprite value + 0x73, docs/CHEATS.md).
  static const uint8_t kDefaultItemFavorites[] = { 0xD7, 0x14, 0xC2, 0x93 };
  memcpy(s->item_favorites, kDefaultItemFavorites, sizeof(kDefaultItemFavorites));
  s->num_item_favorites = sizeof(kDefaultItemFavorites);
  s->cheat_power = 2, s->cheat_item = 1, s->cheat_yoshi = 0x0A, s->cheat_lives = 99;
  s->cheat_goto = -1;
}

// The ON/OFF cheats in smw.ini ([Cheats]), with their kSmwCheat_* bits.
static const struct { uint8_t flag; const char *name; } kCheatIniFlags[] = {
  { kSmwCheat_InfiniteTime, "StopTime" }, { kSmwCheat_InfiniteLives, "InfiniteLives" },
  { kSmwCheat_Invincible, "Invincible" }, { kSmwCheat_MoonJump, "MoonJump" },
  { kSmwCheat_SuperSpeed, "SuperSpeed" }, { kSmwCheat_ItemBoxLock, "LockItemBox" },
  { kSmwCheat_DebugMode, "DebugMode" },
};
enum { kNumCheatIniFlags = sizeof(kCheatIniFlags) / sizeof(kCheatIniFlags[0]) };

static bool IniBool(const char *v, bool def) {
  if (!strcasecmp(v, "on") || !strcasecmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "yes"))
    return true;
  if (!strcasecmp(v, "off") || !strcasecmp(v, "0") || !strcasecmp(v, "false") || !strcasecmp(v, "no"))
    return false;
  return def;
}

static int IniInt(const char *v, int def, int lo, int hi) {
  char *end;
  long x = strtol(v, &end, 10);
  if (end == v)
    return def;
  return x < lo ? lo : x > hi ? hi : (int)x;
}

static int IniHex(const char *v, int def, int lo, int hi) {
  char *end;
  long x = strtol(v, &end, 16);
  if (end == v)
    return def;
  return x < lo ? lo : x > hi ? hi : (int)x;
}

static char *Trim(char *s) {
  while (isspace((unsigned char)*s))
    s++;
  char *e = s + strlen(s);
  while (e > s && isspace((unsigned char)e[-1]))
    *--e = 0;
  return s;
}

// "01, 02, 04": favorites in hex (item-box values or level numbers; any of , and spaces
// between them); repeats and values past the first `max` are dropped. "none" is an empty
// list; an empty value (smw.ini from before the default item-box favorites) keeps the
// defaults.
static void ParseFavorites(const char *v, uint8_t *list, int *num, int max) {
  if (!*v)
    return;
  *num = 0;
  if (!strcasecmp(v, "none"))
    return;
  while (*v && *num < max) {
    char *end;
    long x = strtol(v, &end, 16);
    if (end == v) {  // not a number: skip that character
      v++;
      continue;
    }
    v = end;
    if (x < 0 || x > 255)
      continue;
    bool dup = false;
    for (int i = 0; i < *num; i++)
      dup |= list[i] == x;
    if (!dup)
      list[(*num)++] = (uint8_t)x;
  }
}

// The ROM's path in smw.ini: '#' and ';' start a comment there, so they (and '%') are
// written as %23, %3B and %25.
static void UnescapePath(const char *v, char *out, size_t n) {
  size_t o = 0;
  for (; *v && o + 1 < n; v++) {
    unsigned hex;
    if (*v == '%' && isxdigit((unsigned char)v[1]) && isxdigit((unsigned char)v[2]) &&
        sscanf(v + 1, "%2x", &hex) == 1 && hex) {
      out[o++] = (char)hex;
      v += 2;
    } else {
      out[o++] = *v;
    }
  }
  out[o] = 0;
}

static void EscapePath(const char *v, char *out, size_t n) {
  size_t o = 0;
  for (; *v && o + 4 < n; v++) {
    if (*v == '#' || *v == ';' || *v == '%')
      o += snprintf(out + o, n - o, "%%%02X", (unsigned char)*v);
    else
      out[o++] = *v;
  }
  out[o] = 0;
}

static void ApplyLine(Settings *s, const char *section, const char *key, const char *v) {
  if (!strcasecmp(section, "Display")) {
    if (!strcasecmp(key, "Mode"))
      s->display_mode = !strcasecmp(v, "original") ? kDisplayMode_Original :
                        !strcasecmp(v, "stretched") ? kDisplayMode_Stretched :
                        !strcasecmp(v, "widescreen") ? kDisplayMode_Widescreen : s->display_mode;
    else if (!strcasecmp(key, "Smooth"))
      s->smooth = IniBool(v, s->smooth);
    else if (!strcasecmp(key, "3D"))
      s->stereo = IniBool(v, s->stereo);
    else if (!strcasecmp(key, "DepthDim"))
      s->depth_dim = IniBool(v, s->depth_dim);
    else if (!strcasecmp(key, "DepthBlur"))
      s->depth_blur = IniBool(v, s->depth_blur);
    else if (!strcasecmp(key, "Renderer"))
      s->gpu_renderer = strcasecmp(v, "cpu") != 0;
  } else if (!strcasecmp(section, "Sound")) {
    if (!strcasecmp(key, "Enabled"))
      s->sound = IniBool(v, s->sound);
    else if (!strcasecmp(key, "Volume"))
      s->volume = IniInt(v, s->volume, 0, 100);
    else if (!strcasecmp(key, "Music"))
      s->music_volume = IniInt(v, s->music_volume, 0, 100);
    else if (!strcasecmp(key, "Effects"))
      s->sfx_volume = IniInt(v, s->sfx_volume, 0, 100);
    else if (!strcasecmp(key, "AudioCore"))  // a test (issue 20261205-115307): auto, 1, 2 or main
      s->audio_core = !strcasecmp(v, "1") ? kAudioCore_1 : !strcasecmp(v, "2") ? kAudioCore_2 :
                      !strcasecmp(v, "main") || !strcasecmp(v, "0") ? kAudioCore_Main :
                      kAudioCore_Auto;  // (also the removed "idle")
    else if (!strcasecmp(key, "ApuCode"))  // a test (issue 20261205-115307): auto, o3, o2 or os
      s->apu_code = !strcasecmp(v, "o3") ? kApuCode_O3 : !strcasecmp(v, "o2") ? kApuCode_O2 :
                    !strcasecmp(v, "os") ? kApuCode_Os : kApuCode_Auto;
    else if (!strcasecmp(key, "AmkDriver"))  // a test: c (default) or spc700
      s->amk_driver_c = strcasecmp(v, "spc700") != 0;
  } else if (!strcasecmp(section, "Controls")) {
    for (int i = 0; i < kSnesBtn_Count; i++)
      if (!strcasecmp(key, kSnesButtonIniNames[i]))
        s->map[i] = ParseKeys(v);
    if (!strcasecmp(key, "CirclePad"))
      s->circle_pad = IniBool(v, s->circle_pad);
    else if (!strcasecmp(key, "DeadZone"))
      s->deadzone = IniInt(v, s->deadzone, 5, 90);
  } else if (!strcasecmp(section, "Hotkeys")) {
    for (int i = 0; i < kHotkey_Count; i++)
      if (!strcasecmp(key, kHotkeyIniNames[i]))
        ParseHotkey(v, &s->hotkey_mod[i], &s->hotkey_key[i]);
  } else if (!strcasecmp(section, "States")) {
    if (!strcasecmp(key, "Slot"))
      s->state_slot = IniInt(v, s->state_slot, 1, kStateSlots);
  } else if (!strcasecmp(section, "Game")) {
    if (!strcasecmp(key, "SpecialWorldLook"))
      s->special_look = IniBool(v, s->special_look);
    else if (!strcasecmp(key, "AllStarsLuigi"))
      s->allstars_luigi = IniBool(v, s->allstars_luigi);
    else if (!strcasecmp(key, "Rom"))
      UnescapePath(v, s->rom, sizeof(s->rom));
  } else if (!strcasecmp(section, "Cheats")) {
    if (!strcasecmp(key, "ItemBoxFavorites"))
      ParseFavorites(v, s->item_favorites, &s->num_item_favorites, kItemFavorites);
    else if (!strcasecmp(key, "LevelFavorites"))
      ParseFavorites(v, s->level_favorites, &s->num_level_favorites, kLevelFavorites);
    else if (!strcasecmp(key, "PowerUp"))
      s->cheat_power = IniHex(v, s->cheat_power, 0, 255);
    else if (!strcasecmp(key, "ItemBox"))  // a blocked value: cheats_3ds.c drops it
      s->cheat_item = IniHex(v, s->cheat_item, 0, 255);
    else if (!strcasecmp(key, "Yoshi"))
      s->cheat_yoshi = IniHex(v, s->cheat_yoshi, 0, 255);
    else if (!strcasecmp(key, "Lives"))
      s->cheat_lives = IniInt(v, s->cheat_lives, 1, 99);
    else if (!strcasecmp(key, "GoTo"))
      s->cheat_goto = !strcasecmp(v, "none") ? -1 : IniHex(v, s->cheat_goto, 0, 255);
    else if (!strcasecmp(key, "DebugControls"))
      s->cheat_debug_controls = IniBool(v, s->cheat_debug_controls);
    for (int i = 0; i < kNumCheatIniFlags; i++)
      if (!strcasecmp(key, kCheatIniFlags[i].name)) {
        bool on = IniBool(v, (s->cheat_flags & kCheatIniFlags[i].flag) != 0);
        s->cheat_flags = on ? s->cheat_flags | kCheatIniFlags[i].flag : s->cheat_flags & ~kCheatIniFlags[i].flag;
      }
  } else if (!strcasecmp(section, "Menu")) {
    if (!strcasecmp(key, "Page"))
      for (int i = 0; i < kMenuPages; i++)
        if (!strcasecmp(v, kMenuPageIniNames[i]))
          s->menu_page = i;
    if (!strcasecmp(key, "DebugLive"))
      s->debug_live = IniBool(v, s->debug_live);
    if (!strcasecmp(key, "UberAsm"))  // tests: A/B runs of a hack (smw_uberasm.c)
      s->uberasm_off = !IniBool(v, true);
    if (!strcasecmp(key, "AmkC"))  // tests: A/B runs of an AddmusicK hack (smw_amk_c.c)
      s->amk_c_off = !IniBool(v, true);
    if (!strcasecmp(key, "CpuCache"))  // tests: A/B runs of a hack's 65816 code (snes/cpu_decode.h)
      s->cpu_cache_off = !IniBool(v, true);
    if (!strcasecmp(key, "DmaFast"))  // tests: A/B runs of $420B's DMA in one loop (snes/snes.c)
      s->dma_fast_off = !IniBool(v, true);
    if (!strcasecmp(key, "SpcCache"))  // tests: A/B runs of the emulated SPC700 (snes/spc_decode.h)
      s->spc_cache_off = !IniBool(v, true);
    if (!strcasecmp(key, "CustomBlocks"))  // tests: A/B runs of a hack's custom blocks (smw_custom_blocks.c)
      s->custom_blocks_off = !IniBool(v, true);
    if (!strcasecmp(key, "TestPoke"))  // tests: e.g. a hack's message box or a death (main_3ds.c)
      snprintf(s->test_poke, sizeof(s->test_poke), "%s", v);
    if (!strcasecmp(key, "WhilePlaying"))
      s->menu_while_playing = IniBool(v, s->menu_while_playing);
    if (!strcasecmp(key, "WhilePlayingScreen"))
      s->screen_off = !strcasecmp(v, "off");
    if (!strcasecmp(key, "Theme"))
      for (int i = 0; i < kMenuThemes; i++)
        if (!strcasecmp(v, MenuTheme_Name(i)))
          s->menu_theme = i;
  }
}

void Settings_Load(void) {
  Settings_Defaults(&g_settings);
  size_t length;
  uint8 *data = ReadWholeFile(kIniPath, &length);
  if (!data)
    return;
  char section[32] = "";
  char *p = (char *)data;
  data[length] = 0;  // ReadWholeFile leaves room for a terminator
  while (p && *p) {
    char *next = strchr(p, '\n');
    if (next)
      *next++ = 0;
    char *comment = strpbrk(p, "#;");
    if (comment)
      *comment = 0;
    char *line = Trim(p);
    if (line[0] == '[') {
      char *end = strchr(line, ']');
      if (end) {
        *end = 0;
        snprintf(section, sizeof(section), "%s", Trim(line + 1));
      }
    } else {
      char *eq = strchr(line, '=');
      if (eq) {
        *eq = 0;
        ApplyLine(&g_settings, section, Trim(line), Trim(eq + 1));
      }
    }
    p = next;
  }
  free(data);
}

static void Append(char **buf, size_t *len, size_t *cap, const char *fmt, ...) {
  va_list va;
  for (;;) {
    va_start(va, fmt);
    int w = vsnprintf(*buf + *len, *cap - *len, fmt, va);
    va_end(va);
    if (w < 0)
      return;
    if ((size_t)w < *cap - *len) {
      *len += w;
      return;
    }
    *cap = (*cap + w) * 2;
    *buf = realloc(*buf, *cap);
  }
}

static void WriteIni(void) {
  const Settings *s = &g_settings;
  size_t len = 0, cap = 2048;
  char *buf = malloc(cap), keys[64];
  Append(&buf, &len, &cap,
         "# Super Mario World 3DS settings. The game writes this file when you change\n"
         "# something in the bottom-screen menu; you can also edit it while the game\n"
         "# isn't running. Delete it to go back to the defaults.\n\n");
  Append(&buf, &len, &cap,
         "[Display]\nMode = %s\nSmooth = %s\n3D = %s\nDepthDim = %s\nDepthBlur = %s\nRenderer = %s\n\n",
         s->display_mode == kDisplayMode_Stretched ? "stretched" :
         s->display_mode == kDisplayMode_Widescreen ? "widescreen" : "original",
         s->smooth ? "on" : "off", s->stereo ? "on" : "off", s->depth_dim ? "on" : "off",
         s->depth_blur ? "on" : "off", s->gpu_renderer ? "gpu" : "cpu");
  Append(&buf, &len, &cap, "[Sound]\nEnabled = %s\nVolume = %d\nMusic = %d\nEffects = %d\n",
         s->sound ? "on" : "off", s->volume, s->music_volume, s->sfx_volume);
  // Kept only once written by hand (a test; the DEBUG page's switch isn't saved).
  if (s->audio_core != kAudioCore_Auto)
    Append(&buf, &len, &cap, "# Where audio is generated (a test): auto, 1, 2 or main\nAudioCore = %s\n",
           s->audio_core == kAudioCore_1 ? "1" : s->audio_core == kAudioCore_2 ? "2" : "main");
  if (s->apu_code != kApuCode_Auto)
    Append(&buf, &len, &cap, "# Which build of the sound chip code runs (a test): auto, o3, o2 or os\nApuCode = %s\n",
           s->apu_code == kApuCode_O3 ? "o3" : s->apu_code == kApuCode_O2 ? "o2" : "os");
  if (!s->amk_driver_c)
    Append(&buf, &len, &cap, "# AddmusicK hacks' sound engine (a test): c or spc700 (emulated)\nAmkDriver = spc700\n");
  Append(&buf, &len, &cap, "\n");
  Append(&buf, &len, &cap, "[Controls]\n# SNES button = 3DS buttons that press it\n");
  for (int i = 0; i < kSnesBtn_Count; i++) {
    Settings_KeysToText(s->map[i], ", ", keys, sizeof(keys));
    Append(&buf, &len, &cap, "%s = %s\n", kSnesButtonIniNames[i], strcmp(keys, "-") ? keys : "none");
  }
  Append(&buf, &len, &cap, "CirclePad = %s\nDeadZone = %d\n\n", s->circle_pad ? "on" : "off", s->deadzone);
  Append(&buf, &len, &cap, "[Hotkeys]\n# A button (ZL), or held buttons + a button (SELECT+R)\n");
  for (int i = 0; i < kHotkey_Count; i++) {
    Settings_HotkeyText(s, i, keys, sizeof(keys));
    Append(&buf, &len, &cap, "%s = %s\n", kHotkeyIniNames[i], strcmp(keys, "-") ? keys : "none");
  }
  char rom[sizeof(s->rom) * 3];
  EscapePath(s->rom, rom, sizeof(rom));
  Append(&buf, &len, &cap, "\n[States]\nSlot = %d\n\n[Game]\n"
         "# Where the game data comes from: a ROM's path, built-in or data-folder (picked at\n"
         "# start; hold SELECT while the game starts to pick again)\nRom = %s\n"
         "SpecialWorldLook = %s\nAllStarsLuigi = %s\n\n[Menu]\nPage = %s\nDebugLive = %s\nWhilePlaying = %s\nTheme = %s\nWhilePlayingScreen = %s\n",
         s->state_slot, rom, s->special_look ? "on" : "off", s->allstars_luigi ? "on" : "off",
         kMenuPageIniNames[s->menu_page],
         s->debug_live ? "on" : "off", s->menu_while_playing ? "on" : "off", MenuTheme_Name(s->menu_theme),
         s->screen_off ? "off" : "background");
  Append(&buf, &len, &cap, "\n[Cheats]\n# Item-box values kept as favorites (hex), e.g. 01, 02, 04\nItemBoxFavorites =");
  for (int i = 0; i < s->num_item_favorites; i++)
    Append(&buf, &len, &cap, "%s %02X", i ? "," : "", s->item_favorites[i]);
  if (!s->num_item_favorites)
    Append(&buf, &len, &cap, " none");
  Append(&buf, &len, &cap, "\n# GO TO levels kept as favorites (level numbers in hex), e.g. 29, 15\nLevelFavorites =");
  for (int i = 0; i < s->num_level_favorites; i++)
    Append(&buf, &len, &cap, "%s %02X", i ? "," : "", s->level_favorites[i]);
  if (!s->num_level_favorites)
    Append(&buf, &len, &cap, " none");
  Append(&buf, &len, &cap, "\n# The ON/OFF cheats stay on between sessions (on or off)\n");
  for (int i = 0; i < kNumCheatIniFlags; i++)
    Append(&buf, &len, &cap, "%s = %s\n", kCheatIniFlags[i].name,
           s->cheat_flags & kCheatIniFlags[i].flag ? "on" : "off");
  Append(&buf, &len, &cap, "# With DebugMode on: its controls on the bottom screen while playing\n"
         "DebugControls = %s\n", s->cheat_debug_controls ? "on" : "off");
  Append(&buf, &len, &cap, "# The values last picked: hex, but Lives in decimal (1-99); ItemBox is also\n"
         "# the value LockItemBox keeps\nPowerUp = %02X\nItemBox = %02X\nYoshi = %02X\nLives = %d\n",
         s->cheat_power, s->cheat_item, s->cheat_yoshi, s->cheat_lives);
  if (s->cheat_goto >= 0)
    Append(&buf, &len, &cap, "GoTo = %02X\n", s->cheat_goto);
  else
    Append(&buf, &len, &cap, "GoTo = none\n");
  BgWrite_Submit(kIniPath, buf, len);
}

void Settings_Changed(void) {
  g_save_countdown = kSaveDelayFrames;
}

void Settings_Update(void) {
  if (g_save_countdown && --g_save_countdown == 0)
    WriteIni();
}

void Settings_SaveNow(void) {
  if (g_save_countdown) {
    g_save_countdown = 0;
    WriteIni();
  }
}
