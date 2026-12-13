<p align="center"><img src="docs/images/logo.png" width="380" alt="SMW 3DS"></p>

# Super Mario World 3DS (smw3ds)

**This project was 100% vibe coded.** Every line of the 3DS port (the code, the build and
test tools, and this documentation) was written by an AI coding agent (Claude Code), from
plain-language requests. The human side was asking for features, playing the builds on
real Old and New 3DS consoles, and reporting what looked, sounded or felt wrong. Nobody
wrote or reviewed the code by hand. Read it, build it and use it with that in mind.

smw3ds is a native Nintendo 3DS port of *Super Mario World*, built on
[snesrev/smw](https://github.com/snesrev/smw), a reverse-engineered C reimplementation of
the SNES game. It is not an emulator: the game logic runs as native ARM code, and a 3DS
renderer draws the SNES picture on the GPU.

**This repository and its releases contain no game data.** You need your own Super Mario
World (USA) ROM; the game builds what it needs from it on the console.

What's new in each version: [CHANGELOG.md](CHANGELOG.md).

## Screenshots

Both screens, in the *Widescreen* display mode with the menu's *LEVEL* theme.

| Title screen | Yoshi's Island 2 as Luigi (All-Stars look) |
|:---:|:---:|
| ![Title screen](docs/images/title.png) | ![Yoshi's Island 2 as Luigi](docs/images/yi2-luigi.png) |
| **Overworld with the menu open** | **The main map** |
| ![Overworld with the menu open](docs/images/overworld-menu.png) | ![The main map](docs/images/mainmap.png) |

## Download and install

Get the latest version from the
[Releases page](https://github.com/VibeMonkey999/smw3ds/releases). Each release has:

| File | What |
|---|---|
| `smw3ds-X.Y.Z.zip` | both programs in the SD card's layout, plus a short `README.txt` |
| `smw3ds.3dsx` | the program for the **Homebrew Launcher** |
| `smw3ds.cia` | the same program to **install on the HOME Menu** (custom firmware, with FBI or a similar installer) |
| `SHA256SUMS` | checksums of the files above |

1. Extract the zip to the **root of the SD card** (or copy the single file you want):
   ```
   sdmc:/3ds/smw3ds/smw3ds.3dsx   start it from the Homebrew Launcher
   sdmc:/cias/smw3ds.cia          or install this one with FBI (then you can delete it)
   ```
   Either one is enough; both use the same settings and saves.

   **Or straight from the internet:** in FBI, choose **Remote Install → Scan QR Code** and
   scan this code; FBI downloads and installs the newest `smw3ds.cia`.

   <img src="docs/images/install-qr.png" width="160" alt="QR code: the newest smw3ds.cia">
2. Copy **your own Super Mario World (USA) ROM** anywhere on the SD card, e.g.
   `sdmc:/roms/snes/`: a `.sfc` or `.smc` file, with or without a 512-byte copier header,
   any file name (unzip it first). It must be the unmodified USA game (checked by its
   CRC-32; the checksums are in [docs/SETUP.md](docs/SETUP.md#2-roms)).
3. Start the game. The **ROM picker** opens: browse the SD card (D-pad or touch, A opens a
   folder or picks a file, B goes up) and pick the ROM. Every file is labelled (USA, JAPAN,
   EUROPE, ROM HACK, ...) and the box below says whether it can be used. The game data is
   built from it in about a second, and the choice is remembered: keep the ROM on the SD
   card, it is read at every start.

To pick another ROM later, use **CHANGE ROM** on the menu's GAME page, or **hold SELECT**
while the game starts. For **sound**, the console needs its DSP firmware dumped once to
`sdmc:/3ds/dspfirm.cdc` with the [DSP1](https://github.com/zoogie/DSP1) homebrew; without
it the game runs silently and says so.

**Updating:** copy the new files over the old ones (or install the new `.cia`). Settings
and battery saves in `sdmc:/3ds/smw3ds/` are kept; save states only load in the version
that made them.

## Features

- Runs at full speed on **Old and New 3DS / 2DS** (New 3DS models use the faster CPU mode).
- **Three display modes** for the 400×240 top screen: *Original* (256×224, pixel for
  pixel), *Stretched* (fills the screen, optional smoothing) and *Widescreen* (the default:
  the game fills the whole 400×240 screen, showing more of the level to the sides and 8
  lines more above and below, still pixel for pixel; screens that can't be widened are
  shown as Original).
- **Stereoscopic 3D** for all gameplay, in the style of Nintendo's *3D Classics*: the
  backgrounds, the play layer, sprites and blocks each get their own depth. The 3D slider
  sets the strength; background dimming and blur can be turned off.
- **Play as Mario or Luigi.** The player-select screen adds *LUIGI GAME*. By default Luigi
  looks as in the original game (Mario's sprites in Luigi's colours). If you also have the
  *Super Mario All-Stars + Super Mario World* ROM, the build can take Luigi's own All-Stars
  sprites from it, or the console can (menu: GAME, LUIGI ROM, then pick the ROM on the SD
  card or SCAN SD). The choice is remembered per save file. The original alternating
  *2 PLAYER GAME* is still there.
- **Bottom-screen menu** (tap the touch screen; the game pauses): display and 3D options,
  sound volumes, button remapping, 10 save-state slots with undo, a cheat menu (power-ups,
  item box, Yoshi colours, lives, unlock all levels, level select, the game's own hidden
  debug mode, and more), menu themes
  (the *LEVEL* theme shows the current level's background live on the bottom screen) and
  a debug page with performance numbers.
- **Faithful game logic**, inherited from snesrev/smw, which can check itself against the
  original ROM frame by frame. A few places where the C version differed from the SNES
  game are fixed in this port.
- **ROM hacks**: most Lunar Magic hacks can be picked in the ROM picker and played (next
  section).
- Comes as a **.3dsx** (Homebrew Launcher) and a **.cia** (installable on the HOME Menu,
  with the port's own icon, banner and banner sound; a build you make yourself with
  `--with-rom` takes them from your ROM).

Not implemented: wireless multiplayer.

## ROM hacks

Pick a hack in the ROM picker like the game itself. Hacks come as patches (`.bps` or
`.ips`): apply the patch to your Super Mario World (USA) ROM on a PC first, with any
patching tool, and copy the patched `.sfc`/`.smc` to the SD card. The console converts
the hack when you pick it (no PC tools needed for that) and plays it with the port's game
code, so most of it is native, not emulated.

What works:

- **Lunar Magic** hacks saved with versions 1.4x to 3.6x, including the old ones from
  before 3.00.
- The custom code most hacks use: **AddmusicK** music, **UberASM**, custom blocks (GPS,
  BTSD, Blocktool), and **Sprite Tool / PIXI** custom sprites (partly). The hack's own
  65816 code runs in an emulated SNES CPU for these.
- **SMW Randomizer** v2.2 ROMs.
- Each hack gets its own save folder (`saves/hacks/<ROM file name>/`), so it never touches
  the game's saves.

The picker's box says what it found in a hack and whether it **should play** (green) or
**some of its custom code may not run** (orange), and warns when its music may crackle on
an Old 3DS.

Limits:

- Other custom ASM patches (asar / xkas) don't run: what they change is missing or
  different.
- **SA-1** hacks and hacks over 4 MB (the picker labels them EXLOROM) are refused.
- A few hacks switch the SNES to background modes the port doesn't draw (0, 2, 4, 5 and
  6): those screens look wrong. The game's own modes, and mode 3, are drawn.
- On an **Old 3DS**, demanding hacks (big ones with a lot of custom code) can run below
  full speed inside levels (one ran at about 33 fps in testing), and music may crackle in
  hacks with an unusual music engine. A New 3DS plays big hacks best.
- Luigi's All-Stars look and the Halloween palette are for the unmodified game only; a
  hack's Luigi looks as in the hack.

Of 46 popular hacks tested (on PC and in a 3DS emulator, and on Old and New 3DS consoles),
24 play well (13 of them identical to the hack's ROM on an emulated SNES over the test
run), 16 play with some issues and 6 can't be loaded (SA-1, or not recognized as Super
Mario World). The list, with what's wrong in each: [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md).

## Building from source

To play, you don't need this: the [releases](#download-and-install) are this same build.
You need a Linux PC (other systems are untested) with **Podman** or **Docker**,
**Python 3** with **Pillow**, a C compiler, `curl` and `unzip`. The 3DS toolchain
(devkitPro) runs in its official container, so you don't install it yourself.

```sh
git clone <this repository> smw3ds && cd smw3ds
mkdir -p roms && cp /path/to/your/super-mario-world-usa.sfc roms/
#   optional, for Luigi's All-Stars look:
#   cp "/path/to/Super Mario All-Stars + Super Mario World (USA).sfc" roms/
pip install --user pillow
tools/stage-sd.sh            # builds everything into dist/share/ (nothing from the ROM inside)
```

Then copy the **contents** of `dist/share/` to the root of the 3DS's SD card (the same
layout as a release's zip) and your ROM anywhere on it, and go on as in
[Download and install](#download-and-install) from step 2. This default build holds
nothing from the ROM, so it can be shared.

`tools/stage-sd.sh --with-rom` builds the game data from your ROM **into** the files
instead (`dist/sd/`, same layout), so no ROM has to be on the SD card. **That build
contains data from your ROM. It is for your own use only: don't share or upload it.**

The full guide, including the ROM checksums, Wi-Fi install, the PC reference build and
the automated tests, is in [docs/SETUP.md](docs/SETUP.md); how releases are made, in
[docs/RELEASING.md](docs/RELEASING.md).

## Controls

| 3DS | Game |
|---|---|
| A / B / X / Y | A / B / X / Y |
| L / R | L / R |
| D-pad or Circle Pad | D-pad |
| START / SELECT | START / SELECT |
| Touch the bottom screen | Open the menu (L/R: pages, START or B: back to the game) |
| ZL / ZR (New 3DS) | Save state / load state |
| SELECT + R / SELECT + L (Old 3DS) | Save state / load state |
| SELECT + D-pad left / right | Previous / next save-state slot |

Every button can be remapped on the menu's PAD page (the C-stick and ZL/ZR too), and the
save-state hotkeys on the SAVE page. To quit, use GAME → EXIT GAME, or the HOME Menu.

Settings are saved in `sdmc:/3ds/smw3ds/smw.ini`, the game's battery save and the save
states in `sdmc:/3ds/smw3ds/saves/`. Game data that isn't the unmodified game (a ROM hack)
keeps its own in `saves/hacks/<ROM file name>/`, so it never touches the game's saves.

## Documentation

| Doc | Contents |
|---|---|
| [CHANGELOG.md](CHANGELOG.md) | What changed in each version |
| [docs/SETUP.md](docs/SETUP.md) | ROMs, building, installing, the PC build, testing |
| [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) | Which popular ROM hacks play well, which have issues, and how to report one |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | How the port works: platform layer, menu, GPU renderer, 3D, widescreen, Luigi |
| [docs/CHEATS.md](docs/CHEATS.md) | The cheat menu, invalid values and the glitches they cause |
| [docs/upstream/](docs/upstream/) | The original snesrev/smw README and build guide |

## Credits

- [snesrev/smw](https://github.com/snesrev/smw) and its contributors: the C
  reimplementation of Super Mario World that this port is built on.
- [devkitPro](https://devkitpro.org/), libctru and citro3d: the 3DS toolchain and libraries.
- [makerom](https://github.com/3DSGuy/Project_CTR) and
  [bannertool](https://github.com/diasurgical/bannertool): the .cia build (downloaded at
  build time, not included).
- [Azahar](https://azahar-emu.org/): the 3DS emulator the automated tests run in
  (downloaded on first use, not included).

## License and legal

The code is under the MIT License, like upstream; see [LICENSE.txt](LICENSE.txt).
**Exception:** three files are translations into C of AddmusicK's code
(`src/smw_amk_drv_108.c`, `src/smw_amk_drv_109.c`, `src/smw_amk_c.c`: the sound engine
and sound routines of ROM hacks that use AddmusicK). They are not under the MIT License:
AddmusicK has no formal license, so they follow its community's terms — free,
non-commercial use and redistribution only, with credit kept and the source available;
no commercial use. Builds you share should come with their source.

Credits for AddmusicK: Kipernal (AddmusicK), KungFuFurby and others (AddMusicKFF: KevinM,
Vitor Vilela, HertzDevil and the other AddmusicK contributors), loveemu labo (the N-SPC
disassembly AddmusicK is based on) and C.Bongo.

This is a fan project, not affiliated with or endorsed by Nintendo. *Super Mario World*,
*Super Mario All-Stars*, Mario, Luigi and all related names, graphics, music and sounds
are the property of Nintendo; all other trademarks belong to their owners, and ROM hacks
to their authors. The repository contains no ROMs and nothing extracted from
them (apart from the screenshots above, which show the game running); you must supply your own legally obtained copy of the game.
