# Cheat menu

The CHEATS page of the bottom-screen menu (3DS build only). It edits the player's state
and the world's progress, including the **invalid values** that glitches produce on a real
SNES, and those values behave as they do on the SNES ("glitch fidelity", below).

| Part | Where |
|---|---|
| Cheats themselves (platform-independent: apply functions, value labels) | `src/cheats.c` / `cheats.h`, flag `SMW_CHEATS` |
| The CHEATS page, its lists and favorites | `src/platform/3ds/cheats_3ds.c` (list support in `menu_3ds.c`) |
| Saved cheat settings and favorites | `src/platform/3ds/settings_3ds.c` (`smw.ini`, `[Cheats]`) |
| Hooks in the game code (continuous cheats) | `SMW_CHEAT_*` macros in `src/smw_rtl.h` |
| Sprite names for item-box values | `src/sprite_names.c` |
| Glitch fidelity | `src/smw_glitch.c`, `SMW_ROM_TABLE` / `SMW_ROM_TABLE16` / `SMW_FUNC_PTR_OK` in `src/smw_rtl.h`, flag `SMW_GLITCH_FIDELITY` |

The PC build defines neither flag, so it has no cheats and behaves exactly like upstream
(upstream's own `CheatLife` / `CheatJump` keys are unchanged). RAM addresses below are
`g_ram` offsets, with the names from `src/variables.h`.

## The CHEATS page

One scrolling page with a PLAYER and a WORLD section. Value rows change with left/right
and apply with A (hints "A SET" / "A GIVE"); a value that would crash the game shows a
message instead. ITEM BOX and GO TO open a list (below). The game is paused while the
menu is open: the cheats change RAM between frames and show when the game resumes (with
the GAME page's PLAY WITH MENU, the menu is used by touch while the game runs, and the
cheats still apply between frames).

### PLAYER

| Row | What it does | RAM / mechanism |
|---|---|---|
| POWER-UP | Any value 00-FF (small, big, cape, fire, or invalid), now and for the next level | `player_current_power_up` `0x19`; carried over: `players_power_up[char]` `0xDB8` (Mario) / `0xDB9` (Luigi) |
| ITEM BOX | Opens the item list; sets the reserve item now and for the next level. Values 0x56-0x8C are blocked | `player_current_item_box` `0xDC2`; carried over: `players_item_box[char]` `0xDBC` / `0xDBD` |
| LOCK ITEM BOX | Keeps the box at the value above: SELECT or getting hurt drops the item and it stays in the box, a power-up doesn't swap it out | flag `kSmwCheat_ItemBoxLock` (0x10) in `$7F:9C7D`, the value in `$7F:9C7E` (`kSmwRam_cheat_item_box`) |
| YOSHI | Any value 00-FF (00 = no Yoshi); Yoshi arrives with the next room or level | `yoshi_carry_over_levels_flag` `0xDC1` and `players_has_yoshi[char]` `0xDBA` (both hold the **color**; 0 = no Yoshi), `yoshi_current_yoshi_color` `0x13C7` |
| LIVES | 1-99 | `player_current_life_count` `0xDBE` (stored as lives − 1); carried over: `players_lives[char]` `0xDB4` |
| TIME 999 | Sets the level timer to 999 | BCD digits `counter_timer_hundreds/tens/ones` `0xF31`–`0xF33` |
| STOP TIME | The level timer doesn't count down | flag `kSmwCheat_InfiniteTime` (1); hook in `UpdateStatusBarCounters` |
| INFINITE LIVES | Dying doesn't cost a life | flag `kSmwCheat_InfiniteLives` (2); hook in `PlayerState09_Death` |
| INVINCIBLE | Enemies and hazards don't hurt; pits, lava and crushing still kill | flag `kSmwCheat_Invincible` (4); `DamagePlayer_Hurt` returns at once; on Yoshi, the two knock-off routines (`01f668`, `02a473`) return too, as with star power |
| MOON JUMP | Holding B or A in the air keeps rising | flag `kSmwCheat_MoonJump` (8); after `HandlePlayerPhysics_InAir` |
| SUPER SPEED | The player covers twice the ground sideways each frame | flag `kSmwCheat_SuperSpeed` (0x20); see below |
| DEBUG MODE | The game's own debug code, which the ROM skips: in a level, hold L and press A to step through off → flight always full → free movement → off; paused, SELECT exits any level as beaten (B too: secret exit); map tiles can be left in any direction; SELECT+Up cycles the power-up; SELECT on the map changes Yoshi's color; L+R (+Up) replays (skips) a castle cutscene; time running out doesn't kill | flag `kSmwCheat_DebugMode` (0x40); mode in `debug_free_movement` `0x1E01`; see below |
| DEBUG CONTROLS | Only shown while DEBUG MODE is on: the debug controls on the bottom screen while playing | setting `cheat_debug_controls` (smw.ini `DebugControls`); see below |

The ON/OFF cheats are one flags byte, `$7F:9C7D` (`kSmwRam_cheat_flags`), in RAM that no
game code uses, next to upstream's `kSmwRam_my_flags` (`0x19C7C`). Small hooks in the game
code test it (`SMW_CHEAT_ON`, constant false without `SMW_CHEATS`). With the byte at 0,
the game behaves exactly like upstream. Bit 0x80 (`kSmwCheat_OpenPathsPending`) is not a
menu toggle; UNLOCK ALL uses it (below).

**Item-box lock.** `SMW_CHEAT_ITEM_BOX_LOCK()` puts the locked value back in
`player_current_item_box` every in-level frame (before `UpdateStatusBarCounters` and the
SELECT check) and at the end of `DropReservedItem`. It stops once Bowser is beaten
(`spra0_bowser_end_of_battle_flag`, which empties his item box for the ending; the flag
is level RAM, cleared by `ClearOverworldAndCutsceneRAM`). Invalid values can be locked
(each drop glitches the same way); blocked ones can't.

**Super speed.** `SMW_CHEAT_SUPER_SPEED()` at the top of `PlayerState00_00CD24` runs one
more movement step before the game's own, with its own `HandlePlayerLevelCollision`
(`Cheat_SuperSpeedStep`). On the ground that step is the game's
`UpdatePlayerSpritePosition` (X and the floor's standing Y speed, so slopes are followed as
in a normal frame); in the air and while climbing it moves X only, so jumps keep their
height and climbing its speed. Speeds, P-meter, poses and the run animation are the game's
own (Mario moves at 2× his X speed, the speed value stays in range), so nothing reads a
speed the SNES never had. Why not one step of twice the length: on the ground the
collision pushes the player up out of a slope by at most 7 pixels and takes anything
deeper for a wall (`player_xspeed = 0`), and at full run (0x30, 3 px/frame) a doubled step
goes 6 px into a tile. Not while walking on walls (`player_wall_walk_status`: X speed
moves vertically there). Top speed is 6 px/frame (P-speed, 0x30 × 2), under half a tile,
so walls hold and the camera keeps up.

**Debug mode.** SMW's `PlayerState00` ($00:CC68) still has Nintendo's debug code. Holding
L and pressing A steps `$1E01` through 0, 1, 2 (the retail game does this too), but a
`BRA` at $00:CC84 skips the code that uses it (the SMW Randomizer's devmode patches it
into a `BEQ`, F0 35). `SMW_CHEAT_DEBUG_MOVEMENT()` runs that skipped code in C
(`Cheat_DebugMovement`, the ROM's $00:CC86-$00:CCB8) while the cheat is on:
- mode 1: P-meter and the cape's take-off timer full every frame (`player_pmeter`,
  `timer_wait_before_cape_flight_begins` = 0x70): run at full speed at once; with the
  cape, fly as long as you like;
- mode 2: free movement. The d-pad moves Mario 2 px a frame (6 with Y) through anything,
  he is invincible (`timer_player_hurt` = 0xFF; that indexes the hurt blink's table at
  $00:E292 past its end, and the ROM byte there, $00:E2B1 = 0xB3, draws him every frame:
  no blinking. `SMW_ROM_TABLE` reads it, so the port draws him too instead of reading
  neighbouring C data, which hid him), and the rest of
  `PlayerState00` is skipped (no physics, collision or pits). The speeds are the words at
  $00:CC5C; left+right or up+down read past that table into the code at $00:CC68 as the
  ROM does (0x17A5 / 0x2029 pixels).

There's no on-screen sign of the mode, as in the ROM. Switching the cheat on or off sets
the mode back to 0. The randomizer's devmode (`Rando_DevFly`) is the same code for ROMs
that patch the `BRA` themselves.

Debug mode also turns on the game's other debug features, as Nintendo's localization
prototype of SMW (US English, debug on) has them. The retail
ROM still has all of their code, turned off with one or two bytes:
- **Exit any level:** paused, holding SELECT leaves any level as beaten (the normal exit;
  B held too: the secret exit), and the map runs its event. Retail lets only a beaten
  level be left, with no exit credited (`$00:A267 BPL`), and a `BRA` at $00:A272 skips the
  code that credits the exit; the prototype has NOPs in both places. Hook in
  `GameMode14_InLevel`'s pause code (`smw_00.c`), shared with the randomizer's `dev_exit`.
- **Leave a map tile in any direction:** on the map, a level tile can be left in any
  direction, also the ones its exits haven't opened yet (a path not revealed yet is
  walked as in the prototype). Retail checks `ow_level_tile_settings` there; the
  prototype jumps past that check (its $04:9250 JMP, three NOPs at $04:9291 in retail).
  Hook in `smw_04.c`, shared with the randomizer's `dev_roam`.
- **No ways back recorded:** walking onto a tile doesn't open the way back on it
  (`ow_level_tile_settings |= dir ^ 2` in `OwProcess04_PlayerIsMoving`; the prototype's
  JMP at $04:9664, three NOPs at $04:96A5 in retail), so walking anywhere adds nothing to
  the save. A tile first reached with debug mode on can then only be left by its opened
  exits once the cheat is off (turn it on again to walk away).
- **Power-up cycle:** in a level, SELECT with Up held gives the next power-up (small, big,
  cape, fire, small) instead of dropping the item. Retail `BRA` at $00:C576 (the prototype
  `BEQ`). Hook in `GameMode14_InLevel_00C47E`'s SELECT check.
- **Yoshi color on the map:** SELECT on controller 1 (2) steps Mario's (Luigi's)
  `players_has_yoshi`: none, yellow, blue, red, green, none; he comes along into the next
  level. Retail `BRA` at $04:824B (the prototype `BEQ`). Hook at the top of
  `GameMode0E_ShowOverworld_Bank04`.
- **Castle cutscenes:** L+R held loads the cutscene again, L+R+Up the next one (castles
  1-7, then 8 = the ending), as at $00:9508 (retail `AND #$00`, the prototype `AND #$30`;
  upstream's C leaves the code out). Hook in `GameMode19_Cutscene_GameMode1BEntry`.
- **No time-out death:** the timer stops at 000 and Mario lives (the prototype has NOPs
  for retail's `JSL DamagePlayer_Kill` at $00:8E6B). Hook in `UpdateStatusBarCounters`.

**Debug controls on screen.** The DEBUG CONTROLS row, under DEBUG MODE and only while it
is on, keeps the bottom screen lit while playing with the controls for where the game is:
in a level (L+A with the mode now, free movement, SELECT+Up, the exit, the timer), on the
map (walking, SELECT with Yoshi's color now) or in a castle's cutscene (L+R, L+R+Up with
the castle now); before the game, where they work. `Cheats_DebugHelp` (cheats_3ds.c)
gives the text, its place changes in game modes $14, $0E and $19 (castles 1-7) only, so
fades keep the last; menu_3ds.c draws it as a peek that doesn't time out (as the DEBUG
page's LIVE stats, which come first) and redraws when the text changes. Messages show
small under it. Test: `HELP=1 tools/emu-test.sh debugproto` (any PART).

Tests: `tools/emu-test.sh debugmode` (flight, exit), `debugroam` (map directions),
`debugproto` (`PART=level`: power-ups and the timer; `PART=map`: Yoshi colors;
`PART=cutscene`: L+R / L+R+Up), each with `DEBUG=0` to compare.

The randomizer's fourth devmode patch, every path shown on the map, isn't in the prototype
(the same code as retail at all four sites), so it isn't part of debug mode.

**Saved power-up?** SMW's SRAM save does **not** store power-up, item box, Yoshi or lives;
the save buffer (`ow_save_buffer` `0x1F49`) only copies the progress block
`0x1EA2`–`0x1F2E`. The menu therefore sets the *carried-over* values too, and, as in
normal play, they aren't written to the save file. Saves made after using cheats aren't
marked; a cheated save looks like any other.

### WORLD (on the overworld only)

| Row | What it does | RAM / mechanism |
|---|---|---|
| UNLOCK ALL LEVELS AND PATHS | Every level tile of the loaded overworld beaten, the directions its normal and secret exits open, every event, 96 exits | `ow_level_tile_settings` `0x1EA2` (one byte per translevel), `ow_event_flags` `0x1F02`, `counter_events_triggered` `0x1F2E` |
| ALL SWITCH PALACES | The four switch palaces pressed | `flag_activated_switches` `0x1F27`–`0x1F2A` |
| GO TO | Opens the level list; moves the player onto that level's tile | see [Level select](#level-select-go-to) |
| SAVE GAME | Saves to the current file, as a save tile does; only while standing still on the map | the save tile's copy into `ow_save_buffer`, then the game's `SaveGame` |

UNLOCK ALL and ALL SWITCH PALACES reload the map (game mode 0x0B: fade out, then game
mode 0x0C rebuilds paths and level tiles from the event flags, as after leaving a level).
The change is saved by the game's next save, like normal progress.

**Open directions.** A tile can only be left in the directions set in
`ow_level_tile_settings[level] & 0xF`. Beating a level opens its exit directions; walking
onto a tile opens the way back. Tiles reached only by a warp (the Forest of Illusion and
Vanilla Dome stars, reached from the Star World) never get that second bit, so setting the
exit directions alone would leave the player stuck there. The cheat therefore also sets
`kSmwCheat_OpenPathsPending`; at the end of `LoadOverworldLayer1AndEvents` (the reloaded
layer 1 has all revealed paths then) `Cheat_OverworldLayer1Loaded` opens every direction
that leads onto a walkable tile, plus the first step of each hardcoded path (over water
etc.), as if every path had been walked both ways, and clears the bit.

## Lists and favorites

ITEM BOX and GO TO are rows that only open their list (`Menu_RowOpen`: the value on the
right, no arrows, hint "A LIST"; a tap anywhere on the row opens it too). They show the
item set last / the level gone to last, and the list opens there. In a list, A or a tap
sets that item / goes to that level and returns to the row; B or the BACK row returns
without a change; left/right jump a screen; X adds the value under the cursor to the
favorites or removes it (hint "X FAV").

- **ITEM BOX list:** FAVORITES (if any), then ITEMS (00-04), then INVALID (MAY GLITCH)
  with the sprite each value drops. The blocked range is one line, "56-8C NOT A SPRITE
  (WOULD CRASH)", which the cursor skips. The page's row shows a short name (12
  characters), the list and the LOCK message a full name (`SpriteFullName`, at most 26
  characters so a row still has room for its FAV tag).
- **GO TO list:** FAVORITES, then the levels of the loaded overworld grouped by map
  (Yoshi's Island, main map, Vanilla Dome, Forest of Illusion, Valley of Bowser, Star
  World, Special World), each with its translevel number.
- **Favorites:** listed in a FAVORITES section at the top, in the order added, and still
  in their usual places too, tagged FAV. In its usual place the cursor stays on the value
  while the section above grows or shrinks (`Menu_KeepPlaceOfFocus`). The list opens on
  the FAVORITES copy when the current value is a favorite. Up to 16 per list.
- **Menu core pieces** (`menu_3ds.c`): `Menu_SubList` (B = back, left/right = page,
  hints), `Menu_SubListAlt` / `Menu_RowAlt` (the X action), `Menu_FocusNextRow` (open on
  a row), `Menu_RowShown` (only the six rows on screen format their text; the item list
  has ~200), and up to 256 rows per page.

## Settings kept between sessions

Everything on the page is kept in `smw.ini`, not in the save file or save states, so it
stays across save files and new playthroughs:

```ini
[Cheats]
ItemBoxFavorites = D7, 14, C2, 93
LevelFavorites = 15, 02
StopTime = off
InfiniteLives = off
Invincible = off
MoonJump = off
SuperSpeed = on
LockItemBox = off
DebugMode = off
DebugControls = off
PowerUp = 02
ItemBox = 01
Yoshi = 0A
Lives = 99
GoTo = 15
```

Values are hex except `Lives` (decimal, 1-99); `ItemBox` is also the value LOCK ITEM BOX
keeps; favorites are item-box values / translevel numbers in hex.

- **Default item-box favorites:** a new `smw.ini` starts with `D7` goal sphere, `14`
  Lakitu's cloud, `C2` Yoshi and `93` blue Koopa (`Settings_Defaults`). No box value drops
  a shell: the box spawns sprites in their normal state (status 8, `DropReservedItem`), so
  `93` drops a walking blue Koopa (stomp it for the shell). An empty
  `ItemBoxFavorites =` gets the defaults too; an emptied list is saved as `none` (same
  for `LevelFavorites`), so removing them all sticks.
- **ON/OFF cheats are settings, not game state:** `Cheats_BeforeFrame` (3DS main loop,
  before every `RtlRunFrame`) writes them to the flags byte when it differs, so they also
  stay on after RESET GAME and after loading a save state (states still carry the byte,
  but the setting wins). Not during the title screen and its demo (game modes 0-7: the
  flags are 0 there, so the recorded demo plays as on the SNES).
- A blocked item-box value in a hand-edited file is dropped (from the favorites, and as
  the `ItemBox` value, with the lock).

## Level select (GO TO)

- The list holds the levels that have a tile on the loaded overworld (translevels
  0x01-0x5F; `Cheat_ListLevels` scans the map's tiles and returns each level's map from
  the same scan).
- Names are built from the game's own level-name strings, as the overworld border shows
  them (`Cheat_LevelName`, the same index tables as `UpdateLevelName` in `smw_04.c`); a
  level without a name is shown as "LEVEL nn".
- Going there moves the player on the overworld to the level's tile (`ow_players_map`
  `0x1F11`, `ow_players_pos` `0x1F17`, the grid-aligned position) and reloads the
  overworld; the player then presses A to enter as usual. The game does everything else
  (music, submap, where the player returns to), so it's safe.
- Only levels on the map's tiles: there is no direct entry of arbitrary level numbers
  (`0x000`–`0x1FF`, including unused ones).

## How cheats are applied (keeps the correctness test valid)

- **One-shot cheats** (power-up, lives, item box, unlocks, go to, save): written between
  frames and recorded in the key log with `RtlRecordRamPatch` (upstream's
  `StateRecorder_RecordPatchByte`), so replays reproduce them.
- **Continuous cheats** (stop time, infinite lives, invincibility, moon jump, super
  speed, the item-box lock): the flags byte above, recorded the same way, checked by small
  hooks in the game code.
- **Cost:** only work when a cheat is used; continuous cheats are one byte test per hook.
- **Off by default:** without `SMW_CHEATS` every hook is a no-op, so the PC build's
  compare mode and replays are unaffected.

## Invalid values (the labelled lists)

POWER-UP and YOSHI step through every byte value, and the ITEM BOX list shows all of
them; each value has a label. On the page, normal values are drawn in the text color,
invalid ones in yellow ("SET (INVALID VALUE: MAY GLITCH)" when applied) and blocked ones
in the danger color. In the tables below, labels are tagged **known** (documented
glitch), **derived** (computed from the game's tables in the ROM, not seen in play) or
**untested**.

### Item box (`0xDC2`)
Dropping the item spawns sprite number `(value + 0x73) & 0xFF` (`DropReservedItem`,
smw_02.c). So every box value maps to a fixed sprite:

| Value | Drops sprite | Label |
|---|---|---|
| `0x00` | — | empty |
| `0x01`–`0x04` | `0x74`–`0x77` | mushroom, fire flower, star, feather (normal) |
| `0x05` | `0x78` | 1-up mushroom — derived |
| `0x06` | `0x79` | growing vine — derived |
| `0x08` | `0x7B` | goal tape — derived |
| `0x0A` | `0x7D` | P-balloon — derived |
| `0x0D` | `0x80` | key — derived (also a result of the Chuck glitches below) |
| `0x14` | `0x87` | **Lakitu's cloud — known ("cloud glitch")** |
| `0xC2` | `0x35` | Yoshi — derived, untested |
| `0xC5` | `0x38` | Eerie — known (Mario Wiki: "tries to add an Eerie, usually crashes") |
| `0xD7` | `0x4A` | **goal sphere ("green orb"/"? orb") — known ("orb glitch")** |
| `0x56`–`0x8C` | `0xC9`–`0xFF` | **not a sprite** — the sprite tables have 201 entries (`0x00`–`0xC8`), so dropping one jumps through a bad pointer. It crashes the emulated SNES too (its sprite code reads from `$01:20B1`, which isn't ROM), so the menu blocks these values. |

All other values drop ordinary level sprites (Koopas, Bullet Bills, …). The menu labels
every value with the sprite it drops: `src/sprite_names.c` has a short name (12
characters at most, the room on the CHEATS page's row) and a full name (26 at most, for the
ITEM BOX list) for each of the 201 sprites, taken from
[SnesLab's sprite table](https://sneslab.net/wiki/Super_Mario_World/Sprites) and checked
against upstream's function names. They differ only at `0x95`, which is labelled as
SnesLab has it (Chargin' Chuck, the same as `0x91`; upstream's code calls it the Clappin'
Chuck). SnesLab's names are in the comments there. `tools/emu-test.sh itembox` steps
through the list on screen.

**How the known ones happen.** When Yoshi eats a sprite that has the "gives a power-up"
flag (the item-swap glitch makes him eat Chucks), `SprXXX_PowerUps_01C538` (smw_01.c)
computes `index = power-up | 4 × (sprite − 0x74)` and reads the item-box value from a
20-entry table at ROM `$01:C510` — far past its end for Chucks. Read from the US ROM:

| Eaten sprite | Small | Big | Cape | Fire |
|---|---|---|---|---|
| Chargin' Chuck `0x91` | **`0x14` Lakitu's cloud** | `0xA9` Bullet Bill | `0x0D` key | `0x8D` green Koopa (no shell) |
| Clappin' Chuck `0x95` | `0xC5` Eerie | `0x01` mushroom | `0x80` → sprite `0xF3` (crash) | **`0xD7` goal sphere** |

This matches the known recipes exactly: cloud = Chargin' Chuck eaten while small (usually
done in Yoshi's Island 2), orb = Clappin' Chuck eaten while Fire Mario.

### Power-up (`0x19`)
`0` small, `1` big, `2` cape, `3` fire. `4`–`255` are invalid (label "INVALID"): the
player-graphics and pose tables (`kPlayerGFXRt_PowerupTilesetIndex[4]`,
`kSetPlayerPose_WalkingPoseCount`, …) are read past their end, so Mario is drawn with
wrong tiles.
- Known: the *power-up incrementation* glitch (spitting a null sprite onto a brown
  rotating platform, Yoshi's Island 3 per Mario Wiki) pushes the value past 3; a TAS uses
  `0x15`.
- Collecting a power-up while invalid uses the same `power-up | 4 × item` index, then
  calls a handler from a 6-entry pointer table. Indexes up to 19 stay in the table (for
  example, at power-up 4 a mushroom acts as a fire flower and a star as a feather);
  from 20 up the SNES jumps through a bad pointer, which can crash it. In upstream's C
  code it would always crash; with glitch fidelity the out-of-range handler is skipped
  (below).

### Yoshi color (`0x13C7`)
The value is the Yoshi sprite's property byte (`YXPPCCCT`): bits 1–3 select the
palette, bit 0 the second graphics page.

| Value | Menu label | Notes |
|---|---|---|
| `0x00` | NO YOSHI | 0 in the carry-over flag means "no Yoshi", so palette 0 (Mario's colors, derived) can't be given this way |
| `0x04` / `0x06` / `0x08` / `0x0A` | YELLOW / BLUE / RED / GREEN | normal; blue is forced in the wings bonus area |
| `0x02` | PALETTE 1 | derived, untested |
| `0x0C` / `0x0E` | PALETTE 6 / 7 | level-dependent colors — derived. Their ability lookup (`kSpr035_Yoshi_YoshiAbilityIndex[6]`) reads past the table. |
| odd values | 2ND GFX PAGE | second graphics page → garbled Yoshi — derived, untested |
| others (`0x10`–`0xF0` bits) | INVALID | priority and flip bits — untested |

Shell abilities (wings/stomp) come from the palette: palette 0 acts like blue and palette 1
like yellow in that lookup. Other known glitched Yoshis, not offered by the menu:
**Invisi-Yoshi** (spawn a second Yoshi; every Yoshi except the lowest slot turns invisible)
and the **Yoshification** glitch (a Yoshi that takes its palette and graphics page from a
swapped sprite).

## Glitch fidelity: invalid values in the C port

On the SNES, an out-of-range table read just reads the next ROM bytes. In upstream's C
code those tables are sized C arrays, so the same read gets **neighbouring C data**
(undefined behaviour), and an out-of-range function-pointer table **crashes**. Without
changes, invalid values wouldn't look like they do on the SNES and some would crash the
3DS. The tables the menu's values index:

| Table (C name) | ROM | Size | Read with |
|---|---|---|---|
| `kUpdateStatusBarCounters_ItemBoxItemTile` / `…Properties` | `$00:8DFA` / `$00:8E02` | 4 | item box − 1 (status-bar icon) |
| `kSpr07B_GoalTape_DATA_00FAFB` | `$00:FAFB` | 5 | item box (goal tape) |
| `kSprXXX_PowerUps_ItemBoxSprite` / `…GivePowerPtrIndex` | `$01:C510` / `$01:C524` | 20 | power-up \| 4 × item |
| `kSprXXX_PowerUps_HandlePowerUpPtrs` (function pointers) | — | 6 | result of the line above |
| `kPlayerGFXRt_PowerupTilesetIndex`, `kSetPlayerPose_WalkingPoseCount` | — | 4 | power-up |
| `kSpr035_Yoshi_YoshiAbilityIndex` | — | 6 | Yoshi palette |
| `kSprStatus08SpriteNormalPtrs`, `kUnk_1817d` (function pointers) | — | 201 | sprite number |
| `kSpr035_Yoshi_DATA_01F61A` / `…01F60A` | `$01:F61A` / `$01:F60A` | 8 / 16 | Yoshi's image `$1602` (tongue; past 7 without cheats in TAS 6494M) |
| `kSprStatus09_Stunned_SpriteKoopasSpawn` | `$01:961C` | 8 | a stunned sprite's number (a P-switch, `$3E`, in TAS 6494M) |
| `kHandlePlayerPhysics_JumpHeightTable` | `$00:D2BD` | 16 | \|X speed\| / 4 (even) + spin jump: a jump at X speed `$40`+ (TAS 4144M, no cheats) |
| `kSpr029_KoopaKid_MortonRoyLudwig_DATA_01D0DE` | `$01:D0DE` (read as `$D0D6,y`) | 56 | the platform's tilt / 2 - 8: **before** the table for a tilt below 16 (Morton/Ludwig's floor and stomp push; TAS 2307M, no cheats) |
| `kOwDestruction_TriggerEvent_04E5D6`, `kCheckIfDestroyTileEventIsActive_DATA_04E5B6`, `…_DATA_04E587` | `$04:E5D6`, `$04:E5B6`, `$04:E587` | 16 | the destroy-tile event search, `LDX #$17`: 24 entries (upstream's C searched 16; `$13D1` in TASes 2307M/4144M, no cheats) |
| `kHandlePlayerPhysics_DATA_00D7D9` | `$00:D7D9` | 11 | Y speed / 8 in cape flight (`$58`+; found reading the code, no known run reaches it) |
| `kCalculateTimeBonusDigits_DATA_05CE3A` | `$05:CE3A` | 4 | the timer's hundreds digit at the goal: a level time of 400+ (a hack's: Item Abuse 3's TASes, no cheats) reads the tens table's bytes |
| `kLevelDataLayoutTables_EightBitLo/Hi_Horizontal` (`GetLevelLayoutPtr_Horizontal`) | `$00:BA60` / `$00:BA9C` | 32 | an X screen of 32+: a line-guided sprite at the level's left edge probes screen `$FF` (`$01:D97B`; Item Abuse 3's TAS, no cheats). Unmodified game and Lunar Magic before 3.00; 3.x reads RAM `$0CB6`/`$0CD6` there |

**How it works** (`SMW_GLITCH_FIDELITY`, 3DS only, off on PC):
- **The ROM bytes come from the ROM itself:** `restool.py` puts a copy of your ROM into
  `smw_assets.dat` (`kRom`) unless it's run with `--no-include-rom`, and the 3DS data
  built by `tools/make-data.sh` / `tools/stage-sd.sh --with-rom` includes it. The game still runs
  only the C code (`RM_MINE`); an out-of-range index reads the byte the SNES would read
  (`SmwRomByte` / `SmwRomWord`: LoROM address of the table + index, 16-bit reads carry
  into the next bank; addresses outside ROM read 0, as do all reads without `kRom`).
  The ROM copy stays a local, git-ignored file built from your ROM.
- **Sites** (found by setting invalid values in compare mode on PC, `RM_BOTH`, which runs
  the real ROM next to the C code and reports every mismatch; addresses of element 0):

  | Table | ROM | Read with |
  |---|---|---|
  | item-box icon tile / properties | `$00:8DFA` / `$00:8E02` | item box − 1 |
  | goal tape | `$00:FAFB` | item box |
  | walking pose count, power-up tileset index | `$00:DC78`, `$00:DF16` | power-up |
  | player palette pointers | `$00:E2A2` (16-bit) | `char | 2 × power-up`, as an 8-bit `2 × that` |
  | player palette: `GetPlayerPalette` reads 11 colors wherever the pointer points in bank 0 | — | — |
  | item swap: item-box sprite, handler index | `$01:C510`, `$01:C524` | `power-up | 4 × (sprite − 0x74)` |
  | Yoshi ability index, shell ability | `$01:F145`, `$01:F137` | Yoshi palette |
  | overworld Yoshi palette (`DrawOverworldPlayer`) | `$04:8CDE` (16-bit) | `color − 4` as a byte offset |
  | Mario fireball bounce Y speed / Y offset (also in normal play) | `$02:9F99` / `$02:9FA2` | slope value + 4: 12 or 0xFC on steep slopes |
  | power-down pose (also in normal play: hurt while swimming) | `$00:D11D` | `player_anim_timer / 4`, up to 15 |
  | player graphics for those poses: XY disp index (+index), tiles index, head/body tile pointers, cape tables, tiles, X/Y disp (16-bit, byte offset) | `$00:DCEC`, `$00:DD32`, `$00:DF1A`, `$00:E00C`, `$00:E0CC`, `$00:E18E`, `$00:E1D4`, `$00:E21A`, `$00:DFDA`, `$00:DD4E`/`$00:DE32` | pose |

- **Function pointers** past their table (item-swap handlers, sprite routines for sprite
  numbers above 0xC8) call nothing (`SMW_FUNC_PTR_OK`): the port can't run arbitrary SNES
  code. The SNES jumps into whatever code the bytes point at; for the handler index 233
  (mushroom caught with power-up 0x15) the compare found no difference, so that code had
  no lasting effect there. Where the outcome differs, it's described below.
- **Checked** with `tools/glitch-check.sh`: compare mode (RAM, VRAM, OAM, palettes after
  every frame) in Yoshi's House for power-ups 4, 0x15, 0x80, 0xFF, item-box drops
  0x14 (cloud), 0x40, 0xC5 (Eerie), 0xD7 (goal sphere), a mushroom caught with power-up
  0x15, Yoshi colors 0, 2, 5, 7, 0x0C, 0x0E, and normal play: **0 mismatching frames**
  in all of them (without the flag, every invalid case mismatches).

### Cloud and orb glitches
How they happen for real (TASVideos/speedrun.com): Mario takes a coin off Yoshi's tongue,
the tongue still points at the coin's sprite slot, a Chuck spawns into that slot and Yoshi
swallows it. Chucks have "gives a power-up when eaten" (`$167A` bit 6), so the swallow runs
the power-up routine with sprite 0x91/0x95 (table above). `tools/glitch-check.sh eat*`
recreates that in Yoshi's Island 2 on Yoshi: the runner's `--yoshi-swap SPRITE` turns the
sprite on the tongue into a freshly initialized Chuck (`InitializeNormalSpriteRAMTables`,
as a spawn would), for both Chucks × all four power-ups.

On the SNES the handler is read from a 6-entry pointer table at `$01:C554`; six of the
eight combinations index past it and jump to whatever the bytes say:

| Case | Item box | Handler → SNES jumps to | SNES | C port |
|---|---|---|---|---|
| Chargin', small (**cloud**) | 0x14 | 169 → `$01:4A13` (open bus) | gives the cloud, then **crashes** (snes9x, 16 setups: 6 timings, 10 sprite slots) | cloud, no crash |
| Chargin', big | 0xA9 | 2 (star, in the table) | runs | same, 0 mismatching frames |
| Chargin', cape | 0x0D | 133 → `$01:8A03` (ROM, mid-routine) | key, then **crashes** | key, no crash |
| Chargin', fire | 0x8D | 25 → `$01:8D0D` (ROM sprite code) | runs | same, 0 mismatching frames (since 2026-12-08) |
| Clappin', small | 0xC5 | 174 → `$01:0A85` (RAM) | Eerie, then **crashes** | Eerie, no crash |
| Clappin', big | 0x01 | 197 → `$01:15E9` (sprite tables in RAM) | mushroom, then **crashes** | mushroom, no crash |
| Clappin', cape | 0x80 | 1 (in the table) | runs | same, 0 mismatching frames |
| Clappin', fire (**orb**) | 0xD7 | 230 → `$01:95C6` (ROM sprite code) | runs | same, 0 mismatching frames (since 2026-12-08; TASes 1944M, 4144M) |

- **The two that run** (Chargin' fire, the orb): the SNES's stray code returns, so the port
  runs it too (since 2026-12-08, `SprXXX_PowerUps_StrayHandler`, `SMW_GLITCH_FIDELITY`): the rest
  of the stunned sprite's ceiling hit from `$01:95C6` (orb; A = `$C6`: layer 2, the block at the
  leftover `$98-$9B`) or of the para-Koopa speed step from `$01:8D0D` (A = `$0D`), with
  X = the swallowed slot and `$15E9` = Yoshi's: `$01:A40D`'s sprite contact check switches to
  Yoshi's slot once a sprite is in reach and ends with `LDX $15E9`, so on every other frame the
  player check and the draw work on Yoshi (the swallowed sprite's tile `$4E` at its OAM slot, or
  Yoshi's tile `$02` at Yoshi's). Compare mode: 0 mismatching frames (glitch-check eat91p3/
  eat95p3; the orb in TASes 1944M and 4144M). Before, the C skipped it: one tile for one frame
  and the speed/timer bytes it writes.
- **The four that crash on the SNES** (as speedrunners report: cape + Chargin' gives
  "a key with a crash", the orb attempt crashes if Mario was hit and is small): the C
  port gives the same item and plays on. It can't run the SNES's stray code, and a crash
  isn't worth copying.
- **The cloud:** usable on real carts but crash-prone ("crash the game an innumerable
  amount of times", Nintendo Life comments; speedrun.com thread "How can I avoid crashes
  when getting orb/cloud?"). It runs through ~14 KB of open bus, so how it ends depends on
  exact CPU timing (the status-bar IRQ interrupts it, and the bus value after it decides
  the next "instruction"). snes9x isn't cycle-exact and crashed in all 16 setups; a
  cycle-exact core (bsnes) wasn't tried. The C port gives the outcome players go for:
  the cloud, no crash. Whether a surviving SNES run changes anything else is not known.
- **How the SNES side was checked:** compare mode with `SNES_EMULATE_OPEN_BUS` (upstream's
  emulator reads unmapped addresses as open bus instead of stopping; only defined by
  `tools/glitch-check.sh`) for the cases that return; snes9x through
  `tools/emu/retro_harness.c` (the same swap as `--poke`s, `--dump-ram`) for all eight.
  Upstream's emulator stops on the four crashing cases (BRK is its hook opcode, and it
  asserts on runaway code), so `glitch-check.sh` runs those with the C code alone and
  checks the item box and that it doesn't crash.

## Tests

Emulator scenarios (`tools/emu-test.sh`, see [SETUP.md](SETUP.md)): `cheats` and
`unlock` (the page's PLAYER and WORLD rows), `itembox` and `lists` (the lists), `itemlock`,
`favorites` (with `SMW_INI=$'[Cheats]\nItemBoxFavorites = 01, 35'` it starts with
favorites), `favdefaults`, `levelfavs`, `starwarp` (reaches its Star Road through a GO TO
favorite) and `superspeed` (`SUPER_SPEED=0`: the same input without it; `INVINCIBLE=1`:
invincible too, so the run goes on through enemies). Invalid values against the SNES:
`tools/glitch-check.sh` (PC, compare mode).
