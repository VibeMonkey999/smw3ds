// UberASM in ROM hacks (SMW_UBERASM; the development notes, 2026-12-05): a spike.
//
// Most popular hacks use UberASM (UberASM Tool, or the older uberASM patch): their own
// 65816 code per level, per overworld, per game mode, plus global and status bar code,
// called from JMLs the tool puts into the game's code (smw_uberasm.h lists the places).
// The C game doesn't run 65816 code, so here, as for AddmusicK (smw_amk.c), the hack's
// own routines run on upstream's 65816 emulation (src/snes/cpu.c) against the game's RAM
// (g_ram, which the C game keeps in the SNES layout) and the hack's ROM (kRom, from
// smw_assets.dat, put into upstream's cart):
// - at each place, the C game calls Uber_Run, which starts the emulated CPU where the
//   hack's JML leads, with the registers the game has there, and stops when the code
//   jumps back into the game's banks ($00-$0D) with the stack where it started (a JML or
//   RTL back, not a call); the C game then goes on as the ROM would from there;
// - the game's routines the hack's code calls run emulated from the ROM too, except a few
//   that UberASM's wrappers call in place of the instruction they replaced (kUberTraps):
//   those run as C, so the C game's state stays its own (and the C caller skips its call);
// - its writes to the PPU, DMA, HDMA and IRQ registers go through upstream's snes_write
//   to the same g_ppu / g_dma the C game's writes go to (WriteReg); HDMA on any channel
//   with tables anywhere (smw_rtl.c, SmwDrawPpuFrame);
// - a routine that runs too long (an endless loop, code that waits for an interrupt) is
//   stopped and that hook turned off; the game goes on without it.
// The same runs the hacks' other patches of the game's code (kUberRoutines: custom status
// bars, death counters, level-name patches): where a hack put a JML/JSL into its own code
// inside one of these routines, the C game runs the whole routine emulated from the hack's
// ROM (the game's part and the hack's) instead of its C version; it is called as the game
// calls it (JSR/JSL) and ends when it returns to the caller.
// Code that runs over several frames (the development notes 2026-12-07 "Hacks' own frame loops"): a run
// that waits for the NMI the way the game's main loop does (LDA $10 : BEQ, e.g. a cutscene
// that takes over the game until it ends) holds the frame: the C game's frame ends there,
// the NMI runs, and the next frames go on in the hack's code instead of the main loop, until
// it returns into the game. Code that reaches the main loop's end ($008075, e.g. a file select
// that skips the player select with a faked stack) ends the frame's game mode there.
#include "smw_uberasm.h"

#ifdef SMW_UBERASM
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__linux__) && !defined(__3DS__)
#include <unistd.h>
#include <sys/syscall.h>
#include <linux/perf_event.h>
#endif
#include "common_rtl.h"
#include "common_cpu_infra.h"
#include "snes/snes.h"
#include "snes/cpu.h"
#include "assets/smw_assets.h"
#include "variables.h"
#include "funcs.h"
#include "smw_rtl.h"
#include "smw_custom_sprites.h"

bool g_uber_active;
bool g_uber_running;
bool g_uber_off;

typedef struct UberHookInfo {
  uint32 site;      // the game's address with the hack's JML
  uint8 m, x;       // the 65816's register sizes there (1 = 8-bit)
  uint16 a;         // A there (where the code relies on it)
  int max_steps;    // 65816 instructions per call before the hook is turned off
  const char *name;
  uint32 back[2];   // where UberASM jumps back to (others are reported once)
} UberHookInfo;

enum {
  kStepsFrame = 300000,   // per-frame hooks: a SNES frame has room for ~20,000 instructions
  kStepsInit = 2000000,   // power-on, level and overworld loads (screen off, decompression)
};

// The game's routines a hack's patch may sit in. Patched: the CRC-32 of crc_from..crc_to
// (code and the data it reads from the ROM; to: exclusive) isn't the unmodified game's (hex
// edits: smwbeta's and quickie2's status bars), or a JML/JSL into a hack's code (bank
// $0E-$7D) is anywhere in from..to (the unmodified game has none there, at any byte); skip:
// a hook of its own (UberASM's status bar), left out of both.
typedef struct UberRoutineInfo {
  uint32 addr;            // entry
  uint32 from[2], to[2];  // the routine's code
  uint32 crc_from, crc_to, crc;
  uint8 m, x;             // register sizes at the game's calls (1 = 8-bit)
  uint8 call;             // 2: JSR (ends with RTS), 3: JSL (RTL)
  uint8 db;               // the data bank the game's calls have
  uint32 skip;
  const char *name;
  uint32 insn;            // nonzero: only these offsets from from[0] (bit i: offset i, the
                          // game's instruction starts) are looked at for a JML/JSL
} UberRoutineInfo;

static const UberRoutineInfo kUberRoutines[kUberR_Count] = {
  [kUberR_StatusBarInit] = { 0x8CFF, { 0x8CFF }, { 0x8D90 }, 0x8C81, 0x8DAC, 0x5E9F93CC, 1, 1, 2, 0, 0, "status bar init" },
  [kUberR_StatusBarUpload] = { 0x8DAC, { 0x8DAC }, { 0x8DE7 }, 0x8DAC, 0x8DE7, 0x19A6B293, 1, 1, 2, 0, 0, "status bar upload" },
  [kUberR_StatusBar] = { 0x8E1A, { 0x8E1A, 0x9012 }, { 0x8FFA, 0x90D1 }, 0x8DE7, 0x90D1, 0xAD2A3EF0, 1, 1, 2, 0, 0x8E1A,
                         "status bar" },
  [kUberR_Stripe] = { 0x85D2, { 0x85D2 }, { 0x85FA }, 0x85D2, 0x85FA, 0xCDA20678, 1, 1, 2, 0, 0, "stripe upload" },
  [kUberR_Kill] = { 0xF606, { 0xF606 }, { 0xF629 }, 0xF606, 0xF629, 0x1002469B, 1, 1, 3, 0, 0, "player death" },
  [kUberR_PitFall] = { 0xF60A, { 0xF60A }, { 0xF629 }, 0xF60A, 0xF629, 0x8FF58B87, 1, 1, 3, 0, 0, "player death (pit)" },
  [kUberR_LifeCounter] = { 0x5DBF2, { 0x5DBF2 }, { 0x5DC37 }, 0x5DBF2, 0x5DC37, 0x7E5A2821, 1, 1, 3, 0, 0,
                           "overworld lives" },
  // Lunar Magic's (only with its level names patch): JMLs only, not at its table address
  // ($03BB57).
  [kUberR_LevelName] = { 0x3BB20, { 0x3BB20, 0x3BB5A }, { 0x3BB56, 0x3BB72 }, 0, 0, 0, 0, 0, 3, 4, 0, "level name" },
  // Level load: layer 3's scroll RAM (mimdr's JML at its end uploads its bottom HUD's
  // graphics and tilemap to VRAM $4000 in game mode 12; nsmw1, smwcp1 hook it too). JMLs/JSLs
  // at its instructions only: its bytes have one elsewhere ($5C $14 $A5 in STZ $145C : LDA),
  // and old hacks put data over it (sdw).
  [kUberR_Layer3Init] = { 0x5BE8A, { 0x5BE8A }, { 0x5BEA6 }, 0, 0, 0, 1, 1, 3, 0, 0, "layer 3 init",
                          1u << 0 | 1u << 1 | 1u << 2 | 1u << 3 | 1u << 5 | 1u << 8 | 1u << 0xB | 1u << 0xE |
                          1u << 0x11 | 1u << 0x14 | 1u << 0x16 | 1u << 0x18 | 1u << 0x1A | 1u << 0x1B },
  // The "no more sprite tile limits" patch (Uber_OamSlot: its own detection and runner).
  [kUberR_OamSlot] = { 0x180D2, { 0 }, { 0 }, 0, 0, 0, 1, 1, 0, 1, 0, "sprite OAM slot" },
  // Game mode 00: the Nintendo Presents screen's OAM tiles, tables, sound, timer, palette and
  // layers (smwbeta, ysq, archipelago, drmario: a patch's JML per tile at $00939E and
  // its own tables; srp1, smwcp2: no logo; omh, magdragons: other timers). Its own detection
  // (PresentsChanged).
  [kUberR_Presents] = { 0x9391, { 0 }, { 0 }, 0, 0, 0, 1, 1, 2, 0, 0, "Nintendo Presents" },
  // Mario's own graphics (Mario's 8x8 Tiles DMA-er: xalabaias, nsmw2, smwcp2, 2kaizo2learn; the
  // 32x32 player tilemap: ysq; drmario's, 7statues'...): the player draw (its tile tables at
  // $00DF1A-$00E00B, JMLs/JSLs in it or in its tile pointers at $00F636; not Lunar Magic's
  // per-level palette hook at $00E31B) and the NMI's upload of the tiles it chose (its CRC-32,
  // without Lunar Magic's palette hook at $00A31A; no JML scan: the game's own LDA #$00 : JSL
  // looks like one). Both or neither where the draw's pointers changed (Uber_Init).
  [kUberR_PlayerDraw] = { 0xE2BD, { 0xE2BD, 0xF636 }, { 0xE4B9, 0xF69F }, 0xDF1A, 0xE00C, 0x853630F9, 1, 1, 3, 0, 0,
                          "player draw" },
  [kUberR_PlayerUpload] = { 0xA300, { 0 }, { 0 }, 0xA300, 0xA390, 0x636D804A, 1, 1, 2, 0, 0xA31A, "player upload" },
  // The random number routine ($01ACF9 and $01AD07, with its two JSLs): ysq and avsmw have
  // one that reads the PPU's H counter and leaves the game's $148B/$148C alone (ysq keeps its
  // own state there: its HUD row's digits, its levels' layer 2 HDMA).
  [kUberR_Rand] = { 0x1ACF9, { 0x1ACF9 }, { 0x1AD30 }, 0x1ACF9, 0x1AD30, 0x3C227B9B, 1, 1, 3, 0, 0, "random numbers" },
};

// Places in the game's code a hack may have changed, run as a whole where the C game
// reaches them: the calls of the routines above (quickie and babykaizo skip them with
// BRA: no status bar; 2kaizo2learn JSLs its own code that calls them) and the status bar's
// IRQ setup in the NMI and the IRQ itself (nsmw2, uncharted, 2kaizo2learn: levels without
// the split; mimdr: its status bar at the bottom). Changed: the bytes aren't the game's
// instructions orig (len bytes), or the CRC-32 of site..crc_to isn't the game's. What is
// there runs from site until the code leaves site..site+len (crc_to) and own_from..own_to.
typedef struct UberSite {
  uint32 site;
  uint8 len;
  uint8 orig[8];   // the game's instructions there
  uint8 regs;      // 1: carry = $0D9B bit 0, A = $0D9B >> 1 (after LDA $0D9B : LSR A);
                   // 2: A = $81, Y = $0D9B (the IRQ, after LDA #$81 : LDY $0D9B);
                   // 3: the caller's value pushed (low byte first, as PHA's of $1C, $1D);
                   // 4: level load: $0E/$0F = the level, A = $0F, Y = $0DB3, DB = $05;
                   // 5: A = $1426 (after LDA $1426 : BEQ);
                   // 6: LoadLevel, 8-bit: A = X = the value (screen, translevel), DB = $05;
                   // 7: LoadLevel, 16-bit: Y = 2 * the level, DB = $05;
                   // 8: level objects, 8-bit: A = X = the value (translevel), DB = $0D;
                   // 9: LoadLevel at $05D9EC: $01/$02 = the value's bytes, X 16-bit, DB = $05;
                   // 10: LoadLevel, X 16-bit: A = X = the value, DB = $05;
                   // 11: the overworld, a level beaten, 16-bit: X = the value (translevel),
                   //     A = ($1EA2,x | $80) & $FFBF (what the game stores), DB = $04;
                   // 12: level load, a standard object (JSR'd from $0DA411: $0DA413 pushed),
                   //     8-bit, A = the object's number, DB = $0D;
                   // 13: 8-bit, X = the sprite being processed ($15E9: the hurt routine's caller);
                   // 14: the dragon coin object at level load: X = A = the translevel & 7,
                   //     Y = the translevel >> 3, DB = $0D ($6B-$70: the Map16 pointers);
                   // 15: Mario's block code, 8-bit: Y = the value (the block);
                   // 16: 8-bit, A = the value;
                   // 17: a sprite's code in bank $01, 8-bit: X = the value's high byte (the
                   //     sprite's slot), Y = its low byte, DB = $01
                   // 18: LoadLevel at $05D971, X 16-bit: X = the value's low byte (the
                   //     entrance), A = its high byte (Mario's X, just stored to $94), DB = $05
  uint32 crc_to, crc;
  uint32 own_from, own_to;
  uint32 back[4];  // where the game's code goes on
  const char *name;
  uint8 need_jml;  // changed only with a JML/JSL at site or site + 3 (else: someone else's
                   // data); 2: only with a JML at site (Lunar Magic's own JSLs are there)
  uint32 jml_to;   // changed = a JML/JSL into a hack's banks ($0E-$7D) at an instruction of
                   // site..jml_to (Uber_HackCallIn, 8-bit A and X/Y at the site; the
                   // code there differs between Lunar Magic versions: no orig bytes)
  uint8 rts_end;   // an RTS (1; 2: RTL) of the routine the site is in (at the site's stack) ends the run
  bool own_sram;   // runs on the hack's own SRAM (with its own save code: its file data)
  uint8 pushed;    // bytes the code leaves pushed where it goes on (the game's PHAs it did:
                   // Uber_SitePushed)
  uint32 back_jml; // changed only with a JML at site to code that has a JML back to back_jml
                   // (in its first 512 bytes), where the game's code goes on (no RTS there):
                   // code added before the game's, not instead of it
  uint8 jml_scan;  // changed only with a JML at site to code (Lunar Magic's, its own bank) that
                   // has a JML/JSL into another of the hack's banks ($0E-$7D) in its first
                   // jml_scan bytes: the hack's code inside Lunar Magic's routine
} UberSite;

static const UberSite kUberSites[] = {
  // NMI: LDA $0D9B : BPL (levels, $0081CE) or JMP $82C4 (mode 7). JUMP½ uploads its status
  // bar layouts' palettes from $0081C9 (CGRAM DMA; its IRQ puts the level's back); smwcp2 and
  // xalabaias' "mode 7 in levels" patch at $0081C6 takes the mode 7 path for BG mode 7
  // (Uber_SiteReturn: where it went on).
  { 0x81C6, 8, { 0xAD, 0x9B, 0x0D, 0x10, 0x03, 0x4C, 0xC4, 0x82 }, .back = { 0x81CE, 0x82C4 },
    .name = "NMI's level / mode 7 choice", .need_jml = true },
  // NMI, first after the sound ports: LDA #$80 : STA $2100 : STZ $420C. HDMA patches JSL there
  // (an unidentified one with a table at $7FFF00, 8 entries of HDMAEN bits + channel
  // registers, in modes 0/0E/0F/14: nsmw1, mimdr, xalabaias, nsmw2, 7statues, avventure, the;
  // brutal's at $7FFB00, which its levels fill: CGRAM colours per line; srp2's $0D9F per game
  // mode) or JML (jump, jumphalf, omh: $0D9F = 0 in fades), then BRA/NOPs to $0081B2 or back to
  // $0081AF. The channels they enable go through $0D9F (SmwDrawPpuFrame's HDMAEN).
  { 0x81AA, 8, { 0xA9, 0x80, 0x8D, 0x00, 0x21, 0x9C, 0x0C, 0x42 }, .back = { 0x81B2 }, .name = "NMI HDMA setup",
    .need_jml = 1 },
  { 0x81F2, 5, { 0xB0, 0x03, 0x20, 0xAC, 0x8D }, 1, .back = { 0x81F7 }, .name = "NMI status bar upload" },
  { 0x82E8, 6, { 0x20, 0xAC, 0x8D, 0x20, 0x88, 0xA4 }, .back = { 0x82EE }, .name = "NMI status bar upload" },
  // NMI: the player's graphics upload, first: REP #$20 : LDX #$04. The Retry System
  // (akogare) DMAs its prompt's letters and arrow (sprite tiles, VRAM $6200-$65BF) there while
  // Mario dies, then the routine goes on. Only code that comes back to it (.back_jml; also
  // gpw2, jumphalf, omh): other hacks' code there replaces the upload (nsmw1, ysq, nsmw2,
  // xalabaias jump to its RTS at $00A38F, smwcp2 and 2kaizo2learn put an RTS at $00A304: their
  // own player graphics; nsmw1's and ysq's leave no Mario in the C game when run).
  { 0xA300, 4, { 0xC2, 0x20, 0xA2, 0x04 }, .back = { 0xA304 }, .name = "player graphics upload",
    .back_jml = 0xA304 },
  { 0x985A, 3, { 0x20, 0xFF, 0x8C }, .back = { 0x985D }, .name = "status bar init call" },  // mode 7 level load
  { 0xA5A8, 3, { 0x20, 0xFF, 0x8C }, .back = { 0xA5AB }, .name = "status bar init call" },  // level load
  { 0xA2D5, 3, { 0x20, 0x1A, 0x8E }, .back = { 0xA2D8 }, .name = "status bar call" },  // game mode 14
  // Game mode 14, after the status bar: JSL $00E2BD (the player draw). ysq JSLs its own level
  // code there (its counter row's OAM tiles, layer 2 HDMA, ExAnimation frames), which then
  // calls the player draw (a C trap for this site).
  { 0xA2D8, 4, { 0x22, 0xBD, 0xE2, 0x00 }, .back = { 0xA2DC }, .name = "player draw call" },
  // Level load (7statues: a JSL there, back to the NOP after it).
  { 0xA5D5, 3, { 0x20, 0x1A, 0x8E }, .back = { 0xA5D8, 0xA5D9 }, .name = "status bar call" },
  // Level load, after the status bar init: JSL $05809E (the level's tilemaps; nsmw2 sets
  // up its HUD after).
  { 0xA5AB, 4, { 0x22, 0x9E, 0x80, 0x05 }, .back = { 0xA5AF }, .name = "level tilemaps call" },
  // Game mode 14, last: JSL $028AB1 (extended sprites and more; nsmw2 draws its HUD after).
  { 0xA2E6, 4, { 0x22, 0xB1, 0x8A, 0x02 }, .back = { 0xA2EA }, .name = "level sprites call" },
  // NMI, levels: LDA $0D9B : BEQ ... LDY #$24 : STY $4209 (the IRQ line) ... STZ $2112;
  // a hack's code may also do the IRQ's part ($008394-$0083B1) there.
  { 0x8275, 0, {}, 0, 0x82B0, 0xC41D0805, 0x8394, 0x83B2, { 0x82B0, 0x83B2 }, "NMI status bar IRQ setup" },
  // IRQ, not mode 7: STA $4200 : LDY #$1F : JSR $843B (h-blank) : layer 3, BGMODE, CGADSUB.
  { 0x838C, 0, {}, 2, 0x83B2, 0xC9ABD728, 0, 0, { 0x83B2 }, "status bar IRQ" },
  // Nintendo Presents and the screens before a level / GAME OVER (GameMode00_LoadNintendoPresents_
  // 0093CA): JSR $ABED : STZ $0701 : STZ $0702 (the palettes, background colour 0). Only a
  // JML/JSL there or after the JSR: smwbeta's and magdragons' Nintendo Presents colours (the
  // game's palettes in other modes, background colour kept), drmario's HDMA gradient.
  { 0x93D7, 8, { 0x20, 0xED, 0xAB, 0x9C, 0x01, 0x07, 0x9C, 0x02 }, .back = { 0x93E0 }, .name = "palette load",
    .need_jml = 1 },
  // Game mode 12 (level load, not the castle cutscene): LDA $141A : BNE (green star block
  // count). The Retry System notes the level's checkpoint there ($7FB403) for its restart.
  { 0x91A6, 5, { 0xAD, 0x1A, 0x14, 0xD0, 0x05 }, .back = { 0x91B0, 0x91AB }, .name = "level load (retry checkpoint)" },
  // Game mode 14, a message box: JSL $05B10C. The Retry System's prompt (its own message
  // box states $1426 = $0C-$0E), VWF dialogue patches, other message box patches.
  { 0xA1DF, 4, { 0x22, 0x0C, 0xB1, 0x05 }, 5, .back = { 0xA1E3 }, .name = "message box call" },
  // Game mode 14, not paused: LDA $0D9B : BPL (mode 7 or not). The Retry System (invictus,
  // storks, quickie, quickie2, akogare, ...) runs its death prompt and restart there and
  // jumps back to $00A28F (mode 7) or $00A295.
  { 0xA28A, 5, { 0xAD, 0x9B, 0x0D, 0x10, 0x06 }, .back = { 0xA295, 0xA28F }, .name = "level code (retry)" },
  // Game mode 14: JSL $01808C (the sprites; 7statues and brutal run their level code first).
  { 0xA2E2, 4, { 0x22, 0x8C, 0x80, 0x01 }, .back = { 0xA2E6 }, .name = "sprites call" },
  // Game mode 14, last: PLA : STA $1D : PLA : STA $1C (layer 1 Y back), then JMP $8494. The
  // Retry System's prompt and its level restart (dram, dram2, 2kaizo2learn), ysq's HDMA.
  { 0xA2EA, 6, { 0x68, 0x85, 0x1D, 0x68, 0x85, 0x1C }, 3, .back = { 0xA2F0, 0x8494 }, .name = "level end (retry)" },
  // Level load, the level number in $0E/$0F before UberASM's STA $010B: a hack's level
  // redirects (multiple midway points, events: jump, jumphalf, srp2) at $05D8BC, or at
  // $05DCBE where Lunar Magic's older code jumps (smwcp1, drmario).
  { 0x5D8BC, 0, {}, 4, .own_from = 0x5D8BC, .own_to = 0x5D8C0, .back = { 0x5D8C0, 0x5D8C3 }, .name = "level number",
    .jml_to = 0x5D8C0 },
  { 0x5DCBE, 0, {}, 4, .own_from = 0x5DCBE, .own_to = 0x5DCC2, .back = { 0x5D8B9, 0x5DCC2 }, .name = "level number",
    .jml_to = 0x5DCC2 },
  // The Retry System's checkpoints (the development notes 2026-12-07): its table of each
  // translevel's checkpoint ($7FB40C) is set up where the title screen loads the intro level
  // (LDA #$EB : LDY #$00), a midway tile touched records the checkpoint ($00F2E8, $00F2D8 in
  // its 2.x), and LoadLevel's places below decide where a restart begins (a sublevel exit to
  // the checkpoint's level, at its midway entrance where the checkpoint is a midway).
  { 0x96CB, 4, { 0xA9, 0xEB, 0xA0, 0x00 }, .back = { 0x96CF }, .name = "intro level load (retry init)", .need_jml = 1 },
  // Game mode 11 (a level loads), not a sublevel: LDA $141D : BEQ : JSL $04DC09 (the
  // overworld's layer 1 and events). nsmw1's level-name card ("Grass World 1-0 / Peach's
  // Castle"): while its timer runs, its own screen each frame (letters, the OAM DMA at
  // $008449 through the RTL at $0084CF, screen on), then JML $0093F7, the routine's end
  // (NMI on, RTS): mode 11 again next frame; then the game's test and load, back at $0096E9.
  { 0x96E0, 8, { 0xAD, 0x1D, 0x14, 0xF0, 0x04, 0x22, 0x09, 0xDC }, .back = { 0x96E9, 0x93F7 },
    .name = "level load (level-name card)", .need_jml = 1 },
  // A midway tile touched: LDA $13CD : BEQ : JSR $CA2B (midway flag), the power-up, the sound.
  // (dram's: JSL $90856A : RTS at $00F2E8, its save code.)
  { 0xF2D8, 0, {}, 0, 0xF2ED, 0, .back = { 0xF2ED, 0xF2EC }, .name = "midway tile (retry checkpoint)", .jml_to = 0xF2ED,
    .rts_end = true },
  // A pit: JSL $00F60A (the death; the Retry System's keeps the music for its restart).
  { 0xF5B2, 0, {}, 0, 0xF5B6, 0, .back = { 0xF5B6 }, .name = "pit death call", .jml_to = 0xF5B3 },
  // The level's header (LoadLevelHeader, X = the level mode): LDA $058417,x : STA $5B (its
  // layout flags). The Retry System keeps bit 7 (layer 2 interaction) in $7FB40B and leaves it
  // out of A: its $0091A6 code sets it again after the level's first player frame.
  { 0x58520, 4, { 0xBF, 0x17, 0x84, 0x05 }, 6, .back = { 0x58524 }, .name = "level header (layout flags)",
    .need_jml = 1 },
  // Level load, the sprites: LDA $1B93 : BNE (no Yoshi carried into a bonus game; the Retry
  // System: none into a restart either).
  { 0x2A768, 5, { 0xAD, 0x9B, 0x1B, 0xD0, 0x04 }, .back = { 0x2A76D, 0x2A771 }, .name = "Yoshi carried in", .need_jml = 1 },
  // Paused, SELECT: LDY $13BF : LDA $1EA2,y : BPL (only a beaten level can be left).
  { 0xA261, 8, { 0xAC, 0xBF, 0x13, 0xB9, 0xA2, 0x1E, 0x10, 0x20 }, .back = { 0xA269, 0xA289 }, .name = "pause exit",
    .need_jml = 1 },
  // LoadLevel, a screen exit: LDA $19B8,x : STA $17BB (X = the screen; the Retry System
  // keeps it in 0-$1F: Uber_SiteX), then LDA $1B93 : BEQ (secondary exit or not).
  { 0x5D7BD, 6, { 0xBD, 0xB8, 0x19, 0x8D, 0xBB, 0x17 }, 6, .back = { 0x5D7C3 }, .name = "level load (screen exit)",
    .need_jml = 1 },
  { 0x5D7D4, 5, { 0xAD, 0x93, 0x1B, 0xF0, 0x62 }, 6, .back = { 0x5D7D9, 0x5D83B }, .name = "level load (secondary exit)",
    .need_jml = 1 },
  // LoadLevel from the overworld: LDA $0109 : BNE (the intro). The Retry System: a level with
  // a checkpoint is entered at the checkpoint's level ($05D8B7, $0E/$0F) or through a screen
  // exit to it ($05D7B3, $19B8).
  { 0x5D842, 5, { 0xAD, 0x09, 0x01, 0xD0, 0x5B }, 6, .back = { 0x5D847, 0x5D8A2, 0x5D8B7, 0x5D7B3 },
    .name = "level load (from the overworld)", .need_jml = 1 },
  // LoadLevel, the level number known: LDA #$0000 : SEP #$20 (old Lunar Magic JSLs there).
  { 0x5D8E6, 5, { 0xA9, 0x00, 0x00, 0xE2, 0x20 }, 7, .back = { 0x5D8EB }, .name = "level load (level)", .need_jml = 2 },
  // LoadLevel, the main entrance's X screen (X = the header's entrance, A = the X's low byte
  // just stored to $94): LDA $05D758,x : STA $95 (the Retry System: Mario's previous position
  // $D1-$D4 = the entrance's in a restart; megamario, jump, gpw2, nsmw2: STA $D1 with that A).
  { 0x5D971, 4, { 0xBF, 0x58, 0xD7, 0x05 }, 18, .back = { 0x5D975 }, .name = "level load (entrance X)", .need_jml = 1 },
  // LoadLevel from the overworld, X = the translevel: LDA $1EA2,x : AND #$40 : BEQ (the
  // midway entrance or the main one), then STA $13CF : LDA $02 (the midway's).
  { 0x5D9D7, 7, { 0xBD, 0xA2, 0x1E, 0x29, 0x40, 0xF0, 0x0E }, 6, .back = { 0x5D9DE, 0x5D9EC }, .name = "level load (midway)",
    .need_jml = 1 },
  { 0x5D9DE, 5, { 0x8D, 0xCF, 0x13, 0xA5, 0x02 }, 6, .back = { 0x5D9E3, 0x5D9EC }, .name = "level load (midway entrance)",
    .need_jml = 1 },
  // LoadLevel, the entrance's screen in $01: REP #$10 : LDA $01 (the Retry System: a restart
  // at a midway entrance goes there through a screen exit).
  { 0x5D9EC, 4, { 0xC2, 0x10, 0xA5, 0x01 }, 9, .back = { 0x5D9F0 }, .name = "level load (entrance screen)",
    .need_jml = 1 },
  // LoadLevel, A = the screen: STA $95 : JMP $DA17, or (vertical) STA $97 : STA $1D (the Retry
  // System: $D2/$D4 in a restart).
  { 0x5D9FC, 5, { 0x85, 0x95, 0x4C, 0x17, 0xDA }, 10, .back = { 0x5DA17 }, .name = "level load (X screen)", .need_jml = 1 },
  { 0x5DA03, 4, { 0x85, 0x97, 0x85, 0x1D }, 10, .back = { 0x5DA07 }, .name = "level load (Y screen)", .need_jml = 1 },
  // LoadLevel, A = the translevel: CMP #$52 : BCC (the no-Yoshi intro's tileset test; the
  // Retry System 2.x: $D1/$D3 = Mario's position, the test always made: $05DA24).
  { 0x5DA1C, 4, { 0xC9, 0x52, 0x90, 0x04 }, 6, .back = { 0x5DA24, 0x5DA20 }, .name = "level load (intro test)", .need_jml = 1 },
  // LoadLevel, the no-Yoshi intro (X = its entrance): LDA $05D78A,x (the Retry System clears
  // $1B93 there).
  { 0x5DAA3, 4, { 0xBF, 0x8A, 0xD7, 0x05 }, 6, .back = { 0x5DAA7 }, .name = "level load (intro)", .need_jml = 1 },
  // The overworld, a level left beaten with its midway reached: STA $1EA2,x : INC $13D9
  // (16-bit, X = the translevel). The Retry System resets the level's checkpoint ($7FB40C
  // table) there, multiple midway points patches their own ($7FB800: smwcp1, drmario, srp2;
  // jump's $7FB1A0; smwcp2 the save buffer's flags); all store and INC, then JML $048F7A.
  { 0x48F74, 6, { 0x9D, 0xA2, 0x1E, 0xEE, 0xD9, 0x13 }, 11, .back = { 0x48F7A },
    .name = "level beaten (checkpoint reset)", .need_jml = 1 },
  // Level load, a standard object: SEP #$30 : LDA $1931 : JSL $0086FA (the tileset's objects).
  // A custom object 0x2D with 2 more bytes at [$65]: the Retry System's multiple midway object
  // (the checkpoint a midway tile there sets; dram, dram2, 2kaizo2learn, akogare, gpw2, omh,
  // magdragons, uncharted) or ObjecTool's (jump, jumphalf); all JML $0DA53C (an RTS) after it.
  // Run for object 0x2D only (Uber_LevelObject; the others JML back to $0DA41A).
  { 0xDA415, 6, { 0xE2, 0x30, 0xAD, 0x31, 0x19, 0x22 }, 12, .back = { 0xDA414 }, .name = "custom object 0x2D",
    .need_jml = 1 },
  // Mario hurt, after the wall-walk part: LDA $19 : BEQ (death) ... the cape's spin ... LDY #$04
  // : STY $1DF9 : JSL $028008 : LDA #$01 : STA $71 : STZ $19 : LDA #$2F : BRA $F61D (small).
  // Better Powerdown (nsmw2, smwcp2, nsmb: JSL at $00F5F3, then RTL: fire / cape Mario to big
  // Mario), health systems (avventure, drmario, dram2, jump: JML at $00F5D5) and hex edits (no
  // reserve item drop: quickie, babykaizo, storks, mimdr, 7statues...). Changed: its CRC-32.
  // Ends where it leaves for the routine's end (Uber_Hurt) or at an RTL at the routine's stack.
  { 0xF5D5, 0, {}, 13, 0xF606, 0xC512369B, .back = { 0xF61D, 0xF606, 0xF622, 0xF5F7 }, .name = "hurt (power-down)",
    .rts_end = 2 },
  // Individual Dragon Coin Save (JackTheSpades / LX5: jump, dram2, jumphalf, spesh2): each
  // coin's key in tables of 4 per translevel. The title screen's load: LDX #$07 : LDA #$FF
  // (its tables set up; mimdr clears its own RAM there; nsmw1's Custom Powerups its $7E2000-
  // $7E7BFF, the GFX32 buffer only the game's player upload reads, which its own replaces).
  { 0x96B4, 4, { 0xA2, 0x07, 0xA9, 0xFF }, .back = { 0x96B8 }, .name = "title load (RAM init)", .need_jml = 1 },
  // LoadLevel: LDA $141A : BNE $D7B3 : JMP $D83E (a sublevel or from the overworld; dram2,
  // spesh2: the level's coin keys copied for the level).
  { 0x5D7AB, 8, { 0xAD, 0x1A, 0x14, 0xD0, 0x03, 0x4C, 0x3E, 0xD8 }, 6, .back = { 0x5D7B3, 0x5D83E },
    .name = "level load (dragon coins)", .need_jml = 1 },
  // The dragon coin object: LDA $1F2F,y : AND $0DA8A6,x (all five collected?): the hack
  // tests the coin's own key; drawn ($0DB322, no item memory test; $0DB2E0 with it) or not
  // (the RTS at $0DB335 or $0DB2C9; jump draws its outline tile itself first).
  { 0xDB2D7, 7, { 0xB9, 0x2F, 0x1F, 0x3F, 0xA6, 0xA8, 0x0D }, 14, .back = { 0xDB322, 0xDB335, 0xDB2E0, 0xDB2C9 },
    .name = "dragon coin object", .need_jml = 1 },
  // A dragon coin touched (Y = the block, $2D/$2E): CPY #$2D ... the coin's sound, score and
  // tile, to the RTS at $00F376 (a JML/JSL into the hack: its key saved, dram2, spesh2,
  // jumphalf at $00F35D, jump at $00F351/$00F358; or hex edits: smwcp1, msq don't save the
  // five coins (NOPs at $00F354), kindergarten counts them in $0DDB, ysq's fifth coin's score).
  { 0xF332, 0, {}, 15, 0xF377, 0x56ACE3F5, .back = { 0xF376 }, .name = "dragon coin touched", .jml_to = 0xF377,
    .rts_end = 1 },
  // The midway flag: LDA #$01 : STA $13CE : RTS (dram2, jumphalf: the level's coin keys kept
  // from there; the midway tile's way runs it inside the $00F2D8 site already).
  { 0xCA2B, 5, { 0xA9, 0x01, 0x8D, 0xCE, 0x13 }, .back = { 0xCA30 }, .name = "midway flag (dragon coins)", .need_jml = 1,
    .rts_end = 1 },
  // The game starts (a file loaded or new; also after CONTINUE): STZ $0DD5 : STZ $0DB3. SRAM
  // Expand (avsmw, 7statues, drmario, srp2) and older table patches (ysq, jump) load the
  // file's own data from the hack's SRAM there (lives, coins, power-up, their RAM tables).
  { 0x9E5C, 6, { 0x9C, 0xD5, 0x0D, 0x9C, 0xB3, 0x0D }, .back = { 0x9E62 }, .name = "game start (file's own data)",
    .need_jml = 1, .own_sram = true },
  // The game starts, before that: STA $0DBE (A = the lives) : STZ $0DBF : STZ $0DC1 : STZ $19 ...
  // the player data cleared ($0DB6-$0DC3, $0F34-$0F39, $0F48), to $009E5C. Health patches JML
  // there (drmario, avventure: their health cleared, big Mario, avventure's energy kept by a NOP
  // over STZ $0F48), others NOP stores (smwcp1: the score kept, xalabaias) or JSL (ysq: big
  // Mario). Changed: its CRC-32.
  { 0x9E2C, 0, {}, 16, 0x9E5C, 0xC517E756, .back = { 0x9E5C }, .name = "game start (player data)" },
  // VWF Dialogues (RPG Hacker), the old version in ysq and srp2 (its state in SRAM $702000,
  // layer 3's backup at $730000; its message box call at $00A1DF and NMI parts at $0081F2 and
  // in $008275 run already): game mode 14's LDA $1C : PHA : LDA $1D : PHA, its main part
  // (the box, the glyphs drawn with the CPU, the game frozen, A for the next page), which
  // pushes them itself and goes on at $00A2AF.
  { 0xA2A9, 6, { 0xA5, 0x1C, 0x48, 0xA5, 0x1D, 0x48 }, .back = { 0xA2AF }, .name = "level (VWF dialogue)",
    .need_jml = 1, .pushed = 2 },
  // Power-on: LDA #$03 : STA $2101 (VWF: its state cleared, the defaults set).
  { 0x8064, 5, { 0xA9, 0x03, 0x8D, 0x01, 0x21 }, .back = { 0x8069 }, .name = "power-on (VWF init)", .need_jml = 1 },
  // The pointer table call ($0086DF, after ASL : TAY : PLA...): STY $00 : REP #$30. VWF runs its
  // init there in game mode 3 (the title's load); the C reaches it once a frame, before the
  // game mode's routine (A = the game mode).
  { 0x86E2, 4, { 0x84, 0x00, 0xC2, 0x30 }, 16, .back = { 0x86E6 }, .name = "pointer table (VWF init)", .need_jml = 1 },
  // The file select, a file picked: LDY #$12 : INC $0100 (to the player select). "Skip player
  // select" patches JSL there (smwcp1, drmario, srp1, srp2): INC $0100 again, then the player
  // select's 1-player path with a faked stack (PEA $8074, $9E64, $9E12 : JML $00A195), which
  // ends at the main loop's end; their RTL path (not at the player select) to $009D28.
  { 0x9D24, 5, { 0xA0, 0x12, 0xEE, 0x00, 0x01 }, .back = { 0x9D28, 0x9D29, 0x8075 }, .name = "file picked",
    .need_jml = 1 },
  // The midway bar object: LDA $001EA2,x : AND #$40 : BNE (not drawn when the level's
  // midway was reached: $0DA6B0; drawn: $0DA69E).
  { 0xDA691, 4, { 0xBF, 0xA2, 0x1E, 0x00 }, 8, .back = { 0xDA695, 0xDA69E, 0xDA6B0 }, .name = "midway bar object",
    .need_jml = 1 },
  // Mario's death, back to the overworld or TIME UP: LDY #$0B : LDA $0F31 (then the game's ORA
  // $0F32 : ORA $0F33 : BNE: back to the overworld). A "TIME UP only when the time ran out"
  // patch JSLs there (jump, jumphalf, nsmw1, nsmw2, avsmw, babykaizo, storks, kindergarten,
  // 2kaizo2learn: LDY #$0B : LDA $0F31 : LDX $0F30 : BMI + : INC A : + RTL, so a level
  // without a timer goes back to the overworld). A as it leaves it: Uber_TimeUpHundreds.
  // (Lunar Magic's own timer tweak, JML at $00D0E8, is the C game's kLmFeature_TimerTweaks.)
  { 0xD0E6, 5, { 0xA0, 0x0B, 0xAD, 0x31, 0x0F }, .back = { 0xD0EA, 0xD0EB }, .name = "death (TIME UP test)",
    .need_jml = 1 },
  // The classic / upside-down Piranha Plant's draw (sprites $1A/$2A, after LDY $15EA,x: Y = its
  // OAM index): LDA $030B,y : AND #$F1 : ORA #$0B : STA $030B,y, the stem's tile in palette 5
  // (page 1) whatever $15F6 says. Hacks change it: a stem palette patch (`JSR $FFC0` into bank
  // $01's free space: archipelago, smwcp1, smwcp2, brutal, 2kaizo2learn: palette 5 page 0, and
  // for sprite $1A the other tile, `$0307,y`; a JSL/JML: jump, jumphalf, mimdr, storks, nsmw2,
  // magdragons) or a hex edit (ysq: `ORA #$0A`). Changed: its CRC-32.
  { 0x18E8D, 0, {}, 17, 0x18E97, 0x4B760936, .back = { 0x18E97 }, .name = "Piranha Plant stem palette" },
  // The level's PPU setup (GameMode12_PrepareLevel): STZ $143A : JSR $8A79 (BGnSC, BG12NBA,
  // windows, colour math); Lunar Magic JMLs to its own version (its tilemap layout), whose
  // writes a hack can replace by its code: SMWCP1's JML at $1FA430 into its per-level
  // BG1SC/BG2SC table (layers 1 and 2 swapped: a 256-colour layer 2 as BG1 in mode 3).
  { 0xA5A2, 6, { 0x9C, 0x3A, 0x14, 0x20, 0x79, 0x8A }, .back = { 0xA5A8 }, .name = "level load (PPU settings)",
    .jml_scan = 0x20 },
  // NMI: LDA $21 : STA $2110 (layer 2's Y scroll, high byte; the C writes the low byte first,
  // as the game's code before it). SMWCP1's JSL $22F002 writes the layers' scroll swapped
  // where its per-level table says so.
  { 0x8270, 5, { 0xA5, 0x21, 0x8D, 0x10, 0x21 }, .back = { 0x8275 }, .name = "NMI layer 2 Y scroll", .need_jml = 1 },
  // Power-on, after the CPU and PPU setup: LDA #$01FF : TCS, then the OAM clear routine built
  // at $7F8000 (128 LDA #$F0 : STA $02xx/$03xx), up to $00804E (STA $7F8182, its RTL). A hack's
  // own code there (a JML to an emulator check: jump, xalabaias, nsmw2; magdragons' warning
  // screen that waits for START; jumphalf's own routine at $7F8000; JSLs that clear its RAM:
  // testsmc, smwcp1) runs at power-on: Uber_PowerOn.
  { 0x8023, 0, {}, .crc_to = 0x804E, .crc = 0xE9E12B66, .back = { 0x804E }, .name = "power-on code" },
};
enum { kUberSiteCount = sizeof(kUberSites) / sizeof(kUberSites[0]) };

// Hooks and routines share the state below: slot h for hook h, kUber_Count + r for routine r,
// then the call sites, then the hack's own save code (save, file load, erase), then the
// custom sprites' places (Uber_Exec).
enum {
  kUberSlotSave = kUber_Count + kUberR_Count + kUberSiteCount,
  kUberSlotLoad, kUberSlotErase,
  kUberSlotBlock,  // custom blocks (smw_custom_blocks.c)
  kUberSlotMode,  // a game mode's routine the hack changed (Uber_GameModeRoutine)
  kUberSlotOamClear,  // the hack's own OAM clear routine at $7F8000 (Uber_OamClear)
  kUberSlotCs,
  kUberSlots = kUberSlotCs + kUberCs_Count + kHackSiteMax  // then the hack sites (smw_hack_sites.c)
};

// The game's game mode routines (the pointer table at $009329, bank $00). A hack's own: its
// pointer there, or a JML/JSL into its code at the routine's start (fades with HDMA windows or
// other steps: smwcp1, ysq, mimdr, nsmw1, smwcp2; the death message: smwcp1, nsmw1, 7statues; the
// level's mode, code before it: avsmw, smwcp2, spanish).
static const uint16 kGameModeRoutines[42] = {
  0x9391, 0x940F, 0x9F6F, 0x96AE, 0x9A8B, 0x9F6F, 0x941B, 0x9C64, 0x9CD1, 0x9B1A, 0x9DFA, 0x9F6F, 0xA087, 0x9F6F,
  0xA1BE, 0x9F37, 0x968E, 0x96D5, 0xA59C, 0x9F37, 0xA1DA, 0x9F6F, 0x9750, 0x9759, 0x9F6F, 0x9468, 0x9F6F, 0x94FD,
  0x9F6F, 0x9583, 0x9F6F, 0x95AB, 0x9F6F, 0x95BC, 0x9F6F, 0x95C1, 0x9F6F, 0x962C, 0x9F6F, 0x963D, 0x9F7C, 0x968D,
};
static uint64 g_uber_mode_on;  // bit m: game mode m's routine is the hack's

// The game's save routine ($009BC9-$009C12, RTL): a hack with its own save code patched it
// (SRAM Plus rewrote it: akogare, babykaizo, smwcp2; the Retry System's JML at $009BCB:
// dram, 2kaizo2learn; others JML/JSL at $009BC9/$009BCC). CRC-32 of the unmodified game's.
enum { kSaveFrom = 0x9BC9, kSaveTo = 0x9C13, kSaveCrc = 0x315310DD };

static const UberHookInfo kUberHooks[kUber_Count] = {
  [kUber_GlobalInit] = { 0x804E, 1, 1, 0x6B, kStepsInit, "global init", { 0x8052 } },
  [kUber_GlobalMain] = { 0x806B, 1, 1, 0, kStepsFrame, "global main", { 0x806F } },
  [kUber_Nmi] = { 0x8176, 1, 1, 0, kStepsFrame, "NMI", { 0x817C } },
  [kUber_GameMode] = { 0x9322, 1, 1, 0, kStepsFrame, "game mode", { 0 } },
  [kUber_LevelMain] = { 0xA242, 1, 1, 0, kStepsFrame, "level main", { 0xA25B, 0xA28A } },
  [kUber_LevelInit] = { 0xA5EE, 0, 0, 0xFFFF, kStepsInit, "level init", { 0xA5F3 } },
  [kUber_OwMain] = { 0xA1C3, 1, 1, 0, kStepsFrame, "overworld main", { 0xA1C7, 0x8494 } },
  [kUber_OwInit] = { 0xA18F, 1, 0, 0xFF, kStepsInit, "overworld init", { 0x93F4 } },
  [kUber_StatusBar] = { 0x8E1A, 1, 1, 0, kStepsFrame, "status bar", { 0x8E1F } },
  [kUber_LevelLoad] = { 0x5808C, 1, 0, 0, kStepsInit, "level load", { 0x58091 } },
  [kUber_LevelEnd] = { 0xA2EE, 1, 1, 0, kStepsFrame, "level end", { 0x8494 } },
};

// The game's routines UberASM's wrappers call for the instruction they replaced: run as C.
// Their register results the hack's code may rely on: x8 = 1 (SEP #$10 at the end), a >= 0.
typedef struct UberTrap {
  uint32 addr;
  void (*func)(void);
  bool rtl;  // returns with RTL (else RTS)
  int8 x8;
  int16 a;
  uint32 orig;  // nonzero: the routine's first 4 bytes (big-endian) in the game; a hack that
                // changed them runs its own version (emulated), not the C game's
  uint32 only;  // nonzero: only in the runs of that site (kUberSites), or kTrapModes: of game
                // mode routines (elsewhere the game's code there runs emulated, as before)
} UberTrap;
enum { kTrapModes = 1 };

void ResetSpritesFunc(int wh);  // smw_00.c: what the game's routine at $7F8000 does
static void ResetSprites(void) { ResetSpritesFunc(0); }

static const UberTrap kUberTraps[] = {
  { 0x00919B, &GameMode12_PrepareLevel_00919B, false, 0, -1 },  // level init's JSR $919B
  { 0x0092A0, &SetupHDMAWindowingEffects_0092A0, false, 1, 0x80 },  // overworld init's JSR $92A0
  { 0x0583AC, &BeginLoadingLevelData, false, 0, -1 },  // level load's JSR $83AC (lm.c's)
  { 0x7F8000, &ResetSprites, true, 0, 0xF0 },  // the OAM clear routine the game builds in RAM
  { 0x048241, &GameMode0E_ShowOverworld_Bank04, true, 0, -1 },  // UberASM 2's overworld main
  { 0x028AB1, &GameMode14_InLevel_Bank02, true, 0, -1 },  // nsmw2's HUD at $00A2E6 calls it first
  { 0x05809E, &InitializeLevelLayer1And2Tilemaps, true, 0, -1 },  // nsmw2's HUD setup at $00A5AB
  { 0x01808C, &ProcessNormalSprites, true, 0, -1 },  // 7statues/brutal's level code at $00A2E2 calls it last
  { 0x05B10C, &DisplayMessage, true, 0, -1 },  // the Retry System's message box code, for the game's messages
  // The players' graphics (GFX32/33) into RAM: 7statues' level load ($00A5D5) runs it every
  // time (300,000+ instructions emulated; as C, from the converted data).
  { 0x00B888, &GraphicsDecompressionRoutines_DecompressGFX32And33, false, 0, -1 },
  // What a hack's Nintendo Presents routine ($009391, kUberR_Presents) and its palette code
  // ($0093D7) call: the layer 3 tilemap clear, the PPU setup, layer 3's graphics (Lunar
  // Magic's decompression: thousands of instructions emulated), the palettes.
  { 0x0085FA, &ClearLayer3Tilemap, false, 0, -1 },
  { 0x008A79, &SetStandardPPUSettings, false, 0, -1 },
  { 0x00A993, &UploadGraphicsFiles_Layer3, false, 0, -1 },
  { 0x00ABED, &BufferPalettesRoutines_Levels, false, 0, -1 },
  { 0x00922F, &UpdateEntirePalette, false, 0, -1 },
  // The reserve item's drop (the hurt routine at $00F5D5: Better Powerdown's code calls it;
  // the C's places it in the wide view's middle). nsmw1, mimdr, 7statues patched it.
  { 0x028008, &DropReservedItem, true, 0, -1, 0xDAADC20D },
  { 0x01EA70, &PlayerGFXRt_01EA70, true, 0, -1, 0xAEE218F0 },  // the player draw's JSL (Yoshi's)
  // The player draw, from a hack's code at its call ($00A2D8, ysq): the C game's (it runs the
  // hack's version where the hack patched it, Uber_PlayerGfx).
  { 0x00E2BD, &PlayerDraw, true, 0, -1, 0, 0xA2D8 },
  // The player select's 1-player path, which "skip player select" patches run from the file
  // select ($009D24) with a faked stack: the file into RAM (JML'd, PEA'd returns), the overworld's
  // layer 2 and events, then the new game's settings (reached after $009E13's JSL: its RTS pulls
  // the patch's next PEA'd address).
  { 0x00A195, &LoadSaveBufferData, false, 1, -1, 0, 0x9D24 },
  { 0x04DAAD, &LoadOverworldLayer2AndEventsTilemaps, true, 0, -1, 0, 0x9D24 },
  { 0x009E17, &GameMode0A_PlayerSelect_Entry2, false, 0, -1, 0, 0x9D24 },
  // Game mode 11's site $0096E0 (above): the overworld's layer 1 and events, as the C game's.
  { 0x04DC09, &LoadOverworldLayer1AndEvents, true, 0, -1, 0, 0x96E0 },
  // What a hack's game mode routine calls or jumps to (JML with a PEA'd return through the RTL
  // at $0084CF, or as its tail): the death message's layer 3 clear (above) and letters, the
  // screen's load (the palette load site $0093D7 in it).
  { 0x00A82D, &BufferLoadingLetterTiles, false, 0, -1, 0, kTrapModes },
  { 0x0093CA, &GameMode00_LoadNintendoPresents_0093CA, false, 0, -1, 0, kTrapModes },
};
enum { kUberTrapCount = sizeof(kUberTraps) / sizeof(kUberTraps[0]) };

static uint32 g_uber_trap_low[8];  // bit n: a trap's address has low byte n (a quick check per instruction)
static uint32 g_uber_trap_off;     // bit t: kUberTraps[t] isn't the game's routine in this hack
static bool g_uber_hook_on[kUberSlots];
static uint32 g_uber_hook_target[kUber_Count];
static uint8 *g_uber_rom_copy;  // the ROM padded to a power of two (cart mirroring), or NULL
static bool g_uber_cart_set;    // g_snes->cart reads the ROM (set here, not by smw_amk.c)
static uint8 *g_uber_sram;      // the hack's SRAM when its header asks for more than 2 KB, or
static uint32 g_uber_sram_size; // it has its own save code (then at least 2 KB)
static bool g_uber_save_code;   // the hack patched the game's save routine: its save code runs
static bool g_uber_own_player_gfx;  // its player upload runs and it clears GFX32 at $0096B4
static bool g_uber_obj2d;       // object 0x2D is the hack's (5 bytes; the converter counts them)
static bool g_uber_no_player_select;  // its player select is a 1-player game at once (Uber_NoPlayerSelect)
uint8 *g_sprites_load_status = g_ram + 0x1938;  // (variables.h; SprLoadStatusInit)
uint32 g_spr_load_clear_at = 0x1938, g_spr_load_clear_n = 64;
static uint8 g_uber_own_low[2048];  // the hack's own SRAM $0000-$07FF (the C game's 2 KB
                                    // hold the C's save files): what its save code sees
static uint32 g_uber_called;    // bit i: kUberTraps[i] ran during the last Uber_Run
static bool g_uber_ran_game_mode;  // UberASM 2 called the game mode's routine (as C)
static uint32 g_uber_last_return;  // where the last Uber_Run's code jumped back to, or 0
static uint32 g_uber_site_return;  // where the last Uber_CallSite's code went on, or 0
static uint16 g_uber_last_a, g_uber_last_x, g_uber_last_y;  // A, X and Y as the last run's code left them
static bool g_uber_last_c, g_uber_last_z;  // and its carry and zero flags
static uint16 g_uber_site_a, g_uber_site_x;  // the same for the last Uber_CallSite
static uint16 g_uber_last_pushed, g_uber_site_pushed;  // the bytes left pushed (UberSite.pushed)
static uint8 g_uber_left[16], g_uber_nleft;  // the bytes a run left pushed (UberCall.left_from), in push order
static int g_uber_nested;          // Uber_Run inside a trap's C routine
static bool g_uber_paused[kUberSlots];  // turned off until the next level or overworld
static int g_uber_failures;
static uint32 g_uber_reported[kUberSlots][4];  // unexpected return addresses, reported once
// The hack's code uploads to the SPC700 (smwcp1's level 1DA init: $FF to $2141, the IPL
// handshake, a block for the game's sound driver) with the C sound player playing: there is
// no SPC700 to take it, so the IPL loader's answers come from here and the block is dropped
// (1 = in an upload, until the run ends).
static uint8 g_uber_apu;
static uint8 g_uber_ipl[2];  // what the IPL handshake reads back on ports 0 and 1

// The game frame's game mode part (SmwRunOneFrameOfGame_Internal: Uber_FrameBegin/End): a run
// there that waits for the NMI (not nested in a trap's C routine, not the save code) holds the
// frame (g_uber_hold: its registers and its stack, $0100-$01FF above S, which other runs and
// the NMI's may use meanwhile); a run that reaches the main loop's end ends the game mode part.
static jmp_buf *g_uber_frame_jmp;
enum { kFrameJmp_Hold = 1, kFrameJmp_Done = 2 };

// Counts (SMW_UBER_STATS=1 in the environment: printed at exit, PC tools).
static bool g_uber_stats;
static uint64 g_uber_steps[kUberSlots], g_uber_calls[kUberSlots];
static uint64 g_uber_frame_steps, g_uber_frame_max, g_uber_frames;
// Time and (Linux) x86 instructions in the emulated code (the traps' C routines not counted).
static int64 g_uber_ns, g_uber_ins;
static int g_uber_perf_fd = -1;

// The "no more sprite tile limits" patch (Uber_OamSlot, below): test switches and counts.
static bool g_oam_emulate, g_oam_check;
static uint64 g_oam_fast_calls, g_oam_fast_steps, g_oam_check_bad, g_oam_frame_start, g_oam_frame_max;
static int64 g_oam_fast_ns, g_oam_fast_ins;
static bool OamInit(const char *roff);
static uint8 g_oam_loop;     // the sprite loop's hooks (Uber_OamLoop): bit 0 $01808F, 1 $0180B2, 2 $0180BE
static uint64 g_oam_after_calls, g_oam_after_steps;  // $0180B2's decoded runs

typedef struct UberClock { int64 ns, ins; } UberClock;

static UberClock ClockNow(void) {
  UberClock c = { 0, 0 };
#if defined(__linux__) && !defined(__3DS__)
  uint64 v;
  if (g_uber_perf_fd >= 0 && read(g_uber_perf_fd, &v, sizeof(v)) == sizeof(v))
    c.ins = (int64)v;
#endif
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  c.ns = (int64)t.tv_sec * 1000000000 + t.tv_nsec;
  return c;
}

static void ClockAdd(UberClock t0, int sign) {
  UberClock t1 = ClockNow();
  g_uber_ns += sign * (t1.ns - t0.ns), g_uber_ins += sign * (t1.ins - t0.ins);
}

static void OpenPerfCounter(void) {
#if defined(__linux__) && !defined(__3DS__)
  struct perf_event_attr a;
  memset(&a, 0, sizeof(a));
  a.size = sizeof(a);
  a.type = PERF_TYPE_HARDWARE;
  a.config = PERF_COUNT_HW_INSTRUCTIONS;
  a.exclude_kernel = 1, a.exclude_hv = 1;
  g_uber_perf_fd = (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
#endif
}

#if defined(APU_PROFILE_HOOK) && defined(PPU_FAST_PROFILE)
// The 3DS's profiling build (PROFILE=1): the emulated code's time and instructions, for
// main_3ds.c's profile.txt (traps' C routines not counted).
#define UBER_PROFILE
uint32 g_uber_prof_ticks, g_uber_prof_steps;
uint32 g_uber_prof_oam_ticks, g_uber_prof_oam_steps;  // Uber_OamSlot's decoded routine (not above)
uint32 g_uber_prof_cs_ticks, g_uber_prof_cs_steps;    // the custom sprites' runs (Uber_Exec; in the above)
uint32 g_uber_prof_hs_ticks, g_uber_prof_hs_steps;    // the hack sites' runs (smw_hack_sites.c; in the above)
#endif

// Runs a trap's C routine (the game's own code); with SMW_UBER_STATS (and in the 3DS's
// profiling build) its time isn't the emulated code's.
static void RunTrapC(void (*func)(void)) {
  UberClock t0 = g_uber_stats ? ClockNow() : (UberClock){ 0, 0 };
#ifdef UBER_PROFILE
  uint32 p0 = ApuProf_Ticks();
#endif
  func();
#ifdef UBER_PROFILE
  g_uber_prof_ticks -= ApuProf_Ticks() - p0;
#endif
  if (g_uber_stats)
    ClockAdd(t0, -1);
}

static void RunGameModeC(uint8 mode) {
  UberClock t0 = g_uber_stats ? ClockNow() : (UberClock){ 0, 0 };
#ifdef UBER_PROFILE
  uint32 p0 = ApuProf_Ticks();
#endif
  SmwGameModeRoutine(mode);
#ifdef UBER_PROFILE
  g_uber_prof_ticks -= ApuProf_Ticks() - p0;
#endif
  if (g_uber_stats)
    ClockAdd(t0, -1);
}

static uint32 RomOffset(uint32 addr) {
  return ((addr >> 16) & 0x7f) << 15 | (addr & 0x7fff);
}

static uint8 RomByte(uint32 addr) {
  uint32 o = RomOffset(addr);
  return o < kRom_SIZE ? kRom[o] : 0;
}

static uint32 RomLong(uint32 addr) {
  return RomByte(addr) | RomByte(addr + 1) << 8 | RomByte(addr + 2) << 16;
}

// A byte of the game's code, but a JSL/JML's bank without the FastROM bit (Lunar Magic's
// FastROM option makes them $80+).
static uint8 CodeByte(uint32 addr) {
  uint8 op = RomByte(addr - 3), v = RomByte(addr);
  return op == 0x22 || op == 0x5C ? v & 0x7f : v;
}

static uint32 RomCrc32(uint32 from, uint32 to, uint32 skip) {
  uint32 crc = ~0u;
  for (uint32 a = from; a < to; a++) {
    if (skip && a - skip < 5)  // its JML and the NOP after it
      continue;
    crc ^= CodeByte(a);
    for (int i = 0; i < 8; i++)
      crc = crc >> 1 ^ (0xEDB88320 & -(crc & 1));
  }
  return ~crc;
}

// The Nintendo Presents routine and its tables ($009389-$0093F6; Lunar Magic's NMI-enable wait
// at $0093F7 isn't part of it), but the song request at $0093C0 when that is only another
// LDA #imm : STA $1DF9-$1DFC (AddmusicK and other music tools: AMK_STORE in the C).
enum { kPresentsCrc = 0xFD29A64E };
static bool PresentsChanged(void) {
  if (RomByte(0x9391) != 0x20)  // not the game's code there (sdw: an old hack's zeros, never run)
    return false;
  uint8 st = RomByte(0x93C3);
  bool song = RomByte(0x93C0) == 0xA9 && RomByte(0x93C2) == 0x8D && st >= 0xF9 && st <= 0xFC &&
              RomByte(0x93C4) == 0x1D;
  return !song || RomCrc32(0x9389, 0x93F7, 0x93C0) != kPresentsCrc;
}

uint8 Uber_RomByte(uint32 addr) {
  return RomByte(addr);
}

uint32 Uber_RomLong(uint32 addr) {
  return RomLong(addr) & 0x7fffff;
}

// The 65816's instruction lengths: bits 0-2 the bytes, one more with a 16-bit A (0x40) or a
// 16-bit X/Y (0x20) (tools/cpu-decode's kDcLen, BRK and COP with their signature byte).
static const uint8 kInsnLen[256] = {
  0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x01, 0x42, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x01, 0x03, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x03, 0x02, 0x04, 0x02, 0x02, 0x02, 0x02, 0x02, 0x01, 0x42, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x01, 0x03, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x01, 0x02, 0x02, 0x02, 0x03, 0x02, 0x02, 0x02, 0x01, 0x42, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x02, 0x02, 0x02, 0x02, 0x03, 0x02, 0x02, 0x02, 0x01, 0x03, 0x01, 0x01, 0x04, 0x03, 0x03, 0x04,
  0x01, 0x02, 0x03, 0x02, 0x02, 0x02, 0x02, 0x02, 0x01, 0x42, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x01, 0x03, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x02, 0x02, 0x03, 0x02, 0x02, 0x02, 0x02, 0x02, 0x01, 0x42, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x01, 0x03, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x22, 0x02, 0x22, 0x02, 0x02, 0x02, 0x02, 0x02, 0x01, 0x42, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x01, 0x03, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x22, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x01, 0x42, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x01, 0x03, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x22, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x01, 0x42, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
  0x02, 0x02, 0x02, 0x02, 0x03, 0x02, 0x02, 0x02, 0x01, 0x03, 0x01, 0x01, 0x03, 0x03, 0x03, 0x04,
};

// A JML/JSL into a hack's code (bank $0E-$7D, FastROM or not) at one of the instructions of
// from..to (exclusive), walked one instruction after the other from `from` (its A and X/Y sizes
// m16/x16; REP, SEP, PHP and PLP followed; the word or long pointers after a JSL to the game's
// ExecutePtr/ExecutePtrLong, $0086DF/$0086FA, skipped where they point further into the
// range). Only opcodes count: the game's own operand bytes can look like one (STA $4322 :
// LDA #$00C0 at $00A7F4 has 22 43 A9 C0, "JSL $C0A943"; INC $1422 : LDA $1422 at $00F343 has
// 22 14 AD 22).
bool Uber_HackCallIn(uint32 from, uint32 to, bool m16, bool x16) {
  uint8 pushed[8];
  int np = 0;
  for (uint32 a = from; a < to;) {
    uint8 op = RomByte(a), v = RomByte(a + 1), l = kInsnLen[op], bank = RomByte(a + 3) & 0x7f;
    if ((op == 0x22 || op == 0x5C) && bank >= 0x0E && bank < 0x7E)
      return true;
    uint32 next = a + (l & 7) + ((l & 0x40) && m16) + ((l & 0x20) && x16);
    if (op == 0xC2) {
      m16 |= (v & 0x20) != 0, x16 |= (v & 0x10) != 0;
    } else if (op == 0xE2) {
      m16 &= !(v & 0x20), x16 &= !(v & 0x10);
    } else if (op == 0x08) {
      if (np < 8)
        pushed[np++] = m16 | x16 << 1;
    } else if (op == 0x28) {
      if (np)
        np--, m16 = pushed[np] & 1, x16 = pushed[np] >> 1;
    } else if (op == 0x22 && ((RomLong(a + 1) & 0x7fffff) == 0x86DF || (RomLong(a + 1) & 0x7fffff) == 0x86FA)) {
      uint32 w = RomByte(a + 1) == 0xDF ? 2 : 3;
      for (;;) {
        uint32 t = w == 2 ? (from & 0xff0000) | RomByte(next) | RomByte(next + 1) << 8 : RomLong(next);
        if (next + w > to || (t & 0x7fffff) < next + w || (t & 0x7fffff) >= to)
          break;
        next += w;
      }
    }
    a = next;
  }
  return false;
}

const uint8 *Uber_SramPtr(uint32 addr) {
  Cart *cart = g_snes->cart;
  uint32 off = ((addr >> 16) & 0xf) << 15 | (addr & 0x7fff);
  if (g_uber_sram && g_uber_sram_size > cart->ramSize && (off & (g_uber_sram_size - 1)) >= cart->ramSize)
    return g_uber_sram + (off & (g_uber_sram_size - 1));
  return cart->ram && cart->ramSize ? cart->ram + (off & (cart->ramSize - 1)) : NULL;
}

bool Uber_Keep(uint32 addr, uint8 op) {
  return RomByte(addr) == op;
}

static const char *const kCsSlotNames[kUberCs_Count] = {
  "custom sprite", "custom entry load", "custom sprite load", "custom silver coin", "custom init tables",
  "custom clear tables", "custom generator", "custom shooter", "custom cluster", "custom extended",
  "custom level init",
};

static const char *SlotName(int h) {
  return h < kUber_Count ? kUberHooks[h].name : h < kUber_Count + kUberR_Count ? kUberRoutines[h - kUber_Count].name :
         h == kUberSlotSave ? "save" : h == kUberSlotLoad ? "file load" : h == kUberSlotErase ? "erase file" :
         h == kUberSlotBlock ? "custom block" :
         h == kUberSlotMode ? "game mode routine" :
         h == kUberSlotOamClear ? "OAM clear ($7F8000)" :
         h >= kUberSlotCs + kUberCs_Count ? Hack_SiteName(h - kUberSlotCs - kUberCs_Count) :
         h >= kUberSlotCs ? kCsSlotNames[h - kUberSlotCs] : kUberSites[h - kUber_Count - kUberR_Count].name;
}

static void PrintStats(void) {
  if (!g_uber_frames)
    return;
  uint64 total = 0;
  for (int h = 0; h < kUberSlots; h++)
    total += g_uber_steps[h];
  fprintf(stderr, "[uber] %llu frames, %llu instructions (%.0f per frame, max %llu in a frame), %.3f ms per frame"
          " (%.1f ns, %.0f x86 instructions per instruction)\n",
          (unsigned long long)g_uber_frames, (unsigned long long)total, (double)total / g_uber_frames,
          (unsigned long long)g_uber_frame_max, g_uber_ns / 1e6 / g_uber_frames, total ? (double)g_uber_ns / total : 0.0,
          total ? (double)g_uber_ins / total : 0.0);
  if (g_oam_fast_calls)
    fprintf(stderr, "[uber]   %-18s %8llu calls %10llu instructions decoded, run in C (%.0f per call, %.0f per"
            " frame, max %llu in a frame; %.1f ns, %.0f x86 instructions per instruction; not above)\n", "sprite OAM slot", (unsigned long long)g_oam_fast_calls,
            (unsigned long long)g_oam_fast_steps, (double)g_oam_fast_steps / g_oam_fast_calls,
            (double)g_oam_fast_steps / g_uber_frames, (unsigned long long)g_oam_frame_max,
            g_oam_fast_steps ? (double)g_oam_fast_ns / g_oam_fast_steps : 0.0,
            g_oam_fast_steps ? (double)g_oam_fast_ins / g_oam_fast_steps : 0.0);
  if (g_oam_after_calls)
    fprintf(stderr, "[uber]   %-18s %8llu calls %10llu instructions decoded, run in C (%.0f per call, %.0f per frame; not above)\n",
            "sprite loop $0180B2", (unsigned long long)g_oam_after_calls, (unsigned long long)g_oam_after_steps,
            (double)g_oam_after_steps / g_oam_after_calls, (double)g_oam_after_steps / g_uber_frames);
  if (g_oam_check)
    fprintf(stderr, "[uber]   OAM slot check: %llu of %llu calls differ\n", (unsigned long long)g_oam_check_bad,
            (unsigned long long)(g_oam_fast_calls + g_oam_after_calls));
#ifdef CPU_DECODE_CACHE
  uint32 dc_ins, dc_blocks, dc_max, dc_flushes, dc_bytes;
  cpu_dcStats(&dc_ins, &dc_blocks, &dc_max, &dc_flushes, &dc_bytes);
  fprintf(stderr, "[uber]   decode cache: at most %u instructions in %u blocks (room for %u, %u KB), emptied %u times%s\n",
          (unsigned)dc_ins, (unsigned)dc_blocks, (unsigned)dc_max, (unsigned)(dc_bytes >> 10), (unsigned)dc_flushes,
          g_cpu_dc_off ? " (off)" : "");
#endif
  for (int h = 0; h < kUberSlots; h++)
    if (g_uber_calls[h])
      fprintf(stderr, "[uber]   %-18s %8llu calls %10llu instructions (%.0f per call)\n", SlotName(h),
              (unsigned long long)g_uber_calls[h], (unsigned long long)g_uber_steps[h],
              (double)g_uber_steps[h] / g_uber_calls[h]);
}

static bool OffByEnv(const char *list, uint32 addr) {
  for (const char *p = list; p && *p;) {
    char *e;
    unsigned long v = strtoul(p, &e, 16);
    if (e == p)
      break;
    if (v == addr)
      return true;
    p = *e ? e + 1 : e;
  }
  return false;
}

#ifdef CPU_DECODE_CACHE
static uint8 UberDcFilter(uint32 addr);
#endif

void Uber_ReleaseRom(void) {
  g_uber_active = false;
  Uber_HoldCancel();  // (a held run of the old data)
  Cblk_Off();
  g_csp_on = false;
  g_hack_sites = false;
  if (g_uber_cart_set) {  // other data now (CHANGE ROM): the old ROM may be gone
    g_snes->cart->type = 0, g_snes->cart->rom = NULL, g_snes->cart->romSize = 0;
    g_uber_cart_set = false;
  }
  free(g_uber_rom_copy), g_uber_rom_copy = NULL;
  g_sprites_load_status = g_ram + 0x1938;
  g_spr_load_clear_at = 0x1938, g_spr_load_clear_n = 64;
}

// The 255-sprites-per-level patch: the loader's LDA $1938,x : BNE at $02A856 is a JML to
// LDA $7FAF00,x (a table in WRAM with room for 256), and so are the other places that write
// the table ($01AC9C, $02A8BB, ... ). The level load's clear at $02ABF2 then JMLs to
// LDX #$FF : LDA #$00 : STA table,x : (STA table-1,x : DEX : BNE): the table's 256 bytes, no
// longer $1938's 64.
static void SprLoadStatusInit(void) {
  uint32 t = RomLong(0x2A857);
  if (RomByte(0x2A856) != 0x5C || RomByte(t) != 0xBF || (RomByte(t + 3) & 0xFE) != 0x7E)
    return;
  uint32 at = (RomByte(t + 3) & 1) << 16 | RomByte(t + 2) << 8 | RomByte(t + 1);
  if (at < 0x2000 || at > 0x1FF00)
    return;
  g_sprites_load_status = g_ram + at;
  g_spr_load_clear_at = at, g_spr_load_clear_n = 256;
  uint32 c = RomLong(0x2ABF3);
  uint32 ct = RomByte(c + 5) | RomByte(c + 6) << 8 | (RomByte(c + 7) & 1) << 16;
  if (RomByte(0x2ABF2) == 0xA2 && RomByte(0x2ABF4) == 0x9E && RomByte(0x2ABF5) == 0x38 && RomByte(0x2ABF6) == 0x19)
    g_spr_load_clear_at = 0x1938, g_spr_load_clear_n = RomByte(0x2ABF3) + 1;  // (the game's clear kept)
  else if (RomByte(0x2ABF2) == 0x5C && RomByte(c) == 0xA2 && RomByte(c + 2) == 0xA9 && RomByte(c + 3) == 0x00 &&
      RomByte(c + 4) == 0x9F && (RomByte(c + 7) & 0xFE) == 0x7E && ct <= 0x1FF00)
    g_spr_load_clear_at = ct, g_spr_load_clear_n = RomByte(c + 1) + 1;
  printf("The hack's sprite load status table is at $%02X%04X (255 sprites per level).\n",
         0x7E + (at >> 16), (unsigned)(at & 0xFFFF));
}

void Uber_Init(void) {
  Uber_ReleaseRom();
#ifdef CPU_DECODE_CACHE
  cpu_dcSetFilter(&UberDcFilter);  // (and the old ROM's decoded code dropped)
#endif
  free(g_uber_sram), g_uber_sram = NULL;
  g_uber_sram_size = 0, g_uber_save_code = false, g_uber_obj2d = false, g_uber_own_player_gfx = false;
  g_uber_no_player_select = false;
  memset(g_uber_hook_on, 0, sizeof(g_uber_hook_on));
  memset(g_uber_reported, 0, sizeof(g_uber_reported));
  memset(g_uber_paused, 0, sizeof(g_uber_paused));
  g_uber_failures = 0;
  memset(g_uber_trap_low, 0, sizeof(g_uber_trap_low));
  g_uber_trap_off = 0;
  for (int t = 0; t < kUberTrapCount; t++) {
    const UberTrap *ut = &kUberTraps[t];
    if (ut->orig && kRom_SIZE >= 0x80000 && (uint32)(RomByte(ut->addr) << 24 | RomByte(ut->addr + 1) << 16 |
                                                     RomByte(ut->addr + 2) << 8 | RomByte(ut->addr + 3)) != ut->orig)
      g_uber_trap_off |= 1u << t;
    else
      g_uber_trap_low[(uint8)ut->addr >> 5] |= 1u << (ut->addr & 31);
  }
  // A LoROM hack (SA-1 hacks are refused before this) with the ROM in the data.
  if (kRom_SIZE < 0x80000 || kRom_SIZE > 0x800000 || RomByte(0xFFD5) == 0x23)
    return;
  // A custom object 0x2D ($0DA415: JML to SEP #$30 : LDA $5A : CMP #$2D : BEQ; the
  // converter's CalcLevelLen counts its 2 more bytes): its bytes are skipped even with the
  // hack's code off.
  uint32 obj2d = RomLong(0xDA416);
  g_uber_obj2d = RomByte(0xDA415) == 0x5C && (obj2d & 0x8000) && RomByte(obj2d) == 0xE2 &&
                 RomByte(obj2d + 1) == 0x30 && RomByte(obj2d + 2) == 0xA5 && RomByte(obj2d + 3) == 0x5A &&
                 RomByte(obj2d + 4) == 0xC9 && RomByte(obj2d + 5) == 0x2D && RomByte(obj2d + 6) == 0xF0;
  // A "no player select" patch (Uber_NoPlayerSelect): the game's bytes, done in C, so also
  // with the hack's code off.
  static const uint8 kNoSelectStart[5] = { 0xEE, 0x00, 0x01, 0x80, 0x0C };  // INC $0100 : BRA $9E0B
  static const uint8 kOnePlayerPath[8] = { 0xA2, 0x00, 0x8E, 0xB2, 0x0D, 0x20, 0x95, 0xA1 };  // LDX #$00 : STX $0DB2 : JSR $A195
  bool no_select = RomByte(0x9E13) == 0x22 && RomByte(0x9E14) == 0xAD && RomByte(0x9E15) == 0xDA &&
                   (RomByte(0x9E16) & 0x7F) == 0x04;  // JSL $04DAAD (or its FastROM mirror)
  for (int i = 0; i < 5; i++)
    no_select &= RomByte(0x9DFA + i) == kNoSelectStart[i];
  for (int i = 0; i < 8; i++)
    no_select &= RomByte(0x9E0B + i) == kOnePlayerPath[i];
  g_uber_no_player_select = no_select;
  SprLoadStatusInit();  // (where the hack's sprite load status table is: also with its code off)
  const char *off = getenv("SMW_UBERASM_OFF");  // PC tools: the same build without it
  if (g_uber_off || (off && *off == '1'))
    return;
  // UberASM: JMLs at its level, level init or game mode places (the survey's marker;
  // the unmodified game has no JML at any of the places).
  bool uberasm = RomByte(0xA242) == 0x5C || RomByte(0xA5EE) == 0x5C || RomByte(0x9322) == 0x5C;
  int n = 0, nr = 0;
  for (int h = 0; uberasm && h < kUber_Count; h++) {
    uint32 site = kUberHooks[h].site;
    if (RomByte(site) == 0x5C) {
      g_uber_hook_on[h] = true;
      g_uber_hook_target[h] = RomLong(site + 1);
      n++;
    }
  }
  // The routines a hack patched: a JML/JSL into its code (bank $0E-$7D, FastROM or not).
  // SMW_HACK_ROUTINES_OFF (PC tools): 1 = UberASM's hooks only, or a list of the routines'
  // and sites' addresses (hex) to leave to the C game.
  const char *roff = getenv("SMW_HACK_ROUTINES_OFF");
  for (int r = 0; r < kUberR_Count && !(roff && *roff == '1'); r++) {
    const UberRoutineInfo *ri = &kUberRoutines[r];
    if (OffByEnv(roff, ri->addr))
      continue;
    for (int i = 0; i < 2 && ri->to[i]; i++) {
      for (uint32 a = ri->from[i]; a < ri->to[i]; a++) {
        if (ri->insn && !(i == 0 && a - ri->from[0] < 32 && (ri->insn >> (a - ri->from[0]) & 1)))
          continue;
        uint8 op = RomByte(a), bank = RomByte(a + 3) & 0x7f;
        if ((op == 0x5C || op == 0x22) && bank >= 0x0E && bank < 0x7E && !(a == ri->skip && g_uber_hook_on[kUber_StatusBar]) &&
            !(r == kUberR_PlayerDraw && a == 0xE31B))
          g_uber_hook_on[kUber_Count + r] = true;
      }
    }
    if (ri->crc && RomCrc32(ri->crc_from, ri->crc_to, ri->skip) != ri->crc)
      g_uber_hook_on[kUber_Count + r] = true;
    nr += g_uber_hook_on[kUber_Count + r];
  }
  {
    // The player's graphics: the Retry System's code at $00A300 comes back to the game's upload
    // at $00A304 (the $00A300 site); the draw only with the upload where it changed the
    // pointers the upload reads ($00F636-$00F69E). Custom Powerups (nsmw1) runs all three of
    // its parts: the draw and upload (its ExGFX from the ROM) and its RAM clear at $0096B4
    // ($7E2000-$7E7BFF: the decompressed GFX32 the game's upload would read, its RAM since).
    bool retry = false;
    for (uint32 t = RomLong(0xA301), a = t; RomByte(0xA300) == 0x5C && a < t + 512 && !retry; a++)
      retry = RomByte(a) == 0x5C && (RomLong(a + 1) & 0x7fffff) == 0xA304 && RomByte(0xA304) != 0x60;
    bool *up = &g_uber_hook_on[kUber_Count + kUberR_PlayerUpload], *dr = &g_uber_hook_on[kUber_Count + kUberR_PlayerDraw];
    if (*up && retry)
      nr--, *up = false;
    if (*dr && !*up && RomCrc32(0xF636, 0xF69F, 0) != 0xCA40816A)
      nr--, *dr = false;
  }
  for (int i = 0; i < kUberSiteCount && !(roff && *roff == '1'); i++) {
    const UberSite *us = &kUberSites[i];
    if (OffByEnv(roff, us->site))
      continue;
    bool changed = us->crc && RomCrc32(us->site, us->crc_to, 0) != us->crc && RomByte(us->site) != 0x00;
    for (int j = 0; j < us->len; j++)
      changed |= CodeByte(us->site + j) != us->orig[j];
    if (us->need_jml == 2)
      changed &= RomByte(us->site) == 0x5C;
    else if (us->need_jml)
      changed &= RomByte(us->site) == 0x5C || RomByte(us->site) == 0x22 || RomByte(us->site + 3) == 0x5C ||
                 RomByte(us->site + 3) == 0x22;
    if (us->jml_to)
      changed |= Uber_HackCallIn(us->site, us->jml_to, false, false);
    if (us->jml_scan) {
      bool other = false;
      uint32 t = RomLong(us->site + 1);
      for (uint32 a = t; RomByte(us->site) == 0x5C && a < t + us->jml_scan && !other; a++) {
        uint8 op = RomByte(a), bank = RomByte(a + 3) & 0x7f;
        other = (op == 0x5C || op == 0x22) && bank >= 0x0E && bank < 0x7E && bank != (t >> 16 & 0x7f);
      }
      changed &= other;
    }
    if (us->back_jml) {
      bool back = false;
      for (uint32 t = RomLong(us->site + 1), a = t; RomByte(us->site) == 0x5C && a < t + 512 && !back; a++)
        back = RomByte(a) == 0x5C && (RomLong(a + 1) & 0x7fffff) == us->back_jml;
      uint8 op = RomByte(us->back_jml);  // and the game's routine goes on there, no RTS
      changed &= back && op != 0x60 && op != 0x6B;
    }
    if (changed) {
      g_uber_hook_on[kUber_Count + kUberR_Count + i] = true;
      nr++;
      printf("The hack changed the game's %s at $%06x: its code there runs.\n", us->name, (unsigned)us->site);
    }
  }
  for (int i = 0; i < kUberSiteCount; i++)
    if (kUberSites[i].site == 0x96B4)
      g_uber_own_player_gfx = g_uber_hook_on[kUber_Count + kUberR_PlayerUpload] && g_uber_hook_on[kUber_Count + kUberR_Count + i];
  // The hack's own save code: a JML/JSL into its code in the save routine, or other bytes.
  if (!(roff && *roff == '1') && Uber_HackCallIn(kSaveFrom, kSaveTo, false, false))
    g_uber_save_code = true;
  if (!(roff && *roff == '1') && !OffByEnv(roff, kSaveFrom) && RomCrc32(kSaveFrom, kSaveTo, 0) != kSaveCrc)
    g_uber_save_code = true;
  // Not code there (storks: BRK): the hack doesn't save that way; the C game's save stays.
  uint8 op0 = RomByte(kSaveFrom);
  if (OffByEnv(roff, kSaveFrom) || op0 == 0x00 || op0 == 0x02 || op0 == 0xDB)
    g_uber_save_code = false;
  // Game mode routines the hack changed: its pointer in the table at $009329 (to code in bank
  // $00), or a JML/JSL into its code at the routine's start.
  g_uber_mode_on = 0;
  for (int m = 0; m < 42 && !(roff && *roff == '1') && !OffByEnv(roff, 0x9329); m++) {
    uint16 r = RomByte(0x9329 + 2 * m) | RomByte(0x932A + 2 * m) << 8;
    uint8 op = RomByte(r), bank = RomByte(r + 3) & 0x7f;
    if ((r != kGameModeRoutines[m] && r >= 0x8000 && op != 0x00 && op != 0xFF) ||
        ((op == 0x5C || op == 0x22) && bank >= 0x0E && bank < 0x7E))
      g_uber_mode_on |= 1ull << m;
  }
  if (g_uber_mode_on) {
    nr++;
    printf("The hack changed the game's game mode routines (modes");
    for (int m = 0; m < 42; m++)
      if (g_uber_mode_on >> m & 1)
        printf(" %02X", m);
    printf("): its code there runs.\n");
  }
  if (!(roff && *roff == '1') && !OffByEnv(roff, 0x9391) && PresentsChanged()) {
    g_uber_hook_on[kUber_Count + kUberR_Presents] = true;
    nr++;
  }
  if (OamInit(roff)) {
    g_uber_hook_on[kUber_Count + kUberR_OamSlot] = true;
    nr++;
  }
  if (g_oam_loop)  // (OamInit: the sprite loop's hooks, with the patch or without)
    nr++;
  if (Cblk_Init())  // the hack's custom blocks (smw_custom_blocks.c)
    nr++;
  if (!(roff && *roff == '1') && Hack_SitesInit())  // its patches at the game's places (smw_hack_sites.c)
    nr++;
  // Sprite Tool / PIXI custom sprites (smw_custom_sprites.c): their code runs.
  bool custom_sprites = !(roff && *roff == '1') && CSpr_Init();
  if (!n && !nr && !g_uber_save_code && !custom_sprites)
    return;
  Cart *cart = g_snes->cart;
  if (!cart->rom) {  // smw_amk.c may have set it already (an AddmusicK hack)
    uint32 size = 0x80000;
    while (size < kRom_SIZE)
      size <<= 1;
    const uint8 *rom = kRom;
    if (size != kRom_SIZE) {  // the cart mirrors with a power-of-two mask
      g_uber_rom_copy = calloc(1, size);
      if (!g_uber_rom_copy)
        return;
      memcpy(g_uber_rom_copy, kRom, kRom_SIZE);
      rom = g_uber_rom_copy;
    }
    cart->type = 1;  // LoROM
    cart->rom = (uint8 *)rom;  // read only: cart_write only writes SRAM
    cart->romSize = size;
    g_uber_cart_set = true;
  }
  // SRAM: the C game's is 2 KB (the save files). A hack that asks for more in its header
  // (its own counters, "SRAM plus") gets that much for its code; the first 2 KB are the
  // C game's (copied in and out around each run), the rest isn't saved.
  // With its own save code, its SRAM is all its own for that code (g_uber_own_low below
  // 2 KB) and saved per hack: <title>.hack.srm next to the battery save.
  uint8 sram_kb_log2 = RomByte(0xFFD8);
  if (((sram_kb_log2 > 1 && sram_kb_log2 <= 7) || g_uber_save_code) && cart->ram) {
    g_uber_sram_size = sram_kb_log2 > 1 && sram_kb_log2 <= 7 ? 1024u << sram_kb_log2 : 2048;
    g_uber_sram = calloc(1, g_uber_sram_size);
    if (!g_uber_sram)
      g_uber_sram_size = 0, g_uber_save_code = false;
  }
  g_uber_active = true;
  g_csp_on = custom_sprites;
  Uber_ReadSram();
  if (g_uber_save_code)
    printf("The hack has its own save code ($%06x): it runs, its SRAM is saved.\n", kSaveFrom);
  const char *env = getenv("SMW_UBER_STATS");
  if (env && *env == '1' && !g_uber_stats) {
    g_uber_stats = true;
    OpenPerfCounter();
    atexit(&PrintStats);
  }
  if (n)
    printf("UberASM found (%d hooks): the hack's own code runs at them.\n", n);
  for (int r = 0; r < kUberR_Count; r++)
    if (g_uber_hook_on[kUber_Count + r] && r != kUberR_OamSlot)  // (OamInit says it)
      printf("The hack patched the game's %s routine ($%06x): its version runs.\n", kUberRoutines[r].name,
             (unsigned)kUberRoutines[r].addr);
}

uint16 Uber_LevelNumber(uint16 level) {
  if (!g_uber_active)
    return level;
  // A hack's level redirect: at $05D8BC, or at $05DCBE where Lunar Magic's older code jumps
  // (BRA $05D8BF : JMP $DCBE at $05D8B7). The level it leaves in $0E/$0F is loaded.
  uint32 site = RomByte(0x5D8B7) == 0x80 && RomByte(0x5D8B8) == 0x06 ? 0x5DCBE : 0x5D8BC;
  if (Uber_CallSiteV(site, level) && g_uber_site_return)
    level = WORD(g_ram[0xE]) & 0x1ff;
  g_ram[0x10B] = (uint8)level, g_ram[0x10C] = level >> 8;
  return level;
}

bool Uber_Called(uint32 addr) {
  for (int i = 0; i < kUberTrapCount; i++)
    if (kUberTraps[i].addr == addr)
      return (g_uber_called >> i) & 1;
  return false;
}

static uint8 PullByte(Cpu *cpu) {
  cpu->sp++;
  return g_ram[cpu->sp];
}

static void PushByte(Cpu *cpu, uint8 v) {
  g_ram[cpu->sp] = v;
  cpu->sp--;
}

// The byte at addr, for the checks before each instruction: WRAM and ROM directly (cpu.c's
// fast path, CPU_FAST_MEM), anything else through the bus.
static inline uint8 PeekByte(Snes *snes, uint32 addr) {
#ifdef CPU_FAST_MEM_OFF
  return snes_read(snes, addr);
#endif
  uint8 bank = addr >> 16;
  if ((bank & 0xfe) == 0x7e)
    return g_ram[(bank & 1) << 16 | (addr & 0xffff)];
  if ((addr & 0x8000) && snes->cart->type == 1)
    return snes->cart->rom[((bank & 0x7f) << 15 | (addr & 0x7fff)) & (snes->cart->romSize - 1)];
  if ((addr & 0xffff) < 0x2000 && !(bank & 0x40))
    return g_ram[addr & 0x1fff];
  return snes_read(snes, addr);
}

// The game's code (banks $00-$0D, FastROM $80-$8D), not the hack's (its free space is
// in the banks Lunar Magic added, AddmusicK's in $0E-$0F) nor RAM. The status bar's tilemap
// ($008C81-$008CFE) is data the game never runs: hacks without a status bar put code there
// (quickie, babykaizo, storks: JMP $8C81 at $008275, layer 3 scrolled for the whole screen).
static bool InGameCode(uint32 addr) {
  return ((addr >> 16) & 0x7f) <= 0x0D && (addr & 0x8000) &&
         !((addr & 0x7fffff) >= 0x8C81 && (addr & 0x7fffff) < 0x8CFF);
}

// The main loop's wait for the NMI, $0010 set there: LDA $10 : BEQ back to it (or LDA $0010,
// LDA $7E0010). A run that gets there with $0010 clear waits for the next frame.
static bool IsNmiWait(Snes *snes, uint32 addr) {
  uint8 op = PeekByte(snes, addr);
  int len = op == 0xA5 ? 2 : op == 0xAD ? 3 : op == 0xAF ? 4 : 0;
  if (!len || PeekByte(snes, addr + 1) != 0x10 || (len >= 3 && PeekByte(snes, addr + 2) != 0))
    return false;
  uint8 bank = len == 4 ? PeekByte(snes, addr + 3) : 0;
  return (bank == 0 || bank == 0x7E || bank == 0x80) && PeekByte(snes, addr + len) == 0xF0 &&
         (int8)PeekByte(snes, addr + len + 1) == -(len + 2);
}

// The main loop's end (after JSR $9322, the game mode's routine: STZ $10).
static bool IsMainLoopEnd(uint32 addr) {
  return (addr & 0x7fffff) == 0x8075;
}

// The BG modes the port's renderers draw (ppu.c, ppu_fast.c, the GPU's): 1 and 7, 3 with
// PPU_MODE3 (bits 0-2 of BGMODE).
static bool PpuModeDrawn(uint8 bgmode) {
  uint8 m = bgmode & 7;
#ifdef PPU_MODE3
  if (m == 3)
    return true;
#endif
  return m == 1 || m == 7;
}

// A wait for vblank to begin with the NMI off: BIT $4212 : BPL back to it (or LDA $4212).
static bool IsVblankWait(Snes *snes, uint32 addr) {
  uint8 op = PeekByte(snes, addr);
  return (op == 0x2C || op == 0xAD) && PeekByte(snes, addr + 1) == 0x12 && PeekByte(snes, addr + 2) == 0x42 &&
         PeekByte(snes, addr + 3) == 0x10 && PeekByte(snes, addr + 4) == 0xFB;
}

#ifdef CPU_DECODE_CACHE
// RunCode's toggles below, every 16th step in a decoded run (cpu_dcRun).
static void UberDcTick(void *ctx, int step) {
  Snes *snes = ctx;
  if ((step & 63) == 0)
    snes->inVblank = !snes->inVblank;
  snes->hPos = snes->hPos >= 1024 ? 0 : 1100;
}

// For cpu.c's decode cache (cpu_dcRun runs on until an instruction marked here): where
// RunCode's checks before an instruction can act. A trap or the game mode's routine
// (UberASM 2): always; the game's code: when the stack is back where the run started
// (the return, a site's RTS/RTL). Its stack check and WAI/STP/BRK/COP: cpu.c stops there.
static uint8 UberDcFilter(uint32 addr) {
  uint8 f = InGameCode(addr) ? kCpuDcStopSp : 0;
  for (int t = 0; t < kUberTrapCount; t++)
    if (kUberTraps[t].addr == addr)
      f |= kCpuDcStop;
  if (IsMainLoopEnd(addr) || IsNmiWait(g_snes, addr) || IsVblankWait(g_snes, addr))
    f |= kCpuDcStop;
  if (addr < 0x10000)
    for (int mode = 0; mode < 42; mode++)
      if (addr == (uint32)(RomByte(0x9329 + 2 * mode) | RomByte(0x932A + 2 * mode) << 8))
        f |= kCpuDcStop;
  return f;
}
#endif

bool Uber_Run(UberHook h) {
  return Uber_RunA(h, kUberHooks[h].a);
}

bool Uber_RanGameMode(void) {
  return g_uber_ran_game_mode;
}

uint32 Uber_LastReturn(void) {
  return g_uber_last_return;
}

static void TrapReturn(Cpu *cpu, bool rtl, int8 x8, int16 a) {
  uint16 ret = PullByte(cpu);
  ret |= PullByte(cpu) << 8;
  cpu->pc = ret + 1;
  if (rtl)
    cpu->k = cpu_programBank(PullByte(cpu));
  if (x8)
    cpu->xf = true, cpu->x &= 0xff, cpu->y &= 0xff;
  if (a >= 0)
    cpu->a = cpu->mf ? (cpu->a & 0xff00) | (uint8)a : (uint16)a;
}

// How a run starts and ends.
typedef struct UberCall {
  uint32 target;    // where the CPU starts
  uint8 m, x, db;   // register sizes (1 = 8-bit), data bank
  uint16 a, xr, y;
  bool carry;
  int call;         // 0: jumped to (ends with a jump back into the game), 2/3: called by
                    // JSR/JSL (ends with its RTS/RTL, to target)
  uint32 own_from, own_to;  // game code that is part of the run (a call site's bytes)
  uint32 own2_from, own2_to;
  int push;         // bytes of push_val pushed before the start (low byte first)
  uint16 push_val;
  const uint8 *push_bytes;  // then these, in this order (the game's return addresses)
  int npush_bytes;
  int max_steps;
  bool per_frame;   // turned off until the next area when it doesn't come back
  bool own_sram;    // on the hack's own SRAM (its save code), not the C game's save files
  uint8 rts_end;    // an RTS (1; 2: RTL) at the starting stack ends the run (the site's routine returns)
  uint8 pushed;     // the run ends with these bytes still pushed (the game's PHAs, done by the code)
  uint32 left_from, left_to;  // it may also end there in the game's code with its own bytes still
                              // pushed (a hook that leaves its PHAs to a later one's PLAs; g_uber_left)
  const char *name;
  bool vblank_hold; // power-on code (the NMI off): its wait for vblank ($4212) holds the frame
} UberCall;

typedef struct UberHold {
  bool active;
  int slot;
  uint16 entry_sp;
  uint32 frames;      // frames held so far
  UberCall uc;        // the run's rules
  Cpu cpu;            // where its code waits (PC at the LDA)
  uint8 stack[256];   // $0100 + S + 1 .. $01FF
} UberHold;
static UberHold g_uber_hold;

#ifdef CPU_DC_CHECK
// The decode cache's check (PC tools, cpu_decode_check.h): RunCode's checks below, before an
// instruction at a step, as a question: would one of them act there?
typedef struct UberDcCheck {
  const UberCall *uc;
  uint16 entry_sp;
  uint32 mode_routine;
  uint32 scope;
} UberDcCheck;

static bool UberDcWouldAct(void *ctx, const Cpu *cpu, int step) {
  const UberDcCheck *c = ctx;
  const UberCall *uc = c->uc;
  uint32 addr = (uint32)cpu_programBank(cpu->k) << 16 | cpu->pc;
  if (cpu->sp + uc->pushed >= c->entry_sp && step && InGameCode(addr) && !(addr >= uc->own_from && addr < uc->own_to) &&
      !(addr >= uc->own2_from && addr < uc->own2_to))
    return true;
  if (step && addr >= uc->left_from && addr < uc->left_to && cpu->sp + uc->pushed < c->entry_sp &&
      c->entry_sp - uc->pushed - cpu->sp <= (int)sizeof(g_uber_left))
    return true;
  if (addr == c->mode_routine && c->mode_routine && cpu->sp < c->entry_sp)
    return true;
  for (int t = 0; t < kUberTrapCount; t++)
    if (kUberTraps[t].addr == addr && !(g_uber_trap_off >> t & 1) && (!kUberTraps[t].only || kUberTraps[t].only == c->scope))
      return true;
  if ((IsMainLoopEnd(addr) && InGameCode(addr)) || (IsNmiWait(g_snes, addr) && !g_ram[0x10]) ||
      (uc->vblank_hold && IsVblankWait(g_snes, addr)))
    return true;
  uint8 op = PeekByte(g_snes, addr);
  if (uc->rts_end && op == (uc->rts_end == 2 ? 0x6B : 0x60) && cpu->sp == c->entry_sp && InGameCode(addr))
    return true;
  return op == 0xCB || op == 0xDB || op == 0x00 || op == 0x02 || cpu->sp < 0x160 || step >= uc->max_steps;
}
#endif

// Runs the hack's code on the emulated 65816 until it comes back into the game's code
// with the stack where it started. False: it didn't (stopped; reported, slot paused).
// resume: a held run goes on where it waited (Uber_HoldResume). A run that waits for the NMI
// in the game frame's game mode part holds the frame (longjmp to SmwRunOneFrameOfGame_Internal);
// one that reaches the main loop's end there ends the game mode part (the same way).
static bool RunCode(int slot, const UberCall *uc, const UberHold *resume) {
  UberClock t0 = g_uber_stats ? ClockNow() : (UberClock){ 0, 0 };
#ifdef UBER_PROFILE
  uint32 p0 = ApuProf_Ticks();
#endif
  Snes *snes = g_snes;
  Cpu *cpu = snes->cpu;
  Cpu saved_cpu = *cpu;
  bool saved_vblank = snes->inVblank;
  uint16 saved_hpos = snes->hPos;
  Cart *cart = snes->cart;
  uint8 *saved_sram = cart->ram;
  uint32 saved_sram_size = cart->ramSize;
  // The hack's SRAM: its first 2 KB are the C game's (copied in and out) in most runs
  // (not again in a nested run), its own (g_uber_own_low) for its save code.
  bool own = uc->own_sram && g_uber_sram;
  bool swap_sram = !own && g_uber_sram && g_uber_sram_size > saved_sram_size && saved_sram != g_uber_sram;
  if (swap_sram) {
    memcpy(g_uber_sram, saved_sram, saved_sram_size);
    cart->ram = g_uber_sram, cart->ramSize = g_uber_sram_size;
  }
  uint8 low_saved[sizeof(g_uber_own_low)];
  if (own) {
    memcpy(low_saved, g_uber_sram, sizeof(low_saved));
    memcpy(g_uber_sram, g_uber_own_low, sizeof(low_saved));
    cart->ram = g_uber_sram, cart->ramSize = g_uber_sram_size;
  }
  uint32 target = uc->target;
  cpu->k = cpu_programBank(target >> 16), cpu->pc = (uint16)target;
  cpu->e = false, cpu->mf = uc->m, cpu->xf = uc->x, cpu->i = true, cpu->d = false;
  // Other runs while a run is held: their stack below the held code's (as the NMI's on the
  // console; its bytes are put back when it goes on anyway).
  uint16 top = g_uber_hold.active && !resume ? g_uber_hold.cpu.sp - 0x10 : 0x1ff;
  cpu->a = uc->a, cpu->x = uc->xr, cpu->y = uc->y;
  // UberASM 2 calls the game mode's routine itself (JML [$00] from the table at $009329,
  // returning through $0084CE): that one runs as C.
  uint8 mode = misc_game_mode;
  uint32 mode_routine = slot == kUber_GameMode && mode < 42 ? RomByte(0x9329 + 2 * mode) | RomByte(0x932A + 2 * mode) << 8 : 0;
  cpu->c = uc->carry, cpu->z = cpu->v = cpu->n = false;
  cpu->dp = 0, cpu->db = uc->db;
  // The game's stack, as in its main loop; below the caller's when a routine run as C
  // (a trap: the game mode's, from UberASM 2) reaches another hook.
  cpu->sp = g_uber_nested ? saved_cpu.sp - 0x10 : top;
  cpu->nmiWanted = cpu->irqWanted = false, cpu->waiting = cpu->stopped = false;
  cpu->spBreakpoint = 0;
  const uint16 entry_sp = resume ? resume->entry_sp : cpu->sp;
  if (resume) {  // where it waited: its registers and stack
    Cpu *c = cpu;
    void *mem = c->mem;
    *c = resume->cpu;
    c->mem = mem;
    memcpy(g_ram + 0x100 + (uint8)(c->sp + 1), resume->stack, 0xff - (uint8)c->sp);
    mode_routine = 0;
    if (uc->vblank_hold && IsVblankWait(snes, (uint32)c->k << 16 | c->pc)) {  // the vblank it waited for
      snes->inVblank = true;
      cpu_runOpcode(c);
    }
  }
  for (int i = 0; i < uc->push && !resume; i++)  // the caller's values on the stack (PHA's), pulled by the code
    PushByte(cpu, (uint8)(uc->push_val >> (8 * i)));
  for (int i = 0; i < uc->npush_bytes && !resume; i++)
    PushByte(cpu, uc->push_bytes[i]);
  if (uc->call && !resume) {  // called from its own address: its RTS/RTL comes back there
    if (uc->call == 3)
      PushByte(cpu, cpu->k);
    PushByte(cpu, (uint16)(target - 1) >> 8);
    PushByte(cpu, (uint8)(target - 1));
  }
  g_uber_running = true;
  g_uber_apu = 0;
  bool ok = false, hold = false;
  const char *why = "too many instructions";
  uint32 last_pcs[16] = { 0 };
  uint32 addr = target;
  int step;
  // It may hold the frame (wait for the NMI): in the game frame's game mode part, not inside a
  // trap's C routine, not the save code.
  bool can_hold = g_uber_frame_jmp && !g_uber_nested && !uc->own_sram;
  // The traps only some runs have (UberTrap.only).
  int site_i = slot - kUber_Count - kUberR_Count;
  uint32 scope = slot == kUberSlotMode ? kTrapModes : site_i >= 0 && site_i < kUberSiteCount ? kUberSites[site_i].site : 0;
#ifdef CPU_DECODE_CACHE
  const CpuDcStops stops = { uc->left_to ? 0 : entry_sp - uc->pushed, { uc->own_from, uc->own2_from }, { uc->own_to, uc->own2_to },
                             16, &UberDcTick, snes };
#ifdef CPU_DC_CHECK
  UberDcCheck dcc = { uc, entry_sp, mode_routine, scope };
  cpu_dcCheckHook(&UberDcWouldAct, &dcc);
#endif
#endif
  for (step = 0; step < uc->max_steps; step++) {
    // FastROM banks $80-$FD are the same bytes as $00-$7D (ROM, low RAM, registers); cpu.c
    // takes only $00-$7F and $FE/$FF (a 4 MiB ROM's last banks; as its RTL does).
    cpu->k = cpu_programBank(cpu->k);
    addr = (uint32)cpu->k << 16 | cpu->pc;
    last_pcs[step & 15] = addr;
    if (cpu->sp + uc->pushed >= entry_sp && step && InGameCode(addr) && !(addr >= uc->own_from && addr < uc->own_to) &&
        !(addr >= uc->own2_from && addr < uc->own2_to)) {
      ok = true;  // back in the game
      break;
    }
    if (step && addr >= uc->left_from && addr < uc->left_to && cpu->sp + uc->pushed < entry_sp &&
        entry_sp - uc->pushed - cpu->sp <= (int)sizeof(g_uber_left)) {
      ok = true;  // back with its own bytes pushed (for a later hook)
      break;
    }
    uint32 a7 = addr & 0x7fffff;
    if (a7 == mode_routine && mode_routine && cpu->sp < entry_sp) {
      uint32 called = g_uber_called;
      g_uber_running = false, g_uber_nested++;
      RunGameModeC(mode);
      g_uber_running = true, g_uber_nested--;
      g_uber_called = called;
      g_uber_ran_game_mode = true;
      TrapReturn(cpu, false, 0, -1);
      continue;
    }
    int t = kUberTrapCount;
    if ((g_uber_trap_low[(uint8)a7 >> 5] >> (a7 & 31)) & 1)  // a trap's low byte: look closer
      for (t = 0; t < kUberTrapCount; t++)
        if (kUberTraps[t].addr == a7 && !(g_uber_trap_off >> t & 1) && (!kUberTraps[t].only || kUberTraps[t].only == scope))
          break;
    if (t < kUberTrapCount) {  // a game routine the C game has: run it, then return
      uint32 called = g_uber_called;
      g_uber_running = false, g_uber_nested++;
      RunTrapC(kUberTraps[t].func);
      g_uber_running = true, g_uber_nested--;
      g_uber_called = called | 1u << t;
      TrapReturn(cpu, kUberTraps[t].rtl, kUberTraps[t].x8, kUberTraps[t].a);
      continue;
    }
    uint8 op = PeekByte(snes, addr);
    if (uc->rts_end && op == (uc->rts_end == 2 ? 0x6B : 0x60) && cpu->sp == entry_sp && InGameCode(addr)) {
      ok = true;  // the routine the site is in returns to its caller (the C's)
      break;
    }
    if (IsMainLoopEnd(addr) && InGameCode(addr)) {  // the game mode's routine is over, at any stack
      ok = true;
      break;
    }
    if (uc->vblank_hold && IsVblankWait(snes, addr)) {  // its own frame, the NMI off: the next one
      if (!PpuModeDrawn(snes->ppu->bgmode))  // (a screen the port would show black: Uber_PowerOn undoes it)
        why = "waits for vblank in a BG mode the port doesn't draw";
      else if (can_hold && (cpu->sp & 0xff00) == 0x100)
        hold = true;
      else
        why = "waits for vblank";
      break;
    }
    if (IsNmiWait(snes, addr) && !g_ram[0x10]) {  // it waits for the next frame
      if (can_hold && (cpu->sp & 0xff00) == 0x100)
        hold = true;
      else
        why = "waits for the NMI";
      break;
    }
    if (op == 0xCB) {  // WAI: no interrupts here
      cpu->pc++;
      continue;
    }
    if (op == 0xDB || op == 0x00 || op == 0x02) {  // STP, BRK, COP: not running code
      why = op == 0xDB ? "STP" : op == 0x00 ? "BRK" : "COP";
      break;
    }
    if (cpu->sp < 0x160) {  // deep recursion or a push loop (cpu.c asserts below $150)
      why = "stack overflow";
      break;
    }
    if ((step & 63) == 0)  // $4212 polls (wait for vblank and its end) see both
      snes->inVblank = !snes->inVblank;
    if ((step & 15) == 0)  // and h-blank (UberDcTick: the same in a decoded run)
      snes->hPos = snes->hPos >= 1024 ? 0 : 1100;
#ifdef CPU_DECODE_CACHE
    // This instruction and the next ones from the decode cache, up to the budget, and
    // before any instruction where a check above could act (UberDcFilter; the stack check,
    // WAI/STP/BRK/COP and RAM code end it in cpu.c).
    step += cpu_dcRun(cpu, uc->max_steps - step, &stops, last_pcs, step, NULL) - 1;
#else
    cpu_runOpcode(cpu);
#endif
  }
#ifdef CPU_DC_CHECK
  cpu_dcCheckHook(NULL, NULL);
#endif
  g_uber_running = false;
  g_uber_apu = 0;
  if (resume && !hold)  // a held run is over (back in the game, or it failed)
    g_uber_hold.active = false;
  if (hold) {  // where it waits, and its stack (other runs and the NMI's use it meanwhile)
    UberHold *h = &g_uber_hold;
    if (!resume)
      h->slot = slot, h->uc = *uc, h->entry_sp = entry_sp, h->frames = 0;
    h->active = true, h->frames++;
    h->cpu = *cpu;
    memcpy(h->stack, g_ram + 0x100 + (uint8)(cpu->sp + 1), 0xff - (uint8)cpu->sp);
  }
  if (swap_sram) {
    memcpy(saved_sram, g_uber_sram, saved_sram_size);
    cart->ram = saved_sram, cart->ramSize = saved_sram_size;
  }
  if (own) {
    memcpy(g_uber_own_low, g_uber_sram, sizeof(low_saved));
    memcpy(g_uber_sram, low_saved, sizeof(low_saved));
    cart->ram = saved_sram, cart->ramSize = saved_sram_size;
  }
  snes->inVblank = saved_vblank, snes->hPos = saved_hpos;
  uint16 last_a = cpu->a, last_x = cpu->x, last_y = cpu->y;
  bool last_c = cpu->c, last_z = cpu->z;
  g_uber_nleft = 0;
  for (uint16 a = entry_sp - uc->pushed; ok && uc->left_to && a != cpu->sp && g_uber_nleft < sizeof(g_uber_left); a--)
    g_uber_left[g_uber_nleft++] = g_ram[0x100 | (uint8)a];
  *cpu = saved_cpu;
#ifdef UBER_PROFILE
  g_uber_prof_ticks += ApuProf_Ticks() - p0;
  g_uber_prof_steps += step;
#endif
  if (g_uber_stats) {
    ClockAdd(t0, 1);
    g_uber_steps[slot] += step, g_uber_calls[slot]++;
    g_uber_frame_steps += step;
  }
  if (hold)  // the game frame's game mode part ends here (SmwRunOneFrameOfGame_Internal)
    longjmp(*g_uber_frame_jmp, kFrameJmp_Hold);
  if (!ok) {
    // An init's call is just abandoned; a per-frame hook is off until the next area.
    if (g_uber_failures++ < 100) {
      printf("UberASM: the %s code at $%06x didn't return (%s after %d instructions, last at",
             uc->name, (unsigned)target, why, step);
      for (int i = 1; i <= 16; i++)
        printf(" %06x", (unsigned)last_pcs[(step + i) & 15]);
      printf(uc->per_frame ? "); off until the next level or overworld.\n" : ").\n");
    }
    g_uber_paused[slot] = uc->per_frame;
    return false;
  }
  g_uber_last_return = addr & 0x7fffff;
  g_uber_last_pushed = uc->pushed == 2 ? g_ram[entry_sp] | g_ram[(uint16)(entry_sp - 1)] << 8 : 0;
  g_uber_last_a = last_a, g_uber_last_x = last_x, g_uber_last_y = last_y;
  g_uber_last_c = last_c, g_uber_last_z = last_z;
  if (IsMainLoopEnd(addr) && g_uber_frame_jmp && !g_uber_nested)  // its game mode part is over
    longjmp(*g_uber_frame_jmp, kFrameJmp_Done);
  return true;
}

static void ReportReturn(int slot, const char *name, uint32 back, uint32 expected) {
  for (int i = 0; i < 4; i++) {
    if (g_uber_reported[slot][i] == back)
      break;
    if (!g_uber_reported[slot][i]) {
      g_uber_reported[slot][i] = back;
      printf("UberASM: the %s code returned to $%06x (expected $%06x)\n", name, (unsigned)back, (unsigned)expected);
      break;
    }
  }
}

bool Uber_RunA(UberHook h, uint16 a_in) {
  g_uber_called = 0;
  g_uber_ran_game_mode = false;
  g_uber_last_return = 0;
  if (!g_uber_active)
    return false;
  // A per-frame hook turned off for an area (its code didn't return) is on again in the
  // next level or overworld (other code per level there).
  if (h == kUber_LevelLoad || h == kUber_LevelInit || h == kUber_OwInit)
    memset(g_uber_paused, 0, sizeof(g_uber_paused));
  if (!g_uber_hook_on[h] || g_uber_paused[h])
    return false;
  const UberHookInfo *hi = &kUberHooks[h];
  uint32 target = g_uber_hook_target[h];
  UberCall uc = {
    .target = target, .m = hi->m, .x = hi->x, .a = a_in,
    .db = (hi->site >> 16) | (target & 0x800000) >> 16,  // FastROM: $80
    .max_steps = hi->max_steps, .per_frame = hi->max_steps == kStepsFrame, .name = hi->name,
  };
  if (!RunCode(h, &uc, NULL))
    return true;  // what it did before stays done; the C game goes on
  uint32 back = g_uber_last_return;
  if (hi->back[0] && back != hi->back[0] && back != hi->back[1])
    ReportReturn(h, hi->name, back, hi->back[0]);
  return true;
}

void Uber_FrameBegin(jmp_buf *jb) {
  g_uber_frame_jmp = jb;
  if (g_uber_stats) {  // a frame begins (the main loop, or a held run)
    g_uber_frames++;
    if (g_uber_frame_steps > g_uber_frame_max)
      g_uber_frame_max = g_uber_frame_steps;
    if (g_oam_fast_steps - g_oam_frame_start > g_oam_frame_max)
      g_oam_frame_max = g_oam_fast_steps - g_oam_frame_start;
    g_oam_frame_start = g_oam_fast_steps;
    g_uber_frame_steps = 0;
  }
}

void Uber_FrameEnd(void) {
  g_uber_frame_jmp = NULL;
  // (after a longjmp: what the C callers of the run would have put back)
  g_uber_nested = 0, g_uber_running = false;
  g_uber_called = 0, g_uber_ran_game_mode = false, g_uber_last_return = 0;
}

// A game mode's routine the hack changed (g_uber_mode_on): run from the table's pointer, as the
// main loop's JSR $9322 calls it (returning to $008075; the run ends there, the game mode part
// with it). The game's code it goes on into runs emulated too, but in the level's, the
// overworld's and the title's modes (whose code runs every frame): there it jumps back into the
// game's routine after code of its own (its first instructions are the routine's tests), and the
// C game's routine runs. True: ran, the C game's routine isn't to run.
bool Uber_GameModeRoutine(uint8 mode) {
  int slot = kUberSlotMode;
  if (!g_uber_active || mode >= 42 || !(g_uber_mode_on >> mode & 1) || g_uber_paused[slot])
    return false;
  uint16 r = RomByte(0x9329 + 2 * mode) | RomByte(0x932A + 2 * mode) << 8;
  bool big = mode == 0x14 || mode == 0x0E || mode == 0x07;
  UberCall uc = {
    .target = r, .m = 1, .x = 1, .db = 0, .push = 2, .push_val = 0x7480,  // (JSR $9322's return: $008074,
    .pushed = 2,                                                          //  still on the stack in its code)
    .max_steps = kStepsFrame, .per_frame = true, .name = "game mode routine",
  };
  if (!big)  // the game's code is part of the run, to the main loop's end
    uc.own_from = 0x8076, uc.own_to = 0xE0000, uc.own2_from = 0x8000, uc.own2_to = 0x8075;
  uint32 saved_called = g_uber_called, saved_last = g_uber_last_return;
  bool saved_ran = g_uber_ran_game_mode;
  bool ran = RunCode(slot, &uc, NULL);  // (held, or at the main loop's end: longjmp)
  uint32 back = g_uber_last_return;
  g_uber_called = saved_called, g_uber_last_return = saved_last, g_uber_ran_game_mode = saved_ran;
  if (!ran || back == 0x8075)
    return true;
  if (big && back >= r && back < r + 16u)  // back into the routine: the C game's goes on
    return false;
  ReportReturn(slot, uc.name, back, 0x8075);
  return !big;
}

bool Uber_Holding(void) {
  return g_uber_hold.active;
}

bool Uber_HoldResume(void) {
  UberHold *h = &g_uber_hold;
  UberCall uc = h->uc;
  bool ok = RunCode(h->slot, &uc, h);  // (waits again: longjmp)
  printf("UberASM: the %s code at $%06x held the game for %u frames.\n", uc.name, (unsigned)uc.target,
         (unsigned)h->frames);
  return ok && h->slot == kUber_GlobalMain;
}

void Uber_HoldCancel(void) {
  g_uber_hold.active = false;
}

// The hack's power-on code ($008023-$00804D changed: kUberSites' "power-on code"), run from
// $008023 as the reset reaches it (16-bit A, X and Y, DB = 0, the NMI off) until it is at
// $00804E. Code with frames of its own (a warning screen: it waits for vblank on $4212 and
// reads the controller on $4218/$4219) holds them: the next frames go on in it (no game frame,
// no NMI) until it is back.
static int PowerOnSlot(void) {
  int i = 0;
  while (i < kUberSiteCount && kUberSites[i].site != 0x8023)
    i++;
  return kUber_Count + kUberR_Count + i;
}

bool Uber_PowerOnHeld(void) {
  return g_uber_hold.active && g_uber_hold.slot == PowerOnSlot();
}

int Uber_PowerOn(void) {
  int slot = PowerOnSlot();
  if (!g_uber_active || !g_uber_hook_on[slot])
    return 0;
  bool resume = Uber_PowerOnHeld();
  UberCall uc = resume ? g_uber_hold.uc : (UberCall){
    .target = 0x8023, .m = 0, .x = 0, .db = 0, .own_from = 0x8023, .own_to = 0x804E,
    .max_steps = kStepsInit, .name = "power-on code", .vblank_hold = true,
  };
  // What it changes, kept to be undone where it doesn't come back (a screen in a BG mode the
  // port doesn't draw, magdragons' warning in mode 0: skipped, the game's power-on instead).
  static uint8 *saved_ram;
  static Ppu *saved_ppu;
  static Dma *saved_dma;
  if (!resume) {
    free(saved_ram), free(saved_ppu), free(saved_dma);
    saved_ram = malloc(0x20000), saved_ppu = malloc(sizeof(Ppu)), saved_dma = malloc(sizeof(Dma));
    if (saved_ram && saved_ppu && saved_dma) {
      memcpy(saved_ram, g_ram, 0x20000);
      memcpy(saved_ppu, g_snes->ppu, sizeof(Ppu));
      memcpy(saved_dma, g_snes->dma, sizeof(Dma));
    }
  }
  jmp_buf jb;
  if (setjmp(jb)) {  // it waits for the next frame
    Uber_FrameEnd();
    return -1;
  }
  g_uber_frame_jmp = &jb;
  bool ok = RunCode(slot, &uc, resume ? &g_uber_hold : NULL);
  g_uber_frame_jmp = NULL;
  if (!ok && saved_ram && saved_ppu && saved_dma) {
    memcpy(g_ram, saved_ram, 0x20000);
    ppu_copy(g_snes->ppu, saved_ppu);
    memcpy(g_snes->dma, saved_dma, sizeof(Dma));
    printf("UberASM: the hack's power-on code didn't come back (a screen the port can't show): skipped.\n");
  }
  free(saved_ram), free(saved_ppu), free(saved_dma);
  saved_ram = NULL, saved_ppu = NULL, saved_dma = NULL;
  if (resume)
    printf("UberASM: the %s at $%06x held the game for %u frames.\n", uc.name, (unsigned)uc.target,
           (unsigned)g_uber_hold.frames);
  if (ok && g_uber_last_return != 0x804E)
    ReportReturn(slot, uc.name, g_uber_last_return, 0x804E);
  g_uber_last_return = 0;
  return ok ? 1 : 0;
}

// The OAM clear routine at $7F8000 (the game builds LDA #$F0 : STA $0201 ... RTL there at
// power-on) is the hack's own: its power-on code built another (jumphalf: JML to a DMA that
// clears the Y bytes and stores $00 at $02FF). The C game's calls of it (ResetSpritesFunc) run
// that, as the game's JSL $7F8000 at $008642 would (its RTL comes back there); the hack's code
// that JSLs it runs it too (not the C game's routine, kUberTraps).
static bool g_uber_own_oam_clear;

void Uber_OamClearInit(void) {
  static const uint8 kGame[5] = { 0xA9, 0xF0, 0x8D, 0x01, 0x02 };
  g_uber_own_oam_clear = g_uber_active && memcmp(g_ram + 0x18000, kGame, sizeof(kGame)) != 0;
  for (int t = 0; t < kUberTrapCount; t++)
    if (kUberTraps[t].addr == 0x7F8000)
      g_uber_trap_off = g_uber_own_oam_clear ? g_uber_trap_off | 1u << t : g_uber_trap_off & ~(1u << t);
}

bool Uber_OamClear(void) {
  if (!g_uber_own_oam_clear || g_uber_paused[kUberSlotOamClear])
    return false;
  static const uint8 kJslReturn[3] = { 0x00, 0x86, 0x45 };  // $008642's JSL: $008645 pushed
  UberCall uc = {
    .target = 0x7F8000, .m = 1, .x = 1, .a = 0xF0, .db = 0, .push_bytes = kJslReturn, .npush_bytes = 3,
    .max_steps = kStepsFrame, .per_frame = true, .name = "OAM clear ($7F8000)",
  };
  uint32 saved_called = g_uber_called, saved_last = g_uber_last_return;
  bool saved_ran = g_uber_ran_game_mode;
  bool ran = RunCode(kUberSlotOamClear, &uc, NULL);
  g_uber_called = saved_called, g_uber_last_return = saved_last, g_uber_ran_game_mode = saved_ran;
  return ran;  // (else the C game's clear, until the next area)
}

bool Uber_RoutineA(UberRoutine r, uint16 a) {
  int slot = kUber_Count + r;
  if (!g_uber_active || !g_uber_hook_on[slot] || g_uber_paused[slot])
    return false;
  const UberRoutineInfo *ri = &kUberRoutines[r];
  UberCall uc = {
    .target = ri->addr, .m = ri->m, .x = ri->x, .a = a, .db = ri->db, .call = ri->call,
    .max_steps = kStepsFrame, .per_frame = true, .name = ri->name,
  };
  if (r == kUberR_LevelName)  // the game's $04:8E7A: LDX $04 (the tile), STZ $00
    uc.xr = WORD(g_ram[4]), g_ram[0] = 0;
  uint32 saved_called = g_uber_called, saved_last = g_uber_last_return;
  bool saved_ran = g_uber_ran_game_mode;
  if (RunCode(slot, &uc, NULL) && g_uber_last_return != ri->addr)
    ReportReturn(slot, ri->name, g_uber_last_return, ri->addr);
  // A routine can run inside a hook's trap (UberASM 2's game mode routine, as C): the
  // hook's own results stay.
  g_uber_called = saved_called, g_uber_last_return = saved_last, g_uber_ran_game_mode = saved_ran;
  return true;  // ran (or failed partway: what it did stays done, as the hack's routine)
}

bool Uber_Routine(UberRoutine r) {
  return Uber_RoutineA(r, 0);
}

int Uber_Rand(void) {
  if (!g_uber_active || !g_uber_hook_on[kUber_Count + kUberR_Rand] || !Uber_Routine(kUberR_Rand))
    return -1;
#ifdef SMW_FIX_UPSTREAM_BUGS
  g_rand_carry = g_uber_last_c;  // its exit carry, as the game's (an ADC after the JSL adds it)
#endif
  return (uint8)g_uber_last_a;  // A: its last STA (the game's: $148D)
}

bool Uber_PlayerGfx(UberRoutine r) {
#ifdef SMW_LUIGI
  // The port's Luigi in a 1-player game, unless the hack's own graphics took the game's GFX32
  // buffer ($7E2000, cleared at the title: Custom Powerups), which the C's upload would read.
  // Only where the port's look is Luigi and the game's character Mario: a hack that sets
  // $0DB3 itself in a 1-player game (Dr. Mario World's second character) picks its own
  // graphics by it, so its routines run.
  if (SmwPlayerLook() && !player_current_character && !g_uber_own_player_gfx)
    return false;
#endif
  return Uber_Routine(r);
}

bool Uber_CallSite(uint32 site) {
  return Uber_CallSiteV(site, 0);
}

// A hack without the player select (NSMW1/2, Mega Mario World, MIMDR, Storks, SMWCP2,
// Uncharted; the development notes 2026-12-08): a common patch rewrote its start ($009DFA, the
// game's LDA $16 : ORA $18 : AND #$40) to INC $0100 : BRA $9E0B, into the game's own bytes
// there (A2 00 = LDX #$00), so the player select's first frame starts a 1-player game:
// STX $0DB2, JSR $A195 (the file's data), JSL $04DAAD (the overworld's layer 2 and events),
// then the game's code on from $009E17. Game mode $0A lasts one frame, as the C game's
// GameMode0A_PlayerSelect then does.
bool Uber_NoPlayerSelect(void) {
  return g_uber_no_player_select;
}

// Any hack whose game starts without the player select: the patch above, or a "skip player
// select" patch at the file select ($009D24, kUberSites: smwcp1, drmario, srp1, srp2).
bool Uber_SkipsPlayerSelect(void) {
  if (g_uber_no_player_select)
    return true;
  int i;
  for (i = 0; i < kUberSiteCount && kUberSites[i].site != 0x9D24; i++) {}
  int slot = kUber_Count + kUberR_Count + i;
  return g_uber_active && i < kUberSiteCount && g_uber_hook_on[slot];
}

uint32 Uber_SiteReturn(void) {
  return g_uber_site_return;
}

uint16 Uber_SiteA(void) {
  return g_uber_site_a;
}

uint16 Uber_SiteX(void) {
  return g_uber_site_x;
}

uint16 Uber_SitePushed(void) {
  return g_uber_site_pushed;
}

bool Uber_CallSiteV(uint32 site, uint16 v) {
  g_uber_site_return = 0;
  if (!g_uber_active)
    return false;
  int i;
  for (i = 0; i < kUberSiteCount && kUberSites[i].site != site; i++) {}
  int slot = kUber_Count + kUberR_Count + i;
  if (i == kUberSiteCount || !g_uber_hook_on[slot] || g_uber_paused[slot])
    return false;
  const UberSite *us = &kUberSites[i];
  UberCall uc = {
    .target = site, .m = 1, .x = 1, .db = 0, .max_steps = kStepsFrame, .per_frame = true, .name = us->name,
    .own_from = site, .own_to = us->len ? site + us->len : us->crc_to,
    .own2_from = us->own_from, .own2_to = us->own_to, .rts_end = us->rts_end, .pushed = us->pushed,
  };
  if (us->regs == 1) {
    uc.a = misc_nmito_use_flag >> 1, uc.carry = misc_nmito_use_flag & 1;
  } else if (us->regs == 2) {
    uc.a = 0x81, uc.y = misc_nmito_use_flag;
  } else if (us->regs == 3) {
    uc.push = 2, uc.push_val = v;
  } else if (us->regs == 5) {
    uc.a = misc_display_message;
  } else if (us->regs == 4) {  // LoadLevel ($05:D8xx): 8-bit after STA $0F, bank $05
    g_ram[0xE] = (uint8)v, g_ram[0xF] = v >> 8;
    uc.a = v >> 8, uc.y = g_ram[0xDB3], uc.db = 5;
    uc.max_steps = kStepsInit, uc.per_frame = false;
  } else if (us->regs == 13) {
    uc.xr = g_ram[0x15E9];
  } else if (us->regs == 14) {
    uc.a = uc.xr = v & 7, uc.y = v >> 3, uc.db = 0x0D;
    uc.max_steps = kStepsInit, uc.per_frame = false;
  } else if (us->regs == 15) {
    uc.a = uc.y = v;
  } else if (us->regs == 16) {
    uc.a = v;
  } else if (us->regs == 17) {
    uc.xr = v >> 8, uc.y = v & 0xFF, uc.db = 1;
  } else if (us->regs == 18) {
    uc.x = 0, uc.xr = v & 0xFF, uc.a = v >> 8, uc.db = 5;
    uc.max_steps = kStepsInit, uc.per_frame = false;
  } else if (us->regs == 11) {
    uc.m = uc.x = 0, uc.xr = v, uc.db = 4;
    uc.a = ((ow_level_tile_settings[v] | ow_level_tile_settings[v + 1] << 8) & 0xFF3F) | 0x80;
    uc.max_steps = kStepsInit, uc.per_frame = false;
  } else if (us->regs == 12) {
    uc.a = v, uc.db = 0x0D, uc.push = 2, uc.push_val = 0x13A4;  // JSR $A415's return: $0DA413
    uc.max_steps = kStepsInit, uc.per_frame = false;
  } else if (us->regs >= 6) {  // LoadLevel ($05:D7xx-D9xx), the level objects ($0D:A6xx)
    uc.db = us->regs == 8 ? 0x0D : 5;
    if (us->regs == 7)
      uc.m = uc.x = 0, uc.y = 2 * v;
    else if (us->regs == 9)
      uc.x = 0, g_ram[1] = (uint8)v, g_ram[2] = v >> 8;
    else  // 6, 8, 10
      uc.a = uc.xr = v, uc.x = us->regs != 10;
    uc.max_steps = kStepsInit, uc.per_frame = false;
  }
  if (us->own_sram && g_uber_save_code)  // its SRAM as its save code left it
    uc.own_sram = true, uc.max_steps = kStepsInit, uc.per_frame = false;
  uint32 saved_called = g_uber_called, saved_last = g_uber_last_return;
  bool saved_ran = g_uber_ran_game_mode;
  bool ran = RunCode(slot, &uc, NULL);
  if (ran && g_uber_last_return != us->back[0] && g_uber_last_return != us->back[1] &&
      g_uber_last_return != us->back[2] && g_uber_last_return != us->back[3])
    ReportReturn(slot, us->name, g_uber_last_return, us->back[0]);
  g_uber_site_return = ran ? g_uber_last_return : 0;
  g_uber_site_a = g_uber_last_a, g_uber_site_x = g_uber_last_x, g_uber_site_pushed = g_uber_last_pushed;
  g_uber_called = saved_called, g_uber_last_return = saved_last, g_uber_ran_game_mode = saved_ran;
  return true;
}

// Custom blocks (smw_custom_blocks.c): the hack's code at bc->target, called from the game's
// code below bc->push (pushed in that order: the return addresses Lunar Magic's code reads),
// until it comes back into the game's code at that stack outside own_from..own_to.
uint32 Uber_BlockCode(UberBlockCall *bc) {
  if (!g_uber_active || g_uber_paused[kUberSlotBlock])
    return 0;
  UberCall uc = {
    .target = bc->target, .m = 1, .x = 1, .a = bc->a, .xr = bc->x, .y = bc->y, .db = bc->db, .carry = bc->carry,
    .own_from = bc->own_from, .own_to = bc->own_to, .push_bytes = bc->push, .npush_bytes = bc->npush,
    .pushed = bc->npush, .max_steps = kStepsFrame, .per_frame = true, .name = "custom block",
  };
  uint32 saved_called = g_uber_called, saved_last = g_uber_last_return;
  bool saved_ran = g_uber_ran_game_mode;
  bool ran = RunCode(kUberSlotBlock, &uc, NULL);
  uint32 back = ran ? g_uber_last_return : 0;
  bc->a_out = g_uber_last_a, bc->y_out = g_uber_last_y;
  g_uber_called = saved_called, g_uber_last_return = saved_last, g_uber_ran_game_mode = saved_ran;
  return back;
}

bool Uber_Exec(UberExec *e) {
  e->back = 0;
  if (!g_uber_active)
    return false;
  int slot = kUberSlotCs + e->slot;
  UberCall uc = {
    .target = e->start, .m = !e->m16, .x = !e->x16, .db = e->db, .a = e->a, .xr = e->x, .y = e->y, .call = e->call,
    .carry = e->carry, .own_from = e->own_from, .own_to = e->own_to, .own2_from = e->own2_from, .own2_to = e->own2_to,
    .max_steps = e->max_steps, .name = e->name,
    .rts_end = e->rts_end, .per_frame = e->per_frame,
  };
  if (g_uber_paused[slot])
    return false;
  uint32 saved_called = g_uber_called, saved_last = g_uber_last_return;
  bool saved_ran = g_uber_ran_game_mode;
#ifdef UBER_PROFILE
  uint32 p0 = ApuProf_Ticks(), s0 = g_uber_prof_steps;
#endif
  bool ran = RunCode(slot, &uc, NULL);
#ifdef UBER_PROFILE
  if (e->slot < kUberCs_Count) {
    g_uber_prof_cs_ticks += ApuProf_Ticks() - p0;
    g_uber_prof_cs_steps += g_uber_prof_steps - s0;
  } else {
    g_uber_prof_hs_ticks += ApuProf_Ticks() - p0;
    g_uber_prof_hs_steps += g_uber_prof_steps - s0;
  }
#endif
  if (ran)
    e->back = g_uber_last_return, e->a_out = g_uber_last_a, e->x_out = g_uber_last_x, e->y_out = g_uber_last_y,
    e->c_out = g_uber_last_c, e->z_out = g_uber_last_z;
  g_uber_called = saved_called, g_uber_last_return = saved_last, g_uber_ran_game_mode = saved_ran;
  return ran;
}

uint32 Uber_Site(uint32 site, uint16 v) {
  return Uber_CallSiteV(site, v) ? g_uber_site_return : 0;
}

uint8 Uber_TimeUpHundreds(uint8 hundreds) {
  uint32 back = Uber_Site(0xD0E6, 0);
  return back == 0xD0EA || back == 0xD0EB ? (uint8)g_uber_site_a : hundreds;
}

// LoadLevel's places a hack changed (the Retry System's, kUberSites $05D7BD-$05D9EC).
uint8 Uber_LoadLevelScreen(uint8 screen) {
  if (Uber_Site(0x5D7BD, screen))
    screen = (uint8)g_uber_site_x;  // (the Retry System keeps it in 0-$1F)
  Uber_Site(0x5D7D4, screen);  // its BEQ's test of $1B93 is the C game's next
  return screen;
}

int Uber_LoadLevelFromOverworld(void) {
  uint32 back = Uber_Site(0x5D842, 0);
  return back == 0x5D8B7 ? (g_ram[0xE] | g_ram[0xF] << 8) & 0x1FF : back == 0x5D7B3 ? -2 : -1;
}

void Uber_LoadLevelNumber(uint16 level) {
  Uber_Site(0x5D8E6, level);
}

uint8 Uber_LoadLevelXScreen(uint8 entrance, uint8 screen) {
  // (A: the low byte of Mario's X the game's LDA $05D750,x : STA $94 left)
  return Uber_Site(0x5D971, entrance | (uint8)player_xpos << 8) == 0x5D975 ? (uint8)g_uber_site_a : screen;
}

bool Uber_LoadLevelMidway(bool midway) {
  uint32 back = Uber_Site(0x5D9D7, ow_level_number_lo);
  midway = back == 0x5D9DE ? true : back == 0x5D9EC ? false : midway;
  if (midway && Uber_Site(0x5D9DE, 0x40) == 0x5D9EC)  // (A = $1EA2,x & #$40 there)
    midway = false;
  return midway;
}

uint8 Uber_LoadLevelScreenSet(bool vertical, uint8 screen) {
  if (vertical && Uber_Site(0x5DA03, screen) == 0x5DA07)
    return (uint8)g_uber_site_a;  // (the A $05DA07's STA $21 stores)
  if (!vertical)
    Uber_Site(0x5D9FC, screen);
  return screen;
}

int Uber_LoadLevelIntroTest(void) {
  uint32 back = Uber_Site(0x5DA1C, ow_level_number_lo);
  return back == 0x5DA24 ? 1 : back == 0x5DA20 ? 0 : -1;
}

void Uber_LoadLevelEntrance(uint8 *r1, uint8 *r2) {
  uint32 back = Uber_Site(0x5D9EC, *r1 | *r2 << 8);
  if (back)  // $05D9F0: AND #$1F : STA $01 with the A it left
    *r1 = back == 0x5D9F0 ? (uint8)g_uber_site_a : g_ram[1], *r2 = g_ram[2];
}

// LoadLevelDataObject, standard object 0x2D: the hack's custom object (its 2 more bytes at
// [$65]: $65-$67 = the ROM address of the C's level data pointer, $6B-$70 = its Map16
// pointers). True: done (the object ran, or its bytes were skipped).
bool Uber_LevelObject(void) {
  if (!g_uber_obj2d || !g_lunar_magic || !lunar_magic_FE || lunar_magic_FE > 512)
    return false;
  uint16 lvl = lunar_magic_FE - 1;
  int layer = misc_current_layer_being_processed & 1;
  MemBlk blk = layer ? kLevelData_Layer2(lvl) : kLevelData_Layer1(lvl);
  const uint8 *p = ptr_layer1_data;
  if (p < blk.ptr || p + 2 > blk.ptr + blk.size)
    return false;  // other data (an entrance scene, Chocolate Island 2)
  uint32 rom = RomLong((layer ? 0x5E600 : 0x5E000) + 3 * lvl);
  if ((rom & 0xFFFF) + (uint32)(p - blk.ptr) > 0xFFFF)  // not in one bank: not the hack's data
    return false;
  uint16 at = (uint16)(rom + (p - blk.ptr));
  g_ram[0x65] = (uint8)at, g_ram[0x66] = at >> 8, g_ram[0x67] = rom >> 16;
  uint16 m16 = (uint16)(ptr_lo_map16_data - g_ram);
  g_ram[0x6B] = g_ram[0x6E] = (uint8)m16, g_ram[0x6C] = g_ram[0x6F] = m16 >> 8;
  g_ram[0x6D] = 0x7E, g_ram[0x70] = 0x7F;
  uint16 moved = 2;  // not run (UberASM off, or it failed): its bytes skipped
  if (Uber_Site(0xDA415, blocks_object_number) == 0xDA414) {
    uint16 now = g_ram[0x65] | g_ram[0x66] << 8;
    if ((uint16)(now - at) <= 16)
      moved = now - at;
  }
  ptr_layer1_data = p + moved;
  return true;
}

// DamagePlayer_Hurt after the wall-walk part ($00F5D5): the hack's code there, then the
// routine's end where it went on. True: done.
bool Uber_Hurt(void) {
  uint32 back = Uber_Site(0xF5D5, 0);
  if (!back)
    return false;
  if (back == 0xF61D) {
    DamagePlayer_SetHurtAnimationTimer((uint8)g_uber_site_a);
  } else if (back == 0xF606) {
    DamagePlayer_Kill();
  } else if (back == 0xF60F) {  // drmario's health at 0: the death without the music
    misc_music_register_backup = 0xFF, player_current_state = 9, player_spin_jump_flag = 0;
    DamagePlayer_SetHurtAnimationTimer(0x30);
  } else if (back == 0xF622) {
    DamagePlayer_00F622();
  } else if (back == 0xF623) {  // drmario's BCS into STZ $1407's operand: ORA [$14] : STZ $188A
    g_ram[0x188A] = 0;
  }  // else an RTL (its own end, or $00F628's)
  return true;
}

// The dragon coin object at level load ($0DB2D7): -1 the game's way, 0 no coin, 1 drawn
// without the item memory test, 2 drawn after it.
int Uber_YoshiCoinObject(void) {
  if (!g_uber_active)
    return -1;
  uint16 m16 = (uint16)(ptr_lo_map16_data - g_ram);
  g_ram[0x6B] = g_ram[0x6E] = (uint8)m16, g_ram[0x6C] = g_ram[0x6F] = m16 >> 8;
  g_ram[0x6D] = 0x7E, g_ram[0x70] = 0x7F;
  uint32 back = Uber_Site(0xDB2D7, ow_level_number_lo);
  if (!back)
    return -1;
  ptr_lo_map16_data = g_ram + (g_ram[0x6B] | g_ram[0x6C] << 8);  // (jump steps it)
  return back == 0xDB322 ? 1 : back == 0xDB2E0 ? 2 : 0;
}

int Uber_MidwayBar(void) {
  uint32 back = Uber_Site(0xDA691, ow_level_number_lo);
  if (back == 0xDA695)  // the game's AND #$40 : BNE with the A it left, then LDA $13CE : BNE
    return !(g_uber_site_a & 0x40) && !flag_got_midpoint;
  return back == 0xDA69E ? 1 : back == 0xDA6B0 ? 0 : -1;
}

bool Uber_PauseExit(bool exit) {
  uint32 back = Uber_Site(0xA261, 0);
  return back == 0xA269 ? true : back == 0xA289 ? false : exit;
}

// snes.c: the APU ports while the hack's code runs. With the C sound player (no SPC700), a
// write of $FF to port 1 (the game's sound driver: go to the IPL loader, an upload begins)
// makes the IPL loader's answers come from here ($BBAA, then each port 0 value echoed), so
// the code's handshakes end at once and the block is dropped. True: the write is taken
// here. With AddmusicK's SPC700 (smw_amk.c) nothing changes.
bool Uber_ApuWrite(int port, uint8 val) {
  if (!g_use_my_apu_code)
    return false;
  if (!g_uber_apu && port == 1 && val == 0xFF) {
    g_uber_apu = 1, g_uber_ipl[0] = 0xAA, g_uber_ipl[1] = 0xBB;
    return true;
  }
  if (g_uber_apu) {
    if (port == 0)
      g_uber_ipl[0] = val, g_uber_ipl[1] = 0;
    return true;
  }
  return false;
}

uint8 Uber_ApuRead(int port) {
  return g_uber_apu && port < 2 ? g_uber_ipl[port] : 0;
}

// The hack's own SRAM file: <battery save's folder>/<title>.hack.srm, the whole SRAM as the
// hack's code has it (the first 2 KB its own, not the C game's save files).
const char *RtlSramDir(void);  // common_rtl.c

static bool SramPath(char *buf, size_t n) {
  return g_rtl_game_info && snprintf(buf, n, "%s/%s.hack.srm", RtlSramDir(), g_rtl_game_info->title) < (int)n;
}

void Uber_ReadSram(void) {
  char path[256];
  if (!g_uber_active || !g_uber_sram || !SramPath(path, sizeof(path)))
    return;
  memset(g_uber_own_low, 0, sizeof(g_uber_own_low));
  memset(g_uber_sram, 0, g_uber_sram_size);
  FILE *f = fopen(path, "rb");
  if (!f)
    return;
  size_t low = g_uber_sram_size < sizeof(g_uber_own_low) ? g_uber_sram_size : sizeof(g_uber_own_low);
  size_t got = fread(g_uber_own_low, 1, low, f);
  if (got == low && g_uber_sram_size > low)
    got += fread(g_uber_sram + low, 1, g_uber_sram_size - low, f);
  fclose(f);
}

static void WriteSram(void) {
  char path[256];
  if (!g_uber_sram || !SramPath(path, sizeof(path)))
    return;
  FILE *f = fopen(path, "wb");
  if (!f) {
    fprintf(stderr, "Unable to write %s\n", path);
    return;
  }
  size_t low = g_uber_sram_size < sizeof(g_uber_own_low) ? g_uber_sram_size : sizeof(g_uber_own_low);
  fwrite(g_uber_own_low, 1, low, f);
  if (g_uber_sram_size > low)
    fwrite(g_uber_sram + low, 1, g_uber_sram_size - low, f);
  fclose(f);
}

// Runs the hack's save code from target (call 3: JSL'd, else until it leaves from..to), with
// X = x, on its own SRAM.
static bool RunSaveCode(int slot, uint32 target, int call, uint32 from, uint32 to, uint16 x, const char *name) {
  UberCall uc = {
    .target = target, .m = 1, .x = 1, .xr = x, .db = 0, .call = call, .own_from = from, .own_to = to,
    .max_steps = kStepsInit, .own_sram = true, .name = name,
  };
  uint32 saved_called = g_uber_called, saved_last = g_uber_last_return;
  bool saved_ran = g_uber_ran_game_mode;
  bool ok = RunCode(slot, &uc, NULL);
  g_uber_called = saved_called, g_uber_last_return = saved_last, g_uber_ran_game_mode = saved_ran;
  return ok;
}

// SaveGame ($009BC9, called with JSL): the hack's version of the routine, after the C game
// saved its own files. Its SRAM goes to its file (also a header's SRAM beyond 2 KB without
// own save code: what the hack's code put there).
bool Uber_OwnSaveBuffer(void) {
  return g_uber_active && g_uber_save_code && RomByte(0xA19B) == 0xA2 && RomByte(0xA19C) == 0x1E;
}

// InitializeSaveData ($009F06): SRAM Plus sets up the game's working RAM there, not the save
// buffer: STZ $1EA1,x / STA $1EA2,y / STA $1F11,x for the game's $1F48 / $1F49 / $1FB8 (and
// Lunar Magic's start data at $05DD80 to $1EA2 too). Where the three operands move the buffer
// by the same amount, without overlapping it: that place's RAM, else NULL (the buffer).
uint8 *Uber_InitSaveDataTo(void) {
  if (!g_uber_active || RomByte(0x9F08) != 0x9E || RomByte(0x9F16) != 0x99 || RomByte(0x9F22) != 0x9D)
    return NULL;
  uint16 to = (RomByte(0x9F09) | RomByte(0x9F0A) << 8) + 1;
  if (to == 0x1F49 || (uint16)(to - 0x1F49 + 141) < 2 * 141 || to < 0x100 || to > 0x1FFF - 141 ||
      (RomByte(0x9F17) | RomByte(0x9F18) << 8) != to || (RomByte(0x9F23) | RomByte(0x9F24) << 8) != to + 111)
    return NULL;
  return g_ram + to;
}

void Uber_SaveGame(void) {
  if (!g_uber_active || !g_uber_sram)
    return;
  if (g_uber_save_code)
    RunSaveCode(kUberSlotSave, kSaveFrom, 3, 0, 0, 0, "save");
  WriteSram();
}

// The file select ($009CEF: STX $010A : JSR $9DB5 (finds the file) : the load, to $009D22):
// the hack's code there loads its own data (SRAM Plus: the RAM it saves, or its defaults for
// a new file; the Retry System's), from its SRAM. Not what follows (a JSL at $009D24 in
// several hacks skips the player select: the C game's menu). The game mode and stripe image
// SRAM Plus sets on its way out are the C game's to set.
void Uber_LoadFile(uint8 file) {
  if (!g_uber_active || !g_uber_save_code)
    return;
  uint8 mode0 = g_ram[0x100], mode1 = g_ram[0x101], stripe = g_ram[0x12];
  RunSaveCode(kUberSlotLoad, 0x9CEF, 0, 0x9CEF, 0x9D22, file, "file load");
  g_ram[0x100] = mode0, g_ram[0x101] = mode1, g_ram[0x12] = stripe;
}

// Erase file ($009B3D: CPX #$03 with the cursor on END, then the loop over $0DDE's files, to
// $009B6A): the hack's erase on its SRAM (SRAM Plus: $DEAD over a file's mark). $0DDE (which
// files) is the C game's to go through after.
void Uber_EraseFiles(void) {
  if (!g_uber_active || !g_uber_save_code)
    return;
  uint8 which = g_ram[0xDDE];
  RunSaveCode(kUberSlotErase, 0x9B3D, 0, 0x9B3D, 0x9B6A, 3, "erase file");
  g_ram[0xDDE] = which;
  WriteSram();
}

int Uber_IrqLine(void) {
  return g_snes->vIrqEnabled ? g_snes->vTimer : -1;
}

bool Uber_StatusBar(void) {
  if (!g_uber_active || !g_uber_hook_on[kUber_Count + kUberR_StatusBar])
    return false;
#ifdef SMW_CHEATS
  if (SMW_CHEAT_ON(kSmwCheat_InfiniteTime))
    g_ram[0xF30] = 40;  // the timer's frame count: the game's code doesn't reach a tick
#endif
  if (!Uber_Routine(kUberR_StatusBar))
    return false;
#ifdef SMW_LUIGI
  // The game's MARIO where the game puts it (a hack's layout may differ): LUIGI.
  static const uint8 kMario[5] = { 0x30, 0x31, 0x32, 0x33, 0x34 };
  if (SmwPlayerLook() && !memcmp(misc_status_bar_tilemap, kMario, 5))
    for (int i = 0; i < 5; i++)
      misc_status_bar_tilemap[i] = 0x40 + i;
#endif
  return true;
}

// ---------------------------------------------------------------------------------------
// The "no more sprite tile limits" patch (34 of the survey's 72 folders; the development notes
// 2026-12-07): at $0180D2 (the game's PHX ... LDA $07F000,x : PLX : STA $15EA,x, a sprite's
// OAM slot from the sprite memory setting's table) it writes BRA $0D : NOP x13 : JSL. Its
// routine (X = the sprite) looks for the next free OAM slot (Y = $F0 there) behind the ones
// the sprites before it used, from the top, in a straight chain of LDA $03xx : CMP #$F0 :
// BEQ : LDA #slot : JMP store (Yoshi: $28; boss rooms and $13F9 start lower; older versions
// only with sprite memory $10, else the game's table; JUMP½ per level). Some 230-300
// instructions long, run for every live sprite every frame, so most of a chain each time:
// the 65816 emulation would cost ~100-600 instructions per frame. So the routine runs here
// from its own instructions decoded once at load (OamDecode: the loads, compares, branches
// and the store these routines are made of, with their RAM/ROM addresses checked), stepped
// by a small C loop (OamFast) without cpu.c's per-instruction work; a routine with anything
// else runs emulated (RunCode). SMW_UBER_OAM_CHECK=1 (PC tools): both, the results compared;
// SMW_UBER_OAM_EMULATE=1: always emulated.
enum {
  kOamOps = 1024,
  kOam_LdaImm = 1, kOam_LdaMem, kOam_LdaIdx, kOam_LdxMem, kOam_CmpImm, kOam_CmpMem, kOam_CmpIdx,
  kOam_AdcImm, kOam_AdcMem, kOam_AdcIdx, kOam_StaMem, kOam_StaIdx, kOam_Beq, kOam_Bne, kOam_Bcc,
  kOam_Bcs, kOam_Bpl, kOam_Bmi, kOam_Jmp, kOam_Phx, kOam_Plx, kOam_Txa, kOam_Tax, kOam_Clc,
  kOam_Sec, kOam_Nop, kOam_Rtl,
  // (and Y, for the sprite loop's hook after each sprite: Uber_OamLoop)
  kOam_LdyImm, kOam_LdyMem, kOam_CpyImm, kOam_CpyMem, kOam_StyMem, kOam_LdaIdy, kOam_CmpIdy,
  kOam_Iny, kOam_Dey, kOam_Inx, kOam_Dex, kOam_Tay, kOam_Tya, kOam_Exit,
};
typedef struct OamOp {
  uint8 kind, imm;
  uint16 next, target;  // the next op / the branch's (indices)
  uint32 addr;          // a memory operand (24-bit; indexed: plus X)
  uint32 pc;
} OamOp;
static OamOp *g_oam_ops;     // the routine decoded, or NULL (then emulated)
static int g_oam_entry;
static uint8 g_oam_fixed;    // bit 0: the net door's hook ($01BB33), bit 1: Lakitu's line ($02E6EC),
                             // bit 2: a carried Hammer Bro's ($02DB82)
static OamOp *g_oam_after_ops;  // $0180B2's code decoded, or NULL (then emulated)
static int g_oam_after_entry;
static uint8 g_oam_left[16], g_oam_nleft;  // what $01808F's code left pushed, for $0180BE's

// Which memory a 24-bit address reads (the data bank's $01 or bank 0 already in it): 1 = WRAM,
// 2 = ROM, 0 = anything else (I/O, open bus: emulated).
static int OamRegion(uint32 a) {
  uint8 bank = a >> 16;
  if ((bank & 0xfe) == 0x7e)
    return 1;
  if (!(bank & 0x40) && (a & 0xffff) < 0x2000)
    return 1;
  if (a & 0x8000)
    return 2;
  return 0;
}

static inline uint8 OamRead(uint32 a) {
  uint8 bank = a >> 16;
  if ((bank & 0xfe) == 0x7e)
    return g_ram[(bank & 1) << 16 | (a & 0xffff)];
  if ((a & 0xffff) < 0x2000)
    return g_ram[a & 0x1fff];
  return RomByte(a);
}

static int OamLen(uint8 op) {
  switch (op) {
  case 0x4C: case 0xAD: case 0xAE: case 0xCD: case 0x6D: case 0x8D: case 0xBD: case 0xB9: case 0xDD:
  case 0x7D: case 0x9D: case 0xAC: case 0xCC: case 0x8C: case 0xD9:
    return 3;
  case 0xAF: case 0xBF: case 0xCF: case 0xDF: case 0x6F: case 0x7F: case 0x8F: case 0x9F: case 0x5C:
    return 4;
  case 0xDA: case 0xFA: case 0x8A: case 0xAA: case 0x18: case 0x38: case 0xEA: case 0x6B: case 0xC8:
  case 0x88: case 0xE8: case 0xCA: case 0xA8: case 0x98:
    return 1;
  }
  return 2;
}

// Decodes the routine at entry (8-bit A and X, D = 0, DB = $01, as the game's call): every
// instruction its branches reach. jml: it ends with a JML back into the game's code (else an
// RTL). NULL: something OamRun doesn't do.
static OamOp *OamDecode(uint32 entry, bool jml, int *entry_i) {
  uint32 pcs[kOamOps], work[64];
  int n = 0, nw = 0;
  work[nw++] = entry;
  while (nw) {
    uint32 a = work[--nw];
    for (;;) {
      bool seen = false;
      for (int i = 0; i < n && !seen; i++)
        seen = pcs[i] == a;
      if (seen)
        break;
      if (n == kOamOps || (a & 0xffff) < 0x8000)
        return NULL;
      pcs[n++] = a;
      uint8 op = RomByte(a);
      uint32 next = (a & 0xff0000) | ((a + OamLen(op)) & 0xffff);
      if (op == 0xF0 || op == 0xD0 || op == 0x90 || op == 0xB0 || op == 0x10 || op == 0x30 || op == 0x80) {
        if (nw == 64)
          return NULL;
        work[nw++] = (a & 0xff0000) | ((a + 2 + (int8)RomByte(a + 1)) & 0xffff);
        if (op == 0x80)
          break;
      } else if (op == 0x4C) {
        a = (a & 0xff0000) | RomByte(a + 1) | RomByte(a + 2) << 8;
        continue;
      } else if (op == 0x5C) {  // JML: back into the game's code (the end), or on in the hack's
        if (InGameCode(RomLong(a + 1)))
          break;
        a = RomLong(a + 1);
        continue;
      } else if (op == 0x6B) {
        break;
      }
      a = next;
    }
  }
  OamOp *ops = calloc(n, sizeof(OamOp));
  if (!ops)
    return NULL;
  for (int i = 0; i < n; i++) {
    uint32 a = pcs[i];
    OamOp *o = &ops[i];
    o->pc = a;
    uint8 op = RomByte(a), b1 = RomByte(a + 1);
    uint32 abs = 0x010000 | b1 | RomByte(a + 2) << 8, lng = abs & 0xffff | RomByte(a + 3) << 16;
    int len = 2, kind = 0, mode = 0;  // mode 1: abs/long/dp read, 2: indexed read, 3: write, 4: indexed write
    switch (op) {
    case 0xA9: kind = kOam_LdaImm; break;
    case 0xC9: kind = kOam_CmpImm; break;
    case 0x69: kind = kOam_AdcImm; break;
    case 0xA5: kind = kOam_LdaMem, o->addr = b1, mode = 1; break;
    case 0xC5: kind = kOam_CmpMem, o->addr = b1, mode = 1; break;
    case 0x65: kind = kOam_AdcMem, o->addr = b1, mode = 1; break;
    case 0xB5: kind = kOam_LdaIdx, o->addr = b1, mode = 2; break;  // dp,x: within bank 0 (D = 0)
    case 0xD5: kind = kOam_CmpIdx, o->addr = b1, mode = 2; break;
    case 0x75: kind = kOam_AdcIdx, o->addr = b1, mode = 2; break;
    case 0x85: kind = kOam_StaMem, o->addr = b1, mode = 3; break;
    case 0x95: kind = kOam_StaIdx, o->addr = b1, mode = 4; break;
    case 0xAD: kind = kOam_LdaMem, o->addr = abs, mode = 1, len = 3; break;
    case 0xAE: kind = kOam_LdxMem, o->addr = abs, mode = 1, len = 3; break;
    case 0xCD: kind = kOam_CmpMem, o->addr = abs, mode = 1, len = 3; break;
    case 0x6D: kind = kOam_AdcMem, o->addr = abs, mode = 1, len = 3; break;
    case 0xBD: kind = kOam_LdaIdx, o->addr = abs, mode = 2, len = 3; break;
    case 0xDD: kind = kOam_CmpIdx, o->addr = abs, mode = 2, len = 3; break;
    case 0x7D: kind = kOam_AdcIdx, o->addr = abs, mode = 2, len = 3; break;
    case 0x8D: kind = kOam_StaMem, o->addr = abs, mode = 3, len = 3; break;
    case 0x9D: kind = kOam_StaIdx, o->addr = abs, mode = 4, len = 3; break;
    case 0xAF: kind = kOam_LdaMem, o->addr = lng, mode = 1, len = 4; break;
    case 0xCF: kind = kOam_CmpMem, o->addr = lng, mode = 1, len = 4; break;
    case 0x6F: kind = kOam_AdcMem, o->addr = lng, mode = 1, len = 4; break;
    case 0xBF: kind = kOam_LdaIdx, o->addr = lng, mode = 2, len = 4; break;
    case 0xDF: kind = kOam_CmpIdx, o->addr = lng, mode = 2, len = 4; break;
    case 0x7F: kind = kOam_AdcIdx, o->addr = lng, mode = 2, len = 4; break;
    case 0x8F: kind = kOam_StaMem, o->addr = lng, mode = 3, len = 4; break;
    case 0x9F: kind = kOam_StaIdx, o->addr = lng, mode = 4, len = 4; break;
    case 0xF0: kind = kOam_Beq; break;
    case 0xD0: kind = kOam_Bne; break;
    case 0x90: kind = kOam_Bcc; break;
    case 0xB0: kind = kOam_Bcs; break;
    case 0x10: kind = kOam_Bpl; break;
    case 0x30: kind = kOam_Bmi; break;
    case 0x80: kind = kOam_Jmp; break;
    case 0x4C: kind = kOam_Jmp, len = 3; break;
    case 0xDA: kind = kOam_Phx, len = 1; break;
    case 0xFA: kind = kOam_Plx, len = 1; break;
    case 0x8A: kind = kOam_Txa, len = 1; break;
    case 0xAA: kind = kOam_Tax, len = 1; break;
    case 0x18: kind = kOam_Clc, len = 1; break;
    case 0x38: kind = kOam_Sec, len = 1; break;
    case 0xEA: kind = kOam_Nop, len = 1; break;
    case 0x6B: kind = jml ? 0 : kOam_Rtl, len = 1; break;
    case 0xA0: kind = kOam_LdyImm; break;
    case 0xC0: kind = kOam_CpyImm; break;
    case 0xA4: kind = kOam_LdyMem, o->addr = b1, mode = 1; break;
    case 0xC4: kind = kOam_CpyMem, o->addr = b1, mode = 1; break;
    case 0x84: kind = kOam_StyMem, o->addr = b1, mode = 3; break;
    case 0xAC: kind = kOam_LdyMem, o->addr = abs, mode = 1, len = 3; break;
    case 0xCC: kind = kOam_CpyMem, o->addr = abs, mode = 1, len = 3; break;
    case 0x8C: kind = kOam_StyMem, o->addr = abs, mode = 3, len = 3; break;
    case 0xB9: kind = kOam_LdaIdy, o->addr = abs, mode = 2, len = 3; break;
    case 0xD9: kind = kOam_CmpIdy, o->addr = abs, mode = 2, len = 3; break;
    case 0xC8: kind = kOam_Iny, len = 1; break;
    case 0x88: kind = kOam_Dey, len = 1; break;
    case 0xE8: kind = kOam_Inx, len = 1; break;
    case 0xCA: kind = kOam_Dex, len = 1; break;
    case 0xA8: kind = kOam_Tay, len = 1; break;
    case 0x98: kind = kOam_Tya, len = 1; break;
    case 0x5C:  // JML: into the game's code (the end, o->addr) or on in the hack's
      kind = !InGameCode(lng) ? kOam_Jmp : jml ? kOam_Exit : 0, o->addr = lng & 0x7fffff, len = 4;
      break;
    }
    o->kind = kind, o->imm = b1;
    // Memory: WRAM or ROM (an indexed one for every X), writes to low WRAM only.
    bool ok = kind != 0;
    if (mode == 1)
      ok = OamRegion(o->addr) != 0;
    else if (mode == 2)
      ok = OamRegion(o->addr) != 0 && OamRegion(o->addr) == OamRegion(o->addr + 0xff) &&
           (o->addr >> 16) == ((o->addr + 0xff) >> 16);
    else if (mode >= 3)
      ok = OamRegion(o->addr) == 1 && !((o->addr >> 16) & 0x7e) && (o->addr & 0xffff) + 0xff < 0x2000;
    if (!ok) {
      free(ops);
      return NULL;
    }
    uint32 next = (a & 0xff0000) | ((a + len) & 0xffff), target = 0;
    if (kind >= kOam_Beq && kind <= kOam_Jmp)
      target = op == 0x4C ? (a & 0xff0000) | b1 | RomByte(a + 2) << 8 : op == 0x5C ? lng :
               (a & 0xff0000) | ((a + 2 + (int8)b1) & 0xffff);
    o->next = o->target = 0xffff;
    for (int j = 0; j < n; j++) {
      if (pcs[j] == next)
        o->next = j;
      if (pcs[j] == target)
        o->target = j;
    }
  }
  for (int j = 0; j < n; j++)
    if (pcs[j] == entry)
      *entry_i = j;
  return ops;
}

// A decoded routine (X = *xio). 1: its RTL, 2: its JML back into the game (*back; X in *xio);
// 0: it ran too long (an endless loop: not one of these routines) or its stack didn't match.
static int OamRun(const OamOp *ops, int entry, uint8 *xio, uint32 *back) {
  uint8 a = 0, x = *xio, y = 0, z = 0, n = 0, c = 0, stack[16];
  int sp = 0, i = entry;
  for (int step = 0; step < 4096; step++) {
    const OamOp *o = &ops[i];
    uint8 v;
    int next = o->next;
    switch (o->kind) {
    case kOam_LdaImm: a = o->imm; z = a == 0, n = a >> 7; break;
    case kOam_LdaMem: a = OamRead(o->addr); z = a == 0, n = a >> 7; break;
    case kOam_LdaIdx: a = OamRead(o->addr + x); z = a == 0, n = a >> 7; break;
    case kOam_LdxMem: x = OamRead(o->addr); z = x == 0, n = x >> 7; break;
    case kOam_CmpImm: v = o->imm; goto cmp;
    case kOam_CmpMem: v = OamRead(o->addr); goto cmp;
    case kOam_CmpIdx: v = OamRead(o->addr + x);
    cmp: c = a >= v, z = a == v, n = (uint8)(a - v) >> 7; break;
    case kOam_AdcImm: v = o->imm; goto adc;
    case kOam_AdcMem: v = OamRead(o->addr); goto adc;
    case kOam_AdcIdx: v = OamRead(o->addr + x);
    adc: { unsigned r = a + v + c; c = r > 0xff, a = (uint8)r, z = a == 0, n = a >> 7; break; }
    case kOam_StaMem: g_ram[o->addr & 0x1fff] = a; break;
    case kOam_StaIdx: g_ram[(o->addr & 0xffff) + x] = a; break;
    case kOam_Beq: if (z) next = o->target; break;
    case kOam_Bne: if (!z) next = o->target; break;
    case kOam_Bcc: if (!c) next = o->target; break;
    case kOam_Bcs: if (c) next = o->target; break;
    case kOam_Bpl: if (!n) next = o->target; break;
    case kOam_Bmi: if (n) next = o->target; break;
    case kOam_Jmp: next = o->target; break;
    case kOam_Phx: if (sp == 16) return false; stack[sp++] = x; break;
    case kOam_Plx: if (sp == 0) return false; x = stack[--sp]; z = x == 0, n = x >> 7; break;
    case kOam_Txa: a = x; z = a == 0, n = a >> 7; break;
    case kOam_Tax: x = a; z = x == 0, n = x >> 7; break;
    case kOam_Clc: c = 0; break;
    case kOam_Sec: c = 1; break;
    case kOam_Nop: break;
    case kOam_Rtl:
      g_oam_fast_steps += step + 1;
      return sp == 0;
    case kOam_LdyImm: y = o->imm; z = y == 0, n = y >> 7; break;
    case kOam_LdyMem: y = OamRead(o->addr); z = y == 0, n = y >> 7; break;
    case kOam_CpyImm: v = o->imm; goto cpy;
    case kOam_CpyMem: v = OamRead(o->addr);
    cpy: c = y >= v, z = y == v, n = (uint8)(y - v) >> 7; break;
    case kOam_StyMem: g_ram[o->addr & 0x1fff] = y; break;
    case kOam_LdaIdy: a = OamRead(o->addr + y); z = a == 0, n = a >> 7; break;
    case kOam_CmpIdy: v = OamRead(o->addr + y); goto cmp;
    case kOam_Iny: y++; z = y == 0, n = y >> 7; break;
    case kOam_Dey: y--; z = y == 0, n = y >> 7; break;
    case kOam_Inx: x++; z = x == 0, n = x >> 7; break;
    case kOam_Dex: x--; z = x == 0, n = x >> 7; break;
    case kOam_Tay: y = a; z = y == 0, n = y >> 7; break;
    case kOam_Tya: a = y; z = a == 0, n = a >> 7; break;
    case kOam_Exit:
      g_oam_after_steps += step + 1;
      *xio = x, *back = o->addr;
      return sp == 0 ? 2 : 0;
    }
    if (next == 0xffff)
      return 0;
    i = next;
  }
  return 0;
}

// The decoded slot routine for sprite k. False: it didn't return.
static bool OamFast(uint8 k) {
  uint32 back;
  return OamRun(g_oam_ops, g_oam_entry, &k, &back) == 1;
}

static bool OamEmulated(uint8 k) {
  int slot = kUber_Count + kUberR_OamSlot;
  UberCall uc = {
    .target = 0x180D2, .m = 1, .x = 1, .db = 1, .xr = k, .max_steps = kStepsFrame, .per_frame = true,
    .own_from = 0x180D2, .own_to = 0x180E5, .name = kUberRoutines[kUberR_OamSlot].name,
  };
  uint32 saved_called = g_uber_called, saved_last = g_uber_last_return;
  bool saved_ran = g_uber_ran_game_mode;
  bool ok = RunCode(slot, &uc, NULL);
  if (ok && g_uber_last_return != 0x180E5)
    ReportReturn(slot, uc.name, g_uber_last_return, 0x180E5);
  g_uber_called = saved_called, g_uber_last_return = saved_last, g_uber_ran_game_mode = saved_ran;
  return ok;
}

bool Uber_OamSlot(uint8 k) {
  int slot = kUber_Count + kUberR_OamSlot;
  if (!g_uber_hook_on[slot] || g_uber_paused[slot])
    return false;
  if (!g_oam_ops || g_oam_emulate) {
    OamEmulated(k);
    return true;  // ran (or failed partway: off until the next level, as other routines)
  }
  if (g_oam_check) {  // PC tools: the decoded routine against the emulated one, same RAM
    static uint8 before[0x2000], fast[0x2000];
    memcpy(before, g_ram, sizeof(before));
    bool ok = OamFast(k);
    memcpy(fast, g_ram, sizeof(fast));
    memcpy(g_ram, before, sizeof(before));
    OamEmulated(k);
    int diff = -1;  // (the emulated run's stack, $0100-$01FF, not compared)
    for (int i = 0; i < (int)sizeof(fast) && diff < 0; i++)
      if (fast[i] != g_ram[i] && (i >> 8) != 1)
        diff = i;
    if (!ok || diff >= 0) {
      if (g_oam_check_bad++ < 20)
        fprintf(stderr, "[uber] OAM slot check: sprite %d differs (fast %s, at $%04x: %02x vs %02x)\n", k,
                ok ? "ok" : "failed", diff, diff >= 0 ? fast[diff] : 0, diff >= 0 ? g_ram[diff] : 0);
    }
    g_oam_fast_calls++;
    return true;
  }
  g_oam_fast_calls++;
#ifdef UBER_PROFILE
  uint32 p0 = ApuProf_Ticks();
  uint64 s0 = g_oam_fast_steps;
  bool ok = OamFast(k);
  g_uber_prof_oam_ticks += ApuProf_Ticks() - p0;
  g_uber_prof_oam_steps += (uint32)(g_oam_fast_steps - s0);
  if (!ok) {
#else
  UberClock t0 = g_uber_stats ? ClockNow() : (UberClock){ 0, 0 };
  bool ok = OamFast(k);
  if (g_uber_stats) {
    UberClock t1 = ClockNow();
    g_oam_fast_ns += t1.ns - t0.ns, g_oam_fast_ins += t1.ins - t0.ins;
  }
  if (!ok) {
#endif
    if (g_uber_failures++ < 100)
      printf("UberASM: the sprite OAM slot routine didn't return (decoded, sprite %d); off until the next level.\n", k);
    g_uber_paused[slot] = true;
  }
  return true;
}

uint8 Uber_OamFixed(uint32 addr, uint8 k, uint8 v) {
  if (!g_uber_hook_on[kUber_Count + kUberR_OamSlot])
    return v;
  // The patch's hook there: LDA $15EA,x : LSR : LSR : STA $0F : LDA $15EA,x (the net door's
  // tiles from the slot the patch gave it, its sizes at $0420 + $0F) / LDA $15EA,x : CLC :
  // ADC #$08 : STA $15EA,x (Lakitu's line 2 tiles after the cloud's).
  if (addr == 0x1BB33 && (g_oam_fixed & 1))
    return spr_oamindex[k];
  if (addr == 0x2E6EC && (g_oam_fixed & 2))
    return spr_oamindex[k] + 8;
  // LDA $14E0,x : STA $14E0,y : LDA $15EA,x : CLC : ADC #$10 : STA $15EA,y (the Hammer Bro
  // its platform carries: 4 tiles after the platform's slot, not drawn over it).
  if (addr == 0x2DB82 && (g_oam_fixed & 4))
    return spr_oamindex[k] + 0x10;
  return v;
}

// The sprite loop's own hooks (ProcessNormalSprites): a hack's JML/JSL at $01808F (its start,
// after PHB : PHK : PLB), $0180B2 (after each sprite: DEX : BPL $0180A9) or $0180BE (its end).
// JUMP½'s sprite tile patch: at the start $58 = the first OAM entry its slot routine gives
// ($28, Yoshi $30), after each sprite the next free entries from there (a search of loads and
// compares: decoded, as the slot routine, since it runs for every sprite), STY $58. Others
// (jump, dram2, 2kaizo2learn, JUMP½): $5B bit 7 cleared while the sprites run where $190E bit 6
// says, its old value pushed at the start and pulled at the end (kept here in between: other
// runs use the stack meanwhile). Returns where the game's code goes on (0: not hooked, or
// somewhere the C doesn't go on from: reported), *x: X there.
static uint32 OamLoopBack(int h, uint32 back) {
  static const uint32 kBack[3][7] = {
    { 0x18095, 0x18098, 0x1809B, 0x1809E, 0x180A4, 0x180A7 },  // (each instruction to LDX #$0B)
    { 0x180A9, 0x180B5, 0x180B8 },
    { 0x180C3, 0x180C9 },
  };
  for (int i = 0; i < 7 && kBack[h][i]; i++)
    if (back == kBack[h][i])
      return back;
  ReportReturn(kUber_Count + kUberR_OamSlot, "sprite loop", back, kBack[h][0]);
  return 0;
}

static uint32 OamLoopEmulated(int h, uint32 site, uint8 *x) {
  int slot = kUber_Count + kUberR_OamSlot;
  UberCall uc = {
    .target = site, .m = 1, .x = 1, .db = 1, .xr = *x, .max_steps = kStepsFrame, .per_frame = true,
    .own_from = site, .own_to = site + 4, .name = "sprite loop",
  };
  uint8 left[16], nleft = g_oam_nleft;
  if (h == 0)  // back with its pushes for the end's code
    uc.left_from = 0x18093, uc.left_to = 0x180A9;
  if (h == 2)
    memcpy(left, g_oam_left, nleft), uc.push_bytes = left, uc.npush_bytes = nleft, g_oam_nleft = 0;
  uint32 saved_called = g_uber_called, saved_last = g_uber_last_return;
  bool saved_ran = g_uber_ran_game_mode;
  uint32 back = 0;
  if (RunCode(slot, &uc, NULL)) {
    back = g_uber_last_return, *x = (uint8)g_uber_last_x;
    if (h == 0)
      memcpy(g_oam_left, g_uber_left, g_uber_nleft), g_oam_nleft = g_uber_nleft;
  }
  g_uber_called = saved_called, g_uber_last_return = saved_last, g_uber_ran_game_mode = saved_ran;
  return back;
}

uint32 Uber_OamLoop(uint32 site, uint8 *x) {
  int h = site == 0x1808F ? 0 : site == 0x180B2 ? 1 : 2;
  int slot = kUber_Count + kUberR_OamSlot;
  if (!(g_oam_loop >> h & 1) || (g_uber_paused[slot] && !(h == 2 && g_oam_nleft)))
    return 0;
  if (h == 0)
    g_oam_nleft = 0;
  if (h != 1 || !g_oam_after_ops || g_oam_emulate) {
    uint32 back = OamLoopEmulated(h, site, x);
    return back ? OamLoopBack(h, back) : 0;
  }
  uint8 xf = *x;
  uint32 back = 0;
  g_oam_after_calls++;
  if (g_oam_check) {  // PC tools: the decoded code against the emulated code, same RAM
    static uint8 before[0x2000], fast[0x2000];
    memcpy(before, g_ram, sizeof(before));
    int r = OamRun(g_oam_after_ops, g_oam_after_entry, &xf, &back);
    memcpy(fast, g_ram, sizeof(fast));
    memcpy(g_ram, before, sizeof(before));
    uint8 xe = *x;
    uint32 be = OamLoopEmulated(h, site, &xe);
    int diff = -1;  // (the emulated run's stack, $0100-$01FF, not compared)
    for (int i = 0; i < (int)sizeof(fast) && diff < 0; i++)
      if (fast[i] != g_ram[i] && (i >> 8) != 1)
        diff = i;
    if (r != 2 || diff >= 0 || be != back || xe != xf) {
      if (g_oam_check_bad++ < 20)
        fprintf(stderr, "[uber] sprite loop check: sprite %d differs (fast %d, back $%06x/$%06x, X %02x/%02x, at $%04x)\n",
                *x, r, (unsigned)back, (unsigned)be, xf, xe, diff);
    }
    *x = xe;
    return be ? OamLoopBack(h, be) : 0;
  }
#ifdef UBER_PROFILE
  uint32 p0 = ApuProf_Ticks();
  uint64 s0 = g_oam_after_steps;
#endif
  int r = OamRun(g_oam_after_ops, g_oam_after_entry, &xf, &back);
#ifdef UBER_PROFILE
  g_uber_prof_oam_ticks += ApuProf_Ticks() - p0;
  g_uber_prof_oam_steps += (uint32)(g_oam_after_steps - s0);
#endif
  if (r != 2) {
    if (g_uber_failures++ < 100)
      printf("UberASM: the sprite loop's code at $0180B2 didn't come back (decoded, sprite %d); off until the next level.\n", *x);
    g_uber_paused[slot] = true;
    return 0;
  }
  *x = xf;
  return OamLoopBack(h, back);
}

// At load: the patch there? Its routine decoded, its hooks at the fixed slots recognised.
// The sprite loop's hooks (Uber_OamLoop): a JML/JSL into the hack's banks there.
static bool OamInit(const char *roff) {
  free(g_oam_ops), g_oam_ops = NULL;
  free(g_oam_after_ops), g_oam_after_ops = NULL;
  g_oam_fixed = 0, g_oam_loop = 0, g_oam_nleft = 0;
  static const uint32 kLoopSites[3] = { 0x1808F, 0x180B2, 0x180BE };
  for (int h = 0; h < 3 && !(roff && *roff == '1'); h++) {
    uint32 site = kLoopSites[h];
    uint8 op = RomByte(site), bank = RomByte(site + 3) & 0x7f;
    if ((op == 0x5C || op == 0x22) && bank >= 0x0E && bank < 0x7E && !OffByEnv(roff, site))
      g_oam_loop |= 1 << h;
  }
  if ((g_oam_loop & 2) && RomByte(0x180B2) == 0x5C)
    g_oam_after_ops = OamDecode(RomLong(0x180B3), true, &g_oam_after_entry);
  if (g_oam_loop)
    printf("The hack's code in the sprite loop (%s%s%s) runs%s.\n", g_oam_loop & 1 ? " $01808F" : "",
           g_oam_loop & 2 ? " $0180B2" : "", g_oam_loop & 4 ? " $0180BE" : "",
           g_oam_after_ops ? " ($0180B2's decoded)" : "");
  static const uint8 kPatch[15] = { 0x80, 0x0D, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA };
  for (int i = 0; i < 15; i++)
    if (RomByte(0x180D2 + i) != kPatch[i])
      return false;
  if (RomByte(0x180E1) != 0x22 || (roff && *roff == '1') || OffByEnv(roff, 0x180D2))
    return false;
  uint32 target = RomLong(0x180E2);
  const char *env = getenv("SMW_UBER_OAM_EMULATE");
  g_oam_emulate = env && *env == '1';
  env = getenv("SMW_UBER_OAM_CHECK");
  g_oam_check = env && *env == '1';
  g_oam_ops = OamDecode(target, false, &g_oam_entry);
  bool decoded = g_oam_ops != NULL;
  static const uint8 kNetDoor[11] = { 0xBD, 0xEA, 0x15, 0x4A, 0x4A, 0x85, 0x0F, 0xBD, 0xEA, 0x15, 0x6B };
  static const uint8 kLakitu[10] = { 0xBD, 0xEA, 0x15, 0x18, 0x69, 0x08, 0x9D, 0xEA, 0x15, 0x6B };
  static const uint8 kHammerBro[16] = { 0xBD, 0xE0, 0x14, 0x99, 0xE0, 0x14, 0xBD, 0xEA, 0x15, 0x18, 0x69, 0x10,
                                        0x99, 0xEA, 0x15, 0x6B };
  for (int h = 0; h < 3; h++) {
    uint32 site = h == 2 ? 0x2DB82 : h ? 0x2E6EC : 0x1BB33;
    if (RomByte(site) != 0x22)
      continue;
    uint32 t = RomLong(site + 1);
    const uint8 *want = h == 2 ? kHammerBro : h ? kLakitu : kNetDoor;
    int len = h == 2 ? sizeof(kHammerBro) : h ? sizeof(kLakitu) : sizeof(kNetDoor);
    // (after the JSL: NOP, or at $02DB86 NOP : NOP / BRA +0 to $02DB88, the game's next)
    bool same = h == 2 ? (RomByte(site + 4) == 0xEA && RomByte(site + 5) == 0xEA) ||
                         (RomByte(site + 4) == 0x80 && RomByte(site + 5) == 0x00)
                       : RomByte(site + 4) == 0xEA && (h || (RomByte(0x1BBFD) == 0xA4 && RomByte(0x1BBFE) == 0x0F));
    for (int i = 0; i < len && same; i++)
      same = RomByte(t + i) == want[i];
    if (same)
      g_oam_fixed |= 1 << h;
    else
      printf("The hack's code at $%06x isn't the sprite tile patch's known one: the game's slot there.\n", (unsigned)site);
  }
  printf("The \"no more sprite tile limits\" patch ($0180D2, its routine at $%06x): it gives the sprites "
         "their OAM slots (%s).\n", (unsigned)target, decoded ? "decoded" : "emulated");
  return true;
}

#endif  // SMW_UBERASM
