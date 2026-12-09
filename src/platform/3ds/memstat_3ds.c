// Memory numbers (see platform_3ds.h): the heap (malloc: the game data, the converter, the
// caches) and the linear heap (textures, framebuffers, audio), for the DEBUG page and for
// tests: with memlog.txt in the data folder at start, each Mem_Log appends a line to it
// (tools/emu/scenarios/hackswap.sh reads it). With memcap.txt there too (a number: the
// console's application memory in MB, e.g. 64), the heap is cut at start to what that
// console's would be (Mem_SimulateConsole): Azahar gives a .3dsx far more memory than the
// Homebrew Launcher on a real Old 3DS.
#include <3ds.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "types.h"
#include "platform_3ds.h"

extern char *fake_heap_end;  // libctru: the end of the heap sbrk hands out
extern char __end__[];       // 3dsx.ld: the end of the program (code, data, BSS)

static FILE *g_memlog;
static bool g_memlog_checked;

// Free heap: free chunks inside the arena + what sbrk can still give.
uint32_t Mem_HeapFree(void) {
  struct mallinfo mi = mallinfo();
  char *brk = sbrk(0);
  uint32_t top = brk != (char *)-1 && fake_heap_end > brk ? (uint32_t)(fake_heap_end - brk) : 0;
  return (uint32_t)mi.fordblks + top;
}

// The largest block malloc gives now (binary search, 64 KB steps; tests only: it allocates).
static uint32_t LargestBlock(uint32_t limit) {
  uint32_t lo = 0, hi = limit / 65536 + 1;  // in 64 KB units: lo fits, hi doesn't
  while (hi - lo > 1) {
    uint32_t mid = (lo + hi) / 2;
    void *p = malloc((size_t)mid * 65536);
    if (p) {
      free(p);
      lo = mid;
    } else {
      hi = mid;
    }
  }
  return lo * 65536;
}

bool Mem_LogEnabled(void) {
  if (!g_memlog_checked) {
    g_memlog_checked = true;
    if (access("memlog.txt", F_OK) == 0)
      g_memlog = fopen("memlog.txt", "a");
  }
  return g_memlog != NULL;
}

void Mem_Log(const char *fmt, ...) {
  if (!Mem_LogEnabled())
    return;
  char where[96];
  va_list va;
  va_start(va, fmt);
  vsnprintf(where, sizeof(where), fmt, va);
  va_end(va);
  struct mallinfo mi = mallinfo();
  uint32_t free_kb = Mem_HeapFree() / 1024;
  fprintf(g_memlog, "%-44s heap %5u KB used, %5u KB free, largest %5u KB | linear %5u KB free | heap size %u KB, linear size %u KB\n",
          where, (unsigned)(mi.uordblks / 1024), (unsigned)free_kb,
          (unsigned)(LargestBlock(free_kb * 1024 + 65536) / 1024),
          (unsigned)(linearSpaceFree() / 1024), (unsigned)(envGetHeapSize() / 1024),
          (unsigned)(envGetLinearHeapSize() / 1024));
  fflush(g_memlog);
}

// libctru splits the application memory left after the program between the heap and the
// linear heap (main_3ds.c sets the linear heap's size; before that it took 32 MB of a
// 64 MB console). Here: the heap a console with `mb` MB would have, the rest held by one
// block made before anything else. The Homebrew Launcher's own use isn't counted.
void Mem_SimulateConsole(void) {
  FILE *f = fopen("memcap.txt", "r");
  unsigned mb = 0;
  if (!f)
    return;
  if (fscanf(f, "%u", &mb) != 1)
    mb = 0;
  fclose(f);
  uint32_t program = ((uint32_t)__end__ - 0x100000 + 0xFFF) & ~0xFFFu;
  int64_t heap = (int64_t)mb * 1024 * 1024 - program - envGetLinearHeapSize();
  int64_t cut = (int64_t)envGetHeapSize() - heap;
  static void *volatile held;  // (volatile: the compiler may not drop the malloc)
  if (mb && heap > 0 && cut > 0 && (held = malloc((size_t)cut)) != NULL)
    Mem_Log("simulated %u MB console: -%u KB", mb, (unsigned)(cut / 1024));
}
