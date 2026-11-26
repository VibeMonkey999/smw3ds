// Cheats (docs/CHEATS.md): the platform-independent part. The menu that
// calls these lives in the platform layer (3DS: src/platform/3ds/cheats_3ds.c).
//
// Call these between frames only. Every RAM change is recorded in the key log
// (RtlRecordRamPatch), so replays reproduce it. Only built with SMW_CHEATS.
#pragma once
#include "types.h"

// Labels for the value lists, including invalid values. *kind: 0 normal, 1 invalid
// (glitchy, may not look like the SNES), 2 blocked (would crash).
enum { kCheatValue_Normal, kCheatValue_Invalid, kCheatValue_Blocked };
const char *Cheat_PowerUpLabel(uint8 v, int *kind);
const char *Cheat_ItemBoxLabel(uint8 v, int *kind);      // short (12 characters)
const char *Cheat_ItemBoxFullLabel(uint8 v, int *kind);  // full (26), for the list
const char *Cheat_YoshiLabel(uint8 v, int *kind);

void Cheat_SetPowerUp(uint8 v);   // now and carried to the next level
void Cheat_SetItemBox(uint8 v);   // now and carried to the next level (and the locked value)
// Item-box lock: the box stays at v in levels; dropping the item (SELECT, getting hurt)
// leaves it in the box, and power-ups don't swap it out.
void Cheat_LockItemBox(bool on, uint8 v);
bool Cheat_ItemBoxLocked(void);
void Cheat_GiveYoshi(uint8 color);  // from the next level on (0 = take him away)
void Cheat_SetLives(int lives);   // 1..99
void Cheat_SetTime(int t);        // 0..999 (the level timer)
uint8 Cheat_Flags(void);          // kSmwCheat_* (smw_rtl.h)
void Cheat_SetFlags(uint8 flags);

// World. Only on the overworld (Cheat_OnOverworld), which is then loaded again so it
// shows the change. Saved by the game's next save, like normal progress.
bool Cheat_OnOverworld(void);
void Cheat_UnlockAllLevels(void);   // every level beaten, every path open, 96 exits
void Cheat_AllSwitchPalaces(void);

// Level select ("go to"): the levels on the loaded overworld's tiles (translevel
// numbers, ascending), their names as the game shows them, and moving the player onto a
// level's tile (the map reloads; the player then enters it as usual). `maps` (may be
// NULL) gets each level's map, kCheatMap_*.
enum {
  kCheatMap_Main, kCheatMap_YoshisIsland, kCheatMap_VanillaDome, kCheatMap_ForestOfIllusion,
  kCheatMap_ValleyOfBowser, kCheatMap_SpecialWorld, kCheatMap_StarWorld, kCheatMap_Count,
};
int Cheat_ListLevels(uint8 *levels, uint8 *maps, int max);
void Cheat_LevelName(uint8 level, char *out, size_t size);
bool Cheat_GoToLevel(uint8 level);

// Save the game (the current save file) anywhere on the overworld, as a save tile does.
// Only while the player stands still on the map.
bool Cheat_CanSaveGame(void);
void Cheat_SaveGame(void);
