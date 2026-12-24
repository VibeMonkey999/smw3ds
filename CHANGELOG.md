# Changelog
All notable changes to Super Mario World 3DS, newest first; you need your own Super Mario World ROM to play (see [docs/SETUP.md](docs/SETUP.md)).
1.1.0 is the first release with ready-made builds. The version before it that was made public, 1.0.5, was published as source code only; the 1.1.0 changes below are those since 1.0.5.

## [1.2.1] - 2026-12-24
A small fix to 1.2.0's tall widescreen view.

### Fixed
- Widescreen: the bonus game (after 100 bonus stars) no longer shows missing tiles at
  the top of the screen. Its room was made for the SNES's 224 lines, so like the castle
  and ghost house entrance scenes it keeps them, with black bars above and below.

### Known issues
- The known issues of 1.1.0 still apply (see its section in CHANGELOG.md).

## [1.2.0] - 2026-12-13
The headline of this release is the **tall widescreen view**: in the *Widescreen* display
mode the game now fills all 240 lines of the top screen, not only its width. It also
unlocks the debug features Nintendo left in the game.

### Added
- **Widescreen fills the whole screen.** Levels show 8 more lines of the game above and
  below, still pixel for pixel (no more black bars at the top and bottom), with the
  status bar at the top of the screen as on a TV. The overworld, the title screen (demo,
  file and player select) and rooms that stay 256 wide (entrances, Yoshi's House, bonus
  rooms, the bosses' rooms) fill the 240 lines too; castle and ghost house entrance
  scenes stay as they were. Works in 3D.
- **DEBUG MODE** cheat (CHEATS page): the debug code Nintendo left in the game, which the
  retail ROM skips. In a level, hold L and press A to step through always-full cape
  flight and free movement (d-pad, Y faster, invincible); paused, SELECT exits any level
  as beaten (with B: the secret exit); map tiles can be left in any direction;
  SELECT+Up cycles the power-up; SELECT on the map changes Yoshi's colour; L+R replays a
  castle cutscene (L+R+Up: the next one); the timer running out doesn't kill. These are
  the debug features that are switched on in Nintendo's localization prototype of the
  game. The **DEBUG CONTROLS** row under it lists the controls for where you are on the
  bottom screen while playing.

### Fixed
- Widescreen: falling spikes (Roy's Castle, Vanilla and Valley Fortress), Rip Van Fish,
  Chucks, jumping Piranha Plants and pipe Lakitus react at the same distance as on a SNES
  (some reacted too early with the wider view).
- Widescreen: enemies that had to wait for a free sprite slot (Cheese Bridge Area's saws,
  Forest of Illusion 2) no longer appear inside the screen.
- Widescreen: walking from Yoshi's Island onto the main map no longer makes Mario's
  portrait in the map border disappear for a moment.
- 3D: a status bar piece's edges no longer show as a black line next to TIME (Iggy's
  Castle, right eye).
- Hacks: two of the game's own routines were wrongly detected as patched by a hack in
  every ROM; hacks that edited the dragon coin routine run their own code there again.

### Known issues
- The known issues of 1.1.0 still apply (see its section in CHANGELOG.md).

## [1.1.0] - 2026-12-09
The headline of this release is **ROM hack support**: Super Mario World hacks made with
Lunar Magic now load straight from your SD card and play on the console, many of them with
their own music and custom code. It is also the first release with ready-made builds, and
they contain no game data: no PC tools or build of your own needed, you pick your own ROM
on the console the first time you start it.

### Added
- **ROM picker.** At the first start the game shows a file browser of your SD card and
  lists every `.sfc`/`.smc` file with a label saying what it is: the original game (only
  Super Mario World USA works), a hack, a randomizer ROM, the All-Stars ROM, or a file it
  can't use and why (another region, a zip file, an unsupported hack). For hacks the label
  says what to expect: the Lunar Magic version, "should play" or "some of its custom code
  may not run", and whether its music may crackle on an Old 3DS. The picked ROM is
  remembered; hold SELECT while the game starts to pick again.
- **CHANGE ROM** on the menu's GAME page switches to another ROM or hack without quitting;
  the new game starts from power-on.
- **Lunar Magic hacks, converted on the console.** Hacks saved with Lunar Magic 1.4x to 3.6x
  are converted when you pick them (nothing extra to install, no PC tools), including hacks
  from before Lunar Magic 3.00, its "better compression" graphics, newer versions' layer 2
  scrolling and overworld changes, animated tiles on levels and overworlds, and midway
  entrances with their own settings. Widescreen works with hacks too. Parts of a hack the
  port can't read (a level, a background, an animation) are left out instead of refusing
  the whole hack, and the menu says which.
- **Hacks' own music.** AddmusicK hacks play their own songs and sound effects on the
  emulated SNES sound chip; the common AddmusicK versions run in a faster built-in form so
  they keep up on an Old 3DS. Hacks with their own sound engine or an older music tool play
  their own music as well, and music the game doesn't know stops quietly instead of
  crashing.
- **Hacks' own code.** The port now runs a hack's custom code where the most common tools
  put it: UberASM (level and game mode code: gradients, HUDs, menus), custom blocks (GPS,
  BTSD, Blocktool), custom sprites (Sprite Tool and PIXI), custom power-ups, and many
  popular patches (status bars, death counters, level names, the Retry System, VWF
  dialogues, per-dragon-coin saves, multiple midway points, more sprites per level, no
  sprite tile limit, hacks' own save files, title and power-on screens, file selects
  without a player select). Hacks' direct edits of the game's tables and code are honoured.
  Runaway hack code is stopped instead of freezing the game.
- **More SNES graphics features that hacks use:** 256-colour backgrounds, colour changes
  partway down the screen (status bars with their own colours) and colour gradients on any
  channel.
- **SMW Randomizer v2.2** ROMs: labelled with their version and seed in the picker, and the
  randomizer's options (no-Yoshi intros, water/slippery levels, shuffled overworld, Yoshi's
  shell powers, hammer suit and other power-up options, boss difficulty, and so on) play
  as they do on a SNES.
- **Per-ROM saves.** Each hack keeps its battery save and save states in its own folder
  (`saves/hacks/<ROM file name>/`), so it never touches your Super Mario World saves, which
  stay where they were.
- With a hack loaded, the hack always plays with its own graphics: the GAME page hides the
  rows that only apply to the original game (LUIGI ROM, LUIGI LOOK, HALLOWEEN PALETTE), and
  the menu switches to a plain built-in font when a hack (for example a translation)
  redraws the game's letters.
- **Luigi's All-Stars look without the PC script.** GAME page, LUIGI ROM: pick the *Super
  Mario All-Stars + Super Mario World* ROM (USA or Europe) on your SD card, or let SCAN SD
  find it. If there is no Luigi data yet, the game also looks for that ROM by itself at
  start, in the usual folders.
- If the game ever gets stuck in an endless loop, an error screen appears after a few
  seconds instead of a frozen console.

Of 46 popular hacks tested, 13 matched the hack running on a SNES frame for frame over the
test run, 11 more are playable, 16 have some issues and 6 can't be loaded: see
[docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) for each hack.

### Changed
- **Ready-made, shareable builds.** The release files contain nothing from the game: the
  game data is made on the console from your own ROM by the port's built-in converter, so
  the PC tools are no longer needed. The icon, banner and banner sound are now original
  art instead of being made from your ROM. (If you build the port yourself, you can still
  put your ROM's data and art inside your own copy; see [docs/SETUP.md](docs/SETUP.md).)
- The game's sound takes about half the CPU time it did (the same sound, sample for
  sample; measured in an emulator), which leaves more room on an Old 3DS.
- The DEBUG page also shows audio underruns and queue depth, and free heap memory.

### Fixed
- More of the original game's glitches and edge cases now behave exactly as on a SNES:
  the time bonus with 400 or more seconds left, jump heights at extreme speeds, the cape
  dive, Yoshi's tongue and Yoshi swallowing a Chargin' Chuck, a stunned P-switch at the end
  of its timer, line guides far into a level, the Koopa Kids' tilting platform and
  overworld tile events.
- Small arithmetic differences from the SNES in many enemies and objects (Wiggler, Reznor,
  Boos, generators, Rip Van Fish, Baby Yoshi, score points and others) are fixed, so they
  behave exactly as on the original.

### Known issues
- ROM hack support is new. It has been tested on PC, in an emulator and on Old and New 3DS
  consoles; demanding hacks may run below full speed inside levels on an Old 3DS.
- Some hacks' custom code still doesn't run: such hacks can show wrong graphics, missing
  effects (sky gradients, status bar parts, overworld animations), wrong music in places,
  or play differently from the SNES. Hacks labelled "some of its custom code may not run"
  are the most likely to.
- Screens in the SNES graphics modes the original game never uses (other than the
  256-colour mode) are not drawn and stay black, e.g. some hacks' warning screens.
- Music may crackle on an Old 3DS in hacks whose music engine isn't one of the common
  AddmusicK versions (the picker says so).
- Not supported: SA-1 hacks, hacks over 4 MB, hacks that aren't recognized as Super Mario
  World, and the Japanese and European versions of the game. Lunar Magic versions outside
  1.4x-3.6x load but are labelled "not tested".
- No wireless multiplayer yet (the original alternating 2-player game works).
