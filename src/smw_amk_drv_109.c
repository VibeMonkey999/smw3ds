// ---------------------------------------------------------------------------------------
// NOT UNDER THE MIT LICENSE. This file is a translation into C of AddmusicK's code and is
// excluded from the project's MIT License (see LICENSE.txt, "Exceptions").
// AddmusicK: by Kipernal; AddMusicKFF by KungFuFurby and others (KevinM, Vitor Vilela,
// HertzDevil and the other AddmusicK contributors); based on loveemu labo's disassembly of
// the N-SPC engine (itself based on C.Bongo's). AddmusicK has no formal license; this file
// is distributed on the terms its community practises: free, non-commercial use and
// redistribution only, with this credit kept and the source code available. No commercial
// use. If an AddmusicK author objects, it will be removed (the port then runs the hack's
// own AddmusicK code instead).
// ---------------------------------------------------------------------------------------
// AddmusicK 1.0.9-1.0.11's SPC700 engine in C (SMW_AMK; see smw_amk_driver.c).
//
// AddmusicK 1.0.9 / 1.0.10 (AddMusicKFF tags 1.0.9 and 1.0.10: the same engine) and 1.0.11
// (tag 1.0.11: 1.0.9 + "Reduce SFX lag", the SFX tick counts the timer like the music
// tick; every later address is 4 bytes higher), built with the default UserDefines.asm
// (SFX on, 1DFA SFX as sequences, no P-switch SFX, noise without per-instance frequencies).
// The hacks carry them unchanged; only the song and sound effect tables differ, read from
// the operands that point to them.
//
// AddmusicK: by Kipernal; AddMusicKFF by KungFuFurby and others (github.com/KungFuFurby/
// AddMusicKFF), based on loveemu labo's disassembly of the N-SPC engine. This file follows
// its main.asm and Commands.asm routine by routine (the names in the comments are the
// source's labels; L_xxxx are the source's own generic labels) and the engines as the
// hacks carry them, and is checked against the emulated SPC700 tick by tick
// (AMK_DRIVER_VERIFY, tools/amk-driver/verify.sh).
//
// Everything lives in ARAM where the engine keeps it, scratch bytes ($10-$17) included, so
// the C driver and the SPC700 can take turns at any tick. AddMusicKFF patches its own code
// at run time ("gates": opcodes and branch offsets the $FA $7F / $FA $FE hot patches, remote
// code, Yoshi drums and the readahead rewrite); the C code reads those bytes from ARAM
// where the engine would execute them and writes them where the engine does, so a gate's
// state is the engine's. Anything it doesn't do (song uploads, moving the echo buffer,
// sound effect code calls into the hack's own code, jumps to $0000) goes to the SPC700
// through AmkCtx_Unsupported.
#include "smw_amk_driver.h"

#ifdef SMW_AMK

enum { kAmk111 = 1 };  // AmkVersion.flags: 1.0.11 (SFX tick fix; code from $043d on +4)

// --- ARAM: the engine's variables (x = channel * 2 for the per-channel arrays) ---
enum {
  kIn = 0x00,             // $00-$03: new value from port 0-3 this tick (0: none)
  kCur = 0x04,            // $04-$07: value being processed per port ($06: the song)
  kPrev = 0x08,           // $08-$0b: last value seen per port
  kSongWait = 0x0c,
  kSfxBit = 0x18,         // the SFX channel being processed, as a bit
  kNoiseZeroed = 0x1a,    // music noise channels whose VxVOL is zeroed for SFX noise
  kSfxChannels = 0x1d,    // channels a sound effect plays on (music muted there)
  kNoisePrio = 0x1f,
  kSfxPtr = 0x20,         // +x: SFX data pointer (0 high byte: none)
  kTrackPtr = 0x30,       // +x: music track pointer
  kPatternPtr = 0x40,
  kPatternLoop = 0x42,
  kTranspose = 0x43,
  kSfxTimeAcc = 0x44,
  kSfxTicks = 0x45,
  kCurCh = 0x46,          // channel * 2 being processed
  kKeyOnShadow = 0x47,
  kCurBit = 0x48,         // its bit (0 while sound effects are processed)
  kTempoAcc = 0x49,
  kMusicPMod = 0x4a, kMusicNoise = 0x4b, kMusicEcho = 0x4c,
  kSfxPMod = 0x4d, kSfxNoise = 0x4e, kSfxEcho = 0x4f,
  kTempo = 0x50,          // word: fraction, tempo
  kTempoFade = 0x52, kTempoTarget = 0x53, kTempoDelta = 0x54,
  kMasterVol = 0x56,      // word: fraction, master volume
  kMasterFade = 0x58, kMasterTarget = 0x59, kMasterDelta = 0x5a,
  kVolChanged = 0x5c,
  kEchoDelay = 0x5d,
  kMuted = 0x5e,          // Yoshi drums: channels whose music doesn't key on
  kFlg = 0x5f,            // FLG shadow: noise clock, echo write off, mute
  kEchoFade = 0x60,
  kEchoVolL = 0x61, kEchoVolR = 0x63,  // words: fraction, volume
  kEchoDeltaL = 0x65, kEchoDeltaR = 0x67, kEchoTargetL = 0x69, kEchoTargetR = 0x6a,
  kWaitTime = 0x6b,
  kCustomInstr = 0x6c,
  kDrumChannels = 0x6e,
  kSecondVTable = 0x6f,
  kDurCounter = 0x70,     // +x: ticks until the next note
  kVolFade = 0x80, kPanFade = 0x81,
  kSlideCount = 0x90, kSlideDelay = 0x91,
  kVibCount = 0xa0, kVibDepth = 0xa1,
  kTremCount = 0xb0, kTremDepth = 0xb1,
  kRepeat = 0xc0, kInstrument = 0xc1,
  kNoiseVolL = 0xd0, kNoiseVolR = 0xd1,
  kKeyOffTimer = 0x100,   // +x: ticks until the note is keyed off
  kVibFadeCount = 0x110,
  kHTune = 0x120,
  kBackupInstr = 0x130,   // + channel * 6
  kAmkFlags = 0x160, kLegato = 0x161, kLegatoKeyed = 0x162,
  kOutPorts = 0x166,
  kRemoteGain = 0x170,
  kRemoteAddr2 = 0x190, kRemoteTimeValue = 0x1a0, kInRest = 0x1a1,
  kSfxNoteTimer = 0x1d0, kSfxPriority = 0x1d1,
  kLoopSectionPtr = 0x1e0, kLoopSectionCount = 0x1f0,
  kDuration = 0x200, kDurPercent = 0x201,
  kPitchMult = 0x210, kNoteVol = 0x211,
  kBackupSrcn = 0x220,
  kArpNoteIndex = 0x230, kArpType = 0x231,
  kVolume = 0x240,        // +x: fraction, volume; delta at +$10, target at +$20
  kArpNoteCount = 0x261, kArpDelta = 0x270, kPreviousNote = 0x271,
  kPan = 0x280,           // +x: fraction, pan; delta at +$10, target at +$20
  kSurround = 0x2a1,
  kPitch = 0x2b0,         // +x: fraction, note; delta at +$10, target at +$20
  kTuning = 0x2d1,
  kArpSpecial = 0x2e0, kVolumeMult = 0x2e1,
  kPitchSubMult = 0x2f0,
  kPitchEnvLen = 0x300, kPitchEnvDelay = 0x301,
  kArpLength = 0x310, kArpTimeLeft = 0x311,
  kPitchEnvDir = 0x320, kPitchEnvSemis = 0x321,
  kVibPhase = 0x330, kVibRate = 0x331, kVibDelay = 0x340, kVibFadeLen = 0x341,
  kVibFadeDelta = 0x350, kVibFadeStart = 0x351,
  kTremPhase = 0x360, kTremRate = 0x361, kTremDelay = 0x370, kFinalVol = 0x371,
  kPlayingVoices = 0x382, kSpeedUpBackup = 0x384, kTempoAdd = 0x387, kPauseMusic = 0x388,
  kMusicNoiseFreq = 0x389, kProtectSfx6 = 0x38a, kProtectSfx7 = 0x38b, kMaxEchoDelay = 0x38d,
  kRemoteAddr = 0x390, kRemoteType = 0x3a0, kRemoteTimeLeft = 0x3a1,
  kArpNotePtr = 0x3b0, kSfxPtrBackup = 0x3c0, kRemoteType2 = 0x3d0, kSfxDurBackup = 0x3d1,
  kLoopReturn = 0x3e0, kLoopStart = 0x3f0,
};

// --- The engine's code and tables (AMK 1.0.9 addresses; 1.0.11: +4) ---
enum {
  kGateRestKeyOff = 0x0515,     // if_rest_koffCheckGate: BEQ / BRA
  kOpSfxInstr1 = 0x0889, kOpSfxInstr2 = 0x0894,  // SFXInstrumentTable
  kOpSfxTable1Hi = 0x0905, kOpSfxTable1Lo = 0x0909, kOpSfxTable0Hi = 0x090e, kOpSfxTable0Lo = 0x0912,
  kGateDrumSet = 0x097a,        // HandleYoshiDrums_drumSet: TSET1 / TCLR1
  kUnpauseMusic = 0x0982, kUnpauseMusicSilent = 0x0992, kPauseMusicCode = 0x09fd,
  kOpSongPtrLo = 0x0a1a, kOpSongPtrHi = 0x0a20,
  kGateRemoteCode = 0x0b87,     // runningRemoteCodeGate: MOV A,d+X / RET
  kGateRestOpcode = 0x0be6,     // HandleArpeggioInterrupt_restOpcodeGate: BCS / BEQ
  kGateZeroEdl = 0x0cf5,        // SubC_table2_reserveBuffer_zeroEDLGate+1
  kGateEchoWriteBit = 0x0d09,   // ..._echoWriteBitClearLoc+1: CLR1 dp.5 operand
  kOpPercTableLo = 0x0d9d, kOpPercTableHi = 0x0da0,
  kGateClearSubmult = 0x0dc9,   // MSampleLoad_clearSubmultiplierPatchGate+1
  kOpInstrTableLo = 0x0df5, kOpInstrTableHi = 0x0df8,
  kApplyInstrumentTerminate = 0x0e3b,  // ApplyInstrument's return address from TerminateIfSFXPlaying
  kGateDspDir1 = 0x0e59, kGateDspDir2 = 0x0e67,  // ApplyInstrument_DSPWriteDirectionGate1/2+1
  kHotPatchStoragePtrLo = 0x1110,  // HotPatchVCMDByBitProcessByte_storagePtrLo+1
  kHotPatchSet0 = 0x113e, kHotPatchSet1 = 0x1173, kHotPatchPresets = 0x1180,
  kSubCTable2Plus1 = 0x1191,
  kGateGlissCount = 0x11dd,     // cmdFB_glissNoteCounter+1
  kGateNextNoteCheck = 0x11ff,  // HandleArpeggio_nextNoteCheck: BEQ / BNE
  kGateRestBranch = 0x1271,     // HandleArpeggio_restBranchGate+1
  kCmdLength = 0x12d8,          // CommandLengthTable - $DA
  kGateZeroVcmd = 0x14ce,       // L_10B2_zeroVCMDCheckGate+1
  kGateLoopSection = 0x150e, kGateSubroutine = 0x1512,
  kGateDdHTune = 0x167b,        // cmdDDAddHTuneValuesGate+1
  kNoteDurations = 0x17ab, kVelocityValues = 0x17b3, kPanValues = 0x17d3,
  kEchoFilter = 0x1800, kPitchTable = 0x1810,
  kApu1JumpSfx = 0x19f1, kApu1GirderSfx = 0x1a02,
};

static struct {
  AmkCtx *c;
  uint8 *ram;
  uint16 d;     // 0, or 4 for 1.0.11
  uint32 guard; // loop guard: song data the SPC700 would hang on
} g;

#define CODE(a) ((uint16)((a) + g.d))

static void Unsupported(const char *why) __attribute__((noreturn));
static void Unsupported(const char *why) {
  AmkCtx_Unsupported(g.c, why);
}

static inline void Guard(void) {
  if (++g.guard > 20000)
    Unsupported("endless loop in song data");
}


// --- SPC700 cycles ---
//
// Every routine counts the SPC700 cycles of the instructions it executes (spc.c's table;
// a conditional branch 2, +2 when taken; CBNE/DBNZ/BBS/BBC likewise), from its first
// instruction through its RET (or the jump it ends with); the caller counts the CALL (8),
// JMP (3) or BRA (4) that gets there. A DSP write happens on the cycle its instruction
// starts on: the count up to there first. The numbers are sums of straight runs of the
// engine's code (addresses in the comments are AMK 1.0.9's).
#define CYC(n) AMK_CYCLES(g.c, (n))

// A conditional branch: 2 cycles, 4 when taken. Returns `taken`.
static inline bool Br(bool taken) {
  CYC(taken ? 4 : 2);
  return taken;
}

// --- DSP, small helpers ---

static inline void SetF2(uint8 reg) {
  g.c->last_dsp_adr = reg;
  g.c->dsp_adr_set = true;
}

static inline void DspW(uint8 reg, uint8 val) {  // MOV $F3 / MOVW $F2,YA
  AmkDspWrite(g.c, reg, val);
}

static inline uint8 DspGet(uint8 reg) {
  SetF2(reg);
  return AmkDspRead(g.c, reg);
}

static inline uint16 Word(uint16 a) {
  return AmkWord(g.ram, a);
}

static inline void SetWord(uint16 a, uint16 v) {
  g.ram[a] = (uint8)v;
  g.ram[(uint16)(a + 1)] = v >> 8;
}

// The emulated SPC700's DIV YA,X (spc.c): A = YA / X (low byte), Y = YA % X; X = 0: A = $FF, Y = A.
static inline void Div(uint8 *a, uint8 *y, uint8 x) {
  uint16 v = *a | *y << 8;
  if (x) {
    *a = (uint8)(v / x);
    *y = (uint8)(v % x);
  } else {
    *y = *a;
    *a = 0xff;
  }
}

// CALL TerminateIfSFXPlaying ($0D7C): true when a sound effect plays on the current music
// channel (it pops the caller's return address: the caller returns now).
static inline bool TerminateIfSfxPlaying(void) {
  CYC(8 + 3 + 3);
  if (g.ram[kCurBit] & g.ram[kSfxChannels]) {
    CYC(2 + 4 + 4 + 5);
    return true;
  }
  CYC(4 + 5);
  return false;
}

// CALL TerminateOnLegatoEnable ($15ED): likewise when legato holds the current channel.
static inline bool TerminateOnLegatoEnable(void) {
  uint8 *const ram = g.ram;
  CYC(8 + 3 + 4 + 4);
  if (ram[kCurBit] & ram[kLegato] & ram[kLegatoKeyed]) {
    CYC(2 + 4 + 4 + 5);
    return true;
  }
  CYC(4 + 5);
  return false;
}

// CALL CheckForRemoteCodeType6 ($04F8)
static inline bool RemoteCodeType6(uint8 x) {
  CYC(8 + 12);
  return g.ram[kRemoteType2 + x] == 6;
}

// KeyOnVoices ($0CB2)
static void KeyOnVoices(uint8 a) {
  CYC(5);
  DspW(0x5c, 0);
  CYC(9);
  DspW(0x4c, a);
  CYC(15);
  g.ram[kPlayingVoices] |= a;
}

// KeyOffVoices ($0CEA)
static void KeyOffVoices(uint8 a) {
  g.ram[kPlayingVoices] &= ~a;
  CYC(12);
  DspW(0x5c, a);
  CYC(9);
}

// KeyOffVoiceWithCheck ($0CE5): KeyOffCurrentVoice unless a sound effect plays there.
static void KeyOffVoiceWithCheck(void) {
  if (TerminateIfSfxPlaying())
    return;
  CYC(3);  // KeyOffCurrentVoice
  KeyOffVoices(g.ram[kCurBit]);
}

// DSPWrite ($0CEF)
static void DspWrite(uint8 reg, uint8 val) {
  CYC(4);
  DspW(reg, val);
  CYC(9);
}

// ModifyNoise ($0CD1): the noise clock (A & $1F) into the FLG shadow and FLG.
static void ModifyNoise(uint8 a) {
  uint8 *const ram = g.ram;
  ram[kFlg] = (ram[kFlg] & 0xe0) | (a & 0x1f);
  CYC(20);
  DspWrite(0x6c, ram[kFlg]);
}

static void SetFlgFromNckValue(void) {  // $0CCF
  CYC(3);
  ModifyNoise(g.ram[kFlg]);
}

// EffectModifier ($0687): PMON/NON/EON = music bits where no SFX plays + SFX bits where one
// does.
static void EffectModifier(void) {
  uint8 *const ram = g.ram;
  uint8 s = ram[kSfxChannels], t = 0;
  CYC(11);
  for (int i = 0; i < 3; i++) {
    t = ~s & ram[kMusicPMod + i];
    CYC(31);
    DspW(0x2d + 0x10 * i, (ram[kSfxPMod + i] & s) | t);
    CYC(i < 2 ? 10 : 8);
  }
  ram[0x10] = t;
  CYC(9);
}

// --- Fades and slides ---

// L_1075Setup2 ($1491): a value (fraction at $0200+lo+x, integer +1) plus its delta (+$10),
// or set to its target (+$20) when the fade's counter just reached zero.
static void AddFadeDelta(uint8 x, uint8 lo, bool done) {
  uint8 *const ram = g.ram;
  uint16 v = 0x200 + lo + x;
  ram[0x14] = lo, ram[0x15] = 2, ram[0x17] = 2;
  if (done) {
    ram[0x16] = lo + 0x20;
    ram[v + 1] = ram[v + 0x20];
    ram[v] = 0;
    CYC(73);
  } else {
    ram[0x16] = lo + 0x10;
    uint16 r = (ram[v] | ram[v + 1] << 8) + (ram[v + 0x10] | ram[v + 0x11] << 8);
    ram[v] = (uint8)r, ram[v + 1] = r >> 8;
    CYC(89);
  }
}

// Divide16 ($134E): YA = A * 256 / X, negative when the carry (from the SBC before) is clear.
static uint16 Divide16(uint8 a, uint8 x, bool carry) {
  bool neg = !carry;
  if (neg)
    a = -a;
  uint8 y = 0, q;
  Div(&a, &y, x);   // L_0F85
  q = a, a = 0;
  Div(&a, &y, x);
  uint16 r = a | q << 8;
  if (neg) {
    SetWord(0x14, r);
    r = Word(0x0e) - r;
  }
  CYC(neg ? 78 : 48);
  return r;
}

// SlideToParamIndexedPostFetch ($1331): target A for the value at $0200+lo; delta over `ticks`.
static void SlideTo(uint8 lo, uint8 a, uint8 ticks) {
  uint8 *const ram = g.ram;
  uint8 l = lo | ram[kCurCh];
  ram[0x16] = l, ram[0x17] = 2;
  uint16 v = 0x200 + l;
  ram[v + 0x20] = a;
  uint8 cur = ram[v + 1];
  CYC(42);
  uint16 d = Divide16(a - cur, ticks, a >= cur);
  ram[v + 0x10] = (uint8)d;
  ram[v + 0x11] = d >> 8;
  CYC(31);
}

// CalcPortamentoDelta ($1317): pitch slide to note A over $90+x ticks.
static void CalcPortamentoDelta(uint8 x, uint8 a) {
  CYC(19);
  SlideTo(0xb0, a & 0x7f, g.ram[kSlideCount + x]);
}

// --- Pitch ---

// DDEEFix ($0647): $10/$11 = the channel's pitch (with its fine tune unless sliding or SFX).
static void DDEEFix(uint8 x) {
  uint8 *const ram = g.ram;
  uint8 a;
  if (ram[kSlideCount + x]) {
    a = ram[kPitch + x];
    CYC(32);
  } else if (!ram[kCurBit]) {
    a = ram[kPitch + x];
    CYC(41);
  } else if (ram[kCurBit] & ram[kSfxChannels]) {
    a = ram[kPitch + x];
    CYC(46);
  } else {
    a = ram[kTuning + x];
    ram[kPitch + x] = a;
    CYC(46);
  }
  ram[0x10] = a;
  ram[0x11] = ram[kPitch + 1 + x];
}

// SetPitch ($05C5): the DSP pitch of voice X from $10/$11 (note.fraction), the pitch
// multiplier and its fraction.
static void SetPitch(uint8 x) {
  uint8 *const ram = g.ram;
  if (TerminateIfSfxPlaying())
    return;
  uint8 v = ram[0x11] << 1;
  uint8 oct = v / 24, idx = v % 24;
  uint16 pt = CODE(kPitchTable) + idx;
  uint8 lo = ram[pt];
  uint16 base = lo | ram[pt + 1] << 8;
  uint8 step = ram[pt + 2] - lo;
  uint16 p = (uint16)(((step * ram[0x10]) >> 8) + base) << 1;
  uint8 shifts = 6 - oct;  // the LSR/ROR loop runs until X (the octave) is 6
  p = shifts >= 16 ? 0 : p >> shifts;
  uint8 p14 = (uint8)p, p15 = p >> 8;
  ram[0x14] = p14, ram[0x15] = p15;
  uint8 sub = ram[kPitchSubMult + x], mult = ram[kPitchMult + x];
  uint16 r = sub * p15;
  uint8 carry_hi = (sub * p14) >> 8;
  r += mult * p14;
  r += (uint8)(mult * p15) << 8 | carry_hi;
  SetWord(0x16, r);
  uint8 reg = x << 3 | 2;
  CYC(94 + 14 * shifts + 4 + 131);
  DspW(reg, (uint8)r);
  CYC(10);
  DspW(reg + 1, r >> 8);
  CYC(10);
}

// L_1201 ($1750; L_11FF sets $13.7 first): $10/$11 += the delta scaled by the tick fraction
// $49.
static void AddScaledDelta(uint16 delta) {
  uint8 *const ram = g.ram;
  SetWord(0x16, delta);
  ram[0x12] = delta >> 8;
  bool neg = ram[0x12] & 0x80;
  if (neg) {
    delta = Word(0x0e) - delta;
    SetWord(0x16, delta);
  }
  uint8 t = ram[kTempoAcc];
  ram[0x14] = (t * (uint8)delta) >> 8;
  ram[0x15] = 0;
  uint16 r = t * (delta >> 8) + ram[0x14];
  if (neg) {
    SetWord(0x14, r);
    r = Word(0x0e) - r;
  }
  SetWord(0x10, r + Word(0x10));
  CYC(neg ? 68 + 40 : 68 + 14);
}

// L_124D ($179C): the channel's volume from note velocity A, its volume and the master
// volume.
static void SetVoiceVolume(uint8 x, uint8 a) {
  uint8 *const ram = g.ram;
  uint8 y = (a * ram[kVolume + 1 + x]) >> 8;
  y = (ram[kMasterVol + 1] * y) >> 8;
  ram[kFinalVol + x] = (y * y) >> 8;
  CYC(52);
}

// L_123A ($1789): tremolo phase A applied to the note volume, then L_124D.
static void SetTremoloVolume(uint8 x, uint8 a) {
  uint8 *const ram = g.ram;
  if (a & 0x80)
    a = ~(a << 1);
  else
    a <<= 1;
  uint8 y = (a * ram[kTremDepth + x]) >> 8;
  uint8 nv = ram[kNoteVol + x];
  y = (nv * y) >> 8;
  CYC(44);
  SetVoiceVolume(x, (uint8)(~y + nv + 1));
}

// L_1036 ($142E): the voice's VOL L/R DSP registers from pan $10/$11 and its volume.
static void SetVoiceVolDsp(uint8 x) {
  uint8 *const ram = g.ram;
  if (TerminateIfSfxPlaying())
    return;
  uint8 reg = x << 3;
  ram[0x12] = reg;
  uint16 pan = Word(0x10);
  CYC(13);
  for (;;) {  // L_103B
    uint8 p = pan >> 8, f = (uint8)pan;
    uint16 t = CODE(kPanValues) + p;
    uint8 y = (uint8)(ram[t + 1] - ram[t]);
    y = (y * f) >> 8;
    y = y + ram[t];
    y = (ram[kFinalVol + x] * y) >> 8;
    ram[0x14] = y;
    y = ((ram[kVolumeMult + x] * y) >> 8) + ram[0x14];
    uint8 s = ram[kSurround + x];
    if (reg & 1)
      s <<= 1;
    CYC(87 + 7);
    if (s & 0x80) {
      y = -y;
      CYC(2 + 8);
    } else {
      CYC(4);
    }
    uint8 b = ram[kCurBit] & ram[kMusicNoise];
    CYC(6);
    if (!b) {
      CYC(4);
    } else if (CYC(2 + 3), b & ram[kSfxChannels]) {
      CYC(4);
    } else if (CYC(2 + 3), !ram[kSfxNoise]) {
      CYC(4);
    } else {
      ram[kNoiseVolL + x + (reg & 1)] = y;
      y = 0;
      CYC(2 + 11 + 11);
    }
    CYC(3);
    DspW(reg, y);
    CYC(5 + 18);
    pan = 0x1400 - pan;
    SetWord(0x10, pan);
    ram[0x12] = ++reg;
    if (reg & 2)
      break;
    CYC(7);
  }
  CYC(5 + 5);
}

// --- Instruments ---

// GetBackupInstrTable ($0E88): $10/$11 = $0130 + channel * 6.
static uint16 GetBackupInstrTable(uint8 x) {
  uint16 p = kBackupInstr + x * 3;
  SetWord(0x10, p);
  CYC(38);
  return p;
}

// SetBackupSRCNAndGetBackupInstrTable ($0D8E)
static uint16 SetBackupSrcnAndGetTable(uint8 x) {
  g.ram[kBackupSrcn + x] |= 0x40;
  CYC(4 + 8 + 18 + 8);
  uint16 p = GetBackupInstrTable(x);
  CYC(4 + 5);
  return p;
}

// ApplyInstrument ($0E16): instrument A of the table at $10/$11 (`width` bytes each) into the
// backup table and the DSP; returns A as the engine leaves it (a percussion note's pitch).
static uint8 ApplyInstrument(uint8 x, uint8 a, uint8 width) {
  uint8 *const ram = g.ram;
  uint16 e = a * width + Word(0x10);
  SetWord(0x14, e);
  CYC(35);
  uint16 b = GetBackupInstrTable(x);
  uint8 s = ram[e];
  if (s & 0x80) {
    ram[kMusicNoiseFreq] = s & 0x1f;
    ram[kMusicNoise] |= ram[kCurBit];
    CYC(2 + 17);
  } else {
    ram[b] = s;
    CYC(4 + 7);
  }
  for (int i = 5; i > 0; i--)
    ram[(uint16)(b + i)] = ram[(uint16)(e + i)];
  CYC(2 + 4 * 19 + 17);
  if (TerminateIfSfxPlaying())  // A = its return address' high byte
    return CODE(kApplyInstrumentTerminate) >> 8;
  uint8 r = x << 3 | 4;
  CYC(25);
  if (!(s & 0x80)) {
    CYC(2 + 4);
    DspW(r, s);
    CYC(8);
  } else if (CYC(4 + 5), ram[kSfxNoise]) {
    CYC(4);
  } else {
    CYC(2 + 4 + 8);
    ModifyNoise(s);
    CYC(4);
  }
  // ADSR1, ADSR2, GAIN in this order, or the other way round (hot patch byte 0 bit 1).
  uint8 g1 = ram[CODE(kGateDspDir1)], g2 = ram[CODE(kGateDspDir2)];
  if ((g1 != 0x15 && g1 != 0) || (g2 != 0x07 && g2 != 0))
    Unsupported("ApplyInstrument gate");
  CYC(4);  // .DSPWriteDirectionGate1
  uint8 y = 0;
  if (g1) {
    r++, y++;  // .incXY
    CYC(6 + 4);
  } else {
    r |= 7, y = 3;
    CYC(8);
  }
  for (;;) {
    CYC(10);
    DspW(r, ram[(uint16)(e + y)]);
    CYC(4 + 4);  // MOV $F3, .DSPWriteDirectionGate2
    if (g2) {  // .incXY
      r++, y++;
      CYC(6);
      if (y == 4) {
        CYC(2);
        break;
      }
      CYC(4);
    } else {
      r--;
      CYC(2);
      if (--y == 0) {
        CYC(4 + 6);
        break;
      }
      CYC(6);
    }
  }
  ram[kPitchMult + x] = ram[(uint16)(e + 4)];
  ram[kPitchSubMult + x] = ram[(uint16)(e + 5)];
  CYC(30 + 8);
  EffectModifier();
  CYC(2 + 6 + 5);
  return ram[(uint16)(e + 6)];
}

// SetupPercInstrument ($0D97): A - $CF in the percussion table (7 bytes each).
static uint8 SetupPercInstrument(uint8 a) {
  g.ram[0x10] = g.ram[CODE(kOpPercTableLo)];
  g.ram[0x11] = g.ram[CODE(kOpPercTableHi)];
  CYC(21);
  return a - 0xcf;
}

// SetInstrument ($0DF4): instrument A (custom ones from 30 on, percussion when negative).
static uint8 SetInstrument(uint8 x, uint8 a) {
  uint8 *const ram = g.ram;
  ram[0x10] = ram[CODE(kOpInstrTableLo)];
  ram[0x11] = ram[CODE(kOpInstrTableHi)];
  ram[kInstrument + x] = a + 1;
  CYC(21);
  if (a & 0x80) {
    CYC(2 + 8);
    a = SetupPercInstrument(a);
    CYC(4);
    return ApplyInstrument(x, a, 7);
  }
  CYC(4 + 2);
  if (a >= 30) {
    ram[0x10] = ram[kCustomInstr], ram[0x11] = ram[kCustomInstr + 1];
    a -= 30;
    CYC(2 + 22 + 2);
  } else {
    CYC(4);
  }
  return ApplyInstrument(x, a, 6);
}

// UpdateInstr ($0DE5): the backup table's instrument (at $10/$11) into the DSP.
static void UpdateInstr(uint8 x) {
  CYC(6 + 2);
  ApplyInstrument(x, 0, 6);
}

// RestoreRemoteGain ($074A): GAIN from $0170+x, ADSR off.
static void RestoreRemoteGain(uint8 x) {
  uint8 r = x << 3 | 7;
  CYC(18);
  DspW(r, g.ram[kRemoteGain + x]);
  CYC(11);
  DspW(r - 2, 0x7f);
  CYC(10);
}

// RestoreInstrumentInformation ($071B)
static void RestoreInstrumentInformation(uint8 x) {
  uint8 *const ram = g.ram;
  uint8 b = ram[kBackupSrcn + x];
  CYC(11);
  if (b & 0x40) {
    CYC(4 + 8 + 8);  // RestoreMusicSample
    SetBackupSrcnAndGetTable(x);
    UpdateInstr(x);
    CYC(4);
  } else {
    CYC(2 + 4);
    if (!ram[kInstrument + x]) {
      CYC(4 + 4 + 5);
      return;
    }
    CYC(2 + 2 + 8);
    SetInstrument(x, ram[kInstrument + x] - 1);
  }
  CYC(4);
  if (!(b & 0x80)) {
    CYC(4 + 5);
    return;
  }
  CYC(2 + 4);
  RestoreRemoteGain(x);
}

// UseGainInstead ($073E; remote code "address" $01xx: GAIN xx)
static void UseGainInstead(uint8 x, uint8 y) {
  uint8 *const ram = g.ram;
  ram[kRemoteGain + x] = y;
  ram[kBackupSrcn + x] |= 0x80;
  CYC(11 + 8 + 16);
  if (TerminateIfSfxPlaying())
    return;
  RestoreRemoteGain(x);
}

// --- Remote code ---

static int ReadVcmds(uint8 x, bool remote);

// RunRemoteCode ($04BC) / RunRemoteCode2 ($04E9): the VCMDs at the channel's remote code
// address (or GAIN).
static void RunRemoteCodeFrom(uint8 x, uint16 table) {
  uint8 *const ram = g.ram;
  uint8 lo = ram[kTrackPtr + x], hi = ram[kTrackPtr + 1 + x];
  uint8 y = ram[table + x], a = ram[table + 1 + x];
  ram[kTrackPtr + x] = y, ram[kTrackPtr + 1 + x] = a;
  CYC((table == kRemoteAddr ? 28 : 32) + 12);
  if (a == 1) {
    CYC(2 + 8);
    UseGainInstead(x, y);
    CYC(4);
  } else {
    ram[CODE(kGateRemoteCode)] = 0x6f;
    CYC(4 + 2 + 5 + 8);
    ReadVcmds(x, true);
    ram[CODE(kGateRemoteCode)] = 0xf4;
    CYC(2 + 5);
  }
  ram[kTrackPtr + 1 + x] = hi, ram[kTrackPtr + x] = lo;
  CYC(23);
}

static void RunRemoteCode(uint8 x) { RunRemoteCodeFrom(x, kRemoteAddr); }
static void RunRemoteCode2(uint8 x) { RunRemoteCodeFrom(x, kRemoteAddr2); }

static void ClearNonKonRemoteCode(uint8 x) {  // $12F4
  uint8 *const ram = g.ram;
  ram[kRemoteAddr + 1 + x] = ram[kRemoteAddr + x] = 0;
  ram[kRemoteTimeValue + x] = ram[kRemoteTimeLeft + x] = ram[kRemoteType + x] = 0;
  CYC(37);
}

static void ClearKonRemoteCode(uint8 x) {  // $130B
  uint8 *const ram = g.ram;
  ram[kRemoteAddr2 + 1 + x] = ram[kRemoteAddr2 + x] = ram[kRemoteType2 + x] = 0;
  CYC(25);
}

// ClearRemoteCodeAddressesAndOpenGate ($12E3)
static void ClearRemoteCodeAndOpenGate(uint8 x) {
  g.ram[CODE(kGateRemoteCode)] = 0xf4;
  CYC(2 + 5 + 8);
  ClearKonRemoteCode(x);
  CYC(8);
  ClearNonKonRemoteCode(x);
  CYC(5);
}

// --- Notes ---

// NoteVCMD ($04FE): note / tie / rest / percussion A on channel X (music, or SFX when
// $48 = 0).
static void NoteVCMD(uint8 x, uint8 a) {
  uint8 *const ram = g.ram;
  CYC(2);
  if (a >= 0xd0) {  // percussion
    ram[kInstrument + x] = a;
    CYC(4 + 5 + 2 + 8);
    a = SetupPercInstrument(a - 1);
    CYC(8);
    a = ApplyInstrument(x, a, 7);
  } else {
    CYC(2 + 2);
    if (a >= 0xc6) {
      CYC(2);
      if (a == 0xc6) {
        CYC(4 + 5);
        return;
      }
      ram[kInRest + x] = 1;  // .if_rest
      CYC(2 + 8);
      if (TerminateIfSfxPlaying())
        return;
      CYC(7);
      uint8 gate = ram[CODE(kGateRestKeyOff)];
      if (gate == 0x2f) {
        CYC(4 + 5);
        return;
      }
      if (gate != 0xf0)
        Unsupported("rest gate");
      if (Br(ram[kRemoteType + x] == 3)) {
        CYC(5);
        return;
      }
      if (Br(RemoteCodeType6(x))) {
        CYC(5);
        return;
      }
      CYC(8 + 3);
      KeyOffVoices(ram[kCurBit]);
      ram[kLegatoKeyed] &= ~ram[kCurBit];
      CYC(6 + 5);
      return;
    }
    CYC(4);
  }
  uint8 note = a & 0x7f;  // NormalNote
  ram[kInRest + x] = 0;
  CYC(17);
  if (!ram[kCurBit]) {  // NoPitchAdjust
    ram[kPitch + x] = 0;
    CYC(4 + 12);
  } else {
    CYC(2);
    bool restore;
    if (RemoteCodeType6(x)) {
      CYC(4);
      restore = true;
    } else {
      CYC(2 + 7);
      restore = Br(ram[kRemoteType + x] != 5) == false;
    }
    if (restore) {
      ram[kBackupSrcn + x] &= 0x7f;
      CYC(21);
      RestoreInstrumentInformation(x);
    }
    CYC(7);
    if (ram[kRemoteType + x] == 1) {
      ram[kRemoteTimeLeft + x] = ram[kRemoteTimeValue + x];
      CYC(2 + 11);
    } else {
      CYC(4);
    }
    CYC(5);
    if (!Br(!ram[kRemoteAddr2 + 1 + x])) {
      CYC(5);
      if (!Br(!(ram[kRemoteType2 + x] & 0x80))) {
        CYC(8);
        RunRemoteCode2(x);
      }
    }
    ram[kPitch + x] = ram[kTuning + x];
    note = note + ram[kTranspose] + ram[kHTune + x] + ram[kArpDelta + x];
    CYC(38);
  }
  ram[kPitch + 1 + x] = note;
  ram[kVibPhase + x] = ram[kTremPhase + x] = ram[kVibCount + x] = 0;
  ram[kVibFadeCount + x] = ram[kTremCount + x] = 0;
  ram[kVolChanged] |= ram[kCurBit];
  ram[kKeyOnShadow] |= ram[kCurBit];
  CYC(51);
  if (Br(!ram[kCurBit]) == false) {
    uint8 len = ram[kPitchEnvLen + x];
    ram[kSlideCount + x] = len;
    CYC(10);
    if (!Br(!len)) {  // pitch envelope
      ram[kSlideDelay + x] = ram[kPitchEnvDelay + x];
      CYC(15);
      if (!Br(ram[kPitchEnvDir + x] != 0)) {
        ram[kPitch + 1 + x] -= ram[kPitchEnvSemis + x];
        CYC(18);
      }
      CYC(20);
      CalcPortamentoDelta(x, ram[kPitchEnvSemis + x] + ram[kPitch + 1 + x]);
    }
  }
  CYC(8);
  DDEEFix(x);
  SetPitch(x);
}

// L_09CD ($0640) + DDEEFix: a pitch slide step.
static void PitchSlideNow(uint8 x) {
  CYC(2 + 5 + 8);
  AddFadeDelta(x, 0xb0, --g.ram[kSlideCount + x] == 0);
  DDEEFix(x);
}

// L_09CDWPreCheck ($0630): pitch slide (after its delay; not under a sound effect), then
// DDEEFix.
static void PitchSlideStep(uint8 x) {
  uint8 *const ram = g.ram;
  CYC(4);
  if (!Br(!ram[kSlideDelay + x])) {
    ram[kSlideDelay + x]--;
    CYC(5 + 4);
  } else {
    CYC(6);
    if (!Br(ram[kSfxChannels] & ram[kCurBit])) {
      ram[0x13] |= 0x80;
      CYC(4);
      PitchSlideNow(x);
      return;
    }
  }
  DDEEFix(x);
}

// --- Sound effects ---

// CALL GetNextSFXByte ($06C0)
static uint8 GetNextSfxByte(void) {
  uint8 *const ram = g.ram;
  uint8 x = ram[kCurCh];
  uint16 p = Word(kSfxPtr + x);
  uint8 a = ram[p++];
  ram[kSfxPtr + x] = (uint8)p, ram[kSfxPtr + 1 + x] = p >> 8;
  CYC(8 + ((uint8)p ? 31 : 34));
  return a;
}

// The loops over the music noise channels (NoiseSetVolLevelsNextCh steps $F2 through the
// voices' VOL L and $13 through the channel bits): NoiseBackupThenZeroVolLevels ($0842) ...
static void ZeroMusicNoiseVols(uint8 bits) {
  uint8 *const ram = g.ram;
  ram[0x13] = 1;
  uint8 x = 0;
  do {
    bool c = bits & 1;
    bits >>= 1;
    CYC(4 + 4);
    if (c) {
      uint8 r = x << 3;
      ram[kNoiseVolL + x] = DspGet(r);
      CYC(2 + 3 + 5);
      DspW(r, 0);
      ram[kNoiseVolR + x] = DspGet(r + 1);
      CYC(5 + 4 + 3 + 5);
      DspW(r + 1, 0);
      ram[kNoiseZeroed] |= ram[0x13];
      CYC(5 + 6);
    } else {
      CYC(4);
    }
    x += 2;
    ram[0x13] <<= 1;
    CYC(8 + 21 + 4);
    Br(bits != 0);
  } while (bits);
  SetF2(x << 3);
  ram[0x12] = 0;
}

// ... and RestoreVolLevelsPostNoise ($06FF).
static void RestoreMusicNoiseVols(uint8 bits) {
  uint8 *const ram = g.ram;
  ram[0x13] = 1;
  uint8 x = 0;
  do {
    bool c = bits & 1;
    bits >>= 1;
    CYC(4 + 4);
    if (c) {
      uint8 r = x << 3;
      CYC(2 + 4);
      DspW(r, ram[kNoiseVolL + x]);
      CYC(4 + 4 + 4);
      DspW(r + 1, ram[kNoiseVolR + x]);
      ram[kNoiseZeroed] &= ~ram[0x13];
      CYC(4 + 3 + 6);
    } else {
      CYC(4);
    }
    x += 2;
    ram[0x13] <<= 1;
    CYC(8 + 21 + 4);
    Br(bits != 0);
  } while (bits);
  SetF2(x << 3);
  ram[0x12] = 0;
}

// EndSFX ($06CD)
static void EndSfx(uint8 x) {
  uint8 *const ram = g.ram;
  ram[kSfxPtr + 1 + x] = 0;
  uint8 a = ram[kSfxBit];
  ram[kSfxChannels] &= ~a;
  ram[kSfxNoise] &= ~a;
  CYC(22 + 8);
  EffectModifier();
  CYC(3);
  if (!Br(ram[kSfxNoise] != 0)) {  // .restoreMusicNoise
    ram[kNoisePrio] = 0;
    ram[kSfxPriority + x] = 0;
    CYC(14 + 8);
    ModifyNoise(ram[kMusicNoiseFreq]);
    uint8 b = ram[kMusicNoise] & ram[kNoiseZeroed];
    CYC(6);
    if (!Br(!b)) {
      ram[0x12] = b;
      CYC(24);
      RestoreMusicNoiseVols(b);
      CYC(3);
    }
  }
  RestoreInstrumentInformation(x);
}

// SetSFXInstrument ($087C): the 9-byte SFX instrument A into voice $46.
static void SetSfxInstrument(uint8 a) {
  uint8 *const ram = g.ram;
  uint8 i = a * 9;
  uint8 x = ram[kCurCh];
  uint8 r = x << 3;
  uint16 t1 = Word(CODE(kOpSfxInstr1)), t2 = Word(CODE(kOpSfxInstr2));
  CYC(30);
  for (int k = 0; k < 8; k++, i++, r++) {
    CYC(5 + 8 + 4);
    DspW(r, ram[(uint16)(t1 + i)]);
    CYC(4 + 5 + 2 + 2 + 5 + (k < 7 ? 2 : 0));
  }
  ram[0x12] = 0;
  ram[kPitchMult + x] = ram[(uint16)(t2 + i)];
  ram[kPitchSubMult + x] = 0;
  CYC(27);
}

static void PauseMusic(void) {  // $09FD
  uint8 *const ram = g.ram;
  ram[kSpeedUpBackup] = ram[kTempoAdd];
  ram[kTempoAdd] = 0;
  ram[kPauseMusic] = 1;
  ram[kFlg] |= 0x40;
  CYC(32);
}

static void UnpauseMusic(bool silent) {  // $0982 / $0992
  uint8 *const ram = g.ram;
  if (silent) {
    ram[kPauseMusic] = 1;
    CYC(12);
    DspW(0x5c, 0xff);
    CYC(12);
    DspW(0x2c, 0);
    CYC(8);
    DspW(0x3c, 0);
    CYC(4 + 4);
  } else {
    ram[kPauseMusic] = 0;
    CYC(7);
  }
  ram[kTempoAdd] = ram[kSpeedUpBackup];  // .unsetMute
  ram[kFlg] &= ~0x40;
  CYC(13 + 3);
  SetFlgFromNckValue();
}

// $FD in SFX data ($078A): call code. The pause / unpause SFX jump to the engine's routines
// (a "JMP" in the hack's SFX data); anything else is the hack's own code.
static void SfxExecuteCode(void) {
  uint8 *const ram = g.ram;
  CYC(4 + 8 + 0);  // PUSH X, CALL FetchPtrFromSFXDataAndRET
  uint8 lo = GetNextSfxByte();
  CYC(2);
  uint16 t = lo | GetNextSfxByte() << 8;
  CYC(4 + 4 + 2 + 5);
  if (ram[t] != 0x5f)
    Unsupported("SFX calls the hack's code");
  uint16 j = Word(t + 1);
  CYC(3);
  if (j == CODE(kPauseMusicCode))
    PauseMusic();
  else if (j == CODE(kUnpauseMusic))
    UnpauseMusic(false);
  else if (j == CODE(kUnpauseMusicSilent))
    UnpauseMusic(true);
  else
    Unsupported("SFX calls the hack's code");
  CYC(4 + 4);  // POP X, BRA .getMoreSFXData
}

// HandleSFXVoice ($075C)
static void HandleSfxVoice(uint8 x) {
  uint8 *const ram = g.ram;
  CYC(2 + 5 + 2);
  if (Br(--ram[kSfxNoteTimer + x] != 0))
    goto process_pitch;
  for (;;) {  // .getMoreSFXData
    Guard();
    uint8 a = GetNextSfxByte();
    if (!Br(a != 0)) {
      CYC(3);
      EndSfx(x);
      return;
    }
    if (!Br(a & 0x80)) {
      ram[kSfxDurBackup + x] = a;
      CYC(6);
      a = GetNextSfxByte();
      if (!Br(a & 0x80)) {  // volume (left = right), maybe right
        uint8 r = x << 3;
        CYC(17);
        DspW(r, a);
        CYC(5 + 2);
        DspW(r + 1, a);
        CYC(5);
        a = GetNextSfxByte();
        if (!Br(a & 0x80)) {
          DspW(r + 1, a);
          CYC(4);
          a = GetNextSfxByte();
          CYC(4);
        }
      }
    }
    switch (a) {  // .noteOrCommand
    case 0xdd:  // pitch bend: a note, then as $EB
      CYC(6);
      a = GetNextSfxByte();
      CYC(8);
      NoteVCMD(x, a);
      CYC(3 + 8);
      KeyOnVoices(ram[kSfxBit]);
      goto pitch_bend;
    case 0xeb:
      CYC(10);
pitch_bend:
      ram[kSlideDelay + x] = GetNextSfxByte();
      CYC(5);
      ram[kSlideCount + x] = GetNextSfxByte();
      CYC(5 + 4);
      a = GetNextSfxByte();
      CYC(4 + 8);
      CalcPortamentoDelta(x, a);
      CYC(4);
      goto set_note_length;
    case 0xfd:
      CYC(14);
      SfxExecuteCode();
      continue;
    case 0xda:  // instrument / noise
      ram[kSfxNoise] &= ~ram[kSfxBit];
      CYC(18 + 3 + 6);
      for (;;) {  // .getInstrumentByte
        a = GetNextSfxByte();
        if (!Br(a & 0x80))
          break;
        a &= 0x1f;
        ram[kSfxNoise] |= ram[kSfxBit];
        CYC(13);
        if (!Br(!ram[kMusicNoise])) {
          uint8 b = ram[kMusicNoise] & ~(ram[kNoiseZeroed] | ram[kSfxNoise] | ram[kSfxChannels]);
          ram[0x12] = b;
          CYC(39);
          ZeroMusicNoiseVols(b);
          CYC(8);
        }
        CYC(8);
        ModifyNoise(a);
        CYC(4);
      }
      CYC(8);
      SetSfxInstrument(a);
      CYC(4 + 4);
      continue;
    case 0xfe:  // .loopSFX
      ram[kSfxPtr + 1 + x] = ram[kSfxPtrBackup + 1 + x];
      ram[kSfxPtr + x] = ram[kSfxPtrBackup + x];
      CYC(22 + 24);
      continue;
    case 0xff: {  // the last note again
      uint16 p = Word(kSfxPtr + x);
      CYC(22 + 4);
      if (!Br((uint8)p != 0))
        CYC(5);
      p--;
      ram[kSfxPtr + x] = (uint8)p, ram[kSfxPtr + 1 + x] = p >> 8;
      CYC(5 + 3 + 4 + 8);
      KeyOnVoices(ram[kSfxBit]);
      goto set_note_length;
    }
    default:  // .playNote
      CYC(24 + 8);
      NoteVCMD(x, a);
      CYC(3 + 2 + 4 + 2);
      if (Br(!ram[kInRest + x])) {
        CYC(8);
        KeyOnVoices(ram[kSfxBit]);
      } else {
        CYC(8);
        KeyOffVoices(ram[kSfxBit]);
        CYC(4);
      }
      goto set_note_length;
    }
  }
set_note_length:
  ram[kSfxNoteTimer + x] = ram[kSfxDurBackup + x];
  CYC(11);
process_pitch:
  CYC(4);
  if (!Br(!ram[kSlideDelay + x])) {
    ram[kSlideDelay + x]--;
    CYC(5 + 5);
    return;
  }
  CYC(4);
  if (!Br(!ram[kSlideCount + x])) {
    CYC(8);
    PitchSlideNow(x);
    CYC(3);
    SetPitch(x);
    return;
  }
  CYC(2 + 5);
  if (Br(ram[kSfxNoteTimer + x] != 2)) {
    CYC(5);
    return;
  }
  CYC(3 + 3);
  KeyOffVoices(ram[kSfxBit]);
}

// ProcessSFX ($06A7): every channel's sound effect.
static void ProcessSfx(void) {
  uint8 *const ram = g.ram;
  ram[kCurBit] = 0;
  ram[kSfxBit] = 0x80;
  CYC(12);
  for (int x = 14; x >= 0; x -= 2) {
    CYC(4);
    if (!Br(!ram[kSfxPtr + 1 + x])) {
      ram[kCurCh] = x;
      CYC(4 + 8);
      HandleSfxVoice(x);
    }
    ram[kSfxBit] >>= 1;
    CYC(4 + 2 + 2);
    Br(x != 0);
  }
  CYC(4);
  EffectModifier();
}

// ProcessSFXInput ($08E2): SFX from port `port` (0, 1 or 3) on channel X ($10 = its bit,
// set by the caller). Returns the carry as the engine leaves it (carry_in when there's
// nothing to do).
static bool ProcessSfxInput(uint8 x, uint8 port, uint8 bit, bool carry_in) {
  uint8 *const ram = g.ram;
  ram[0x10] = bit;
  uint8 sfx = ram[kIn + port];
  CYC(5);
  if (!Br(sfx != 0)) {
    CYC(5);
    return carry_in;
  }
  uint8 i = sfx << 1;
  uint16 p;
  CYC(22);
  if (port == 1) {  // 1DFA: the jump / girder sequences
    p = i == 8 ? CODE(kApu1GirderSfx) : CODE(kApu1JumpSfx);
    CYC(2 + 2 + 2 + (i == 8 ? 4 + 8 : 2 + 8));
  } else if (port == 0) {
    p = ram[(uint16)(Word(CODE(kOpSfxTable0Lo)) + i)] | ram[(uint16)(Word(CODE(kOpSfxTable0Hi)) + i)] << 8;
    CYC(4 + 18);
  } else {
    p = ram[(uint16)(Word(CODE(kOpSfxTable1Lo)) + i)] | ram[(uint16)(Word(CODE(kOpSfxTable1Hi)) + i)] << 8;
    CYC(2 + 4 + 22);
  }
  uint8 prio = 0;
  CYC(15);
  if (ram[p] == 0xe0) {
    prio = ram[(uint16)(p + 1)];
    p += 2;
    CYC(4 + 18);
  } else {
    CYC(2 + 2 + 4);
  }
  SetWord(0x14, p);
  CYC(16);
  if (!Br(!ram[kSfxPtr + 1 + x])) {
    CYC(5);
    if (!Br(prio >= ram[kSfxPriority + x])) {
      CYC(4 + 5);
      return false;  // .noSFXOverwrite
    }
  }
  ram[kSfxPriority + x] = prio;
  ram[kCur + port] = sfx;
  CYC(19 + 8);
  KeyOffVoices(bit);
  ram[kSfxChannels] |= bit;
  ram[kSfxPtr + 1 + x] = ram[kSfxPtrBackup + 1 + x] = p >> 8;
  ram[kSfxPtr + x] = ram[kSfxPtrBackup + x] = (uint8)p;
  CYC(34 + 8);
  EffectModifier();
  ram[kSlideCount + x] = ram[kSlideDelay + x] = 0;
  ram[kSfxNoteTimer + x] = 2;
  CYC(25);
  return true;
}

// HandleYoshiDrums ($0975): mute the drum channels unless the drums are on (the gate's
// TSET1/TCLR1).
static void HandleYoshiDrums(void) {
  uint8 *const ram = g.ram;
  ram[kMuted] = 0;
  uint8 op = ram[CODE(kGateDrumSet)];
  if (op == 0x0e)
    ram[kMuted] |= ram[kDrumChannels];
  else if (op != 0x4e)
    Unsupported("Yoshi drum gate");
  CYC(17 + 3);
  KeyOffVoices(ram[kMuted]);
}

static void SetYoshiDrums(bool on) {  // EnableYoshiDrums / DisableYoshiDrums
  uint8 *p = &g.ram[CODE(kGateDrumSet)];
  *p = on ? *p | 0x40 : *p & ~0x40;
  CYC(on ? 12 : 10);
  HandleYoshiDrums();
}

// ProcessAPU1Input ($09D6, $1DFA). Returns the carry it leaves (SpeedUpMusic adds it to the
// tempo).
static bool ProcessApu1Input(void) {
  uint8 *const ram = g.ram;
  uint8 a = ram[kIn + 1];
  CYC(3);
  if (!Br(a != 0)) {
    CYC(5);
    return true;
  }
  if (a == 0xff)
    Unsupported("song upload");  // L_099C: on into the receive routine
  if (a >= 10) {
    CYC(2 + 2 + 2 + 4 + 5);
    return true;
  }
  CYC(2 + 2 + 2 + 2 + 2 + 2 + 2 + 6);  // the jump table
  switch (a) {
  case 1: case 4:  // CheckAPU1SFXPriority
    CYC(13);
    return ProcessSfxInput(14, 1, 0x80, false);
  case 2: SetYoshiDrums(true); return true;
  case 3: SetYoshiDrums(false); return false;
  case 5: ram[kSfxEcho] = 0; CYC(14); EffectModifier(); return true;     // ForceSFXEchoOff
  case 6: ram[kSfxEcho] = 0xff; CYC(12); EffectModifier(); return true;  // ForceSFXEchoOn
  case 7: a = 0x11; CYC(16); break;                                      // PlayPauseSFX
  case 8: a = 0x12; CYC(22); break;                                      // PlayUnpauseSFX
  default: a = 0x2c; CYC(26); break;                                     // PlayUnpauseSilentSFX
  }
  ram[kIn] = a;
  ram[kProtectSfx6] = a == 0x11 ? 0x11 : 0;
  return false;
}

// SubC_7_storeTo387 ($0EEB) / cmdE2 ($0EF0): tempo = A + $0387 (+ the carry).
static void SetTempo(uint8 a, bool carry) {
  uint8 *const ram = g.ram;
  ram[kTempo + 1] = a + ram[kTempoAdd] + carry;
  ram[kTempo] = 0;
  CYC(18);
}

// ProcessAPU0Input ($08CE, $1DF9; $80+: SpeedUpMusic)
static void ProcessApu0Input(bool carry) {
  uint8 *const ram = g.ram;
  CYC(3);
  if (Br(ram[kIn] & 0x80)) {
    ram[kTempoAdd] = 0x0a;
    CYC(2 + 8 + 8);
    SetTempo(ram[kTempo + 1], carry);
    ram[kIn + 3] = ram[kIn] = 0x1d;
    ram[kCur] = ram[kCur + 3] = 0;
    CYC(20 + 3 + 2);
  }
  CYC(13);
  ProcessSfxInput(12, 0, 0x40, carry);
}

// ReadInputRegister ($04AA): $00+x = the port's value if it changed, else 0.
static void ReadInputRegister(uint8 x) {
  uint8 *const ram = g.ram;
  uint8 v = AmkPortIn(g.c, x);
  uint8 old = ram[kPrev + x];
  ram[kPrev + x] = v;
  ram[kIn + x] = old != v ? v : 0;
  CYC(39);
}

// --- Hot patches ($FA $7F / $FA $FE): bytes of the engine's code set per bit ---

// HotPatchVCMDByBitProcessByte ($10EA): for each bit of $10 (7 of them), the storages of that
// bit in the storage set at `set` (a pointer to them, then their number per bit) get the
// byte for a clear or a set bit. $11-$17 and the code's own operand as the engine leaves
// them.
static void HotPatchProcessByte(uint16 set) {
  uint8 *const ram = g.ram;
  ram[0x11] = 0xf5;
  SetWord(0x12, set);
  uint16 slo = CODE(kHotPatchStoragePtrLo);
  ram[slo] = ram[set];
  ram[0x15] = ram[(uint16)(set + 1)];
  CYC(66);
  for (int bit = 0; bit < 7; bit++) {
    ram[0x14] = 0x6f;
    bool c = ram[0x10] & 1;
    ram[0x10] >>= 1;
    uint8 n = ram[(uint16)(set + 2 + bit)];
    CYC(35);
    if (!Br(!n)) {
      ram[0x14] = ram[slo];
      CYC(5 + 8);
      do {  // HotPatchVCMDByBitProcessStorages ($1119)
        uint16 s = Word(0x14);
        uint16 dst = Word(s);
        SetWord(0x16, dst);
        ram[dst] = ram[(uint16)(s + (c ? 3 : 2))];
        s += 4;
        SetWord(0x14, s);
        ram[slo] = (uint8)s;
        CYC(34 + 4 + 40 + (n > 1 ? 6 : 4));
      } while (--n);
      CYC(5);
    }
    CYC(4 + (bit < 6 ? 6 : 4));
  }
  CYC(5);
}

static uint8 GetCommandDataBody(void);

// HotPatchVCMDByBitByte0 ($10CB) on: byte A (bit 7: another byte follows) and the bytes
// after it.
static void HotPatchBytes(uint8 a) {
  uint8 *const ram = g.ram;
  ram[0x10] = a;
  bool more = a & 0x80;
  CYC(20);
  HotPatchProcessByte(CODE(kHotPatchSet0));
  CYC(4 + 8);  // HotPatchVCMDFetchNextByteIfMinus
  if (more) {
    CYC(4);
    a = GetCommandDataBody();
  } else {
    a = 0;
    CYC(12);
  }
  ram[0x10] = a;
  more = a & 0x80;
  CYC(20);
  HotPatchProcessByte(CODE(kHotPatchSet1));
  CYC(4);
  for (;;) {  // HotPatchVCMDByBitByteFetchLoop: bytes for bits without a function yet
    Guard();
    CYC(8);
    if (more) {
      CYC(4);
      more = GetCommandDataBody() & 0x80;
    } else {
      CYC(12);
    }
    if (!Br(more))
      break;
  }
  CYC(5);
}

// --- Music: the track data ---

// GetCommandDataFast ($0D6B): the next byte of channel X's track (without the CALL).
static uint8 GcdfBody(uint8 x) {
  uint8 *const ram = g.ram;
  uint16 p = Word(kTrackPtr + x);
  uint8 a = ram[p++];
  ram[kTrackPtr + x] = (uint8)p, ram[kTrackPtr + 1 + x] = p >> 8;
  CYC((uint8)p ? 22 : 25);
  return a;
}

// CALL GetCommandDataFast
static uint8 GetCommandDataFast(uint8 x) {
  CYC(8);
  return GcdfBody(x);
}

// GetCommandData ($0D69, channel $46), without the CALL ...
static uint8 GetCommandDataBody(void) {
  CYC(3);
  return GcdfBody(g.ram[kCurCh]);
}

// ... and with it.
static uint8 GetCommandData(void) {
  CYC(8);
  return GetCommandDataBody();
}

static void SkipCommandByte(uint8 x) {  // L_1260 ($0D6D), without the CALL
  uint16 p = Word(kTrackPtr + x) + 1;
  g.ram[kTrackPtr + x] = (uint8)p, g.ram[kTrackPtr + 1 + x] = p >> 8;
  CYC((uint8)p ? 16 : 19);
}

// SubC_00 ($1037): cmdF4 sub-commands $00 and $06 end here.
static void SubC_00(void) {
  uint8 *const ram = g.ram;
  CYC(8);
  HandleYoshiDrums();
  CYC(2 + 5);
  if (Br(!ram[kDrumChannels]))
    ram[kAmkFlags] &= ~1;
  else
    ram[kAmkFlags] |= 1;
  CYC(6 + 5);
}

static void SetEdl(uint8 a) {  // SetEDLVarDSP ($0FF2)
  g.ram[kEchoDelay] = a;
  CYC(9);
  DspW(0x7d, a);
  CYC(9);
}

// ModifyEchoDelay ($0D0A): the echo buffer for delay A. With an echo buffer before or after,
// it waits for the DSP to leave the old one and clears the new one, up to hundreds of
// milliseconds on the SPC700 (ticks are lost meanwhile): that tick runs there (once per
// song with echo). Without either, it only sets the registers.
static void ModifyEchoDelay(uint8 a) {
  uint8 *const ram = g.ram;
  if ((a & 0x0f) || (ram[kEchoDelay] & 0x0f))
    Unsupported("echo buffer moved");
  uint8 flg = DspGet(0x6c);
  CYC(21);
  DspW(0x6c, flg | 0x60);
  CYC(20);
  DspW(0x6d, 0xff);  // ESA
  CYC(5 + 4 + 8);
  SetEdl(0);
  ram[kMaxEchoDelay] = 0;
  CYC(5 + 3 + 4 + 4);
  SetFlgFromNckValue();
}

static void SetEchoVolDsp(void) {  // L_0EEB ($0FB2)
  CYC(5);
  DspW(0x2c, g.ram[kEchoVolL + 1]);
  CYC(9);
  DspW(0x3c, g.ram[kEchoVolR + 1]);
  CYC(10);
}

// SubC_table2_reserveBuffer ($0CF4, $FA $04)
static void ReserveBuffer(uint8 a) {
  uint8 *const ram = g.ram;
  uint8 gate = ram[CODE(kGateZeroEdl)];
  if (gate != 0x0f && gate != 0)
    Unsupported("EDL gate");
  CYC(a == 0 ? 4 : 2);  // .zeroEDLGate: BEQ (offset 0: on to the next instruction)
  if (a == 0 && gate) {  // .zeroEDL: the next one compares again
    ram[CODE(kGateZeroEdl)] = 0;
    CYC(5);
  } else {
    CYC(4);
    if (Br(a == ram[kMaxEchoDelay]) || !Br(a > ram[kMaxEchoDelay])) {
      CYC(8);
      SetEdl(a);
      ram[kFlg] &= 0x3f;
      CYC(5 + 4);
      SetFlgFromNckValue();
      return;
    }
  }
  ram[ram[CODE(kGateEchoWriteBit)]] &= ~0x20;  // .modifyEchoDelay: CLR1 (gate).5
  CYC(4);
  ModifyEchoDelay(a);
}

// cmdFB ($11A8): arpeggio / trill / glissando.
static void FetchArpLength(uint8 x) {  // cmdFB_fetchLength ($11F0)
  uint8 a = GetCommandDataFast(x);
  g.ram[kArpLength + x] = g.ram[kArpTimeLeft + x] = a;
  CYC(6 + 6 + 5);
}

static void CmdArpeggio(uint8 x, uint8 a) {
  uint8 *const ram = g.ram;
  if (Br(a & 0x80)) {  // .special
    ram[kArpType + x] = (a & 0x7f) + 1;
    ram[kArpNoteCount + x] = ram[CODE(kGateGlissCount)];
    CYC(2 + 2 + 6 + 2 + 6 + 8);
    FetchArpLength(x);
    ram[kArpSpecial + x] = GetCommandDataFast(x);
    ram[kArpDelta + x] = 0;
    CYC(6 + 2 + 6 + 5);
    return;
  }
  ram[kArpNoteCount + x] = a;
  CYC(6 + 4 + 8);
  FetchArpLength(x);
  ram[kArpNotePtr + x] = ram[kTrackPtr + x];
  ram[kArpNotePtr + 1 + x] = ram[kTrackPtr + 1 + x];
  ram[kArpNoteIndex + x] = ram[kArpDelta + x] = ram[kArpType + x] = ram[kArpSpecial + x] = 0;
  CYC(46 + 4 + 2);
  if (Br(a == 0)) {
    CYC(5);
    return;
  }
  for (uint8 y = a; y; y--) {
    CYC(4);
    GetCommandDataFast(x);
    CYC(4 + 4 + (y > 1 ? 2 : 0));
  }
  CYC(5);
}

// cmdFC ($127C): remote code.
static void CmdRemoteCode(uint8 x, uint8 lo) {
  uint8 *const ram = g.ram;
  CYC(4);
  uint8 hi = GetCommandDataFast(x);
  CYC(4);
  uint8 type = GetCommandDataFast(x);
  switch (type) {
  case 0:  // ClearRemoteCodeAddressesPre
    CYC(4 + 4 + 4 + 8);
    SkipCommandByte(x);
    ClearRemoteCodeAndOpenGate(x);
    return;
  case 0xff: case 6:  // .noteStartCommand
    ram[kRemoteType2 + x] = type;
    ram[kRemoteAddr2 + 1 + x] = hi;
    ram[kRemoteAddr2 + x] = lo;
    CYC((type == 6 ? 16 : 8) + 26 + 3);
    SkipCommandByte(x);
    return;
  case 4: {  // .immediateCall
    uint8 l = ram[kRemoteAddr + x], h = ram[kRemoteAddr + 1 + x];
    ram[0x14] = l, ram[0x15] = h;
    ram[kRemoteAddr + 1 + x] = hi;
    ram[kRemoteAddr + x] = lo;
    CYC(12 + 51 + 8);
    RunRemoteCode(x);
    ram[kRemoteAddr + 1 + x] = h;
    ram[kRemoteAddr + x] = l;
    CYC(20 + 4 + 3);
    SkipCommandByte(x);
    return;
  }
  case 7:
    CYC(20 + 4 + 4 + 8);
    SkipCommandByte(x);
    ClearNonKonRemoteCode(x);
    return;
  case 8:
    CYC(24 + 4 + 4 + 8);
    SkipCommandByte(x);
    ClearKonRemoteCode(x);
    return;
  default:
    ram[kRemoteAddr + 1 + x] = hi;
    ram[kRemoteAddr + x] = lo;
    ram[kRemoteType + x] = type;
    CYC(22 + 4 + 6 + 4 + 6 + 2 + 6);
    ram[kRemoteTimeValue + x] = GetCommandDataFast(x);
    CYC(6 + 5);
    return;
  }
}

// cmdFA ($1089): $7F preset hot patch, $FE hot patch bits, else SubC_table2.
static void CmdFA(uint8 x, uint8 a) {
  uint8 *const ram = g.ram;
  CYC(2);
  if (Br(a == 0x7f)) {  // HotPatchPresetVCMD ($10AA)
    a = GetCommandData();
    uint8 lo = ram[kTrackPtr + x], hi = ram[kTrackPtr + 1 + x];
    uint16 p = CODE(kHotPatchPresets) + (uint8)(a << 1);
    ram[kTrackPtr + x] = (uint8)p, ram[kTrackPtr + 1 + x] = p >> 8;
    CYC(36);
    a = GetCommandDataFast(x);
    CYC(8);
    HotPatchBytes(a);
    ram[kTrackPtr + 1 + x] = hi, ram[kTrackPtr + x] = lo;
    CYC(3 + 23);
    return;
  }
  CYC(2);
  if (Br(a == 0xfe)) {  // HotPatchVCMDByBit ($10C8)
    a = GetCommandData();
    HotPatchBytes(a);
    return;
  }
  // $14/$15 = SubC_table2 (+ $100 with the ASL's carry): the jump table's pointer.
  SetWord(0x14, CODE(kSubCTable2Plus1) + (a & 0x80 ? 0x100 : 0) - 1);
  CYC(5 + 5 + 2 + 2 + 5 + 6 + 4 + 6 + 6 + 4 + 4);
  uint8 p = GetCommandData();
  CYC(4 + 5);
  switch (a) {
  case 0: ram[kMusicPMod] = p; CYC(4 + 4); EffectModifier(); return;  // .PitchMod
  case 1: {  // .GAIN ($0DD1)
    CYC(8);
    uint16 b = SetBackupSrcnAndGetTable(x);
    ram[b + 3] = p;
    ram[b + 1] &= 0x7f;
    CYC(38 - 8);
    UpdateInstr(x);
    return;
  }
  case 2: ram[kHTune + x] = p; CYC(11); return;  // .HFDTune
  case 3: ram[kVolumeMult + x] = p; ram[kVolChanged] |= ram[kCurBit]; CYC(21); return;  // .superVolume
  case 4: ReserveBuffer(p); return;
  case 6: ram[kSecondVTable] = p; ram[kVolChanged] = 0xff; CYC(14); return;  // .manualVTable
  default: Unsupported("$FA sub-command");
  }
}

// cmdF4 ($101B) sub-commands.
static void CmdF4(uint8 a) {
  uint8 *const ram = g.ram;
  CYC(10);
  switch (a) {
  case 0: ram[kDrumChannels] ^= 0x20; CYC(5); SubC_00(); return;
  case 1: {  // legato
    uint8 b = ram[kCurBit];
    ram[kLegatoKeyed] &= ~b;
    ram[kLegato] ^= b;
    CYC(23);
    return;
  }
  case 2: ram[kWaitTime] ^= 3; CYC(10); return;
  case 3: ram[kMusicEcho] ^= ram[kCurBit]; CYC(6 + 4); EffectModifier(); return;
  case 5:  // sync
    ram[kOutPorts + 1] = ram[kOutPorts] = 0;
    ram[kAmkFlags] ^= 2;
    CYC(22);
    return;
  case 6: ram[kDrumChannels] ^= ram[kCurBit]; CYC(10); SubC_00(); return;
  case 7: ram[kTempoAdd] = 0; CYC(2 + 8); SetTempo(ram[kTempo + 1], false); return;
  case 8: ram[kSecondVTable] = 1; CYC(10); return;
  case 9: {  // SubC_9 ($0736): the instrument again
    uint8 x = ram[kCurCh];
    ram[kBackupSrcn + x] = 0;
    CYC(8 + 10 + 6 + 4);
    RestoreInstrumentInformation(x);
    return;
  }
  default: Unsupported("$F4 sub-command");
  }
}

// L_0D40 ($0D56): VCMD $DA-$FF with its first parameter, then the command (each through its
// RET). (The dispatcher's ASL leaves the carry set: $E2 / $E3 add it to the tempo.)
static void Dispatch(uint8 x, uint8 cmd) {
  uint8 *const ram = g.ram;
  uint8 len = ram[(uint16)(CODE(kCmdLength) + cmd)];
  uint8 a = 0;
  CYC(34);
  if (len == 1) {
    CYC(4 + 7);
  } else {
    CYC(2);
    a = GetCommandDataBody();
  }
  switch (cmd) {
  case 0xda:  // instrument
    ram[kBackupSrcn + x] = 0;
    ram[kMusicNoise] &= ~ram[kCurBit];
    CYC(19);
    SetInstrument(x, a);
    return;
  case 0xdb:  // pan
    ram[kPan + 1 + x] = a & 0x1f;
    ram[kSurround + x] = a & 0xc0;
    ram[kPan + x] = 0;
    ram[kVolChanged] |= ram[kCurBit];
    CYC(37);
    return;
  case 0xdc:  // pan fade
    ram[kPanFade + x] = a;
    CYC(10 + 4);
    SlideTo(0x80, GetCommandDataFast(x), a);
    return;
  case 0xde:  // vibrato
    ram[kVibDelay + x] = a;
    ram[kVibFadeLen + x] = 0;
    CYC(14);
    ram[kVibRate + x] = GetCommandDataFast(x);
    CYC(6);
    ram[kVibDepth + x] = GetCommandDataFast(x);
    CYC(10);
    return;
  case 0xdf: ram[kVibDepth + x] = a; CYC(10); return;   // vibrato off
  case 0xfd: ram[kTremDepth + x] = a; CYC(10); return;  // tremolo off
  case 0xe0:  // master volume
    ram[kMasterVol + 1] = a;
    ram[kMasterVol] = 0;
    ram[kVolChanged] = 0xff;
    CYC(19);
    return;
  case 0xe1: {  // master volume fade
    ram[kMasterFade] = a;
    CYC(4);
    uint8 t = GetCommandDataFast(x);
    ram[kMasterTarget] = t;
    CYC(12 + 8);
    SetWord(kMasterDelta, Divide16(t - ram[kMasterVol + 1], a, t >= ram[kMasterVol + 1]));
    CYC(10);
    return;
  }
  case 0xe2: SetTempo(a, true); return;
  case 0xe3: {  // tempo fade
    ram[kTempoFade] = a;
    CYC(4);
    uint8 t = GetCommandDataFast(x) + ram[kTempoAdd] + 1;
    ram[kTempoTarget] = t;
    CYC(16 + 8);
    SetWord(kTempoDelta, Divide16(t - ram[kTempo + 1], a, t >= ram[kTempo + 1]));
    CYC(10);
    return;
  }
  case 0xe4: ram[kTranspose] = a; CYC(9); return;
  case 0xe5:  // tremolo
    ram[kTremDelay + x] = a;
    CYC(6);
    ram[kTremRate + x] = GetCommandDataFast(x);
    CYC(6);
    ram[kTremDepth + x] = GetCommandDataFast(x);
    CYC(10);
    return;
  case 0xe6:  // loop section
    if (!Br(a != 0)) {
      ram[kLoopSectionCount + x] = 0xff;
      ram[kLoopSectionPtr + x] = ram[kTrackPtr + x];
      ram[kLoopSectionPtr + 1 + x] = ram[kTrackPtr + 1 + x];
      CYC(33);
    } else {
      uint8 n = ram[kLoopSectionCount + x] - 1;
      CYC(7);
      if (Br(n == 0)) {
        CYC(5);
        return;
      }
      CYC(2);
      if (!Br(n != 0xfe))
        CYC(2);
      ram[kLoopSectionCount + x] = n == 0xfe ? a : n;
      ram[kTrackPtr + x] = ram[kLoopSectionPtr + x];
      ram[kTrackPtr + 1 + x] = ram[kLoopSectionPtr + 1 + x];
      CYC(32);
    }
    return;
  case 0xe7:  // volume
    ram[kVolume + 1 + x] = a;
    ram[kVolume + x] = 0;
    ram[kVolChanged] |= ram[kCurBit];
    CYC(29);
    return;
  case 0xe8:  // volume fade
    ram[kVolFade + x] = a;
    CYC(14 + 4);
    SlideTo(0x40, GetCommandDataFast(x), a);
    return;
  case 0xe9: {  // subroutine
    CYC(4);
    uint8 hi = GetCommandDataFast(x);
    CYC(4);
    ram[kRepeat + x] = GetCommandDataFast(x);
    ram[kLoopReturn + x] = ram[kTrackPtr + x];
    ram[kLoopReturn + 1 + x] = ram[kTrackPtr + 1 + x];
    ram[kTrackPtr + 1 + x] = ram[kLoopStart + 1 + x] = hi;
    ram[kTrackPtr + x] = ram[kLoopStart + x] = a;
    CYC(60);
    return;
  }
  case 0xea: {  // vibrato fade
    ram[kVibFadeLen + x] = a;
    uint8 d = ram[kVibDepth + x], y = 0;
    ram[kVibFadeStart + x] = d;
    Div(&d, &y, a);
    ram[kVibFadeDelta + x] = d;
    CYC(52);
    return;
  }
  case 0xeb: case 0xec:  // pitch envelope (release / attack)
    ram[kPitchEnvDir + x] = cmd == 0xeb;
    ram[kPitchEnvDelay + x] = a;
    CYC((cmd == 0xeb ? 6 : 2) + 6 + 2 + 6);
    ram[kPitchEnvLen + x] = GetCommandDataFast(x);
    CYC(6);
    ram[kPitchEnvSemis + x] = GetCommandDataFast(x);
    CYC(6 + 5);
    return;
  case 0xed: {  // ADSR / GAIN
    CYC(8);
    uint16 b = SetBackupSrcnAndGetTable(x);
    a ^= 0x80;
    ram[b + 1] = a;
    CYC(2 + 4 + 2 + 7);
    uint8 v = GetCommandData();
    CYC(2 + 4);
    Br(a & 0x80);
    if (!(a & 0x80))
      CYC(2);
    ram[b + ((a & 0x80) ? 2 : 3)] = v;
    CYC(11);
    UpdateInstr(x);
    return;
  }
  case 0xee: ram[kTuning + x] = a; CYC(11); return;
  case 0xef:  // echo on
    ram[kMusicEcho] = a;
    CYC(4 + 8);
    EffectModifier();
    ram[kEchoVolL] = 0, ram[kEchoVolL + 1] = GetCommandDataFast(x);
    CYC(2 + 5);
    ram[kEchoVolR] = 0, ram[kEchoVolR + 1] = GetCommandDataFast(x);
    CYC(2 + 5);
    SetEchoVolDsp();
    return;
  case 0xf0:  // echo off
    ram[kMusicEcho] = 0;
    SetWord(kEchoVolL, 0), SetWord(kEchoVolR, 0);
    CYC(16 + 8);
    EffectModifier();
    CYC(8);
    SetEchoVolDsp();
    ram[kFlg] |= 0x20;
    CYC(4);
    SetFlgFromNckValue();
    return;
  case 0xf1: {  // echo delay, feedback, filter
    CYC(4);
    if (Br(a == ram[kMaxEchoDelay]) || (!Br(a > ram[kMaxEchoDelay]))) {
      CYC(8);
      SetEdl(a);
      CYC(4);
    } else {
      CYC(8);
      ModifyEchoDelay(a);
    }
    ram[kFlg] &= 0x1f;
    CYC(5 + 8);
    SetFlgFromNckValue();
    uint8 fb = GetCommandData();
    CYC(2);
    DspW(0x0d, fb);
    CYC(5);
    uint8 i = GetCommandDataFast(x) << 3;
    CYC(2 + 9 + 2 + 5);
    for (int r = 0x0f; r < 0x80; r += 0x10, i++) {
      CYC(5);
      DspW(r, ram[(uint16)(CODE(kEchoFilter) + i)]);
      CYC(4 + 2 + 2 + 5 + (r < 0x7f ? 4 : 2));
    }
    CYC(4);
    SetEchoVolDsp();
    return;
  }
  case 0xf2: {  // echo volume fade
    ram[kEchoFade] = a;
    CYC(4);
    uint8 t = GetCommandDataFast(x);
    ram[kEchoTargetL] = t;
    CYC(4 + 3 + 2 + 3 + 8);
    SetWord(kEchoDeltaL, Divide16(t - ram[kEchoVolL + 1], a, t >= ram[kEchoVolL + 1]));
    CYC(5);
    t = GetCommandDataFast(x);
    ram[kEchoTargetR] = t;
    CYC(4 + 3 + 2 + 3 + 8);
    SetWord(kEchoDeltaR, Divide16(t - ram[kEchoVolR + 1], a, t >= ram[kEchoVolR + 1]));
    CYC(10);
    return;
  }
  case 0xf3: {  // sample
    CYC(8);
    uint16 b = SetBackupSrcnAndGetTable(x);
    ram[b] = a;
    CYC(2 + 7);
    ram[b + 4] = GetCommandData();
    CYC(2 + 7 + 4);
    uint8 gate = ram[CODE(kGateClearSubmult)];
    if (gate == 0) {
      ram[b + 5] = 0;
      CYC(11);
    } else if (gate != 0x05) {
      Unsupported("$F3 gate");
    }
    CYC(4);
    UpdateInstr(x);
    return;
  }
  case 0xf4: CmdF4(a); return;
  case 0xf5:  // FIR filter
    CYC(2);
    DspW(0x0f, a);
    CYC(5);
    for (int r = 0x1f; r < 0x80; r += 0x10) {
      CYC(2 + 5 + 2);
      uint8 v = GetCommandData();
      DspW(r, v);
      CYC(4 + 4);
    }
    SetF2(0x8f);
    CYC(2 + 5 + 4 + 5);
    return;
  case 0xf6:  // DSP write
  {
    CYC(4);
    uint8 v = GetCommandDataFast(x);
    CYC(4 + 4);
    DspWrite(a, v);
    return;
  }
  case 0xf8:  // noise
    ram[kMusicNoise] |= ram[kCurBit];
    ram[kMusicNoiseFreq] = a & 0x1f;
    CYC(18);
    if (!Br(ram[kSfxNoise] != 0)) {
      CYC(8);
      ModifyNoise(a);
    }
    EffectModifier();
    return;
  case 0xf9:  // data to the SNES
    ram[kOutPorts + 1] = a;
    CYC(5);
    ram[kOutPorts] = GetCommandDataFast(x);
    CYC(10);
    return;
  case 0xfa: CmdFA(x, a); return;
  case 0xfb: CmdArpeggio(x, a); return;
  case 0xfc: CmdRemoteCode(x, a); return;
  case 0xfe: ram[kPitchEnvLen + x] = a; CYC(11); return;  // pitch envelope off
  default: Unsupported("VCMD jumps to $0000");          // $DD here, $F7, $FF
  }
}

// L_0CA8 ($0BDA) .. L_0CB3: a note (or tie / rest) read from the track; through the BRA
// to L_0CC9.
static void MusicNote(uint8 x, uint8 a) {
  uint8 *const ram = g.ram;
  ram[0x10] = (ram[kSfxChannels] | ram[kMuted]) & ram[kCurBit];
  uint8 gate = ram[CODE(kGateRestOpcode)];
  bool skip;
  if (gate == 0xb0)
    skip = a >= 0xc6;
  else if (gate == 0xf0)
    skip = a == 0xc6;
  else
    Unsupported("rest opcode gate");
  CYC(21);
  if (!Br(skip)) {
    CYC(2);
    if (!Br(a >= 0xc8)) {
      ram[kPreviousNote + x] = a;
      CYC(6);
    }
  }
  CYC(3);
  if (!Br(ram[0x10] != 0)) {
    bool play = true;
    CYC(2);
    if (!Br(a >= 0xc6)) {
      CYC(5);
      if (!Br(!ram[kArpNoteCount + x])) {  // the arpeggio plays it
        ram[kArpTimeLeft + x] = 1;
        ram[kArpNoteIndex + x] = 0xff;
        play = false;
        CYC(25);
        if (!Br(ram[kArpType + x] != 2)) {
          CYC(13);
          if (!Br(--ram[kArpNoteCount + x] != 0)) {  // glissando over
            ram[kArpDelta + x] = 0;
            CYC(6);
            play = true;
          }
        }
      }
    }
    if (play) {
      CYC(2 + 8);
      NoteVCMD(x, a);
    }
  }
  uint8 d = ram[kDuration + x];  // L_0CB3
  ram[kDurCounter + x] = d;
  uint8 k = (d * ram[kDurPercent + x]) >> 8;
  CYC(28);
  if (!Br(k != 0))
    CYC(2);
  ram[kKeyOffTimer + x] = k ? k : 1;
  CYC(6 + 4);
}

// L_0C57 ($0B82): VCMDs until a note. Returns 1 (a note), 0 (the end of the channel's part
// of the pattern: on to the next pattern, after the BEQ there), 2 (remote code done: its
// RET counted).
static int ReadVcmds(uint8 x, bool remote) {
  uint8 *const ram = g.ram;
  for (;;) {
    Guard();
    uint8 a = GetCommandData();
    if (!Br(a != 0)) {
      uint8 gate = ram[CODE(kGateRemoteCode)];  // runningRemoteCodeGate
      if (gate == 0x6f) {
        if (!remote)
          Unsupported("remote code gate");
        CYC(5);
        return 2;
      }
      if (gate != 0xf4)
        Unsupported("remote code gate");
      CYC(4);
      if (Br(!ram[kRepeat + x])) {
        if (remote)
          Unsupported("pattern end in remote code");
        return 0;
      }
      CYC(5);
      uint16 r;
      if (Br(--ram[kRepeat + x] != 0)) {
        r = kLoopStart;
        CYC(15);
      } else {
        r = kLoopReturn;
        CYC(19);
      }
      ram[kTrackPtr + x] = ram[r + x];
      ram[kTrackPtr + 1 + x] = ram[r + 1 + x];
      CYC(5 + 4);
      continue;
    }
    if (!Br(a & 0x80)) {  // duration, maybe duration % and velocity
      ram[kDuration + x] = a;
      CYC(6);
      a = GetCommandDataFast(x);
      if (!Br(a & 0x80)) {
        ram[kDurPercent + x] = ram[(uint16)(CODE(kNoteDurations) + ((a >> 4) & 7))];
        CYC(35);
        uint8 v = a & 0x0f;
        if (!Br(!ram[kSecondVTable])) {
          v |= 0x10;
          CYC(2);
        }
        ram[kNoteVol + x] = ram[(uint16)(CODE(kVelocityValues) + v)];
        ram[kVolChanged] |= ram[kCurBit];
        CYC(19);
        a = GetCommandDataFast(x);
      }
    }
    CYC(2);
    if (!Br(a < 0xda)) {
      CYC(8);
      Dispatch(x, a);
      CYC(4);
      continue;
    }
    if (remote)
      Unsupported("note in remote code");
    MusicNote(x, a);
    return 1;
  }
}

// .jumpToIndirect ($1539): the word that ends at p (high byte first, read backwards).
static uint16 ReadaheadIndirect(uint16 p) {
  uint8 *const ram = g.ram;
  SetWord(0x14, p);
  uint8 hi = ram[p];
  p--;
  SetWord(0x14, p);
  CYC(31 + 4);  // ... and the BRA to L_10B2
  return ram[p] | hi << 8;
}

// ShouldSkipKeyOff ($14C0): reads ahead in the track; true (carry set): key off now.
// (False also runs remote code that waits for a note's end.)
static bool ShouldSkipKeyOff(uint8 x) {
  uint8 *const ram = g.ram;
  ram[0x11] = 0;
  uint16 p = Word(kTrackPtr + x);
  uint8 a;
  CYC(18);
  for (;;) {  // L_10B2
    Guard();
    SetWord(0x14, p);
    a = ram[p];
    CYC(8);
    if (Br(a == 0)) {  // .zeroVCMDCheckGate
      uint8 gz = ram[CODE(kGateZeroVcmd)];
      if (gz == 0x50) {
        CYC(4);
        break;  // .L_10D1
      }
      if (gz != 0x52)
        Unsupported("readahead gate");
      // .subroutineCheck
      bool c = !(ram[0x11] & 0x40);
      CYC(4 + 3);
      if (ram[0x11] & 0x80) {
        CYC(5 + 6 + 5 + 5);
        ram[0x11] = (ram[0x11] & ~8) | (c ? 8 : 0);
        p = Word(0x12);
        if (Br(c))
          continue;
        ram[0x11] &= ~0x40;
        CYC(4 + 6 + 6);
        p = ReadaheadIndirect(p - 2);
        continue;
      }
      CYC(7);  // .subroutineNoPreviousEntry
      if (ram[0x11] & 8) {
        CYC(7);
        break;
      }
      CYC(5 + 4);
      a = ram[kRepeat + x];
      if (Br(!a))
        break;
      a--;
      ram[0x11] = (ram[0x11] & ~8) | (c ? 8 : 0);
      CYC(2 + 6);
      uint8 lo = 0xe1;  // .subroutineExit
      if (Br(a == 0)) {
        CYC(5);
      } else if (Br(!c)) {
        CYC(5);
      } else {
        ram[0x11] &= ~0x40;
        lo = 0xf1;
        CYC(4 + 5 + 4);
      }
      CYC(5 + 6 + 4);
      p = ReadaheadIndirect(0x300 | (lo | ram[kCurCh]));
      continue;
    }
    if (!Br(a & 0x80)) {
      do {
        p++;
        SetWord(0x14, p);
        a = ram[p];
        CYC(6 + 6);
      } while (Br(!(a & 0x80)));  // BPL
    }
    CYC(2);
    if (Br(a == 0xc6)) {
      CYC(2 + 5);
      return false;  // .skip_keyoff
    }
    CYC(2);
    if (Br(a < 0xda)) {
      CYC(4);
      break;
    }
    CYC(2);
    if (!Br(a != 0xfb)) {
      a = ram[++p];
      p += (a & 0x80) ? 3 : (uint8)(a + 2);
      CYC(6 + 6 + ((a & 0x80) ? 2 + 2 + 4 : 4 + 2 + 2 + 4) + 5 + 5 + 4);
      continue;
    }
    CYC(2);
    if (Br(a == 0xfa)) {  // .FACommand
      CYC(6 + 6 + 2);
      if (Br(ram[++p] == 0xfe)) {
        do {
          p++;
          CYC(6 + 6);
        } while (Br(ram[p] & 0x80));
        CYC(4);
        p++;
        CYC(6 + 4);
      } else {
        p += 2;
        CYC(6 + 6 + 4);
      }
      continue;
    }
    CYC(2);
    if (a == 0xe6) {
      uint8 gl = ram[CODE(kGateLoopSection)];
      CYC(4);  // the gate's BEQ, taken (offset 0 when it's off)
      if (gl == 0x4e) {  // .loopSection
        CYC(6 + 6);
        if (!Br(ram[++p] != 0)) {
          ram[0x11] |= 0x20;
          p++;
          SetWord(0x16, p);
          CYC(4 + 6 + 5 + 5 + 4 + 4);
          continue;
        }
        if (ram[0x11] & 0x10) {  // .loopSectionNonZero
          ram[0x11] &= ~0x10;
          p++;
          CYC(7 + 4 + 6 + 4 + 4 + 4);
          continue;
        }
        ram[0x11] |= 0x10;
        CYC(5 + 4);
        if (ram[0x11] & 0x20) {
          p = Word(0x16);
          CYC(7 + 5 + 5 + 4 + 4 + 4);
          continue;
        }
        CYC(5 + 5 + 2);
        if (Br(ram[kLoopSectionCount + x] == 1)) {
          p++;
          CYC(6 + 4 + 4 + 4);
          continue;
        }
        CYC(5 + 5 + 4 + 6 + 4);
        p = ReadaheadIndirect(0x100 | (0xe1 | ram[kCurCh]));
        continue;
      }
      if (gl != 0)
        Unsupported("readahead gate");
      CYC(2);  // CMP #$E9
      CYC(2);  // its BEQ, not taken
    } else {
      CYC(2);  // the E6 gate's BEQ, not taken
      CYC(2);  // CMP #$E9
      if (a == 0xe9) {
        uint8 gs = ram[CODE(kGateSubroutine)];
        CYC(4);
        if (gs == 0x65) {  // .subroutine
          ram[0x11] |= 0x80;
          uint8 lo = ram[++p];
          uint8 hi = ram[++p];
          CYC(50);
          if (!Br(ram[++p] == 1)) {
            ram[0x11] |= 0x40;
            CYC(4);
          }
          p++;
          SetWord(0x12, p);
          p = lo | hi << 8;
          CYC(6 + 5 + 5 + 4 + 4 + 5 + 4 + 4);
          continue;
        }
        if (gs != 0)
          Unsupported("readahead gate");
      } else {
        CYC(2);
      }
    }
    p += ram[(uint16)(CODE(kCmdLength) + a)];
    CYC(9 + 14);
  }
  // .L_10D1 ($1599): a note, a rest or the end
  SetWord(0x14, p);
  ram[0x10] = a;
  CYC(4 + 2);
  if (TerminateOnLegatoEnable())
    return false;
  CYC(5);
  if (Br(ram[kInRest + x] != 0)) {
    CYC(2 + 5);
    return true;
  }
  if (!Br(RemoteCodeType6(x))) {
    CYC(5 + 2);
    if (Br(ram[kRemoteType + x] != 3)) {
      CYC(2 + 5);
      return true;
    }
  }
  CYC(5);
  if (!Br(ram[0x10] == 0xc7)) {
    CYC(4 + 3);  // (CBNE: 5, taken 7)
    if (!Br(ram[kDurCounter + x] != ram[kWaitTime])) {
      CYC(2 + 5);
      return true;
    }
  }
  if (Br(RemoteCodeType6(x))) {
    CYC(8);
    RunRemoteCode2(x);
  } else {
    CYC(8);
    RunRemoteCode(x);
  }
  CYC(2 + 5);
  return false;
}

// HandleArpeggio_nextNoteCheck: BEQ (key off) / BNE, bit 5 = ShouldSkipKeyOff's carry.
static void SetNextNoteCheck(bool c) {
  uint8 *p = &g.ram[CODE(kGateNextNoteCheck)];
  *p = c ? *p | 0x20 : *p & ~0x20;
  CYC(6);
}

// L_1170 ($16C3) + SetPitch: the vibrato offset for phase A added to $10/$11.
static void ApplyVibrato(uint8 x, uint8 a) {
  uint8 *const ram = g.ram;
  ram[0x12] = a;
  uint8 b = a << 2;
  if (a & 0x40)
    b = ~b;
  uint8 depth = ram[kVibDepth + x];
  uint16 off;
  CYC(8 + 4 + 8);
  if (depth >= 0xf1) {
    off = (depth & 0x0f) * b;
    CYC(4 + 11);
  } else {
    off = (depth * b) >> 8;
    CYC(2 + 17);
  }
  if (ram[0x12] & 0x80) {
    SetWord(0x12, off);
    off = Word(0x0e) - off;
    CYC(5 + 15);
  } else {
    CYC(7);
  }
  SetWord(0x10, off + Word(0x10));
  CYC(13);
  SetPitch(x);
}

// L_1140 ($16ED): SetPitch when $13.7 asks for it.
static void PitchIfFlagged(uint8 x) {
  if (g.ram[0x13] & 0x80) {
    CYC(7 + 3);
    SetPitch(x);
  } else {
    CYC(5 + 5);
  }
}

// L_10A1 ($15FA): a tick of a held note: remote code timers, key off, pitch bends, vibrato.
static void NoteTick(uint8 x) {
  uint8 *const ram = g.ram;
  CYC(7);
  if (!Br(ram[kRemoteType + x] != 1)) {
    CYC(13);
    if (!Br(--ram[kRemoteTimeLeft + x] != 0)) {
      CYC(8);
      RunRemoteCode(x);
    }
  }
  bool check;
  CYC(9);
  if (Br(--ram[kKeyOffTimer + x] == 0)) {
    check = true;  // .doKeyOffCheck
  } else {
    uint8 t = ram[kRemoteType + x];
    CYC(7);
    bool rc;
    if (Br(t == 2)) {
      rc = true;
    } else {
      CYC(2);
      rc = !Br(t != 5);
    }
    if (rc) {
      CYC(11);
      if (!Br(ram[kRemoteTimeValue + x] != ram[kKeyOffTimer + x])) {
        CYC(8);
        bool c = ShouldSkipKeyOff(x);
        SetNextNoteCheck(c);
        if (!Br(!c)) {
          CYC(8);
          RunRemoteCode(x);
        }
      }
    }
    CYC(3);
    check = ram[kDurCounter + x] == ram[kWaitTime];
    CYC(check ? 6 : 8);
  }
  if (check) {
    CYC(8);
    bool c = ShouldSkipKeyOff(x);
    SetNextNoteCheck(c);
    if (!Br(!c)) {
      CYC(8);
      KeyOffVoiceWithCheck();
    }
  }
  ram[0x13] &= ~0x80;
  CYC(8);
  bool slide;
  if (Br(!ram[kSlideCount + x])) {
    slide = false;
  } else {
    CYC(6);
    slide = Br(!(ram[kCurBit] & ram[kSfxChannels]));
  }
  if (slide) {
    CYC(8);
    PitchSlideStep(x);  // L_1111
  } else {  // L_10E4
    uint16 p = Word(kTrackPtr + x);
    CYC(8);
    if (!Br(ram[p] == 0xdd)) {
      CYC(8);
      DDEEFix(x);
      CYC(4);
    } else if (CYC(6), !Br(!(ram[kCurBit] & ram[kSfxChannels]))) {  // skip the $DD
      CYC(5);
      for (ram[0x10] = 4; ram[0x10]; ) {
        CYC(8);
        SkipCommandByte(x);
        CYC(--ram[0x10] ? 7 : 5);
      }
      CYC(4 + 8);
      PitchSlideStep(x);
    } else {  // $DD: a pitch bend right after the note
      CYC(8);
      SkipCommandByte(x);
      ram[kSlideDelay + x] = GetCommandDataFast(x);
      CYC(5);
      ram[kSlideCount + x] = GetCommandDataFast(x);
      CYC(5);
      uint8 a = GetCommandDataFast(x) + ram[kTranspose];
      CYC(2 + 3 + 4);  // ... and cmdDDAddHTuneValuesGate's BRA
      uint8 gd = ram[CODE(kGateDdHTune)];
      if (gd == 0) {
        a += ram[kHTune + x];
        CYC(7);
      } else if (gd != 0x04) {
        Unsupported("$DD gate");
      }
      CYC(8);
      CalcPortamentoDelta(x, a);
      CYC(8);
      PitchSlideStep(x);
    }
  }
  // L_1133 ($1686): vibrato
  CYC(4);
  if (Br(!ram[kVibDepth + x])) {
    PitchIfFlagged(x);
    return;
  }
  CYC(5);
  if (ram[kVibCount + x] != ram[kVibDelay + x]) {
    ram[kVibCount + x]++;
    CYC(8 + 5);
    PitchIfFlagged(x);
    return;
  }
  CYC(6 + 7);
  if (Br(!(ram[kPlayingVoices] & ram[kCurBit]))) {
    CYC(5);
    return;
  }
  uint8 fl = ram[kVibFadeLen + x];
  CYC(5);
  if (!Br(!fl)) {
    CYC(5);
    if (!Br(fl != ram[kVibFadeCount + x])) {
      ram[kVibDepth + x] = ram[kVibFadeStart + x];
      CYC(14);
    } else {
      CYC(5);
      uint8 d = 0;
      if (!Br(!ram[kVibFadeCount + x])) {
        d = ram[kVibDepth + x];
        CYC(4);
      }
      ram[kVibDepth + x] = d + ram[kVibFadeDelta + x];
      ram[kVibFadeCount + x]++;
      CYC(21);
    }
  }
  uint8 ph = ram[kVibPhase + x] + ram[kVibRate + x];
  ram[kVibPhase + x] = ph;
  CYC(18);
  ApplyVibrato(x, ph);
}

// HandleArpeggio ($11FA)
static void HandleArpeggio(uint8 x) {
  uint8 *const ram = g.ram;
  CYC(5);
  if (Br(!ram[kArpNoteCount + x])) {
    CYC(5);
    return;
  }
  uint8 gate = ram[CODE(kGateNextNoteCheck)];
  if (gate == 0xf0) {  // BEQ, not taken: don't prepare a note when the next one keys on
    uint8 w = ram[kWaitTime];
    CYC(2 + 3 + 5);
    if (!Br(w >= ram[kArpLength + x])) {
      CYC(4);
      if (Br(w >= ram[kDurCounter + x])) {
        CYC(5);
        return;
      }
    }
  } else if (gate == 0xd0) {
    CYC(4);
  } else {
    Unsupported("arpeggio gate");
  }
  uint8 t = --ram[kArpTimeLeft + x];
  CYC(13);
  if (!Br(t == 0)) {
    if (t != ram[kWaitTime]) {
      CYC(7 + 5);
      return;
    }
    CYC(5);
    if (TerminateOnLegatoEnable())  // .keyOffVoice
      return;
    CYC(3);
    KeyOffVoiceWithCheck();
    return;
  }
  uint8 a, type = ram[kArpType + x];  // .doStuff
  CYC(5);
  if (!Br(type == 0)) {
    a = ram[kArpDelta + x];
    CYC(2 + 5 + 2);
    if (Br(type == 1)) {
      a ^= ram[kArpSpecial + x];
      CYC(9);
    } else {
      a += ram[kArpSpecial + x];
      CYC(13 - 2);
    }
  } else {
    for (;;) {  // .normal
      Guard();
      uint8 i = ram[kArpNoteIndex + x] + 1;
      CYC(5 + 2 + 5);
      if (!Br(i != ram[kArpNoteCount + x])) {
        i = ram[kArpSpecial + x];
        CYC(5);
      }
      ram[kArpNoteIndex + x] = i;
      ram[0x14] = ram[kArpNotePtr + x];
      ram[0x15] = ram[kArpNotePtr + 1 + x];
      a = ram[(uint16)(Word(0x14) + i)];
      CYC(34);
      if (!Br(a == 0x80))
        break;
      ram[kArpSpecial + x] = i + 1;  // .setLoopPoint
      CYC(14);
    }
  }
  ram[kArpDelta + x] = a;
  ram[kArpTimeLeft + x] = ram[kArpLength + x];  // .playNote
  CYC(10 + 11);
  if (TerminateIfSfxPlaying())
    return;
  uint8 n = ram[kPreviousNote + x];
  uint8 rb = ram[CODE(kGateRestBranch)];
  if (rb != 0 && rb != 0x09)
    Unsupported("arpeggio rest gate");
  CYC(5 + 2);
  if (Br(n == 0xc7) && rb) {
    CYC(5);
    return;
  }
  CYC(8);
  NoteVCMD(x, n);
  if (TerminateOnLegatoEnable())
    return;
  ram[kKeyOnShadow] |= ram[kCurBit];
  CYC(6 + 5);
}

// L_0FDB ($13D8): a channel's volume / tremolo / pan fades, its VOL registers when changed.
static void ChannelFades(uint8 x) {
  uint8 *const ram = g.ram;
  CYC(4);
  if (!Br(!ram[kVolFade + x])) {
    ram[kVolChanged] |= ram[kCurBit];
    CYC(13 + 8);
    AddFadeDelta(x, 0x40, --ram[kVolFade + x] == 0);
  }
  uint8 y = ram[kTremDepth + x];
  CYC(4);
  bool trem = false;
  if (!Br(!y)) {
    CYC(5);
    if (ram[kTremCount + x] != ram[kTremDelay + x]) {
      ram[kTremCount + x]++;
      CYC(8 + 5);
    } else {
      CYC(6);
      trem = true;
    }
  }
  if (trem) {
    ram[kVolChanged] |= ram[kCurBit];
    uint8 a = ram[kTremPhase + x];
    CYC(11);
    if (Br(!(a & 0x80))) {
      a += ram[kTremRate + x];
      CYC(7);
    } else if (CYC(2), Br((uint8)(y + 1) != 0)) {
      a += ram[kTremRate + x];
      CYC(7);
    } else {
      a = 0x80;
      CYC(2 + 4);
    }
    ram[kTremPhase + x] = a;
    CYC(14);
    SetTremoloVolume(x, a);
    CYC(4);
  } else {
    CYC(13);
    SetVoiceVolume(x, ram[kNoteVol + x]);  // L_1013
  }
  CYC(4);
  if (Br(ram[kPanFade + x] != 0)) {  // BNE
    CYC(15);
    AddFadeDelta(x, 0x80, --ram[kPanFade + x] == 0);
  } else {
    CYC(6);
    if (!Br(ram[kCurBit] & ram[kVolChanged])) {
      CYC(5);
      return;
    }
  }
  ram[0x10] = ram[kPan + x];  // L_102D
  ram[0x11] = ram[kPan + 1 + x];
  CYC(17);
  SetVoiceVolDsp(x);
}

// HandleVoice ($16F1): between music ticks, the fades and the vibrato by fractions of a tick.
static void HandleVoice(uint8 x) {
  uint8 *const ram = g.ram;
  ram[0x13] &= ~0x80;
  CYC(8);
  if (!Br(!ram[kTremDepth + x])) {
    CYC(5);
    if (ram[kTremCount + x] == ram[kTremDelay + x]) {  // L_122D
      ram[0x13] |= 0x80;
      uint8 a = ((ram[kTempoAcc] * ram[kTremRate + x]) >> 8) + ram[kTremPhase + x];
      CYC(6 + 8 + 30);
      SetTremoloVolume(x, a);
    } else {
      CYC(8);
    }
  }
  ram[0x10] = ram[kPan + x];
  ram[0x11] = ram[kPan + 1 + x];
  CYC(21);
  if (Br(ram[kPanFade + x] != 0)) {
    CYC(20);
    AddScaledDelta(ram[kPan + 0x10 + x] | ram[kPan + 0x11 + x] << 8);
    CYC(8);
    SetVoiceVolDsp(x);
  } else if (ram[0x13] & 0x80) {
    CYC(7 + 8);
    SetVoiceVolDsp(x);
  } else {
    CYC(5 + 4);
  }
  ram[0x13] &= ~0x80;
  CYC(4 + 8);
  DDEEFix(x);
  CYC(4);
  if (!Br(!ram[kSlideCount + x])) {
    CYC(4);
    if (!Br(ram[kSlideDelay + x] != 0)) {
      ram[0x13] |= 0x80;  // L_11FF
      CYC(20 + 4);
      AddScaledDelta(ram[kPitch + 0x10 + x] | ram[kPitch + 0x11 + x] << 8);
    }
  }
  CYC(4);
  if (Br(!ram[kVibDepth + x])) {
    PitchIfFlagged(x);
    return;
  }
  CYC(5);
  if (ram[kVibCount + x] != ram[kVibDelay + x]) {
    CYC(8);
    PitchIfFlagged(x);
    return;
  }
  uint8 a = ((ram[kTempoAcc] * ram[kVibRate + x]) >> 8) + ram[kVibPhase + x];
  CYC(6 + 29);
  ApplyVibrato(x, a);
}

// --- Music: songs and patterns ---

// L_0BA5 ($0ACF): the music stops (the SFX noise and voices stay).
static void StopMusic(void) {
  uint8 *const ram = g.ram;
  ram[kMusicNoiseFreq] = 0;
  uint8 a = ram[kFlg];
  ram[kFlg] &= 0x20;
  if (!ram[kSfxNoise])
    a = 0;
  CYC(20 + 4 + 8);
  ModifyNoise(a);
  CYC(8);
  KeyOffVoices(~ram[kSfxChannels]);
}

// CALL L_0BF0 ($0B15): the next word of the song's pattern list.
static uint16 ReadPatternWord(void) {
  uint8 *const ram = g.ram;
  uint16 p = Word(kPatternPtr);
  uint16 v = ram[p] | ram[(uint16)(p + 1)] << 8;
  SetWord(kPatternPtr, p + 2);
  CYC(8 + 41);
  return v;
}

// L_0C01 ($0B26): the next pattern (false: the song ended, StopMusic's RET counted).
static bool NextPattern(void) {
  uint8 *const ram = g.ram;
  for (;;) {
    Guard();
    uint16 w = ReadPatternWord();
    SetWord(0x16, w);
    CYC(5 + 2);
    if (Br(w >> 8))
      break;
    uint8 lo = (uint8)w;
    CYC(3);
    if (Br(!lo)) {
      ram[kCur + 2] = 0;  // L_0BA3
      CYC(4);
      StopMusic();
      return false;
    }
    uint8 n = --ram[kPatternLoop];
    CYC(4);
    if (Br(n == 0)) {
      SetWord(kPatternPtr, Word(kPatternPtr) + 2);
      CYC(16);
      continue;
    }
    if (!Br(!(n & 0x80))) {
      ram[kPatternLoop] = lo;
      CYC(4);
    }
    SetWord(kPatternPtr, ReadPatternWord());
    CYC(5 + 4);
  }
  uint16 p = Word(0x16);
  for (int y = 15; y >= 0; y--)
    ram[kTrackPtr + y] = ram[(uint16)(p + y)];
  ram[kCurBit] = 0x80;
  CYC(2 + 15 * 18 + 16 + 7);
  for (int x = 14; x >= 0; x -= 2) {
    CYC(4);
    if (!Br(!ram[kTrackPtr + 1 + x])) {
      ram[kDurCounter + x] = 1;
      CYC(2 + 5 + 4);
      if (!Br(ram[kInstrument + x] != 0)) {
        CYC(8);
        SetInstrument(x, 0);
      }
    }
    ram[kCurBit] >>= 1;
    CYC(4 + 2 + 2);
    Br(x != 0);
  }
  return true;
}

// PlaySong ($0A0F)
static void PlaySong(uint8 a) {
  uint8 *const ram = g.ram;
  ram[kSfxEcho] = 0;
  ram[kCur + 2] = a;
  ram[kSongWait] = 2;
  uint8 i = a << 1;
  uint8 lo = ram[(uint16)(Word(CODE(kOpSongPtrLo)) + i)];
  uint8 hi = ram[(uint16)(Word(CODE(kOpSongPtrHi)) + i)];
  ram[kPatternPtr] = lo, ram[kPatternPtr + 1] = hi;
  // The hot patches to their defaults: a zero, read from $0031.
  ram[kCurCh] = 0;
  ram[kTrackPtr] = 0x31, ram[kTrackPtr + 1] = 0;
  CYC(59 + 8);
  a = GetCommandData();
  HotPatchBytes(a);
  ram[kWaitTime] = 2;
  CYC(5);
  for (;;) {  // past the pattern list: the custom instruments
    Guard();
    uint16 w = ReadPatternWord();
    SetWord(0x16, w);
    CYC(5 + 2);
    if (!Br(w >> 8))
      break;
  }
  CYC(3);
  if (!Br(!ram[0x16])) {
    ReadPatternWord();
  }
  SetWord(kCustomInstr, Word(kPatternPtr));
  ram[kPatternPtr] = lo, ram[kPatternPtr + 1] = hi;
  ram[kCurBit] = 0x80;
  CYC(30);
  for (int x = 14; x >= 0; x -= 2) {
    ram[kPan + 1 + x] = 0x0a;
    CYC(2 + 6 + 8);
    ClearRemoteCodeAndOpenGate(x);
    ram[kVolume + 1 + x] = 0xff;
    ram[kSurround + x] = ram[kPan + x] = ram[kTuning + x] = 0;
    ram[kPanFade + x] = ram[kVolFade + x] = ram[kVibDepth + x] = ram[kTremDepth + x] = 0;
    ram[kHTune + x] = ram[kArpNoteIndex + x] = ram[kArpNoteCount + x] = ram[kArpDelta + x] = 0;
    CYC(102 - 16);
    if (!Br(ram[kSfxChannels] & ram[kCurBit])) {  // the pitch base stays for a sound effect
      ram[kPitchSubMult + x] = ram[kPitchMult + x] = 0;
      CYC(12);
    }
    ram[kCurBit] >>= 1;
    CYC(8);
    Br(x != 0);
  }
  ram[kMusicPMod] = ram[kMusicEcho] = ram[kMusicNoise] = ram[kSecondVTable] = 0;
  ram[kMasterFade] = ram[kEchoFade] = ram[kTempoFade] = ram[kTranspose] = 0;
  ram[kPauseMusic] = ram[kProtectSfx6] = ram[kProtectSfx7] = 0;
  ram[kDrumChannels] = ram[kMuted] = 0;
  ram[kMasterVol + 1] = 0xc0;
  ram[kTempo + 1] = 0x36;
  for (int y = 0x10; y; y--) {
    ram[kRepeat - 1 + y] = 0;
    ram[kArpSpecial - 1 + y] = 0;
    ram[kArpNotePtr - 1 + y] = 0;
    ram[kArpLength - 1 + y] = 0;
    ram[kPitchEnvLen - 1 + y] = 0;
    ram[kAmkFlags - 1 + y] = 0;
  }
  CYC(67 + 15 * 42 + 40 + 8);
  EffectModifier();
  CYC(4);
  StopMusic();
}

// L_0C46 ($0B6B) on: each channel's track; true when one reached the end of its part of the
// pattern (the next pattern, then all channels from the first again).
static bool MusicChannels(void) {
  uint8 *const ram = g.ram;
  ram[kKeyOnShadow] = 0;
  ram[kCurBit] = 1;
  CYC(11);
  for (uint8 x = 0; x < 16; x += 2) {
    ram[kCurCh] = x;
    CYC(4 + 4);
    if (Br(ram[kTrackPtr + 1 + x] != 0)) {
      CYC(5);
      if (Br(--ram[kDurCounter + x] == 0)) {
        if (ReadVcmds(x, false) == 0)
          return true;
      } else {
        CYC(3 + 8);
        NoteTick(x);
      }
    } else {
      CYC(3);
    }
    CYC(8);
    HandleArpeggio(x);
    ram[kCurBit] <<= 1;
    CYC(2 + 2 + 4);
    if (!Br(x == 14))
      CYC(3);
  }
  return false;
}

// ProcessAPU2Input ($0AFC): a new song or a fade-out from $1DFB, then the music's tick.
static void ProcessApu2Input(void) {
  uint8 *const ram = g.ram;
  CYC(2);
  if (ram[kAmkFlags] & 2) {
    SetWord(kOutPorts, Word(kOutPorts) + 1);
    CYC(5 + 6);
  } else {
    CYC(7);
  }
  uint8 a = ram[kIn + 2];
  CYC(2 + 3);
  if (Br(a & 0x80)) {  // FadeOut
    ram[kMasterFade] = 0xf0;
    ram[kMasterTarget] = 0;
    uint8 v = ram[kMasterVol + 1];
    CYC(17 + 8);
    SetWord(kMasterDelta, Divide16(-v, 0xf0, v == 0));
    CYC(5 + 4);
  } else if (!Br(a == 0)) {
    CYC(3);
    PlaySong(a);
    return;
  }
  CYC(3);  // L_0BE7
  if (Br(ram[kSongWait] != 0)) {
    if (--ram[kSongWait]) {
      CYC(7 + 5);
      return;
    }
    CYC(5);
    if (!NextPattern())
      return;
  } else {
    CYC(3);
    if (!Br(ram[kCur + 2] != 0)) {
      CYC(5);
      return;
    }
  }
  while (MusicChannels()) {
    if (!NextPattern())
      return;
  }
  // L_0CD2 ($0C3F): the global fades
  CYC(3);
  if (!Br(!ram[kTempoFade])) {
    if (--ram[kTempoFade]) {
      SetWord(kTempo, Word(kTempoDelta) + Word(kTempo));
      CYC(7 + 10);
    } else {
      SetWord(kTempo, Word(kTempoFade));
      CYC(5 + 5 + 4);
    }
    CYC(5);
  }
  CYC(3);
  if (!Br(!ram[kEchoFade])) {
    if (--ram[kEchoFade]) {
      SetWord(kEchoVolL, Word(kEchoDeltaL) + Word(kEchoVolL));
      SetWord(kEchoVolR, Word(kEchoDeltaR) + Word(kEchoVolR));
      CYC(7 + 25);
    } else {  // (the integer parts stay, the targets aren't used)
      ram[kEchoVolL] = 0;
      ram[kEchoVolR] = 0;
      CYC(5 + 17);
    }
    CYC(5 + 8);
    SetEchoVolDsp();
  }
  CYC(3);
  if (!Br(!ram[kMasterFade])) {
    if (--ram[kMasterFade]) {
      SetWord(kMasterVol, Word(kMasterDelta) + Word(kMasterVol));
      CYC(7 + 10);
    } else {
      SetWord(kMasterVol, Word(kMasterFade));
      CYC(5 + 5 + 4);
    }
    ram[kVolChanged] = 0xff;
    CYC(5 + 5);
  }
  ram[kCurBit] = 0x80;
  CYC(7);
  for (int x = 14; x >= 0; x -= 2) {
    CYC(4);
    if (!Br(!ram[kTrackPtr + 1 + x])) {
      CYC(8);
      ChannelFades(x);
    }
    ram[kCurBit] >>= 1;
    CYC(8);
    Br(x != 0);
  }
  ram[kVolChanged] = 0;
  uint8 k = ~ram[kSfxChannels] & ram[kKeyOnShadow];
  ram[0x12] = k;
  uint8 old = ram[kLegatoKeyed];
  ram[kLegatoKeyed] = old | k;
  CYC(46);
  KeyOnVoices(~(old & ram[kLegato]) & k);
}

// --- The main loop's tick ---

// From the main loop's "MOV Y,$FD" (that saw the timer's count Y) until it's back there.
static void Amk109_Tick(AmkCtx *c, uint8 y) {
  g.c = c;
  g.ram = c->ram;
  g.d = (c->ver->flags & kAmk111) ? 4 : 0;
  g.guard = 0;
  uint8 *const ram = g.ram;
  uint16 m = y * 0x38;
  uint16 s = ram[kSfxTimeAcc] + (uint8)m;
  ram[kSfxTimeAcc] = (uint8)s;
  CYC(29);
  bool sfx_tick;
  if (!(c->ver->flags & kAmk111)) {
    sfx_tick = !Br(s <= 0xff);  // BCC
  } else {
    sfx_tick = Br(s > 0xff);  // BCS SFXTickOn
    if (!sfx_tick) {
      CYC(2);
      sfx_tick = !Br((m >> 8) == 0);
    }
  }
  if (sfx_tick) {
    ram[kSfxTicks]++;
    CYC(4 + 8);
    ProcessSfx();
    CYC(8);
    bool carry = ProcessApu1Input();
    CYC(8);
    ProcessApu0Input(carry);
    CYC(8 + 9);
    ProcessSfxInput(14, 3, 0x80, false);  // ProcessAPU3Input
    CYC(2 + 8);
    ReadInputRegister(0);
    CYC(8 + 2);
    ReadInputRegister(1);
    CYC(8 + 2 + 2);
    ReadInputRegister(3);
    CYC(4);
    if (!Br(!ram[kProtectSfx6])) {
      ram[kIn] = 0;
      CYC(5);
    }
    CYC(4);
    if (!Br(!ram[kProtectSfx7])) {
      ram[kIn + 3] = 0;
      CYC(5);
    }
  }
  m = ram[kTempo + 1] * y;
  s = ram[kTempoAcc] + (uint8)m;
  ram[kTempoAcc] = (uint8)s;
  CYC(25);
  bool music_tick = Br(s > 0xff);  // BCS SoundTickOn
  if (!music_tick) {
    CYC(2);
    music_tick = !Br((m >> 8) == 0);
  }
  if (music_tick) {
    CYC(4);
    if (!Br(ram[kPauseMusic] != 0)) {
      CYC(8);
      ProcessApu2Input();
    }
    CYC(2 + 8);
    ReadInputRegister(2);
    for (int i = 0; i < 4; i++)
      AmkPortOut(c, i, ram[kOutPorts + i]);
    CYC(81 - 2 - 8 - 39);
  } else {
    CYC(3);
    if (Br(!ram[kCur + 2]))
      return;
    ram[kCurBit] = 0x80;
    CYC(2 + 5);
    for (int x = 14; x >= 0; x -= 2) {
      CYC(4);
      if (!Br(!ram[kTrackPtr + 1 + x])) {
        CYC(8);
        HandleVoice(x);
      }
      ram[kCurBit] >>= 1;
      CYC(4 + 2 + 2);
      Br(x != 0);
    }
    CYC(4);
  }
}

// Recognised by tools/amk-driver/amk_versions.py (main loop, code end, hash; masks: the
// operands pointing to the hack's data and the gates, the bytes the engine patches itself).
const AmkVersion kAmkVersions109[] = {
  { "AMK 1.0.9", 0x042e, 0x188f, 0xfbfd2062,
    { 0x0515, 0x0889, 0x0894, 0x0905, 0x0909, 0x090e, 0x0912, 0x097a, 0x0a1a, 0x0a20, 0x0b87, 0x0be6, 0x0cf5,
      0x0d09, 0x0dc9, 0x0e59, 0x0e67, 0x1110, 0x11dd, 0x11ff, 0x1271, 0x14ce, 0x150e, 0x1512, 0x167b }, Amk109_Tick, 0 },
  { "AMK 1.0.11", 0x042e, 0x1893, 0x89b701c6,
    { 0x0519, 0x088d, 0x0898, 0x0909, 0x090d, 0x0912, 0x0916, 0x097e, 0x0a1e, 0x0a24, 0x0b8b, 0x0bea, 0x0cf9,
      0x0d0d, 0x0dcd, 0x0e5d, 0x0e6b, 0x1114, 0x11e1, 0x1203, 0x1275, 0x14d2, 0x1512, 0x1516, 0x167f }, Amk109_Tick, kAmk111 },
  { NULL },
};

#endif  // SMW_AMK
