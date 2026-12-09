// Save states: state<N>.sav in the save folder (saves/ in the data folder; saves_3ds.c:
// per ROM).
//
// A state is upstream's snapshot format (what RtlSaveLoad writes: key log, base snapshot,
// SNES state) plus a trailer of ours at the end, which upstream's loader never reads:
//  - it marks the file as a 3DS state and records the SNES state size of the build that
//    wrote it. Upstream's loader asserts on anything unexpected, so a file from another
//    build is checked first and refused with a message instead of crashing.
// Saving makes the snapshot in memory (fast) and leaves the SD write to the background
// writer, so the game doesn't stutter. Loading reads the file directly (the picture jumps
// anyway).
//
// Loading keeps the current battery save (SRAM): a state holds the SRAM from when it was
// made, and restoring that would bring back old save files the next time the game saves.
// SMW only reads SRAM on the file-select screen, so nothing else depends on it.
//
// Before each load (and each reset), the current game is kept in memory, so an accidental
// load or reset can be undone from the menu.
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "types.h"
#include "common_rtl.h"
#include "util.h"
#include "settings_3ds.h"

enum { kTrailerFormat = 1 };
typedef struct StateTrailer {
  char magic[8];      // "SMW3DSST"
  uint32 format;      // kTrailerFormat
  uint32 snes_size;   // RtlSnesStateSize() of the build that saved it
  char version[16];   // port version, for information
} StateTrailer;
static const char kMagic[8] = { 'S', 'M', 'W', '3', 'D', 'S', 'S', 'T' };

static size_t g_snes_size;
static uint8 *g_undo;
static size_t g_undo_size;
static bool g_undo_is_reset;  // what the undo copy undoes: a reset, or a load
// The game before its first frame, for a reset. (Upstream's RtlReset needs the ROM: it
// resets the emulated 65816, which reads the reset vector from the cartridge; without a
// ROM that asserts.) Loading this is a reset through the same path as a state load.
static uint8 *g_power_on;
static size_t g_power_on_size;

static uint8 *MakeState(size_t *size);

void States_Init(void) {
  g_snes_size = RtlSnesStateSize();
  g_power_on = MakeState(&g_power_on_size);  // (called before the first frame)
}

static void SlotPath(int slot, char *out, size_t n) {
  snprintf(out, n, "%s/state%d.sav", Saves_Dir(), slot);
}

// The current game as a state file image (malloc'd).
static uint8 *MakeState(size_t *size) {
  char *buf = NULL;
  size_t len = 0;
  FILE *f = open_memstream(&buf, &len);
  if (!f)
    return NULL;
  RtlSaveSnapshotToStream(f);
  StateTrailer t = { .format = kTrailerFormat, .snes_size = (uint32)g_snes_size };
  memcpy(t.magic, kMagic, sizeof(kMagic));
  snprintf(t.version, sizeof(t.version), "%s", g_smw3ds_version);
  fwrite(&t, sizeof(t), 1, f);
  if (fclose(f) != 0) {
    free(buf);
    return NULL;
  }
  *size = len;
  return (uint8 *)buf;
}

bool States_Save(int slot, char *msg, size_t n) {
  size_t size;
  uint8 *data = MakeState(&size);
  char path[160];
  SlotPath(slot, path, sizeof(path));
  if (!data || !BgWrite_Submit(path, data, size)) {
    snprintf(msg, n, "COULDN'T SAVE SLOT %d", slot);
    return false;
  }
  snprintf(msg, n, "SAVED STATE %d", slot);
  return true;
}

// Checks a state file image. Returns NULL if it's fine, else why not.
static const char *CheckState(const uint8 *data, size_t size) {
  if (size < 64 + sizeof(StateTrailer))
    return "NOT A SAVE STATE";
  StateTrailer t;
  memcpy(&t, data + size - sizeof(t), sizeof(t));
  if (memcmp(t.magic, kMagic, sizeof(kMagic)) != 0)
    return "NOT A SAVE STATE";
  if (t.format != kTrailerFormat || t.snes_size != g_snes_size)
    return "MADE BY ANOTHER VERSION";
  uint32 hdr[16];
  memcpy(hdr, data, sizeof(hdr));
  // Version 2 header, not saved during a replay, sizes add up, base snapshot of a kind
  // upstream's saver accepts later.
  uint64 total = 64ull + hdr[2] + hdr[5] + hdr[6] + sizeof(t);
  if (hdr[0] != 2 || hdr[7] || hdr[8] || hdr[6] != g_snes_size || total != size ||
      !(hdr[5] == 0 || hdr[5] == (uint32)g_sram_size || hdr[5] == g_snes_size))
    return "DAMAGED";
  return NULL;
}

static void LoadImage(const uint8 *data, size_t size) {
  uint8 *sram = malloc(g_sram_size);
  if (sram)
    memcpy(sram, g_sram, g_sram_size);
  FILE *f = fmemopen((void *)data, size - sizeof(StateTrailer), "rb");
  if (f) {
    RtlLoadSnapshotFromStream(f);
    fclose(f);
  }
  if (sram) {
    memcpy(g_sram, sram, g_sram_size);
    free(sram);
  }
}

bool States_Load(int slot, char *msg, size_t n) {
  char path[160];
  SlotPath(slot, path, sizeof(path));
  BgWrite_WaitIdle();  // a save to this slot may still be on its way to the SD card
  size_t size;
  uint8 *data = ReadWholeFile(path, &size);
  if (!data) {
    snprintf(msg, n, "STATE %d IS EMPTY", slot);
    return false;
  }
  const char *err = CheckState(data, size);
  if (err) {
    snprintf(msg, n, "STATE %d: %s", slot, err);
    free(data);
    return false;
  }
  free(g_undo);
  g_undo = MakeState(&g_undo_size);
  g_undo_is_reset = false;
  LoadImage(data, size);
  free(data);
  snprintf(msg, n, "LOADED STATE %d", slot);
  return true;
}

bool States_Reset(char *msg, size_t n) {
  if (!g_power_on) {
    snprintf(msg, n, "CAN'T RESET: OUT OF MEMORY");
    return false;
  }
  free(g_undo);
  g_undo = MakeState(&g_undo_size);
  g_undo_is_reset = true;
  // Like the SNES's reset button: the power-on state with the battery save (SRAM) kept.
  LoadImage(g_power_on, g_power_on_size);
  snprintf(msg, n, "GAME RESET");
  return true;
}

bool States_Restart(bool keep_undo, char *msg, size_t n) {
  if (!g_power_on) {
    snprintf(msg, n, "ROM CHANGED. CAN'T RESTART: OUT OF MEMORY");
    return false;
  }
  if (keep_undo) {
    free(g_undo);
    g_undo = MakeState(&g_undo_size);
    g_undo_is_reset = true;
  } else {
    free(g_undo);
    g_undo = NULL;
  }
  LoadImage(g_power_on, g_power_on_size);
  snprintf(msg, n, keep_undo ? "SAME GAME DATA. GAME RESTARTED" : "ROM CHANGED. GAME RESTARTED");
  return true;
}

bool States_CanUndoLoad(void) {
  return g_undo != NULL;
}

bool States_UndoIsReset(void) {
  return g_undo_is_reset;
}

bool States_UndoLoad(char *msg, size_t n) {
  if (!g_undo) {
    snprintf(msg, n, "NOTHING TO UNDO");
    return false;
  }
  LoadImage(g_undo, g_undo_size);
  free(g_undo);
  g_undo = NULL;
  snprintf(msg, n, g_undo_is_reset ? "BACK TO BEFORE THE RESET" : "BACK TO BEFORE THE LOAD");
  return true;
}

void States_Describe(int slot, char *out, size_t n) {
  char path[192];
  snprintf(path, sizeof(path), "%s/%s/state%d.sav", SMW3DS_DATA_DIR, Saves_Dir(), slot);
  u64 mtime = 0;
  if (R_FAILED(archive_getmtime(path, &mtime))) {
    snprintf(out, n, "EMPTY");
    return;
  }
  time_t t = (time_t)mtime;
  struct tm *tm = gmtime(&t);  // the 3DS clock is local time
  // 2000-01-01 00:00 is a timestamp of 0 (the emulator doesn't report file times).
  if (tm && mtime > 946684800)
    strftime(out, n, "%Y-%m-%d %H:%M", tm);
  else
    snprintf(out, n, "SAVED");
}
