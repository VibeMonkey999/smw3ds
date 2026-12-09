// The ROM picker (see picker_3ds.h).
//
// Bottom screen: the folder's path, its entries (at the root first the game data the
// program or the data folder already has, then "..", folders, then .sfc/.smc/.zip/.7z
// files) with a label each, and a box with what the selected entry is or why it can't be
// used. Top screen: what to pick and the controls. Drawn in the fallback font (no game
// data is loaded yet), only when something changed.
//
// Labels are cheap: the file's size and its internal header (21 bytes of title, region,
// map mode), read only for the entries on screen. Whether a "USA" ROM really is the
// unmodified game is checked when it's picked: only a ROM with the USA ROM's CRC-32 is
// converted (assets_rom.c), so a changed ROM is refused with that message.
//
// ROM hacks (Phase 6 C): any other size with Super Mario World's title, or Lunar Magic's
// mark with another title, is a hack: labelled with Lunar Magic's version and what of its
// code the port runs and what may not (picker_hack.c: the game's own checks on a few
// places of the ROM), and pickable; the load function converts it (assets_compile.c) and
// its message says why when that fails. SA-1 and ExLoROM hacks are refused. SMW Randomizer ROMs are USA-sized and
// USA-labelled, so a "USA" ROM's title screen and file select texts are read too (64
// more bytes): the randomizer writes its version and seed there (RANDOMIZER, converted
// like a hack); any other changed USA ROM (a bad dump) is still refused by the CRC.
//
// Luigi mode (from the menu's GAME page, LUIGI ROM): the same browser for the All-Stars
// ROM, on the bottom screen only (the top keeps the paused game). The root's first entry
// is SCAN SD (the search the game also does at start); All-Stars ROMs are labelled with
// their region from the header title, and the SHA-1 is checked when one is picked.
#include <3ds.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "luigi_extract.h"
#include "smw_randomizer.h"
#include "picker_3ds.h"
#include "platform_3ds.h"
#include "ui_3ds.h"

enum {
  kMaxEntries = 2000,
  kRootPathLen = 6,  // "sdmc:/"
  kHeaderH = 14,     // title bar
  kPathY = 18,
  kListY = 32,
  kRowH = 12,
  kRows = 13,        // 32 + 13 * 12 = 188
  kBoxY = 192,       // the details box: 192..239
  kNameCols = 28,
  kTagX = kUiW - 8 - 9 * kUiCharW,
};

// Colors (RGB565), the NIGHT theme's mood.
#define C_BG UI_RGB(12, 14, 40)
#define C_BAR UI_RGB(34, 40, 104)
#define C_SEL UI_RGB(56, 88, 196)
#define C_BOX UI_RGB(20, 24, 64)
#define C_TEXT UI_RGB(255, 255, 255)
#define C_DIM UI_RGB(150, 160, 200)
#define C_FOLDER UI_RGB(255, 224, 120)
#define C_GOOD UI_RGB(120, 240, 120)
#define C_WARN UI_RGB(255, 176, 72)
#define C_BAD UI_RGB(255, 104, 104)

typedef enum EntryKind {
  kEntry_Scan, kEntry_BuiltIn, kEntry_DataFile, kEntry_Up, kEntry_Dir, kEntry_File,
} EntryKind;

typedef struct Entry {
  char *name;
  uint64_t size;
  uint8_t kind;      // EntryKind
  uint8_t label;     // PickerLabel (files)
  bool labeled;
  const char *rom_name;  // All-Stars ROMs: the known ROM its header title names
  PickerHackInfo hack;   // kPickerLabel_Hack
} Entry;

static struct {
  PickerMode mode;
  char dir[512];     // "sdmc:/" or "sdmc:/roms/snes/" (always ends with '/')
  Entry *entries;
  int count, sel, top;
  bool has_builtin, has_datafile;
  char msg[256];     // shown in the box instead of the selected entry's description
  uint16_t msg_color;
  bool dirty, top_dirty;
  int repeat_frames; // D-pad held
  uint32_t repeat_key;
} P;

// ---------------------------------------------------------------------------
// Labels

// (Picker_LabelFromHeader, Picker_ReadHackInfo, Picker_LabelRom: picker_hack.c)

bool Picker_ReadRandomizer(PickerReadFn *read, void *ctx, PickerHackInfo *info) {
  uint8_t title[kRandomizerTitleLen], file[kRandomizerFileLen];
  RandomizerInfo r;
  if (!read(ctx, kRandomizerTitlePc, title, sizeof(title)) ||
      !read(ctx, kRandomizerFilePc, file, sizeof(file)) ||
      !Randomizer_DetectParts(title, file, &r))
    return false;
  snprintf(info->rando_version, sizeof(info->rando_version), "%s", r.version);
  snprintf(info->rando_seed, sizeof(info->rando_seed), "%s", r.seed);
  return true;
}

typedef struct FileReader {
  FILE *f;
  long header;  // copier header
} FileReader;

static bool ReadFromFile(void *ctx, uint32_t offset, uint8_t *buf, size_t n) {
  FileReader *r = ctx;
  return fseek(r->f, r->header + (long)offset, SEEK_SET) == 0 && fread(buf, 1, n, r->f) == n;
}

static bool EndsWith(const char *name, const char *ext) {
  size_t n = strlen(name), e = strlen(ext);
  return n > e && !strcasecmp(name + n - e, ext);
}

static bool IsRomName(const char *name) {
  return EndsWith(name, ".sfc") || EndsWith(name, ".smc");
}

static bool IsArchiveName(const char *name) {
  return EndsWith(name, ".zip") || EndsWith(name, ".7z");
}

static void LabelEntry(Entry *e) {
  if (e->labeled || e->kind != kEntry_File)
    return;
  e->labeled = true;
  if (IsArchiveName(e->name)) {
    e->label = kPickerLabel_Zip;
    return;
  }
  char path[1024];
  snprintf(path, sizeof(path), "%s%s", P.dir, e->name);
  e->label = kPickerLabel_Unreadable;
  FILE *f = fopen(path, "rb");
  if (!f)
    return;
  uint8_t hdr[0x40];
  FileReader r = { f, (e->size & 0x7fff) == 0x200 ? 0x200 : 0 };
  e->label = Picker_LabelRom(ReadFromFile, &r, e->size, hdr, &e->hack);
  if (e->label == kPickerLabel_Usa) {
    if (Picker_ReadRandomizer(ReadFromFile, &r, &e->hack))
      e->label = kPickerLabel_Randomizer;
  }
  fclose(f);
  if (e->label == kPickerLabel_AllStars) {
    e->rom_name = LuigiExtract_RomNameFromTitle(hdr);
    if (!LuigiExtract_IsRomSize(e->size))
      e->label = kPickerLabel_AllStarsSize;
  }
}

// Short tag on the entry's row, and the longer description in the box.
static const char *LabelTag(int label, uint16_t *color) {
  switch (label) {
  case kPickerLabel_Usa: *color = C_GOOD; return "USA";
  case kPickerLabel_Japan: *color = C_WARN; return "JAPAN";
  case kPickerLabel_Europe: *color = C_WARN; return "EUROPE";
  case kPickerLabel_OtherRegion: *color = C_WARN; return "REGION?";
  case kPickerLabel_Sa1: *color = C_BAD; return "SA-1";
  case kPickerLabel_AllStars: case kPickerLabel_AllStarsSize: *color = C_DIM; return "ALL-STARS";
  case kPickerLabel_NotSmw: *color = C_BAD; return "NOT SMW";
  case kPickerLabel_ExLoRom: *color = C_BAD; return "EXLOROM";
  case kPickerLabel_NotRom: *color = C_BAD; return "NOT A ROM";
  case kPickerLabel_Zip: *color = C_DIM; return "UNZIP IT";
  case kPickerLabel_Unreadable: *color = C_BAD; return "UNREADABLE";
  default: *color = C_DIM; return "";
  }
}

// Hacks: picker_hack.c.
static const char *HackTag(const PickerHackInfo *h, uint16_t *color) {
  PickerTone tone;
  const char *tag = Picker_HackTag(h, &tone);
  *color = tone == kPickerTone_Good ? C_GOOD : tone == kPickerTone_Warn ? C_WARN :
           tone == kPickerTone_Bad ? C_BAD : C_DIM;
  return tag;
}

static const char *LabelText(int label) {
  switch (label) {
  case kPickerLabel_Usa: return "Super Mario World (USA). Press A to play.";
  case kPickerLabel_Japan: return "The Japanese version: only the USA version works.";
  case kPickerLabel_Europe: return "The European version: only the USA version works.";
  case kPickerLabel_OtherRegion: return "Super Mario World of another region: only the USA version works.";
  case kPickerLabel_Sa1: return "An SA-1 hack: its code runs on the SA-1 chip, which this port can't do. Not playable.";
  case kPickerLabel_AllStars: case kPickerLabel_AllStarsSize:
    return "Super Mario All-Stars + World: not played here. For Luigi's look, pick it in the "
           "menu (GAME page, LUIGI ROM).";
  case kPickerLabel_NotSmw: return "Not Super Mario World.";
  case kPickerLabel_ExLoRom: return "An ExLoROM hack (over 4 MB): this port reads only LoROM hacks.";
  case kPickerLabel_NotRom: return "Too small to be a SNES ROM.";
  case kPickerLabel_Zip: return "A compressed file: extract the .sfc or .smc file from it first.";
  case kPickerLabel_Unreadable: return "This file can't be read.";
  default: return "";
  }
}

// Luigi mode: what matters is whether it's the All-Stars ROM.
static const char *LuigiTag(const Entry *e, uint16_t *color) {
  switch (e->label) {
  case kPickerLabel_AllStars:
    *color = C_GOOD;
    return !e->rom_name ? "ALL-STARS" : strstr(e->rom_name, "(USA)") ? "USA" : "EUROPE";
  case kPickerLabel_AllStarsSize: *color = C_BAD; return "BAD SIZE";
  case kPickerLabel_Usa: case kPickerLabel_Japan: case kPickerLabel_Europe:
  case kPickerLabel_OtherRegion: case kPickerLabel_Hack: case kPickerLabel_Sa1:
  case kPickerLabel_Randomizer:
    *color = C_DIM; return "SMW";
  case kPickerLabel_NotSmw: case kPickerLabel_ExLoRom: *color = C_BAD; return "OTHER";
  default: return LabelTag(e->label, color);
  }
}

static const char *LuigiText(const Entry *e) {
  static char text[160];
  switch (e->label) {
  case kPickerLabel_AllStars:
    snprintf(text, sizeof(text), "%s. Press A to make Luigi's look.",
             e->rom_name ? e->rom_name : "Super Mario All-Stars + World");
    return text;
  case kPickerLabel_AllStarsSize: return "All-Stars + World by its header, but not the size of a known ROM.";
  case kPickerLabel_Usa: case kPickerLabel_Japan: case kPickerLabel_Europe:
  case kPickerLabel_OtherRegion: case kPickerLabel_Hack: case kPickerLabel_Sa1:
  case kPickerLabel_Randomizer:
    return "Super Mario World itself: Luigi's look needs the All-Stars + World ROM.";
  case kPickerLabel_NotSmw: case kPickerLabel_ExLoRom: return "Not Super Mario All-Stars + World.";
  default: return LabelText(e->label);
  }
}

// SMW Randomizer ROMs: the version and seed from the title screen.
static const char *RandomizerText(const PickerHackInfo *h) {
  static char text[160];
  snprintf(text, sizeof(text), "SMW Randomizer v%s, seed %s. Press A to play.", h->rando_version,
           h->rando_seed);
  return text;
}

static const char *EntryTag(const Entry *e, uint16_t *color) {
  if (P.mode == kPickerMode_Luigi)
    return LuigiTag(e, color);
  if (e->label == kPickerLabel_Randomizer) {
    *color = C_GOOD;
    return "RANDOMIZER";
  }
  return e->label == kPickerLabel_Hack ? HackTag(&e->hack, color) : LabelTag(e->label, color);
}

static const char *EntryText(const Entry *e) {
  if (P.mode == kPickerMode_Luigi)
    return LuigiText(e);
  if (e->label == kPickerLabel_Randomizer)
    return RandomizerText(&e->hack);
  return e->label == kPickerLabel_Hack ? Picker_HackText(&e->hack) : LabelText(e->label);
}

// The entry can be picked (a file the load function gets). Hacks: whatever the converter
// (assets_compile.c) accepts; it says why not when it doesn't.
static bool Pickable(const Entry *e) {
  if (P.mode == kPickerMode_Luigi)
    return e->label == kPickerLabel_AllStars;
  return e->label == kPickerLabel_Usa || e->label == kPickerLabel_Hack || e->label == kPickerLabel_Randomizer;
}

// ---------------------------------------------------------------------------
// Listing

static int CompareEntries(const void *a, const void *b) {
  const Entry *x = a, *y = b;
  if (x->kind != y->kind)
    return x->kind - y->kind;
  return strcasecmp(x->name, y->name);
}

static void FreeEntries(void) {
  for (int i = 0; i < P.count; i++)
    free(P.entries[i].name);
  P.count = 0;
}

static void AddEntry(const char *name, int kind, uint64_t size) {
  if (P.count >= kMaxEntries)
    return;
  char *copy = strdup(name);
  if (!copy)
    return;
  P.entries[P.count++] = (Entry){ .name = copy, .size = size, .kind = (uint8_t)kind };
}

static bool IsRoot(void) {
  return strlen(P.dir) <= kRootPathLen;
}

// Lists P.dir; `select`: the name to put the cursor on (NULL: the first entry).
static bool ListDir(const char *select) {
  DIR *d = opendir(P.dir);
  if (!d)
    return false;
  FreeEntries();
  if (IsRoot()) {
    if (P.mode == kPickerMode_Luigi)
      AddEntry("SCAN SD (find it for me)", kEntry_Scan, 0);
    if (P.has_builtin)
      AddEntry("Game data built into this program", kEntry_BuiltIn, 0);
    if (P.has_datafile)
      AddEntry("smw_assets.dat in " SMW3DS_DATA_DIR, kEntry_DataFile, 0);
  } else {
    AddEntry("..", kEntry_Up, 0);
  }
  struct dirent *de;
  char path[1024];
  while ((de = readdir(d)) != NULL) {
    const char *n = de->d_name;
    if (n[0] == '.')
      continue;
    bool is_dir = de->d_type == DT_DIR, is_file = de->d_type == DT_REG;
    bool wanted = IsRomName(n) || IsArchiveName(n);
    uint64_t size = 0;
    if (de->d_type == DT_UNKNOWN || (wanted && !is_dir)) {
      struct stat st;
      snprintf(path, sizeof(path), "%s%s", P.dir, n);
      if (stat(path, &st) != 0)
        continue;
      is_dir = S_ISDIR(st.st_mode), is_file = S_ISREG(st.st_mode), size = st.st_size;
    }
    if (is_dir)
      AddEntry(n, kEntry_Dir, 0);
    else if (is_file && wanted)
      AddEntry(n, kEntry_File, size);
  }
  closedir(d);
  qsort(P.entries, P.count, sizeof(Entry), CompareEntries);
  P.sel = P.top = 0;
  for (int i = 0; select && i < P.count; i++)
    if (!strcmp(P.entries[i].name, select) && P.entries[i].kind != kEntry_Up) {
      P.sel = i;
      P.top = i >= kRows ? i - kRows / 2 : 0;
      break;
    }
  P.dirty = P.top_dirty = true;
  return true;
}

static void SetDir(const char *dir) {
  snprintf(P.dir, sizeof(P.dir), "%s", dir);
  size_t n = strlen(P.dir);
  if (n && P.dir[n - 1] != '/' && n + 1 < sizeof(P.dir))
    P.dir[n] = '/', P.dir[n + 1] = 0;
}

static void GoUp(void) {
  if (IsRoot())
    return;
  char child[256];
  size_t n = strlen(P.dir) - 1;  // the trailing '/'
  P.dir[n] = 0;
  char *slash = strrchr(P.dir, '/');
  snprintf(child, sizeof(child), "%s", slash + 1);
  slash[1] = 0;
  if (!ListDir(child)) {
    SetDir("sdmc:/");
    ListDir(NULL);
  }
}

static void Enter(const char *name) {
  char old[512];
  snprintf(old, sizeof(old), "%s", P.dir);
  char dir[1024];
  snprintf(dir, sizeof(dir), "%s%s/", P.dir, name);
  if (strlen(dir) >= sizeof(P.dir))
    return;
  SetDir(dir);
  if (!ListDir(NULL)) {
    SetDir(old);
    snprintf(P.msg, sizeof(P.msg), "This folder can't be opened.");
    P.msg_color = C_BAD;
    P.dirty = true;
  }
}

// ---------------------------------------------------------------------------
// Drawing

// A file name for one row: UTF-8 sequences as one '?', cut to `cols` with "..".
static void DisplayName(const char *s, char *out, int cols) {
  char tmp[512];
  int n = 0;
  for (const unsigned char *p = (const unsigned char *)s; *p && n < (int)sizeof(tmp) - 1; p++) {
    if (*p >= 0x80) {
      if ((*p & 0xc0) == 0x80)
        continue;  // continuation byte
      tmp[n++] = '?';
    } else {
      tmp[n++] = (char)*p;
    }
  }
  tmp[n] = 0;
  if (n > cols) {
    memcpy(out, tmp, cols - 2);
    strcpy(out + cols - 2, "..");
  } else {
    strcpy(out, tmp);
  }
}

// Word-wraps `s` into lines of `cols`; draws at most `max_lines`.
static int DrawWrapped(int x, int y, const char *s, uint16_t color, int cols, int max_lines, int line_h) {
  char line[64];
  int lines = 0;
  while (*s && lines < max_lines) {
    while (*s == ' ')
      s++;
    int len = (int)strlen(s), cut = len;
    const char *nl = strchr(s, '\n');
    if (nl && nl - s <= cols)
      cut = (int)(nl - s);
    else if (len > cols) {
      cut = cols;
      while (cut > 0 && s[cut] != ' ')
        cut--;
      if (cut == 0)
        cut = cols;
    }
    char shown[64];
    snprintf(line, sizeof(line), "%.*s", cut, s);
    DisplayName(line, shown, cols);
    Ui_Text(x, y + lines * line_h, shown, color, 1);
    lines++;
    s += cut;
    if (*s == '\n')
      s++;
  }
  return lines;
}

static void DrawBottom(void) {
  Ui_FillRect(0, 0, kUiW, kUiH, C_BG);
  Ui_FillRect(0, 0, kUiW, kHeaderH, C_BAR);
  Ui_Text(6, 3, P.mode == kPickerMode_Luigi ? "ALL-STARS ROM FOR LUIGI'S LOOK" :
                P.mode == kPickerMode_Change ? "CHANGE ROM: THE GAME RESTARTS" : "PICK YOUR SUPER MARIO WORLD ROM",
          C_TEXT, 1);

  // The folder's path, its end if it's long.
  char shown[64];
  const char *dir = P.dir;
  size_t n = strlen(dir);
  if (n > 38) {
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "..%s", dir + n - 36);
    DisplayName(tmp, shown, 38);
  } else {
    DisplayName(dir, shown, 38);
  }
  Ui_Text(6, kPathY, shown, C_DIM, 1);

  if (P.count == 0)
    Ui_Text(14, kListY + 4, "(no ROMs or folders here)", C_DIM, 1);
  for (int r = 0; r < kRows && P.top + r < P.count; r++) {
    int i = P.top + r, y = kListY + r * kRowH;
    Entry *e = &P.entries[i];
    if (i == P.sel)
      Ui_FillRect(2, y, kUiW - 4 - 6, kRowH, C_SEL);
    char name[64];
    uint16_t color = C_TEXT, tag_color = C_DIM;
    const char *tag = "";
    switch (e->kind) {
    case kEntry_Scan:
    case kEntry_BuiltIn:
    case kEntry_DataFile:
      DisplayName(e->name, name, kNameCols + 9);
      color = C_GOOD;
      break;
    case kEntry_Up:
      strcpy(name, ".. (up a folder)");
      color = C_DIM;
      break;
    case kEntry_Dir: {
      char tmp[300];
      snprintf(tmp, sizeof(tmp), "%s/", e->name);
      DisplayName(tmp, name, kNameCols + 9);
      color = C_FOLDER;
      break;
    }
    default:
      LabelEntry(e);
      DisplayName(e->name, name, kNameCols);
      tag = EntryTag(e, &tag_color);
      break;
    }
    Ui_Text(6, y + 2, name, color, 1);
    if (*tag)
      Ui_Text(kUiW - 10 - Ui_TextWidth(tag, 1), y + 2, tag, tag_color, 1);
  }
  // Scroll bar.
  if (P.count > kRows) {
    int h = kRows * kRowH, bar = h * kRows / P.count;
    if (bar < 6) bar = 6;
    int y = kListY + (h - bar) * P.top / (P.count - kRows);
    Ui_FillRect(kUiW - 5, kListY, 3, h, C_BOX);
    Ui_FillRect(kUiW - 5, y, 3, bar, C_DIM);
  }

  // The box: a message, or what the selected entry is.
  Ui_FillRect(0, kBoxY, kUiW, kUiH - kBoxY, C_BOX);
  Ui_FillRect(0, kBoxY, kUiW, 1, C_BAR);
  const char *text = "";
  uint16_t color = C_TEXT;
  if (P.msg[0]) {
    text = P.msg, color = P.msg_color;
  } else if (P.count) {
    Entry *e = &P.entries[P.sel];
    switch (e->kind) {
    case kEntry_Scan:
      text = "Looks in 3ds/smw3ds, the SD root, roms/ and roms/snes/. Press A to scan.";
      color = C_GOOD;
      break;
    case kEntry_BuiltIn: text = "The game data inside this program. Press A to play."; color = C_GOOD; break;
    case kEntry_DataFile: text = "smw_assets.dat in the data folder. Press A to play."; color = C_GOOD; break;
    case kEntry_Up: text = "Press A or B to go up a folder."; color = C_DIM; break;
    case kEntry_Dir: text = "A folder: press A to open it."; color = C_DIM; break;
    default:
      LabelEntry(e);
      text = EntryText(e);
      EntryTag(e, &color);
      if (color == C_DIM)
        color = C_TEXT;
      break;
    }
  }
  DrawWrapped(6, kBoxY + 6, text, color, 38, 4, 10);
}

// The top screen: the CPU picture (256x224, RGBA8), shown 1:1 in the middle. Drawn with
// the same font into an off-screen UI picture, then copied over.
static uint16_t g_top_ui[kUiW * kUiH];

static void DrawTop(void) {
  Ui_SetTarget(g_top_ui);
  Ui_FillRect(0, 0, kUiW, kUiH, 0);
  char ver[64];
  snprintf(ver, sizeof(ver), "v%s", g_smw3ds_version);
  Ui_Text((256 - Ui_TextWidth("SMW 3DS", 2)) / 2, 8, "SMW 3DS", C_FOLDER, 2);
  Ui_Text((256 - Ui_TextWidth(ver, 1)) / 2, 28, ver, C_DIM, 1);
  static const char *const kLines[] = {
    "This game needs your own copy",
    "of Super Mario World (USA):",
    "a .sfc or .smc file of the",
    "cartridge, or a Lunar Magic",
    "hack of it. Copy it to the SD",
    "card and pick it below.",
  };
  enum { kNumLines = sizeof(kLines) / sizeof(kLines[0]) };
  for (int i = 0; i < kNumLines; i++)
    Ui_Text(8, 48 + i * 10, kLines[i], C_TEXT, 1);
  int keys_y = 48 + kNumLines * 10 + 20;
  static const char *const kKeys[][2] = {
    { "A", "open / play" }, { "B", "up a folder" }, { UI_LEFT UI_RIGHT " L R", "page" },
    { "START", "quit" },
  };
  for (int i = 0; i < 4; i++) {
    Ui_Text(16, keys_y + i * 11, kKeys[i][0], C_FOLDER, 1);
    Ui_Text(80, keys_y + i * 11, kKeys[i][1], C_TEXT, 1);
  }
  Ui_SetTarget(NULL);

  uint32_t *frame = (uint32_t *)Video_GetPixelBuffer();
  size_t pitch = Video_GetPixelPitch() / 4;
  for (int y = 0; y < 224; y++)
    for (int x = 0; x < 256; x++) {
      uint16_t c = g_top_ui[UI_INDEX(x, y)];
      uint32_t r = (c >> 11) << 3, g = (c >> 5 & 63) << 2, b = (c & 31) << 3;
      frame[y * pitch + x] = r << 24 | g << 16 | b << 8 | 0xff;
    }
}

static void Present(void) {
  if (P.top_dirty && P.mode == kPickerMode_Game) {
    DrawTop();
    P.top_dirty = false;
    Video_Present(kDisplayMode_Original);  // both screens
  } else if (Ui_ScreenChanged()) {
    Video_PresentBottomOnly();
  } else {
    gspWaitForVBlank();
  }
}

// ---------------------------------------------------------------------------
// Input

static void Move(int delta) {
  if (!P.count)
    return;
  int sel = P.sel + delta;
  sel = sel < 0 ? 0 : sel >= P.count ? P.count - 1 : sel;
  if (sel == P.sel)
    return;
  P.sel = sel;
  if (P.sel < P.top)
    P.top = P.sel;
  if (P.sel >= P.top + kRows)
    P.top = P.sel - kRows + 1;
  P.msg[0] = 0;
  P.dirty = true;
}

static void SetMessage(const char *msg, uint16_t color) {
  snprintf(P.msg, sizeof(P.msg), "%s", msg);
  P.msg_color = color;
  P.dirty = true;
}

// A on the selected entry: true when the game data is loaded.
static bool Activate(PickerLoadFn *load, PickerSource *picked, char *path, size_t path_size) {
  if (!P.count)
    return false;
  Entry *e = &P.entries[P.sel];
  PickerSource source = kPickerSource_Rom;
  switch (e->kind) {
  case kEntry_Up: GoUp(); return false;
  case kEntry_Dir: Enter(e->name); return false;
  case kEntry_Scan: source = kPickerSource_Scan; break;
  case kEntry_BuiltIn: source = kPickerSource_BuiltIn; break;
  case kEntry_DataFile: source = kPickerSource_DataFile; break;
  default:
    LabelEntry(e);
    if (!Pickable(e)) {
      uint16_t color;
      EntryTag(e, &color);
      SetMessage(EntryText(e), color == C_DIM ? C_TEXT : color);
      return false;
    }
  }
  char full[1024];
  snprintf(full, sizeof(full), "%s%s", P.dir, source == kPickerSource_Rom ? e->name : "");
  SetMessage(source == kPickerSource_Scan ? "Looking for the ROM..." :
             P.mode == kPickerMode_Luigi ? "Reading the ROM..." : "Loading...", C_TEXT);
  DrawBottom();
  Video_PresentBottomOnly();
  const char *error = load(source, source == kPickerSource_Rom ? full : NULL);
  if (error) {
    char msg[256];
    snprintf(msg, sizeof(msg), source == kPickerSource_Scan ? "%s" : "Can't use it: %s", error);
    SetMessage(msg, C_BAD);
    return false;
  }
  *picked = source;
  snprintf(path, path_size, "%s", source == kPickerSource_Rom ? full : "");
  return true;
}

// Index of the row at touch (tx, ty), or -1.
static int TouchRow(int tx, int ty) {
  if (ty < kListY || ty >= kListY + kRows * kRowH || tx >= kUiW - 8)
    return -1;
  int i = P.top + (ty - kListY) / kRowH;
  return i < P.count ? i : -1;
}

bool Picker_Run(PickerMode mode, const char *message, const char *start_dir, bool has_builtin, bool has_datafile,
                PickerLoadFn *load, PickerSource *picked, char *picked_path, size_t picked_path_size) {
  memset(&P, 0, sizeof(P));
  P.entries = calloc(kMaxEntries, sizeof(Entry));
  if (!P.entries)
    return false;
  P.mode = mode;
  P.has_builtin = has_builtin, P.has_datafile = has_datafile;
  bool in_menu = mode != kPickerMode_Game;  // Luigi or Change mode: opened from the menu
  // From the menu: the menu's game font has no lower case, '/', ':' or '_' (file names),
  // so the picker's own font while it's open.
  bool game_font = !Ui_UsingFallbackFont();
  if (game_font)
    Ui_InitFallbackFont();

  // Open in the remembered ROM's folder (with the cursor on it), else the root.
  const char *select = NULL;
  char dir[512] = "";
  if (start_dir && !strncmp(start_dir, "sdmc:/", kRootPathLen)) {
    snprintf(dir, sizeof(dir), "%s", start_dir);
    char *slash = strrchr(dir, '/');
    if (slash && slash >= dir + kRootPathLen - 1) {
      select = start_dir + (slash - dir) + 1;
      slash[1] = 0;
    }
  }
  SetDir(dir[0] ? dir : "sdmc:/");
  if (!ListDir(select)) {
    SetDir("sdmc:/");
    ListDir(NULL);
  }
  if (message)
    SetMessage(message, in_menu ? C_TEXT : C_WARN);

  if (!in_menu)
    Ui_TakeScreen();
  bool done = false, quit = false;
  int touch_prev = -1;
  while (!done && !quit && aptMainLoop()) {
    hidScanInput();
    uint32_t down = hidKeysDown(), held = hidKeysHeld();
    // D-pad / Circle Pad up and down repeat while held.
    uint32_t vert = held & (KEY_UP | KEY_DOWN);
    if (down & (KEY_UP | KEY_DOWN)) {
      Move(down & KEY_UP ? -1 : 1);
      P.repeat_key = down & (KEY_UP | KEY_DOWN), P.repeat_frames = 0;
    } else if (vert && vert == P.repeat_key && ++P.repeat_frames > 18 && P.repeat_frames % 4 == 0) {
      Move(vert & KEY_UP ? -1 : 1);
    } else if (!vert) {
      P.repeat_key = 0;
    }
    if (down & (KEY_LEFT | KEY_L))
      Move(-kRows);
    if (down & (KEY_RIGHT | KEY_R))
      Move(kRows);
    if (down & KEY_A)
      done = Activate(load, picked, picked_path, picked_path_size);
    else if ((down & KEY_B) && in_menu && IsRoot())
      quit = true;  // (from the menu: back to it)
    else if (down & KEY_B)
      GoUp();
    if (down & KEY_START)
      quit = true;
    if (down & KEY_TOUCH) {
      touchPosition t;
      hidTouchRead(&t);
      int i = TouchRow(t.px, t.py);
      if (i >= 0 && i == P.sel && i == touch_prev) {
        done = Activate(load, picked, picked_path, picked_path_size);
      } else if (i >= 0) {
        Move(i - P.sel);
      }
      touch_prev = i;
    }
    if (done)
      break;
    if (P.dirty) {
      DrawBottom();
      P.dirty = false;
    }
    Present();
  }
  FreeEntries();
  free(P.entries);
  P.entries = NULL;
  // (Change mode, a new game loaded: its font, also after a hack's fallback font.)
  if (game_font || (mode == kPickerMode_Change && done))
    Ui_Init();
  if (in_menu)
    return done;  // the menu draws its page again
  // Both screens black until the game draws (Luigi's look may still be made first).
  memset(Video_GetPixelBuffer(), 0, Video_GetPixelPitch() * 224);
  Ui_FillRect(0, 0, kUiW, kUiH, 0);
  Video_Present(kDisplayMode_Original);
  Ui_ReleaseScreen();
  return done;
}
