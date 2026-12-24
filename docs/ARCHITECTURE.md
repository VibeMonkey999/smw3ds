# Architecture

## How upstream works (what we inherit)

```
main.c loop ──► RtlRunFrame (common_cpu_infra.c)
                  │
                  ├─ game logic: smw_00.c … smw_0d.c  (C translation of the 65816 code)
                  │     reads/writes g_ram[0x20000], writes PPU/DMA registers
                  │
                  ├─ PPU (src/snes/ppu.c)   software renderer → 32-bit pixel buffer
                  └─ audio: smw_spc_player.c (C version of the sound driver)
                            + src/snes/dsp.c (emulated S-DSP) → PCM samples
```

- **Run modes** (`g_runmode` in `common_cpu_infra.c`): `RM_BOTH` also runs the original
  ROM on the bundled 65816 emulator and compares RAM every frame. With no ROM in the
  assets it falls back to `RM_MINE`. **The 3DS always uses `RM_MINE`.**
- SDL is only used in `main.c`, `config.c` and `opengl.c`, so a console port replaces
  those three files and keeps the rest.
- The PPU has widescreen scaffolding inherited from zelda3 (`kPpuExtraLeftRight`,
  `extraLeftCur/Right`, `g_config.extended_aspect_ratio`); `kPpuExtraLeftRight` is `0`
  unless a test build defines `PPU_WIDE` (see "Widescreen").

## 3DS platform layer (`src/platform/3ds/`)

Replaces `main.c`'s SDL parts; the game code and `src/snes/` stay shared.

| Concern | 3DS implementation |
|---|---|
| Main loop / timing | `main_3ds.c`: libctru APT loop, frame pacing on the vblank (citro3d's `C3D_FrameBegin`, `gspWaitForVBlank`) |
| Input | `input_3ds.c`: remappable keys → SNES joypad bits, analog Circle Pad with a dead zone, save-state hotkeys; touch screen for the menu |
| Video | `video_3ds.c`, citro3d: textures + quads on both screens; the bottom screen's menu is drawn by the CPU (`ui_3ds.c`) and shown by the GPU over the LEVEL theme's live background (`bottom_3ds.c`) |
| Audio | `audio_3ds.c`: ndsp, double-buffered at 32 kHz stereo, generated on its own thread and core (see "Threads and cores") |
| Files | Game data (`smw_assets.dat`, optional `luigi_assets.dat`) inside the `.3dsx` / `.cia` (RomFS) when built with `tools/stage-sd.sh --with-rom`, else from `sdmc:/3ds/smw3ds/`, or made on the console from a ROM picked in the ROM picker (the USA game, recognized by its CRC-32, and ROM hacks alike: the built-in converter, `assets_compile.c`; the ROM-free build has no RomFS); that folder also holds `smw.ini` and `saves/` (SRAM, save states; a ROM hack's in `saves/hacks/<name>/`, `saves_3ds.c`), written by a background thread (`bgwrite_3ds.c`) |
| Config | Our own `smw.ini` (`settings_3ds.c`); upstream's `config.c` isn't built (its keys are for PC) |
| CPU speed | `osSetSpeedupEnable(true)` (only has an effect on New 3DS) |

### Bottom-screen menu, settings and save states

- **Drawing** (`ui_3ds.c`, `bottom_3ds.c`): the CPU draws the screen's picture (RGB565,
  in memory) only when something changes. The bottom screen is a citro3d render target
  (double buffered): the changed rectangle is converted into a texture (RGBA5551, the
  key color magenta see-through) and drawn; frames where nothing changed draw nothing
  (citro3d only transfers targets drawn in the frame), and while the game is paused the
  menu's changes go out in frames that only draw the bottom screen. Under the
  see-through pixels: black, or the LEVEL theme's background while playing (below). The
  font is SMW's bold status-bar font (layer 3 file GFX28), decompressed from
  `smw_assets.dat` at start-up, so it comes from your ROM; a few missing glyphs come from the message
  font (GFX2A) or are drawn in code. stdout goes to the debug log once the menu owns the
  screen; error screens take it back (`Ui_ReleaseScreen`).
- **Menu** (`menu_3ds.c`): one page at a time, as a list of rows (choice, slider,
  action, section header, note; six on screen, longer pages scroll). Pages are
  immediate-mode functions that call the row functions in order, in a drawing pass and
  in input passes that deliver one event (left, right, press, slide) to one row. Pages:
  GAME (PLAYER Mario / Luigi, LUIGI LOOK, LUIGI ROM = the ROM picker for the All-Stars
  ROM, HALLOWEEN PALETTE = the Special World look
  once it is beaten, PLAY WITH MENU, WHILE PLAYING, MENU THEME, CHANGE ROM = the ROM picker for
  another game, restarted without restarting the program, RESET GAME, EXIT GAME; with a
  ROM hack loaded, rows it can't use aren't made at all: LUIGI ROM, and LUIGI LOOK
  without the All-Stars data),
  VIDEO (DISPLAY mode, SMOOTHING, 3D, 3D DIMMING, 3D BLUR), SOUND, PAD, SAVE (10 state
  slots, UNDO, hotkeys), CHEATS (`cheats_3ds.c`, see [CHEATS.md](CHEATS.md)), DEBUG
  (timing stats, RENDERER, LIVE); header with L/R page buttons, footer
  with the message line, button hints and HIDE. Four states:
  hidden (game running; the theme's background, or backlight off), peek (game running, text
  only on that background: a message for a few seconds, or permanently the LIVE debug stats),
  live (PLAY WITH MENU option: the menu used by touch while the game runs) and open
  (game paused, music silenced, buttons drive the menu). Up/down move the cursor over
  the selectable rows, left/right and A send events to it, L/R switch pages; a touch on
  a row selects it and sends the event for where it landed (an arrow, a slider's track). Its actions (cheats, state loads) change game RAM between
  frames. While paused, display changes are shown by redrawing the captured frame with
  the CPU renderer. Buttons that close the menu are kept from the game until released.
- **Themes** (`menu_theme_3ds.c`; eleven, LEVEL is the default): colors plus two pictures (320x240 RGB565, in the
  framebuffer's layout) built once when a theme is chosen: the background alone (shown
  while playing, under messages and LIVE stats, unless WHILE PLAYING is SCREEN OFF) and
  the menu's background (the same with its rules, bands and stripes). Drawing the menu
  starts by copying it, and partial redraws restore their rectangle from it
  (`Ui_ClearRect`). WOOD draws the title screen's plank (GFX28 tiles 0x55-0x5A/0x65-0x6A,
  decompressed with the font) in staggered rows. LEVEL renders the level's background
  layer from the PPU state (VRAM tilemap and tiles, CGRAM): BG2, or BG3 (2bpp) in
  levels whose BG2 is part of the level (moving ground: level modes 1, 2, 4, 6, 8, 0x1F).
  Only the part the game shows, scaled to 320x240: the 256x224 picture, or on the
  overworld the map inside its border's black outline (x 17-238, y 41-206), so nothing outside a small
  map shows. It uses the registers of the
  captured frame's middle line (`PpuFast_LoadLineState`), sampled into 2x2 cells and
  scaled back up bilinearly (a slight blur), dimmed to the same average brightness in
  every level, counting how many pixels use
  each CGRAM color; the accent, bar and value colors are picked from those counts
  (saturation, share, brightness). If BG2 is nearly empty (black caves, night skies),
  BG1's colors are counted too (the picture stays BG2); the backdrop counts as shown
  (CGRAM 0 with fixed-color math). While playing it's rebuilt after every transition
  (`Menu_SetGameMode`: title 0x07, level/room loaded 0x14, overworld or another map
  0x0E, after 8 frames) and as the screen comes back from black, in steps (48 rows, the
  colors, 32 columns, at most ~3.3 ms each in Azahar with Old 3DS settings), into the
  picture set that isn't shown; when the menu opens, at once (the game is paused).
  While playing (menu hidden), the GPU draws it **live** instead (`bottom_3ds.c`): the
  same layer from the GPU renderer's own layer textures (`GpuPpu_DrawLayer`, every band
  with its scroll, so parallax and line effects follow the game; the status bar's rows,
  BG3, as the middle band) and per-band backdrop, drawn straight at 160x120 with
  bilinear sampling (premultiplied: transparent texels are 0) and scaled up bilinearly,
  at the frame's brightness and mosaic (the mosaic samples the blurred picture at each
  block's middle). Only two passes and 16-bit targets: the Old 3DS GPU is slow at
  filling pixels. It's multiplied by a mask of where the top screen's finished frame
  isn't black (one value per 8x8 block, from three halvings of the GPU renderer's frame
  texture; the last two add up four nearest samples at texel centers, as Azahar's
  filtering took one texel of four when shrinking; then a 3x3 closing so only large
  black areas count, at their full size): whatever makes the game show black (windows closing as a
  box or circle, color math switched off, letterboxes, black tiles framing the credits'
  scenes), the bottom shows black there too, without redoing the SNES's window and
  color-math rules for one layer. If the live layer drops out for a moment (the next map
  loading, text screens), the background is black; the CPU picture only takes over in
  mode 7 rooms and on frames the CPU renderer draws (after 30 such frames). In the
  ending's enemy roll call (panels with a scroll per region) it's one
  continuous picture instead: every line at the middle line's scroll, no mask; black for
  its Bowser and Koopalings screen. The CPU
  picture is the fallback for frames the GPU renderer didn't draw or where the layer is
  off (mode 7, CPU-renderer frames), uploaded as a texture once per picture and faded
  the same way (black after a black screen until the next one is built); the CPU
  build also gives the dimming (estimated from every 16th row as soon as a rebuild
  starts) and the menu's colors.
- **Settings** (`settings_3ds.c`): `smw.ini`, read at start, written a second after the
  last change. SD writes go through `bgwrite_3ds.c`: a thread on the main core with a
  lower priority than the game, so it only runs while the main thread waits for vblank.
- **Save states** (`states_3ds.c`): upstream's snapshot (`RtlSaveSnapshotToStream`,
  `RTL_SAVELOAD_STREAMS`) plus a trailer with the SNES state size, so a state from
  another build is refused before upstream's loader (which asserts) sees it. Loading
  keeps the current SRAM. The current game is kept in memory before a load (undo).
  RESET GAME loads a snapshot made before the first frame (SRAM kept, undoable like a load):
  upstream's `RtlReset` resets the emulated 65816, which asserts without a ROM.

## Renderer

### CPU renderer
PPU → 256×224 buffer → `GX_DisplayTransfer` to a 256×256 tiled texture → one quad
(`video_3ds.c`). The display modes *Original* and *Stretched* are just different quad
sizes; *Widescreen* (the default) is described under "Widescreen".

The PPU itself is `src/platform/3ds/ppu_fast.c` on 3DS: an optimised copy of upstream's
line renderer, enabled with `PPU_FAST_RENDERER` (src/snes/ppu.c calls it for each line).
It must stay pixel-identical to upstream; `tools/ppu-check.sh` proves that on PC
(gameplay frame hashes + random-state fuzzing). It is the reference the GPU renderer is
checked against, and the fallback for frames the GPU renderer can't draw.

### Threads and cores
| Core | Old 3DS | New 3DS |
|---|---|---|
| Main (core 0) | game logic, PPU, video | same |
| Audio thread (sound driver + S-DSP emulation) | core 1, the system core (needs `APT_SetAppCpuTimeLimit`, 50 %) | core 2 |

If that core isn't available, audio runs on the main core. Audio and game communicate
through the APU lock plus a separate queue lock (`RTL_APU_QUEUE_LOCK`), so the game
thread never waits for audio generation.

### GPU renderer (`src/platform/3ds/gpu_ppu.c`, BG modes 1 and 7)
The Old 3DS can't run the CPU renderer at 60 fps, so frames are drawn by the GPU where
possible. During the frame, `ppu_fast.c` only records each line's PPU registers (capture mode). At
the end of the frame `GpuPpu_Prepare` checks whether the GPU can draw it; if not, the
CPU renderer replays the recorded lines (same pixels as drawing live).

- **Layer textures:** each BG tilemap is kept as two RGBA5551 textures (tile priority 0
  and 1), written directly in the GPU's tiled layout (one SNES tile = one 8x8 GPU block).
  VRAM and CGRAM are diffed against copies each frame; only tiles whose tilemap entry,
  graphics or palette changed are decoded again (once on screen). Only the VRAM blocks
  written since the last frame are compared: every VRAM write path sets a dirty bit
  (`PPU_VRAM_DIRTY` in `src/snes/ppu.h`, 3DS build only).
- **Bands:** consecutive lines with identical registers form a band (status bar,
  playfield, or one band per line for HDMA effects). Each band draws each layer as
  scrolled quads over the runs of tiles that have pixels in that priority texture,
  split where the tilemap wraps.
- **Windows:** visible x spans per layer, computed exactly like the CPU renderer; the color
  window clips to black / prevents math per span.
- **Sprites:** quads from a tile atlas into an OBJ texture, in OAM order (first sprite
  wins), with the 32-sprite/34-sliver line limits. Alpha holds a priority code; the OBJ
  texture is drawn once per priority with threshold alpha tests, only over the 8x8
  screen cells that sprites of that priority cover.
- **Color math:** stencil bit 0 = main pixel has math, bit 1 = subscreen has a layer
  pixel. The subscreen is drawn to its own texture and blended where the stencil says;
  fixed-color math with flat quads. Brightness per band at the end.
- **Mosaic:** the layer is drawn at block resolution into its own texture, then scaled up.
- **Mode 7 (boss rooms):** BG1 is computed on the CPU, per line, with the SNES's
  fixed-point math (the GPU's float texture coordinates can't reproduce its truncation
  exactly), into a screen-space texture; two of them, alternating, so the CPU never
  writes the one the GPU may still read. The GPU composites it like any layer, in mode 7
  order (OBJ 0, BG1, OBJ 1-3), with windows, color math and brightness. Mode 1 and mode 7
  bands in one frame (status bar over a boss room) each use their own order.
- **Not on the GPU (CPU fallback):** other BG modes, mode 7 EXTBG / direct color,
  interlace/hires, palette changes mid-frame.
- **Verification:** `COMPARE=1 tools/emu-test.sh ...` uses a build that compares the GPU
  renderer's frames against the CPU renderer's in the emulator; gameplay frames match
  exactly. `TEST_LEVEL=0x1F6` etc. reach the boss rooms.
- **3D:** the per-layer passes take a per-eye horizontal shift; see below.

### Stereoscopic 3D (`stereo_3ds.c` + `gpu_ppu.c`)
- **Per eye:** sprites into the OBJ texture, mosaic layers and texture uploads happen once
  per frame; steps 2-6 of `GpuPpu_Draw` (subscreen, main screen, color window, color
  math, brightness) run once per eye, the right eye into its own main/sub render targets
  (`g_main_rt_r`, `g_sub_rt_r`; citro3d runs a frame's clears before its drawing, so one
  target can't serve both eyes). Each eye's picture goes to its own top-screen target
  (`video_3ds.c`, GFX_LEFT / GFX_RIGHT, `gfxSet3D`). Windows, the color window and color
  math stay in screen space; only layer contents move.
- **Moving a layer:** BG layers through the scroll (`AddLayerBand(..., dx)`: shows what
  scrolling dx pixels left would), so they stay pixel-exact; the screen-space textures
  (OBJ, mode 7, mosaic) through texture coordinates, columns from outside the 256-wide
  frame left out. While 3D is on, newly used tilemaps decode `kStereoMaxShift` (16)
  columns past each screen edge.
- **When:** setting `3D` on (VIDEO page, default on) and the slider above 0. Slider at 0,
  2DS, setting off: exactly the 2D path (one eye, no shifts). The top screen stays in 3D
  mode (`gfxSet3D(true)`) while the setting is on, also at slider 0, so the Old 3DS's 3D
  LED stays on as in official 3D games; at slider 0 only the left eye is drawn and copied,
  and the swap without a right-eye copy shows it to both eyes (no extra cost). Setting
  off (or no right-eye target): `gfxSet3D(false)`, LED off. A
  frame where no layer moves (title text screens) draws one eye and shows it to both. The
  CPU renderer's frames (unsupported BG modes) show the same picture to both eyes.
- **Amount:** fixed; only the physical 3D slider scales it (there is no depth setting).
  The depths below are SNES pixels of
  disparity at full slider; disparity = depth x slider, rounded (half away from zero) to
  whole SNES pixels, split between the eyes (`Stereo_EyeShift`; behind the screen: left
  eye's picture moves left, right eye's right; at most `kStereoMaxShift` per eye). 1 px is
  the smallest step, 2 px the usual one between planes.
- **Depths** (`stereo_3ds.c`; disparity in SNES pixels at full slider, positive = behind
  the screen; layers and priorities found with `ppu_check --dump-ppu` and
  `tools/banner/ppustate.py`):

| What | Depth | How it's recognised |
|---|---|---|
| BG1, normal sprites (OAM priority 2-3), BG3 priority 1 (status bar, message boxes, tides, fog, Iggy's crushing pillars) | 0 | per band / per sprite / per tile priority |
| Priority 1 sprites not over a net (Mario in a pipe, piranha plants, items rising out of blocks, Wendy and Lemmy in their pipes), flying ? blocks' wings (by the nearest sprite: 0x83/0x84), priority 0 sprites in Bowser's room (all of them while he's close; not the roof, tear and stars), the Koopa kid rooms' priority 0 sprites other than their wall and candles (Morton's and Roy's pillars, Ludwig's fireballs), other priority 0 sprites than the castle flames (wooden stakes 0xAC/0xAD, Blargg, grinders) | 0 | per sprite: blocks under it, level mode, palette and tiles |
| The Big Boo boss (0xC5, its 20 tiles) | 0 solid .. 3 faded out, by its fade step $190B (0-7), rounded (less deep than the see-through Boos) | per sprite: its slot's sprite number $9E and OAM index $15EA (`BuildSpriteRules`, once a frame) |
| The vine's head (0x79), also while it rises out of its block (priority 1 over the vine it lays down, which would make it "behind a net"); the 2-player lives exchange window's Mario and Luigi on the overworld (OAM entries 39/40 while $1B87 = 3) | 0 | per sprite, as the Big Boo boss |
| Wings (Yoshi's, Parakoopas', flying items', a Paragoomba's near one: tile 0x5D/0xC6, palette 3), sparkles (star power, goal sphere: 8x8 tiles 0x6C/0x6D/0x5C, palette 3), Bowser's room (level mode 0x10): the castle roof Mario stands on (16x16 tiles 0x103/0x108, palette 6), the tear out of the clown car and the stars over Bowser's head after a hit (8x8 tile 0x149 palette 3, 0x159 palette 2) | -1 | per sprite |
| The tiny decorative fish of the underwater levels (layer 3 image 3 of tileset 9: Soda Lake 0x011, Star World 2 0x130, 0x1C1; BG3 tile 0x19F, priority 1); the status bar above them stays at 0 | -1 | `Stereo_LayerWindow`: BG3 priority 1 below row 37 while tileset $1931 = 9, $1BE3 = 3 and no text on layer 3 ($13D5) |
| BG1 tiles that cover Mario as scenery (priority 1): Forest of Illusion's tree trunks (blocks 0xB9-0xBE and their ground pieces 0x10B-0x10D in tileset 0x0C); not the ghost houses' balcony railings (0x88-0x8B: at 0) | -1 | level data (`kStereoFront`: drawn after the rest of BG1) |
| Rails (line guides: blocks 0x76-0x99 in the rope tilesets 2, 6, 8; 0x90-0x93 in the castle tileset 1), nets and fences (blocks 0x07-0x1C), vines (block 0x06), the castle entrance scene's wooden gate (12 sprites, tile 0x1A5, palette 0) | 1 | level data: page 0 blocks 0x06-0x1C (the player's climb check); player state $71 = 0x0A in tileset 1 |
| A Paragoomba's far wing (the one on the side it faces, $157C; at 0 over any block but air and coins, like the Boos); Yoshi's Island 4's checkered platform bodies (blocks 0x73-0x75, tileset 8, translevel 0x26) and Valley of Bowser 3's blue diamond ones (the same blocks, tileset 6, translevel 0x37; elsewhere at 0) | 2 | per sprite; level data |
| BG1 water blocks (surface 0x000/0x001, body 0x002/0x003: pools in normal and underground levels, Vanilla Dome 2; not the underwater levels' water, nor tides, nor lava 0x004/0x005) | 2 | level data: page 0 blocks 0x00-0x03 (what the player swims in) |
| Forest of Illusion's tree trunks and branches Mario passes in front of (priority 0: blocks 0xBF-0xC2, tileset 0x0C), and the trunk part of the canopy blocks over their tops (0xB2/0xB7: the leaves there at 0) | 3 | level data; the split by the block's pixels (`Stereo_Bg1BlockSplit`) |
| BG1 decorations (bushes, facades, windows; not in the castle tilesets 1 and 0x0B; small bushes 0x73-0x79 in tilesets 0 and 7; the bush fill 0x49, which is also what an eaten berry leaves, only connected to other decorations; not the switch blocks' dotted outlines 0x6A-0x6D: at 0), berry blocks next to a bush block (the berry's own pixels drawn in the bush's green CGRAM color there, and again at 0; berries in trees at the play layer stay at 0) | 4 | blocks 0x49-0x69, 0x73-0x79, berries 0x45-0x47 |
| Ghost houses' columns under the floors, wooden pillars and beams, cobwebs (blocks 0x78/0x79, 0x83/0x82, 0x8C-0x91, tileset 5; at 0 in the Forest Ghost House's first room, whose hall background is only 2 behind); the Sunken Ghost Ship Boo room's low brick walls between the pillars (0x92-0x9F, tileset 5, translevel 0x18 only: elsewhere a whole wall past a room's end wall, at 0) | 4 | level data |
| See-through enemies (ghost houses, level modes 0x0C/0x0D, not the Sunken Ghost Ship: palettes 4-7 with added, halved sprite math, second tile table: the Boos, not items nor the Valley/Vanilla Ghost Houses' big green gas bubbles (sprite 0x90, tiles 0x180-0x1A6 palette 5: whole at 0); not over any block but air 0x025 and coins 0x02B, e.g. inside a wall), sprites behind a net (OAM priority 1 over a climbable block) | 6 | per sprite |
| Ludwig's candles (Koopa kid rooms, priority 0, palette 4, tiles 0x1E8/0x1EA) | 8 | per sprite |
| Sprites behind every layer (OAM priority 0: castle background flames, palette 4 tiles 0x1E2/0x1E4; the Koopa kid rooms' wall) | 10 (flames in layer 2 levels 14) | per sprite |
| BG2 background | 12, 0 when it's level geometry (level mode loads layer 2 data and BG2 on the main screen); 2 in the narrow halls of Ludwig's castle and the Forest Ghost House (their first rooms, `kOverrides` by translevel and level mode) | level mode $1925 |
| BG3 priority 0 (layer 3 backgrounds) | 16 | per tile priority |
| Mode 7 layer (bosses) | 16 x log2(step / 256): Bowser (level mode 0x10) -16..24; the other bosses only between their plane and 8 (in front of their room's background); Iggy's and Larry's arena and Reznor's wheel ($13FC = 4) +6 | |(A, C)| of the matrix per band |
| Iggy's and Larry's rooms (level mode 0x0B) | everything 6 behind the status bar, the lava sprites (tiles 0x168-0x16F) 4, in front of the arena; wings and sparkles 5 | level mode |
| Castle cutscenes (game mode 0x19-0x1B, $13C6 1-7) | border (BG2 priority 1 outside the picture) 0, castle, floor and sprites 6, mountains (BG2 priority 0) 12 | `Stereo_LayerWindow` |
| Title screen, file and player select (game modes 0x03-0x0A, and its fade-outs 0x02/0x0B) | border and texts (BG3 priority 1) 0, logo (BG3 priority 1 inside x 20-235, y 32-115) -4, the demo level (0x0C7) behind it with the level rules + 4 (bushes 8, BG2 16) | game mode; `Stereo_LayerWindow`; `S.shift` |
| Overworld: border and text (BG3) / everything else | 0 / 8 | game mode; sprites above row 32 (the border) and in the lives exchange window at 0 |
| The ending (game modes 0x19-0x1C with $13C6 = 8, 0x1D-0x29): the staff credits, the roll call's names, THE END (all BG3 priority 1) / THANK YOU (sprites OAM 84-99, palette 2) / the roll call's last screen ($1DE9 = 12): its names, the Koopalings and Bowser / THE END's Mario, Luigi and Peach | -2 / -4 (as the title logo) / 0, -2 / -4; everything else on the general rules (BG2 12) | game mode, $1DE9; per sprite |

  BG1 is drawn in depth groups, far to near, blocks in front of the screen after the rest (`BuildBlockDepths`: a grid of the blocks
  around the view per frame; a tile's level position from BG1's 10-bit scroll and the
  RAM layer 1 position $1A/$1C). Split blocks (`Stereo_Bg1BlockSplit`, the forest canopy
  where a thin trunk comes out under the leaves) are left out of the groups and drawn row
  by row (`AddSplitBlocks`): the part that continues into the block below (the non-black
  pixels connected to its bottom row, found once a frame from VRAM, with the outline at
  the block's edge) with its depth's group, the rest with the play layer; where the part
  moves away from the leaves its edge column (from the bottom row) is stretched over the
  gap (the trunk goes on behind them); where it moves out past their edge by 2 px or more
  in one eye (0xB7), the block's outer column (the leaves' outline above, the trunk's
  below: one straight line) is drawn whole at the trunk's shift (`SplitEdgeMode`), so it
  stays straight; in the eye that moves it out, the leaves' outline that meets the edge
  goes on with its slope across the gap until it reaches the line (leaves inside, trunk
  outside); in the other, the line is drawn over the leaves. Edge cells
  (`Stereo_Bg1BlockEdge`: the canopy's bump end 0xB6 left of such a trunk, whose right
  column's top rows are the trunk's outline too) get the same treatment where an eye
  moves the trunk away from them by 2 px (their outline column with the trunk, their
  curve continued across the gap, background outside it), and the trunk's backfill strip
  toward them goes. Sprites are drawn into one OBJ texture per eye, each at
  its own shift; the 8x8 cell masks cover both eyes' positions. The backdrop is one color
  per line, so it has no depth to show. Per-room corrections go in `kOverrides` (by
  translevel $13BF and level mode $1925: the game keeps no room number in RAM).
  Iggy's Castle's first room (0x101; told apart from its room after the midway door,
  same tileset and level mode, by its sprite list pointer $CE-$D0 = $07:C66F) shifts
  every depth by -1 (`S.shift`, in `Stereo_EyeShift`): its climbing fences at the
  screen, the play layer 1 px in front of it, the status bar too. Layer 3 drawn in
  pieces (the wide status bar) moves each piece whole, its clip edges with the eye's
  shift: clipped in place, the right eye showed a column of the coin icon's outline at
  the middle piece's end, a black line beside TIME (issue 20261211-222142).
  The scene (level, overworld, cutscene) comes from the game mode $0100. The fade-out
  modes 0x0B, 0x0F and 0x10 (out of a level to the map, out of the map into a level,
  through a door or pipe into another room, a map pipe or star warp) keep the scene of
  the frame before (`Stereo_BeginFrame`), and a level's BG1 block depths stay on while it
  fades out (its level data stays until the next one loads), so the scene being left
  keeps its depths until the screen is black.
- **Depth cues** (VIDEO page: 3D DIMMING, 3D BLUR, each on by default on both consoles; smw.ini
  `DepthDim`, `DepthBlur`): backgrounds dimmed and blurred in proportion to how deep they
  appear. What's a background: `StereoDepths.background` per band and
  class (BG2 when it isn't level geometry, BG3 priority 0 when it's the layer 3
  background; never BG1 or its decoration blocks, mode 7, the overworld, Iggy's and
  Larry's arena, the title's BG3, nor anything in the castle cutscenes after a boss, $13C6
  1-7) and `Stereo_SpriteDepth`'s
  `background` (castle flames, the Koopa kid rooms' wall, Ludwig's candles). The cue level
  `Stereo_CueLevel` = (depth + room shift) x slider x 32 / 16, 0-32 (32: a layer 3
  background at full slider; BG2 at 12 px: 24; flames 20 or 28, the wall 20, candles 16).
  `gpu_ppu.c`:
  - Dimming: the texture combiner fades the color toward the haze color H by 0.4 x
    level / 32 (k = 1 - 0.4 x level / 32: color x k + H x (1 - k)) in the passes that
    draw the background anyway (per band run: `CueRun` in `DrawPasses`; mosaic layers
    too; background sprites as they go into the OBJ texture). No extra fill: stage 0
    multiplies by k as before, the next stage adds H x (1 - k) (times the texel's alpha,
    for the blur's premultiplied edges; `TexEnvHaze`).
  - Haze: the dimming isn't toward black but toward H, the most common color
    of the frame's background, one for the whole background (all its depths fade toward
    the same tint; a mostly-sky background toward its sky, so the sky itself stays as it
    is; a mostly black one, e.g. Donut Plains 2's cave or the Donut ghost house's night
    entrance, toward black). `UpdateHaze`, after the tiles are decoded: in bands
    with a dimmed background, a texel every 16 pixels and lines of the decoded layer
    textures (the grid moved by 8 each frame, so 4 frames cover every 8th pixel and
    line): the frontmost opaque background layer on the main screen (BG2 then BG3, by
    priority), else the backdrop plus what the color math adds to it (the subscreen's
    background layers: Donut Plains 1's mountains and Yoshi's Island 2's leaves are BG2
    on the subscreen over a black backdrop; else the fixed color), into 512 color bins (3
    bits per channel). Every 4 frames the fullest bin wins (the old one stays unless the
    new one has 25 % more), its average color is the target, and H moves a quarter of the
    way there per frame. Only in the Sunken Ghost Ship (translevel 0x18,
    `Stereo_HazeHeld`) is H settled once per room: learned
    from the room's first 16 frames (the first frame's estimate at once, then every 4
    frames from all samples so far), then held, with no sampling, until the room changes
    (`Stereo_SceneKey`: scene kind, title, the level's translevel and level mode or the
    overworld's submap) or a frame has no dimmed background (3D off, the blank screen
    between rooms). Re-picked every 4 frames, H would follow what that level does to its
    own background: the ship's boo room (0x0F8) turns its color math's halving
    off while the boo swarm is in (`FadingBooPaletteAnimation`: CGADSUB 0x70 -> 0x24/0x34),
    the background doubles in brightness, its grey leaves the winning bin, black wins, and
    H would ease to black and back with every wave, so the background got lighter and
    darker. All other scenes keep the 4-frame pick.
    Held (the ship), H still follows its sources (`HazeFollowPalette`; picked
    every 4 frames, it follows them by sampling): when it settles,
    the background CGRAM entries (0-127) whose color is in H's bin are noted, and the sky
    (each dimmed band's backdrop with the fixed color the math adds, averaged over the
    rows: Donut Plains 1's beige sky is a black backdrop + the fixed color, no CGRAM
    entry) if a band's sky is in the bin (neither: the sky); each frame H is scaled by
    their r + g + b now / then (at most 1). The goal tape's walk fades the background
    palettes and the backdrop to black (`HandlePaletteFades`) and back in after the score
    count: a held H that didn't follow would leave the dimmed background at H x (1 - k),
    a haze-colored background where the game is black. 128 CGRAM reads per frame; while
    the palette doesn't fade, H stays as it settled.
    Rows where the windows hide every layer (main and sub, BG1-3 and OBJ) show only the
    backdrop: no backdrop dimming there (`SetDepthCues`); otherwise the black backdrop
    above and below the goal's and the keyhole's closing circle would be dimmed toward H,
    bands of the haze color around the circle.
    The tall view's rows under the status bar whose layer 3 is left out (`HideLayer3`:
    COURSE CLEAR, messages; `Band.l3_hidden`) count layer 3 as shown for the backdrop's
    dimming, as the SNES has it there: with the band's deepest background taken without
    it (BG2's 24, not BG3's 32), those rows' sky was dimmed less, a more saturated band
    (Vanilla Secret 3: the 8 rows above the bar, issue 20261210-222300).
    Black H (or no background layer: the arena rooms' wall sprites) draws exactly the
    commands of plain dimming. H is added once per pixel: in bands whose backdrop the math adds the
    subscreen to (`HazeOnSub`), on the subscreen (its background layers and its backdrop,
    the fixed color), and the main backdrop is only multiplied by k; elsewhere on the
    main screen (layers, backdrop). Background sprites get it as they go into the OBJ
    texture. Approximations: main-screen background layers with math with a hazy
    subscreen would get it twice, halved math with a subscreen layer half of it.
  - The backdrop (the sky's fill color, e.g. Donut Plains 1's pale beige sky) is dimmed
    too, with the band's deepest background cue, in bands that have a background: the
    backdrop color (CGRAM 0), and the fixed
    color the color math adds (sky gradients; the subscreen's start with merged math)
    where that math applies only to the backdrop and BG2 backgrounds, or where the math is
    with the subscreen (then the fixed color is only the subscreen's backdrop; Soda Lake's
    and Star World 2's water) (`Band.back_k`, `fixed_k`), each toward H where it gets H
    (above; the fixed color also with halved math, so the half of H the backdrop keeps is
    made up). Not on the overworld, in mode 7 or the arena rooms (no background there).
  - Blur: the layer texture with bilinear filtering on texture units 0 and 1, sampled at
    (+r, +r) and (-r, -r) texels (r = 0.5 x level / 32; `tcoff` offsets in
    `shaders/quad.v.pica`), averaged by the combiner (stage 1 dims): a soft 3x3 blur.
    Transparent texels are 0, so the result is premultiplied and blended "over"; tiles
    next to ones with pixels are drawn too, one more tile row is decoded above and below
    the view, and a subscreen that's blurred onto starts out as the band's fixed color.
    Unit 1 is switched off with `Gpu_UnbindTexUnit1` (citro3d's `C3D_TexBind(1, NULL)`
    crashes on hardware); if that's unavailable, one tap at
    (+r, +r). Background sprites are dimmed, not blurred. Azahar's software renderer
    doesn't filter textures drawn 1:1, so the emulator shows the dimming, not the blur.
  - Cue level 0 (3D off, slider at 0, settings off) draws with exactly the commands used
    without the cues. The DEBUG page's RENDERER: TEST times the blur ("-BLUR").
- **Testing:** `TEST_STEREO=left|right tools/emu-test.sh ...` (the emulator core's own 3D
  output doesn't fit the harness): 3D as with the slider up, the top screen showing that
  eye. Every emulator run starts from a save state after the intro (fast start, see
  [SETUP.md](SETUP.md)), so a `TEST_LEVEL` run reaches its level in a few hundred frames.

## Widescreen (`src/smw_wide.c` + hooks, flag `SMW_WIDESCREEN`)

The WIDESCREEN display mode (the default) shows 400 pixels of the game instead of the
SNES's 256. Levels and the overworld's main map are wide; submaps keep their 256 pixel
picture with the border continued to the screen's edges, and some screens stay 256 wide
(below).

### The model
- **The game's camera is not changed.** `$1A` ("the window") stays the left edge of the
  256 pixels the SNES showed, so camera scrolling, auto-scroll, scroll sprites, L/R
  scrolling and vertical levels keep their code. The wide **view** is a function of it:
  400 pixels with the window's middle in its middle, stopped at the level's edges:
  `view = clamp(camera - 72, 0, level width - 400)`.
  Where a scroll sprite moves the camera (auto-scroll), the view moves at half the
  camera's speed within 144 pixels of either end instead, so it starts and stops with the
  camera (centered, it would stand still for the camera's first and last 72 pixels, and
  auto-scrolling sections would take a while to start scrolling).
- The game code gets two numbers per frame, `WIDE_L` and `WIDE_R` (`g_wide_l`,
  `g_wide_r`): the pixels shown left and right of the window. 72 / 72 in the middle of a
  level, 0 / 144 at its start, 144 / 0 at its end; 0 / 0 wherever the picture stays 256
  wide. "On screen" in the game code becomes window x in `-WIDE_L .. 255 + WIDE_R`.
  `SmwWide_Update` computes them from RAM at the start of every frame and when a level's
  camera position is loaded (`HandleStandardLevelCameraScroll`); `SmwWide_EndFrame` once
  more at the end of the frame, from the camera's final place (scroll sprites and
  auto-scroll move it later in the frame). Without that last step the picture would lag a
  frame behind the camera, so near a level's ends the level would creep by the camera's
  movement while the view should stand still.
- **Fades** (modes 0x02, 0x0B, 0x0F, 0x10, 0x15, 0x16): `SmwWide_Update` leaves the
  picture's whole state as it was (width, layer 3's pieces, windows, the smasher's cut).
- **Centered things** (`WIDE_CX`: the item in the box, the reserve item, message boxes,
  the disco ball and its light): in a level from the camera as it is now, so what is drawn
  during the frame matches the picture cut at its end.
- **Sprite x for the renderers** (`SmwWide_ReadOam`): the 9 bits from the packed OAM table
  (what the SNES shows), x bit 9 from the size buffer only where its bit 8 agrees: some
  screens update only the packed table (the map's portrait during its fade-in).
- **Spawning in rooms with moving solid layer 2** (`WIDE_SPAWN_L/R`, `SmwWide_SpawnExtra`):
  where a scroll sprite moves an interactive layer 2 with the camera, enemies spawn at the
  SNES's distances, or the platforms aren't where the level expects them yet.
- **Saws that start behind the view** (`WIDE_SPAWN_SKIP`, `SmwWide_LateSpawns`): line-guided
  chainsaws, grinders and fuzzies whose entry has x bit 4 clear start 320 pixels left of
  it; scrolling right, they load from their own column (0x120 - `WIDE_SPAWN_L` right of
  the window), so they start 32 left of the view as on the SNES of the window.
- **When the sprite slots run out** (`SmwWide_NoSlot`, `SmwWide_RetrySpawns`,
  `SmwWide_DeferGroup`, `WIDE_NOTE_OFFSCREEN`): a level has a fixed number of slots (its
  sprite memory setting; Yoshi's Island 3's swinging platforms get 2), and the wide view
  loads sprites earlier and keeps them longer than the SNES did, so without help some
  never find a slot (YI3's last swinging platform, one of Donut Plains 3's 3 grey
  platforms, sprites in ~25 levels). There the wide view frees the slot of a sprite the SNES would have erased
  already (SubOffscreen's own test, run next to the wide one), off the window's other
  side: while it loads earlier than the SNES would, only one out of the view too; from the
  SNES's own spawn column on, any of them. Until then the entry waits and is tried every
  frame. A group (0xE0: 3 platforms, 0xDE: 5 Eeries) waits for room for all of it until
  that column, then loads as many as fit, as on the SNES. The SNES's column is inside the
  wide view (32 right of the window, the view goes 72 further), so a sprite loaded there
  appears out of nothing in sight (Cheese Bridge Area's saws, Forest of Illusion 2's
  urchins and fish). So an entry waits only while it would still start out of the view
  (drawn from 8 left of its start to 16 right of it; above or below the view counts as
  out); after that it isn't loaded, as on the SNES when its column has no slot, and the
  slots it frees are only ones out of the view (at most 8 pixels at its edge). Except what the level needs to be played as made
  (`KeepsWaiting`, by sprite number, as the wait only runs in the original game:
  platforms and other things to stand on, keys, keyholes, switches, springboards, Yoshi,
  items, ? blocks, the goal, message boxes, bosses, the dark room's light): those wait up
  to the SNES's column as before (YI3's last swinging platform, DP3's grey platforms).
  While a room's first sprites load (`WIDE_LEVEL_LOAD`, columns left to right), an entry
  in the SNES's own columns (96 left of the window to 160 right of it) takes the slot of one
  from the wide view's extra columns, which had taken them first (else it appeared a frame
  after the fade-in, in sight). Measure with `tools/wide-spawns.sh` (`ppu_check
  --trace-spawns`). More slots aren't an option: a setting's other slots share OAM with other things.
- **Backgrounds near a level's ends.** There the view stands still while the game's camera
  moves to the window's middle, and a background the game scrolls from the camera (layer 2
  at half speed or fixed, layer 3 at half speed in tilesets 1 and 3) would move on its own
  (the background would start scrolling before the view does). The scroll the NMI
  / IRQ writes for those layers gets `SmwWide_BgDx`: it scrolls with the view (0 in the
  middle of a level). RAM is unchanged. In Lunar Magic hacks layer 2 has more speeds
  (3.33: >> 0-6; 3.40+: also x + x/5, constant speeds): there the background is put where
  the camera in the view's middle would put it, from `Lm_Layer2XAt` (lm.c).
- **Without `SMW_WIDESCREEN`** every macro of `smw_wide.h` is its original value (0, the
  SNES's test, ...), so the PC build is upstream's code; with the flag and 0 / 0 (setting
  off, 256-wide rooms) the same paths run.

### Where the picture stays 256 wide (pillarboxed, `SmwWide_Update` / `LevelExtras`)
- Everything that isn't a level, the overworld or the title by game mode: castle
  cutscenes, credits, "TIME UP" / "GAME OVER".
- Mode 7 rooms (bosses), levels narrower than 400 pixels (one screen: castle and ghost
  house entrances, bonus rooms, Yoshi's House).
- Rooms that load with sideways scrolling off and no auto-scroll sprite (side rooms of
  caves and ghost houses, one shaft of a two-shaft vertical level, boss rooms): what is
  beside them isn't meant to be seen. Decided while the room loads and kept in RAM (bit 1
  of `$7F:9C7F`, the Luigi byte, so it is in save states); scrolling switched off later
  (the goal, a boss) doesn't narrow the picture.
- While a picture fades out (modes 0x0B, 0x0F, 0x10, 0x15, 0x16) it keeps its width.
- All of these rooms (levels) are 240 lines tall all the same, except the entrance scenes
  (castle gate, ghost house door, no-Yoshi sign) and the bonus game: see "Tall view".

### Game code hooks
- **Tile columns** (`CalculateRowOrColumnOfTilemapToUpdate`, `SmwWide_TileCol0`): the game
  already keeps all 32 columns (512 pixels) of the layer 1 / layer 2 tilemaps filled, from
  8 columns left of the window. That is exactly a centered 400 pixel view plus 56; with
  the view at a level's edge the 32 columns start 3 left of the view instead (2 spare
  columns each side). Nothing else in the streaming changes. When the setting changes in
  the middle of a level the tilemaps are filled again (`InitializeLevelLayer1And2Tilemaps`;
  a Lunar Magic background from Lunar Magic's copy of it at $7FBC00, as $7EB900, where
  the game loaded it, holds other data by then: `RefillTilemaps` in `src/smw_wide.c`).
  Lunar Magic hacks stream through `src/lm.c`, which works its columns out itself (rows of
  20 blocks from 2 left of the window, the column 1 left / 17 right of it when scrolling):
  in the wide view its rows are all 32 blocks from the same first column and its scrolling
  columns are the 32's first and last (`WIDE_LM_COL`, `WIDE_LM_ROW_BLOCKS`).
- **Sprite spawn and despawn** (`ParseLevelSpriteList_Entry2`, `LoadSpritesOnLevelLoad`, the
  three `SubOffscreen_*`): the same distances as on the SNES, from the view's edges instead
  of the window's, so sprites appear and disappear just outside the wider view as they do
  outside the SNES's. Enemies therefore act from further away than on the SNES.
- **"Off screen" flags** (`GetDrawInfo_*`: `$15A0`, `$15C4`), the player's side rules
  (`HandlePlayerLevelColl_00E98C`: the barrier of an auto-scrolling screen, the squeeze,
  side exits), and the on-screen tests of extended / minor extended / bounce / coin / score /
  cluster sprites, shooters and generators (`smw_02.c`, `smw_03.c`; macros `WIDE_VIEW`,
  `WIDE_X_OFF`, `WIDE_SPAWN_X`, `WIDE_RAND_X`, ...).
- **8-bit distance tests** (`WIDE_SEL(orig, wide)`): many sprites test the player's x
  distance on its low byte only, `(uint8)(player x - sprite x + d) < 2d`. On the SNES a
  sprite is rarely ~256 pixels from the player; in the wide view it often is (spawned in
  the right margin, kept in the left one), and the low byte wraps: a falling spike in the
  right margin, 250 pixels ahead, fell at once (Roy's Castle, issue 20261211-125130). In
  the wide view these tests use the 16-bit distance: Thwomp, Monty Mole, piranha plants,
  Yoshi's egg, wall rebound, Magikoopa (`smw_01.c`), Bullet Bill shooter, Rip Van Fish (x),
  Chargin' Chucks (whistle, jump), jumping piranha plant, pipe Lakitu (`smw_02.c`), Swooper,
  Blargg, falling spike 0xB2 (`smw_03.c`). Rooms that stay 256 wide (bonus game, Koopa kid
  rooms) keep theirs.
- **Sprite tile x.** A 400 pixel view around the window needs x from -160 to 399, more
  than OAM's 9 bits. While the view is wide, a tile's byte in the game's size buffer
  (`$0420`: bit 0 = x bit 8, bit 1 = size) also has bit 2 = x bit 9 (10-bit two's
  complement; `SmwWide_OamXBits`). `CompressOamEntExt` keeps it out of the packed table;
  `SmwWide_ReadOam` (with the OAM upload) decodes the buffers into `g_wide_oam_x[128]` for
  the renderers. Code that still writes 9 bits is read as before, with 256 .. 255 +
  `WIDE_R` in the right margin.
- **Smoke sprites** keep only the low byte of their x: `WIDE_SMOKE(slot, x)` where one is
  made remembers the full x (a small table in `smw_wide.c`, not in save states), and the
  draw routines ask `SmwWide_SmokeX`.
- **Known gaps:** coin glitter, Z's, egg shell pieces and small sparkles (minor
  extended sprites without an x high byte) are only made inside the window, not in the
  margins. Castle candle flames and a few per-sprite draw routines of `smw_01.c` haven't
  been checked in the margins.
- **"MARIO START!"** and the other letters of the black screens before a level (game
  modes 0x10-0x12) are moved to the screen's middle where the sprites are read
  (`SmwWide_ReadOam`).

### Screen-space things
- **Status bar** (name and lives, and coins and score, move to the corners; the rest
  stays in the middle). Layer 3's rows above the IRQ (`g_wide_hud_rows`) are drawn in pieces
  (`SmwWide_Layer3Pieces`), per tile row: row 2 columns 0-7 (name) at the picture's left
  edge, 8-24 in the screen's middle, 25-31 (coins) at the right edge; row 3 columns 0-7
  (lives) left, 8-22 middle, 23-31 (score) right; the other rows (the item box's frame)
  in the middle. The item in the box is a sprite: its x gets `WIDE_CX` (the screen's
  middle relative to the window's).
- **Title screen** (modes 0x03-0x0A: the demo level, file and player select). Its demo
  replays recorded input and goes wrong with the wide view's sprite ranges (Mario got 1060
  pixels in instead of 1788), so only the *picture* is wide: the game code runs with
  `WIDE_L` / `WIDE_R` 0 (the demo matches the 256 pixel one frame for frame, 3000 frames
  checked), `SmwWide_EndFrame` gives the picture its extras (`g_wide_title_l/r`), and the
  tile columns follow the picture. Sprites keep the SNES's ranges and load 40 pixels
  inside the right edge; until they draw themselves, a throwaway copy of the game loads
  them with sprites locked and keeps only their tiles (`TitlePreview`), so they come in
  from the edge. Layer 3 in pieces (`TitlePieces`): the border (2 tiles thick) at the
  picture's edges, its top and bottom rows continued with 224 pixel copies of their middle, the
  logo, copyright line and menus in the screen's middle. The opening circle and its window
  table, which stays on, at window scale 2 around the screen's middle, drawn at full
  resolution (`SmwWide_FineWindows`, also for the title's table). In 3D the logo's
  rectangle (`Stereo_LayerWindow`) moves with its piece, and that path takes the pieces' `dy`
  too (the tall title's planks and lower sides: without it, the planks in 3D were 8 rows
  low at the top and cut at the bottom). The picture is 240 lines tall too,
  the same way (picture only, see "Tall view").
- **Centered text and boxes:** message boxes, "COURSE CLEAR" (layer 3 scroll `-WIDE_CX`),
  the switch palace blocks, the reserve item's drop.
- **Mosaic** (fades between rooms): the GPU renderer draws layer 3's pieces into its
  block-resolution texture too (`RenderMosaicLayer`), so the status bar keeps its places.
- **The layer 3 smasher** is one 144 pixel picture in the 512 pixel tilemap, moved by its
  sprite through layer 3's scroll. The SNES parks it a screen away, where a wide view
  could still see it, and its copy 512 pixels on would show at the other side: in a wide
  view it stays at its real place and layer 3 is cut to the picture's columns
  (`g_wide_l3_x0/x1`, a piece below the status bar).
- **The spotlight** (dark room): its cone is screen positions 0-255, drawn at its own size
  moved to the screen's middle (`g_wide_win_dx = WIDE_CX`, open edges off:
  `g_wide_win_open_l/r` -1 / 256), with the ball.
- **Windows.** The SNES's window positions are 0-255. The renderers draw a position `v` at
  window x `v * g_wide_win_scale + g_wide_win_dx`, except that a left edge at 0 and a right
  edge at 255 stay the picture's edges. Message boxes set `dx = WIDE_CX`; the level end's
  circle and the keyhole are computed at half size around 128 with scale 2 and
  `dx = point - 256` (`SmwWide_WindowsAround`), so they close around the player anywhere in
  the view. The renderers draw them from a full-resolution copy instead
  (`SmwWide_FineWindows`, made where the game makes its table,
  `UpdateHDMAWindowBuffer_KeyholeEntry`): window 1's edges per picture row, from the same
  half-width tables and the same rows-from-the-center loop, so 1 pixel steps instead of 2, and
  the tall view's 16 rows outside the window continue the shape (they took line 1's / 224's
  edges: a flat-sided stub under the closing circle). A row uses it only while its window 1
  registers are what the game's table had (`SmwWide_FineWindowRow`; also the same scale / dx,
  dropped with them outside levels), so any other window falls back to the registers. It is
  per picture row for every layer of the row, also the status bar's layer 3 (drawn with its
  own line's registers, whose window is 8 rows lower in the tall view: the bar was cut early,
  and in 3D its rows next to the circle's top showed a full-width band of the depth haze).
  The level end's circle (circle table in both halves, game mode 0x14) has radius
  `s + (view / 256 - 1) * s * s / 240` for the game's size s (240 -> 0 in 60 frames): the
  SNES's covers its 256 pixels at the start, at the SNES's size the wide view's far side and
  corners went black in the first frame; eased, it starts at ~1.56x and ends exactly as the
  SNES's. Rows below twice the circle's center the game never writes (Mario high on screen:
  black from the start on the SNES) are drawn as the circle there. The title's circle is
  computed while the game code sees no wide view (scale 2 from `SmwWide_TitleCircle`); its
  full-resolution shape is made all the same and covers the tall title's 240 rows.
- **Overworld.** The border is one 32x32-tile layer 3 picture made for 256 pixels; it is
  drawn in pieces (`SmwWide_Layer3Pieces`, which may differ per screen row).
  - *Submaps* share one 512x512 sheet: beside a submap's opening
    is the next submap, so their picture stays as it is, in the middle, and the border's
    plain columns 0-1 are repeated over the margins, each strip from another height (so
    the margins don't show the same row of decorations over and over). `WIDE_OW_L` /
    `WIDE_OW_R` are 0: none of the overworld's game code sees the margins.
  - *The main map* gets a wider opening (368 pixels of the map instead of 224), with the
    view stopped where the SNES's camera stops (`SmwWide_Update`; `WIDE_OW_L` / `WIDE_OW_R`
    are the extras). Above the frame (portrait, lives, level name) the border is where it
    is in the other display modes, relative to the screen's middle,
    with staggered strips of its columns 0-1 beside it; the frame's corners at the
    picture's edges, its top edge continued (columns 4-27), its sides with the opening,
    the bottom band's decorations once more (columns 12-29) and plain columns 9-10. Inside the opening layer 3
    (prompts) is in the screen's middle; START's left and right arrows stay beside the
    frame. Hooks in `smw_04.c`: the players, the generic map sprite, clouds (spawn and
    despawn), event tile sprites (their 8-bit x: the place nearer the view's middle),
    flying switch blocks, the portrait and its mask sprites, the prompt's arrows.
    The portrait's tiles are moved to the band's offset where the OAM is read
    (`SmwWide_ReadOam`), and again at a frame's end when the band moved on a frame whose
    NMI uploads no OAM (the submap switch's processes 1-4: its hole showed the map,
    issue 20261210-214552).
    The submap switch's box is drawn at twice its width (window scale 2), and window
    positions at the frame (16 / 240) count as the picture's edges there
    (`g_wide_win_open_l/r`).
  - *Tall* (240 lines): the 224 lines in the middle, border above, the main map's opening
    8 rows taller (see "Tall view").

### Renderers
- **GPU renderer** (`gpu_ppu.c`): works in picture coordinates (x = window x + `g_vl`,
  width `g_vw`): window positions, sprite x and layer scrolls are converted where they
  are read, the rest is unchanged, so a 256 pixel picture draws the same commands as
  before. In the WIDESCREEN display mode the main / sub / OBJ targets are 512x256 and
  **both eyes share one set**, drawn one after the other (left picture to the top screen
  before the right eye is drawn): VRAM has no room for two wide sets (a wide set is
  2 MB; `GpuPpu_SetWideTargets` swaps the sets when the display mode changes, and falls
  back to the 256 ones if the wide ones don't fit). Mosaic and mode 7 textures stay 256.
  The block depth grid (3D) is as wide as the view.
  On the Old 3DS, wide pictures in 3D get the depth blur with one bilinear tap instead
  of two (measured on hardware: with two, a frame doesn't fit in 1/60 s). Dimming is the
  same.
- **Bottom screen** (LEVEL theme): its 256 columns are the picture's middle ones
  (`GpuPpu_FrameWindowX`, `GpuPpu_DrawLayer`), which stand still with the view.
- **Top screen** (`video_3ds.c`): the picture 1:1, centered: 400x224 with 8 black lines
  above and below, or 256x224 where the game keeps 256.
- **CPU renderer on the 3DS** (unsupported BG modes, GPU renderer off): draws the window
  only; the game's wide view is only switched on with the GPU renderer.
- **PC test build** (`tools/wide-pc.sh`, `-DSMW_WIDESCREEN -DPPU_WIDE=144`): upstream's
  software renderer with zelda3's `kPpuExtraLeftRight` made real, the same pieces, window
  rule and sprite x. For looking at any level in seconds (`tools/wide-levels.sh`: every
  level on contact sheets). Not built by default; without `PPU_WIDE` `ppu.c` is upstream's.

### Tall view (240 lines; design 2026-12-10)
The decision (2026-12-10): WIDESCREEN fills the top screen's 240
lines natively, 1:1, instead of 224 lines with 8-line bars. The same model as the width:
- **The camera is not changed.** `g_wide_t` / `g_wide_b` (smw_wide.h) are the picture rows
  above / below the window's 224 lines; together 16 when tall, 0 / 0 where the picture stays
  224 (bars back). The view is stopped at the level's top like the wide view at its ends:
  `view_top = clamp(camera_y - 8, -1, level height - 241)` (see "Game code"), so `g_wide_t`
  is 8 in the middle, 1 at the level's top (the 8 lines above y 0 are leftover VRAM in vanilla horizontal
  levels and the wrong screen's rows in vertical ones). In vanilla horizontal levels the
  bottom never stops it (camera max 0xC0: the view ends at 0x1A7 < 0x1B0).
- **Renderer rule (every renderer, the same):** picture row `p` shows window line
  `p - g_wide_t` (its registers, HDMA state and CGRAM; rows above line 1 use line 1's
  state, rows below line 224 line 224's: HDMA tables are made for 224 lines). OBJ: picture
  row = OAM y + `g_wide_t`, with OAM y `<= 0xF0` positive and `0xF1..0xFF` negative
  (y - 256): 0xF0 is the game's "hidden" (`ResetSpritesFunc`) and is then below the view.
  But 0xF0 is also a tile at window y -16, whose lower `g_wide_t` rows the tall view shows
  (the SNES never did), and tiles further up still have rows in the view: Mario's head on a
  ledge at the top edge blinked as his walk bobbed it between -15 and -16 (Forest Ghost House,
  issue 20261211-233604). Where the game has just written a whole tile whose 16-bit window y it
  knows, `WIDE_OAM_TOP(slot, wy)` marks the slot as a tile at `wy` (-16 up to `-15 - g_wide_t`;
  OAM y its low byte, 0xF0 or 0xE1..0xEF, which unmarked are below the picture) or unmarks it;
  `SmwWide_ReadOam` gives the renderers `g_wide_oam_top`. Mario and his cape
  (`PlayerGFXRt_00E45D`, which in the tall view also writes his tiles above -16:
  `WIDE_ABOVE_TOP`), the generic 1-tile and 2-tile stacked draws (Koopas, Goombas, Yoshi,
  items...: -16 only, `WIDE_OAM_TOP16`; higher up they move the tile off by x), the Boo
  ceiling's woken Boos (-16). `ResetSpritesFunc` forgets the slots it hides, a hide after a
  draw unmarks (the carried sprite, Yoshi's head), and a mark counts only while the slot holds
  the same tile at the same y. Unmarked 0xF0 stays hidden. Not `FinishOAMWrite` (most other
  sprites): it can't tell a tile it was given at 0xF0 from a slot the sprite left at
  `ResetSpritesFunc`'s 0xF0 (a Pokey's missing segments: from the sprite's y, any such slot
  of a sprite at window y -143..112 reads as -16), so those sprites still lose a tile at -16;
  extended sprites' tall-view test (`WIDE_VIEW_Y`) ends at -15.
  Below the window the game hides tiles from 0xF0 on (or 0xF4, bank 2's `GetDrawInfo`), as the
  SNES wrapped a tile there into lines 0.. at the top; a tile left at 0xF1..0xFF by something
  just below the window (only its last row or two on the SNES's hidden line 0 or line 1) would
  show whole above the window. A normal sprite's tiles at 0xF1..0xFF are read the way nearer
  to the sprite's own window y: in the sprite loop (`WIDE_SPRITE_BEGIN` / `WIDE_SPRITE_END`,
  smw_01.c) the tiles a sprite in the window's lower half or below changed to 0xF1..0xFF are
  hidden (Vanilla Dome 3's skull rafts falling off the bottom, their tile 3 lower than the
  test; a hack's custom sprites too). Elsewhere `WIDE_BELOW_Y(y8, wy)` where a 16-bit y is
  known: the Sumo Bro's flames. Not the Boo ceiling's (and the reappearing Boos') waiting
  Boos: the game draws them at their y modulo 256 (from 256 below the window on they are at
  its top again, as their x goes around the view), so 0xF1..0xFF is above the window there
  too; hidden, a Boo bobbing across that line blinked in and out at the top (Donut Ghost
  House, issue 20261211-223150). A 224-line picture keeps the SNES's wrap.
  **The status bar** (layer 3 on the lines before the IRQ, `g_wide_hud_rows`) is at the
  top of the screen as on the SNES (the user, 2026-12-10: "at the same position relative
  to the top of the screen"): rows `p < hud rows` draw layer 3 from window line `p` with
  that line's registers, the other layers from `p - g_wide_t` as everywhere. Below the bar,
  rows whose window line `p - g_wide_t` is still one of the bar's (the first `g_wide_t`
  rows) don't repeat it: their layer 3 is the one after the IRQ continued up (the first
  line after the IRQ's registers and scroll, tilemap row from `p - g_wide_t`), so layer 3
  backgrounds (water, cave) run on right under the bar; where that would show one of the
  bar's own tilemap rows again (COURSE CLEAR and messages keep layer 3 at the bar's
  scroll), those rows have no layer 3 (`SmwWide_TallL3ShowsBar`). GPU renderer: `Band.line3` /
  `l3_off` (0 in the bar's rows; `line3` = hud rows + 1 under it), `LayerWinRow` for the
  3D layer windows (the underwater fish's rectangle starts at the bar's end); PC:
  `PpuTallDrawFrame`'s `y3` / `s3`. Sprites in the bar (the item in the box) are drawn
  `g_wide_t` higher (`WIDE_HUD_Y`, smw_00.c), and the dropped item starts that much
  higher, under the box (smw_02.c). Bowser's fight has no status bar (mode 7, no layer 3):
  its item box is four sprite tiles (`Spr0A0_ActivateBowserBattle_DrawItemBox`, smw_03.c),
  raised by `WIDE_HUD_Y` too, so box and item are at the screen's top as on the SNES (the
  box alone at window y 7 was 16 rows under the raised item: issue 20261212-122320). The
  other bosses' mode 7 rooms have the layer 3 bar before their IRQ, as in levels.
- **Game code:** `TallUpdate` (smw_wide.c) sets `g_wide_t` / `g_wide_b` with the width, at
  the frame's start and again from the camera's final place at its end. Precisely
  `view_top = clamp(camera_y - 8, -1, height - 241)`: a layer's first visible line shows its
  line y + 1, so the view shows the level's lines top + 1 .. top + 240 (at the level's top
  `g_wide_t` is 1: its line 0). The level height
  is 0x1B0, Lunar Magic's height setting, or a vertical level's screens x 256 (with Lunar
  Magic's flag 0x40 the camera goes 15 lines lower, so `g_wide_t` reaches 15). Layer 2
  doesn't move the view (from 2026-12-12; for two days it stopped the view at its own ends,
  and the user saw the whole picture shift as Wendy's Castle's platforms neared them: "The
  camera shouldnt move in such an unexpected way"). Instead, in the game's own levels
  (not Lunar Magic's), where layer 2 is a 432-line picture in its 64x64 map (a background in
  any level, the level's layer 2 in horizontal ones: tile rows 0..53) and the view's lines
  reach its rows 54..63, which the game never fills or shows (leftover VRAM, the overworld's;
  the overworld rewrites the whole map), `L2EdgeRows` fills them (rows 54-58 below its line
  431, 59-63 above its line 0, read in the 512-line map: a sprite moves Wendy's Castle's
  0x0D4 to -1). Below line 431 layer 2's own picture goes on, the level's or a background:
  its bottom rows repeated with the period they have there (Valley of Bowser 2's 0x115
  pillars at y 0xCF and Donut Plains 2's 0x009 wall at 0xD2 go on down; left empty, they
  looked wrong, as the user said: "it doesnt make sense to have no graphics under the platforms"). Above line 0 the level's own layer 2 (Wendy's Castle's 0x0D4 platforms at -1,
  the room 0x1E2 at 0) gets an all-0 8x8 tile found in VRAM: nothing above the platforms,
  what is behind shows; a background its own top rows repeated the same way. The period
  is the smallest that holds for 8 rows (none: the edge block row), as Vanilla Secret 1's
  top (y = camera / 32, 3 with the camera at 0x70) and the caves' (0x134, 0x1ED): an empty
  band there showed the backdrop colour. A vertical level's own layer 2 and Lunar Magic's tilemaps are rings the game
  fills as the layer moves (Lunar Magic's from the view's top row, `WIDE_LM_ROW`): not
  touched. Sprites,
  Mario and Yoshi already keep tiles at window y -16..239. 25 "on screen" tests hid or
  erased things just outside 0..223 (minor extended sprites: Boo stream, water splash,
  Z's, egg shell, star, brick pieces, Yoshi smoke; smoke puffs; bounce sprites and
  spinning coins, drawn on the camera's 256-line page only; extended sprites: Volcano
  Lotus fire, cloud coin, lava splash, breath bubble, generic fireball, Mario's fireball
  and its erase, baseball, smoke puff, the fireball's block collision; Bullet Bill,
  Magikoopa's magic, Spike Top): `WIDE_VIEW_Y(orig, wy, min, limit)` is `min - g_wide_t
  <= wy < limit + g_wide_b` in the tall view, as `WIDE_VIEW` / `WIDE_DESPAWN` did for x
  (gameplay changes of the same kind: things live until they leave the bigger view).
  Limits stay below 0xF0 (OAM y 0xF0+ is hidden or above the view), and an 8-bit test
  reads its y as OAM y does (`WIDE_WY8`: 0xF1..0xFF = -15..-1), keeping the SNES's
  256-line wrap. The surrounding-bullets generator spawns its bottom bullets below the
  view (`WIDE_SPAWN_Y`). Score sprites are left alone: the game keeps them inside the
  window (moved 16 down when made above it, stopped 4 below its top).
- **Lunar Magic 3.x tilemaps** are 256 lines tall, a ring of 16 block rows: filled from
  the camera's row - 1, scrolled at its row (up) / row + 14 (down), columns from its row.
  In the tall view all of these count from `view_top` (layer y - `g_wide_t`, from the
  camera as it is when they load): filled from its row, its top / bottom row (`top + 240`:
  a layer's first visible line shows its line y + 1) when scrolling, columns from its row, so 240 + 15 lines fit (`WIDE_LM_ROW`,
  `WIDE_LM_COLROWS`). When a row loads (`LmHook_CheckIfLevelTilemapsNeedScrollUpdate`) is
  keyed on that row too (`WIDE_LM_YKEY`): with the view 8 lines off the camera, the
  camera's row changes 8 lines after the view needs the next row.
- **Layer 3:** the overworld border: see "The overworld" below; the title border:
  see "The title screen" below. Tileset 3 / 14's cave
  picture (images 11 / 44, rows 30-51 of the 64x64 map at y 0xC0) and tileset 5 / 13's
  (17 / 41, to row 52) end at the window's bottom line: `SmwWide_Layer3Image` repeats the
  last row down to row 54 (empty rows) when the level loads.
- **The height doesn't depend on the width** (the user, 2026-12-10: "If there are rooms
  that have to stay 256 wide, but can be taller than 224, they should be taller"). Rooms
  that stay 256 wide (see "Where the picture stays 256 wide") are 256x240, bars only left
  and right. Where such a room's camera doesn't move up or down — vertical scrolling off
  when it loads (`$1412` = 0, bit 2 of `$7F:9C7F`, `kWideRam_FixedY`, next to the fixed-room
  bit) or a mode 7 room — it is a single picture made for 224 lines with its floor at the
  window's bottom, so all 16 lines go above the window (`g_wide_t` 16, `g_wide_b` 0; at a
  level's top the clamp still stops it): Yoshi's House, item rooms (not the bonus game: it
  stays 224, below), the rooms before a boss, and the bosses' mode 7 rooms (Iggy / Larry,
  Morton / Roy / Ludwig, Reznor, Bowser: lava, floor and Bowser's roof stay at the bottom as
  on the SNES, below the roof was nothing; above is the status bar's black or Bowser's
  sky; rows above the window take line 1's state and the plane's math goes on upwards).
  256-wide rooms that scroll vertically (vertical-level shafts, cave and ghost house side
  rooms, the striped bonus rooms) are 8 / 8 like the rest of the level, with the same
  clamp. Surveyed 2026-12-10 (`tools/wide-levels.sh`, every level with `--trace-wide`, which
  prints `t` / `b`): no 256-wide room needed 224.
- **The overworld** (main map and submaps, modes 0x0C-0x0E; fading out keeps the height):
  240 lines with `g_wide_t` 8 always (`TallUpdate`), so its 224 lines are where they are
  with the bars: the portrait, lives and level name keep their place relative to the
  screen's middle (the user, 2026-12-10: "The hud in the world map can keep its position
  relatively to the center of the screen, only raise the hud in the levels"), and sprites,
  layers and windows need nothing. Layer 3's pieces (`SmwWide_Layer3Pieces` gets window
  rows 0..231 there; everything else still gets them clamped to 0..223): the 8 rows above
  take row 0's pieces and show the tilemap row above the border's row 0, row 63 of layer
  3's 64x64 map (VRAM 0x5BE0, empty in the game), which holds a copy of the border's plain
  row 30 while the overworld is tall (`OwRowAbove`, put back afterwards; pieces of their
  own there split the GPU renderer's bands at the window's top, and that row then showed
  the map through the border); on the main map the opening is 8 rows taller (window lines 200-207 of the map,
  only the frame's sides beside them) and the frame's bottom and the band below it are
  drawn 8 rows lower (dy -8), down to the screen's bottom (the submap switch's black box,
  whose HDMA window table ends at line 207, gets lines 208-215 as line 207 there; the
  prompts' box (save, lives exchange), whose 8-bit loop also writes it into lines 209-211
  under the SNES's band, gets no window in lines 208-215: `OwPrompt02_ExpandPromptWindow`,
  issue 20261211-125130); on submaps (the picture stays
  as it is: the next submap lies below) the border's own rows below the window (tile rows
  28-29, plain) and its strips beside. The 8 more map lines are below what the SNES shows
  (the SNES's opening ends at window line 205, the tall one at 213), and the map sheet ends
  at y 511 (window line w shows y camera + w + 1): the main map's camera stops 8 pixels
  higher than the SNES's, at 0x129 instead of 0x131 walking and below 0x12A instead of
  0x132 with START's free scroll (`WIDE_OW_YMAX` in `smw_04.c`; `SmwWide_Update` also pulls
  a camera from before down to it on the shown map: the display mode switched there, a
  save state). Sprites, windows and the portrait come from the camera as on the SNES, so
  nothing else moves. (Before, at the camera's lowest place the last 7-9 lines were the
  sheet's first rows again: ocean with the top's clouds and cliff bits under the cut-off
  cliffs, at Chocolate Island 2 and anywhere along the bottom with free scroll, issue
  20261211-235111.)
- **The title screen** (modes 0x03-0x0A, 2026-12-11, the user: "Make it so the title screen
  is also full size. You'll have to adapt the border"): 240 lines like a level, but as with
  its width only the picture is tall: the game code runs with `g_wide_t` / `g_wide_b` 0 (the
  demo's RAM is the 256x224 demo's frame for frame: `tools/wide-pc.sh --ram-hash` with
  `--wide 0` / `1`, 3300 frames, only the window table, the OAM buffer and the tile column
  upload's variables differ, as before), and `SmwWide_EndFrame` gives the picture its rows
  (`TallRows` with `g_tall_title`: the demo level's camera at y 0xC0, so 8 / 8, its own
  lines above and below). Fading out (0x02, 0x0B) keeps the height the title's picture had,
  not the game code's 0. Layer 3 (`TitlePieces`; screen row y shows line y + 1): the top
  planks at picture rows 0-15 (lines 0-15, the SNES shows 1-15), the bottom planks at rows
  224-239 (lines 208-223), the sides between them from line 16 down to line 207 with one of
  their 16-line blocks twice (lines 97-112: rows 97-112 and 113-128); the logo, copyright line
  and menus where they are in the window (centered on the screen with the demo's 8 / 8),
  without the planks' rows (no layer 3 in the middle of the 7 rows under the top planks and
  the 9 above the bottom ones: the demo level shows there); sprites with the usual OAM y rule (behind the planks, which
  are BG3 priority 1). The opening circle at full resolution over all 240 rows (see
  "Windows" above). Then the overworld is tall as well, so file select → map stays 240.
  (`tools/wide-pc.sh`'s `TALL=0` build keeps the title 224 lines, its border as before.)
- **Stays 224 lines** (bars): levels lower than 240 lines (Lunar Magic heights 0xE0) and
  the entrance scenes (the user, 2026-12-11: "Better make those cutscenes not the
  full height"): the castle gate, the ghost house door and the "no Yoshi" sign, the game's
  own one-screen rooms that `LoadLevel` puts in place of a level's first room
  (`kEntranceData_*`, camera y 0xC0), recognised by the player state of their scene, 0x0A
  (`TallRows`), until it fades out (the room after it is tall as before). Their 16 lines
  above were the scene's walls and sky, fine in the PC renderer; on the 3DS the top row of
  the picture showed stray background pixels (Azahar, Iggy's Castle). 25 rooms in a
  `tools/wide-levels.sh` survey (every castle, fortress and ghost house entrance, the sign
  rooms), nothing else changed. The bonus game too (the user, 2026-12-24: "missing tiles
  on the top of the screen. Maybe it shouldnt have the full height"): its room (level
  0x000/0x100) has no tiles above the window, so the 16 lines there showed only the
  background behind its striped frame. It is noted while it loads (`NoteRoom`: loaded with
  `flag_active_bonus_game` on, bit 3 of `$7F:9C7F`, `kWideRam_BonusGame`): the flag itself
  comes on in the level before, at the 100th bonus star. Wide rooms without vertical scrolling were surveyed (2026-12-10,
  `tools/wide-levels.sh`: 30 at y 0xC0, a few at 0): the extra rows are the level's own
  (backgrounds, ground, pipes), so they are tall too, 8 / 8.
  The level's modes 0x12-0x14 (preparation, fade in, level); fades out keep the height.
- **Windows** outside the window's lines take line 1's / 224's, except the level end's
  circle and the keyhole, which go on over all 240 rows (see "Windows" above).
- **Renderers:** the capture (`ppu_fast.h`) keeps the window's 224 lines; `gpu_ppu.c`
  gets `g_vt` / `g_vh` (rows above line 1, picture height) next to `g_vl` / `g_vw`, its
  band analysis walks the 240 picture rows and reads the line `p + 1 - g_vt` clamped to
  1..224, and the rest is converted where read (vertical scrolls `- g_vt`, sprite y,
  mosaic anchored at line 1, mode 7 lines, the depth grid's offset, layer 3's pieces and
  the 3D layer windows in window rows); layer 3 in and under the status bar is from its
  own line (`Band.line3` / `l3_off`, see above); `g_vt` / `g_vh` are set whenever the game
  is tall, also with a 256-wide picture (256x240); `video_3ds.c` places a 240-line picture
  at y 0, centered sideways (`Video_SetPictureHeight` / `Width`); the bottom screen keeps
  the window's 224 lines
  (`GpuPpu_FrameWindowY`, the bottom's GpuPpu_* calls take window rows). In 3D, rows
  without layer 3 under the bar dim the backdrop as if it were there (`Band.l3_hidden`,
  see "Depth cues"). PC: `ppu.c`
  under `PPU_TALL` (only `tools/wide-pc.sh` builds, the default; `TALL=0`: the old 224-line
  build) draws the same picture, always 400x240 (224 lines in its middle where not tall): a
  tall frame is drawn at line 224 from each line's saved registers and CGRAM.

## Luigi

- **Look, not player index** (`src/smw_luigi.c`, flag `SMW_LUIGI`, 3DS only): a 1-player
  Luigi game keeps `player_current_character = 0`, so lives, power-up, item box, score
  and map position stay in Mario's slots, exactly as a 1-player Mario game. Only what
  the player sees asks `SMW_PLAYER_LOOK()`: the palette, the status bar name, "LUIGI
  START!", the course-clear text, the map sprite's palette and the All-Stars graphics.
  (Setting the index to 1 instead would need Luigi's slots kept in sync: in 1-player,
  `players_lives[1]` is -1, which the map reads as "game over" and draws a halo.)
  Because no game data moves, the bottom menu can switch the character at any moment;
  the look changes on the next frame. 2-player games and the title demo are untouched.
- **Where the choice lives:** bit 0 of `$7F:9C7F` (unused RAM after the cheat bytes, so
  save states keep it), and per save file in unused SRAM (`$7FD-$7FF` = 'L' for Luigi;
  the files and backups end at `$35A`). Erasing a file clears it.
- **Player screen:** MARIO GAME / LUIGI GAME / 2 PLAYER GAME replaces stripe image 0x12,
  on the file-name rows (so returning to file select overwrites it as before); the
  cursor starts on the file's last character. File select shows "LUIGI A" for a saved
  Luigi file. Both use the title font's own tiles.
- **All-Stars art (optional):** `assets/extract_luigi.py` reads your Super Mario
  All-Stars + Super Mario World ROM (European or USA) and writes `luigi_assets.dat` (format in the script's docstring): Luigi's copy of GFX32
  (same layout as Mario's, so the game's tile pointers index it directly) and the two
  numbers All-Stars' code uses (body slots per row, Peach-kiss tile offset). No palette:
  All-Stars uses the US Luigi colors.
- **Upload, as All-Stars does it:** when Luigi's look is shown, that file is present and
  the LUIGI LOOK option is ALL-STARS (default),
  `UploadPlayerGFX` takes the extra 8×8 tile and the first two pointer entries of each
  row from the Luigi data (`data[ptr - 0x2000]`); the other entries (cape etc.) from RAM
  as for Mario. The All-Stars ROM is optional: if `luigi_assets.dat` is missing, Luigi
  stays the original game's palette-swap Mario, so the SMW ROM alone always gives a
  complete game. `smw_assets.dat` must not depend on the All-Stars ROM.

## Multiplayer

Wireless co-op between consoles is not implemented. The 2 PLAYER GAME is the original
game's alternating two-player mode.

## Cheat menu

See [CHEATS.md](CHEATS.md). Architecture points: shared logic in `src/cheats.c` (flag
`SMW_CHEATS`, 3DS build only), UI in the platform layer (`cheats_3ds.c`); RAM edits go
through the state recorder (`RtlRecordRamPatch`) so replays stay valid;
continuous cheats are one flags byte (`$7F:9C7D`, `kSmwRam_cheat_flags`) checked by
small hooks (`SMW_CHEAT_ON`, constant false without `SMW_CHEATS`). **Invalid values:**
upstream's C tables are sized arrays, so the out-of-range reads that the SNES does
(reading the next ROM bytes) read neighbouring C data instead, and out-of-range
function-pointer tables crash. The "glitch fidelity" flag (`SMW_GLITCH_FIDELITY`)
fixes this at the known sites: an out-of-range index reads the byte the SNES would read,
from the copy of your ROM that `restool.py` puts into `smw_assets.dat` (`kRom`), and an
out-of-range function pointer calls nothing.

## Guiding rules

- Shared game code changes go behind flags that are **off by default on PC**, so the
  upstream replay/compare checks keep working as the correctness test.
- Platform code goes in `src/platform/3ds/`; the game code doesn't call 3DS APIs directly.
- New game-side features (widescreen, Luigi, cheats) get their own `.c`
  files where possible, rather than spreading edits through `smw_0x.c`.
