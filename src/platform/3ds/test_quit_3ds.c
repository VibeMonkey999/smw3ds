// TEST_QUIT builds only (tools/emu/scenarios/homeclose.sh): closing the program from the
// HOME Menu, which the emulator can't do (no HOME Menu), simulated. L+R+X+Y held: from
// then on aptMainLoop() and aptShouldClose() say "close" (linked with --wrap), as after
// HOME > close; and like that, the GPU is no longer the program's (GSPGPU_ReleaseRight,
// what libctru does when the HOME Menu takes over) and, on an Old 3DS, core 1's share is
// the suspended one (audio_3ds.c's hook). Azahar still runs the GPU then; on the console
// it's the HOME Menu's, and a frame or a wait for a vblank never returns (issue
// 20261207-210339): so here C3D_FrameBegin and gspWaitForEvent after the close wait
// forever too (also wrapped), with a line in memlog.txt saying so. The emulator logs
// "Process ... exiting" when the program ends.
#ifdef SMW3DS_TEST_QUIT
#include <3ds.h>
#include <citro3d.h>
#include <stdio.h>

#include "types.h"
#include "platform_3ds.h"

bool __real_aptMainLoop(void);
bool __real_aptShouldClose(void);

static bool g_closing;

static bool Check(void) {
  const u32 keys = KEY_L | KEY_R | KEY_X | KEY_Y;
  if (!g_closing && (hidKeysHeld() & keys) == keys) {
    g_closing = true;
    svcOutputDebugString("test quit: closing", 18);
    printf("TEST_QUIT: closing as from the HOME Menu\n");
    APT_SetAppCpuTimeLimit(5);
    GSPGPU_ReleaseRight();
  }
  return g_closing;
}

bool __wrap_aptMainLoop(void) {
  return Check() ? false : __real_aptMainLoop();
}

bool __wrap_aptShouldClose(void) {
  return Check() || __real_aptShouldClose();
}

static void NORETURN WaitForever(const char *what, void *from) {
  Mem_Log("TEST_QUIT: %s after the close (from %p): waits forever (the console's GPU is gone)", what, from);
  for (;;)
    svcSleepThread(1000000000);
}

bool __real_C3D_FrameBegin(u8 flags);
void __real_gspWaitForEvent(GSPGPU_Event id, bool next_event);

bool __wrap_C3D_FrameBegin(u8 flags) {
  if (g_closing)
    WaitForever("C3D_FrameBegin", __builtin_return_address(0));
  return __real_C3D_FrameBegin(flags);
}

void __wrap_gspWaitForEvent(GSPGPU_Event id, bool next_event) {
  if (g_closing)
    WaitForever("gspWaitForEvent", __builtin_return_address(0));
  __real_gspWaitForEvent(id, next_event);
}
#endif
