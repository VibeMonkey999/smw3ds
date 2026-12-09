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
// AddmusicK 1.0.5-1.0.8's SPC700 engine in C (SMW_AMK; see smw_amk_driver.c).
//
// AddmusicK 1.0.5 and 1.0.8 are the same engine but for two places in the main loop
// (1.0.8: KungFuFurby's "slowdown partial bugfix", a music tick also when tempo * ticks
// reaches 256) and ProcessAPU1Input (1.0.8: KevinM's $09 = unpause with SFX $2C). Two more
// variants of 1.0.5 (Amk108Variant): the engine built with !PSwitchIsSFX = !true (the
// P-switch song as a sound effect on channels 5-7: APU3 bit 7), and an AddmusicK before
// 1.0.5 (1.0.1-1.0.4: no $FA $06, and $F4 $07 sets the tempo from A = 0 instead of $51). Each
// function below is one routine of the engine's main.asm / Commands.asm, named after its
// label (or what it does, where the label is just an address); the engine's variables are
// read and written in ARAM where the engine keeps them, scratch bytes ($10-$17) included,
// and every DSP write is made in the engine's order, so a tick in C leaves ARAM exactly as
// the SPC700 would (checked tick by tick: AMK_DRIVER_VERIFY, tools/amk-driver/verify.sh).
// The engine's bugs are kept (they are what the songs sound like): e.g. the arpeggio type
// read without the channel index, the tempo command adding the carry of its dispatch, the
// echo volume fade ending on the old volume, the jump sound effect restoring channel 7's
// instrument through whatever $14/Y hold.
//
// Registers: X is the channel * 2 almost everywhere; where the engine leaves X elsewhere
// and goes on using it (a command that doesn't reload it), the functions return the new X.
// The carry and Y are carried only where a later routine uses them without setting them.
//
// AddmusicK: by Kipernal (2012-2014), later versions by others (KungFuFurby, KevinM,
// Vitor Vilela), based on loveemu labo's disassembly of the N-SPC engine (itself based on
// C.Bongo's). Written from reading its source (AddmusicK 1.0.5/1.0.8, asm/main.asm,
// Commands.asm) and the engines the hacks carry.
#include "smw_amk_driver.h"

#ifdef SMW_AMK

// Each variant (AmkVersion.flags): what differs in its code, and the addresses of tables
// inside the engine (they move with the length of the changes) and of the operands that
// point to the hack's own data.
typedef struct Amk108Addrs {
  uint16 pitch_table, note_durations, velocity_values, pan_values, echo_filter0;
  uint16 command_lengths, instrument_table, percussion_table;
  uint16 op_sfx_instr, op_sfx_instr2;  // "mov a,SFXInstrumentTable+x" (SFX $DA, jump SFX)
  uint16 op_sfx_table0, op_sfx_table1, op_song_ptrs;  // "mov a,Table-2+y"
  bool v108;          // 1.0.8's slowdown fix and $09 unpause
  bool pre105;        // before 1.0.5: no $FA $06; $F4 $07 without "mov $ffff,a" and "mov a,$51"
  uint16 pswitch_sfx; // !PSwitchIsSFX: PSwitchCh5's address (Ch6 +$3F, Ch7 +$5B), else 0
} Amk108Addrs;

enum { kV105, kV108, kV105PSwitchSfx, kVPre105 };
static const Amk108Addrs kAddrs108[] = {
  [kV105] = { 0x17a2, 0x173d, 0x1745, 0x1765, 0x1792, 0x13de, 0x1844, 0x18bc,
              0x07b6, 0x09e7, 0x0851, 0x0848, 0x0a7f, false, false, 0 },
  [kV108] = { 0x17ae, 0x1749, 0x1751, 0x1771, 0x179e, 0x13ea, 0x1850, 0x18c8,
              0x07ba, 0x09f3, 0x0855, 0x084c, 0x0a8b, true, false, 0 },
  // 1.0.5 with !PSwitchIsSFX: 100 bytes of SFX data before SpeedUpMusic and 51 of code
  // (PlayPSwitchSFX, the test in ProcessAPU3Input): everything after them +$97.
  [kV105PSwitchSfx] = { 0x1839, 0x17d4, 0x17dc, 0x17fc, 0x1829, 0x1475, 0x18db, 0x1953,
                        0x07b6, 0x0a7e, 0x08e8, 0x08df, 0x0b16, false, false, 0x07d5 },
  // Before 1.0.5: 18 bytes shorter from $F4 $07's code on (-$12).
  [kVPre105] = { 0x1790, 0x172b, 0x1733, 0x1753, 0x1780, 0x13cc, 0x1832, 0x18aa,
                 0x07b6, 0x09e7, 0x0851, 0x0848, 0x0a7f, false, true, 0 },
};

// The engine's variables. Direct page ($00-$FF):
enum {
  kInput = 0x00,          // $00-$03: new values from APU0-3 (this tick only)
  kProcessing = 0x04,     // $04-$07: values being processed
  kPrevInput = 0x08,      // $08-$0B
  kSongStartDelay = 0x0c,
  kSfxChBit = 0x18,       // bit of the channel ProcessSFX handles
  kJumpSfxTimer = 0x1c,
  kSfxChannels = 0x1d,    // channels a sound effect plays on (music muted there)
  kSfxPtr = 0x20,         // +x: sound effect data pointer
  kVPtr = 0x30,           // +x: music data pointer
  kPhrasePtr = 0x40, kPhraseLoop = 0x42, kTranspose = 0x43,
  kSfxTickAccum = 0x44, kSfxTicks = 0x45, kCurCh = 0x46, kKeyOnShadow = 0x47, kChBit = 0x48,
  kTempoAccum = 0x49,
  kMusicPMod = 0x4a, kMusicNoise = 0x4b, kMusicEcho = 0x4c,
  kSfxPMod = 0x4d, kSfxNoise = 0x4e, kSfxEcho = 0x4f,
  kTempo = 0x50,          // 16 bit, $51 the tempo
  kTempoFade = 0x52, kTempoTarget = 0x53, kTempoDelta = 0x54,
  kMasterVol = 0x56,      // 16 bit, $57 the volume
  kMasterVolFade = 0x58, kMasterVolTarget = 0x59, kMasterVolDelta = 0x5a,
  kVolChanged = 0x5c, kEchoDelay = 0x5d, kMuted = 0x5e, kNck = 0x5f,
  kEchoFade = 0x60, kEchoVolL = 0x61, kEchoVolR = 0x63, kEchoDeltaL = 0x65, kEchoDeltaR = 0x67,
  kEchoTargetL = 0x69, kEchoTargetR = 0x6a,
  kWaitTime = 0x6b, kCustomInstrPtr = 0x6c, kYoshiChannels = 0x6e, kSecondVTable = 0x6f,
  kDurLeft = 0x70, kVolFade = 0x80, kPanFade = 0x81, kSlide = 0x90, kSlideDelay = 0x91,
  kVibCount = 0xa0, kVibDepth = 0xa1, kTremCount = 0xb0, kTremDepth = 0xb1,
  kRepeat = 0xc0, kInstr = 0xc1,
};
// Pages 1-3 (+x: per channel):
enum {
  kNoteLeft = 0x100, kVibFadeCount = 0x110, kHTune = 0x120, kBackupInstr = 0x130,
  kAmmFlags = 0x160, kLegato = 0x161, kLegato2 = 0x162, kOutPorts = 0x166,
  kRemote2 = 0x190, kRemoteTimeValue = 0x1a0, kInRest = 0x1a1, kSfxNoteTimer = 0x1d0,
  kLoop2Ptr = 0x1e0, kLoop2Count = 0x1f0,
  kNoteLen = 0x200, kNoteDurPct = 0x201, kPitchMult = 0x210, kNoteVol = 0x211,
  kBackupSrcn = 0x220, kArpIndex = 0x230, kArpType = 0x231,
  kVolume = 0x240,        // 16 bit, $0241 the volume
  kVolDelta = 0x250, kVolTarget = 0x260, kArpCount = 0x261, kArpDelta = 0x270, kPrevNote = 0x271,
  kPan = 0x280,           // 16 bit, $0281 the pan
  kPanDelta = 0x290, kPanTarget = 0x2a0, kSurround = 0x2a1,
  kNote = 0x2b0,          // 16 bit, $02B1 the note
  kSlideDelta = 0x2c0, kSlideTarget = 0x2d0, kTuning = 0x2d1, kArpSpecial = 0x2e0,
  kVolMult = 0x2e1, kSubTune = 0x2f0,
  kPitchEnvLen = 0x300, kPitchEnvDelay = 0x301, kArpLen = 0x310, kArpLeft = 0x311,
  kPitchEnvType = 0x320, kPitchEnvSemis = 0x321,
  kVibPhase = 0x330, kVibRate = 0x331, kVibDelay = 0x340, kVibFade = 0x341,
  kVibFadeDelta = 0x350, kVibFadeTarget = 0x351,
  kTremPhase = 0x360, kTremRate = 0x361, kTremDelay = 0x370, kVoiceVol = 0x371,
  kRunningRemote = 0x380, kPlayingVoices = 0x382, kJumpTimer = 0x383, kYoshiDrums = 0x386,
  kTempoAdd = 0x387, kPauseMusic = 0x388, kProtectSfx6 = 0x38a, kProtectSfx7 = 0x38b,
  kMaxEchoDelay = 0x38d,
  kRemote = 0x390, kRemoteType = 0x3a0, kRemoteLeft = 0x3a1, kArpPtr = 0x3b0,
  kSfxPtrBackup = 0x3c0, kSfxLenBackup = 0x3d1, kRepeatReturn = 0x3e0, kRepeatStart = 0x3f0,
};

typedef struct S {
  AmkCtx *c;
  uint8 *ram;
  const Amk108Addrs *ad;
  bool v108;
  uint8 depth;    // remote code nesting
  int y;          // the Y register where it leaks into a routine (-1: not known)
} S;

// --- SPC700 cycles ---
//
// The engine's SPC700 cycles are counted as spc.c counts them (cyclesPerOpcode, +2 for a
// taken branch), so the framework can let each tick take its SPC700 time (AMK_CYCLES).
// CY(n) adds the cycles of a straight run of instructions; the comments name the asm
// (addresses of the 1.0.8 engine, the same instructions in 1.0.5). A C function that
// models an asm subroutine counts its body including its RET; the caller counts the
// CALL (8) or JMP (3) to it. Helpers named Call* include the CALL.
#define CY(n) AMK_CYCLES(s->c, (uint32)(n))
enum { kTaken = 2 };  // a taken branch's extra cycles

// --- SPC700 arithmetic ---

static inline uint8 Xcn(uint8 a) { return (uint8)(a << 4 | a >> 4); }
// x = channel * 2 -> the voice's DSP register base ("mov a,x; xcn a; lsr a").
static inline uint8 VoiceReg(uint8 x) { return Xcn(x) >> 1; }

// DIV YA,X as spc.c does it: A = quotient (low byte), Y = remainder; X = 0: A = $FF, Y = A.
static inline uint16 Div(uint16 ya, uint8 x) {
  if (x == 0)
    return (uint16)((ya & 0xff) << 8 | 0xff);
  return (uint16)((ya % x) << 8 | (uint8)(ya / x));
}

static inline uint16 Word(const uint8 *ram, uint16 a) { return AmkWord(ram, a); }
static inline void SetWord(uint8 *ram, uint16 a, uint16 v) {
  ram[a] = (uint8)v;
  ram[(uint16)(a + 1)] = (uint8)(v >> 8);
}

// --- DSP ---

// DSPWrite: "mov $f2,y; mov $f3,a; ret".
static inline void DSPWrite(S *s, uint8 reg, uint8 v) {
  CY(4);
  AmkDspWrite(s->c, reg, v);
  CY(4 + 5);
}

// DSPWriteWithCheck: the music doesn't write a voice's registers while an SFX plays on it.
static inline void DSPWriteWithCheck(S *s, uint8 reg, uint8 v) {
  CY(16);
  if (!(s->ram[kChBit] & s->ram[kSfxChannels]))
    DSPWrite(s, reg, v);
  else
    CY(kTaken + 5);
}

// KeyOffVoices
static void KeyOffVoices(S *s, uint8 a) {
  CY(21 + 3);
  s->ram[kPlayingVoices] &= (uint8)~a;
  DSPWrite(s, 0x5c, a);
}

// KeyOffVoicesWithCheck
static void KeyOffVoicesWithCheck(S *s, uint8 a) {
  CY(16);
  if (!(s->ram[kChBit] & s->ram[kSfxChannels]))
    KeyOffVoices(s, a);
  else
    CY(kTaken + 5);
}

// KeyOnVoices
static void KeyOnVoices(S *s, uint8 a) {
  CY(4 + 2 + 8);
  KeyOffVoices(s, 0);
  CY(4 + 2 + 8);
  DSPWrite(s, 0x4c, a);
  s->ram[kPlayingVoices] |= a;
  CY(14);
}

// ModifyNoise
static void ModifyNoise(S *s, uint8 a) {
  uint8 *ram = s->ram;
  CY(16 + 3);
  a &= 0x1f;
  ram[kNck] &= 0xe0;
  a |= ram[kNck];
  ram[kNck] = a;
  DSPWrite(s, 0x6c, a);
}

// EffectModifier: PMON/NON/EON: the music's channels where no SFX plays, the SFX's where one does.
static void EffectModifier(S *s) {
  uint8 *ram = s->ram;
  CY(33);
  ram[0x10] = kMusicPMod, ram[0x11] = 0;
  ram[0x12] = kSfxPMod, ram[0x13] = 0;
  uint8 reg = 0xd1;
  for (int y = 0; y < 3; y++) {
    CY(49);
    uint8 m = (uint8)~ram[kSfxChannels] & ram[kMusicPMod + y];
    ram[0x15] = m;
    uint8 v = (ram[kSfxPMod + y] & ram[kSfxChannels]) | m;
    reg++;
    AmkDspWrite(s->c, Xcn(reg), v);  // "mov $f2,a; mov $f3,y"
    CY(14 + (y < 2 ? kTaken : 0));
  }
  ram[0x14] = reg;
  CY(13);
}

// L_0EEB: echo volume from the shadows.
static void SetEchoVolume(S *s) {
  CY(5 + 8);
  DSPWrite(s, 0x2c, s->ram[0x62]);
  CY(5 + 3);
  DSPWrite(s, 0x3c, s->ram[0x64]);
}

// --- Data streams ---

// call GetCommandDataFast: the next byte of channel x's music data.
static inline uint8 CallGCDF(S *s, uint8 x) {
  uint8 *ram = s->ram;
  uint8 *lo = &ram[(uint8)(kVPtr + x)], *hi = &ram[(uint8)(kVPtr + 1 + x)];
  uint16 p = (uint16)(*lo | *hi << 8);
  uint8 a = ram[p];
  p++;
  *lo = (uint8)p, *hi = (uint8)(p >> 8);
  CY(8 + 6 + 5 + 2 + ((uint8)p ? kTaken : 5) + 2 + 5);
  return a;
}

// call L_1260: channel x's data pointer + 1.
static inline void CallSkipByte(S *s, uint8 x) {
  uint8 *ram = s->ram;
  uint16 p = (uint16)(Word(ram, (uint8)(kVPtr + x)) + 1);
  SetWord(ram, (uint8)(kVPtr + x), p);
  CY(8 + 5 + 2 + ((uint8)p ? kTaken : 5) + 2 + 5);
}

// call GetCommandData: the same with X = $46.
static inline uint8 CallGCD(S *s, uint8 *x) {
  *x = s->ram[kCurCh];
  CY(3);
  return CallGCDF(s, *x);
}

// call GetNextSFXByte
static inline uint8 CallGNSB(S *s) {
  uint8 *ram = s->ram;
  uint8 x = ram[kCurCh];
  uint8 *lo = &ram[(uint8)(kSfxPtr + x)], *hi = &ram[(uint8)(kSfxPtr + 1 + x)];
  uint16 p = (uint16)(*lo | *hi << 8);
  uint8 a = ram[p];
  p++;
  *lo = (uint8)p, *hi = (uint8)(p >> 8);
  CY(8 + 3 + 6 + 4 + 5 + 2 + ((uint8)p ? kTaken : 5) + 4 + 5);
  return a;
}

// call L_0BF0: the next word of the song's phrase list.
static uint16 CallReadPhraseWord(S *s) {
  uint8 *ram = s->ram;
  uint16 p = Word(ram, kPhrasePtr);
  uint16 w = (uint16)(ram[p] | ram[(uint16)(p + 1)] << 8);
  SetWord(ram, kPhrasePtr, (uint16)(p + 2));
  CY(8 + 41);
  return w;
}

// --- Arithmetic routines ---

// L_0F85: YA = A * 256 / X (8.8); X = $46.
static uint16 DividePos(S *s, uint8 a, uint8 x) {
  CY(44);
  uint16 r1 = Div(a, x);
  uint16 r2 = Div((uint16)(r1 & 0xff00), x);
  return (uint16)((r1 & 0xff) << 8 | (r2 & 0xff));
}

// call Divide16: signed A (carry clear: negative) / X as 8.8. The caller sets X = $46.
static uint16 CallDivide16(S *s, uint8 a, bool carry, uint8 x) {
  if (carry) {
    CY(8 + 2 + kTaken);
    return DividePos(s, a, x);
  }
  uint8 *ram = s->ram;
  CY(8 + 2 + 2 + 2 + 8);
  uint16 ya = DividePos(s, (uint8)-a, x);
  SetWord(ram, 0x14, ya);
  CY(20);
  return (uint16)(Word(ram, 0x0e) - ya);  // $0E/$0F: zero in practice
}

// L_1075: a fade step of the 16-bit value at $0200 + lo + x: the delta (lo + $10) added,
// or, when the counter just reached zero, the target (lo + $20) set.
static void FadeStep(S *s, uint8 x, uint8 lo, bool done) {
  uint8 *ram = s->ram;
  uint16 base = (uint16)(0x200 | lo);
  ram[0x14] = lo, ram[0x15] = 2;
  CY(7);
  if (done) {
    CY(31);
    uint8 t = (uint8)(lo + 0x20);
    ram[0x16] = t, ram[0x17] = 2;
    ram[(uint16)(base + x + 1)] = ram[(uint16)(0x200 + t + x)];
    ram[(uint16)(base + x)] = 0;
  } else {
    CY(kTaken + 45);
    uint8 d = (uint8)(lo + 0x10);
    ram[0x16] = d, ram[0x17] = 2;
    uint16 dp = (uint16)(0x200 + d + x);
    uint16 sum = (uint16)(ram[(uint16)(base + x)] + ram[dp]);
    ram[(uint16)(base + x + 1)] = (uint8)(ram[(uint16)(base + x + 1)] + ram[(uint16)(dp + 1)] + (sum >> 8));
    ram[(uint16)(base + x)] = (uint8)sum;
  }
  CY(25);
}

// "mov a,$02b1+x; mov y,a; %DDEEFix(); movw $10,ya": the note's fraction is $02B0 while a
// pitch slide runs, else the tuning.
static inline void LoadNote(S *s, uint8 x) {
  uint8 *ram = s->ram;
  uint8 n = ram[kNote + 1 + x];
  uint8 a;
  if (ram[kSlide + x]) {
    a = ram[kNote + x];
    CY(13 + 9 + 5);
  } else {
    a = ram[kTuning + x];
    ram[kNote + x] = a;
    CY(13 + kTaken + 11 + 5);
  }
  ram[0x10] = a, ram[0x11] = n;
}

// --- Pitch ---

// SetPitch: voice X's pitch from the note in $10/11 (fraction, note).
static void SetPitch(S *s, uint8 x) {
  uint8 *ram = s->ram;
  uint8 n2 = (uint8)(ram[0x11] << 1);
  uint8 octave = n2 / 24, idx = n2 % 24;
  uint16 pt = (uint16)(s->ad->pitch_table + idx);
  uint16 base = (uint16)(ram[pt] | ram[(uint16)(pt + 1)] << 8);
  uint16 next = (uint16)(ram[(uint16)(pt + 2)] | ram[(uint16)(pt + 3)] << 8);
  uint8 dlo = (uint8)(next - base);
  uint16 p = (uint16)(((dlo * ram[0x10]) >> 8) + base);
  p = (uint16)(p << 1);
  uint8 shifts = (uint8)(6 - octave);  // "lsr $15; ror a" until X (the octave) is 6
  p = shifts >= 16 ? 0 : (uint16)(p >> shifts);
  CY(103 + 4 + 14 * shifts + 4);
  ram[0x14] = (uint8)p, ram[0x15] = (uint8)(p >> 8);
  uint8 lo = (uint8)p, hi = (uint8)(p >> 8);
  uint8 mult = ram[kPitchMult + x], sub = ram[kSubTune + x];
  uint16 v = (uint16)(sub * hi);
  uint8 t = (uint8)((sub * lo) >> 8);
  v = (uint16)(mult * lo + v);
  v = (uint16)(((uint8)(mult * hi) << 8 | t) + v);
  ram[0x16] = (uint8)v, ram[0x17] = (uint8)(v >> 8);
  uint8 reg = VoiceReg(x) | 2;
  CY(127 + 8);
  DSPWriteWithCheck(s, reg, (uint8)v);
  CY(5);
  DSPWriteWithCheck(s, (uint8)(reg + 1), (uint8)(v >> 8));
}

// call CalcPortamentoDelta: the slide from the note to A over $90+x steps. Returns YA; X = $46.
static uint16 CallCalcPortamentoDelta(S *s, uint8 x, uint8 a) {
  uint8 *ram = s->ram;
  CY(8 + 29);
  a &= 0x7f;
  ram[kSlideTarget + x] = a;
  uint8 n = ram[kNote + 1 + x];
  bool c = a >= n;
  uint16 ya = CallDivide16(s, (uint8)(a - n), c, ram[kSlide + x]);
  x = ram[kCurCh];
  ram[kSlideDelta + x] = (uint8)ya;
  ram[kSlideDelta + 1 + x] = (uint8)(ya >> 8);
  CY(19);
  return ya;
}

// L_09CD: a pitch slide step, the pitch set (also on a sound effect's voice).
static void SlideStepSetPitch(S *s, uint8 x) {
  uint8 *ram = s->ram;
  CY(17);
  bool done = --ram[kSlide + x] == 0;
  FadeStep(s, x, 0xb0, done);
  LoadNote(s, x);
  CY(5 + 3);
  ram[kChBit] = 0;
  SetPitch(s, x);
}

// L_1201: $10/11 += the signed delta YA * tempo accumulator / 256.
static void AddScaledDelta(S *s, uint16 ya) {
  uint8 *ram = s->ram;
  SetWord(ram, 0x16, ya);
  ram[0x12] = (uint8)(ya >> 8);
  bool neg = ram[0x12] & 0x80;
  CY(9 + 5 + (neg ? 15 : kTaken));
  if (neg)
    SetWord(ram, 0x16, (uint16)(Word(ram, 0x0e) - Word(ram, 0x16)));
  uint8 t = ram[kTempoAccum];
  ram[0x14] = (uint8)((t * ram[0x16]) >> 8);
  ram[0x15] = 0;
  uint16 r = (uint16)(t * ram[0x17] + Word(ram, 0x14));
  CY(44 + 5 + (neg ? 15 : kTaken) + 10 + 5);
  if (neg) {
    SetWord(ram, 0x14, r);
    r = (uint16)(Word(ram, 0x0e) - r);
  }
  SetWord(ram, 0x10, (uint16)(r + Word(ram, 0x10)));
}

// L_1170: vibrato at phase A added to $10/11, the pitch set.
static void Vibrato(S *s, uint8 x, uint8 a) {
  uint8 *ram = s->ram;
  ram[0x12] = a;
  uint8 b = (uint8)(a << 2);
  if (a & 0x40)
    b ^= 0xff;
  uint8 depth = ram[kVibDepth + x];
  uint16 ya;
  if (depth >= 0xf1) {
    ya = (uint16)((depth & 0x0f) * b);
    CY(12 + 10 + kTaken + 11);
  } else {
    ya = (uint16)((b * depth) >> 8);
    CY(12 + 10 + 17);
  }
  if (ram[0x12] & 0x80) {
    SetWord(ram, 0x12, ya);
    ya = (uint16)(Word(ram, 0x0e) - ya);
    CY(5 + 15);
  } else {
    CY(5 + kTaken);
  }
  SetWord(ram, 0x10, (uint16)(ya + Word(ram, 0x10)));
  CY(10 + 3);
  SetPitch(s, x);
}

// --- Volume ---

// L_124D: the voice volume from the note velocity A, the channel and master volumes.
static void CalcVoiceVolume(S *s, uint8 x, uint8 a) {
  uint8 *ram = s->ram;
  CY(52);
  uint16 m = (uint16)(a * ram[kVolume + 1 + x]);
  m = (uint16)((m >> 8) * ram[kMasterVol + 1]);
  uint8 h = (uint8)(m >> 8);
  ram[kVoiceVol + x] = (uint8)((h * h) >> 8);
}

// L_123A: tremolo at phase A.
static void TremoloVolume(S *s, uint8 x, uint8 a) {
  uint8 *ram = s->ram;
  CY(6 + 38);
  a = (a & 0x80) ? (uint8)((a << 1) ^ 0xff) : (uint8)(a << 1);
  uint16 m = (uint16)(a * ram[kTremDepth + x]);
  m = (uint16)((m >> 8) * ram[kNoteVol + x]);
  CalcVoiceVolume(s, x, (uint8)(ram[kNoteVol + x] - (m >> 8)));
}

// L_1036: VOL L/R of voice X from the voice volume and the pan in $10/11.
static void SetVoiceVolume(S *s, uint8 x) {
  uint8 *ram = s->ram;
  uint16 pv = s->ad->pan_values;
  ram[0x12] = VoiceReg(x);
  CY(13);
  do {
    uint8 i = ram[0x11];
    uint8 lo = ram[(uint16)(pv + i)];
    uint8 a = (uint8)(ram[(uint16)(pv + i + 1)] - lo);
    a = (uint8)((a * ram[0x10]) >> 8);
    a = (uint8)(a + lo);
    uint8 h = (uint8)((a * ram[kVoiceVol + x]) >> 8);
    ram[0x14] = h;
    uint8 v = (uint8)(((h * ram[kVolMult + x]) >> 8) + h);
    uint8 sur = ram[kSurround + x];
    if (ram[0x12] & 1)
      sur = (uint8)(sur << 1);
    CY(87 + 5 + 2 + 2);  // ... "bbc1 $12.0" (taken, or the asl), "bpl"
    if (sur & 0x80) {
      v = (uint8)-v;
      CY(8);
    } else {
      CY(kTaken);
    }
    CY(13);
    DSPWriteWithCheck(s, ram[0x12], v);
    SetWord(ram, 0x10, (uint16)(0x1400 - Word(ram, 0x10)));
    ram[0x12]++;
    CY(18 + 5 + ((ram[0x12] & 2) ? 0 : kTaken));
  } while (!(ram[0x12] & 2));
  CY(5);
}

// --- Instruments ---

// GetBackupInstrTable (35 cycles with its RET): $0130 + channel * 6 (also in $10/11 = $0130).
static uint16 GetBackupInstrTable(S *s, uint8 x) {
  s->ram[0x10] = 0x30, s->ram[0x11] = 0x01;
  CY(35);
  return (uint16)(0x130 + (x >> 1) * 6);
}

// ApplyInstrument: instrument A of the table at $14 (Y bytes each) on voice X: SRCN (or
// noise), ADSR, GAIN, its pitch multipliers; copied to the channel's backup. Returns A
// (a percussion instrument's note).
static uint8 ApplyInstrument(S *s, uint8 x, uint8 a, uint8 y) {
  uint8 *ram = s->ram;
  uint16 p = (uint16)(a * y + Word(ram, 0x14));
  SetWord(ram, 0x14, p);
  CY(27);
  uint8 chk = ram[kChBit] & ram[kSfxChannels];
  if (chk) {
    CY(kTaken + 5);
    return chk;
  }
  CY(8);
  uint16 b = GetBackupInstrTable(s, x);
  SetWord(ram, 0x10, b);
  CY(82 - 8 - 35);
  uint8 reg = VoiceReg(x) | 4;
  uint8 v = ram[p];
  ram[b] = v;
  int i = 0;
  if (v & 0x80) {
    CY(4 + 8);
    ModifyNoise(s, v);
    ram[kMusicNoise] |= ram[kChBit];
    CY(4 + 6 + 2 + 2);
    reg++, i = 1;
  } else {
    CY(kTaken);
  }
  for (bool first = !i; i < 4; i++, reg++, first = false) {
    v = ram[(uint16)(p + i)];
    CY((first ? 0 : 6) + 4);
    AmkDspWrite(s->c, reg, v);  // "mov $f2,x; mov $f3,a"
    ram[(uint16)(b + i)] = v;
    CY(19 + (i < 3 ? kTaken : 0));
  }
  v = ram[(uint16)(p + 4)];
  ram[kPitchMult + x] = v, ram[(uint16)(b + 4)] = v;
  v = ram[(uint16)(p + 5)];
  ram[kSubTune + x] = v, ram[(uint16)(b + 5)] = v;
  a = ram[(uint16)(p + 6)];
  CY(64);
  EffectModifier(s);
  CY(9);
  return a;
}

// L_0D4B: $C1+x = A, instrument A - 1 (from the table at $14, Y bytes each; percussion:
// Y + 1 bytes; custom instruments: 6). y < 0: Y not known (the jump and girder sounds come
// here with whatever $14 and Y hold).
static void SetInstrumentL0D4B(S *s, uint8 x, uint8 a, int y) {
  uint8 *ram = s->ram;
  ram[kInstr + x] = a;
  a--;
  CY(9);
  if (a & 0x80) {
    SetWord(ram, 0x14, s->ad->percussion_table);
    a = (uint8)(a - 0xcf);
    if (y < 0)
      AmkCtx_Unsupported(s->c, "instrument restored with an unknown Y");
    y = (uint8)(y + 1);  // "inc y": 7 from SetInstrument
    CY(20);
  } else if (a >= 30) {
    SetWord(ram, 0x14, Word(ram, kCustomInstrPtr));
    a = (uint8)(a - 30);
    y = 6;
    CY(kTaken + 4 + 24);
  } else {
    if (y < 0)
      AmkCtx_Unsupported(s->c, "instrument restored with an unknown Y");
    CY(kTaken + 4 + kTaken);
  }
  ApplyInstrument(s, x, a, (uint8)y);
}

// SetInstrument
static void SetInstrument(S *s, uint8 x, uint8 a) {
  SetWord(s->ram, 0x14, s->ad->instrument_table);
  CY(14);
  SetInstrumentL0D4B(s, x, (uint8)(a + 1), 6);
}

// UpdateInstr: the instrument from the backup table (at $14) again.
static void UpdateInstr(S *s, uint8 x) {
  CY(7);
  ApplyInstrument(s, x, 0, 6);
}

// RestoreMusicSample
static void RestoreMusicSample(S *s, uint8 x) {
  s->ram[kBackupSrcn + x] = 1;
  CY(2 + 6 + 8);
  SetWord(s->ram, 0x14, GetBackupInstrTable(s, x));
  CY(5);
  UpdateInstr(s, x);
}

// RestoreInstrumentInformation
static void RestoreInstrumentInformation(S *s, uint8 x) {
  uint8 *ram = s->ram;
  CY(7);
  if (ram[kBackupSrcn + x]) {
    CY(kTaken + 3);
    RestoreMusicSample(s, x);
  } else if (ram[kInstr + x]) {
    CY(6 + 2 + 3);
    SetInstrument(s, x, (uint8)(ram[kInstr + x] - 1));
  } else {
    CY(6 + kTaken + 5);
  }
}

// --- Remote code and notes ---

enum { kVcmdNote, kVcmdEnd, kVcmdNextPhrase };
static uint8 ReadVcmds(S *s, uint8 x, uint8 *note, int *result);

// RunRemoteCode / RunRemoteCode2: the channel's commands at the address in tbl+x, until
// their $00. Returns X.
static uint8 RunRemoteCode(S *s, uint8 x, uint16 tbl) {
  uint8 *ram = s->ram;
  uint8 lo = ram[(uint8)(kVPtr + x)], hi = ram[(uint8)(kVPtr + 1 + x)];
  ram[(uint8)(kVPtr + x)] = ram[(uint16)(tbl + x)];
  ram[(uint8)(kVPtr + 1 + x)] = ram[(uint16)(tbl + 1 + x)];
  ram[kRunningRemote] = 1;
  CY(51);
  if (++s->depth > 4)
    AmkCtx_Unsupported(s->c, "remote code nested too deep");
  uint8 note;
  int r;
  x = ReadVcmds(s, x, &note, &r);
  if (r != kVcmdEnd)
    AmkCtx_Unsupported(s->c, "remote code with a note or the track's end");
  s->depth--;
  ram[kRunningRemote] = 0;
  ram[(uint8)(kVPtr + 1 + x)] = hi;
  ram[(uint8)(kVPtr + x)] = lo;
  CY(30);
  return x;
}

// NoteVCMD: note A on channel X (rest, tie, percussion or a note). Returns X.
static uint8 NoteVCMD(S *s, uint8 x, uint8 a) {
  uint8 *ram = s->ram;
  CY(4);
  if (a >= 0xd0) {  // PercNote
    CY(kTaken + 29);
    ram[kInstr + x] = a;
    SetWord(ram, 0x14, s->ad->percussion_table);
    a = ApplyInstrument(s, x, (uint8)(a - 0xd0), 7);
  } else if (a == 0xc6) {  // tie
    CY(4 + kTaken + 5);
    return x;
  } else if (a > 0xc6) {   // rest
    CY(4 + 2 + kTaken + 14 + 2);
    ram[kInRest + x] = 1;
    if (ram[kChBit] & ram[kSfxChannels]) {
      CY(kTaken + 5);
      return x;
    }
    CY(7 + 2);
    if (ram[kRemoteType + x] == 3) {
      CY(kTaken + 5);
      return x;
    }
    CY(11);
    KeyOffVoices(s, ram[kChBit]);
    ram[kLegato2] &= (uint8)~ram[kChBit];
    CY(16);
    return x;
  } else {
    CY(4 + 2 + 4);
  }
  // NormalNote
  uint8 note = a & 0x7f;
  ram[kInRest + x] = 0;
  CY(17 + 2);
  if (ram[kChBit] == 0) {  // a sound effect's note: no pitch adjust
    ram[kNote + x] = 0;
    a = note;
    CY(kTaken + 12);
  } else {
    CY(7 + 2);
    if (ram[kRemoteType + x] == 1) {
      ram[kRemoteLeft + x] = ram[kRemoteTimeValue + x];
      CY(11);
    } else {
      CY(kTaken);
    }
    CY(7);
    if (ram[kRemote2 + 1 + x]) {
      CY(8);
      x = RunRemoteCode(s, x, kRemote2);
    } else {
      CY(kTaken);
    }
    ram[kNote + x] = ram[kTuning + x];
    a = (uint8)(note + ram[kTranspose] + ram[kHTune + x] + ram[kArpDelta + x]);
    CY(34 + 4);
  }
  ram[kNote + 1 + x] = a;
  ram[kVibPhase + x] = 0;
  ram[kTremPhase + x] = 0;
  ram[kVibCount + x] = 0;
  ram[kVibFadeCount + x] = 0;
  ram[kTremCount + x] = 0;
  ram[kVolChanged] |= ram[kChBit];
  ram[kKeyOnShadow] |= ram[kChBit];
  a = ram[kPitchEnvLen + x];
  ram[kSlide + x] = a;
  CY(58 + 2);
  if (a) {
    ram[kSlideDelay + x] = ram[kPitchEnvDelay + x];
    CY(15 + 2);
    if (ram[kPitchEnvType + x] == 0) {
      ram[kNote + 1 + x] -= ram[kPitchEnvSemis + x];
      CY(18);
    } else {
      CY(kTaken);
    }
    CY(12);
    CallCalcPortamentoDelta(s, x, (uint8)(ram[kPitchEnvSemis + x] + ram[kNote + 1 + x]));
    x = ram[kCurCh];
  } else {
    CY(kTaken);
  }
  LoadNote(s, x);
  SetPitch(s, x);
  return x;
}

// --- Sound effects ---

// ProcessSFXInput: the value from APU0/APU3 starts SFX A of its table on channel X (bit $10).
static void ProcessSFXInput(S *s, uint8 x, uint8 port, uint8 bit) {
  uint8 *ram = s->ram;
  ram[0x10] = bit;
  uint8 a = ram[kInput + port];
  CY(5 + 2);
  if (!a) {
    CY(5);
    return;
  }
  ram[kProcessing + port] = a;
  CY(kTaken + 6 + 3 + 4 + 8);
  KeyOffVoices(s, ram[0x10]);
  ram[kSfxChannels] |= ram[0x10];
  CY(4 + 6 + 8);
  EffectModifier(s);
  ram[kPitchEnvLen + x] = 0;
  uint8 yi = (uint8)(ram[kProcessing + port] << 1);
  uint16 tbl = Word(ram, port ? s->ad->op_sfx_table1 : s->ad->op_sfx_table0);
  uint8 lo = ram[(uint16)(tbl + yi)], hi = ram[(uint16)(tbl + 1 + yi)];
  ram[kSfxPtr + 1 + x] = hi, ram[kSfxPtrBackup + 1 + x] = hi;
  ram[kSfxPtr + x] = lo, ram[kSfxPtrBackup + x] = lo;
  ram[kSfxNoteTimer + x] = 2;
  CY(29 + (port ? 18 : kTaken + 14) + 42);
}

// EndSFX: the SFX on channel X ends; the music's instrument back. Returns Y.
static int EndSFX(S *s, uint8 x, int y) {
  uint8 *ram = s->ram;
  ram[kSfxPtr + 1 + x] = 0;
  ram[0x10] = (uint8)~ram[kSfxChBit];
  ram[kSfxChannels] &= ram[0x10];
  ram[kSfxNoise] &= ram[0x10];
  CY(33 + 8);
  EffectModifier(s);
  CY(3);
  x = ram[kCurCh];
  bool restored = ram[kBackupSrcn + x] || ram[kInstr + x];
  RestoreInstrumentInformation(s, x);
  return restored ? 6 : y;
}

// HandleSFXVoice: a tick of the SFX on channel X ($46 = X, $18 its bit, $48 = 0).
static void HandleSFXVoice(S *s, uint8 x) {
  uint8 *ram = s->ram;
  int y = s->y;
  uint8 a;
  CY(11);
  if (--ram[kSfxNoteTimer + x] != 0) {
    CY(3);
    goto pitch;
  }
  CY(kTaken);
  int guard = 0;
more:
  // SFX data that never reaches a note or its end (e.g. a $FE whose restart point is
  // that $FE, as an SFX number without an entry can point to) hangs the engine there: the
  // SPC700 runs it (the game goes on; in C it would hang the game).
  if (++guard > 4096)
    AmkCtx_Unsupported(s->c, "endless sound effect data");
  a = CallGNSB(s);
  CY(2);
  if (a == 0) {
    CY(kTaken);
    s->y = EndSFX(s, x, y);
    return;
  }
  CY(2);
  if (!(a & 0x80)) {  // a duration, then maybe the volume (left, right)
    ram[kSfxLenBackup + x] = a;
    CY(6);
    a = CallGNSB(s);
    CY(2);
    if (!(a & 0x80)) {
      uint8 reg = Xcn(ram[kCurCh] >> 1);
      CY(20 + 8);
      DSPWrite(s, reg, a);
      reg++;
      CY(2 + 8);
      DSPWrite(s, reg, a);
      y = reg;
      a = CallGNSB(s);
      CY(2);
      if (!(a & 0x80)) {
        CY(8);
        DSPWrite(s, reg, a);
        a = CallGNSB(s);
        CY(4);
      } else {
        CY(kTaken);
      }
    } else {
      CY(kTaken);
    }
  } else {
    CY(kTaken);
  }
  switch (a) {  // .noteOrCommand: cmp/beq per command
  case 0xda: {  // instrument (negative: noise first)
    CY(2 + 2 + kTaken + 20);
    ram[kSubTune + x] = 0;
    ram[kSfxNoise] &= (uint8)~ram[kSfxChBit];
    for (;;) {
      a = CallGNSB(s);
      CY(2);
      if (!(a & 0x80))
        break;
      CY(kTaken + 2 + 8);
      ModifyNoise(s, a & 0x1f);
      y = 0x6c;
      ram[kSfxNoise] |= ram[kSfxChBit];
      CY(6 + 4);
    }
    uint8 i = (uint8)(a * 9);
    uint8 reg = Xcn(ram[kCurCh]) >> 1;
    uint16 tbl = Word(ram, s->ad->op_sfx_instr);
    CY(30);
    ram[0x12] = 8;
    for (int k = 0; k < 8; k++) {
      CY(5 + 8);
      DSPWrite(s, (uint8)(reg + k), ram[(uint16)(tbl + (uint8)(i + k))]);
      CY(2 + 2 + 5 + (k < 7 ? kTaken : 0));
    }
    ram[0x12] = 0;
    y = (uint8)(reg + 8);
    x = ram[kCurCh];
    ram[kPitchMult + x] = ram[(uint16)(tbl + (uint8)(i + 8))];
    CY(17);
    goto more;
  }
  case 0xdd:  // pitch bend: a note, then as $EB
    CY(4 + 2 + kTaken + 2);
    a = CallGNSB(s);
    CY(8);
    x = NoteVCMD(s, x, a);
    CY(3 + 8);
    KeyOnVoices(s, ram[kSfxChBit]);
    y = 0x4c;
    goto pitch_slide;
  case 0xeb:  // pitch slide: delay, length, target note
    CY(8 + 2 + kTaken + 2);
  pitch_slide:
    ram[kSlideDelay + x] = CallGNSB(s);
    CY(5);
    a = CallGNSB(s);
    ram[kSlide + x] = a;
    CY(5 + 4);
    a = CallGNSB(s);
    CY(4);
    y = CallCalcPortamentoDelta(s, x, a) >> 8;
    x = ram[kCurCh];
    CY(4);
    goto set_length;
  case 0xfd:
    AmkCtx_Unsupported(s->c, "sound effect code ($FD)");
  case 0xfe:  // restart the SFX
    CY(16 + 2 + 2 + kTaken + 24);
    ram[kSfxPtr + 1 + x] = ram[kSfxPtrBackup + 1 + x];
    ram[kSfxPtr + x] = ram[kSfxPtrBackup + x];
    goto more;
  case 0xff: {  // the last note again: back 3 bytes
    CY(20 + 2 + 2 + 2);
    for (int k = 3; k > 0; k--) {
      uint8 lo = ram[(uint8)(kSfxPtr + x)];
      CY(4 + 2 + (lo ? kTaken : 5) + 5 + 4 + (k > 1 ? kTaken : 0));
      if (!lo)
        ram[(uint8)(kSfxPtr + 1 + x)]--;
      ram[(uint8)(kSfxPtr + x)]--;
    }
    CY(4);
    y = 0;
    goto more;
  }
  default:  // a note
    CY(20 + 2 + 2 + kTaken + 8);
    x = NoteVCMD(s, x, a);
    CY(3 + 8);
    KeyOnVoices(s, ram[kSfxChBit]);
    y = 0x4c;
  set_length:
    ram[kSfxNoteTimer + x] = ram[kSfxLenBackup + x];
    CY(14);
    break;
  }
pitch:  // .processSFXPitch
  ram[0x13] &= 0x7f;
  CY(4 + 4 + 2);
  if (ram[kSlide + x]) {
    CY(8);
    SlideStepSetPitch(s, x);
    CY(4 + 5);
    y = (uint8)((VoiceReg(x) | 2) + 1);
  } else if (CY(kTaken + 2 + 5 + 2), ram[kSfxNoteTimer + x] == 2) {
    CY(3 + 8);
    KeyOffVoices(s, ram[kSfxChBit]);
    CY(5);
    y = 0x5c;
  } else {
    CY(kTaken + 5);
  }
  s->y = y;
}

// ProcessSFX: every channel's SFX.
static void ProcessSFX(S *s) {
  uint8 *ram = s->ram;
  ram[kChBit] = 0;
  ram[kSfxChBit] = 0x80;
  CY(12);
  for (uint8 x = 0x0e;; x -= 2) {
    CY(4 + 2);
    if (ram[kSfxPtr + 1 + x]) {
      ram[kCurCh] = x;
      CY(4 + 8);
      HandleSFXVoice(s, x);
    } else {
      CY(kTaken);
    }
    ram[kSfxChBit] >>= 1;
    CY(10 + (x ? kTaken : 0));
    if (x == 0)
      break;
  }
  CY(3);
  EffectModifier(s);
}

// --- APU0/1/3: SFX, Yoshi drums, pause ---

// HandleYoshiDrums
static void HandleYoshiDrums(S *s) {
  uint8 *ram = s->ram;
  uint8 a;
  if (ram[kYoshiDrums])
    a = (uint8)~ram[kYoshiChannels] & ram[kMuted];
  else
    a = ram[kYoshiChannels] | ram[kMuted];
  ram[kMuted] = a;
  CY(16 + 4 + 8);
  KeyOffVoices(s, a);
  CY(5);
  s->y = 0x5c;
}

// L_0AB3: voice 7's registers from SFX instrument A (the jump and girder sounds).
static void SetSfxInstrumentCh7(S *s, uint8 a) {
  uint8 *ram = s->ram;
  uint8 i = (uint8)(a * 9);
  uint16 tbl = Word(ram, s->ad->op_sfx_instr2);
  CY(20);
  ram[0x12] = 8;
  for (int k = 0; k < 8; k++) {
    CY(5 + 8);
    DSPWrite(s, (uint8)(0x70 + k), ram[(uint16)(tbl + (uint8)(i + k))]);
    CY(2 + 2 + 5 + (k < 7 ? kTaken : 0));
  }
  ram[0x12] = 0;
  ram[kPitchMult + 0x0e] = ram[(uint16)(tbl + (uint8)(i + 8))];
  CY(15);
}

// L_0A14 / L_0ACE: the jump (1) or girder (4) sound starts on channel 7.
static void StartJumpSfx(S *s, uint8 a) {
  uint8 *ram = s->ram;
  ram[kProcessing + 1] = a;
  ram[kJumpTimer] = 4;
  CY(21);
  KeyOffVoices(s, 0x80);
  ram[kSfxChannels] |= 0x80;
  for (int i = 0; i < 0x20; i++)
    ram[0x300 + i] = 0;
  CY(8 + 382 + 5);
}

// The jump and girder sounds: their note and volume on voice 7 (L_0A68 / L_0AF7).
static void JumpSfxNote(S *s, uint8 instr, uint8 note) {
  uint8 *ram = s->ram;
  CY(instr == 8 ? 8 + 2 : 2 + 8);  // "call L_0AB1" (mov a,#8) or "mov a,#7; call L_0AB3"
  SetSfxInstrumentCh7(s, instr);
  ram[kCurCh] = 0x0e;
  CY(2 + 5 + 2 + 8);
  NoteVCMD(s, 0x0e, note);
}

// The volume $38/$28 on voice 7, key on (L_0A68 / L_0B1C).
static void JumpSfxKeyOn(S *s, uint8 vol) {
  s->ram[0x10] = vol;
  CY(2 + 4 + 2 + 8);
  DSPWrite(s, 0x70, vol);
  CY(2 + 4 + 2 + 8);
  DSPWrite(s, 0x71, vol);
  CY(2 + 8);
  KeyOnVoices(s, 0x80);
}

// L_0A51: the jump sound. Returns the carry (-1: not known).
static int JumpSfx(S *s) {
  uint8 *ram = s->ram;
  CY(4 + 2);
  if (ram[kJumpTimer]) {
    CY(kTaken + 5 + 2);
    if (--ram[kJumpTimer]) {
      CY(kTaken + 5);
      return 1;
    }
    ram[kJumpSfxTimer] = 0x30;
    CY(5 + 4);
    JumpSfxNote(s, 8, 0xb2);
    ram[kSlide + 0x0f] = 0;
    ram[kSlide + 0x0e] = 5;
    CY(2 + 4 + 2 + 4 + 2);
    CallCalcPortamentoDelta(s, 0x0e, 0xb5);
    JumpSfxKeyOn(s, 0x38);
  } else if (CY(5), --ram[kJumpSfxTimer] != 0) {
    CY(kTaken + 5 + 2);
    if (ram[kJumpSfxTimer] == 0x2a) {
      ram[kCurCh] = 0x0e;
      ram[kSlide + 0x0f] = 0;
      ram[kSlide + 0x0e] = 0x12;
      CY(21);
      CallCalcPortamentoDelta(s, 0x0e, 0xb9);
      CY(4);
    } else {
      CY(kTaken);
    }
  } else {
    ram[kProcessing + 1] = 0;
    ram[kSfxChannels] &= 0x7f;
    CY(17);
    if (ram[kBackupSrcn + 0x0e]) {
      CY(kTaken + 3);
      RestoreMusicSample(s, 0x0e);
    } else if (CY(3 + 2), ram[kInstr + 0x0e]) {
      CY(3);
      SetInstrumentL0D4B(s, 0x0e, ram[kInstr + 0x0e], s->y);
    } else {
      CY(kTaken + 5);
    }
    return -1;
  }
  CY(2 + 5);  // L_0A99
  if (ram[kJumpSfxTimer] == 2) {
    CY(2 + 8);
    KeyOffVoices(s, 0x80);
  } else {
    CY(kTaken);
  }
  ram[0x13] &= 0x7f;
  CY(4 + 3 + 2);
  if (ram[kSlide + 0x0e]) {
    CY(2 + 8);
    SlideStepSetPitch(s, 0x0e);
    CY(5);
  } else {
    CY(kTaken + 5);
  }
  return -1;
}

// L_0B08: the girder sound.
static int GirderSfx(S *s) {
  uint8 *ram = s->ram;
  CY(4 + 2);
  if (ram[kJumpTimer]) {
    CY(kTaken + 5 + 2);
    if (--ram[kJumpTimer]) {
      CY(kTaken + 5);
      return 1;
    }
    ram[kJumpSfxTimer] = 0x18;
    CY(5 + 4);
  } else if (CY(5), --ram[kJumpSfxTimer] != 0) {
    CY(kTaken + 5 + 2);
    if (ram[kJumpSfxTimer] != 0x0c) {
      CY(kTaken);
      goto keyoff;
    }
  } else {
    ram[kProcessing + 1] = 0;
    ram[kSfxChannels] &= 0x7f;
    CY(17);
    SetInstrumentL0D4B(s, 0x0e, ram[kInstr + 0x0e], s->y);
    return -1;
  }
  JumpSfxNote(s, 7, 0xa4);
  CY(4);
  JumpSfxKeyOn(s, 0x28);
keyoff:
  CY(2 + 5);
  if (ram[kJumpSfxTimer] == 2) {
    CY(2 + 8);
    KeyOffVoices(s, 0x80);
    CY(5);
  } else {
    CY(kTaken + 5);
  }
  return -1;
}

// ProcessAPU1SFX
static int ProcessAPU1SFX(S *s) {
  uint8 a = s->ram[kProcessing + 1];
  CY(3 + 2 + 2);
  if (a == 1) {
    CY(kTaken);
    return JumpSfx(s);
  }
  CY(2 + 2);
  if (a == 4) {
    CY(kTaken + 3);
    return GirderSfx(s);
  }
  CY(5);
  return a >= 4;
}

// ProcessAPU1Input ($1DFA): Yoshi drums, SFX echo, pause, the jump and girder sounds.
// Returns the carry it leaves (ProcessAPU0Input's speed-up adds it), -1 if not known.
static int ProcessAPU1Input(S *s) {
  uint8 *ram = s->ram;
  uint8 a = ram[kInput + 1];
  static const uint8 kOrder[7] = { 0xff, 2, 3, 5, 6, 7, 8 };  // its cmp/beq chain
  CY(3);
  int k = 0;
  while (k < 7 && kOrder[k] != a)
    k++;
  CY(4 * k + (k < 7 ? 2 + 4 : 0));
  switch (a) {
  case 0xff:
    AmkCtx_Unsupported(s->c, "song upload");
  case 2: case 3:
    CY(a == 2 ? 2 + 4 + 5 + 8 : 2 + 5 + 8);
    ram[kYoshiDrums] = a == 2;
    HandleYoshiDrums(s);
    CY(3);
    return ProcessAPU1SFX(s);
  case 5: case 6:
    CY(a == 5 ? 2 + 4 + 4 + 8 : 2 + 4 + 8);
    ram[kSfxEcho] = a == 5 ? 0 : 0xff;
    EffectModifier(s);
    CY(4);
    return ProcessAPU1SFX(s);
  case 7:  // pause
    CY(15 + 4);
    ram[kInput] = 0x11;
    ram[kProtectSfx6] = 0x11;
    return ProcessAPU1SFX(s);
  case 8:  // unpause
    CY(2 + 11 + 4);
    ram[kInput] = 0x12;
    ram[kProtectSfx6] = 0;
    return ProcessAPU1SFX(s);
  }
  if (s->v108) {  // 1.0.8: $09 unpauses with the silent SFX
    CY(2 + 2);
    if (a == 9) {
      CY(2 + 4 + 11 + 4);
      ram[kInput] = 0x2c;
      ram[kProtectSfx6] = 0;
      return ProcessAPU1SFX(s);
    }
    CY(kTaken);
  }
  CY(2 + 2);
  if (a == 1) {
    CY(kTaken);
    StartJumpSfx(s, 1);
    return 1;
  }
  CY(3 + 2 + 2);
  if (ram[kProcessing + 1] == 1) {
    CY(kTaken);
    return ProcessAPU1SFX(s);
  }
  CY(3 + 2 + 2);
  if (a == 4) {
    CY(kTaken + 3);
    StartJumpSfx(s, 4);
    return 1;
  }
  return ProcessAPU1SFX(s);
}

// L_0E14: the tempo A + $0387 + carry (18 cycles with its RET).
static void SetTempo(S *s, uint8 a, int carry) {
  s->ram[kTempo + 1] = (uint8)(a + s->ram[kTempoAdd] + carry);
  s->ram[kTempo] = 0;
  CY(18);
}

// ProcessAPU0Input ($1DF9): SFX on channel 6; $80+: the music speeds up.
static void ProcessAPU0Input(S *s, int carry) {
  uint8 *ram = s->ram;
  CY(3 + 2);
  if (ram[kInput] & 0x80) {  // SpeedUpMusic, then ProcessAPU0Input again
    if (carry < 0)
      AmkCtx_Unsupported(s->c, "speed-up with an unknown carry");
    ram[kTempoAdd] = 0x0a;
    CY(kTaken + 2 + 5 + 3 + 8);
    SetTempo(s, ram[kTempo + 1], carry);
    ram[kInput + 3] = 0x1d;
    ram[kInput] = 0x1d;
    ram[kProcessing] = 0;
    ram[kProcessing + 3] = 0;
    CY(20 + 3 + 2);
  }
  uint8 a = ram[kInput];
  CY(5 + 2);
  if (a == 0x11) {
    CY(kTaken);
  } else if (CY(5 + 2), a == 0x12) {
    CY(kTaken);
  } else if (CY(5 + 2), ram[kProcessing] == 0x1d) {
    CY(kTaken + 5 + 2);
    if (ram[kSfxPtr + 0x0d] != 0) {
      CY(5);
      return;  // the "hurry up" sound isn't overwritten
    }
    CY(kTaken);
  }
  CY(13);
  ProcessSFXInput(s, 0x0c, 0, 0x40);
}

// PlayPSwitchSFX (!PSwitchIsSFX): the P-switch song as SFX on channels 5-7, from the
// engine's own data (from the BMI in ProcessAPU3Input; its RET ends that routine).
static void PlayPSwitchSFX(S *s) {
  uint8 *ram = s->ram;
  uint16 ch5 = s->ad->pswitch_sfx, ch6 = (uint16)(ch5 + 0x3f), ch7 = (uint16)(ch5 + 0x5b);
  SetWord(ram, kSfxPtr + 0x0a, ch5);
  SetWord(ram, kSfxPtr + 0x0c, ch6);
  SetWord(ram, kSfxPtr + 0x0e, ch7);
  CY(6 * 5 + 2);  // six "mov dp,#imm", "mov y,#$06"
  for (uint8 y = 6; y; y--) {  // the SFX pointers to their backups
    ram[kSfxPtrBackup + 9 + y] = ram[kSfxPtr + 9 + y];
    CY(5 + 6 + 4 + (y > 1 ? kTaken : 0));
  }
  ram[kSfxNoteTimer + 0x0e] = 3;
  ram[kSfxNoteTimer + 0x0c] = 3;
  ram[kSfxNoteTimer + 0x0a] = 3;
  CY(2 + 2 + 3 * 4 + 2 + 2 + 8);  // ... "mov a,#$e0", "call KeyOffVoices"
  KeyOffVoices(s, 0xe0);
  ram[kSfxChannels] |= 0xe0;
  CY(5 + 5);
}

// ProcessAPU3Input ($1DFC): SFX on channel 7.
static void ProcessAPU3Input(S *s) {
  uint8 *ram = s->ram;
  if (s->ad->pswitch_sfx) {  // "mov a,$03; bmi PlayPSwitchSFX"
    CY(3 + 2);
    if (ram[kInput + 3] & 0x80) {
      CY(kTaken);
      PlayPSwitchSFX(s);
      return;
    }
  }
  CY(5 + 2);
  if (ram[kProcessing + 3] == 0x1d) {
    CY(kTaken + 5 + 2);
    if (ram[kSfxPtr + 0x0f] != 0) {
      CY(5);
      return;
    }
    CY(kTaken);
  }
  CY(13 + 4);
  ProcessSFXInput(s, 0x0e, 3, 0x80);
}

// ReadInputRegister: APU port X to $00+x if it changed.
static void ReadInputRegister(S *s, uint8 x) {
  uint8 *ram = s->ram;
  CY(4);  // MOV A,X; MOV Y,A
  uint8 in = AmkPortIn(s->c, x);  // MOV A,$F4+X; CMP A,$F4+X; BNE (on the MOV's cycle)
  uint8 old = ram[kPrevInput + x];
  ram[kPrevInput + x] = in;
  ram[kInput + x] = old != in ? in : 0;
  CY(10 + 17 + (old != in ? kTaken + 12 : 12));
}

// --- Music: commands ---

// ClearRemoteCodeAddresses (66 cycles with its RET)
static void ClearRemoteCodeAddresses(S *s, uint8 x) {
  uint8 *ram = s->ram;
  ram[kRemote2 + 1 + x] = 0;
  ram[kRemote2 + x] = 0;
  ram[kRemote + 1 + x] = 0;
  ram[kRemote + x] = 0;
  ram[kRemoteTimeValue + x] = 0;
  ram[kRemoteLeft + x] = 0;
  ram[kRemoteType + x] = 0;
  ram[kRunningRemote] = 0;
  CY(66);
}

// ModifyEchoDelay with delay 0: echo writes off, ESA $FF00 ("a delay of 0 needs 4
// bytes"), EDL 0; WaitForDelay has nothing to wait for (a longer delay clears the new
// echo buffer in a loop that takes the SPC700 ~0.1 s: that stays on the SPC700).
static void ModifyEchoDelayZero(S *s) {
  uint8 *ram = s->ram;
  CY(4 + 8 + 15 + 4 + 5 + 2 + 8);  // push, call GetBufferAddress, push y, mov, mov, call
  ram[kNck] = 0x60;
  ModifyNoise(s, 0);
  CY(4 + 5);
  AmkDspWrite(s->c, 0x6d, 0xff);
  CY(4 + 4 + 5);
  AmkDspWrite(s->c, 0x7d, 0);
  ram[kEchoDelay] = 0;
  ram[kMaxEchoDelay] = 0;
  CY(4 + 4 + 5 + 8 + 12 + 5 + 2 + 8);  // ... call WaitForDelay (nothing), mov, mov, call
  ram[kNck] = 0x40;
  ModifyNoise(s, 0);
  CY(8 + 12 + 5 + 2 + 3);
  ram[kNck] = 0;
  ModifyNoise(s, 0);
}

// $F4 xx: toggles. Returns X.
static uint8 CmdF4(S *s) {
  uint8 *ram = s->ram;
  uint8 x;
  uint8 a = CallGCD(s, &x);
  int carry = a >> 7;
  uint8 idx = (uint8)(a << 1);
  CY(2 + 2 + 6);
  switch (idx) {
  case 0:   // Yoshi drums on channel 5
    ram[kYoshiChannels] ^= 0x20;
    CY(3 + 2 + 4 + 8);
    HandleYoshiDrums(s);
    ram[kAmmFlags] ^= 1;
    CY(2 + 17);
    break;
  case 2:   // legato
    ram[kLegato] ^= ram[kChBit];
    ram[kLegato2] &= (uint8)~ram[kChBit];
    CY(34);
    break;
  case 4:   // light staccato
    ram[kWaitTime] ^= 3;
    CY(17);
    break;
  case 6:   // echo toggle
    ram[kMusicEcho] ^= ram[kChBit];
    CY(6 + 3 + 3);
    EffectModifier(s);
    break;
  case 10:  // sync on
    ram[kOutPorts + 1] = 0;
    ram[kOutPorts] = 0;
    ram[kAmmFlags] ^= 2;
    CY(18 + 17);
    break;
  case 12:  // Yoshi drums on this channel
    ram[kYoshiChannels] ^= ram[kChBit];
    CY(6 + 8);
    HandleYoshiDrums(s);
    ram[kAmmFlags] ^= 1;
    CY(4 + 2 + 17);
    break;
  case 14:  // the tempo back to normal
    if (s->ad->pre105) {  // before 1.0.5: from A = 0 (the tempo becomes 0 + carry)
      ram[kTempoAdd] = 0;
      CY(2 + 5 + 3 + 3);
      SetTempo(s, 0, carry);
      break;
    }
    ram[0xffff] = idx;
    ram[kTempoAdd] = 0;
    CY(5 + 2 + 5 + 3 + 3 + 3);
    SetTempo(s, ram[kTempo + 1], carry);
    break;
  case 16:  // the N-SPC velocity table
    ram[kSecondVTable] = 1;
    CY(13);
    break;
  case 18:  // the instrument back
    x = ram[kCurCh];
    ram[kBackupSrcn + x] = 0;
    CY(3 + 2 + 6 + 3);
    RestoreInstrumentInformation(s, x);
    break;
  default:
    AmkCtx_Unsupported(s->c, "$F4 with an unknown parameter");
  }
  return ram[kCurCh];
}

// $FA xx yy. Returns X.
static uint8 CmdFA(S *s) {
  uint8 *ram = s->ram;
  uint8 x;
  uint8 a = CallGCD(s, &x);
  CY(2 + 2 + 6);
  switch ((uint8)(a << 1)) {
  case 0:   // pitch modulation channels
    ram[kMusicPMod] = CallGCD(s, &x);
    CY(4 + 3);
    EffectModifier(s);
    return x;
  case 2: {  // GAIN
    a = CallGCD(s, &x);
    ram[kBackupSrcn + x] = 1;
    CY(4 + 2 + 6 + 8);
    uint16 b = GetBackupInstrTable(s, x);
    SetWord(ram, 0x14, b);
    ram[(uint16)(b + 3)] = a;
    ram[(uint16)(b + 1)] &= 0x7f;
    CY(5 + 4 + 2 + 7 + 2 + 6 + 2 + 7 + 3);
    UpdateInstr(s, x);
    return x;
  }
  case 4:   // h tune
    a = CallGCD(s, &x);
    ram[kHTune + x] = a;
    CY(6 + 5);
    return x;
  case 6:   // volume multiplier
    a = CallGCD(s, &x);
    ram[kVolMult + x] = a;
    ram[kVolChanged] |= ram[kChBit];
    CY(6 + 6 + 5);
    return x;
  case 8:   // reserve echo buffer
    a = CallGCD(s, &x);
    CY(2);
    if (a == 0) {  // .modifyEchoDelay with delay 0: nothing to wait for or clear
      CY(kTaken + 4 + 5 + 8);
      ModifyEchoDelayZero(s);
      ram[kMaxEchoDelay] = 0;
      CY(4 + 5 + 3 + 5);
      return ram[kCurCh];
    }
    if (a > ram[kMaxEchoDelay])
      AmkCtx_Unsupported(s->c, "echo buffer reserved (cleared in a loop)");
    CY(4 + 2 + (a == ram[kMaxEchoDelay] ? kTaken : 2 + kTaken) + 4 + 5);
    ram[kEchoDelay] = a;
    AmkDspWrite(s->c, 0x7d, a);  // "mov $f2,#$7d; mov $f3,a"
    ram[kNck] &= 0x20;
    CY(4 + 5 + 2 + 3);
    ModifyNoise(s, 0);
    return x;
  case 10:  // .gainRest: nothing (X stays 10)
    CY(5);
    return 10;
  case 12:  // velocity table
    if (s->ad->pre105)  // before 1.0.5 the table has 6 entries: this jumps into code
      AmkCtx_Unsupported(s->c, "$FA $06 before AddmusicK 1.0.5");
    ram[kSecondVTable] = CallGCD(s, &x);
    ram[kVolChanged] = 0xff;
    CY(4 + 5 + 3 + 5);
    return ram[kCurCh];
  default:
    AmkCtx_Unsupported(s->c, "$FA with an unknown parameter");
  }
}

// $FB: arpeggio, trill, glissando.
static uint8 CmdFB(S *s) {
  uint8 *ram = s->ram;
  uint8 x;
  uint8 a = CallGCD(s, &x);
  CY(2);
  if (a & 0x80) {
    ram[kArpType + x] = (uint8)((a & 0x7f) + 1);
    ram[kArpCount + x] = 2;
    CY(kTaken + 2 + 2 + 6 + 2 + 6);
    a = CallGCDF(s, x);
    ram[kArpLen + x] = a, ram[kArpLeft + x] = a;
    CY(6 + 6);
    a = CallGCDF(s, x);
    ram[kArpSpecial + x] = a;
    ram[kArpDelta + x] = 0;
    CY(6 + 2 + 6 + 5);
    return x;
  }
  ram[kArpCount + x] = a;
  uint8 n = a;
  CY(6 + 4);
  a = CallGCDF(s, x);
  ram[kArpLen + x] = a, ram[kArpLeft + x] = a;
  ram[kArpPtr + x] = ram[(uint8)(kVPtr + x)];
  ram[kArpPtr + 1 + x] = ram[(uint8)(kVPtr + 1 + x)];
  ram[kArpIndex + x] = 0;
  ram[kArpDelta + x] = 0;
  ram[kArpType + x] = 0;
  ram[kArpSpecial + x] = 0;
  CY(6 + 6 + 4 + 6 + 4 + 6 + 2 + 6 + 6 + 6 + 6 + 4 + 2 + 2);
  if (!n) {
    CY(kTaken + 5);
    return x;
  }
  for (; n; n--) {
    CY(4);
    CallGCDF(s, x);
    CY(4 + 4 + (n > 1 ? kTaken : 0));
  }
  CY(5);
  return x;
}

// $FC: remote code.
static uint8 CmdFC(S *s) {
  uint8 *ram = s->ram;
  uint8 x;
  uint8 a1 = CallGCD(s, &x);
  CY(4);
  uint8 a2 = CallGCDF(s, x);
  CY(4);
  uint8 type = CallGCDF(s, x);
  CY(2 + 2);
  if (type == 0xff) {  // at each note start
    CY(kTaken + 4 + 6 + 4 + 6);
    ram[kRemote2 + 1 + x] = a2;
    ram[kRemote2 + x] = a1;
    CallGCDF(s, x);
    CY(5);
  } else if (CY(2 + 2), type == 4) {  // now
    ram[0x14] = ram[kRemote + x];
    ram[0x15] = ram[kRemote + 1 + x];
    uint8 lo = ram[0x14], hi = ram[0x15];
    ram[kRemote + 1 + x] = a2;
    ram[kRemote + x] = a1;
    CY(kTaken + 5 + 4 + 5 + 4 + 4 + 6 + 4 + 6 + 3 + 4 + 3 + 4 + 8);
    x = RunRemoteCode(s, x, kRemote);
    ram[kRemote + x] = lo;
    ram[kRemote + 1 + x] = hi;
    CY(4 + 6 + 4 + 6 + 4);
    CallGCDF(s, x);
    CY(5);
  } else if (CY(2 + 2), type == 0) {
    CY(kTaken + 4 + 4);
    CallGCDF(s, x);
    ClearRemoteCodeAddresses(s, x);
  } else {
    ram[kRemote + 1 + x] = a2;
    ram[kRemote + x] = a1;
    ram[kRemoteType + x] = type == 5 ? 3 : type;
    CY(4 + 6 + 4 + 6 + 2 + 2 + 2 + (type == 5 ? 2 : kTaken) + 6);
    uint8 a = CallGCDF(s, x);
    ram[kRemoteTimeValue + x] = a;
    CY(6 + 5);
  }
  return x;
}

// L_0D40: command A ($DA-$FF) on channel $46 (its body; the dispatch's 12 cycles and the
// CALL are the caller's). Returns X.
static uint8 DispatchCommand(S *s, uint8 cmd) {
  uint8 *ram = s->ram;
  uint8 x, a;
  switch (cmd) {
  case 0xda:  // instrument
    x = ram[kCurCh];
    ram[kBackupSrcn + x] = 0;
    ram[kMusicNoise] &= (uint8)~ram[kChBit];
    CY(23);
    a = CallGCD(s, &x);
    SetInstrument(s, x, a);
    return x;
  case 0xdb:  // pan
    a = CallGCD(s, &x);
    ram[kPan + 1 + x] = a & 0x1f;
    ram[kSurround + x] = a & 0xc0;
    ram[kPan + x] = 0;
    ram[kVolChanged] |= ram[kChBit];
    CY(37);
    return x;
  case 0xdc: {  // pan fade
    a = CallGCD(s, &x);
    ram[kPanFade + x] = a;
    uint8 steps = a;
    CY(5 + 4);
    a = CallGCDF(s, x);
    ram[kPanTarget + x] = a;
    uint8 p = ram[kPan + 1 + x];
    CY(6 + 2 + 5 + 4);
    uint16 ya = CallDivide16(s, (uint8)(a - p), a >= p, steps);
    x = ram[kCurCh];
    ram[kPanDelta + x] = (uint8)ya, ram[kPanDelta + 1 + x] = (uint8)(ya >> 8);
    CY(6 + 2 + 6 + 5);
    return x;
  }
  case 0xde:  // vibrato
    a = CallGCD(s, &x);
    ram[kVibDelay + x] = a;
    ram[kVibFade + x] = 0;
    CY(6 + 2 + 6);
    a = CallGCDF(s, x);
    ram[kVibRate + x] = a;
    CY(6);
    a = CallGCDF(s, x);
    x = ram[kCurCh];
    ram[kVibDepth + x] = a;
    CY(13);
    return x;
  case 0xdf:  // vibrato off
    x = ram[kCurCh];
    ram[kVibDepth + x] = 0;
    CY(13);
    return x;
  case 0xe0:  // master volume
    a = CallGCD(s, &x);
    ram[kMasterVol + 1] = a;
    ram[kMasterVol] = 0;
    ram[kVolChanged] = 0xff;
    CY(19);
    return x;
  case 0xe1: {  // master volume fade
    a = CallGCD(s, &x);
    ram[kMasterVolFade] = a;
    CY(4);
    a = CallGCDF(s, x);
    ram[kMasterVolTarget] = a;
    uint8 v = ram[kMasterVol + 1];
    CY(4 + 3 + 2 + 3);
    SetWord(ram, kMasterVolDelta, CallDivide16(s, (uint8)(a - v), a >= v, ram[kMasterVolFade]));
    CY(5 + 5);
    return ram[kCurCh];
  }
  case 0xe2:  // tempo (+ the carry of the dispatch's ASL)
    a = CallGCD(s, &x);
    SetTempo(s, a, 1);
    return x;
  case 0xe3: {  // tempo fade
    a = CallGCD(s, &x);
    ram[kTempoFade] = a;
    CY(4);
    a = (uint8)(CallGCDF(s, x) + ram[kTempoAdd] + 1);
    ram[kTempoTarget] = a;
    uint8 t = ram[kTempo + 1];
    CY(4 + 4 + 3 + 2 + 3);
    SetWord(ram, kTempoDelta, CallDivide16(s, (uint8)(a - t), a >= t, ram[kTempoFade]));
    CY(5 + 5);
    return ram[kCurCh];
  }
  case 0xe4:  // transpose
    a = CallGCD(s, &x);
    ram[kTranspose] = a;
    CY(4 + 5);
    return x;
  case 0xe5:  // tremolo
    a = CallGCD(s, &x);
    ram[kTremDelay + x] = a;
    CY(6);
    a = CallGCDF(s, x);
    ram[kTremRate + x] = a;
    CY(6);
    a = CallGCDF(s, x);
    x = ram[kCurCh];
    ram[kTremDepth + x] = a;
    CY(13);
    return x;
  case 0xe6:  // second loop
    a = CallGCD(s, &x);
    CY(2);
    if (a == 0) {
      ram[kLoop2Ptr + x] = ram[(uint8)(kVPtr + x)];
      ram[kLoop2Ptr + 1 + x] = ram[(uint8)(kVPtr + 1 + x)];
      ram[kLoop2Count + x] = 0xff;
      CY(33);
      return x;
    }
    CY(kTaken + 4 + 5 + 2 + 2);
    if (ram[kLoop2Count + x] == 1) {
      CY(4 + 5);
      return x;
    }
    CY(kTaken + 2 + 2);
    if (ram[kLoop2Count + x] == 0xff) {
      ram[kLoop2Count + x] = a;
      CY(kTaken + 4 + 6);
    } else {
      ram[kLoop2Count + x]--;
      CY(4 + 5 + 2 + 6 + 4);
    }
    ram[(uint8)(kVPtr + x)] = ram[kLoop2Ptr + x];
    ram[(uint8)(kVPtr + 1 + x)] = ram[kLoop2Ptr + 1 + x];
    CY(25);
    return x;
  case 0xe7:  // volume
    a = CallGCD(s, &x);
    ram[kVolume + 1 + x] = a;
    ram[kVolume + x] = 0;
    ram[kVolChanged] |= ram[kChBit];
    CY(25);
    return x;
  case 0xe8: {  // volume fade
    a = CallGCD(s, &x);
    ram[kVolFade + x] = a;
    uint8 steps = a;
    CY(5 + 4);
    a = CallGCDF(s, x);
    ram[kVolTarget + x] = a;
    uint8 v = ram[kVolume + 1 + x];
    CY(6 + 2 + 5 + 4);
    uint16 ya = CallDivide16(s, (uint8)(a - v), a >= v, steps);
    x = ram[kCurCh];
    ram[kVolDelta + x] = (uint8)ya, ram[kVolDelta + 1 + x] = (uint8)(ya >> 8);
    CY(6 + 2 + 6 + 5);
    return x;
  }
  case 0xe9: {  // loop (call)
    uint8 lo = CallGCD(s, &x);
    CY(4);
    uint8 hi = CallGCDF(s, x);
    CY(4);
    a = CallGCDF(s, x);
    ram[kRepeat + x] = a;
    ram[kRepeatReturn + x] = ram[(uint8)(kVPtr + x)];
    ram[kRepeatReturn + 1 + x] = ram[(uint8)(kVPtr + 1 + x)];
    ram[(uint8)(kVPtr + 1 + x)] = hi, ram[kRepeatStart + 1 + x] = hi;
    ram[(uint8)(kVPtr + x)] = lo, ram[kRepeatStart + x] = lo;
    CY(5 + 4 + 6 + 4 + 6 + 4 + 5 + 6 + 4 + 5 + 6 + 5);
    return x;
  }
  case 0xea: {  // vibrato fade
    a = CallGCD(s, &x);
    ram[kVibFade + x] = a;
    uint8 steps = a;
    ram[kVibFadeTarget + x] = ram[kVibDepth + x];
    uint16 ya = Div(ram[kVibDepth + x], steps);
    x = ram[kCurCh];
    ram[kVibFadeDelta + x] = (uint8)ya;
    CY(6 + 4 + 4 + 6 + 4 + 2 + 12 + 3 + 6 + 5);
    return x;
  }
  case 0xeb: case 0xec:  // pitch envelope (release, attack)
    x = ram[kCurCh];
    ram[kPitchEnvType + x] = cmd == 0xeb;
    CY((cmd == 0xeb ? 2 + 4 : 2) + 3 + 6);
    a = CallGCD(s, &x);
    ram[kPitchEnvDelay + x] = a;
    CY(6);
    a = CallGCDF(s, x);
    ram[kPitchEnvLen + x] = a;
    CY(6);
    a = CallGCDF(s, x);
    ram[kPitchEnvSemis + x] = a;
    CY(6 + 5);
    return x;
  case 0xed: {  // ADSR / GAIN
    a = CallGCD(s, &x);
    ram[kBackupSrcn + x] = 1;
    CY(4 + 2 + 6 + 8);
    uint16 b = GetBackupInstrTable(s, x);
    SetWord(ram, 0x14, b);
    a ^= 0x80;
    ram[(uint16)(b + 1)] = a;
    CY(5 + 4 + 2 + 2 + (a & 0x80 ? 0 : kTaken) + 2 + 7);
    uint8 v = CallGCD(s, &x);
    ram[(uint16)(b + ((a & 0x80) ? 2 : 3))] = v;
    CY(2 + ((a & 0x80) ? 0 : 4) + 7 + 3);
    UpdateInstr(s, x);
    return x;
  }
  case 0xee:  // tuning
    a = CallGCD(s, &x);
    ram[kTuning + x] = a;
    CY(6 + 5);
    return x;
  case 0xef:  // echo channels, volume
    a = CallGCD(s, &x);
    ram[kMusicEcho] = a;
    CY(4 + 8);
    EffectModifier(s);
    a = CallGCDF(s, x);
    ram[kEchoVolL] = 0, ram[kEchoVolL + 1] = a;
    CY(2 + 5);
    a = CallGCDF(s, x);
    ram[kEchoVolR] = 0, ram[kEchoVolR + 1] = a;
    CY(2 + 5);
    SetEchoVolume(s);
    return x;
  case 0xf0:  // echo off
    x = ram[kCurCh];
    ram[kMusicEcho] = 0;
    CY(3 + 4 + 4 + 8);
    EffectModifier(s);
    ram[kEchoVolL] = ram[kEchoVolL + 1] = ram[kEchoVolR] = ram[kEchoVolR + 1] = 0;
    CY(4 + 2 + 5 + 5 + 8);
    SetEchoVolume(s);
    a = ram[kEchoVolR + 1] | 0x20;
    ram[kNck] = a;
    CY(2 + 2 + 4 + 3);
    DSPWrite(s, 0x6c, a);
    return x;
  case 0xf1: {  // echo delay, feedback, FIR
    a = CallGCD(s, &x);
    CY(4 + 2);
    if (a > ram[kMaxEchoDelay])
      AmkCtx_Unsupported(s->c, "echo delay grows (buffer cleared in a loop)");
    CY((a == ram[kMaxEchoDelay] ? kTaken : 2 + kTaken) + 4 + 5);
    ram[kEchoDelay] = a;
    AmkDspWrite(s->c, 0x7d, a);  // "mov $f2,#$7d; mov $f3,a"
    ram[kNck] &= 0x1f;
    CY(4 + 4 + 5 + 2 + 8);
    ModifyNoise(s, 0);
    a = CallGCD(s, &x);
    CY(2 + 8);
    DSPWrite(s, 0x0d, a);
    uint8 i = (uint8)(CallGCDF(s, x) * 8);
    uint16 ef = s->ad->echo_filter0;
    CY(2 + 9 + 2 + 2);
    for (int k = 0; k < 8; k++) {
      CY(5 + 8);
      DSPWrite(s, (uint8)(0x0f + 0x10 * k), ram[(uint16)(ef + (uint8)(i + k))]);
      CY(2 + 2 + 2 + 2 + 2 + 2 + (k < 7 ? kTaken : 0));
    }
    x = ram[kCurCh];
    CY(3 + 3);
    SetEchoVolume(s);
    return x;
  }
  case 0xf2: {  // echo volume fade
    a = CallGCD(s, &x);
    ram[kEchoFade] = a;
    CY(4);
    a = CallGCDF(s, x);
    ram[kEchoTargetL] = a;
    uint8 v = ram[kEchoVolL + 1];
    CY(4 + 3 + 2 + 3);
    SetWord(ram, kEchoDeltaL, CallDivide16(s, (uint8)(a - v), a >= v, ram[kEchoFade]));
    x = ram[kCurCh];
    CY(5);
    a = CallGCDF(s, x);
    ram[kEchoTargetR] = a;
    v = ram[kEchoVolR + 1];
    CY(4 + 3 + 2 + 3);
    SetWord(ram, kEchoDeltaR, CallDivide16(s, (uint8)(a - v), a >= v, ram[kEchoFade]));
    CY(5 + 5);
    return ram[kCurCh];
  }
  case 0xf3: {  // sample (MSampleLoad)
    a = CallGCD(s, &x);
    ram[kBackupSrcn + x] = 1;
    CY(3 + 4 + 2 + 6 + 8);
    uint16 b = GetBackupInstrTable(s, x);
    SetWord(ram, 0x14, b);
    ram[b] = a;
    CY(5 + 4 + 2 + 7);
    a = CallGCD(s, &x);
    ram[(uint16)(b + 4)] = a;
    CY(2 + 7 + 3);
    UpdateInstr(s, x);
    return x;
  }
  case 0xf4:
    return CmdF4(s);
  case 0xf5:  // FIR filter
    CY(2);
    for (uint8 r = 0x0f; r < 0x80; r += 0x10) {
      CY(4);
      a = CallGCD(s, &x);
      CY(4 + 8);
      DSPWrite(s, r, a);
      CY(2 + 2 + 2 + 2 + 2 + (r < 0x7f ? kTaken : 0));
    }
    CY(5);
    return x;
  case 0xf6: {  // DSP write
    uint8 r = CallGCD(s, &x);
    CY(4);
    a = CallGCDF(s, x);
    CY(4 + 3);
    DSPWrite(s, r, a);
    return x;
  }
  case 0xf7: case 0xf8:  // noise ($F7's handler is $F8's)
    a = CallGCD(s, &x);
    ram[kMusicNoise] |= ram[kChBit];
    CY(6 + 8);
    ModifyNoise(s, a);
    CY(3);
    EffectModifier(s);
    return x;
  case 0xf9:  // data to the 65816
    a = CallGCD(s, &x);
    ram[kOutPorts + 1] = a;
    CY(5);
    a = CallGCDF(s, x);
    ram[kOutPorts] = a;
    CY(5 + 5);
    return x;
  case 0xfa:
    return CmdFA(s);
  case 0xfb:
    return CmdFB(s);
  case 0xfc:
    return CmdFC(s);
  default:  // $DD (handled by the readahead), $FD-$FF: no handler in the table
    AmkCtx_Unsupported(s->c, "command without a handler");
  }
}

// L_0C57: channel X's commands until a note (*note, kVcmdNote) or a $00 byte (kVcmdEnd:
// remote code done, after its RET; kVcmdNextPhrase: the track's end). Returns X.
static uint8 ReadVcmds(S *s, uint8 x, uint8 *note, int *result) {
  uint8 *ram = s->ram;
  for (int guard = 0;; guard++) {
    if (guard > 4096)
      AmkCtx_Unsupported(s->c, "endless command loop");
    uint8 a = CallGCDF(s, x);
    CY(2);
    if (a == 0) {
      CY(4 + 2);
      if (ram[kRunningRemote]) {
        CY(5);
        *result = kVcmdEnd;
        return x;
      }
      CY(kTaken + 4 + 2);
      if (ram[kRepeat + x] == 0) {
        CY(kTaken);
        *result = kVcmdNextPhrase;
        return x;
      }
      CY(5 + 2);
      if (--ram[kRepeat + x]) {
        ram[(uint8)(kVPtr + x)] = ram[kRepeatStart + x];
        ram[(uint8)(kVPtr + 1 + x)] = ram[kRepeatStart + 1 + x];
        CY(kTaken + 15);
      } else {
        ram[(uint8)(kVPtr + x)] = ram[kRepeatReturn + x];
        ram[(uint8)(kVPtr + 1 + x)] = ram[kRepeatReturn + 1 + x];
        CY(15 + 4);
      }
      CY(5 + 4);
      continue;
    }
    CY(kTaken + 2);
    if (!(a & 0x80)) {  // a duration, then maybe the duration % / velocity
      ram[kNoteLen + x] = a;
      CY(6);
      a = CallGCDF(s, x);
      CY(2);
      if (!(a & 0x80)) {
        ram[kNoteDurPct + x] = ram[(uint16)(s->ad->note_durations + ((a >> 4) & 7))];
        uint8 v = a & 0x0f;
        if (ram[kSecondVTable])
          v |= 0x10;
        ram[kNoteVol + x] = ram[(uint16)(s->ad->velocity_values + v)];
        ram[kVolChanged] |= ram[kChBit];
        CY(37 + (ram[kSecondVTable] ? 2 : kTaken) + 19);
        a = CallGCDF(s, x);
      } else {
        CY(kTaken);
      }
    } else {
      CY(kTaken);
    }
    CY(2 + 2);
    if (a >= 0xda) {
      CY(8 + 12);
      x = DispatchCommand(s, a);
      CY(4);
      continue;
    }
    CY(kTaken);
    *note = a;
    *result = kVcmdNote;
    return x;
  }
}

// --- Music: per channel ---

// ShouldSkipKeyOff (its body): true (carry set) = key the voice off before the next note.
// May run the channel's remote code (*px = X).
static bool ShouldSkipKeyOff(S *s, uint8 *px) {
  uint8 *ram = s->ram;
  uint8 x = *px;
  uint16 p = Word(ram, (uint8)(kVPtr + x));
  SetWord(ram, 0x14, p);
  CY(15);
  uint8 y = 0, a;
  for (int guard = 0;; guard++) {
    if (guard > 1024)
      AmkCtx_Unsupported(s->c, "endless key-off lookahead");
    a = ram[(uint16)(p + y)];
    CY(8);
    if (a == 0) {
      CY(kTaken);
      break;
    }
    CY(2);
    if (!(a & 0x80)) {
      for (;;) {
        if (++guard > 1024)
          AmkCtx_Unsupported(s->c, "endless key-off lookahead");
        y++;
        a = ram[(uint16)(p + y)];
        CY(10);
        if (a & 0x80)
          break;
        CY(kTaken);
      }
    } else {
      CY(kTaken);
    }
    CY(4);
    if (a == 0xc6) {
      CY(kTaken + 7);
      return false;
    }
    CY(4);
    if (a < 0xda) {
      CY(kTaken);
      break;
    }
    CY(8);
    if (a == 0xfb) {
      y++;
      a = ram[(uint16)(p + y)];
      CY(14);
      if (!(a & 0x80)) {
        ram[0x10] = a;
        y = (uint8)(y + a + 2);
        CY(kTaken + 19);
      } else {
        y = (uint8)(y + 3);
        CY(10);
      }
      CY(2 + 4);
    } else {
      y = (uint8)(y + ram[(uint16)(s->ad->command_lengths - 0xda + a)]);
      CY(kTaken + 15 + 4);
    }
  }
  ram[0x10] = a;
  CY(17);
  if (ram[kChBit] & ram[kLegato] & ram[kLegato2]) {
    CY(kTaken + 7);
    return false;
  }
  CY(7);
  if (ram[kInRest + x]) {
    CY(kTaken + 7);
    return true;
  }
  CY(9);
  if (ram[kRemoteType + x] != 3) {
    CY(kTaken + 7);
    return true;
  }
  CY(7);
  if (a != 0xc7) {
    CY(9);
    if (ram[kDurLeft + x] == ram[kWaitTime]) {
      CY(kTaken + 7);
      return true;
    }
  } else {
    CY(kTaken);
  }
  CY(8);
  *px = RunRemoteCode(s, x, kRemote);
  CY(4 + 7);
  return false;
}

// L_10A1: a tick of a note that goes on: remote code, key off before the next note,
// $DD pitch bends, slides and vibrato. Returns X.
static uint8 NoteReadahead(S *s, uint8 x) {
  uint8 *ram = s->ram;
  CY(9);
  if (ram[kRemoteType + x] == 1) {
    CY(15);
    if (--ram[kRemoteLeft + x] == 0) {
      CY(8);
      x = RunRemoteCode(s, x, kRemote);
    } else {
      CY(kTaken);
    }
  } else {
    CY(kTaken);
  }
  CY(11);
  if (--ram[kNoteLeft + x] != 0) {
    CY(9);
    if (ram[kRemoteType + x] == 2) {
      CY(12);
      if (ram[kRemoteTimeValue + x] == ram[kNoteLeft + x]) {
        CY(8);
        bool k = ShouldSkipKeyOff(s, &x);
        CY(2);
        if (k) {
          CY(8);
          x = RunRemoteCode(s, x, kRemote);
        } else {
          CY(kTaken);
        }
      } else {
        CY(kTaken);
      }
    } else {
      CY(kTaken);
    }
    CY(9);
    if (ram[kDurLeft + x] != ram[kWaitTime]) {
      CY(kTaken);
      goto after_keyoff;
    }
  } else {
    CY(kTaken);
  }
  CY(8);
  if (ShouldSkipKeyOff(s, &x)) {
    CY(2 + 11);
    KeyOffVoicesWithCheck(s, ram[kChBit]);
  } else {
    CY(2 + kTaken);
  }
after_keyoff:
  ram[0x13] &= 0x7f;
  CY(10);
  bool dd_check;
  if (!ram[kSlide + x]) {
    CY(kTaken);
    dd_check = true;
  } else {
    CY(8);
    dd_check = (ram[kChBit] & ram[kSfxChannels]) != 0;
    if (!dd_check)
      CY(kTaken);
  }
  if (dd_check) {
    uint16 p = Word(ram, (uint8)(kVPtr + x));
    CY(10);
    if (ram[p] != 0xdd) {
      CY(kTaken);
      goto pitch;
    }
    CY(8);
    if (ram[kChBit] & ram[kSfxChannels]) {  // skip the $DD on a muted channel
      CY(5);
      ram[0x10] = 4;
      for (int k = 0; k < 4; k++) {
        CallSkipByte(s, x);
        ram[0x10]--;
        CY(5 + (k < 3 ? kTaken : 0));
      }
      CY(4);
    } else {  // $DD delay length note: a pitch bend from this note
      CY(kTaken);
      CallSkipByte(s, x);
      uint8 a = CallGCDF(s, x);
      ram[kSlideDelay + x] = a;
      CY(5);
      a = CallGCDF(s, x);
      ram[kSlide + x] = a;
      CY(5);
      a = (uint8)(CallGCDF(s, x) + ram[kTranspose]);
      CY(5);
      CallCalcPortamentoDelta(s, x, a);
      x = ram[kCurCh];
    }
  }
  // L_1111
  CY(6);
  if (ram[kSlideDelay + x]) {
    ram[kSlideDelay + x]--;
    CY(9);
  } else {
    CY(kTaken + 8);
    if (!(ram[kSfxChannels] & ram[kChBit])) {
      ram[0x13] |= 0x80;
      CY(21);
      bool done = --ram[kSlide + x] == 0;
      FadeStep(s, x, 0xb0, done);
    } else {
      CY(kTaken);
    }
  }
pitch:  // L_112A
  LoadNote(s, x);
  CY(6);
  if (ram[kVibDepth + x]) {
    CY(11);
    if (ram[kVibDelay + x] == ram[kVibCount + x]) {
      // L_1144: vibrato (and its fade) while the voice plays
      CY(kTaken + 9);
      if (!(ram[kPlayingVoices] & ram[kChBit])) {
        CY(kTaken + 5);
        return x;
      }
      uint8 a = ram[kVibFade + x];
      CY(7);
      if (a) {
        CY(7);
        if (a == ram[kVibFadeCount + x]) {
          ram[kVibDepth + x] = ram[kVibFadeTarget + x];
          CY(14);
        } else {
          CY(kTaken + 7);
          if (ram[kVibFadeCount + x]) {
            a = ram[kVibDepth + x];
            CY(4);
          } else {
            a = 0;
            CY(kTaken);
          }
          ram[kVibDepth + x] = (uint8)(a + ram[kVibFadeDelta + x]);
          ram[kVibFadeCount + x]++;
          CY(21);
        }
      } else {
        CY(kTaken);
      }
      a = (uint8)(ram[kVibPhase + x] + ram[kVibRate + x]);
      ram[kVibPhase + x] = a;
      CY(18);
      Vibrato(s, x, a);
      return x;
    }
    ram[kVibCount + x]++;
    CY(5);
  } else {
    CY(kTaken);
  }
  CY(5);
  if (ram[0x13] & 0x80) {
    CY(kTaken + 3);
    SetPitch(s, x);
  } else {
    CY(5);
  }
  return x;
}

// HandleArpeggio. Returns X.
static uint8 HandleArpeggio(S *s, uint8 x) {
  uint8 *ram = s->ram;
  CY(5 + 2);
  if (!ram[kArpCount + x]) {
    CY(kTaken + 5);
    return x;
  }
  uint8 a = (uint8)(ram[kArpLeft + x] - 1);
  ram[kArpLeft + x] = a;
  CY(5 + 2 + 6 + 2);
  if (a != 0) {
    CY(3 + 2);
    if (a == ram[kWaitTime]) {
      CY(kTaken + 21);
      if (!(ram[kChBit] & ram[kLegato] & ram[kLegato2])) {
        CY(3);
        KeyOffVoicesWithCheck(s, ram[kChBit]);
      } else {
        CY(kTaken + 5);
      }
    } else {
      CY(5);
    }
    return x;
  }
  CY(kTaken + 4 + 2 + 2);
  switch (ram[kArpType]) {  // (channel 0's type: the engine reads it without X)
  case 1:  // trill
    ram[kArpDelta + x] ^= ram[kArpSpecial + x];
    CY(kTaken + 20);
    break;
  case 2:  // glissando
    ram[kArpDelta + x] += ram[kArpSpecial + x];
    CY(2 + 2 + kTaken + 22);
    break;
  default:
    CY(2 + 2);
    for (int guard = 0;; guard++) {
      if (guard > 256)
        AmkCtx_Unsupported(s->c, "endless arpeggio");
      a = (uint8)(ram[kArpIndex + x] + 1);
      CY(5 + 2 + 5 + 2);
      if (a == ram[kArpCount + x]) {
        a = ram[kArpSpecial + x];
        CY(5);
      } else {
        CY(kTaken);
      }
      ram[kArpIndex + x] = a;
      uint8 y = a;
      ram[0x14] = ram[kArpPtr + x];
      ram[0x15] = ram[kArpPtr + 1 + x];
      a = ram[(uint16)(Word(ram, 0x14) + y)];
      CY(36);
      if (a != 0x80) {
        ram[kArpDelta + x] = a;
        CY(6 + 4);
        break;
      }
      ram[kArpSpecial + x] = (uint8)(y + 1);  // the loop point
      CY(kTaken + 2 + 2 + 6 + 4);
    }
    break;
  }
  ram[kArpLeft + x] = ram[kArpLen + x];
  CY(5 + 6 + 5 + 8);
  x = NoteVCMD(s, x, ram[kPrevNote + x]);
  CY(21);
  if (!(ram[kChBit] & ram[kLegato] & ram[kLegato2])) {
    CY(3);
    KeyOnVoices(s, ram[kChBit]);
  } else {
    CY(kTaken + 5);
  }
  return x;
}

// L_0FDB: the music tick's fades of channel X (volume, tremolo, pan), VOL L/R set.
static void MusicVoiceFades(S *s, uint8 x) {
  uint8 *ram = s->ram;
  CY(4 + 2);
  if (ram[kVolFade + x]) {
    ram[kVolChanged] |= ram[kChBit];
    CY(23);
    bool done = --ram[kVolFade + x] == 0;
    FadeStep(s, x, 0x40, done);
  } else {
    CY(kTaken);
  }
  uint8 y = ram[kTremDepth + x];
  CY(6 + 2);
  if (y && (CY(11), ram[kTremDelay + x] == ram[kTremCount + x])) {
    ram[kVolChanged] |= ram[kChBit];
    uint8 a = ram[kTremPhase + x];
    CY(11 + 2);
    if (!(a & 0x80)) {
      a = (uint8)(a + ram[kTremRate + x]);
      CY(kTaken + 7);
    } else if ((uint8)(y + 1) != 0) {
      a = (uint8)(a + ram[kTremRate + x]);
      CY(4 + kTaken + 7);
    } else {
      a = 0x80;
      CY(4 + 6);
    }
    ram[kTremPhase + x] = a;
    CY(6 + 8);
    TremoloVolume(s, x, a);
    CY(4);
  } else {
    if (y) {
      ram[kTremCount + x]++;
      CY(kTaken + 5);
    } else {
      CY(kTaken);
    }
    CY(13);
    CalcVoiceVolume(s, x, ram[kNoteVol + x]);
  }
  CY(6);
  if (ram[kPanFade + x]) {
    CY(kTaken + 17);
    bool done = --ram[kPanFade + x] == 0;
    FadeStep(s, x, 0x80, done);
  } else {
    CY(8);
    if (!(ram[kChBit] & ram[kVolChanged])) {
      CY(5);
      return;
    }
    CY(kTaken);
  }
  ram[0x10] = ram[kPan + x], ram[0x11] = ram[kPan + 1 + x];
  CY(17);
  SetVoiceVolume(s, x);
}

// HandleVoice: between music ticks, the fades of channel X scaled by the tempo accumulator.
static void HandleVoice(S *s, uint8 x) {
  uint8 *ram = s->ram;
  ram[0x13] &= 0x7f;
  CY(10);
  if (!ram[kTremDepth + x]) {
    CY(kTaken);
  } else if (CY(11), ram[kTremDelay + x] != ram[kTremCount + x]) {
    CY(kTaken);
  } else {  // call L_122D
    ram[0x13] |= 0x80;
    uint8 a = (uint8)(((ram[kTempoAccum] * ram[kTremRate + x]) >> 8) + ram[kTremPhase + x]);
    CY(8 + 30);
    TremoloVolume(s, x, a);
  }
  ram[0x10] = ram[kPan + x], ram[0x11] = ram[kPan + 1 + x];
  CY(17 + 6);
  if (ram[kPanFade + x]) {
    CY(kTaken + 20);
    AddScaledDelta(s, Word(ram, (uint16)(kPanDelta + x)));
    CY(8);
    SetVoiceVolume(s, x);
  } else if (CY(5), ram[0x13] & 0x80) {
    CY(kTaken + 8);
    SetVoiceVolume(s, x);
  } else {
    CY(4);
  }
  ram[0x13] &= 0x7f;
  CY(4);
  LoadNote(s, x);
  CY(6);
  if (!ram[kSlide + x]) {
    CY(kTaken);
  } else if (CY(6), ram[kSlideDelay + x]) {
    CY(kTaken);
  } else {
    ram[0x13] |= 0x80;
    CY(20 + 4);
    AddScaledDelta(s, Word(ram, (uint16)(kSlideDelta + x)));
  }
  CY(6);
  if (ram[kVibDepth + x]) {
    CY(kTaken + 11);
    if (ram[kVibDelay + x] == ram[kVibCount + x]) {
      uint8 a = (uint8)(((ram[kTempoAccum] * ram[kVibRate + x]) >> 8) + ram[kVibPhase + x]);
      CY(26 + 3);
      Vibrato(s, x, a);
      return;
    }
    CY(kTaken);
  }
  CY(5);
  if (ram[0x13] & 0x80) {
    CY(kTaken + 3);
    SetPitch(s, x);
  } else {
    CY(5);
  }
}

// --- Music: song ---

// L_0BA5: noise clock 0, echo writes as they were, the voices without SFX keyed off.
static void SongStopKeyOff(S *s) {
  uint8 *ram = s->ram;
  ram[kNck] &= 0x20;
  CY(11 + 8);
  ModifyNoise(s, 0);
  CY(5 + 3);
  KeyOffVoices(s, (uint8)~ram[kSfxChannels]);
}

// PlaySong: song A starts. y: the Y register ($4F = it: the SFX echo channels).
static void PlaySong(S *s, uint8 a, uint8 y) {
  uint8 *ram = s->ram;
  ram[kSfxEcho] = y;
  ram[0x06] = a;
  for (int i = 7; i >= 0; i--)
    ram[kAmmFlags + i] = 0;
  ram[kWaitTime] = 2;
  ram[kSongStartDelay] = 2;
  uint8 yi = (uint8)(a << 1);
  uint16 sp = Word(ram, s->ad->op_song_ptrs);
  uint8 lo = ram[(uint16)(sp + yi)], hi = ram[(uint16)(sp + 1 + yi)];
  ram[kPhrasePtr] = lo, ram[kPhrasePtr + 1] = hi;
  CY(16 + 94 + 44);
  // The custom instruments follow the phrase list.
  for (int guard = 0;; guard++) {
    if (guard > 0x8000)
      AmkCtx_Unsupported(s->c, "endless phrase list");
    uint16 w = CallReadPhraseWord(s);
    SetWord(ram, 0x16, w);
    CY(9);
    if (!(w >> 8))
      break;
    CY(kTaken);
  }
  CY(5);
  if (ram[0x16])
    CallReadPhraseWord(s);
  else
    CY(kTaken);
  ram[kCustomInstrPtr] = ram[kPhrasePtr], ram[kCustomInstrPtr + 1] = ram[kPhrasePtr + 1];
  ram[kPhrasePtr + 1] = hi, ram[kPhrasePtr] = lo;
  CY(26 + 2);
  for (uint8 x = 0x0e;; x -= 2) {
    ram[kPan + 1 + x] = 0x0a;
    ram[kVolume + 1 + x] = 0xff;
    ram[kTuning + x] = 0;
    ram[kPanFade + x] = 0;
    ram[kVolFade + x] = 0;
    ram[kVibDepth + x] = 0;
    ram[kTremDepth + x] = 0;
    ram[kRepeat + x] = 0;
    ram[kInstr + x] = 0;
    ram[kLegato + x] = 0;
    ram[kHTune + x] = 0;
    ram[kArpLen + x] = 0;
    ram[kArpPtr + x] = 0;
    ram[kArpPtr + 1 + x] = 0;
    ram[kArpLeft + x] = 0;
    ram[kArpIndex + x] = 0;
    ram[kArpCount + x] = 0;
    ram[kArpDelta + x] = 0;
    ram[kArpSpecial + x] = 0;
    ram[kVolMult + x] = 0;
    CY(120 + 8);
    ClearRemoteCodeAddresses(s, x);
    ram[kSubTune + x] = 0;
    ram[kPitchMult + x] = 0;
    CY(16 + 2 + (x ? kTaken : 0));
    if (x == 0)
      break;
  }
  ram[kMusicPMod] = ram[kMusicEcho] = ram[kMusicNoise] = ram[kSecondVTable] = 0;
  ram[kMasterVolFade] = ram[kEchoFade] = ram[kTempoFade] = ram[kTranspose] = 0;
  ram[kPauseMusic] = ram[kProtectSfx6] = ram[kProtectSfx7] = 0;
  ram[kYoshiChannels] = ram[kMuted] = 0;
  ram[kMasterVol + 1] = 0xc0;
  ram[kTempo + 1] = 0x36;
  for (int i = 0; i < 0x20; i++)
    ram[0x300 + i] = 0;
  CY(65 + 2 + 382 + 8);
  EffectModifier(s);
  CY(4);
  SongStopKeyOff(s);
}

// L_0BE7 on: the song's next tick (phrases, channels, global fades, key on).
static void MusicTick(S *s) {
  uint8 *ram = s->ram;
  uint8 x;
  CY(3 + 2);
  if (ram[kSongStartDelay]) {
    CY(kTaken + 5);
    if (--ram[kSongStartDelay]) {
      CY(kTaken + 5);
      return;
    }
    goto next_phrase;
  }
  CY(3 + 2);
  if (!ram[0x06]) {
    CY(5);
    return;
  }
  CY(kTaken);
  goto channels;
next_phrase:  // L_0C01
  for (int guard = 0;; guard++) {
    if (guard > 1024)
      AmkCtx_Unsupported(s->c, "endless phrase loop");
    uint16 w = CallReadPhraseWord(s);
    SetWord(ram, 0x16, w);
    CY(5 + 2 + 2);
    if (w >> 8) {
      CY(kTaken);
      break;
    }
    uint8 a = (uint8)w;
    CY(3 + 2);
    if (!a) {  // the song's end (L_0BA3)
      CY(kTaken + 4);
      ram[0x06] = 0;
      SongStopKeyOff(s);
      return;
    }
    CY(4 + 2);
    if (--ram[kPhraseLoop] == 0) {
      SetWord(ram, kPhrasePtr, (uint16)(Word(ram, kPhrasePtr) + 2));
      CY(kTaken + 6 + 6 + 4);
      continue;
    }
    CY(2);
    if (ram[kPhraseLoop] & 0x80) {
      ram[kPhraseLoop] = a;
      CY(4);
    } else {
      CY(kTaken);
    }
    SetWord(ram, kPhrasePtr, CallReadPhraseWord(s));
    CY(5 + 4);
  }
  {
    uint16 p = Word(ram, 0x16);
    for (int y = 15; y >= 0; y--)
      ram[kVPtr + y] = ram[(uint16)(p + y)];
    CY(2 + 16 * 16 + 15 * kTaken);
  }
  ram[kChBit] = 0x80;
  CY(2 + 5);
  for (x = 0x0e;; x -= 2) {
    CY(4 + 2);
    if (ram[kVPtr + 1 + x]) {
      ram[kDurLeft + x] = 1;
      CY(2 + 5 + 4 + 2);
      if (!ram[kInstr + x]) {
        CY(8);
        SetInstrument(s, x, 0);
      } else {
        CY(kTaken);
      }
    } else {
      CY(kTaken);
    }
    ram[kChBit] >>= 1;
    CY(10 + (x ? kTaken : 0));
    if (x == 0)
      break;
  }
channels:  // L_0C46
  x = 0;
  ram[kKeyOnShadow] = 0;
  ram[kChBit] = 1;
  CY(11);
  for (;;) {
    ram[kCurCh] = x;
    CY(4 + 4 + 2);
    if (ram[(uint8)(kVPtr + 1 + x)]) {
      CY(kTaken + 5 + 2);
      if (--ram[kDurLeft + x] != 0) {
        CY(3 + 8);
        x = NoteReadahead(s, x);
      } else {
        CY(kTaken);
        uint8 note;
        int r;
        x = ReadVcmds(s, x, &note, &r);
        if (r == kVcmdEnd)
          return;
        if (r == kVcmdNextPhrase)
          goto next_phrase;
        uint8 chk = (ram[kChBit] & ram[kSfxChannels]) | (ram[kChBit] & ram[kMuted]);
        ram[0x10] = chk;
        CY(37);
        if (note < 0xc6) {
          ram[kPrevNote + x] = note;
          CY(6);
        } else {
          CY(kTaken);
        }
        CY(3 + 2);
        if (!chk) {
          bool play = true;
          CY(2 + 2);
          if (note >= 0xc6) {
            CY(kTaken);
          } else if (CY(5 + 2), !ram[kArpCount + x]) {
            CY(kTaken);
          } else {  // the arpeggio plays it
            ram[kArpLeft + x] = 1;
            ram[kArpIndex + x] = 0xff;
            play = false;
            CY(24 + 4 + 2 + 2);
            if (ram[kArpType] == 2) {  // a glissando plays one note
              uint8 a = (uint8)(ram[kArpCount + x] - 1);
              ram[kArpCount + x] = a;
              CY(15);
              if (a == 0) {
                ram[kArpDelta] = 0;
                play = true;
                CY(5 + 4);
              } else {
                CY(kTaken + 4);
              }
            } else {
              CY(kTaken + 4);
            }
          }
          if (play) {
            CY(2 + 8);
            x = NoteVCMD(s, x, note);
          }
        } else {
          CY(kTaken);
        }
        // L_0CB3
        uint8 a = ram[kNoteLen + x];
        ram[kDurLeft + x] = a;
        a = (uint8)((a * ram[kNoteDurPct + x]) >> 8);
        CY(30 + 2);
        ram[kNoteLeft + x] = a ? a : 1;
        CY((a ? 0 : 0) + 6 + 4);
      }
    } else {
      CY(3);
    }
    CY(8);
    x = HandleArpeggio(s, x);
    x += 2;
    bool c = ram[kChBit] & 0x80;
    ram[kChBit] <<= 1;
    CY(2 + 2 + 4 + 2);
    if (c) {
      CY(kTaken);
      break;
    }
    CY(3);
  }
  // L_0CD2: global fades
  CY(3 + 2);
  if (ram[kTempoFade]) {
    CY(5);
    if (--ram[kTempoFade] == 0) {
      ram[kTempo] = 0, ram[kTempo + 1] = ram[kTempoTarget];
      CY(5 + 4);
    } else {
      SetWord(ram, kTempo, (uint16)(Word(ram, kTempoDelta) + Word(ram, kTempo)));
      CY(kTaken + 10);
    }
    CY(5);
  } else {
    CY(kTaken);
  }
  CY(3 + 2);
  if (ram[kEchoFade]) {
    CY(5);
    if (--ram[kEchoFade] == 0) {  // (ends on the volume it had, not the target)
      ram[kEchoVolL] = 0;
      ram[kEchoVolR] = 0;
      CY(17);
    } else {
      SetWord(ram, kEchoVolL, (uint16)(Word(ram, kEchoDeltaL) + Word(ram, kEchoVolL)));
      SetWord(ram, kEchoVolR, (uint16)(Word(ram, kEchoDeltaR) + Word(ram, kEchoVolR)));
      CY(kTaken + 25);
    }
    CY(5 + 8);
    SetEchoVolume(s);
  } else {
    CY(kTaken);
  }
  CY(3 + 2);
  if (ram[kMasterVolFade]) {
    CY(5);
    if (--ram[kMasterVolFade] == 0) {
      ram[kMasterVol] = 0, ram[kMasterVol + 1] = ram[kMasterVolTarget];
      CY(5 + 4);
    } else {
      SetWord(ram, kMasterVol, (uint16)(Word(ram, kMasterVolDelta) + Word(ram, kMasterVol)));
      CY(kTaken + 10);
    }
    ram[kVolChanged] = 0xff;
    CY(5 + 5);
  } else {
    CY(kTaken);
  }
  ram[kChBit] = 0x80;
  CY(7);
  for (x = 0x0e;; x -= 2) {
    CY(4 + 2);
    if (ram[kVPtr + 1 + x]) {
      CY(8);
      MusicVoiceFades(s, x);
    } else {
      CY(kTaken);
    }
    ram[kChBit] >>= 1;
    CY(10 + (x ? kTaken : 0));
    if (x == 0)
      break;
  }
  ram[kVolChanged] = 0;
  ram[0x12] = (uint8)~ram[kSfxChannels] & ram[kKeyOnShadow];
  uint8 a = ram[kLegato2];
  ram[kLegato2] = a | ram[0x12];
  CY(46);
  KeyOnVoices(s, (uint8)~(a & ram[kLegato]) & ram[0x12]);
}

// ProcessAPU2Input ($1DFB): songs, fade out; then the music tick. y: the Y register.
static void ProcessAPU2Input(S *s, uint8 y) {
  uint8 *ram = s->ram;
  CY(4 + 2 + 2);
  if (ram[kAmmFlags] & 2) {  // sync: count the ticks for the 65816
    SetWord(ram, kOutPorts, (uint16)(Word(ram, kOutPorts) + 1));
    CY(2 + 6 + 2);
  } else {
    CY(kTaken);
  }
  uint8 a = ram[kInput + 2];
  CY(3 + 2);
  if (a & 0x80) {  // FadeOut
    ram[kMasterVolFade] = 0xf0;
    ram[kMasterVolTarget] = 0;
    uint8 v = ram[kMasterVol + 1];
    CY(kTaken + 17);
    SetWord(ram, kMasterVolDelta, CallDivide16(s, (uint8)-v, v == 0, 0xf0));
    CY(5 + 4);
  } else if (CY(2), a) {
    CY(3);
    PlaySong(s, a, y);
    return;
  } else {
    CY(kTaken);
  }
  MusicTick(s);
}

// --- The main loop ---

static void Amk108_Tick(AmkCtx *c, uint8 y) {
  const Amk108Addrs *ad = &kAddrs108[c->ver->flags];
  S st = { c, c->ram, ad, ad->v108, 0, 0 };
  S *s = &st;
  uint8 *ram = c->ram;
  uint16 m = (uint16)(y * 0x38);
  s->y = m >> 8;
  uint16 sum = (uint16)((m & 0xff) + ram[kSfxTickAccum]);
  ram[kSfxTickAccum] = (uint8)sum;
  CY(5 + 26);  // "mov y,$fd; beq" .. "bcc"
  if (sum >> 8) {  // an SFX tick
    ram[kSfxTicks]++;
    CY(4 + 8);
    ProcessSFX(s);
    CY(8);
    int carry = ProcessAPU1Input(s);
    CY(8);
    ProcessAPU0Input(s, carry);
    CY(8);
    ProcessAPU3Input(s);
    CY(2 + 8);
    ReadInputRegister(s, 0);
    CY(2 + 8);
    ReadInputRegister(s, 1);
    CY(2 + 8);
    ReadInputRegister(s, 3);
    CY(4 + 2);
    if (ram[kProtectSfx6]) {
      ram[kInput] = 0;
      CY(5);
    } else {
      CY(kTaken);
    }
    CY(4 + 2);
    if (ram[kProtectSfx7]) {
      ram[kInput + 3] = 0;
      CY(5);
    } else {
      CY(kTaken);
    }
  } else {
    CY(kTaken);
  }
  m = (uint16)(ram[kTempo + 1] * y);
  sum = (uint16)((m & 0xff) + ram[kTempoAccum]);
  ram[kTempoAccum] = (uint8)sum;
  CY(25 + 2);
  // 1.0.5: a music tick when the accumulator carries; 1.0.8 also when tempo * ticks >= 256.
  bool music;
  if (s->v108) {
    if (sum >> 8) {
      music = true;
      CY(kTaken);
    } else {
      music = (m >> 8) != 0;
      CY(2 + 2 + (music ? 0 : kTaken));
    }
  } else {
    music = (sum >> 8) != 0;
    CY(music ? 0 : kTaken);
  }
  if (music) {
    CY(4 + 2);
    if (!ram[kPauseMusic]) {
      CY(8);
      ProcessAPU2Input(s, (uint8)(m >> 8));
    } else {
      CY(kTaken);
    }
    CY(2 + 8);
    ReadInputRegister(s, 2);
    for (int i = 0; i < 4; i++)
      AmkPortOut(c, i, ram[kOutPorts + i]);
    CY(32);
    return;
  }
  CY(3 + 2);
  if (!ram[0x06]) {
    CY(kTaken);
    return;
  }
  ram[kChBit] = 0x80;
  CY(7);
  for (uint8 x = 0x0e;; x -= 2) {
    CY(4 + 2);
    if (ram[kVPtr + 1 + x]) {
      CY(8);
      HandleVoice(s, x);
    } else {
      CY(kTaken);
    }
    ram[kChBit] >>= 1;
    CY(10 + (x ? kTaken : 0));
    if (x == 0)
      break;
  }
  CY(4);
}

// Recognised by tools/amk-driver/amk_versions.py (main loop, code end, hash, masks).
const AmkVersion kAmkVersions108[] = {
  { "AMK 1.0.5", 0x0434, 0x1826, 0xce56b82e,
    { 0x07b6, 0x07c1, 0x0848, 0x084c, 0x0851, 0x0855, 0x09e7, 0x09f2, 0x0a7f, 0x0a85, 0x10cb, 0x13a1,
      0x13d5, 0x174a, 0x175c, 0x176b, 0x1771, 0x1787, 0x178b, 0x17ab }, Amk108_Tick, kV105 },
  { "AMK 1.0.8", 0x0434, 0x1832, 0x7ea79ef8,
    { 0x07ba, 0x07c5, 0x084c, 0x0850, 0x0855, 0x0859, 0x09f3, 0x09fe, 0x0a8b, 0x0a91, 0x13c1, 0x13c5,
      0x13dd, 0x1756, 0x1768, 0x1777, 0x177d, 0x1793, 0x1797, 0x17b7 }, Amk108_Tick, kV108 },
  // 1.0.5 built with !PSwitchIsSFX (Quickie World 2).
  { "AMK 1.0.5 PSW", 0x0434, 0x18bd, 0xefb1fe1b,
    { 0x07b6, 0x07c1, 0x08df, 0x08e3, 0x08e8, 0x08ec, 0x0a7e, 0x0a89, 0x0b16, 0x0b1c, 0x1219, 0x145c,
      0x17e1, 0x17f3, 0x1802, 0x1808, 0x181e, 0x1822, 0x1842 }, Amk108_Tick, kV105PSwitchSfx },
  // An AddmusicK before 1.0.5 (1.0.1-1.0.4; ysq).
  { "AMK <1.0.5", 0x0434, 0x1814, 0x184ca138,
    { 0x07b6, 0x07c1, 0x0848, 0x084c, 0x0851, 0x0855, 0x09e7, 0x09f2, 0x0a7f, 0x0a85, 0x10cb, 0x10d1,
      0x1185, 0x138f, 0x13bf, 0x13c5, 0x1738, 0x174a, 0x1759, 0x175f, 0x1775, 0x1779, 0x1799 },
    Amk108_Tick, kVPre105 },
  { 0 },
};

#endif  // SMW_AMK
