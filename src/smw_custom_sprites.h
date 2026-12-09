// Sprite Tool / PIXI custom sprites (SMW_UBERASM): see smw_custom_sprites.c.
#ifndef SMW_CUSTOM_SPRITES_H_
#define SMW_CUSTOM_SPRITES_H_

#include "types.h"

#ifdef SMW_UBERASM
#include <stdbool.h>

extern bool g_csp_on;  // the loaded hack has Sprite Tool / PIXI custom sprites: their code runs

// Uber_Init: the hack's ROM has the tool's hooks? (Then g_csp_on once its code can run.)
bool CSpr_Init(void);
// LoadOneSprite, a level entry: the hack's loader code from $02A866; with the custom bit
// (byte 0 & 8) also the game's code after it (custom shooters and generators load there).
// 0: done (nothing more to load), 1 or 9: a normal sprite, load it with that status; -1: the
// C game's way (no custom bit, or not run).
int CSpr_LoadSpecial(const uint8 *p, uint8 k, uint16 x);
// LoadOneSprite, a normal sprite in slot j (position, status, number set): the hack's
// loader hook (extra bits, custom number, extra bytes), the silver coin test and the sprite
// tables as the hack's loader does them. False: not done (the C game's way).
bool CSpr_LoadEntry(const uint8 *p, uint8 j, uint8 k, uint16 x, uint8 status, bool vertical, bool keep_pos);
// ProcessNormalSprites: sprite k is a custom one (or an emptied one with the extra bits
// left): its status handler ran, the hack's code from $018127. False: the C game's.
bool CSpr_HandleSprite(uint8 k);
// The end of the sprite table clear ($07F722, at $07F785): the hack's code there.
void CSpr_ClearTables(uint8 k);
// InitializeLevelRAM at $00A686: the hack's code there (PIXI: the cluster sprite tables cleared).
void CSpr_LevelInit(void);
// The generator, shooter i, cluster sprite i, extended sprite k: a custom one ran (true;
// an unknown cluster/extended number: nothing ran, also true).
bool CSpr_Generator(void);
bool CSpr_Shooter(uint8 i);
bool CSpr_Cluster(uint8 i, uint8 id);
bool CSpr_Extended(uint8 k, uint8 id);
#endif

#endif  // SMW_CUSTOM_SPRITES_H_
