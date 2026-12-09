// The ROM picker's labels (picker_3ds.h): what a ROM is, and for a hack what the port does
// with it, from a few fixed places of the ROM. No 3DS calls: tools/picker-labels.sh runs
// the same code on a PC over the hack survey's ROMs.
//
// A hack's label says what runs and what may not, from the checks the game makes when the
// data is loaded (the same bytes, so the label and the game agree):
//   - Lunar Magic's version: the converter takes 1.4x-3.6x (the versions the hack survey
//     has, the hack survey notes); others are labelled "not tested".
//   - UberASM (smw_uberasm.c Uber_Init), Sprite Tool / PIXI custom sprites
//     (smw_custom_sprites.c CSpr_Init), the music engine (smw_amk.c Amk_RomKind; AddmusicK's
//     version, smw_amk_driver.c AmkDrv_EngineName): their code runs.
//   - What may not: a hack with a custom sprite tool also patches the game in places the port
//     doesn't run (in the survey every "Some issues" hack has one, and no Accurate one);
//     an engine the C driver doesn't play runs on the emulated SPC700, which crackles on an
//     Old 3DS (the development notes Q19).
// Which hack is Playable and which has "Some issues" can't be told from these (the survey's
// hacks with a sprite tool are in both): that one gets "may not run", not a promise.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "luigi_extract.h"
#include "picker_3ds.h"
#include "smw_amk.h"
#include "smw_amk_driver.h"

PickerLabel Picker_LabelFromHeader(uint64_t file_size, const uint8_t *hdr, size_t hdr_len) {
  uint64_t rom_size = file_size - ((file_size & 0x7fff) == 0x200 ? 0x200 : 0);
  if (rom_size < 0x8000 || hdr_len < 0x20)
    return kPickerLabel_NotRom;
  // The All-Stars + World title (21 bytes at $00:FFC0), as luigi_extract.c knows it.
  if (LuigiExtract_IsRomTitle(hdr))
    return kPickerLabel_AllStars;
  if (memcmp(hdr, "SUPER MARIOWORLD", 16) != 0)
    return kPickerLabel_NotSmw;
  if (hdr[0x15] == 0x23)  // map mode: SA-1
    return kPickerLabel_Sa1;
  if (rom_size != 0x80000)
    return kPickerLabel_Hack;
  switch (hdr[0x19]) {  // region
  case 0: return kPickerLabel_Japan;
  case 1: return kPickerLabel_Usa;
  case 2: return kPickerLabel_Europe;
  default: return kPickerLabel_OtherRegion;
  }
}

static uint32_t PcOf(uint32_t snes) {
  return ((snes >> 16) & 0x7f) << 15 | (snes & 0x7fff);
}

// A ROM byte by SNES address (LoROM); 0 past the end, as the game's RomByte. Read a page at
// a time (on the console each read is an SD card access; a row's label reads ~70 bytes).
static struct {
  uint32_t pc;  // the page's offset, or ~0
  uint8_t b[0x1000];
} g_page = { .pc = ~0u };

static uint8_t Byte(PickerReadFn *read, void *ctx, uint32_t snes) {
  uint32_t pc = PcOf(snes), page = pc & ~0xfffu;
  if (g_page.pc != page) {
    g_page.pc = ~0u;
    if (read(ctx, page, g_page.b, sizeof(g_page.b)))
      g_page.pc = page;
  }
  uint8_t b;
  if (g_page.pc == page)
    return g_page.b[pc - page];
  return read(ctx, pc, &b, 1) ? b : 0;  // (the ROM's last page, cut short)
}

static uint32_t Long(PickerReadFn *read, void *ctx, uint32_t snes) {
  return Byte(read, ctx, snes) | Byte(read, ctx, snes + 1) << 8 | Byte(read, ctx, snes + 2) << 16;
}

// smw_custom_sprites.c Hijacked / WritesExtraBits / CSpr_Init's test.
static bool Hijacked(PickerReadFn *read, void *ctx, uint32_t site) {
  uint8_t op = Byte(read, ctx, site), bank = Byte(read, ctx, site + 3) & 0x7f;
  return (op == 0x22 || op == 0x5C) && bank >= 0x0E && bank < 0x7E;
}

static bool HasCustomSprites(PickerReadFn *read, void *ctx) {
  if (!Hijacked(read, ctx, 0x2A963) || !(Hijacked(read, ctx, 0x18172) || Hijacked(read, ctx, 0x185C3)))
    return false;
  uint32_t t = Long(read, ctx, 0x2A964) & 0x7fffff;  // (Uber_RomLong)
  uint8_t b[24 + 3];
  for (int i = 0; i < (int)sizeof(b); i++)
    b[i] = Byte(read, ctx, t + i);
  for (int i = 0; i < 24; i++)
    if (b[i] == 0x9F && b[i + 1] == 0x10 && b[i + 2] == 0xAB && b[i + 3] == 0x7F)  // STA $7FAB10,x
      return true;
  return false;
}

static PickerMusic ReadMusic(PickerReadFn *read, void *ctx, uint64_t rom_size, char *engine_name, size_t name_size) {
  uint8_t bank0[kAmkBank0Bytes], hdr[4];
  if (!read(ctx, 0, bank0, sizeof(bank0)))
    return kPickerMusic_Smw;
  bool amk_header = read(ctx, 0x70000, hdr, 4) && !memcmp(hdr, "@AMK", 4);
  switch (Amk_RomKind(bank0, (size_t)rom_size, amk_header)) {
  case kAmkRom_None: return kPickerMusic_Smw;
  case kAmkRom_Own: return kPickerMusic_Own;
  default: break;
  }
  // AddmusicK's engine: the first block of its upload at $0F:8000 (length, ARAM $0400).
  uint8_t blk[4];
  if (!read(ctx, 0x78000, blk, 4) || (blk[2] | blk[3] << 8) != 0x400)
    return kPickerMusic_AmkSpc;
  size_t len = blk[0] | blk[1] << 8;
  if (len > 0x1C00)
    len = 0x1C00;  // (AmkDrv_EngineName looks at ARAM up to $2000)
  uint8_t *engine = malloc(len ? len : 1);
  const char *name = engine && read(ctx, 0x78004, engine, len) ? AmkDrv_EngineName(engine, len) : NULL;
  free(engine);
  if (!name)
    return kPickerMusic_AmkSpc;
  snprintf(engine_name, name_size, "%s", name);
  return kPickerMusic_AmkC;
}

bool Picker_ReadHackInfo(PickerReadFn *read, void *ctx, uint64_t rom_size, PickerHackInfo *info) {
  memset(info, 0, sizeof(*info));
  g_page.pc = ~0u;  // (another ROM)
  uint8_t b[24];
  bool lm = read(ctx, 0x7F0A0, b, 24) && !memcmp(b, "Lunar Magic", 11);
  if (lm && !memcmp(b, "Lunar Magic Version ", 20)) {
    for (int i = 0; i < 4 && b[20 + i] >= ' ' && b[20 + i] < 0x7f; i++)
      info->lm_version[i] = (char)b[20 + i];
  }
  // Uber_Init: JMLs at UberASM's level, level init or game mode places.
  info->uberasm = Byte(read, ctx, 0xA242) == 0x5C || Byte(read, ctx, 0xA5EE) == 0x5C || Byte(read, ctx, 0x9322) == 0x5C;
  info->sprites = HasCustomSprites(read, ctx);
  info->music = (uint8_t)ReadMusic(read, ctx, rom_size, info->amk_engine, sizeof(info->amk_engine));
  return lm;
}

PickerLabel Picker_LabelRom(PickerReadFn *read, void *ctx, uint64_t file_size, uint8_t hdr[0x40],
                            PickerHackInfo *info) {
  memset(info, 0, sizeof(*info));
  memset(hdr, 0, 0x40);
  uint64_t header = (file_size & 0x7fff) == 0x200 ? 0x200 : 0;
  if (file_size < header + 0x8000)
    return kPickerLabel_NotRom;
  if (!read(ctx, 0x7FC0, hdr, 0x40))
    return kPickerLabel_Unreadable;
  PickerLabel label = Picker_LabelFromHeader(file_size, hdr, 0x40);
  // Hacks: Lunar Magic's version and custom code. A hack with its own title is one too if
  // Lunar Magic saved it (SA-1 stays SA-1: refused).
  if (label == kPickerLabel_Hack || label == kPickerLabel_NotSmw) {
    bool lm = Picker_ReadHackInfo(read, ctx, file_size - header, info);
    if (label == kPickerLabel_NotSmw && lm)
      label = hdr[0x15] == 0x23 ? kPickerLabel_Sa1 : kPickerLabel_Hack;
  }
  // Nothing of SMW's where a LoROM has it, and bigger than a LoROM can be (Super Demo World).
  if (label == kPickerLabel_NotSmw && file_size - header > 0x400000)
    label = kPickerLabel_ExLoRom;
  return label;
}

// The Lunar Magic versions the converter was tried on (the hack survey: 1.43 to 3.63).
static bool LmTested(const char *v) {
  int major = 0, minor = 0;
  if (sscanf(v, "%d.%d", &major, &minor) != 2)
    return false;
  return (major == 1 && minor >= 40) || major == 2 || (major == 3 && minor < 70);
}

static bool MayNotRun(const PickerHackInfo *h) {
  return !h->lm_version[0] || !LmTested(h->lm_version) || h->sprites;
}

static bool MayCrackle(const PickerHackInfo *h) {
  return h->music == kPickerMusic_AmkSpc || h->music == kPickerMusic_Own;
}

// "LM 2.53": green when nothing is known not to run, else orange; "ROM HACK" without
// Lunar Magic. The row has room for 9 characters, so the box spells it out.
const char *Picker_HackTag(const PickerHackInfo *h, PickerTone *tone) {
  static char tag[16];
  *tone = MayNotRun(h) || MayCrackle(h) ? kPickerTone_Warn : kPickerTone_Good;
  if (!h->lm_version[0])
    return "ROM HACK";
  snprintf(tag, sizeof(tag), "LM %s", h->lm_version);
  return tag;
}

// Up to 4 lines of 38 characters (the picker's box).
const char *Picker_HackText(const PickerHackInfo *h) {
  static char text[200];
  int n = 0, lines = 0;
#define LINE(...) (n += snprintf(text + n, sizeof(text) - n, __VA_ARGS__), lines++)
  if (!h->lm_version[0])
    LINE("A ROM hack without Lunar Magic.\n");
  else if (!LmTested(h->lm_version))
    LINE("Lunar Magic %s: not tested here.\n", h->lm_version);
  else if (!MayNotRun(h) && !MayCrackle(h))
    LINE("Lunar Magic %s hack: should play.\n", h->lm_version);
  else
    LINE("Lunar Magic %s hack.\n", h->lm_version);
  const char *parts[3];
  int np = 0;
  if (h->uberasm)
    parts[np++] = "UberASM";
  if (h->sprites)
    parts[np++] = "sprites";
  if (h->music == kPickerMusic_AmkC || h->music == kPickerMusic_AmkSpc)
    parts[np++] = "AddmusicK";
  else if (h->music == kPickerMusic_Own)
    parts[np++] = "own music";
  if (np) {
    n += snprintf(text + n, sizeof(text) - n, "Runs its ");
    for (int i = 0; i < np; i++)
      n += snprintf(text + n, sizeof(text) - n, "%s%s", parts[i], i + 1 < np ? ", " : ".\n");
    lines++;
  }
  if (MayNotRun(h))
    LINE("Some of its custom code may not run.\n");
  if (MayCrackle(h))
    LINE("Music may crackle on an Old 3DS.\n");
  if (lines < 4)
    LINE("Press A to play.");
  else if (n > 0 && text[n - 1] == '\n')
    text[n - 1] = 0;
#undef LINE
  return text;
}
