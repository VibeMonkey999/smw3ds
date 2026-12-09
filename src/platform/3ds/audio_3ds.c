// 3DS audio output through ndsp.
//
// Works like upstream's SDL audio callback: audio is generated on demand. A thread wakes
// whenever ndsp finishes a buffer, asks the game for one more block of samples
// (RtlRenderAudio, which runs the sound driver + DSP emulation) and queues it. Music
// tempo therefore follows the audio clock, not the video frame rate.
#include <3ds.h>
#include <stdio.h>
#include <string.h>

#include "types.h"
#include "common_rtl.h"
#include "platform_3ds.h"
#include "smw_spc_player.h"
#include "smw_amk.h"
#include "snes/apu.h"

enum {
  kAudioFreq = 32000,
  kSamplesPerBuf = 534,  // one SNES frame of audio at 32 kHz (same block size as upstream)
  // Buffers of one block each (16.7 ms): one playing, the others queued ahead. 4 (up to
  // ~67 ms ahead), AddmusicK hacks too: a deeper queue (6, ~100 ms) for them was proposed
  // for the Old 3DS crackling (v1.0.28; Q19) but not measured on hardware, and it makes
  // sound effects up to 33 ms later, so the default stays until a hardware test decides
  // (coordinator, 2026-12-05). Audio_SetBufferSetting tries others (a SOUND page row in
  // test builds until 1.1.0; not in the menu now).
  kAudioBufCount = 4,
  kAudioBufCountAmk = 4,
  kAudioBufMax = 8,
  kAudioChannel = 0,
};

static RecursiveLock g_apu_lock;  // SDL mutexes are recursive, so match that
static LightLock g_apu_queue_lock;  // see RTL_APU_QUEUE_LOCK in src/common_rtl.c
static LightEvent g_audio_event;
static ndspWaveBuf g_wavebufs[kAudioBufMax];
static volatile int g_buf_setting;  // queue depth (a test, not in the menu): 0 = automatic (above), else blocks
static int16 *g_audio_mem;
static Thread g_audio_thread;
static volatile bool g_audio_running;
// Ticks spent generating audio, a running total. One writer at a time (the audio thread,
// or the main thread when there's no audio output), no lock: the reader
// (Audio_TakeBusyTicks) used to take the APU lock, which RtlRenderAudio holds for a whole
// block, so once a second the game waited for the audio thread to finish one (up to
// 11.5 ms on an Old 3DS with audio's 50 % share of core 1: a missed frame every ~1.5 s,
// with the DEBUG page shown or not; 2026-11-20).
static volatile uint64_t g_audio_busy_ticks;
static bool g_ndsp_ok;
static int g_audio_core = -1;
// Where the audio thread runs (kAudioCore_*): AUTO by default (core 1 on an Old 3DS, core 2
// on a New 3DS); smw.ini's [Sound] AudioCore and the DEBUG page's C1 row change it (a test:
// issue 20261205-115307, AddmusicK hacks crackle on an Old 3DS at core 1's 50 % share).
static int g_core_choice = kAudioCore_Auto;
static bool g_is_new3ds;
static s32 g_main_prio = 0x30;  // the main thread's priority (the audio thread's is one above)
// When ndsp last asked for more (the callback, low 32 bits of the tick counter), and the
// longest time from that to the audio thread running (since the last look): how long the
// thread waited for its core. On core 1 that's the time slicing of audio's share; on the
// main core it should be near 0 (the thread outranks the game).
static volatile uint32_t g_signal_tick;
static volatile uint32_t g_audio_max_wake;
// For the DEBUG page: the longest block since the last look (ticks), underruns since the
// start (a block queued while nothing else was queued or playing: the output had run dry,
// heard as a crackle or gap), and the fewest blocks queued ahead when one was added.
static volatile uint32_t g_audio_max_ticks;
static volatile uint32_t g_audio_underruns;
static volatile int g_audio_min_ahead = kAudioBufMax;
static bool g_audio_started;

// Old 3DS: the audio thread runs on core 1, which the HOME Menu uses too. The core-1
// share asked for with APT_SetAppCpuTimeLimit stays the game's while it is suspended,
// even with the thread idle, and the HOME Menu crawls. So while
// suspended the game asks for the minimum, and for its share again when it's back
// (both accepted on an Old 3DS: 5 while in HOME, 80 after).
// 50 while playing (was 80): starting an idle GPU asks the GSP service, which shares core 1
// with the audio thread, and the smaller the audio's share, the shorter that wait (a
// hardware test with the DEBUG page's C1: widescreen 3D title, the start ~0.8 ms
// at 80, 0.4 at 50, dips to 58 instead of 57, the overworld map smoother; 40 didn't crackle
// either, 50 for a margin). Audio needs ~40-45 % of core 1.
enum { kCore1Limit = 50, kCore1LimitSuspended = 5 };
static bool g_core1_grant;
static int g_core1_limit = kCore1Limit;  // the share while playing (DEBUG page: C1, a test)
static aptHookCookie g_apt_cookie;

static void AudioAptHook(APT_HookType hook, void *param) {
  (void)param;
  if (hook == APTHOOK_ONSUSPEND)
    APT_SetAppCpuTimeLimit(kCore1LimitSuspended);
  else if (hook == APTHOOK_ONRESTORE)
    APT_SetAppCpuTimeLimit(g_core1_limit);
}

// Test (DEBUG page, C1): starting an idle GPU asks the GSP service, which runs on core 1
// next to the audio thread, and costs the game ~0.8-1.3 ms per frame on an Old 3DS.
// Does a smaller share for audio shorten that?
int Audio_GetCore1Limit(void) {
  return g_core1_grant ? g_core1_limit : 0;
}

bool Audio_SetCore1Limit(int percent) {
  if (!g_core1_grant || R_FAILED(APT_SetAppCpuTimeLimit(percent)))
    return false;
  g_core1_limit = percent;
  return true;
}

// AddmusicK hacks (src/smw_amk.c) run the SPC700 next to the DSP: Azahar, Old 3DS, the
// DEBUG page's AUDIO at 50 %: 11.7-12.4 ms per 16.7 ms frame against the C sound
// player's 7.0, 59.8 fps and no missed frames. They keep the 50 % share too (the user,
// 2026-12-04: 80 % was only a margin, and costs the GPU start time measured above); if
// such a hack crackles on an Old 3DS, the DEBUG page's C1 tries other shares (Q19).

void Audio_InitLock(void) {
  RecursiveLock_Init(&g_apu_lock);
  LightLock_Init(&g_apu_queue_lock);
}

// The game thread's longest wait for a lock the audio thread held (ticks, since the last
// look; the DEBUG page's LOCK WAIT): whether the game ever waits for the sound (it
// shouldn't, but at a song change).
static volatile uint32_t g_game_lock_wait;

static void GameLockWaited(uint64_t t0) {
  uint32_t dt = (uint32_t)(svcGetSystemTick() - t0);
  if (dt > g_game_lock_wait)
    g_game_lock_wait = dt;
}

uint32_t Audio_TakeGameLockWait(void) {
  uint32_t w = g_game_lock_wait;
  g_game_lock_wait = 0;
  return w;
}

void RtlApuQueueLock(void) {
  if (LightLock_TryLock(&g_apu_queue_lock) == 0)
    return;
  uint64_t t0 = svcGetSystemTick();
  LightLock_Lock(&g_apu_queue_lock);
  if (!threadGetCurrent())  // the main (game) thread
    GameLockWaited(t0);
}

void RtlApuQueueUnlock(void) {
  LightLock_Unlock(&g_apu_queue_lock);
}

void RtlApuLock(void) {
  if (RecursiveLock_TryLock(&g_apu_lock) == 0)
    return;
  uint64_t t0 = svcGetSystemTick();
  RecursiveLock_Lock(&g_apu_lock);
  if (!threadGetCurrent())
    GameLockWaited(t0);
}

void RtlApuUnlock(void) {
  RecursiveLock_Unlock(&g_apu_lock);
}

// Menu open: silence, and the sound driver doesn't run (the music continues where it
// stopped when the game resumes).
static volatile bool g_audio_paused;

void Audio_SetPaused(bool paused) {
  g_audio_paused = paused;
}

int Audio_GetBufferCount(void) {
  int n = g_buf_setting;
#ifdef SMW_AMK
  if (!n)
    n = g_amk_active ? kAudioBufCountAmk : kAudioBufCount;
#endif
  return n ? n : kAudioBufCount;
}

int Audio_GetBufferSetting(void) {
  return g_buf_setting;
}

void Audio_SetBufferSetting(int blocks) {
  g_buf_setting = blocks < 0 || blocks > kAudioBufMax ? 0 : blocks;
}

static void ChooseApuCode(void);  // (APU CODE, below)

static void FillAndQueue(ndspWaveBuf *wb) {
  uint64_t t0 = svcGetSystemTick();
  ChooseApuCode();
  if (g_audio_paused)
    memset(wb->data_pcm16, 0, kSamplesPerBuf * 2 * sizeof(int16));
  else
    RtlRenderAudio((int16 *)wb->data_pcm16, kSamplesPerBuf, 2);
  if (g_apu_prof.on)
    g_apu_prof.blocks++;
  uint64_t dt = svcGetSystemTick() - t0;
  g_audio_busy_ticks += dt;
  if (dt > g_audio_max_ticks)
    g_audio_max_ticks = (uint32_t)dt;
  DSP_FlushDataCache(wb->data_pcm16, kSamplesPerBuf * 2 * sizeof(int16));
  int ahead = 0;  // blocks still queued or playing
  for (int i = 0; i < kAudioBufMax; i++) {
    ndspWaveBuf *o = &g_wavebufs[i];
    ahead += o != wb && (o->status == NDSP_WBUF_QUEUED || o->status == NDSP_WBUF_PLAYING);
  }
  if (g_audio_started) {
    if (ahead == 0)
      g_audio_underruns++;
    if (ahead < g_audio_min_ahead)
      g_audio_min_ahead = ahead;
  }
  ndspChnWaveBufAdd(kAudioChannel, wb);
}

static void AudioThread(void *arg) {
  (void)arg;
  while (g_audio_running) {
    int count = Audio_GetBufferCount();
    for (int i = 0; i < count; i++) {
      ndspWaveBuf *wb = &g_wavebufs[i];
      if (wb->status == NDSP_WBUF_FREE || wb->status == NDSP_WBUF_DONE)
        FillAndQueue(wb);
    }
    g_audio_started = true;  // (the first fill finds nothing queued)
    uint32_t t_wait = (uint32_t)svcGetSystemTick();
    LightEvent_Wait(&g_audio_event);
    // From the signal (or from the wait, if the signal came while the thread was busy).
    // (The signal's tick first, so a signal between the two reads isn't later than "now";
    // and a "now" before "from" counts as 0: Azahar's cores keep their own tick counts, and
    // core 1's can be behind the callback's core, which showed as ~16 s through the 32-bit
    // wrap.)
    uint32_t sig = g_signal_tick;
    __dmb();
    uint32_t now = (uint32_t)svcGetSystemTick();
    uint32_t from = (int32_t)(sig - t_wait) > 0 ? sig : t_wait;
    uint32_t wake = (int32_t)(now - from) > 0 ? now - from : 0;
    if (wake > g_audio_max_wake)
      g_audio_max_wake = wake;
  }
}

static void NdspCallback(void *data) {
  (void)data;
  g_signal_tick = (uint32_t)svcGetSystemTick();
  LightEvent_Signal(&g_audio_event);
}

// The cores to try for a choice, in order; the last one is negative (-1: libctru's "all
// cores", the old fallback; -2: the program's default core, the main core).
static const int *CoresFor(int choice) {
  static const int kAutoNew[] = { 2, 1, -1 }, kAutoOld[] = { 1, -1 };
  static const int kCore1[] = { 1, -1 }, kCore2[] = { 2, -1 }, kMain[] = { 0, -2 };
  switch (choice) {
  case kAudioCore_1: return kCore1;
  case kAudioCore_2: return kCore2;
  case kAudioCore_Main: return kMain;
  }
  return g_is_new3ds ? kAutoNew : kAutoOld;
}

// On the main core (MAIN) the audio thread has a higher priority than the game thread, so
// a block is generated as soon as ndsp asks for one: the game waits, not the sound (it
// has ~12 ms per frame to spare on an Old 3DS). The frame watchdog's thread is higher still.
// (IDLE, the main core one priority below the game thread, was tried and removed: on an
// Old 3DS the game's waits left too little time and the queue ran empty; issue
// 20261205-115307.)
static bool StartAudioThread(void) {
  const int *cores = CoresFor(g_core_choice);
  g_audio_running = true;
  for (int i = 0;; i++) {
    // Slightly higher priority than the main thread so audio never starves when it
    // shares a core with it.
    g_audio_thread = threadCreate(AudioThread, NULL, 32 * 1024, g_main_prio - 1, cores[i], false);
    if (g_audio_thread) {
      g_audio_core = cores[i] < 0 ? 0 : cores[i];
      return true;
    }
    if (cores[i] < 0)
      break;
  }
  g_audio_running = false;
  return false;
}

// The thread finishes the block it's on (it holds the APU lock only inside
// RtlRenderAudio, so the lock is free afterwards); the queued blocks play on meanwhile.
// Only on the main thread, which mustn't hold the APU lock here.
static void StopAudioThread(void) {
  if (!g_audio_thread)
    return;
  g_audio_running = false;
  LightEvent_Signal(&g_audio_event);
  // Bounded: the thread may be slow on core 1 after HOME (5 % of it), but never this slow;
  // if it is, it's left to the end of the process rather than the program never closing.
  if (R_SUCCEEDED(threadJoin(g_audio_thread, 2000000000ull)))
    threadFree(g_audio_thread);
  g_audio_thread = NULL;
}

int Audio_GetCoreChoice(void) {
  return g_core_choice;
}

bool Audio_SetCoreChoice(int choice) {
  if (choice < kAudioCore_Auto || choice > kAudioCore_Main)
    return false;
  if (!g_ndsp_ok) {  // before Audio_Init (smw.ini), or no sound: only noted
    g_core_choice = choice;
    return true;
  }
  if (choice == g_core_choice && g_audio_thread)
    return true;
  int old = g_core_choice;
  StopAudioThread();
  g_core_choice = choice;
  if (StartAudioThread())
    return true;
  g_core_choice = old;  // refused (e.g. core 1 without a share): back to where it was
  StartAudioThread();
  return false;
}

bool Audio_Init(void) {
  if (R_FAILED(ndspInit())) {
    printf("Audio: ndsp unavailable. Dump the DSP firmware\n"
           "(sdmc:/3ds/dspfirm.cdc) with DSP1 for sound.\n");
    return false;
  }
  g_ndsp_ok = true;

  ndspSetOutputMode(NDSP_OUTPUT_STEREO);
  ndspChnReset(kAudioChannel);
  ndspChnSetInterp(kAudioChannel, NDSP_INTERP_LINEAR);
  ndspChnSetRate(kAudioChannel, kAudioFreq);
  ndspChnSetFormat(kAudioChannel, NDSP_FORMAT_STEREO_PCM16);
  float mix[12] = { 1.0f, 1.0f };
  ndspChnSetMix(kAudioChannel, mix);

  size_t buf_bytes = kSamplesPerBuf * 2 * sizeof(int16);
  g_audio_mem = (int16 *)linearAlloc(buf_bytes * kAudioBufMax);
  if (!g_audio_mem) {
    ndspExit();
    g_ndsp_ok = false;
    return false;
  }
  memset(g_audio_mem, 0, buf_bytes * kAudioBufMax);
  memset(g_wavebufs, 0, sizeof(g_wavebufs));
  for (int i = 0; i < kAudioBufMax; i++) {
    g_wavebufs[i].data_pcm16 = g_audio_mem + i * kSamplesPerBuf * 2;
    g_wavebufs[i].nsamples = kSamplesPerBuf;
  }

  LightEvent_Init(&g_audio_event, RESET_ONESHOT);
  ndspSetCallback(NdspCallback, NULL);

  // Run audio generation (sound driver + DSP emulation, ~40% of a 268 MHz core) on a
  // different CPU core from the game and the PPU:
  //  - New 3DS: core 2, which applications may use freely.
  //  - Old 3DS: core 1, the "system core". Applications only get it after asking for a
  //    share of its time with APT_SetAppCpuTimeLimit.
  // If neither works, fall back to the main core, as before. That's AUTO; smw.ini's
  // [Sound] AudioCore and the DEBUG page can ask for core 1, core 2 or the main core.
  // (The share of core 1 is asked for whichever core audio starts on, so the DEBUG page
  // can switch to core 1 and back at any time, and so MAIN changes only where audio runs.)
  svcGetThreadPriority(&g_main_prio, CUR_THREAD_HANDLE);
  g_is_new3ds = false;
  APT_CheckNew3DS(&g_is_new3ds);
  if (!g_is_new3ds && R_SUCCEEDED(APT_SetAppCpuTimeLimit(kCore1Limit))) {
    g_core1_grant = true;
    aptHook(&g_apt_cookie, AudioAptHook, NULL);
  }
  if (!StartAudioThread() && g_core_choice != kAudioCore_Auto) {
    g_core_choice = kAudioCore_Auto;  // (smw.ini asked for a core this console can't give)
    StartAudioThread();
  }
  if (!g_audio_thread) {
    Audio_Shutdown();
    return false;
  }
  return true;
}

void Audio_Shutdown(void) {
  if (g_core1_grant) {
    aptUnhook(&g_apt_cookie);
    g_core1_grant = false;
  }
  StopAudioThread();
  if (g_ndsp_ok) {
    ndspSetCallback(NULL, NULL);
    ndspChnWaveBufClear(kAudioChannel);
    ndspExit();
    g_ndsp_ok = false;
  }
  if (g_audio_mem) {
    linearFree(g_audio_mem);
    g_audio_mem = NULL;
  }
}

void Audio_PumpWithoutOutput(void) {
  static int16 scratch[kSamplesPerBuf * 2];
  uint64_t t0 = svcGetSystemTick();
  ChooseApuCode();
  RtlRenderAudio(scratch, kSamplesPerBuf, 2);
  g_audio_busy_ticks += svcGetSystemTick() - t0;
}

int Audio_GetCore(void) {
  return g_audio_thread ? g_audio_core : -1;  // (0: the main core)
}

// Music and sound effects are mixed by the game's sound driver; it applies these per DSP
// voice (DSP_VOICE_GAIN in smw_spc_player.c). Squared like the master volume.
void Audio_SetMix(int music_percent, int sfx_percent) {
  g_spc_music_gain = music_percent * music_percent * 256 / 10000;
  g_spc_sfx_gain = sfx_percent * sfx_percent * 256 / 10000;
}

void Audio_SetVolume(int percent) {
  // Squared, so the steps sound about even (loudness isn't linear in amplitude).
  float v = percent / 100.0f;
  if (g_ndsp_ok)
    ndspSetMasterVol(v * v);
}

void Audio_TakeBlockStats(uint32_t *max_ticks, int *min_ahead, uint32_t *underruns, uint32_t *max_wake) {
  *max_ticks = g_audio_max_ticks;
  g_audio_max_ticks = 0;
  *max_wake = g_audio_max_wake;
  g_audio_max_wake = 0;
  int m = g_audio_min_ahead;
  *min_ahead = m == kAudioBufMax ? -1 : m;  // -1: no block queued since the last look
  g_audio_min_ahead = kAudioBufMax;
  *underruns = g_audio_underruns;
}

// Where a block's time goes, for the DEBUG page (APU_PROFILE_HOOK, src/snes/apu.h): one in
// 13 SPC700 stretches (the instructions between two DSP steps) and one in 13 DSP steps are
// timed, on the thread that runs them; a timing longer than kApuProfMaxTicks (~150 us; a
// stretch is ~5-20) was preempted and is left out. So the split is work, not waiting, on
// any core (on core 1 a block's wall time includes its time share's waits). Costs ~160
// tick reads per block (svcGetSystemTick), only while the stats are shown. AddmusicK's
// engine in C (smw_amk_driver.c) times every tick (~8 per block) instead: C on the page.
ApuProf g_apu_prof;
static uint32_t g_prof_overhead;  // ticks an empty timing measures (subtracted)

uint32_t ApuProf_Ticks(void) {
  return (uint32_t)svcGetSystemTick();
}

void Audio_SetProfiling(bool on) {
  if (on == g_apu_prof.on)
    return;
  if (on) {
    uint32_t best = ~0u;
    for (int i = 0; i < 16; i++) {
      uint32_t t0 = ApuProf_Ticks() | 1, d = ApuProf_Ticks() - t0;
      if (d < best)
        best = d;
    }
    g_prof_overhead = best;
    g_apu_prof.spc_countdown = g_apu_prof.dsp_countdown = kApuProfEvery;
  }
  g_apu_prof.on = on;
}

// Ticks per 534-sample block since the last call (0: none): the timed stretches' average
// times every stretch (one in kApuProfEvery was timed, taken of them), per block made. (The
// SPC700 runs a stretch per DSP step when it plays, only a few when AddmusicK's engine
// runs in C.)
static uint32_t PerBlock(uint32_t ticks, uint32_t n, uint32_t taken, uint32_t blocks) {
  if (!n || !blocks || ticks <= n * g_prof_overhead)
    return 0;
  return (uint32_t)((uint64_t)(ticks - n * g_prof_overhead) * taken * kApuProfEvery / n / blocks);
}

void Audio_TakeApuSplit(uint32_t *spc_ticks, uint32_t *dsp_ticks, uint32_t *drv_ticks,
                        uint32_t *cpu65_ticks) {
  static ApuProf last;  // the totals at the last call
  ApuProf now = g_apu_prof;
  uint32_t blocks = now.blocks - last.blocks;
  *spc_ticks = PerBlock(now.spc_ticks - last.spc_ticks, now.spc_n - last.spc_n,
                        now.spc_taken - last.spc_taken, blocks);
  *dsp_ticks = PerBlock(now.dsp_ticks - last.dsp_ticks, now.dsp_n - last.dsp_n,
                        now.dsp_taken - last.dsp_taken, blocks);
  *drv_ticks = blocks ? (now.drv_ticks - last.drv_ticks) / blocks : 0;
  *cpu65_ticks = now.cpu65_ticks - last.cpu65_ticks;
  last = now;
}

// APU CODE (APU_CODE_VARIANTS): which compiled copy of the SPC700 + DSP code makes the
// blocks (0: -O3; 1: -O2; 2: -Os; apu_code_3ds.h). Any block, any time: the copies share
// their state. AUTO (the default): -Os while an AddmusicK hack's sound runs (Old 3DS
// hardware: SPC + DSP ~23 % less work per block than -O3, whose code overflows the 16 KB
// instruction cache; the same samples; issue 20261205-115307), -O3 for the game's own
// sound (the C sound player + DSP, as before). smw.ini's [Sound] ApuCode picks one copy
// instead (a test). Chosen at the start of every block, so it
// follows a hack being loaded or left.
volatile int g_apu_code;
static volatile int g_apu_code_setting = kApuCode_Auto;

static int ApuCodeFor(int setting) {
  if (setting != kApuCode_Auto)
    return setting;
#ifdef SMW_AMK
  if (g_amk_active)
    return kApuCode_Os;
#endif
  return kApuCode_O3;
}

static void ChooseApuCode(void) {
  g_apu_code = ApuCodeFor(g_apu_code_setting);
}

void apuO2_spc_runApuBlock(Spc *spc);
void apuOs_spc_runApuBlock(Spc *spc);
void apuO2_dsp_cycle(Dsp *dsp);
void apuOs_dsp_cycle(Dsp *dsp);

void ApuCode_RunBlock(Spc *spc) {
  if (g_apu_code == 1)
    apuO2_spc_runApuBlock(spc);
  else
    apuOs_spc_runApuBlock(spc);
}

void ApuCode_DspCycle(Dsp *dsp) {
  if (g_apu_code == 1)
    apuO2_dsp_cycle(dsp);
  else
    apuOs_dsp_cycle(dsp);
}

int Audio_GetApuCode(void) {
  return ApuCodeFor(g_apu_code_setting);
}

int Audio_GetApuCodeSetting(void) {
  return g_apu_code_setting;
}

void Audio_SetApuCode(int setting) {
  g_apu_code_setting = setting >= 0 && setting < kApuCode_Count ? setting : kApuCode_Auto;
}

uint64_t Audio_TakeBusyTicks(void) {
  // (64 bits are two loads: read until two reads agree, in case the writer was between.)
  static uint64_t taken;
  uint64_t total, again;
  do {
    total = g_audio_busy_ticks;
    again = g_audio_busy_ticks;
  } while (total != again);
  uint64_t t = total - taken;
  taken = total;
  return t;
}
