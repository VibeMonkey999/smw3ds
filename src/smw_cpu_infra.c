#include "common_cpu_infra.h"
#include "smw_rtl.h"
#include "snes/snes.h"
#include "variables.h"
#include "funcs.h"
#include "assets/smw_assets.h"
#ifdef SMW_AMK
#include "smw_amk.h"
#endif
#ifdef SMW_RANDOMIZER
#include "smw_randomizer.h"
#endif
#ifdef SMW_UBERASM
#include "smw_uberasm.h"
#endif

extern bool g_custom_music;

// Upstream's C runs these ADC/SBC without the carry the code before leaves (compare mode forces
// C=0 before an ADC, C=1 before an SBC there: CpuOpcodeHook). With SMW_FIX_UPSTREAM_BUGS the C
// adds the ROM's carry at each (issue 20261208-105726), so none is patched: compare mode runs
// the ROM's own instructions and checks the C there too.
#ifndef SMW_FIX_UPSTREAM_BUGS
static const uint32 kPatchedCarrys_SMW[] = {
  0xFE1F,
  0xFE26,
  0xFE35,
  0x1807a,
  0x18081,
  0x1A2CC,
  0x1B066,
  0x0fe79,
  0x0fe80,
  0x0fe88,

  0x1DDFB,
  0x1E0DD,
  0x2AAFB,
  0x2B05B,
  0x2B0A2,
  0x2B0A4,
  0x2B1DD,
  0x2B29B,
  0x2B2F6,
  0x3AD9B,
  0x498A2,
  0x2FBF5,
  0x2FBF7,
  0x2FC11,
  0x2FC13,
  0x2FC34,
  0x2FBFA,
  0x1D021,
  0x1D028,
  0x1B182,
  0x1FDD6,
  0x2B368,
  0x2BB3E,

  0x2C061,
  0x2C06C,
  0x2AD15,
  0x02DDA1,

  0x0399DB,

  0x1BC75,
  0x1BC78,
  0x1BC7A,
  0x2B228,

  0x2f231,
  0x2f23d,
  0x2f245,

  0x3C073,
};
#endif

static uint8 preserved_db;

static uint32 get_24(uint32 a) {
#ifdef SMW_LM_OLD
  // A FastROM hack's Lunar Magic hooks point into banks $80+ (SMWCP2: $00:F70D JML
  // $C0C0D3): the CPU runs banks $80-$FD as $00-$7D, so the fix hooks below go there.
  uint32 v = *(uint32 *)SnesRomPtr(a) & 0xffffff;
  return (v >> 16) >= 0x80 && (v >> 16) < 0xFE ? v & 0x7fffff : v;
#else
  return *(uint32*)SnesRomPtr(a) & 0xffffff;
#endif
}

#ifdef SMW_LM_OLD
// Compare mode, the fixes below for Lunar Magic 3.33's code: a hack saved with an older
// version may not hook those places (or elsewhere): only the fixes whose hook is there (a
// JSL/JML that isn't the game's own), else they would patch other bytes of its ROM.
static uint8 lm_fix_ok[4];  // $05:80BF, $05:80C3, $05:86F7, $00:F70D
static bool LmFixSite(uint32 a, uint32 vanilla) {
  uint32 v = *(uint32 *)SnesRomPtr(a);
  return ((v & 0xff) == 0x22 || (v & 0xff) == 0x5c) && v != vanilla;
}
#define LM_FIX_HOOK(i, addr) (lm_fix_ok[i] && FixBugHook(addr))

// The same for the game's own fixes below and the carry patches (kPatchedCarrys_SMW): only
// where the ROM still has the game's instruction (a hack's code there would get a BRK in
// it: windows jumps from $00:817C into its own NMI code, whose address the 817E hook broke;
// drmario takes its player graphics' bank from $87, so the 0x2000 below read unmapped
// memory). The AddmusicK upload/port hooks stay, as before: with g_custom_music the ROM
// side keeps the game's sound path for compare mode (SmwCpuInitialize).
static const struct { uint32 addr; uint8 n, op[5]; } kSmwHookSites[] = {
  {0xA33C, 5, {0x8D, 0x22, 0x43, 0xA0, 0x7E}},  // STA $4322 : LDY #$7E (the bank)
  {0xA358, 1, {0x8D}}, {0xA378, 1, {0x8D}}, {0x1C641, 1, {0x20}}, {0x1C644, 1, {0x6B}},
  {0x4E686, 1, {0x8D}}, {0x9A74, 1, {0xAD}}, {0x58AFB, 1, {0x85}}, {0x58CE0, 1, {0x85}},
  {0xFDA5, 1, {0xA5}}, {0xCC32, 1, {0xB1}}, {0x4FC00, 1, {0xB9}}, {0x3B830, 1, {0x85}},
  {0x2F2FC, 1, {0xB5}}, {0xCAC7, 1, {0x9D}}, {0xCA9F, 1, {0x9D}}, {0xCA86, 1, {0x85}},
  {0x4862E, 1, {0xC2}}, {0x3A0A7, 1, {0xBD}}, {0xE3FB, 1, {0xA5}}, {0x1FD50, 1, {0xB5}},
  {0x1D7F4, 1, {0xA0}}, {0x1EC36, 1, {0xD0}}, {0x19F1C, 1, {0x18}},
  {0x811D, 1, {0xA9}}, {0x80F7, 1, {0x78}}, {0x80FB, 1, {0x58}}, {0x817E, 1, {0xAC}},
};

extern bool g_rom_alone;
bool SmwHookSiteChanged(uint32 addr) {
  if (g_rtl_game_info != &kSmwGameInfo)
    return false;
  // The ROM alone (g_rom_alone, below): its SPC700 runs in step, no stand-ins for it.
  if (g_rom_alone && (addr == 0x811D || addr == 0x80F7 || addr == 0x80FB || addr == 0x817E))
    return true;
  for (size_t i = 0; i != arraysize(kSmwHookSites); i++) {
    if (kSmwHookSites[i].addr != addr)
      continue;
    // $00:817E (the NMI's LDY $2142) only where the game's instruction still is: an
    // AddmusicK NMI that jumps out at $00:8176 has other code there (Super Dram World 1/2:
    // NOPs and a BRA $81AA; 7 Golden Statues: a BRA's operand), which the hook's return to
    // $8181 broke (a run into WRAM, or the NMI re-entering itself).
    if (g_custom_music && (addr == 0x811D || addr == 0x80F7 || addr == 0x80FB ||
                           (addr == 0x817E && *SnesRomPtr(0x817E) == 0xAC)))
      return false;
    for (int j = 0; j < kSmwHookSites[i].n; j++)
      if (*SnesRomPtr(addr + j) != kSmwHookSites[i].op[j])
        return true;
    return false;
  }
  return false;
}

bool SmwCarrySiteChanged(uint8 opcode) {  // the game has ADC/SBC at each (see CpuOpcodeHook)
  if (g_rtl_game_info != &kSmwGameInfo)
    return false;
  switch (opcode) {
  case 0x65: case 0x69: case 0x6d: case 0x75: case 0x79: case 0x7d: case 0x7f:
  case 0xe5: case 0xe9: case 0xed: case 0: return false;  // 0: patched before ("double")
  }
  return true;
}
#else
#define LM_FIX_HOOK(i, addr) FixBugHook(addr)
#endif

uint32 PatchBugs_SMW1(void) {
  if (FixBugHook(0xA33C) || FixBugHook(0xa358) || FixBugHook(0xA378)) {
    if (g_cpu->a == 0x0)
      g_cpu->a = 0x2000;
    return 0;
  } else if (FixBugHook(0x1C641)) {
    // PowerUpAndItemGFXRt_DrawCoinSprite doesn't set B
    preserved_db = g_cpu->db;
    g_cpu->db = 1;
  } else if (FixBugHook(0x1C644)) {
    g_cpu->db = preserved_db;
  } else if (FixBugHook(0x4e686)) {
    // CheckIfDestroyTileEventIsActive doesn't zero Y
    g_cpu->y = 0;
  } else if (FixBugHook(0x9A74)) {
    CheckWhichControllersArePluggedIn();
    // Remove old CheckWhichControllersArePluggedIn
    return 0x9A8A;
  } else if (FixBugHook(0x058AFB) || FixBugHook(0x58CE0)) {

    int lvl_setting = misc_level_mode_setting;
    int max_n = (lvl_setting == 7 || lvl_setting == 8 || lvl_setting == 10 || lvl_setting == 13) ? 28 : 16;
    // BufferScrollingTiles_Layer1_VerticalLevel reads oob
    if ((uint8)g_cpu->a >= max_n)
      g_cpu->a = 0;
  } else if (FixBugHook(0xfda5)) {
    // SpawnPlayerWaterSplashAndManyBreathBubbles Y not inited
    g_cpu->y = 0;
  } else if (FixBugHook(0xCC32)) {
    // UpdateHDMAWindowBuffer_00CC14 reads bad ptr
    if (WORD(g_ram[6]) == 0) {
      g_cpu->a = 0;
      return 0xCC34;
    }
  } else if (FixBugHook(0x04FC00)) {  // OWSpr06_KoopaKid uninited Y
    g_cpu->y = owspr_table0df5[(uint8)g_cpu->x];
  } else if (FixBugHook(0x03B830)) {  //  CheckPlayerPositionRelativeToSprite_Y in bank 3 writes to R15 instead of R14
    g_ram[0xe] = g_cpu->a;
    return 0x3b832;
  } else if (FixBugHook(0x2F2FC)) {  // Wiggler reads from spr_ylos_lo instead of hi
    g_cpu->a = spr_ypos_hi[g_cpu->x & 0xff];
    return 0x2F2Fe;
  } else if (FixBugHook(0xCAC7)) {
    // UpdateHDMAWindowBuffer_KeyholeEntry writes oob
    if (g_cpu->x >= 0x1e0)
      return 0xCAD6;
  } else if (FixBugHook(0xCA9F)) {
    // UpdateHDMAWindowBuffer_KeyholeEntry writes oob
    if (g_cpu->x >= 0x1e0)
      return 0xCAA5;
  } else if (FixBugHook(0xCA86)) {
    if (LOBYTE(g_cpu->a) == 255 || LOBYTE(g_cpu->a) == 0) g_cpu->a = 1;
  } else if (FixBugHook(0x4862E)) {
    // DrawOverworldPlayer doesn't init
    WORD(g_ram[0]) = 0;
    WORD(g_ram[4]) = 0;
  } else if (FixBugHook(0x3A0A7)) {  // Spr0A8_Blargg OOB
    g_ram[3] = (spr_table1602[g_cpu->x] != 0) * 5;
  } else if (FixBugHook(0x811D)) {
    if (g_use_my_apu_code)
      return 0x8125;
    RtlSetUploadingApu(true);
  } else if (FixBugHook(0x80F7)) {
    if (g_use_my_apu_code)
      return 0x80fc;
    RtlSetUploadingApu(true);
  } else if (FixBugHook(0x80FB)) {
    RtlSetUploadingApu(false);
  } else if (FixBugHook(0xE3FB)) {
    g_ram[12] = g_ram[13] = 0; // R13 not initialized
  } else if (FixBugHook(0x1FD50)) {
    // Spr029_KoopaKid_Status08_IggyLarry_01FD50 may not init its outputs
    WORD(g_ram[0x14b8]) = spr_xpos_lo[g_cpu->x];
    WORD(g_ram[0x14ba]) = spr_ypos_lo[g_cpu->x]; 
  } else if (FixBugHook(0x1d7f4)) {
    WORD(g_ram[8]) = GetSprYPos(g_cpu->x);
    WORD(g_ram[10]) = GetSprXPos(g_cpu->x);
  } else if (FixBugHook(0x1ec36)) {
    g_cpu->a = 1;
  } else if (FixBugHook(0x19F1C)) {
    if (g_cpu->y >= 84)
      g_cpu->y = 0;
  } else if (FixBugHook(0x817e)) {
    g_cpu->y = g_ram[kSmwRam_APUI02];
    return 0x8181;
  } else if (g_lunar_magic) {

    static uint32 LmFunc_UpdateTilemapC_0, buffer_tilemap_L1_0, buffer_tilemap_L1_1, LmFunc_UpdateTilemapD_1, LmHook_BufferScrollingTiles_L2_1;
    static uint32 LmHook_HandleStandardLevelCameraScrollD;

    if (!LmFunc_UpdateTilemapC_0) {
#ifdef SMW_LM_OLD
      lm_fix_ok[0] = LmFixSite(0x580BF, 0x0588ec22);
      lm_fix_ok[1] = LmFixSite(0x580C3, 0x05895522);
      lm_fix_ok[2] = LmFixSite(0x586F7, 0);
      lm_fix_ok[3] = LmFixSite(0xF70D, 0);
      LmFunc_UpdateTilemapC_0 = 1;  // computed (also when none is)
      if (!lm_fix_ok[0] || !lm_fix_ok[1] || !lm_fix_ok[2] || !lm_fix_ok[3])
        lm_fix_ok[0] = lm_fix_ok[1] = lm_fix_ok[2] = lm_fix_ok[3] = 0;
      else
#endif
      {
      uint32 LmHook_BufferTilemap_L1 = get_24(0x580BF+1);
      buffer_tilemap_L1_0 = get_24(LmHook_BufferTilemap_L1 + 0xAB29 - 0xAB15);
      buffer_tilemap_L1_1 = get_24(LmHook_BufferTilemap_L1 + 0xAB29 - 0xAB15 + 3 * 7);

      uint32 LmHook_CheckIfLevelTilemapsNeedScrollUpdate = get_24(0x586F7 + 1);
      uint32 LmFunc_UpdateTilemapD = get_24(LmHook_CheckIfLevelTilemapsNeedScrollUpdate + 0xB5D0 - 0xB538);
      LmFunc_UpdateTilemapD_1 = get_24(LmFunc_UpdateTilemapD + 0xAD41 - 0xAD38 + 3 * 1);

      uint32 LmHook_BufferTilemap_L2 = get_24(0x580C3+1);
      LmHook_BufferScrollingTiles_L2_1 = get_24(LmHook_BufferTilemap_L2 + 0xAB9D - 0xAB89 + 3 * 1);

      uint32 LmFunc_UpdateTilemapC = get_24(LmHook_CheckIfLevelTilemapsNeedScrollUpdate + 0xB5A9 + 1 - 0xB538);
      LmFunc_UpdateTilemapC_0 = get_24(LmFunc_UpdateTilemapC + 0xACD8 - 0xACCF + 3 * 1);

      LmHook_HandleStandardLevelCameraScrollD = get_24(0xF70D + 1);
      }
    }

    if (LM_FIX_HOOK(2, LmFunc_UpdateTilemapC_0 + 0xAE7B - 0xAE28)) {
      g_cpu->a &= 0xf;
    } else if (LM_FIX_HOOK(3, LmHook_HandleStandardLevelCameraScrollD + 0xBB7C - 0xBB6B)) {
      if (sign16(g_cpu->a))
        g_cpu->a = 0;
    } else if (LM_FIX_HOOK(0, buffer_tilemap_L1_0 + 0xAFEE - 0xAFCF) || 
               LM_FIX_HOOK(0, buffer_tilemap_L1_1 + 0xB099 - 0xB07A) ||
               LM_FIX_HOOK(1, LmHook_BufferScrollingTiles_L2_1 + 0xB11E - 0xB0EE)) {
      if (sign16(g_cpu->a))
        return buffer_tilemap_L1_1 + 0xB0EB - 0xB07A;
    } else if (LM_FIX_HOOK(2, LmFunc_UpdateTilemapD_1 + 0xB2B4 - 0xB28B)) {
      static const uint16 kLm10B483[2] = {0, 14};
      g_cpu->a = kLm10B483[lm_arr1831b[3] >> 1] + ((int16)mirror_current_layer2_ypos >> 4);
      if (sign16(g_cpu->a))
        return LmFunc_UpdateTilemapD_1 + 0xB33E - 0xB28B;
    }
  }
  return 0;
}

void SmwCpuInitialize(void) {
  g_lunar_magic = HAS_LM_FEATURE(kLmFeature_LmEnabled);
#ifdef SMW_RANDOMIZER
  Randomizer_Init();
#endif
#ifdef SMW_AMK
  if (!g_rom) {  // only the C game runs (no compare mode): AddmusicK in the data's ROM?
    Amk_Init();
    g_use_my_apu_code = !g_amk_active;
  }
#endif
#ifdef SMW_UBERASM
  if (!g_rom)  // only the C game runs: UberASM in the data's ROM? (after Amk_Init: its cart)
    Uber_Init();
#endif
  if (g_rom) {
    *SnesRomPtr(0x843B) = 0x60; // remove WaitForHBlank_Entry2
#ifndef SMW_FIX_UPSTREAM_BUGS
    *SnesRomPtr(0x2DDA2) = 5;  // ADC #$04 with the carry, always 1 there (FindFreeNormalSpriteSlot's exit); the C adds 5
#endif
    *SnesRomPtr(0xCA5AC) = 7;

    uint8 *music = SnesRomPtr(0x8052);
    g_custom_music = music[1] != 0xE8;
    if (g_custom_music) {
      music[0] = 0xea;
      music[1] = 0xea;
      music[2] = 0xea;

      *SnesRomPtr(0x8079) = 0x60;  // HandleSPCUploads_SPC700UploadLoop ret 

      uint8* p = SnesRomPtr(0x8075);
      p[0] = 0x64;
      p[1] = 0x10;
      p[2] = 0x80;
      p[3] = 0xF2;

      printf("Custom music not supported!\n");

      static const uint8 kRevertProcessNormalSprites[] = { 0xda, 0x8a, 0xae, 0x92, 0x16, 0x18, 0x7f, 0xb4, 0xf0, 0x07, 0xaa, 0xbf, 0x00, 0xf0, 0x07, 0xfa, 0x9d, 0xea, 0x15 };
      memcpy(SnesRomPtr(0x180d2), kRevertProcessNormalSprites, sizeof(kRevertProcessNormalSprites));
      static const uint8 kRevertStatusBar[] = { 0xad, 0x22, 0x14, 0xc9 };
      memcpy(SnesRomPtr(0x8FD8), kRevertStatusBar, sizeof(kRevertStatusBar));
      
      if (HAS_HACK(kHack_Walljump)) {
        uint8 *wallhack = SnesRomPtr(0xa2a1);
        wallhack[3] &= 0x7f;
        wallhack = SnesRomPtr(get_24(0xa2a2));
        wallhack[3] &= 0x7f;
      }

      // Reznor platform fix
      static const uint8 kRevert_0x39890[] = { 0xee, 0x0f, 0x14 };
      memcpy(SnesRomPtr(0x39890), kRevert_0x39890, sizeof(kRevert_0x39890));

      static const uint8 kRevert_0x2907a[] = { 0xbd, 0x9d, 0x16, 0xd0 };
      memcpy(SnesRomPtr(0x2907a), kRevert_0x2907a, sizeof(kRevert_0x2907a));
      static const uint8 kRevert_0xf5f3[] = { 0xa0, 0x04, 0x8c, 0xf9, 0x1d };
      memcpy(SnesRomPtr(0xf5f3), kRevert_0xf5f3, sizeof(kRevert_0xf5f3));
      static const uint8 kRevert_0x1bb33[] = { 0xa9, 0x30, 0x9d, 0xea, 0x15 };
      memcpy(SnesRomPtr(0x1bb33), kRevert_0x1bb33, sizeof(kRevert_0x1bb33));
      static const uint8 kRevert_0x2a129[] = { 0xa9, 0x21, 0x95, 0x9e, 0xa9, 0x08, 0x9d, 0xc8, 0x14, 0x22, 0xd2, 0xf7, 0x07 };
      memcpy(SnesRomPtr(0x2a129), kRevert_0x2a129, sizeof(kRevert_0x2a129));
      static const uint8 kRevert_0x2db82[] = { 0xbd, 0xe0, 0x14, 0x99, 0xe0, 0x14 };
      memcpy(SnesRomPtr(0x2db82), kRevert_0x2db82, sizeof(kRevert_0x2db82));
      static const uint8 kRevert_0x2e6ec[] = { 0xa9, 0x38, 0x9d, 0xea, 0x15 };
      memcpy(SnesRomPtr(0x2e6ec), kRevert_0x2e6ec, sizeof(kRevert_0x2e6ec));
    }

#ifdef SMW_LM_OLD
    // Compare mode: a hack whose NMI jumps from the music check into its own song upload
    // (windows: JML $8FC074, waits for the SPC700's $BBAA, which the C sound player never
    // gives the ROM side): the game's check, as the C code plays the music.
    if (!g_custom_music && *SnesRomPtr(0x817C) == 0x5C) {
      static const uint8 kRevert_0x817c[] = { 0xd0, 0x08, 0xac, 0x42, 0x21 };  // BNE $8186 : LDY $2142
      memcpy(SnesRomPtr(0x817C), kRevert_0x817c, sizeof(kRevert_0x817c));
    }
    // The "no more sprite tile limits" patch (BRA over the game's OAM slot code at $01:80D2),
    // in most hacks: the game's slots, as for the AddmusicK hacks above (the C code has no
    // such patch), so compare mode shows what else differs.
    if (!g_custom_music && !memcmp(SnesRomPtr(0x180d2), "\x80\x0d\xea\xea\xea\xea\xea\xea\xea\xea\xea\xea\xea\xea\xea", 15)) {
      static const uint8 kRevertOamSlots[] = { 0xda, 0x8a, 0xae, 0x92, 0x16, 0x18, 0x7f, 0xb4, 0xf0, 0x07, 0xaa, 0xbf, 0x00, 0xf0, 0x07, 0xfa, 0x9d, 0xea, 0x15 };
      memcpy(SnesRomPtr(0x180d2), kRevertOamSlots, sizeof(kRevertOamSlots));
    }
#endif
    // fast rom
    static const uint8 kRevert_0xfffc[] = { 0x00, 0x80 };
    memcpy(SnesRomPtr(0xfffc), kRevert_0xfffc, sizeof(kRevert_0xfffc));
    static const uint8 kRevert_0xffea[] = { 0x6a, 0x81 };
    memcpy(SnesRomPtr(0xffea), kRevert_0xffea, sizeof(kRevert_0xffea));
    static const uint8 kRevert_0x801c[] = { 0xfb };
    memcpy(SnesRomPtr(0x801c), kRevert_0x801c, sizeof(kRevert_0x801c));
    static const uint8 kRevert_0x8713[] = { 0xb7, 0x02, 0x85, 0x01 };
    memcpy(SnesRomPtr(0x8713), kRevert_0x8713, sizeof(kRevert_0x8713));

  }
}

static void SmwFixSnapshotForCompare(Snapshot *b, Snapshot *a) {
  memcpy(&b->ram[0x0], &a->ram[0x0], 16); // temps
  memcpy(&b->ram[0x10b], &a->ram[0x10b], 0x100 - 0xb);  // stack

  memcpy(&b->ram[0x17bb], &a->ram[0x17bb], 1); // unusedram_7e17bb

  memcpy(&b->ram[0x65], &a->ram[0x65], 12);  // temp66, etc
  memcpy(&b->ram[0x8a], &a->ram[0x8a], 6);  // temp8a, etc

  memcpy(&b->ram[0x14B0], &a->ram[0x14B0], 0x11);  // temp14b0 etc

  memcpy(&b->ram[0x1436], &a->ram[0x1436], 4);  // temp14b0 etc

  memcpy(&b->ram[0x1C00B], &a->ram[0x1C00B], 1);  // lm_varB

  if (g_custom_music) {
    memcpy(&b->ram[0x1DF9], &a->ram[0x1DF9], 8); // sound io
  }

}

#ifdef SMW_LM_OLD
// --theirs --pure-rom (tools/hack-survey/accuracy.py's ROM run, ppu_check.c sets this before
// SnesInit): the hack's ROM alone on the runner's SNES, as on a console rather than as compare
// mode's reference for the C code. Time passes with the instructions (master cycles, ~7 per CPU
// cycle as in smw_amk.c): $4212's h-blank and vblank bits and the line ($213D) follow it, and a
// frame loop of the hack's own with the NMI off (Magical Dragons' warning screen) ends the frame
// at its wait for vblank. A hack's main loop waits for the NMI where it has it (LDA $10 : BEQ).
// The SPC700 runs in step with the 65816 (as during upstream's uploads, all the time), so the
// hack's own sound code talks to it as on a console: AddmusicK's upload and NMI routines,
// Windows Mario World's NMI music, Mario's Strange Quest's two engine uploads at reset. The
// hooks that stood in for that (the APU upload's step mode $00:80F7/$80FB/$811D, the NMI's
// LDY $2142 at $00:817E) aren't installed (SmwHookSiteChanged), and PureRom (ppu_check.c)
// puts the hack's bytes back at $00:8052, $00:8075-$8079 and $00:817C.
bool g_rom_alone;
extern bool g_apu_catchup_by_cpu, g_is_uploading_apu;  // snes.c, common_rtl.c
extern uint32 g_hvbjoy_reads;  // snes.c: reads of $4212
extern void (*g_apu_port_access)(Snes *snes);  // snes.c
void DumpCpuHistory(void);  // snes/cpu.c
enum { kRaLine = 1364, kRaFrame = 262 * 1364, kRaVblank = 225 * 1364 };
static uint32 g_ra_t;  // master cycles since line 0 of the frame
static bool g_ra_vb_last;  // the last $4212 read saw vblank
static uint32 g_ra_vb_pc, g_ra_vb_count;  // where a vblank wait (NMI off) saw vblank begin, how often
// The APU's share of that time. A game frame gets one frame of audio (534 samples, as the
// port's): what a long frame takes beyond that (a level load, which on a console lags while
// the music goes on) is held back, so the music doesn't run ahead of the port's; the SPC700
// gets it before the 65816's next access to its ports (an upload's handshakes), so everything
// they say to each other happens in the order and at the time it would on a console.
static double g_ra_apu, g_ra_apu_owed;  // APU cycles this frame; held back
static void RomAloneApuOwed(Snes *snes) {  // (snes.c, before an APU port access)
  snes->apuCatchupCycles += g_ra_apu_owed, g_ra_apu += g_ra_apu_owed, g_ra_apu_owed = 0;
  while (snes->apuCatchupCycles > 10000)  // (snes_catchupApu does at most 10,000)
    snes_catchupApu(snes);
}
static void RomAloneApu(Snes *snes, double cycles) {
  if (g_ra_apu + cycles <= 534 * 32)
    g_ra_apu += cycles, snes->apuCatchupCycles += cycles;
  else
    g_ra_apu_owed += cycles;
  if (snes->apuCatchupCycles >= 2000)
    snes_catchupApu(snes);
}
static void RomAloneWait(Snes *snes, uint32 master) {  // the CPU idles until then
  for (; g_ra_t < master; g_ra_t += kRaLine)
    RomAloneApu(snes, kRaLine * (1024000.0 / 21477272.0));
}
#endif

static uint32 RunCpuUntilPC(uint32 pc1, uint32 pc2) {
  uint32 addr_last = g_snes->cpu->k << 16 | g_snes->cpu->pc;
#ifdef SMW_LM_OLD
  // A hack's own loop that waits for the NMI somewhere else than the game's main loop
  // (drmario's menus: LDA $10 : BEQ): the NMI comes anyway, as on the console, after about
  // 30 frames' worth of instructions (the game's longest frames, level loads, are far less).
  // The ROM alone: only while the NMI is on (an AddmusicK hack's upload at reset takes
  // longer, with the NMI off), and the NMI part of the frame gets one too: a run that stops
  // there says so instead of hanging.
  uint32 budget = (pc1 == 0x8077 || g_rom_alone) ? 3000000 : 0;
  Snes *snes = g_snes;
#endif

  for(;;) {
#ifdef SMW_LM_OLD
    if (g_rom_alone) {
      // The main loop's wait for the NMI (LDA $10 : BEQ) where the hack has it (AddmusicK
      // and UberASM jump from $00:8075 / $00:806B into their own code and back past $8077):
      // the frame's NMI comes there, as on a console, not after the budget below.
      uint32 pc = snes->cpu->k << 16 | snes->cpu->pc;
      if (pc1 == 0x8077 && snes->nmiEnabled && g_ram[0x10] == 0 && snes_read(snes, pc) == 0xA5 &&
          snes_read(snes, pc + 1) == 0x10 && snes_read(snes, pc + 2) == 0xF0 && snes_read(snes, pc + 3) == 0xFC)
        return 0x8077;
      uint32 t = g_ra_t % kRaFrame, reads = g_hvbjoy_reads;
      bool vblank = t >= kRaVblank;
      snes->hPos = t % kRaLine;
      snes->inVblank = vblank;
      g_ppu->vCount = t / kRaLine;  // ($213D, as in smw_amk.c: Windows waits for a line)
      snes_runCpu(snes);
      g_ra_t += snes->cpu->cyclesUsed * 7;
      RomAloneApu(snes, snes->cpu->cyclesUsed * (7 * 1024000.0 / 21477272.0));
      if (g_hvbjoy_reads != reads) {  // read $4212: the start of vblank seen?
        if (vblank && !g_ra_vb_last && pc1 == 0x8077 && !snes->nmiEnabled) {
          // A frame loop of its own with the NMI off (Magical Dragons' warning screen): the
          // second time its vblank wait sees vblank begin at the same place, and from then on
          // each time, the frame ends there (the next goes on). A single wait (a hack's init
          // waiting for vblank once) doesn't end the frame: the port's frame 0 has it too.
          g_ra_vb_count = (pc == g_ra_vb_pc) ? g_ra_vb_count + 1 : 1, g_ra_vb_pc = pc;
          if (g_ra_vb_count >= 2) {
            g_ra_vb_last = vblank;
            return 1;
          }
        }
        g_ra_vb_last = vblank;
      }
      if (pc1 == 0x8077 && !snes->nmiEnabled) {
        if (g_ra_t >= 3600u * kRaFrame) {
          printf("ROM alone: no NMI and no vblank wait for a minute (at $%06X)\n", snes->cpu->k << 16 | snes->cpu->pc);
          DumpCpuHistory();
          Die("ROM alone: hang");
        }
      } else if (!--budget) {
        if (pc1 == 0x8077)
          return 0;
        printf("ROM alone: the NMI didn't return (at $%06X)\n", snes->cpu->k << 16 | snes->cpu->pc);
        DumpCpuHistory();
        Die("ROM alone: the NMI hangs");
      }
    } else {
      snes_runCpu(g_snes);
      if (budget && !--budget)
        return 0;
    }
#else
    snes_runCpu(g_snes);
#endif
//    snes_runCycle(g_snes);
    uint32 addr = (g_snes->cpu->k << 16 | g_snes->cpu->pc) & 0x7fffff;
    if (addr != addr_last && (addr == pc1 || addr == pc2)) {
      return addr;
    }
    addr_last = addr;
  }
}

#ifdef SMW_LM_OLD
static void RomAloneFrame(Snes *snes) {
  snes->cpu->nmiWanted = snes->cpu->irqWanted = false;
  snes->inNmi = false;
  g_ra_apu = 0;
  g_apu_port_access = &RomAloneApuOwed;
  g_is_uploading_apu = g_apu_catchup_by_cpu = true;  // the APU in step (common_rtl.c, snes.c)
  // The game frame: up to the main loop's wait for the NMI, or the hack's own vblank wait.
  if (RunCpuUntilPC(0x8077, 0x8077) == 1) {
    g_ra_t %= kRaFrame;  // (its loop goes on, in vblank; the SPC700's time held back stays owed)
  } else {
    g_snes->debug_cycles = 0;
    RomAloneWait(snes, kRaVblank);  // the NMI at line 225 (a longer frame: right away)
    snes->cpu->nmiWanted = true;
    RunCpuUntilPC(0x82C3, 0x83B9);
    snes_runCpu(snes);
    g_ra_t = 0;
    g_ra_apu_owed = 0;
    g_ra_vb_count = 0;  // (back in the game's frames)  // a game frame's lag isn't the music's (see RomAloneApu)
  }
  snes_catchupApu(snes);  // (RtlRenderAudio runs it on to the frame's 534 samples)
  snes->hPos = 0, snes->inVblank = false, g_ppu->vCount = 0;
}
#endif

void SmwRunOneFrameOfGame_Emulated(void) {
  Snes *snes = g_snes;
#ifdef SMW_LM_OLD
  if (g_rom_alone) {
    RomAloneFrame(snes);
    return;
  }
#endif
  snes->vPos = snes->hPos = 0;
  snes->cpu->nmiWanted = snes->cpu->irqWanted = false;
  snes->inVblank = snes->inNmi = false;

  // Execute until: mov.b   A, waiting_for_vblank
  RunCpuUntilPC(0x8077, 0x8077);

  g_snes->debug_cycles = 0; // turn off debuig prints if enabled

  // Trigger nmi
  snes->cpu->nmiWanted = true;
  RunCpuUntilPC(0x82C3, 0x83B9);
  snes_runCpu(snes);

  // Right after NMI completes, draw the frame, possibly triggering IRQ.
#ifndef SMW_LM_OLD  // a hack's code may wait with interrupts off (drmario: its own loop, or $8077 after SEI)
  assert(!snes->cpu->i);
#endif

/*
  snes->vPos = snes->hPos = 0;
  snes->cpu->nmiWanted = snes->cpu->irqWanted = false;
  snes->inVblank = snes->inNmi = false;

  while (!snes->inNmi) {
    snes_handle_pos_stuff(snes);

    if (snes->cpu->irqWanted) {
      RunCpuUntilPC(0x82C3, 0x83B9);
      snes_runCpu(snes);
    }
  }
  */
}


const RtlGameInfo kSmwGameInfo = {
  "smw",
  kGameID_SMW,
#ifdef SMW_FIX_UPSTREAM_BUGS
  NULL, 0,
#else
  kPatchedCarrys_SMW, arraysize(kPatchedCarrys_SMW),
#endif
  &PatchBugs_SMW1,
  &SmwCpuInitialize,
  &SmwRunOneFrameOfGame,
  &SmwRunOneFrameOfGame_Emulated,
  &SmwDrawPpuFrame,
  &SmwFixSnapshotForCompare,
};
