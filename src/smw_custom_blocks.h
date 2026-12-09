// Custom blocks of ROM hacks (GPS, Block Tool Super Deluxe, Blocktool; SMW_UBERASM): see
// smw_custom_blocks.c.
#ifndef SMW_CUSTOM_BLOCKS_H_
#define SMW_CUSTOM_BLOCKS_H_

#include "types.h"

// Which of the game's Map16 lookups (Lunar Magic's JSL at each): the player's ($00F4DD),
// a sprite's ($019533), the cape's ($02961A), an extended sprite's ($02A6EB).
enum { kCblk_Player, kCblk_Sprite, kCblk_Cape, kCblk_ExtSprite };

#ifdef SMW_UBERASM
#include <stdbool.h>

extern bool g_cblk_on;           // the loaded hack has block code at a lookup
extern bool g_cblk_off;          // set before the data loads: custom blocks never run (A/B tests)
extern uint32 g_cblk_site;       // CBLK_SITE: the game's call that leads to the next lookup
extern const PointU16 *g_cblk_pt;  // CBLK_SITE_PT: the sprite's point there ($0A-$0D)
extern uint32 g_cblk_calls[3];     // CBLK_CALL: the calls of $019211, $0192C9, $01928E

// Uber_Init (data loaded): off, then Cblk_Init looks at the hack's Lunar Magic stubs.
void Cblk_Off(void);
bool Cblk_Init(void);
// The lookup (Lunar Magic's code, then the game's $00F545), with the hack's block code at
// the place the ROM runs it. hi: the tile's high byte (the low one in $1693); ptr: the
// tile's offset in the level data (g_ram); x: X there; layer: $0F (cape, extended sprite).
uint8 Cblk_Lookup(int kind, uint8 hi, uint16 ptr, uint8 x, uint8 layer);

// The game's JSR/JSL at site (its address) is the call that reaches the next lookup: the
// return addresses the ROM has on the stack there, which Lunar Magic's code reads.
#define CBLK_SITE(site) (g_cblk_site = (site))
#define CBLK_SITE_PT(site, pt) (g_cblk_site = (site), g_cblk_pt = (pt))
// A sprite's object collision: the JSR that called routine i ($019211, $0192C9, $01928E; 0:
// the ROM goes on into it), one level further up (horizontal levels: Lunar Magic reads it).
#define CBLK_CALL(i, site) (g_cblk_calls[i] = (site))
#define CBLK_LOOKUP(kind, hi, ptr, x, layer) \
  (g_cblk_on ? Cblk_Lookup(kind, hi, ptr, x, layer) : LmHook_ModifyMap16IDForSpecialBlocks(hi))
#else
#define CBLK_SITE(site) ((void)0)
#define CBLK_SITE_PT(site, pt) ((void)0)
#define CBLK_CALL(i, site) ((void)0)
#define CBLK_LOOKUP(kind, hi, ptr, x, layer) LmHook_ModifyMap16IDForSpecialBlocks(hi)
#endif

#endif  // SMW_CUSTOM_BLOCKS_H_
