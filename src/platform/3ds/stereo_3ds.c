// Stereoscopic 3D: depth rules per scene, per band, per sprite and per BG1 block, and the
// per-eye shifts.
//
// The depths come from what the game itself says where possible, so that every level
// gets sensible 3D without a list of levels (layers and priorities as found with
// ppu_check --dump-ppu):
//  - BG2 is level geometry when the level mode loads layer 2 level data and BG2 is on
//    the main screen (modes 2, 6, 8, 0x1F: moving walls and ceilings); it stays at the
//    screen plane with BG1. Otherwise it is the background, behind - also in the dark
//    rooms (mode 0x11, e.g. the disco-ball room), which put the background on the main
//    screen.
//  - BG3 by tile priority: priority 1 is what's in front - the status bar, message boxes
//    (text and box are BG3, the edge a window), tides, the ghost houses' fog, Iggy's
//    Castle's crushing pillars - and stays at the screen plane, whether or not $2105
//    puts it on top of everything; priority 0 is a layer 3 background (Donut Plains 2's
//    cave rocks), furthest back. All of BG3 is at the screen plane when it's the only BG
//    layer on the main screen (modes 14/15: an overlay) and in bands without BG1 and BG2
//    (text screens).
//  - Sprites by OAM priority: 2-3 (normal) at the screen plane; 1 (behind BG1: behind a
//    net or fence) behind the fence; 0 (behind every layer: a castle's background
//    flames) just in front of the background. Yoshi's wings slightly in front of him.
//    See-through sprites (palettes 4-7 with color math on sprites: the ghost houses'
//    translucent Boos) behind the play layer, the solid ones stay at it.
//  - BG1 blocks that can be climbed (nets, fences, vines) a little behind the rest of
//    BG1, so a climbing Mario is in front of them and one behind them further back.
//  - BG1 decorations (bushes, the castle and ghost house facades of entrance scenes,
//    windows: page 0 blocks 0x49-0x69 and the small bushes 0x73-0x79) between the play
//    layer and the background. Not the berries in the bushes (0x45-0x47, Yoshi eats
//    them), nor ground: 0x3F (dirt) and the slope fill above 0x79 are page 0 too, and
//    0x73 and up depend on the tileset (checked on 32 levels with ppu_check dumps).
//  - Mode 7 (boss rooms): from the layer's scale. Bowser shrinking into the distance goes
//    back, growing towards the screen comes out of it; rotation alone leaves it at 0.
//  - The overworld: the border and its text (BG3) at the screen plane, the whole map
//    (land, paths, clouds, Mario) one plane behind it, so nothing floats above the land.
// kOverrides adjusts single levels where those rules are wrong.
#include <3ds.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "stereo_3ds.h"
#include "settings_3ds.h"
#include "platform_3ds.h"

// Depths are SNES pixels of disparity with the 3D slider all the way up (the slider
// scales them; there's no separate depth setting: fixed at what the old
// 3D DEPTH 100 % gave). kStep (2 px) is the usual step between planes, kHalf (1 px) the
// smallest there is.
enum {
  kHalf = 1, kStep = 2,
  kFar = 6 * kStep,          // BG2 background
  kFarthest = 8 * kStep,     // layer 3 background
  kVine = kHalf,             // climbable vines (block 0x06), as close as it gets
  kFence = kHalf,            // nets and fences (0x07-0x1C), the same
  kRail = kHalf,             // line guides (the rails of line-guided platforms), a bit behind
  kDecor = 2 * kStep,        // BG1 decorations (bushes, ...), closer than the rest
  kWater = kStep,            // BG1 water blocks (0x000-0x003), a bit behind the swimmers
  kBehindNet = 3 * kStep,    // sprites behind a net (OAM priority 1 over a climbable block)
  kWings = -kHalf,           // wings (Yoshi's, Parakoopas', a Paragoomba's near one, flying
                             //   items'), just in front of the screen plane
  kWingsBack = kStep,        //   a Paragoomba's far wing, behind it
  kSparkles = -kHalf,        // star-power sparkles, as the Parakoopas' wings
  kBowserFloor = -kHalf,     // Bowser's room: the castle roof, a bit in front of the play layer
  kBowserHurt = kSparkles,   //   and the tear and stars after a hit, as close as the sparkles
  kCastleGate = kHalf,       // castle entrance scene: the wooden gate behind the stone
  kTitleBack = 2 * kStep,    // title screen: its demo level (level depths) behind the border
  kTitleLogo = -2 * kStep,   //   and the logo out of the screen
  kTranslucent = 3 * kStep,  // see-through sprites
  kArena = 3 * kStep,        // Iggy's and Larry's rooms: the arena behind the status bar
  kArenaLava = 2 * kStep,    //   and the lava below the platform, in front of it
  kReznorWheel = 3 * kStep,  // Reznor's wheel (mode 7), behind the Reznors
  kScene = 3 * kStep,        // castle cutscenes: castle, floor and sprites behind the border
  kSceneBack = 6 * kStep,    //   and the mountains behind them
  kOwMap = 4 * kStep,        // the overworld map behind its border
  kOwBorderRows = 32,        // the overworld border's top part (portrait, level name)
  kMode7Scale = 8 * kStep,   // mode 7: depth per doubling of the layer's step (shrinking)
  kMode7Min = -8 * kStep, kMode7Max = 12 * kStep,  // Bowser
  kBossMax = kFar - 2 * kStep,  // the other mode 7 bosses: in front of the room's background
  kBigBooFaded = kStep + kHalf,  // the Big Boo boss all faded out: a bit behind (half the
                             //   see-through Boos' depth)
  kTrunk = kStep + kHalf,    // forest tree trunks Mario passes in front of, a bit behind
                             //   (not kDecor: berries and eaten berries next to it would follow)
  kTrunkFront = kHalf,       //   and the ones that cover him, as far in front (kStereoFront)
  kGhostColumn = kDecor,     // ghost houses: columns, pillars and cobwebs, behind like the bushes
  kBgFish = -kHalf,          // the tiny decorative fish of layer 3 (Star World 2, Soda Lake),
                             //   a little out of the screen: one pixel
  kStatusBarRows = 37,       // a level's status bar: screen rows 0-36 (IRQ at line 36 + 1)
  // The ending: the credits' and the roll call's text a little out of
  // the screen, THANK YOU as far as the title logo; on the roll call's Koopalings-and-
  // Bowser screen the enemies instead; THE END a little, Mario, Luigi and Peach further.
  kEndingText = -kStep,
  kEndingThankYou = kTitleLogo,
  kEndingBowsers = -kStep,
  kEndingTrio = -2 * kStep,
};

// Per-room corrections, by translevel number (RAM $13BF, the number on the overworld
// tile; a level's sublevels share it) and level mode ($1925; the game keeps no room
// number in RAM, and the mode tells a level's rooms apart well enough). `mask` says
// which classes take `depth`.
typedef struct StereoOverride {
  uint8_t translevel, level_mode;
  uint8_t mask;  // bit n = enum StereoClass n
  int8_t depth;
} StereoOverride;

static const StereoOverride kOverrides[] = {
  // #4 Ludwig's Castle, first room (0x00E, mode 0x01): its background is a narrow hall
  // drawn only as wide as the hall (behind the screen, black shows at its sides), and
  // its stone hides the way to a bonus room; just behind the play layer.
  // Not the next rooms: 0x0DC (mode 0x02) has a BG2 ceiling that comes
  // down, 0x0DB (mode 0x0A) fences in front of a BG2 background.
  { 0x0E, 0x01, 1 << kStereo_Bg2 | 1 << kStereo_Bg2Top, kStep },
  // Forest Ghost House, first room (0x11D, mode 0x01): the same kind of hall.
  { 0x41, 0x01, 1 << kStereo_Bg2 | 1 << kStereo_Bg2Top, kStep },
};

typedef enum Scene { kScene_Other, kScene_Level, kScene_Overworld, kScene_Cutscene, kScene_Ending } Scene;

// The parts of the ending (kScene_Ending), by game mode.
typedef enum EndingPart {
  kEnding_Cinema,      // 0x19-0x1C with $13C6 = 8: Mario and Peach walking, the staff credits
  kEnding_YoshisHouse, // 0x1D-0x20: the eggs hatch, THANK YOU
  kEnding_Rollcall,    // 0x21-0x26: the enemy roll call, screens 0-11
  kEnding_Bowsers,     //   its last screen (12, $1DE9): the Koopalings and Bowser
  kEnding_TheEnd,      // 0x27-0x29: THE END with Mario, Luigi and Peach
} EndingPart;

static struct {
  bool active;
  float factor;  // the 3D slider (0..1)
  Scene scene;
  uint8_t translevel;
  uint8_t level_mode;
  uint32_t scene_key;    // Stereo_SceneKey
  bool layer2_level;     // the level mode loads layer 2 level data
  bool wings;            // Yoshi's wings are drawn (OAM entry 62)
  bool blocks;           // BG1 block lookups possible (in a level, after loading)
  bool vertical;         // layer 1 is a vertical level
  uint16_t layer1_x, layer1_y;
  const uint8_t *ram;
  int blocks_found, blocks_shown;  // BG1 blocks with their own depth (DEBUG page)
  bool arena;            // Iggy's or Larry's room (level mode 0x0B)
  bool kid_room;         // Morton's, Roy's, Ludwig's, Lemmy's, Wendy's rooms (level mode 0x09)
  bool reznor;           // Reznor's room ($13FC = 4)
  bool bowser;           // Bowser's room (level mode 0x10): his mode 7 may come out of the screen
  bool decor;            // decorations: not in the castle tilesets (their 0x49-0x6D are walls)
  int8_t decor_73;       // depth of blocks 0x73-0x79, which depend on the tileset
  uint8_t rail_lo, rail_hi;  // page 0 blocks that are rails (line guides), none if lo > hi
  bool see_through;      // see-through enemies go behind the play layer (ghost houses)
  bool castle_entrance;  // a castle's (fortress's) entrance scene
  int8_t shift;          // added to every depth (a room that sits in front of the screen)
  bool title;            // the title screen (and file and player select over it)
  uint8_t tileset;       // misc_level_tileset_setting ($1931)
  EndingPart ending;     // which part of the ending (kScene_Ending)
} S;

void Video_SetStereo(bool mode_3d, bool on);  // video_3ds.c
static void BuildShiftTables(void);
static void BuildSpriteRules(void);

#ifdef SMW3DS_TEST_STEREO
static int g_test_eye = -1;  // 0 left, 1 right, 2 off (-1: test_stereo.txt not read yet)
static float g_test_slider = 1.0f;  // the slider position it fakes

int Stereo_TestEye(void) {
  return g_test_eye;
}
#endif

void Stereo_BeginFrame(const uint8_t *ram) {
  float slider = osGet3DSliderState();
#ifdef SMW3DS_TEST_STEREO
  if (g_test_eye < 0) {
    char buf[16] = "";
    FILE *f = fopen(SMW3DS_DATA_DIR "/test_stereo.txt", "r");
    if (f) {
      if (!fgets(buf, sizeof(buf), f))
        buf[0] = 0;
      fclose(f);
    }
    g_test_eye = !strncmp(buf, "right", 5) ? 1 : !strncmp(buf, "left", 4) ? 0 : 2;
    // "left:0.6": that slider position instead of the top (TEST_STEREO=right:0.6).
    const char *colon = strchr(buf, ':');
    g_test_slider = colon ? strtof(colon + 1, NULL) : 1.0f;
  }
  slider = g_test_eye == 2 ? 0.0f : g_test_slider;
#endif
  S.factor = slider;
  S.active = g_settings.stereo && S.factor > 0.0f;
  S.ram = ram;
  uint8_t mode = ram[0x100];  // misc_game_mode
  // 0x0D-0x0E: overworld fade-in, overworld.
  // 0x0B, 0x0F, 0x10: fading out (to the overworld: a level's exit, a map pipe or star;
  // to a level: from the map, or a door or pipe into another room) - still the scene
  // that was there, so it keeps its depths until it's black.
  // 0x11-0x14: loading, preparing, fading into and playing a level.
  // 0x19-0x1B with $13C6 1-7: the cutscene after a castle's boss.
  // 0x02: the fade out of the title demo (also of Nintendo Presents, then Other).
  // 0x03-0x0A: the title screen: its demo level (0x0C7, LoadLevel at 0x03) played under
  // the border (0x07), then file, erase and player select over the frozen level: level
  // rules, everything kTitleBack further back, BG3 (border, logo, texts) at the screen.
  static Scene last_scene = kScene_Other;
  static bool last_title;
  uint8_t cutscene = ram[0x13C6];  // misc_currently_active_boss_end_cutscene
  bool fading_out = mode == 0x02 || mode == 0x0B || mode == 0x0F || mode == 0x10;
  S.title = (mode >= 0x03 && mode <= 0x0A) || (fading_out && last_title);
  if (fading_out)
    S.scene = last_scene;
  else if (S.title)
    S.scene = kScene_Level;
  else if (mode >= 0x0D && mode <= 0x0E)
    S.scene = kScene_Overworld;
  else if (mode >= 0x11 && mode <= 0x14)
    S.scene = kScene_Level;
  else if (mode >= 0x19 && mode <= 0x1B && cutscene >= 1 && cutscene <= 7)
    S.scene = kScene_Cutscene;
  else if ((mode >= 0x19 && mode <= 0x1C && cutscene == 8) || (mode >= 0x1D && mode <= 0x29)) {
    // The ending: the cinema (cutscene 8; 0x1C its fade-out), then game modes that only
    // the ending uses. The roll call counts its screens in $1DE9 (counter_enemy_rollcall_
    // screen, from 0 at its first fade-in; still 12 during THE END).
    S.scene = kScene_Ending;
    S.ending = mode <= 0x1C ? kEnding_Cinema : mode <= 0x20 ? kEnding_YoshisHouse :
               mode >= 0x27 ? kEnding_TheEnd :
               ram[0x1DE9] == 12 ? kEnding_Bowsers : kEnding_Rollcall;
  } else
    S.scene = kScene_Other;
  last_scene = S.scene, last_title = S.title;
  S.translevel = ram[0x13BF];  // ow_level_number_lo
  // Level modes that load only layer 1 (LoadLevel in smw_05.c), and the boss rooms.
  uint8_t level_mode = ram[0x1925] & 0x1F;  // misc_level_mode_setting
  S.level_mode = level_mode;
  // Which room or map is on screen (Stereo_SceneKey): in a level its translevel and level
  // mode, on the overworld the submap (not the translevel: it follows Mario's tile).
  S.scene_key = S.scene | S.title << 3 |
                (S.scene == kScene_Overworld ? ram[0x1F11 + (ram[0x0DB3] & 1)] << 8 :  // ow_players_map
                                               S.translevel << 8 | level_mode << 16);
  static const uint32_t kLayer1Only = 1u << 0 | 1u << 10 | 1u << 12 | 1u << 13 | 1u << 14 |
                                      1u << 17 | 1u << 30 | 1u << 9 | 1u << 11 | 1u << 16;
  S.layer2_level = !(kLayer1Only >> level_mode & 1);
  S.wings = ram[0x1410] >= 2;            // flag_display_yoshis_wings
  // Block lookups: in a level after loading (0x13 fade-in, 0x14) and while it fades out
  // (its level data stays until the next one loads), not in boss rooms.
  S.blocks = (mode == 0x13 || mode == 0x14 || S.title || (fading_out && S.scene == kScene_Level)) &&
             level_mode != 9 && level_mode != 11 && level_mode != 16;
  S.vertical = ram[0x5B] & 1;            // misc_level_layout_flags: layer 1 vertical
  S.arena = S.scene == kScene_Level && level_mode == 0x0B;
  S.kid_room = S.scene == kScene_Level && level_mode == 0x09;
  S.bowser = S.scene == kScene_Level && level_mode == 0x10;
  S.reznor = S.scene == kScene_Level && level_mode == 0x09 && ram[0x13FC] == 4;  // misc_currently_active_boss
  uint8_t tileset = ram[0x1931];         // misc_level_tileset_setting: 1, 0x0B = castle
  S.tileset = tileset;
  // The entrance scene of the castles and fortresses (all 13 the same): player state 0x0A
  // (PlayerState0A_NoYoshiCutscene) in the castle tileset; the ghost houses' (tileset 5)
  // and the Star Road rooms' (tileset 6) have no gate.
  S.castle_entrance = S.scene == kScene_Level && ram[0x71] == 0x0A && tileset == 0x01;
  // Decorations: not in the castle tilesets (their 0x49-0x6D are walls), except the
  // castle entrance scene's bush (the same blocks as other bushes; tileset 1 rooms use
  // only 0x6A-0x6D of that range).
  S.decor = (tileset != 0x01 && tileset != 0x0B) || S.castle_entrance;
  // 0x73-0x79: small bushes in tilesets 0 and 7. Elsewhere the play layer: the checkered
  // bodies of mushroom-style platforms (tilesets 6, 8), except in
  // Yoshi's Island 4 (level 0x102, translevel 0x26: one step behind, which looks better
  // there) and Valley of Bowser 3 (level 0x113, translevel 0x37, tileset 6: its blue
  // diamond-pattern platform bodies, the same blocks), the bonus game
  // room's corners (tileset 4), rails (below).
  S.decor_73 = (tileset == 0x00 || tileset == 0x07) ? kDecor :
               (tileset == 0x08 && S.translevel == 0x26) ||
               (tileset == 0x06 && S.translevel == 0x37) ? kStep : 0;
  // Rails: page 0 blocks 0x76-0x99 in the rope tilesets 2, 6, 8 (one map16 group,
  // kInitializeMap16Pointers_TilesetMap16Ptrs); in the castle tileset only the dotted
  // lines 0x90-0x93 (Wendy's Castle, Forest Fortress); elsewhere those numbers are
  // bushes, pillars, plants (all 512 levels checked, 2026-11-16).
  bool rope = tileset == 0x02 || tileset == 0x06 || tileset == 0x08;
  S.rail_lo = rope ? 0x76 : tileset == 0x01 ? 0x90 : 1;
  S.rail_hi = rope ? 0x99 : tileset == 0x01 ? 0x93 : 0;
  // See-through enemies behind the play layer: in the ghost houses (level modes 0x0C,
  // 0x0D), not in the Sunken Ghost Ship (translevel 0x18), whose rooms make Yoshi and
  // every enemy see-through.
  S.see_through = (level_mode == 0x0C || level_mode == 0x0D) && S.translevel != 0x18;
  // Iggy's Castle's first room (0x101; tileset 1, level mode 0x00 like its room after the
  // midway door, so told apart by its sprite list, $CE-$D0 = $07:C66F): everything one
  // fence step towards the viewer, so the climbing fences are at the screen and the play
  // layer comes out of it.
  uint32_t sprite_list = ram[0xCE] | ram[0xCF] << 8 | ram[0xD0] << 16;
  S.shift = S.scene == kScene_Level && tileset == 0x01 && sprite_list == 0x07C66F ? -kFence : 0;
  if (S.title)
    S.shift = kTitleBack;
  S.blocks_shown = S.blocks_found, S.blocks_found = 0;
  S.layer1_x = ram[0x1A] | ram[0x1B] << 8;  // mirror_current_layer1_xpos
  S.layer1_y = ram[0x1C] | ram[0x1D] << 8;
  if (S.active)
    BuildShiftTables();
  if (S.active)
    BuildSpriteRules();
  Video_SetStereo(g_settings.stereo, S.active);  // (3D mode while the setting is on: the 3D LED)
}

bool Stereo_Active(void) {
  return S.active;
}

void Stereo_BandDepths(uint8_t main, uint8_t sub, bool mode7, int m7_step, StereoDepths *out) {
  int8_t *d = out->d;
  memset(d, 0, kStereo_Classes);
  out->background = 0;
  if (S.scene == kScene_Overworld) {
    d[kStereo_Bg1] = d[kStereo_Bg2] = kOwMap;
    return;
  }
  if (S.scene == kScene_Cutscene) {
    // BG1 the castle, BG2 priority 1 the floor and the black border (only the part inside
    // the picture moves: Stereo_LayerWindow), BG2 priority 0 the mountains and
    // clouds, BG3 the text.
    d[kStereo_Bg1] = d[kStereo_Bg2Top] = kScene;
    d[kStereo_Bg2] = kSceneBack;
    // (No depth cues: the cutscenes after a boss aren't dimmed or blurred.)
    return;
  }
  if (mode7) {
    // The layer's texel step per screen pixel: 256 at its normal size, more when it's
    // drawn smaller (further away).
    // Only Bowser comes out of the screen when he grows and goes far back when he
    // shrinks; the other bosses (growing and shrinking as they're defeated) stay between
    // their plane and the room's background (kFar - kStep: the Koopa kid rooms' wall), or
    // Mario in front of a growing boss and a boss behind the wall look wrong.
    float depth = kMode7Scale * log2f((m7_step > 0 ? m7_step : 256) / 256.0f);
    int base = S.arena ? kArena : S.reznor ? kReznorWheel : 0;
    int dd = (int)lroundf(depth) + base;
    if (S.bowser)
      dd = dd < kMode7Min ? kMode7Min : dd > kMode7Max ? kMode7Max : dd;
    else
      dd = dd < base ? base : dd > kBossMax ? kBossMax : dd;
    d[kStereo_Bg1] = dd;
  }
  d[kStereo_Bg2] = d[kStereo_Bg2Top] = (S.layer2_level && (main & 2)) ? 0 : kFar;
  // BG3 priority 0 (kStereo_Bg3) is the layer 3 background, unless BG3 is the only BG
  // layer on the main screen or the band has no BG1 and BG2 (text screens).
  bool bg3_front = (main & 7) == 4 || !((main | sub) & 3);
  d[kStereo_Bg3] = bg3_front ? 0 : kFarthest;
  if (S.title)  // the border and the texts (all BG3 priority 1) at the screen
    d[kStereo_Bg3] = d[kStereo_Bg3Top] = -S.shift;
  // Sprites carry their own shifts (S.shift included) into the OBJ texture, which is
  // then drawn unshifted (else the shift counts twice: sprites behind the title's ground).
  d[kStereo_Obj] = -S.shift;
  // Depth cues (Stereo_CueLevel): the backgrounds. BG2 when it isn't level geometry, BG3
  // priority 0 when it's the layer 3 background (not the title's BG3: border, logo,
  // texts); nothing in mode 7 and in Iggy's and Larry's arena.
  if (!mode7 && !S.arena) {
    if (!(S.layer2_level && (main & 2)))
      out->background |= 1 << kStereo_Bg2 | 1 << kStereo_Bg2Top;
    if (!bg3_front && !S.title)
      out->background |= 1 << kStereo_Bg3;
  }
  if (S.scene == kScene_Ending && S.ending != kEnding_YoshisHouse) {
    // The text is BG3 priority 1 everywhere in the ending (ppu_check dumps):
    // the staff credits, the roll call's names, THE END's big letters. (Yoshi's
    // House shows no BG3.)
    d[kStereo_Bg3] = d[kStereo_Bg3Top] = S.ending == kEnding_Bowsers ? 0 : kEndingText;
    out->background &= ~(1 << kStereo_Bg3);
  }
  // The cinema and Yoshi's House: no depth cues, as in the castle cutscenes. The cinema's
  // picture is BG2 inside a black border that is BG2 too, and the haze (the background's
  // most common color) flipped between that black and the picture's beige: the border
  // went grey for seconds at a time, the picture dimmed toward black the rest.
  // Yoshi's House opens with the same letterbox (blue-grey in 3D).
  if (S.scene == kScene_Ending && (S.ending == kEnding_Cinema || S.ending == kEnding_YoshisHouse))
    out->background = 0;
  if (S.scene == kScene_Level) {
    for (size_t i = 0; i < sizeof(kOverrides) / sizeof(kOverrides[0]); i++) {
      const StereoOverride *o = &kOverrides[i];
      if (o->translevel != S.translevel || o->level_mode != S.level_mode)
        continue;
      for (int c = 0; c < kStereo_Classes; c++)
        if (o->mask >> c & 1)
          d[c] = o->depth;
    }
  }
}

// The normal sprite (slot) a wing tile belongs to: the active one nearest to it, within
// 32 pixels; -1 if none. Wings are drawn by their sprite into its own OAM area, but
// spr_oamindex ($15EA) isn't always its base at the end of the frame (the Paragoomba
// adds 4), so this goes by position.
static int WingOwner(const StereoSprite *s) {
  const uint8_t *ram = S.ram;
  int cx = s->x + s->size / 2, cy = s->y + s->size / 2, best = -1, best_d = 32;
  for (int k = 0; k < 12; k++) {
    if (!ram[0x14C8 + k])  // spr_current_status
      continue;
    int sx = (ram[0xE4 + k] | ram[0x14E0 + k] << 8) - S.layer1_x + 8;  // spr_xpos
    int sy = (ram[0xD8 + k] | ram[0x14D4 + k] << 8) - S.layer1_y + 8;  // spr_ypos
    int d = abs((int16_t)(cx - sx)) + abs((int16_t)(cy - sy));
    if (d < best_d)
      best = k, best_d = d;
  }
  return best;
}

static void BlocksUnder(const StereoSprite *s, bool *net, bool *solid, bool *filled);

// Wings, by the sprite they belong to: a flying block's at the block (play layer), a
// Paragoomba's far wing behind it, the rest (Yoshi's, Parakoopas', the near one)
// slightly in front.
static int WingDepth(const StereoSprite *s) {
  int k = WingOwner(s);
  if (k < 0)
    return kWings;
  uint8_t id = S.ram[0x9E + k];  // spr_spriteid
  if (id == 0x83 || id == 0x84)  // flying ? blocks (Spr083_LeftFlyingBlock)
    return 0;
  if (id == 0x10) {  // Paragoomba (Spr010_ParaGoomba_GoombaWingDraw)
    // Its two wings: the far one (drawn after the body) is on its right when it faces
    // right ($157C = 0), on its left when it faces left.
    int sx = (S.ram[0xE4 + k] | S.ram[0x14E0 + k] << 8) - S.layer1_x + 8;
    bool right = s->x + s->size / 2 > sx;
    bool facing_right = S.ram[0x157C + k] == 0;  // spr_table157c
    if (right != facing_right)
      return kWings;
    // Behind it, except over a wall or ground (anything but empty, as the see-through
    // Boos): it's drawn in front of it, so there it stays at the play layer.
    bool net, solid, filled;
    BlocksUnder(s, &net, &solid, &filled);
    return filled ? 0 : kWingsBack;
  }
  return kWings;
}

// What's under a sprite: any climbable block, any solid (page 1) block, any block that
// isn't empty (air 0x025, coins 0x02B): e.g. a ghost house wall's inside, page 0 block
// 0x092 within its solid border (Donut Ghost House).
static void BlocksUnder(const StereoSprite *s, bool *net, bool *solid, bool *filled) {
  *net = *solid = *filled = false;
  if (!(S.blocks && S.scene == kScene_Level))
    return;
  int x0 = s->x + S.layer1_x, y0 = s->y + 1 + S.layer1_y;
  for (int dy = 0; dy < s->size; dy += 8) {
    for (int dx = 0; dx < s->size; dx += 8) {
      int b = Stereo_Bg1Block(x0 + dx + 4, y0 + dy + 4);
      *net |= b >= 0x06 && b <= 0x1C;
      *solid |= b >= 0x100;
      *filled |= b >= 0 && b != 0x25 && b != 0x2B;
    }
  }
}

// Sprites with a depth of their own by what they are (the game's sprite number), per OAM
// entry: once a frame from the sprite slots (BuildSpriteRules), kNoRule for the others.
// A normal sprite draws its tiles from OAM entry 64 + spr_oamindex ($15EA) / 4 on (the
// $0300 half of the OAM buffer, `oam[64]` in the draw routines).
enum { kNoRule = -128 };
static int8_t g_obj_rule[128];

static void SetSpriteRule(int entry, int n, int depth) {
  for (int i = entry; i < entry + n && i < 128; i++)
    g_obj_rule[i] = (int8_t)depth;
}

static void BuildSpriteRules(void) {
  const uint8_t *ram = S.ram;
  memset(g_obj_rule, (uint8_t)kNoRule, sizeof(g_obj_rule));
  if (S.scene == kScene_Overworld) {
    // The 2-player lives exchange window (OwPrompt03_OverworldLifeExchanger, prompt $1B87 =
    // 3) draws Mario and Luigi into OAM entries 39 and 40: at the window's depth (BG3, the
    // screen plane), not the map's.
    if (ram[0x1B87] == 3)  // pointer_display_overworld_prompt
      SetSpriteRule(39, 2, 0);
    return;
  }
  if (S.scene != kScene_Level || S.title)
    return;
  for (int k = 0; k < 12; k++) {
    if (!ram[0x14C8 + k])  // spr_current_status
      continue;
    int entry = 64 + ram[0x15EA + k] / 4;  // spr_oamindex
    switch (ram[0x9E + k]) {  // spr_spriteid
    case 0x79:
      // The vine's head (Spr079_VineHead): priority 1 (behind BG1) while it rises out of its
      // block, and from 16 px up that's over the vine tile it lays down, which made it
      // "behind a net" (kBehindNet) for a few frames; at the play layer all the time, as
      // after its first tile.
      SetSpriteRule(entry, 1, 0);
      break;
    case 0xC5: {
      // The Big Boo boss (Spr0C5_BigBooBoss, 20 tiles, NormalSpriteBooDraw): deeper as it
      // fades out, by its palette step $190B (sprites_big_boo_boss_palette_index: 0
      // invisible .. 7 solid, a step per 8 frames), back at the play layer when solid.
      // Hurt and dying it's solid (7).
      int step = ram[0x190B] > 7 ? 7 : ram[0x190B];
      SetSpriteRule(entry, 20, (kBigBooFaded * (7 - step) * 2 + 7) / 14);
      break;
    }
    }
  }
}

int Stereo_SpriteDepth(const StereoSprite *s, bool *background) {
  *background = false;
  if (!S.active)
    return 0;
  if (g_obj_rule[s->oam_index & 127] != kNoRule)
    return g_obj_rule[s->oam_index & 127];
  if (S.scene == kScene_Overworld)  // on the map, except in the border's top part
    return (s->y < kOwBorderRows || s->y >= 224) ? 0 : kOwMap;
  if (S.scene == kScene_Cutscene)
    return kScene;
  if (S.scene == kScene_Ending) {
    // THANK YOU (DrawEndingThankYou_0CA183, also while it slides in): 16x16 sprites in OAM
    // 84-99, palette 2, second table, tiles kDrawEndingThankYou_Tiles; not the banner
    // around it nor anything else in Yoshi's House.
    if (S.ending == kEnding_YoshisHouse && s->oam_index >= 84 && s->oam_index <= 99 &&
        s->pal == 2 && s->tile >= 0x100) {
      static const uint8_t kThankYouTiles[] = { 0x26, 0x28, 0x2A, 0x2C, 0x46, 0x48, 0x4A, 0x4C,
                                                0x60, 0x62, 0x64, 0x66, 0x6A, 0x6C, 0x6E, 0x0A };
      for (size_t i = 0; i < sizeof(kThankYouTiles); i++)
        if ((s->tile & 0xFF) == kThankYouTiles[i])
          return kEndingThankYou;
    }
    if (S.ending == kEnding_Bowsers)  // the Koopalings, Bowser and his clown car
      return kEndingBowsers;
    if (S.ending == kEnding_TheEnd)   // Mario, Luigi and Peach (DrawingTheEndMarioLuigiAndPeach)
      return kEndingTrio;
  }
  // The castle entrance's wooden gate (DrawBigCastleGate: 12 sprites, tile 0x1A5, palette
  // 0) slightly behind the stone walls around it.
  if (S.castle_entrance && s->tile == 0x1A5 && s->pal == 0)
    return kCastleGate;
  // Wings: DrawWingTiles (Parakoopas, flying blocks, ...), the Paragoomba's and Yoshi's:
  // tile 0x5D (8x8) or 0xC6 (16x16), palette 3, first tile table.
  if (s->pal == 3 && (s->tile == 0x5D || s->tile == 0xC6))
    return WingDepth(s) + (S.arena ? kArena : 0);
  // Sparkles: minor extended sprite 5 (star power, goal sphere, ...),
  // 8x8 tiles 0x6D, 0x6C, 0x5C, palette 3.
  if (s->pal == 3 && s->size == 8 && (s->tile == 0x6C || s->tile == 0x6D || s->tile == 0x5C))
    return kSparkles + (S.arena ? kArena : 0);
  // Bowser's room: the castle roof Mario stands on (Spr0A0_ActivateBowserBattle_DrawCastleRoof:
  // 16x16 tiles 0x103/0x108, palette 6, also after the battle) a bit in front of the play
  // layer; after a hit (Spr0A0_ActivateBowserBattle_03AF59) the tear out
  // of the clown car (8x8 tile 0x149, palette 3) and the stars over his head (8x8 tile
  // 0x159, palette 2) as close as the wings and sparkles. No other
  // sprite in the room uses these (OAM of a whole fight on PC; Peach's fireworks use 8x8
  // 0x103 in every palette).
  if (S.bowser && s->size == 16 && s->pal == 6 && (s->tile == 0x103 || s->tile == 0x108))
    return kBowserFloor;
  if (S.bowser && s->size == 8 &&
      ((s->tile == 0x149 && s->pal == 3) || (s->tile == 0x159 && s->pal == 2)))
    return kBowserHurt;
  if (S.arena)  // Iggy's and Larry's rooms: everything with the arena, the lava in front
    return (s->tile >= 0x168 && s->tile <= 0x16F) ? kArenaLava : kArena;
  if (s->prio == 0 && !(S.bowser && s->mode7)) {
    // Behind every layer: a castle's background flames (just in front of the
    // background). In the Koopa kid rooms only their background is (the wall drawn
    // with sprites, GameMode14_InLevel_02827D: palette 6, second table, the tiles of
    // kGameMode14_InLevel_DATA_028226); Morton's and Roy's falling pillars and Ludwig's
    // fireballs are priority 0 too and stay at the play layer. In Bowser's room
    // everything is priority 0 while he's close (Spr0A0_ActivateBowserBattle_Sub), so it
    // stays at 0 there.
    // Ludwig's candles (palette 4: 0x1E8/0x1EA) a little in front of the wall, like a
    // castle's background flames.
    if (S.kid_room && s->pal == 4 && (s->tile == 0x1E8 || s->tile == 0x1EA)) {
      *background = true;
      return kFar - 2 * kStep;
    }
    if (S.kid_room) {
      static const uint8_t kRoomTiles[] = { 0xA4, 0xC0, 0xC2, 0xC4, 0xC8, 0xCA, 0xCC, 0xCE,
                                            0xE0, 0xE2, 0xE4, 0xE8, 0xEE };
      bool wall = false;
      if (s->pal == 6 && s->tile >= 0x100)
        for (size_t i = 0; i < sizeof(kRoomTiles); i++)
          wall |= (s->tile & 0xFF) == kRoomTiles[i];
      *background = wall;
      return wall ? kFar - kStep : 0;
    }
    // Elsewhere only the castles' background candle flames (cluster sprite 5: palette 4,
    // 16x16 tiles 0x1E2/0x1E4). Other priority 0 sprites slide out from behind the
    // level and belong to the play layer: Larry's Castle's and Chocolate Fortress's
    // wooden stakes (0xAC/0xAD), Blargg out of the lava, the grinders.
    if (s->pal == 4 && (s->tile == 0x1E2 || s->tile == 0x1E4)) {
      *background = true;
      return (S.layer2_level ? kFarthest : kFar) - kStep;
    }
    return 0;
  }
  bool net, solid, filled;
  BlocksUnder(s, &net, &solid, &filled);
  // Priority 1 is behind BG1: behind a net (then further back than the net), or entering
  // a pipe, a piranha plant in its pipe, an item rising out of a block (play layer).
  if (s->prio == 1 && net)
    return kBehindNet;
  // See-through enemies (ghost houses' Boos) behind the play layer, except over a wall
  // (anywhere inside it, not only its solid border). Only the level's own sprite graphics (second table, tiles 0x100 and up: the
  // Boos are 0x18C-0x1AE): items and the item box's item come from the always-loaded
  // first table and are see-through in those rooms too, but belong to the play layer.
  // Except the big green gas bubbles (sprite 0x90, Spr090_GreenGasBubble_Draw: one 64x64
  // bubble of 16 tiles 0x180-0x186 / 0x1A0-0x1A6, palette 5) in the Valley and Vanilla
  // Ghost Houses: they float over the ledges Mario walks on, and tile by tile they'd tear
  // apart there; whole at the play layer.
  if (S.see_through && s->pal == 5 && (s->tile & ~0x26) == 0x180)
    return 0;
  if (S.see_through && s->translucent && s->tile >= 0x100 && !filled)
    return kTranslucent;
  return 0;
}

bool Stereo_HasBlockDepths(void) {
  return S.active && S.blocks && S.scene == kScene_Level;
}

bool Stereo_LayerWindow(int layer, int prio, int *x0, int *y0, int *x1, int *y1,
                        int *in_depth, int *out_depth) {
  if (!S.active || prio != 1)
    return false;
  if (layer == 1 && S.scene == kScene_Cutscene) {
    // The castle cutscenes' picture inside the black border (BG2, measured with
    // ppu_check): the floor at its depth, the border outside at the screen.
    *x0 = 32, *y0 = 23, *x1 = 224, *y1 = 136;
    *in_depth = kStereoBandDepth, *out_depth = -S.shift;
    return true;
  }
  if (layer == 2 && S.title) {
    // The title's logo: BG3 priority 1 like the border and the texts, alone in this
    // rectangle in every title mode (rows 4 and 14, columns 2 and 29 empty around it; its
    // pixels are x 24-231). The rectangle is on the screen, and the logo moves inside it:
    // 4 px in from the border's columns (x 16, 240), so the shifted layer never brings
    // border pixels in (they showed twice at the edges).
    *x0 = 20, *y0 = 32, *x1 = 236, *y1 = 116;
    *in_depth = kTitleLogo - S.shift, *out_depth = kStereoBandDepth;
    return true;
  }
  if (layer == 2 && S.scene == kScene_Level && !S.title && S.tileset == 0x09 &&
      S.ram[0x1BE3] == 3 && !S.ram[0x13D5]) {
    // The tiny decorative fish: layer 3 image 3 of the underwater tileset 9
    // (misc_level_layer3_settings $1BE3; kLayer3ImagePtrs entry 29, used by no other
    // tileset), in Soda Lake 0x011, Star World 2 0x130 and 0x1C1 (all 512 levels checked).
    // BG3 tile 0x19F, palettes 2 and 6, priority 1 (on top of
    // everything, with color math), drifting with layer 3's scroll; the rest of that
    // tilemap is the empty tile 0x0FC. Below the status bar (BG3 priority 1 too) they come
    // a little out of the screen. Not while layer 3 holds a message box's text or COURSE
    // CLEAR (flag_disable_layer3_scroll $13D5).
    *x0 = -1024, *y0 = kStatusBarRows, *x1 = 2048, *y1 = 1024;
    *in_depth = kBgFish, *out_depth = kStereoBandDepth;
    return true;
  }
  return false;
}

int Stereo_Bg1Block(int lx, int ly) {
  // The block number at level pixel (lx, ly) of layer 1, from the level data in RAM (the
  // layouts of kLevelDataLayoutTables_Layer1LoPtrs, smw_05.c): low bytes at $7E:C800,
  // high bytes 64 KB above. -1 outside the level.
  if (lx < 0 || ly < 0)
    return -1;
  int bx = lx >> 4, by = ly >> 4;
  uint32_t off;
  if (S.vertical) {
    if (bx >= 32 || by >= 14 * 16)
      return -1;
    off = 0xC800 + (by >> 4) * 0x200 + (bx >> 4) * 0x100 + (by & 15) * 16 + (bx & 15);
  } else {
    if (by >= 27 || bx >= 32 * 16)
      return -1;
    off = 0xC800 + (bx >> 4) * 0x1B0 + by * 16 + (bx & 15);
  }
  if (off >= 0x10000)
    return -1;
  return S.ram[off] | S.ram[off + 0x10000] << 8;
}

int Stereo_Bg1BlockDepth(int lx, int ly) {
  // Climbable = what the player's block code climbs on (RunPlayerBlockCode_00F2C9): page
  // 0 blocks 0x06 (vine) to 0x1C (nets). Berries (0x45-0x47) are in the bushes: drawn
  // with them, and their own pixels again at the play layer (kStereoBerry).
  int b = Stereo_Bg1Block(lx, ly);
  int depth = 0;
  if (b >= S.rail_lo && b <= S.rail_hi)
    depth = kRail;
  else if (b == 0x06)
    depth = kVine;
  else if (b >= 0x07 && b <= 0x1C)
    depth = kFence;
  else if (S.tileset == 0x0C && ((b >= 0xB9 && b <= 0xBE) || (b >= 0x10B && b <= 0x10D)))
    // Forest of Illusion (tileset 0x0C, levels 0x11E, 0x123, 0x126): tree trunks drawn
    // with BG1 priority 1, over Mario (thick 0xB9-0xBC, thin 0xBD/0xBE; 0x10B-0x10D are
    // their solid ground pieces) in front of the play layer; the ones he passes in front
    // of (priority 0: thin 0xBF/0xC0, branches 0xC1/0xC2) behind it.
    // Only this tileset has trunks there (every level in use checked, 2026-11-19).
    depth = kStereoFront | kTrunkFront;
  else if (S.tileset == 0x0C && b >= 0xBF && b <= 0xC2)
    depth = kTrunk;
  else if (S.tileset == 0x05 && (b == 0x78 || b == 0x79 || b == 0x82 || b == 0x83 ||
                                  (b >= 0x8C && b <= 0x91)))
    // Ghost houses (tileset 5): the columns under the floors (0x78 top, 0x79), the wooden
    // pillars and beams (0x83, 0x82) behind the play layer, like the bushes,
    // and the cobwebs in the corners with them (0x8C-0x8E, mirrored
    // 0x8F-0x91; BG1 priority 0 like the columns). The balconies'
    // railings (0x88-0x8B) stay at the play layer, and so does the brick
    // fill (0x92). Other tilesets' 0x78-0x91 are bushes, rails, ground.
    // The Forest Ghost House's first room (0x11D, translevel 0x41, mode 0x01) has its
    // BG2 background only kStep behind (kOverrides), so there its columns under the floor
    // (and the cobweb between them) are at the play layer instead of behind the background.
    depth = S.translevel == 0x41 && S.level_mode == 0x01 ? 0 : kGhostColumn;
  else if (S.tileset == 0x05 && S.translevel == 0x18 && b >= 0x92 && b <= 0x9F)
    // The Sunken Ghost Ship's Boo room (0x0F8, its second room): low brick walls between
    // the pillars (fill 0x92, edges 0x93-0x96; BG1 priority 0, Mario walks in front) with
    // the pillars' depth. Only there: the other ghost houses' rooms
    // that use the fill have it as a whole wall past the room's end wall (15 x 27 blocks
    // in 0x0EC, 0x1D9, ...), left at the play layer like that wall (every level, 2026-11-20).
    depth = kGhostColumn;
  else if (S.decor && b == 0x49)
    // The bushes' green fill, and also what an eaten berry leaves behind (GenerateTile
    // 4, kGenericPage00Tile_Map16Page00TileLo), in a bush or in Forest of Illusion's
    // tree canopy (at the play layer): decoration only as part of a bush.
    depth = kDecor | kStereoNearDecor;
  else if (S.decor && b >= 0x4A && b <= 0x69)
    // (Not 0x6A-0x6D: the switch palace blocks' dotted outlines, green 0x6A, yellow 0x6B,
    // blue 0x6C, red 0x6D, while their palace isn't pressed: ExtObj8E_YellowSwitchBlock,
    // GrassObj32_BlueSwitchBlocks. They mark where solid blocks come, so they stay at the
    // play layer with the blocks around them; behind it, the backfill strip next to a
    // solid neighbour drew their outline a second time.)
    depth = kDecor;
  else if (S.decor && b >= 0x73 && b <= 0x79)  // tileset-specific (S.decor_73)
    depth = S.decor_73;
  else if (S.decor && b >= 0x45 && b <= 0x47)
    depth = kDecor | kStereoBerry;
  else if (b >= 0x00 && b <= 0x03 && (S.vertical || (lx >> 8) < S.ram[0x5D]))
    // Water drawn as level blocks (surface 0x000/0x001 over body 0x002/0x003, in every
    // tileset that has them: what RunPlayerBlockCode_00F2C2 swims in, page 0 below 4;
    // 0x004/0x005 are lava) a bit behind the play layer, so Mario and the fish swim in
    // front of it. Not the underwater levels' water (no blocks: the
    // whole level, $85) nor tides (BG3). All 512 levels: only in tilesets 0, 1, 3, 0x0B,
    // never with color math on BG1. Not past the level's last
    // screen ($5D, misc_screens_in_lvl): a few levels leave zeros (0x000) there.
    depth = kWater;
  S.blocks_found += depth != 0;
  return depth;
}

int Stereo_Bg1BlockSplit(int b) {
  // Forest of Illusion (tileset 0x0C): the canopy's blocks above the thin trunks Mario
  // passes in front of (0xB2: trunk at the left, the leaves' edge curving down over its
  // right; 0xB7 the mirror; only ever above 0xC0 in 0x11E, 0x123, 0x126): the trunk part
  // at the trunks' depth, the leaves at the play layer.
  return S.tileset == 0x0C && (b == 0xB2 || b == 0xB7) ? kTrunk : 0;
}

int Stereo_Bg1BlockEdge(int b, int *side) {
  // Forest of Illusion: the canopy's bump ends 0xB6 (outline down its right column's top
  // rows) and 0xB1 (its left), where they meet a thin trunk Mario passes in front of (e.g.
  // FoI1 0x11E level px 2848, 256 beside the trunk at 2864 under junction 0xB7). Whether
  // the trunk is really there, the renderer checks (BuildBlockDepths).
  if (S.tileset != 0x0C || (b != 0xB6 && b != 0xB1))
    return 0;
  *side = b == 0xB6 ? 1 : -1;
  return kTrunk;
}

void Stereo_Layer1Position(int *x, int *y) {
  *x = S.layer1_x, *y = S.layer1_y;
}

static int EyeShiftCompute(int depth, int eye) {
  depth += S.shift;
  if (!S.active || depth == 0)
    return 0;
  // Total disparity D, split between the eyes: behind the screen (D > 0) the left eye's
  // picture moves left and the right eye's right; in front of it, the other way.
  int total = (int)lroundf(depth * S.factor);
  int left = -(total / 2), shift = eye == 0 ? left : total + left;
  return shift < -kStereoMaxShift ? -kStereoMaxShift : shift > kStereoMaxShift ? kStereoMaxShift : shift;
}

static int CueLevelCompute(int depth) {
  if (!S.active)
    return 0;
  int level = (int)lroundf((depth + S.shift) * S.factor * kStereoCueMax / kFarthest);
  return level < 0 ? 0 : level > kStereoCueMax ? kStereoCueMax : level;
}

// Both per depth -128..127, once a frame (Stereo_BeginFrame): the renderer asks per band,
// layer class and eye, hundreds of times a frame with a band per line (the Old 3DS's
// CPU, 2026-11-17).
static int8_t g_shift_tab[2][256];
static uint8_t g_cue_tab[256];

static void BuildShiftTables(void) {
  for (int i = 0; i < 256; i++) {
    int depth = (int8_t)i;
    g_shift_tab[0][i] = (int8_t)EyeShiftCompute(depth, 0);
    g_shift_tab[1][i] = (int8_t)EyeShiftCompute(depth, 1);
    g_cue_tab[i] = (uint8_t)CueLevelCompute(depth);
  }
}

int Stereo_EyeShift(int depth, int eye) {
  if (!S.active)
    return 0;
  if (depth < -128 || depth > 127)
    return EyeShiftCompute(depth, eye);
  return g_shift_tab[eye != 0][(uint8_t)depth];
}

// Depth cues: proportional to the depth as it appears (the room's shift and the slider
// included), kStereoCueMax at kFarthest with the slider all the way up.
int Stereo_CueLevel(int depth) {
  if (!S.active)
    return 0;
  if (depth < -128 || depth > 127)
    return CueLevelCompute(depth);
  return g_cue_tab[(uint8_t)depth];
}

uint32_t Stereo_SceneKey(void) {
  return S.scene_key;
}

bool Stereo_HazeHeld(void) {
  // The Sunken Ghost Ship (translevel 0x18): its boo room's swarm fades the background's
  // color math (see UpdateHaze in gpu_ppu.c).
  return S.scene == kScene_Level && S.translevel == 0x18;
}

bool Stereo_DimOn(void) {
  return S.active && g_settings.depth_dim;
}

bool Stereo_BlurOn(void) {
  return S.active && g_settings.depth_blur;
}

void Stereo_Describe(char *out, int n) {
  static const char *const kScenes[] = { "", " LEVEL", " MAP", " CUTSCENE", " ENDING" };  // enum Scene
  _Static_assert(sizeof(kScenes) / sizeof(kScenes[0]) == kScene_Ending + 1, "one name per Scene");
  if (!S.active)
    snprintf(out, n, "3D OFF");
  else
    snprintf(out, n, "3D %.2f%s B%d", S.factor, kScenes[S.scene], S.blocks_shown);
}
