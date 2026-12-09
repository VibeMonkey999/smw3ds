// A hack's patch at places in the game's code (SMW_UBERASM; smw_hack_sites.c).
#ifndef SMW_HACK_SITES_H_
#define SMW_HACK_SITES_H_

#include "types.h"

enum { kHackSiteMax = 64 };  // the run slots smw_uberasm.c keeps for them

#ifdef SMW_UBERASM
#include <stdbool.h>

// Registers into and out of a run: A, X, Y (8 or 16 bits as the place has them), carry, zero.
typedef struct HackRegs {
  uint16 a, x, y;
  bool c, z;
} HackRegs;

extern bool g_hack_sites;  // the hack has a patch at one of the places at least

// Data loaded (Uber_Init): which places the hack patched. True: one at least.
bool Hack_SitesInit(void);
const char *Hack_SiteName(int i);
// The C game reached the game's place site: where the hack's patch JMLs/JSLs into its code
// there, runs it (from site, r: the registers the game has there) until it is back in the
// game's code, and returns where (r: the registers there); 0: not patched (the C goes on its
// own way), or the code didn't come back (stopped and reported; the C goes on its own way).
uint32 Hack_Site(uint32 site, HackRegs *r);
#define HACK_SITE(site, ...) (g_hack_sites ? Hack_Site(site, __VA_ARGS__) : 0)  // (r: a compound literal)
// Sprite status 8: sprite k (number id) has a main the hack pointed at its code in the game's
// table at $0185CC: runs it (JSR'd, X = k, DB = $01) and returns true.
bool Hack_SpriteMain(uint8 k, uint8 id);
#endif

#endif  // SMW_HACK_SITES_H_
