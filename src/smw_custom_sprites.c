// Sprite Tool / PIXI custom sprites (SMW_UBERASM; the development notes 2026-12-07 "Custom sprites").
//
// Sprite Tool (romi's, mikeyk's) and PIXI put JSLs/JMLs into the game's sprite code and keep
// their own state next to the game's sprite tables in WRAM (non-SA-1: the extra bits at
// $7FAB10,x, bit 3 = a custom sprite; the custom number at $7FAB9E,x; PIXI's extra bytes and
// property bytes at $7FAB28-$7FAB6F; custom shooters with bit 7 in $1783,x, generators in
// $18B9; cluster sprites numbered from $09, extended sprites from $13). Each hook replaces a
// few of the game's instructions and decides from that state what runs:
//   $02A963/$02A94B  the level loader (horizontal/vertical): the extra bits, the custom
//                    number, the extra bytes ([$CE],y: the sprite's level entry)
//   $02A866          a loader entry's number: custom shooters ($C0-$CF) and generators
//                    ($D0-$DF) with the custom bit are loaded here
//   $02A9A6, $02A9C9 the silver P-switch coin test, InitSpriteTables keeping the extra bits
//   $018127          the sprite's status handler (PIXI, newer Sprite Tool): status 1 the init
//                    ($018172: the custom table's acts-like and tweaker bytes copied by
//                    $0187A7, then the init pointer), 8 the main ($0185C3), others the game's
//                    handler for the acts-like number or the main (the extra property bytes)
//   $018151          an emptied slot: the extra bits cleared
//   $07F785          the end of the sprite table clear ($07F722): the extra bits cleared
//   $02AFFE, $02B395 the generator and the shooters, $02F815 cluster, $029B1B extended
// The C game keeps the game's sprite tables in g_ram in the SNES layout, so the hack's code
// can run on the emulated 65816 (smw_uberasm.c, Uber_Exec) against the same state: the C
// game reaches each of these places as the ROM would and, where the state says the sprite is
// a custom one (or where a hook's own code decides it, the loader), runs the game's code from
// that place emulated from the hack's ROM, with the hack's hook in it, until the game's code
// goes on (the RTS of the status handler, the instruction after the hook). The game's own
// routines the hack's code calls (GetDrawInfo-like routines, $01802A, $019138, $01A7DC,
// $07F7D2, $02A9E4, ...) run emulated from the ROM too, Lunar Magic's versions where it
// patched them. Nothing here knows a hack: the tool's hooks are found by their bytes, what
// they do is the hack's code.
#include "smw_custom_sprites.h"

#ifdef SMW_UBERASM
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "consts.h"
#include "assets/smw_assets.h"
#include "common_rtl.h"
#include "funcs.h"
#include "smw_rtl.h"
#include "smw_uberasm.h"
#include "smw_wide.h"
#include "lm_newer_ow.h"
#include "variables.h"

bool g_csp_on;

enum {
  kS_018127 = 1 << 0, kS_018151 = 1 << 1, kS_02A866 = 1 << 2, kS_02A94B = 1 << 3, kS_02A963 = 1 << 4,
  kS_02A9A6 = 1 << 5, kS_02A9C9 = 1 << 6, kS_07F785 = 1 << 7, kS_02AFFE = 1 << 8, kS_02B395 = 1 << 9,
  kS_02F815 = 1 << 10, kS_029B16 = 1 << 11, kS_018172 = 1 << 12, kS_0185C3 = 1 << 13, kS_00A686 = 1 << 14,
};
static uint32 g_cs_sites;  // the hooks the hack has
static int g_cs_reports;

// The extra bits of normal sprite k ($7FAB10,x).
#define EXTRA_BITS(k) g_ram[0x1AB10 + (k)]

// A budget per run: a sprite's code is ~100-2,000 instructions a frame (with the game's
// routines it calls), but some wait in a loop over several SNES frames (srp2's intro sprite:
// a delay of 65,536 instructions). More: code that doesn't return (smwcp1's cutscene sprite
// runs its own frame loop, waiting for the NMI's $10), stopped and the sprite erased.
enum { kStepsSprite = 200000, kStepsLoad = 200000 };

static bool Hijacked(uint32 site) {
  uint8 op = Uber_RomByte(site), bank = Uber_RomByte(site + 3) & 0x7f;
  return (op == 0x22 || op == 0x5C) && bank >= 0x0E && bank < 0x7E;
}

// The hook's code at site writes the extra bits ($7FAB10,x: STA long,x) within n bytes.
static bool WritesExtraBits(uint32 site, int n) {
  uint32 t = Uber_RomLong(site + 1);
  for (int i = 0; i < n; i++)
    if (Uber_RomByte(t + i) == 0x9F && Uber_RomByte(t + i + 1) == 0x10 && Uber_RomByte(t + i + 2) == 0xAB &&
        Uber_RomByte(t + i + 3) == 0x7F)
      return true;
  return false;
}

bool CSpr_Init(void) {
  g_cs_sites = 0;
  g_cs_reports = 0;
  const char *off = getenv("SMW_CUSTOM_SPRITES_OFF");  // PC tools: A/B without them
  if (off && *off == '1')
    return false;
  // The loader's hook (where the extra bits are made) and the init or main hook.
  if (!Hijacked(0x2A963) || !WritesExtraBits(0x2A963, 24) || !(Hijacked(0x18172) || Hijacked(0x185C3)))
    return false;
  static const struct { uint32 site, bit; } kSites[] = {
    { 0x18127, kS_018127 }, { 0x18151, kS_018151 }, { 0x2A866, kS_02A866 }, { 0x2A94B, kS_02A94B },
    { 0x2A963, kS_02A963 }, { 0x2A9A6, kS_02A9A6 }, { 0x2A9C9, kS_02A9C9 }, { 0x7F785, kS_07F785 },
    { 0x2AFFE, kS_02AFFE }, { 0x2B395, kS_02B395 }, { 0x2F815, kS_02F815 }, { 0x29B1B, kS_029B16 },
    { 0x29B16, kS_029B16 }, { 0x18172, kS_018172 }, { 0x185C3, kS_0185C3 }, { 0xA686, kS_00A686 },
  };
  for (size_t i = 0; i < sizeof(kSites) / sizeof(kSites[0]); i++)
    if (Hijacked(kSites[i].site))
      g_cs_sites |= kSites[i].bit;
  printf("The hack has Sprite Tool / PIXI custom sprites: their code runs.\n");
  return true;
}

static bool Run(int slot, const char *name, uint32 start, uint32 own_to, uint8 call, uint8 db, uint16 a, uint8 x,
                uint8 y, int max_steps, UberExec *e) {
  *e = (UberExec){
    .start = start, .own_from = call ? 0 : start, .own_to = call ? 0 : own_to, .call = call, .db = db,
    .a = a, .x = x, .y = y, .max_steps = max_steps, .slot = slot, .name = name,
  };
  return Uber_Exec(e);
}

static void Report(const char *what, uint32 back) {
  if (g_cs_reports++ < 20)
    printf("Custom sprites: the %s code went on at $%06x (not a place the C game knows).\n", what, (unsigned)back);
}

// The ROM address of a level sprite entry p (in the data's copy of the list $CE points to).
static bool EntryRom(const uint8 *p, uint32 *rom) {
  uint32 base = Load24(ptr_sprite_list_data);
  const uint8 *blob = kLvlSprBlob(base);
  if (!blob || p < blob || p - blob > 0xffff)
    return false;
  // Through the LoROM bank boundaries: banks hold $8000 bytes at $8000-$FFFF.
  uint32 lin = ((base >> 16) & 0x7f) << 15 | (base & 0x7fff), off = lin + (uint32)(p - blob);
  uint32 a = (off >> 15) << 16 | 0x8000 | (off & 0x7fff);
  for (int i = 0; i < 3; i++) {
    uint32 ai = ((off + i) >> 15) << 16 | 0x8000 | ((off + i) & 0x7fff);
    if (Uber_RomByte(ai) != p[i])
      return false;
  }
  *rom = a;
  return true;
}

// $CE-$D0 (the loader's [$CE],y) at the entry, for one run; put back after.
typedef struct SavedList { uint8 b[3]; } SavedList;
static SavedList PointListAt(uint32 rom) {
  SavedList s = { { g_ram[0xCE], g_ram[0xCF], g_ram[0xD0] } };
  g_ram[0xCE] = (uint8)rom, g_ram[0xCF] = (uint8)(rom >> 8), g_ram[0xD0] = (uint8)(rom >> 16);
  return s;
}
static void PutListBack(SavedList s) {
  g_ram[0xCE] = s.b[0], g_ram[0xCF] = s.b[1], g_ram[0xD0] = s.b[2];
}

int CSpr_LoadSpecial(const uint8 *p, uint8 k, uint16 x) {
  uint32 rom;
  if (!(g_cs_sites & kS_02A866) || !EntryRom(p, &rom))
    return -1;
  // As the loader has it at $02A866: A = $05 = the number, X = $02 = the list index, Y at
  // byte 1, $00/$01 the column (or row) being loaded.
  g_ram[0] = (uint8)x, g_ram[1] = x >> 8, g_ram[2] = k, g_ram[5] = p[2];
  SavedList s = PointListAt(rom);
  UberExec e;
  // Ends where the game's loader goes on: $02A8DD (a normal sprite, status 1), $02A8DF (status
  // 9, in A), $02A846 (the next entry: loaded, e.g. a shooter or generator, or nothing). An
  // entry without the custom bit: only the hook (it clears $7FAB1C), back at $02A86A/$02A88C,
  // and the C game loads it.
  bool custom = p[0] & 8;
  bool ok = Run(kUberCs_Load, "custom entry load", 0x2A866, custom ? 0x2A8DD : 0x2A86A, 0, 0x02, p[2], k, 1,
                kStepsLoad, &e);
  PutListBack(s);
  if (!custom)
    return -1;
  if (!ok)
    return 0;
  if (e.back == 0x2A8DD)
    return 1;
  if (e.back == 0x2A8DF)
    return (uint8)e.a_out;
  if (e.back != 0x2A846)
    Report("custom entry load", e.back);
  return 0;
}

bool CSpr_LoadEntry(const uint8 *p, uint8 j, uint8 k, uint16 x, uint8 status, bool vertical, bool keep_pos) {
  uint32 site = vertical ? 0x2A94B : 0x2A963, rom;
  if (!(g_cs_sites & (vertical ? kS_02A94B : kS_02A963)) || !EntryRom(p, &rom))
    return false;
  uint8 pos[4] = { spr_ypos_lo[j], spr_ypos_hi[j], spr_xpos_lo[j], spr_xpos_hi[j] };
  // At $02A963: A = byte 0 of the entry, Y at it, X = the slot, $02 the list index, $04
  // the status, $05 the number.
  g_ram[0] = (uint8)x, g_ram[1] = x >> 8, g_ram[2] = k, g_ram[4] = status, g_ram[5] = p[2];
  SavedList s = PointListAt(rom);
  UberExec e;
  bool ok = Run(kUberCs_LoadEntry, "custom sprite load", site, site + 4, 0, 0x02, p[0], j, 0, kStepsLoad, &e);
  PutListBack(s);
  if (keep_pos)  // (Lunar Magic 3's loader: the C's position, its own Y screens)
    spr_ypos_lo[j] = pos[0], spr_ypos_hi[j] = pos[1], spr_xpos_lo[j] = pos[2], spr_xpos_hi[j] = pos[3];
  if (ok && e.back != site + 4 && e.back != site + 5)  // (the JML form goes on after the 5 bytes it replaced)
    Report("custom sprite load", e.back);
  // The silver P-switch turns sprites without $190F bit 6 into coins: the hack's test reads
  // its custom table for a custom sprite ($02A9A3: PHX : LDA $9E,x : the hook : PLX : AND #$40).
  bool silver = false;
  if (timer_silver_pswitch) {
    uint8 v = LM_SPRITE_TWEAKER(5, kInitializeNormalSpriteRAMTables_Sprite190FVals, spr_spriteid[j] <= 200 ? spr_spriteid[j] : 0);
    if ((g_cs_sites & kS_02A9A6) && Run(kUberCs_Silver, "custom silver coin", 0x2A9A3, 0x2A9AC, 0, 0x02, 0, j, 0,
                                        kStepsLoad, &e) && e.back == 0x2A9AC)
      v = (uint8)e.a_out;
    silver = !(v & 0x40);
  }
  if (silver) {
    spr_spriteid[j] = 0x21;
    spr_current_status[j] = 8;
    InitializeNormalSpriteRAMTables(j);
    spr_table15f6[j] = spr_table15f6[j] & 0xF1 | 2;
  } else if (!(g_cs_sites & kS_02A9C9) ||
             !Run(kUberCs_InitTables, "custom init tables", 0x2A9C9, 0x2A9CD, 0, 0x02, 0, j, 0, kStepsLoad, &e)) {
    InitializeNormalSpriteRAMTables(j);
  }
  return true;
}

#ifdef SMW_WIDESCREEN
// The wide view (smw_wide.h) loads level sprites further out (WIDE_SPAWN_L/R) and keeps the
// game's own ones longer (WIDE_DESPAWN), but a custom sprite tests "off screen" in its own
// code against the SNES's window: loaded at the wide spawn column (0x120 + WIDE_R right of the
// window) it erased itself in its first main, and that column doesn't come back. So in the wide
// view a custom sprite outside the SNES's usual range (-0x40 .. 0x130 of the window, the game's
// SubOffscreen) but inside the wide one doesn't run (as if not loaded yet: the SNES wouldn't
// have it), and one outside the wide range is erased as the game's SubOffscreen does. True:
// it doesn't run this frame.
static bool WideHold(uint8 k, uint8 status) {
  if (!(g_wide_l | g_wide_r) || (misc_level_layout_flags & 1) || !status || status == 0x0B)
    return false;
  int wx = (int16)(GetSprXPos(k) - mirror_current_layer1_xpos);
  if (wx >= -0x40 && wx < 0x130)
    return false;
  if (wx < -0x40 - g_wide_l || wx >= 0x130 + g_wide_r) {
    if (spr_load_status_table_index[k] != 0xFF)
      sprites_load_status[spr_load_status_table_index[k]] = 0;
    spr_current_status[k] = 0;  // (its extra bits: cleared by the hack's code next frame)
  }
  return true;
}
#endif

bool CSpr_HandleSprite(uint8 k) {
  uint8 bits = EXTRA_BITS(k), status = spr_current_status[k];
  if (!(bits & 8) && !(bits && !status && (g_cs_sites & kS_018151)))
    return false;
#if defined(SMW_WIDESCREEN) && !defined(CSP_WIDE_HOLD_OFF)  // (_OFF: A/B checks, tools/wide-pc.sh)
  if ((bits & 8) && WideHold(k, status))
    return true;
#endif
  UberExec e;
  // ProcessNormalSprites' JSR $8127 (DB = $01, X = the slot): the handler's RTS ends it.
  if (!Run(kUberCs_Sprite, "custom sprite", 0x18127, 0, 2, 0x01, status, k, 0, kStepsSprite, &e)) {
    spr_current_status[k] = 0;  // a runaway sprite: gone
    EXTRA_BITS(k) = 0;
  }
  return true;
}

void CSpr_ClearTables(uint8 k) {
  if (!g_csp_on || !(g_cs_sites & kS_07F785))
    return;
  UberExec e;
  // The whole routine ($07F722, called with JSL), as the hook's JML form (newer PIXI) ends
  // with the routine's RTL; the C cleared the game's tables the same way already.
  Run(kUberCs_ClearTables, "custom clear tables", 0x7F722, 0, 3, 0x01, 0, k, 0, kStepsLoad, &e);
}

void CSpr_LevelInit(void) {
  if (!g_csp_on || !(g_cs_sites & kS_00A686))
    return;
  UberExec e;
  // InitializeLevelRAM at $00A686 (STZ $149A ...): PIXI's code clears the cluster sprites'
  // tables ($1E02-$1EA0) and goes on at $00A68F.
  Run(kUberCs_LevelInit, "custom level init", 0xA686, 0xA68A, 0, 0x00, 0, 0, 0, kStepsLoad, &e);
}

bool CSpr_Generator(void) {
  if (!(g_cs_sites & kS_02AFFE) || !(gen_spr_spriteid & 0x80))
    return false;
  UberExec e;
  if (!Run(kUberCs_Generator, "custom generator", 0x2AFFE, 0, 2, 0x02, gen_spr_spriteid, spr_current_slotid, 0,
           kStepsSprite, &e))
    gen_spr_spriteid = 0;
  return true;
}

bool CSpr_Shooter(uint8 i) {
  uint8 id = shooter_spr_spriteid[i];
  if (!(g_cs_sites & kS_02B395) || !(id & 0x80))
    return false;
  UberExec e;
  // At $02B395: A = $1783,x, X = the slot; on at $02B3A7 (DEX: the next one).
  if (!Run(kUberCs_Shooter, "custom shooter", 0x2B395, 0x2B3A7, 0, 0x02, id, i, 0, kStepsSprite, &e))
    shooter_spr_spriteid[i] = 0;
  else if (e.back != 0x2B3A7)
    Report("custom shooter", e.back);
  return true;
}

bool CSpr_Cluster(uint8 i, uint8 id) {
  if (id < 9)
    return false;
  UberExec e;
  if ((g_cs_sites & kS_02F815) &&
      !Run(kUberCs_Cluster, "custom cluster", 0x2F815, 0x2F81D, 0, 0x02, id, i, 0, kStepsSprite, &e))
    cluster_spr_spriteid[i] = 0;
  return true;  // (without the hook: a number past the game's table, nothing runs)
}

bool CSpr_Extended(uint8 k, uint8 id) {
  if (id < 0x13)
    return false;
  UberExec e;
  if ((g_cs_sites & kS_029B16) &&
      !Run(kUberCs_Extended, "custom extended", 0x29B16, 0, 2, 0x02, id, k, 0, kStepsSprite, &e))
    ext_spr_spriteid[k] = 0;
  return true;
}
#endif  // SMW_UBERASM
