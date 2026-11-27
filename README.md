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

**This repository contains no game data.** You need your own Super Mario World ROM; the
build extracts what it needs from it on your computer.

## Screenshots

Both screens, in the *Widescreen* display mode with the menu's *LEVEL* theme.

| Title screen | Yoshi's Island 2 as Luigi (All-Stars look) |
|:---:|:---:|
| ![Title screen](docs/images/title.png) | ![Yoshi's Island 2 as Luigi](docs/images/yi2-luigi.png) |
| **Overworld with the menu open** | **The main map** |
| ![Overworld with the menu open](docs/images/overworld-menu.png) | ![The main map](docs/images/mainmap.png) |

## Features

- Runs at full speed on **Old and New 3DS / 2DS** (New 3DS models use the faster CPU mode).
- **Three display modes** for the 400×240 top screen: *Original* (256×224, pixel for
  pixel), *Stretched* (fills the screen, optional smoothing) and *Widescreen* (the default:
  the game shows more of the level to the sides, still pixel for pixel; screens that can't
  be widened are shown as Original).
- **Stereoscopic 3D** for all gameplay, in the style of Nintendo's *3D Classics*: the
  backgrounds, the play layer, sprites and blocks each get their own depth. The 3D slider
  sets the strength; background dimming and blur can be turned off.
- **Play as Mario or Luigi.** The player-select screen adds *LUIGI GAME*. By default Luigi
  looks as in the original game (Mario's sprites in Luigi's colours). If you also have the
  *Super Mario All-Stars + Super Mario World* ROM, the build can take Luigi's own All-Stars
  sprites from it. The choice is remembered per save file. The original alternating
  *2 PLAYER GAME* is still there.
- **Bottom-screen menu** (tap the touch screen; the game pauses): display and 3D options,
  sound volumes, button remapping, 10 save-state slots with undo, a cheat menu (power-ups,
  item box, Yoshi colours, lives, unlock all levels, level select, and more), menu themes
  (the *LEVEL* theme shows the current level's background live on the bottom screen) and
  a debug page with performance numbers.
- **Faithful game logic**, inherited from snesrev/smw, which can check itself against the
  original ROM frame by frame. A few places where the C version differed from the SNES
  game are fixed in this port.
- Builds as a **.3dsx** (Homebrew Launcher) and a **.cia** (installable on the HOME Menu,
  with an icon, banner and banner sound taken from your ROM).

Not implemented: wireless multiplayer.

## Quick start

You need a Linux PC (other systems are untested) with **Podman** or **Docker**,
**Python 3** with **Pillow**, a C compiler, `curl` and `unzip`. The 3DS toolchain
(devkitPro) runs in its official container, so you don't install it yourself.

```sh
git clone <this repository> smw3ds && cd smw3ds
mkdir -p roms && cp /path/to/your/super-mario-world-usa.sfc roms/
#   optional, for Luigi's All-Stars look:
#   cp "/path/to/Super Mario All-Stars + Super Mario World (USA).sfc" roms/
pip install --user pillow
tools/stage-sd.sh            # builds everything into dist/sd/
```

Then copy the **contents** of `dist/sd/` to the root of the 3DS's SD card:

```
sdmc:/3ds/smw3ds/smw3ds.3dsx   start it from the Homebrew Launcher
sdmc:/cias/smw3ds.cia          or install this one with FBI (then you can delete it)
```

The game data is built into both files, so either one is all you need. For sound, the
console needs its DSP firmware dumped once (`sdmc:/3ds/dspfirm.cdc`, made by the
[DSP1](https://github.com/zoogie/DSP1) homebrew); without it the game runs silently.

**The files in `dist/` contain data from your ROM. They are for your own use only: don't
share or upload them.**

The full guide, including the ROM checksums, Wi-Fi install, the PC reference build and
the automated tests, is in [docs/SETUP.md](docs/SETUP.md).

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
states in `sdmc:/3ds/smw3ds/saves/`.

## Documentation

| Doc | Contents |
|---|---|
| [docs/SETUP.md](docs/SETUP.md) | ROMs, building, installing, the PC build, testing |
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

This is a fan project, not affiliated with or endorsed by Nintendo. *Super Mario World*,
*Super Mario All-Stars*, Mario, Luigi and all related names, graphics, music and sounds
are the property of Nintendo. The repository contains no ROMs and nothing extracted from
them (apart from the screenshots above, which show the game running); you must supply your own legally obtained copy of the game.
