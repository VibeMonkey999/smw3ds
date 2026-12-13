// UberASM in ROM hacks (SMW_UBERASM): see smw_uberasm.c.
#ifndef SMW_UBERASM_H_
#define SMW_UBERASM_H_

#include "types.h"

#ifdef SMW_UBERASM
#include <setjmp.h>
#include <stdbool.h>

// The places in the game where UberASM (UberASM Tool 1.x/2.0) jumps into the hack's code.
typedef enum UberHook {
  kUber_GlobalInit,  // $00804E: power-on (global init)
  kUber_GlobalMain,  // $00806B: main loop, before the game mode (global main, sprite code)
  kUber_Nmi,         // $008176: start of the NMI (global/game mode/level/overworld NMI)
  kUber_GameMode,    // $009322: before the game mode's routine (game mode init/main)
  kUber_LevelMain,   // $00A242: game mode 14, after the pause button (level main)
  kUber_LevelInit,   // $00A5EE: end of game mode 12 (level init)
  kUber_OwMain,      // $00A1C3: game mode 0E (overworld main)
  kUber_OwInit,      // $00A18F: end of game mode 0C (overworld init)
  kUber_StatusBar,   // $008E1A: start of the status bar update (status bar code)
  kUber_LevelLoad,   // $05808C: before the level data is loaded (level load)
  kUber_LevelEnd,    // $00A2EE: end of game mode 14 (UberASM 2's level end)
  kUber_Count
} UberHook;

// The game's routines a hack patched (a JML/JSL into its own code inside them): the C game
// runs the hack's version of the whole routine, emulated, instead of its own (death
// counters, level-name patches, custom status bars; the development notes 2026-12-05 "Hack patches").
typedef enum UberRoutine {
  kUberR_StatusBarInit,    // $008CFF: InitializeStatusBarTilemap (RTS)
  kUberR_StatusBarUpload,  // $008DAC: UploadStatusBarTilemap, in the NMI (RTS)
  kUberR_StatusBar,        // $008E1A: UpdateStatusBarCounters (RTS)
  kUberR_Stripe,           // $0085D2: LoadStripeImage (RTS)
  kUberR_Kill,             // $00F606: DamagePlayer_Kill (RTL)
  kUberR_PitFall,          // $00F60A: DamagePlayer_PitFall (RTL)
  kUberR_LifeCounter,      // $05DBF2: LoadOverworldLifeCounter (RTL)
  kUberR_LevelName,        // $03BB20: Lunar Magic's level names routine, A = level (RTL)
  kUberR_Layer3Init,       // $05BE8A: GameMode12_PrepareLevel_InitializeLayer3RAM (RTL)
  kUberR_OamSlot,          // $0180D2: a sprite's OAM slot ("no more sprite tile limits", Uber_OamSlot)
  kUberR_Presents,         // $009391: GameMode00_LoadNintendoPresents (RTS): a hack's own screen
  kUberR_PlayerDraw,       // $00E2BD: PlayerDraw (RTL), with its tile pointers at $00F636
  kUberR_PlayerUpload,     // $00A300: UploadPlayerGFX, in the NMI (RTS)
  kUberR_Rand,             // $01ACF9: GetRand, the random number routine (RTL; Uber_Rand)
  kUberR_Count
} UberRoutine;

extern bool g_uber_active;   // the loaded data's ROM has UberASM or patched routines: its code runs
extern bool g_uber_running;  // the hack's code runs now (cart.c: unmapped reads are open bus)
extern bool g_uber_off;      // set before the data loads: UberASM never runs (A/B tests)
// The sprite load status table (sprites_load_status, variables.h) and what the level load's
// clear at $02ABF2 clears (g_ram offset, bytes): $1938 and its first 64, or the 255-sprites
// patch's table at $7FAF00 and all 256 (Uber_Init).
extern uint32 g_spr_load_clear_at, g_spr_load_clear_n;

// Data loaded (SmwCpuInitialize): looks for UberASM's hooks in the ROM inside the data.
void Uber_Init(void);
// Other data about to be loaded (CHANGE ROM, 3DS): the hack's code stops, the cart no longer
// reads the old ROM, and the padded ROM copy is freed now, before the new hack is converted.
void Uber_ReleaseRom(void);
// The game frame's game mode part (SmwRunOneFrameOfGame_Internal, between Begin and End): the
// hack's code run there that waits for the NMI (LDA $10 : BEQ: its own frame loop) holds the
// frame, and one that reaches the main loop's end ($008075) ends the game mode part; both
// longjmp to jb (1: held, 2: the game mode part is over). While held (Uber_Holding), the next
// frames go on in its code (Uber_HoldResume, instead of the main loop; it returns when the
// code is back in the game: the rest of that frame's game mode part is left out, but where
// the global main ($00806B) held it: true, the game mode part goes on).
void Uber_FrameBegin(jmp_buf *jb);
void Uber_FrameEnd(void);
bool Uber_Holding(void);
bool Uber_HoldResume(void);
void Uber_HoldCancel(void);  // a save state loaded, a reset: the held code is dropped
// Power-on (SmwVectorReset): the hack's own code at $008023-$00804D (emulator checks, a warning
// screen, its own OAM clear routine) runs from $008023 to $00804E. 1: it ran (it built the
// routine at $7F8000: the C game doesn't); 0: not the hack's there (or it failed): the C
// game's; -1: it holds the frame (its own screen; Uber_PowerOnHeld: the reset goes on in it
// next frame, no game frame or NMI meanwhile).
int Uber_PowerOn(void);
bool Uber_PowerOnHeld(void);
// After the power-on: the routine at $7F8000 is the hack's own (not the game's): the C game's
// calls (ResetSpritesFunc) run it (Uber_OamClear: true, ran).
void Uber_OamClearInit(void);
bool Uber_OamClear(void);
// The C game reached hook h: runs the hack's code there on the emulated 65816 until it
// jumps back into the game. False: no UberASM there (or that hook was turned off).
bool Uber_Run(UberHook h);
bool Uber_RunA(UberHook h, uint16 a);  // the same, with A = a (else the game's usual A there)
// During the last Uber_Run(kUber_GameMode), UberASM 2 ran the game mode's routine (as C,
// SmwGameModeRoutine): the C caller must not run it again.
bool Uber_RanGameMode(void);
// Where the last Uber_Run's code jumped back to in the game (0: turned off, or none).
uint32 Uber_LastReturn(void);
// smw_00.c: the game mode's routine (kInitAndMainLoop_GameModePtrs).
void SmwGameModeRoutine(uint8 mode);
// The game mode's routine is the hack's (its pointer at $009329, or a JML/JSL into its code at
// the routine's start): runs it emulated. True: the C game's routine isn't to run.
bool Uber_GameModeRoutine(uint8 mode);
// During the last Uber_Run, the hack's code called the game's routine at addr (one the C
// game does itself, see kUberTraps): the C caller must not call it again.
bool Uber_Called(uint32 addr);
// The C game is about to run routine r: if the hack patched it, runs the hack's version
// (emulated, from the ROM) and returns true: the C caller skips its own.
bool Uber_Routine(UberRoutine r);
bool Uber_RoutineA(UberRoutine r, uint16 a);  // the same, with A = a (16-bit routines)
// The player's draw or upload (kUberR_PlayerDraw/Upload): Uber_Routine, but not for the
// port's own Luigi look in a 1-player game (the C game's Luigi).
bool Uber_PlayerGfx(UberRoutine r);
// The random number routine (kUberR_Rand): a hack's own (ysq, avsmw: from the PPU's H counter,
// with $148B/$148C free for its own use) runs emulated; its A (-1: the game's, as C).
int Uber_Rand(void);
// The C game is about to make the game's call(s) at site (smw_uberasm.c, kUberSites): if
// the hack changed them, runs what is there instead and returns true (the C skips them).
bool Uber_CallSite(uint32 site);
bool Uber_CallSiteV(uint32 site, uint16 v);  // the same, with the site's value (kUberSites' regs)
// After an Uber_CallSite that ran: where the code went on in the game (0: it failed).
uint32 Uber_SiteReturn(void);
// The hack's player select ($009DFA) is a 1-player game at once, no menu (a "no player
// select" patch; the C game does the same in GameMode0A_PlayerSelect).
bool Uber_NoPlayerSelect(void);
// Its game starts without the player select: that patch, or one at the file select ($009D24).
// The port's MARIO / LUIGI / 2 PLAYER GAME choice isn't there either (Mario only, smw_luigi.c).
bool Uber_SkipsPlayerSelect(void);
// After an Uber_CallSite that ran: A and X as the code left them there.
uint16 Uber_SiteA(void);
uint16 Uber_SiteX(void);
// After an Uber_CallSite that ran: the 2 bytes its code left pushed (a site with .pushed;
// the first pushed in the low byte).
uint16 Uber_SitePushed(void);
// Uber_CallSiteV, then where the code went on (0: not changed there, or it failed).
uint32 Uber_Site(uint32 site, uint16 v);
// LoadLevel's places a hack changed (the Retry System's checkpoints, smw_uberasm.c):
// a screen exit's screen ($05D7BD, $05D7D4: the screen whose exit is taken, returned); from
// the overworld ($05D842: the level to load, -2: through a screen exit, -1: the game's way);
// the level number known ($05D8E6); the main entrance's X screen ($05D971, returned); from
// the overworld, the midway entrance or not ($05D9D7/$05D9DE, midway: the game's answer); the
// entrance's screen $01 and $02 before $05D9EC (changed); the screen stored ($05D9FC, or
// $05DA03 in a vertical level: returned, for layer 2); the no-Yoshi intro's tileset test
// ($05DA1C: 1 made, 0 not, -1 the game's way); the intro's entrance ($05DAA3).
uint8 Uber_LoadLevelScreen(uint8 screen);
int Uber_LoadLevelFromOverworld(void);
void Uber_LoadLevelNumber(uint16 level);
uint8 Uber_LoadLevelXScreen(uint8 entrance, uint8 screen);
bool Uber_LoadLevelMidway(bool midway);
void Uber_LoadLevelEntrance(uint8 *r1, uint8 *r2);
uint8 Uber_LoadLevelScreenSet(bool vertical, uint8 screen);
int Uber_LoadLevelIntroTest(void);
// Level load, standard object 0x2D: a hack's custom object ($0DA415, 2 more bytes); true:
// done (the C game leaves it out).
bool Uber_LevelObject(void);
// DamagePlayer_Hurt after the wall-walk part: the hack's code at $00F5D5 (Better Powerdown,
// health systems), then the routine's end it chose. True: done.
bool Uber_Hurt(void);
// The dragon coin object at level load ($0DB2D7, Individual Dragon Coin Save): -1 the game's
// way, 0 no coin, 1 drawn without the item memory test, 2 drawn after it.
int Uber_YoshiCoinObject(void);
// The midway bar object ($0DA691): 1 drawn, 0 not, -1 the game's test (not changed).
int Uber_MidwayBar(void);
// Paused with SELECT ($00A261): the level can be left (exit: the game's answer).
bool Uber_PauseExit(bool exit);
// After Uber_CallSite of the IRQ setup or the IRQ: the line the hack's code set for the next
// IRQ ($4200/$4209), or -1.
int Uber_IrqLine(void);
// UpdateStatusBarCounters: Uber_Routine(kUberR_StatusBar), with the port's infinite time
// cheat and Luigi's name in a 1-player Luigi game.
bool Uber_StatusBar(void);
// The "no more sprite tile limits" patch ($0180D2: BRA over the game's slot code, JSL to its
// own; the development notes 2026-12-07): ProcessNormalSprites is about to give sprite k its OAM slot.
// True: the patch's routine did (it looks for free slots), the C skips the game's table.
bool Uber_OamSlot(uint8 k);
// A sprite's fixed OAM slot v (the game's LDA #v : STA $15EA,x at addr: the net door $01BB33,
// Lakitu's fishing line $02E6EC; $02DB82: the Hammer Bro on platform k, v its own), or what the
// patch's hook there makes of the slot it gave.
uint8 Uber_OamFixed(uint32 addr, uint8 k, uint8 v);
// ProcessNormalSprites at site ($01808F its start, $0180B2 after sprite *x, $0180BE its end):
// the hack's code there (a JML/JSL into its banks) runs. Returns where the game's code goes on
// (*x: X there), 0: not hooked (the C's own way).
uint32 Uber_OamLoop(uint32 site, uint8 *x);
#define UBER_OAM_LOOP(site, x) (g_uber_active ? Uber_OamLoop(site, x) : 0)
// The level number, as UberASM's patch at $05D8B7 stores it in $010B; a hack's level
// redirect there decides it first (the level to load: returned).
uint16 Uber_LevelNumber(uint16 level);
// Mario's death ($00D0E6): what the hack's code there leaves in A in place of the time's
// hundreds (the game then ORs in the tens and ones: nonzero = back to the overworld, zero =
// TIME UP), or hundreds where the hack didn't change it.
uint8 Uber_TimeUpHundreds(uint8 hundreds);
// The original instruction (first byte op) at addr still there? UberASM moves some
// (the JSL $7F8000 at $00A295 into its level main).
bool Uber_Keep(uint32 addr, uint8 op);

// The hack's own save code (SRAM Plus, the Retry System's, ...: the game's save routine at
// $009BC9 patched): its save, file load and erase code run emulated on the hack's own SRAM
// (all of it, as on the console; saved per hack next to the battery save, <title>.hack.srm),
// next to the C game's own (which stays in its 2 KB: the file select's files).
void Uber_SaveGame(void);        // SaveGame: after the C game's save
void Uber_LoadFile(uint8 file);  // file select: before the C game loads that file
void Uber_EraseFiles(void);      // erase: before the C game erases $0DDE's files
void Uber_ReadSram(void);        // RtlReadSram: the hack's SRAM from its saves folder
// SRAM Plus: the hack's own save code runs and its ROM loads the file straight into $1EA2
// (the copy from the buffer $1F49 at $00A195 is LDA $1EA2,x : STA $1EA2,x): the C game's
// copy must not undo that.
bool Uber_OwnSaveBuffer(void);
// InitializeSaveData: where the hack's version puts the new game's data (SRAM Plus: the
// working RAM at $1EA2, its file load the rest), or NULL: the save buffer $1F49, as the game.
uint8 *Uber_InitSaveDataTo(void);

// Custom blocks (smw_custom_blocks.c): runs the hack's code at target (8-bit registers),
// with npush bytes pushed first, until it is back in the game's code (banks $00-$0D) at that
// stack, outside own_from..own_to. Returns where (0: it failed or is off); a_out, y_out: A
// and Y there.
typedef struct UberBlockCall {
  uint32 target;
  uint16 a, x, y;
  uint8 db;
  bool carry;
  const uint8 *push;
  int npush;
  uint32 own_from, own_to;
  uint16 a_out, y_out;
} UberBlockCall;
uint32 Uber_BlockCode(UberBlockCall *bc);

// Custom sprites (Sprite Tool / PIXI, smw_custom_sprites.c): the places the C game runs
// the hack's code at, each its own slot (counts, reports).
typedef enum UberCsSlot {
  kUberCs_Sprite,      // $018127: a custom sprite's status handler (init, main, ...)
  kUberCs_Load,        // $02A866: a level entry with the custom bit (shooters, generators)
  kUberCs_LoadEntry,   // $02A963/$02A94B: the loader's hook (extra bits, number, extra bytes)
  kUberCs_Silver,      // $02A9A3: the silver P-switch coin test
  kUberCs_InitTables,  // $02A9C9: the loader's InitSpriteTables call (keeps the extra bits)
  kUberCs_ClearTables, // $07F785: the end of the sprite table clear (the extra bits cleared)
  kUberCs_Generator,   // $02AFFE: a custom generator
  kUberCs_Shooter,     // $02B395: a custom shooter
  kUberCs_Cluster,     // $02F815: a custom cluster sprite
  kUberCs_Extended,    // $029B16: a custom extended sprite
  kUberCs_LevelInit,   // $00A686: level load (PIXI: the cluster sprite tables cleared)
  kUberCs_Count
} UberCsSlot;

// One run of the hack's code from the game's code at start (where the hack's JSL/JML is),
// 8-bit A and X/Y, D = 0, the stack as in the game's main loop. call 2: start is a routine
// the game calls with JSR (the run ends with its RTS back); else the run ends when the code
// is back in the game's code outside own_from..own_to with the stack where it began.
// m16/x16: 16-bit A / X and Y instead; carry: the carry flag; rts_end: an RTS (1; 2: RTL) at
// the starting stack in the game's code ends the run (the routine the place is in returns);
// per_frame: a run that doesn't come back turns that slot off until the next area.
typedef struct UberExec {
  uint32 start, own_from, own_to;
  uint32 own2_from, own2_to;  // more of the game's code that is part of the run
  uint8 call, db;
  uint16 a, x, y;
  int max_steps;
  int slot;          // kUberCs_*, or kUberCs_Count + a hack site (smw_hack_sites.c)
  const char *name;
  uint8 m16, x16, rts_end;
  bool carry, per_frame;
  uint32 back;       // result: where the code went on in the game (0: it didn't return)
  uint16 a_out, x_out, y_out;
  bool c_out, z_out;  // the carry and zero flags there
} UberExec;
bool Uber_Exec(UberExec *e);  // false: it didn't return (stopped, reported)
uint32 Uber_RomLong(uint32 addr);  // a long pointer in the hack's ROM
// A JML/JSL into the hack's banks at an instruction of from..to (A, X/Y sizes at from).
bool Uber_HackCallIn(uint32 from, uint32 to, bool m16, bool x16);
// The hack's SRAM at a LoROM SRAM address (banks $70-$7D/$F0-$FF, $0000-$7FFF): the C game's
// 2 KB below that, the rest the hack's own (its header's size; HDMA tables there), or NULL.
const uint8 *Uber_SramPtr(uint32 addr);

#define UBER_KEEP(addr, op) (!g_uber_active || Uber_Keep(addr, op))
#define UBER_OAM_FIXED(addr, k, v) (g_uber_active ? Uber_OamFixed(addr, k, v) : (v))
// The game's call at site, made by the C game (call) unless the hack changed it.
#define UBER_CALL_SITE(site, call) do { if (!Uber_CallSite(site)) call; } while (0)
// A byte of the game's code a hack may have changed (the status bar's IRQ line), else v.
uint8 Uber_RomByte(uint32 addr);
#define UBER_ROM_BYTE(addr, v) (g_uber_active ? Uber_RomByte(addr) : (v))
#define UBER_NO_PLAYER_SELECT() Uber_NoPlayerSelect()
#define UBER_MIDWAY(midway) Uber_LoadLevelMidway(midway)
#define UBER_PAUSE_EXIT(exit) Uber_PauseExit(exit)
#define UBER_SAVE_GAME() Uber_SaveGame()
#define UBER_LOAD_FILE(file) Uber_LoadFile(file)
#define UBER_ERASE_FILES() Uber_EraseFiles()
#else
#define UBER_MIDWAY(midway) (midway)
#define UBER_PAUSE_EXIT(exit) (exit)
#define UBER_SAVE_GAME() ((void)0)
#define UBER_LOAD_FILE(file) ((void)0)
#define UBER_ERASE_FILES() ((void)0)
#define UBER_KEEP(addr, op) 1
#define UBER_OAM_FIXED(addr, k, v) (v)
#define UBER_CALL_SITE(site, call) call
#define UBER_ROM_BYTE(addr, v) (v)
#define UBER_NO_PLAYER_SELECT() 0
#endif

#include "smw_custom_blocks.h"
#include "smw_hack_sites.h"

#endif  // SMW_UBERASM_H_
