// A hack's patch at places in the game's code (SMW_UBERASM; the development notes 2026-12-07
// "Custom Powerups").
//
// Patches like TheLX5/MarioE's Custom Powerups put a JML or JSL into their own code (banks
// $0E-$7D) at many places of the game's player, item and extended sprite code: the player's
// attacks, poses, walking frames, spin jump, cape flight, controls, the power-up items, the
// projectiles. The C game reaches each such place where the ROM's code would; kHackSites
// lists the places, and where the hack's ROM has a JML/JSL into its code there, the C runs
// the hack's code from that place on the emulated 65816 (smw_uberasm.c, Uber_Exec) with the
// registers the game has there, until it is back in the game's code, and goes on where it
// came back with the registers it left (each C place: Hack_Site). Nothing here knows a hack
// or a patch: a place runs because the hack's ROM has a JML/JSL into its own code there.
#include "smw_hack_sites.h"

#ifdef SMW_UBERASM
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "smw_uberasm.h"

bool g_hack_sites;

typedef struct HackSite {
  uint32 site;
  uint16 len;       // the game's bytes from the site the run goes through (the JML/JSL and the
                    // leftover bytes after it; a routine: all of it) before it is back in the game
  uint8 rts_end;    // an RTS (1; 2: RTL) of the routine the site is in ends the run
  bool routine;     // a JML/JSL into the hack at any instruction of site..site+len, not only at the site:
                    // the C runs the routine there (site..len) as a whole
  uint32 back[4];   // where the game's code goes on after it (others are reported once)
  const char *name;
  uint8 m16, x16;   // 16-bit A / X and Y there
  uint8 db;         // the data bank there
  uint8 call;       // 2: the site is a routine's start, run as JSR'd (ends with its RTS)
} HackSite;

// 8-bit registers, data bank $00 unless said. The C place of each: Hack_Site(site) in the
// game's code where the ROM's instructions at site are.
static const HackSite kHackSites[] = {
  // PollJoypadInputs' end: LDA $0DA8,x : STA $18 : RTS (X = the controller). Custom Powerups:
  // its input masks ($15-$18 bits taken away for a frame).
  { 0x86C1, 6, 1, false, { 0x86C6 }, "input poll end" },
  // PlayerState00: LDA $148F : ORA $187A : BNE $CD79 (no climbing while carrying or on Yoshi);
  // on $CD56 the climbing test goes on, $CD79: no climbing.
  { 0xCD4E, 4, 0, false, { 0xCD56, 0xCD79 }, "climbing test" },
  // SetPlayerPose, a spin: LDY $19 : CPY #$02 : BNE $CF48 : JSR $D044 (A = $76, X = the pose
  // index): $CF45 the cape swing's hitbox, $CF48 none.
  { 0xCF3F, 4, 0, false, { 0xCF45, 0xCF48 }, "spin's cape hitbox" },
  // SetPlayerPose, the walking frames: LDY $19 : LDA $DC78,y (X = the speed), A = their count.
  { 0xCFEE, 5, 0, false, { 0xCFF3 }, "walking frame count" },
  // CheckPowerUpSpecificPlayerAttacks ($00D062-$00D0AD, JSR'd): cape spin, fireballs; Custom
  // Powerups' per power-up code (attacks, abilities).
  { 0xD062, 0xD0AE - 0xD062, 1, true, { 0xD066, 0xD080, 0xD0AD }, "power-up attacks" },
  // A pipe exit's end (PlayerStateXX_EnterPipe_00D26A, also shot out of a pipe): STZ $13F9 :
  // STZ $1419, then JMP $D158 at $00D270. jump: one frame of invulnerability ($1497) after it.
  { 0xD26A, 6, 0, false, { 0xD270 }, "pipe exit end" },
  // HandlePlayerPhysics, a spin jump: INC A : STA $140D : LDA #$04 : STA $1DFC (A = 0, X = the
  // jump speed index), then $D64E.
  { 0xD645, 9, 0, false, { 0xD64E }, "spin jump" },
  // HandlePlayerPhysics: LDA #$50 : STA $149F (the wait before cape flight), then $D67B.
  { 0xD676, 5, 0, false, { 0xD67B }, "cape flight wait" },
  // HandlePlayerPhysics on the ground, the run button: LDY #$00 : BIT $15 (X = the speed
  // index), then $00D717 (BVC). jump: facing right kept in some of its levels.
  { 0xD713, 4, 0, false, { 0xD717 }, "run button test" },
  // HandlePlayerPhysics_InAir ($00D7E4-$00D94E, JSR'd): cape take-off, flight, floating.
  { 0xD7E4, 0xD94F - 0xD7E4, 1, true, { 0xD94E }, "in the air (cape)" },
  // Leaving water, a spin jump: INC A : STA $140D : LDA #$04 : STA $1DFC (A = 0), then $EA92.
  { 0xEA89, 9, 0, false, { 0xEA92 }, "spin jump out of water" },
  // Sprites (bank $01: DB = $01, X = the sprite's slot).
  // A throw block breaks: PHB : LDA #$02 : PHA : PLB : TYA : JSL $028663 (Y = the pieces'
  // kind), then the RTS at $019A03. Custom Powerups: its frozen sprites shatter.
  { 0x199F8, 4, 0, false, { 0x19A03 }, "throw block breaks", .db = 1 },
  // The stunned throw block's draw ($01A1D4: its blink, then JSR $9F0D at $01A1E8; RTS at
  // $01A1EB). Custom Powerups: its frozen sprites (sprite $53 with $1686 = $22).
  { 0x1A1D4, 4, 0, false, { 0x1A1E8, 0x1A1EB }, "stunned throw block", .db = 1 },
  // Mario touches a sprite: LDA $167A,x : BPL $A83B : SEC : RTS ($01A837: contact as the
  // sprite's own, $01A83B: the game's contact code, $01A7F5: CLC : RTS, none).
  { 0x1A832, 4, 0, false, { 0x1A837, 0x1A83B, 0x1A7F5 }, "player-sprite contact", .db = 1 },
  // The P-balloon taken: LDA #$FF : STA $1891, then $01C309 (its sound).
  { 0x1C304, 4, 0, false, { 0x1C309 }, "P-balloon taken", .db = 1 },
  // A power-up item touched (A = its sprite number, $01C538-$01C608, the routine with its
  // handlers): SEC : SBC #$74 : ASL : ASL : ORA $19, the item box and the handler from tables
  // (JSL $0086DF), each handler's RTS ends it. Custom Powerups: its items (power-ups 4 and up)
  // and the item box; health patches (drmario, avventure: the mushroom adds a heart, the 1-up
  // fills them), other handlers' and item box code (7statues, avsmw, magdragons).
  { 0x1C538, 0x1C609 - 0x1C538, 1, true, { 0x1C560, 0x1C57F, 0x1C5AD, 0x1C608 }, "power-up given", .db = 1 },
  // Mario lands on Yoshi: LDA $72 : BEQ $ED70 ($01ED3C: the other tests, $01ED70: no ride).
  { 0x1ED38, 4, 0, false, { 0x1ED3C, 0x1ED70 }, "Yoshi mounted", .db = 1 },
  // Extended sprites (bank $02: DB = $02, X = the slot).
  // The minor extended sprites' loop: BEQ : STX $1698 : JSR $8B94 (A = the number); a
  // hack's own numbers ($0C and up: Custom Powerups' ice shards) go on at $028B74.
  { 0x28B6C, 4, 0, false, { 0x28B74, 0x28B71 }, "minor extended sprite", .db = 2 },
  // An extended sprite (JSR'd, A = its number): a hack's own numbers ($13 and up) where
  // smw_custom_sprites.c doesn't run them (no Sprite Tool / PIXI).
  { 0x29B16, 4, 0, false, { 0x29B16 }, "extended sprite", .db = 2, .call = 2 },
  // Mario's fireball: INC $1765,x : JSR $A0AC (the sprites it hits), then $029FC8; $029F98:
  // it's gone. (Custom Powerups runs the collision with its own data bank: a fireball's
  // fifth-hit speed comes from that bank, as on the console.)
  { 0x29FC2, 4, 0, false, { 0x29FC8, 0x29F98 }, "fireball", .db = 2 },
  // Mario touches an extended sprite, not with a star: LDA $187A : BEQ $A4AE ($02A4AE hurt,
  // $02A473 Yoshi lost, $02A4B2: nothing; Custom Powerups' shell immunity).
  { 0x2A46E, 4, 0, false, { 0x2A4AE, 0x2A473, 0x2A4B2 }, "extended sprite contact", .db = 2 },
  // The item box's item drops (DropReservedItem, JSL'd, RTL): Custom Powerups' own items.
  { 0x28008, 4, 0, false, { 0x28008 }, "item box drop", .call = 3 },
  // The goal tape's item (Spr07B_GoalTape_LvlEndPowerUp, $00FB00-$00FBA3, JSR'd, Y = the
  // carried sprite's slot): Custom Powerups' items for its power-ups.
  { 0xFB00, 0xFBA4 - 0xFB00, 0, true, { 0xFB00 }, "goal tape item", .call = 2 },
  // The screen before a level (game mode 10): DrawLoadingLetters ($0091B1-$0091E8, JSR'd; its
  // end JMP $8494, the OAM size bits): MARIO START's sprites. nsmw1, mimdr: their own (nsmw1
  // notes there whether the level has its level-name card, $7FA00F, and draws no letters).
  { 0x91B1, 0x91E9 - 0x91B1, 1, true, { 0x8494 }, "loading letters" },
  // The NMI's upload of those letters (UploadLoadingLettersTiles, $00A7C2-$00A82C, JSR'd).
  // nsmw1: in game mode 11 its level-name card's font from its ROM to VRAM $6800 instead.
  { 0xA7C2, 0xA82D - 0xA7C2, 1, true, { 0xA82C }, "loading letters upload" },
  // The overworld loads, the player's data kept: LDA #$03 : STA $44 (X = $0DB3), then $00A0EA.
  // Health patches: full health again after a death.
  { 0xA0E6, 4, 0, false, { 0xA0EA }, "overworld load (player data)" },
  // The overworld, a level entered (the player's data taken): LDA #$02 : STA $0DB1 (X = $0DB3,
  // DB = $04), then $0491E0. Health patches: the level's health ($0DC4/$0DC5, the hearts).
  { 0x491DB, 5, 0, false, { 0x491E0 }, "level entered", .db = 4 },
  // An overworld sprite 6 (Koopa Kid, $04FB98: LDA $0DF5,x : BNE; X = the slot, DB = $04).
  // nsmw1: its overworld walking speed-up, called from there.
  { 0x4FB98, 4, 1, false, { 0x4FB9C }, "overworld sprite 6", .db = 4 },
  // Per-player graphics patches (uncompressed player graphics in the ROM, $5D00 bytes DMA'd
  // into the GFX32 buffer at $7E2000 when $0DB3 isn't the one in a cache byte; avsmw, spanish,
  // msq, 7statues, smwbeta). Layer 3's graphics upload: LDA #$03 : STA $0F, then $00A99F (the
  // cache made stale).
  { 0xA99B, 4, 0, false, { 0xA99F }, "layer 3 upload (player graphics)" },
  // The title screen's JSL $04F675 (the overworld sprites; the patch DMAs, then JMLs there;
  // lostadv, uncharted: JSL $04F675 : JML $7F8000, the OAM clear after it).
  { 0x9AA4, 4, 0, false, { 0x9AA8 }, "title (player graphics)" },
  // The overworld's player switch: STA $0DB3 : TAX (A = the new player, DB = $04), then $049DDA.
  { 0x49DD6, 4, 0, false, { 0x49DDA }, "player switch (player graphics)", .db = 4 },
  // Lunar Magic's GFX32/33 routine: STY $00 : JMP $B8D7 (16-bit A, X, Y; Y = $2000), GFX32
  // into $7E2000; smwbeta's JSL : RTS DMAs its own player graphics instead ($00B8A8: done).
  { 0xB8A4, 5, 1, false, { 0xB8A8, 0xB8D7 }, "GFX32 decompression (player graphics)", 1, 1 },
  // A graphics file uploaded, after its decompression into $7EAD00: CPY #$01 : BNE $AA80 (Y = the
  // file; $00AA73: GFX01's Special World test, $00AA78: GFX31 instead, $00AA80: the upload).
  // jumphalf: GFX00's tiles; jump: its own test for GFX31.
  { 0xAA6F, 4, 0, false, { 0xAA73, 0xAA80, 0xAA78 }, "graphics file decompressed" },
  // Game mode 14, OAM slots 100-127 cleared: LDA #$F0 : JSL $7F812E (into the game's routine
  // at $7F8000), then the RTS at $0086DE. jumphalf: its own clear by DMA (as its $7F8000's).
  { 0x86DA, 4, 0, false, { 0x86DE }, "OAM clear (slots 100-127)" },
};
enum { kHackSiteCount = sizeof(kHackSites) / sizeof(kHackSites[0]) };
_Static_assert(kHackSiteCount + 1 <= kHackSiteMax, "kHackSiteMax");  // (+ the sprite mains' slot)

static uint64 g_hs_on;      // bit i: kHackSites[i] is patched
// Sprite status 8, the game's main pointer table at $0185CC (one word per sprite number
// $00-$C8): a hack that points a game sprite's entry at code with a JSL/JML into its own at
// once (nsmw1: sprite $53, Custom Powerups' frozen sprite, at $01FFBF) runs that (bit set).
static uint8 g_hs_spr_main[256 / 8];
static uint32 g_hs_reported[kHackSiteCount][2];

static bool Hijacked(uint32 site) {
  uint8 op = Uber_RomByte(site), bank = Uber_RomByte(site + 3) & 0x7f;
  return (op == 0x22 || op == 0x5C) && bank >= 0x0E && bank < 0x7E;
}

bool Hack_SitesInit(void) {
  g_hack_sites = false, g_hs_on = 0;
  memset(g_hs_reported, 0, sizeof(g_hs_reported));
  const char *off = getenv("SMW_HACK_SITES_OFF");  // PC tools: 1 = none, or a list of sites (hex)
  if (off && *off == '1')
    return false;
  int n = 0;
  for (int i = 0; i < kHackSiteCount; i++) {
    const HackSite *hs = &kHackSites[i];
    bool listed = false;
    for (const char *p = off; p && *p && !listed;) {
      char *e;
      unsigned long v = strtoul(p, &e, 16);
      if (e == p)
        break;
      listed = v == hs->site;
      p = *e ? e + 1 : e;
    }
    // (a routine: at its instructions only, not in their operands: Uber_HackCallIn)
    bool hooked = Hijacked(hs->site) || (hs->routine && Uber_HackCallIn(hs->site, hs->site + hs->len, hs->m16, hs->x16));
    if (!listed && hooked)
      g_hs_on |= 1ull << i, n++;
  }
  memset(g_hs_spr_main, 0, sizeof(g_hs_spr_main));
  for (int id = 0; id <= 0xC8; id++) {
    uint32 t = 0x10000 | Uber_RomByte(0x185CC + 2 * id) | Uber_RomByte(0x185CD + 2 * id) << 8;
    if (t >= 0x18000 && Hijacked(t))
      g_hs_spr_main[id >> 3] |= 1 << (id & 7), n++;
  }
  if (n)
    printf("The hack patched %d of the game's places (player, items, projectiles): its code there runs.\n", n);
  return g_hack_sites = n != 0;
}

const char *Hack_SiteName(int i) {
  return i < kHackSiteCount ? kHackSites[i].name : i == kHackSiteCount ? "game sprite's main" : "?";
}

bool Hack_SpriteMain(uint8 k, uint8 id) {
  if (!(g_hs_spr_main[id >> 3] >> (id & 7) & 1))
    return false;
  UberExec e = {
    .start = 0x10000 | Uber_RomByte(0x185CC + 2 * id) | Uber_RomByte(0x185CD + 2 * id) << 8, .call = 2, .db = 1,
    .x = k, .per_frame = true, .max_steps = 300000, .slot = kUberCs_Count + kHackSiteCount, .name = "game sprite's main",
  };
  Uber_Exec(&e);
  return true;  // (ran, or stopped partway: what it did stays done)
}

uint32 Hack_Site(uint32 site, HackRegs *r) {
  int i = 0;
  while (i < kHackSiteCount && kHackSites[i].site != site)
    i++;
  if (i == kHackSiteCount || !(g_hs_on >> i & 1))
    return 0;
  const HackSite *hs = &kHackSites[i];
  // (The game's pointer-table jumps, $0086DF/$0086FA, pull their JSL's return address: the
  // code that JSLs them from the site's stack isn't back in the game there.)
  UberExec e = {
    .start = site, .own_from = hs->call ? 0 : site, .own_to = hs->call ? 0 : site + hs->len, .call = hs->call,
    .db = hs->db, .a = r->a, .x = r->x, .y = r->y, .own2_from = 0x86DF, .own2_to = 0x8721,
    .carry = r->c, .m16 = hs->m16, .x16 = hs->x16, .rts_end = hs->rts_end, .per_frame = true,
    .max_steps = 300000, .slot = kUberCs_Count + i, .name = hs->name,
  };
  if (!Uber_Exec(&e))
    return 0;
  r->a = e.a_out, r->x = e.x_out, r->y = e.y_out, r->c = e.c_out, r->z = e.z_out;
  bool known = false;
  for (int j = 0; j < 4 && hs->back[j]; j++)
    known |= e.back == hs->back[j];
  for (int j = 0; j < 2 && !known; j++) {
    if (g_hs_reported[i][j] == e.back)
      break;
    if (!g_hs_reported[i][j]) {
      g_hs_reported[i][j] = e.back;
      printf("Hack sites: the %s code at $%06x went on at $%06x.\n", hs->name, (unsigned)site, (unsigned)e.back);
      break;
    }
  }
  return e.back;
}

#endif  // SMW_UBERASM
