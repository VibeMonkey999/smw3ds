// Lunar Magic's midway entrances with their own settings ("separate settings for midway
// entrance"): position, layer positions, flags, or another level's midway entrance. The C
// code never runs the hack's code, so what Lunar Magic's routine (JSL at $05:D9E3, and at
// $05:D979 for screen exits) does is done here from the tables the console's converter
// copied (chunk "MIDW" after kLmFeatures, LmMidwayChunk in src/platform/3ds/assets_compile.c).
// Only in SMW_LM_NEWER builds.
#ifdef SMW_LM_NEWER
#include "funcs.h"
#include "smw_rtl.h"
#include "variables.h"
#include "assets/smw_assets.h"
#include "lm_newer_ow.h"

typedef struct LmMidway {
  uint8 version, flags, pad[2];
  uint8 t1[512], t2[512], t3[512], t4[512];
} LmMidway;
enum {
  kLmMidway_Form2 = 1 << 0,     // 4 tables, $13CD/$04/$02, another level's midway entrance
  kLmMidway_ExitHook = 1 << 1,  // the screen exit hook at $05:D979
};

static const LmMidway *LmMidwayChunk(void) {
  static const uint8 *s_feat;
  static uint32 s_feat_size;
  static const LmMidway *s_chunk;
  if (s_feat != kLmFeatures || s_feat_size != kLmFeatures_SIZE) {  // the assets can change (another ROM)
    uint32 n = 0;
    const uint8 *p = LmExtChunk("MIDW", &n);
    s_chunk = p && n >= sizeof(LmMidway) && p[0] == 1 ? (const LmMidway *)p : NULL;
    s_feat = kLmFeatures, s_feat_size = kLmFeatures_SIZE;
  }
  return g_lunar_magic ? s_chunk : NULL;
}

// $04 as the routine leaves it (form 2), for the layer 2 start position at $05:DA17
// (lm.c LmHook_LoadLevelB); -1: the level header's ($06:FC00).
static int s_r4 = -1;
static uint16 s_r4_level;

uint8 LmNewer_MidwayR4(uint16 level, uint8 r4) {
  if (s_r4 >= 0 && s_r4_level == level)
    r4 = (uint8)s_r4;
  s_r4 = -1;
  return r4;
}

// The routine itself (form 2 at e.g. $10:8008 in All in a Day's World): a = the level's
// $05:F400 byte. Returns 0 (carry clear: the level has no own midway settings, or its midway
// entrance is another level's while a sublevel was entered), 1 (carry set: Mario's position,
// the layers and the flags are set) or 2 (another level's: *other_level; only from the
// overworld). *screen: the midway screen, $05:F400's high nibble and bit 4 from t1.
static int LmMidwayRoutine(const LmMidway *m, uint16 level, uint8 a, uint8 *screen, uint8 *r2,
                           uint16 *other_level) {
  static const uint8 kLayer1Y[4] = {0x00, 0x60, 0xc0, 0x00}, kLayer2Y[4] = {0x60, 0x90, 0xc0, 0x00};
  level &= 0x1FF;
  uint8 t1 = m->t1[level];
  *screen = a >> 4 | (t1 & 0x10);
  if (!(t1 & 0x20))
    return 0;
  uint8 t2 = m->t2[level], t3 = m->t3[level];
  misc_level_header_entrance_settings = t1 & 0xC7;
  LOBYTE(player_ypos) = t2 & 0xF0;
  LOBYTE(player_xpos) = t2 << 4;
  if (!(m->flags & kLmMidway_Form2)) {
    HIBYTE(player_xpos) = HIBYTE(player_ypos) = (t1 & 8) >> 3;
  } else {
    uint8 t4 = m->t4[level];
    HIBYTE(player_xpos) = (t1 & 8) >> 3;
    uint8 fc = level < kLm6FC00_SIZE ? kLm6FC00[level] : 0, fe = level < kLm6FE00_SIZE ? kLm6FE00[level] : 0;
    s_r4 = (fc & 0x80) | (t4 & 0x7F), s_r4_level = level;  // $04
    lm_var13CD = fe & 0x3F;
    HIBYTE(player_ypos) = t4 & 0x3F;
    *r2 = t3;  // $02
    if (t3 & 0x20) {  // another level's midway entrance
      s_r4 = -1;
      if (counter_sublevels_entered)
        return 0;
      misc_level_header_entrance_settings = 0;
      *other_level = (t3 & 1) << 8 | t2;
      return 2;
    }
  }
  LOBYTE(mirror_current_layer2_ypos) = LmGameTable(0x05D70C, kLayer2Y, 4)[t3 & 3];
  LOBYTE(mirror_current_layer1_ypos) = LmGameTable(0x05D708, kLayer1Y, 4)[(t3 & 0xC) >> 2];
  if (m->flags & kLmMidway_Form2)
    lm_var13CD |= t3 & 0xC0;
  return 1;
}

int LmNewer_MidwayEntrance(uint16 level, uint8 *screen, uint8 *r2) {
  const LmMidway *m = LmMidwayChunk();
  s_r4 = -1;
  if (!m)
    return -1;
  uint16 other = 0;
  uint8 new_r2 = *r2;
  int r = LmMidwayRoutine(m, level, *r2, screen, &new_r2, &other);
  if (r == 2)
    return other;
  if (r == 1)
    *r2 = new_r2;
  return -1;
}

bool LmNewer_MidwayFromExit(uint16 level, uint8 f400, uint8 *screen, uint8 *r2) {
  const LmMidway *m = LmMidwayChunk();
  s_r4 = -1;
  if (!m || !(m->flags & kLmMidway_ExitHook) || !counter_sublevels_entered ||
      !(misc_level_header_entrance_settings & 0x40))
    return false;
  uint16 other = 0;
  uint8 new_r2 = *r2;
  if (LmMidwayRoutine(m, level, f400, screen, &new_r2, &other) != 1)
    return false;  // (its writes so far stay, as in the ROM; the level header's come after)
  if (m->flags & kLmMidway_Form2)
    *r2 = new_r2;
  return true;
}
#endif  // SMW_LM_NEWER
