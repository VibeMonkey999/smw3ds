// Frame watchdog (see platform_3ds.h).
//
// HOME, sleep and the power-off dialog only work while the main thread calls aptMainLoop()
// at the top of its loop. An endless loop inside one game frame (game code on a ROM hack's
// data, issue 20261205-133642: an lm.c loop that never ended with ARM's unsigned `char`)
// froze the whole console: the picture stayed, the music played on, HOME did nothing.
//
// A thread on the main core, with a higher priority than the game, looks every half
// second whether the main thread is still inside the same game frame. After kStuckPolls
// looks (about 5 s; no frame takes even 0.1 s) it takes over: the game thread gets the
// lowest priority, the sound stops, and the error screen (Die: bottom screen, START to
// exit) runs on this thread, with aptMainLoop, so HOME and closing the software work again.
// The frame is only counted while the game runs (Watchdog_FrameBegin/End around the game
// logic and its PPU capture), not in the menu, the ROM picker, HOME or sleep, and not while
// the GPU draws (a GPU that hangs can't be helped from here).
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>

#include "types.h"
#include "platform_3ds.h"

enum {
  kPollNs = 500 * 1000 * 1000,
  kStuckPolls = 10,
  kExitPolls = 8,  // ~4 s from Watchdog_Exiting to the forced end
};

static volatile u32 g_frame_seq;  // odd: inside a game frame (one 32-bit word: no torn reads)
static Handle g_main_thread;
static const uint8_t *g_wd_ram;
static Thread g_wd_thread;
static volatile bool g_exiting;

void Watchdog_FrameBegin(void) {
  g_frame_seq++;
}

void Watchdog_FrameEnd(void) {
  g_frame_seq++;
}

static void NORETURN Stuck(void) {
  // The game thread keeps looping, but only when nothing else wants the core.
  if (g_main_thread)
    svcSetThreadPriority(g_main_thread, 0x3F);
  Audio_SetPaused(true);
  char msg[200];
  const uint8_t *r = g_wd_ram;
  snprintf(msg, sizeof(msg),
           "The game is stuck in a loop\n"  // (after "Error: ", 40 columns)
           "(game mode %02X, level %02X).\n"
           "Please report it, with the ROM or\n"
           "hack and where it happened.",
           r ? r[0x100] : 0, r ? r[0x13BF] : 0);
  Die(msg);
}

void Watchdog_Exiting(void) {
  g_exiting = true;
}

static void WatchdogThread(void *arg) {
  (void)arg;
  u32 last = 0;
  int same = 0, exit_polls = 0;
  for (;;) {
    svcSleepThread(kPollNs);
    if (g_exiting) {
      // The main thread's exit path (saves written, sound and GPU stopped) hangs: end the
      // program from here. exit() still closes the services (APT gets its "closed"), so
      // the HOME Menu's "Closing program..." finishes.
      if (++exit_polls >= kExitPolls) {
        Mem_Log("exit: forced by the watchdog (the exit path hung)");
        exit(0);
      }
      continue;
    }
    u32 seq = g_frame_seq;
    same = (seq & 1) && seq == last ? same + 1 : 0;
    last = seq;
    if (same >= kStuckPolls)
      Stuck();
  }
}

void Watchdog_Start(const uint8_t *ram) {
  g_wd_ram = ram;
  if (R_FAILED(svcDuplicateHandle(&g_main_thread, CUR_THREAD_HANDLE)))
    g_main_thread = 0;
  s32 prio = 0x30;
  svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
  // The main core (-2: this thread's), so it preempts a game thread that never waits.
  g_wd_thread = threadCreate(WatchdogThread, NULL, 32 * 1024, prio > 0x18 ? prio - 2 : prio, -2, true);
}
