// Background file writes (see platform_3ds.h).
//
// Writing to the SD card can take tens of milliseconds (a save state is ~300 KB), which
// would cost frames if the main loop did it. A thread on the main core with a lower
// priority than the game does it instead: it only runs while the main thread waits (for
// vblank or the GPU), so it never delays a frame.
//
// Each file is written to "<name>.tmp" first and then renamed, so a power cut during a
// write leaves the old file intact.
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform_3ds.h"

enum { kMaxJobs = 8 };
typedef struct Job {
  char path[96];
  void *data;
  size_t size;
} Job;

static Job g_jobs[kMaxJobs];
static int g_num_jobs;
static bool g_writing, g_quit, g_started;
static LightLock g_lock;
static LightEvent g_wake, g_idle;
static Thread g_thread;
static int g_failures;

static bool WriteFile(const Job *job) {
  char tmp[sizeof(job->path) + 4];
  snprintf(tmp, sizeof(tmp), "%s.tmp", job->path);
  FILE *f = fopen(tmp, "wb");
  if (!f)
    return false;
  bool ok = fwrite(job->data, 1, job->size, f) == job->size;
  ok &= fclose(f) == 0;
  if (!ok) {
    remove(tmp);
    return false;
  }
  remove(job->path);  // the SD card's rename doesn't replace an existing file
  return rename(tmp, job->path) == 0;
}

static void WriterThread(void *arg) {
  (void)arg;
  for (;;) {
    LightEvent_Wait(&g_wake);
    for (;;) {
      LightLock_Lock(&g_lock);
      if (g_num_jobs == 0) {
        g_writing = false;
        LightEvent_Signal(&g_idle);
        bool quit = g_quit;
        LightLock_Unlock(&g_lock);
        if (quit)
          return;
        break;
      }
      Job job = g_jobs[0];
      memmove(&g_jobs[0], &g_jobs[1], (g_num_jobs - 1) * sizeof(Job));
      g_num_jobs--;
      g_writing = true;
      LightLock_Unlock(&g_lock);
      if (!WriteFile(&job))
        g_failures++;
      free(job.data);
    }
  }
}

void BgWrite_Init(void) {
  LightLock_Init(&g_lock);
  LightEvent_Init(&g_wake, RESET_ONESHOT);
  LightEvent_Init(&g_idle, RESET_STICKY);
  LightEvent_Signal(&g_idle);
  s32 prio = 0x30;
  svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
  // Lower priority than the game (higher number), same core (-2 = the process's default).
  g_thread = threadCreate(WriterThread, NULL, 32 * 1024, prio + 1 < 0x3F ? prio + 1 : 0x3F, -2, false);
  g_started = g_thread != NULL;
}

bool BgWrite_Submit(const char *path, void *data, size_t size) {
  if (!g_started) {  // no thread: write now
    Job job = { .data = data, .size = size };
    snprintf(job.path, sizeof(job.path), "%s", path);
    bool ok = WriteFile(&job);
    free(data);
    return ok;
  }
  LightLock_Lock(&g_lock);
  // A newer version of a file that's still waiting replaces it.
  for (int i = 0; i < g_num_jobs; i++) {
    if (strcmp(g_jobs[i].path, path) == 0) {
      free(g_jobs[i].data);
      g_jobs[i].data = data, g_jobs[i].size = size;
      LightLock_Unlock(&g_lock);
      return true;
    }
  }
  if (g_num_jobs == kMaxJobs) {
    LightLock_Unlock(&g_lock);
    free(data);
    return false;
  }
  Job *job = &g_jobs[g_num_jobs++];
  snprintf(job->path, sizeof(job->path), "%s", path);
  job->data = data, job->size = size;
  LightEvent_Clear(&g_idle);
  LightLock_Unlock(&g_lock);
  LightEvent_Signal(&g_wake);
  return true;
}

bool BgWrite_Busy(void) {
  LightLock_Lock(&g_lock);
  bool busy = g_num_jobs > 0 || g_writing;
  LightLock_Unlock(&g_lock);
  return busy;
}

void BgWrite_WaitIdle(void) {
  if (g_started)
    LightEvent_Wait(&g_idle);
}

int BgWrite_Failures(void) {
  return g_failures;
}

void BgWrite_Shutdown(void) {
  if (!g_started)
    return;
  LightLock_Lock(&g_lock);
  g_quit = true;
  LightLock_Unlock(&g_lock);
  LightEvent_Signal(&g_wake);
  // The files still queued are written first (save states, the battery save); bounded, so
  // a stuck SD card can't keep the program from closing (the thread is left to the end of
  // the process then).
  if (R_SUCCEEDED(threadJoin(g_thread, 10000000000ull)))
    threadFree(g_thread);
  g_started = false;
}
