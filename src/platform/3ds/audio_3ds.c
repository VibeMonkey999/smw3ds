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

enum {
  kAudioFreq = 32000,
  kSamplesPerBuf = 534,  // one SNES frame of audio at 32 kHz (same block size as upstream)
  kAudioBufCount = 4,    // ~67 ms of buffering; tune down once timing on hardware is known
  kAudioChannel = 0,
};

static RecursiveLock g_apu_lock;  // SDL mutexes are recursive, so match that
static LightLock g_apu_queue_lock;  // see RTL_APU_QUEUE_LOCK in src/common_rtl.c
static LightEvent g_audio_event;
static ndspWaveBuf g_wavebufs[kAudioBufCount];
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

void Audio_InitLock(void) {
  RecursiveLock_Init(&g_apu_lock);
  LightLock_Init(&g_apu_queue_lock);
}

void RtlApuQueueLock(void) {
  LightLock_Lock(&g_apu_queue_lock);
}

void RtlApuQueueUnlock(void) {
  LightLock_Unlock(&g_apu_queue_lock);
}

void RtlApuLock(void) {
  RecursiveLock_Lock(&g_apu_lock);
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

static void FillAndQueue(ndspWaveBuf *wb) {
  uint64_t t0 = svcGetSystemTick();
  if (g_audio_paused)
    memset(wb->data_pcm16, 0, kSamplesPerBuf * 2 * sizeof(int16));
  else
    RtlRenderAudio((int16 *)wb->data_pcm16, kSamplesPerBuf, 2);
  g_audio_busy_ticks += svcGetSystemTick() - t0;
  DSP_FlushDataCache(wb->data_pcm16, kSamplesPerBuf * 2 * sizeof(int16));
  ndspChnWaveBufAdd(kAudioChannel, wb);
}

static void AudioThread(void *arg) {
  (void)arg;
  while (g_audio_running) {
    for (int i = 0; i < kAudioBufCount; i++) {
      ndspWaveBuf *wb = &g_wavebufs[i];
      if (wb->status == NDSP_WBUF_FREE || wb->status == NDSP_WBUF_DONE)
        FillAndQueue(wb);
    }
    LightEvent_Wait(&g_audio_event);
  }
}

static void NdspCallback(void *data) {
  (void)data;
  LightEvent_Signal(&g_audio_event);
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
  g_audio_mem = (int16 *)linearAlloc(buf_bytes * kAudioBufCount);
  if (!g_audio_mem) {
    ndspExit();
    g_ndsp_ok = false;
    return false;
  }
  memset(g_audio_mem, 0, buf_bytes * kAudioBufCount);
  memset(g_wavebufs, 0, sizeof(g_wavebufs));
  for (int i = 0; i < kAudioBufCount; i++) {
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
  // If neither works, fall back to the main core, as before.
  s32 prio = 0x30;
  svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
  bool is_new3ds = false;
  APT_CheckNew3DS(&is_new3ds);
  if (!is_new3ds && R_SUCCEEDED(APT_SetAppCpuTimeLimit(kCore1Limit))) {
    g_core1_grant = true;
    aptHook(&g_apt_cookie, AudioAptHook, NULL);
  }
  static const int kCoresNew[] = { 2, 1, -1 }, kCoresOld[] = { 1, -1 };
  const int *cores = is_new3ds ? kCoresNew : kCoresOld;
  g_audio_running = true;
  for (int i = 0; !g_audio_thread; i++) {
    // Slightly higher priority than the main thread so audio never starves when it
    // shares a core with it.
    g_audio_thread = threadCreate(AudioThread, NULL, 32 * 1024, prio - 1, cores[i], false);
    g_audio_core = cores[i];
    if (cores[i] == -1)
      break;
  }
  if (!g_audio_thread) {
    g_audio_running = false;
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
  if (g_audio_thread) {
    g_audio_running = false;
    LightEvent_Signal(&g_audio_event);
    threadJoin(g_audio_thread, U64_MAX);
    threadFree(g_audio_thread);
    g_audio_thread = NULL;
  }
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
  RtlRenderAudio(scratch, kSamplesPerBuf, 2);
  g_audio_busy_ticks += svcGetSystemTick() - t0;
}

int Audio_GetCore(void) {
  return g_audio_thread ? g_audio_core : -1;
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
