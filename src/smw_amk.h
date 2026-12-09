// AddmusicK music for ROM hacks (SMW_AMK): see smw_amk.c.
#ifndef SMW_AMK_H_
#define SMW_AMK_H_

#include "types.h"

#ifdef SMW_AMK
#include <stdbool.h>
#include <stddef.h>

extern bool g_amk_active;  // the loaded data's ROM has its own sound engine: the real SPC700 plays
extern bool g_amk_addmusick;  // ... and it is AddmusicK (else a sound system of the hack's own)

// Data loaded (SmwCpuInitialize): looks for AddmusicK in the ROM inside the data (kRom).
void Amk_Init(void);
// Other data about to be loaded (CHANGE ROM, 3DS): the cart no longer reads the old ROM and its
// padded copy is freed now, before the new hack is converted; Amk_Init sets things up again.
void Amk_ReleaseRom(void);
// What Amk_Init finds in a ROM (also the ROM picker's, before any data is loaded): bank0, the
// ROM's first kAmkBank0Bytes bytes (header-less, $00:8000-); amk_header: "@AMK" at $0E:8000.
typedef enum AmkRomKind {
  kAmkRom_None,       // the C sound player plays SMW's music
  kAmkRom_AddmusicK,  // AddmusicK: its engine (smw_amk_driver.c: in C if a known version)
  kAmkRom_Own,        // a sound system of the hack's own (an older music tool): the SPC700
} AmkRomKind;
enum { kAmkBank0Bytes = 0x200 };
AmkRomKind Amk_RomKind(const uint8 *bank0, size_t rom_size, bool amk_header);
// Power-on: the hack's own engine upload instead of SMW's. False: not an AMK hack.
bool Amk_UploadEngine(void);
// End of a game frame (where the hack's main loop jumps into AddmusicK, $008075).
void Amk_MainLoopEnd(void);
// A sound system of the hack's own (not AddmusicK): SMW's sample / music bank upload at
// entry (the hack's routine there), and the NMI's sound part ($008179-$0081A9).
void Amk_BankUpload(uint32 entry);
void Amk_NmiSound(void);
// The older music tool with a second overworld bank, or the sample bank tool: its hook at
// site (smw_amk.c lists them) run from the C game's place; where its code ended, 0 if not
// run (no such tool).
uint32 Amk_ToolHook(uint32 site, uint16 a, uint16 x);
// The older music tool NOPed the game's instruction at addr (its code does that part).
bool Amk_ToolNop(uint32 addr);
// LoadOverworld's "the submap's song after this level" ($048DD7; song: the C game's test).
bool Amk_OwSongAfterLevel(uint8 translevel, bool song);
// A song from a table in the ROM at addr (the submaps' songs): the older music tool's
// hacks number their songs themselves; else v. (Other hacks with their own tables there,
// e.g. Windows Mario World, AddmusicK's 7statues at $048D8A: not changed yet.)
uint8 Amk_SongTable(uint32 addr, uint8 v);
// The audio thread: runs the SPC700 and DSP for one block (RtlRenderAudio, APU locked).
void Amk_RenderAudio(int16 *audio_buffer, int samples);
// A song number the C game writes at ROM address addr (its operand): what the hack
// writes there instead (AddmusicK numbers its songs differently), else v.
uint8 Amk_Song(uint32 addr, uint8 v);

// The hack's "LDA/LDX/LDY #imm; STA/STX/STY/STZ abs" at addr (a sound or song request,
// maybe on another port): done on the game's RAM. Not an AMK hack: dst = v.
void Amk_Store(uint32 addr, uint8 *dst, uint8 v);
// A sound effect the C game requests at addr (SMW's LDA/LDY #imm : STA/STY $1DF9-$1DFC there)
// in a hack with its own sound engine (AddmusicK or another tool): the value and port the hack
// has there, none if its store is NOPed, else SMW's (dst = v, also without such a hack).
void Amk_Sfx(uint32 addr, uint8 *dst, uint8 v);
// AMK's versions of a few music places with more than a number changed (smw_amk.c).
void Amk_SublevelMusic(void);
void Amk_StarEnded(void);
void Amk_PSwitchPressed(void);
void Amk_Pause(bool paused);
void Amk_LevelExitedWithSelect(void);
void Amk_OwMusic(uint32 at);

// smw_amk_c.c: AddmusicK's 65816 routines in C.
extern bool g_amk_c_off;  // set before the data loads: all of it emulated (A/B tests)
void AmkC_Init(void);
bool AmkC_UploadReady(void);
struct Cpu;
bool AmkC_UploadCall(struct Cpu *cpu);
bool AmkC_MainReady(void);  // the hack's main loop routine is a known shape: in C
bool AmkC_MainLoop(void);   // one frame of it; false: the SPC700 didn't take an upload
#ifdef AMK_CHECK
void AmkC_CheckCatchup(void);
bool AmkC_Check(const char *what, bool (*run)(bool c));  // the C path's result
void AmkC_CheckSummary(void);
#endif

#define AMK_SONG(addr, v) Amk_Song(addr, v)
#define AMK_STORE(addr, dst, v) Amk_Store(addr, &(dst), v)
#define AMK_SFX(addr, dst, v) Amk_Sfx(addr, &(dst), v)
// The original instruction at addr still there (its first byte op)? Else AMK removed it.
#define AMK_KEEP(addr, op) (!g_amk_addmusick || Amk_Song(addr, op) == (op))
#define AMK_TOOL_HOOK(site, a, x) Amk_ToolHook(site, a, x)
#define AMK_OW_SONG_AFTER_LEVEL(translevel, song) Amk_OwSongAfterLevel(translevel, song)
#define AMK_SONG_TABLE(addr, v) Amk_SongTable(addr, v)
#define AMK_TOOL_NOP(addr) Amk_ToolNop(addr)
#else
#define AMK_SONG(addr, v) (v)
#define AMK_STORE(addr, dst, v) ((dst) = (v))
#define AMK_SFX(addr, dst, v) ((dst) = (v))
#define AMK_KEEP(addr, op) 1
#define AMK_TOOL_HOOK(site, a, x) 0
#define AMK_OW_SONG_AFTER_LEVEL(translevel, song) (song)
#define AMK_SONG_TABLE(addr, v) (v)
#define AMK_TOOL_NOP(addr) 0
#endif

#endif  // SMW_AMK_H_
