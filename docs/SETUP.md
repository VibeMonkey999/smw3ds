# Building, installing and testing

Everything here was developed and tested on Linux (x86-64). The scripts are POSIX shell and
bash, so macOS or WSL may work, but that is untested.

## 1. What you need

| For | Packages |
|---|---|
| The 3DS build | **Podman** (or Docker: set `CONTAINER=docker`), **Python 3** with **Pillow**, a C compiler (`cc`), `curl`, `unzip` |
| The PC reference build | the above, plus **SDL2** development files and `make` |
| `tools/emu-video.sh` (optional) | `ffmpeg` |

For example, on Fedora: `sudo dnf install podman python3-pillow gcc make curl unzip SDL2-devel`;
on Debian/Ubuntu: `sudo apt install podman python3-pil gcc make curl unzip libsdl2-dev`.

The 3DS toolchain (devkitPro: devkitARM, libctru, citro3d) is **not** installed on your
system: `tools/build-3ds.sh` runs it from the official `devkitpro/devkitarm` container
image, pinned to a tag in the script (override with `DEVKITARM_IMAGE=...`). The first
build pulls it (~1-2 GB). If you have devkitPro installed natively instead,
`make -C src/platform/3ds` works directly (with `DEVKITPRO`/`DEVKITARM` set).

The `.cia` tools (makerom, bannertool) are downloaded, checked against pinned SHA-256
hashes and built/run in the same container by `tools/cia/fetch-tools.sh`, which the build
calls by itself. Without network access, `NO_CIA=1` builds only the `.3dsx`.

## 2. ROMs

The repository contains no game data. Put your own ROM dumps in `roms/` (git ignores the
folder; file names don't matter, the scripts recognise the ROMs by content):

| ROM | Needed? | SHA-1 (without the 512-byte SMC header, if your file has one) |
|---|---|---|
| Super Mario World (USA) | **Required** | `6B47BB75D16514B6A476AA0C73A683A2A4C18765` |
| Super Mario All-Stars + Super Mario World (USA) | Optional | `d245e41a2b590f7d63666b0772cbddfb26f254a2` |
| Super Mario All-Stars + Super Mario World (Europe) | Optional, instead of the USA one | `be560f0a8de05e432b34be768198ef3defb13cb6` |

The All-Stars ROM is only used for Luigi's look: with it, Luigi gets his own All-Stars
sprites (the menu's LUIGI LOOK option can still pick the original); without it, he looks
as in the original game (Mario's sprites in Luigi's colours). Nothing else depends on it.
Both All-Stars versions give the same result, byte for byte.

**Never commit or share the ROMs, or anything made from them** (`*.dat`, the builds in
`dist/`, the banner in `.tools/banner/`).

## 3. Game data

`tools/make-data.sh` makes the game data from the ROMs in `roms/` into `dist/romfs/`:

- `smw_assets.dat` (~860 KB): the game's graphics, music and tables, made by upstream's
  `assets/restool.py`. It includes a copy of the ROM: the PC build uses it to run the
  original game alongside and compare (see section 6), and the 3DS build reads a few
  ROM bytes from it where invalid cheat values make the game read past a table
  ([CHEATS.md](CHEATS.md), "glitch fidelity").
- `luigi_assets.dat` (~23 KB, optional): Luigi's All-Stars graphics, made by
  `assets/extract_luigi.py`. It finds the data by following the All-Stars ROM's own code,
  so it stops with an error rather than guessing when given an unknown version.

```sh
tools/make-data.sh                     # (re)make both, from roms/
tools/make-data.sh path/to/smw.sfc     # from a ROM elsewhere
tools/make-data.sh --if-missing        # only what isn't there yet
ALLSTARS_ROM=none tools/make-data.sh   # leave Luigi's All-Stars look out
```

The build scripts below call it for you. To run the extractors by hand (the ROM path must
be absolute):

```sh
python3 assets/restool.py --rom "$PWD/roms/Super Mario World (USA).sfc"
python3 assets/extract_luigi.py --rom "$PWD/roms/Super Mario All-Stars + Super Mario World (USA).sfc"
```

## 4. 3DS build

```sh
tools/stage-sd.sh           # game data + build + dist/sd/, ready for the SD card
tools/build-3ds.sh          # just the program: src/platform/3ds/smw3ds.3dsx and smw3ds.cia
tools/build-3ds.sh clean
```

`tools/stage-sd.sh` builds the game data **into** the `.3dsx` and the `.cia` (their RomFS),
and makes the `.cia`'s icon, banner and banner sound from your ROM. Copy the *contents*
of `dist/sd/` to the root of the SD card:

```
sdmc:/3ds/smw3ds/smw3ds.3dsx       # Homebrew Launcher
sdmc:/cias/smw3ds.cia              # or install this one with FBI (then you can delete it)
```

Either file is all the game needs. On its first start the game creates
`sdmc:/3ds/smw3ds/` for its settings (`smw.ini`) and saves (`saves/`); the `.3dsx` and
the installed `.cia` share them.

A plain `tools/build-3ds.sh` build has no game data inside. It reads
`sdmc:/3ds/smw3ds/smw_assets.dat` (and `luigi_assets.dat`) from the SD card instead. When
both exist, the copy inside the program wins, since it always matches the program's
version. Without either, the game shows an error screen saying so.

**Sound** needs the console's DSP firmware, dumped once to `sdmc:/3ds/dspfirm.cdc` with the
[DSP1](https://github.com/zoogie/DSP1) homebrew. Without it the game runs silently and the
bottom screen says so.

### Over Wi-Fi (no SD card swapping)

| Goal | On the 3DS | On the PC |
|---|---|---|
| Try a build right now | Homebrew Launcher → press **Y** (NetLoader) | `tools/send-3ds.sh` |
| Install or update the files on the SD card | start **ftpd** (e.g. from Universal-Updater) | `tools/ftp-push.sh <address ftpd shows>` |

- `send-3ds.sh` builds (data inside), sends the `.3dsx` with `3dslink` and starts it. It
  finds the 3DS on the network by itself, or takes its address
  (`tools/send-3ds.sh 192.168.1.50`).
- `ftp-push.sh` builds both files (data inside) and uploads them to `sdmc:/3ds/smw3ds/`
  and `sdmc:/cias/` (ftpd's default port 5000).
- Both remember the last address in `.tools/3ds-ip`. PC and 3DS must be on the same network.

### Version

The port's version is in [VERSION](../VERSION). The build passes it and the git revision
to the game, which shows them on the start-up console, on the menu's DEBUG page and as
the `.cia`'s title version. Save states remember the version that made them and refuse to
load in another one (the battery save is not affected).

## 5. Controls and settings

See the [README](../README.md#controls) for the buttons. Everything else is on the
bottom-screen menu (touch the screen): pages GAME, VIDEO, SOUND, PAD, SAVE, CHEATS and
DEBUG, switched with L/R. The settings are written to `sdmc:/3ds/smw3ds/smw.ini` about a
second after a change; deleting that file restores the defaults. The battery save is
`sdmc:/3ds/smw3ds/saves/smw.srm` (with a `.bak` copy), the save states
`saves/state1.sav` to `state10.sav`.

## 6. PC reference build

The PC build is upstream's SDL2 version of the game. It doesn't have the 3DS features, but
it is the reference for the game logic: it can run the original ROM in an emulator next to
the C code and compare the two after every frame.

```sh
tools/make-data.sh
cp dist/romfs/smw_assets.dat .
make -j"$(nproc)"
./smw
```

Its settings are in `smw.ini`, its controls and the compare/snapshot features are
described in [docs/upstream/README.md](upstream/README.md), and builds for other
systems in [docs/upstream/BUILDING.md](upstream/BUILDING.md).

### Rules for changes to the shared game code

The game code (`src/smw_*.c`, `src/snes/`, `src/*.c`) is shared with the PC build. The
port's changes to it are small hooks behind compile-time flags (`SMW_WIDESCREEN`,
`SMW_LUIGI`, `SMW_CHEATS`, `SMW_FIX_UPSTREAM_BUGS`, `PPU_FAST_RENDERER`, ...; the full
list is in `src/platform/3ds/Makefile`). With no flags defined, the PC build behaves
exactly like upstream, so its compare mode stays a valid correctness test. Everything
that calls libctru or citro3d stays in `src/platform/3ds/`. Upstream's source files use
CRLF line endings; keep them when editing.

## 7. Testing

### Automated emulator test (no 3DS needed)

```sh
tools/emu-test.sh play          # new file → overworld → Yoshi's Island 1, display modes
tools/emu-test.sh help          # every scenario (one file each in tools/emu/scenarios/)
tools/emu-test.sh stats         # Old 3DS settings, menu on the DEBUG page
tools/emu-test.sh play old      # any scenario on Old 3DS settings
TEST_LEVEL=0x105 tools/emu-test.sh play   # Yoshi's Island 1 leads to another level instead
PLAYER=luigi tools/emu-test.sh play       # as Luigi (PLAYER=2p: 2 PLAYER GAME)
MODE=original tools/emu-test.sh play      # in another display mode
```

This runs the build in the [Azahar](https://azahar-emu.org/) emulator's libretro core (a
pinned version, downloaded to `.tools/` on first use) through a small headless frontend,
`tools/emu/retro_harness.c`. No window opens. It presses buttons on a fixed schedule and
writes to `.tools/emu-run/out/`:

- `frame_NNNNN.png`: both screens (top 400×240 above bottom 320×240)
- `sheet.png`: all screenshots in one labelled image
- `audio.wav`: everything the game played; `log.txt`: the emulator's log and audio levels

The virtual SD card is `.tools/emu-run/save/Azahar/sdmc/`; the script puts the game data
there (from `dist/romfs/`, made if missing). `EMBEDDED=1` tests a build with the data
inside instead, `CIA=1` the `.cia`'s program.

By default a run skips the title screen and the intro (**fast start**): it loads a save
state made on the overworld right after the intro (made once, with one full intro, in
`.tools/emu-states/`) and shifts the button script to match, so `play` takes about 30
seconds. Screenshots are numbered by emulator frame counted from power-on.
`FULL_INTRO=1` plays everything from power-on; `SHOTS=...` picks the screenshot frames (the
run ends at the last one). Several runs can go at once with `NO_BUILD=1` and their own
`EMU_RUN_DIR=...`; at most `EMU_SLOTS` emulators run at the same time (default: one per 6
CPU cores).

`EMU_OPTS="--video $PWD/run.mkv"` records every frame losslessly, and
`tools/emu-video.sh run.mkv .tools/emu-run/out/audio.wav out.mp4` turns that into a
shareable video with sound.

**The emulator's timing is not the console's.** Use it for "does it work"; only real
hardware (ideally an Old 3DS) gives performance numbers. `PROFILE=1 tools/emu-test.sh stats`
(or `tools/send-3ds.sh --profile` on the console) builds a version that shows per-stage
renderer times on the DEBUG page.

### Renderer checks

```sh
tools/ppu-check.sh                     # PC: random PPU states + 7200 gameplay frames
FUZZ_TRIALS=20000 tools/ppu-check.sh   # more random states
```

The 3DS CPU renderer (`src/platform/3ds/ppu_fast.c`) must match upstream's PPU pixel for
pixel; this check must print `OK` twice after any change to it. On a mismatch it saves
both frames as PNG in `.tools/ppu-check/`.

The GPU renderer is checked in the emulator: `COMPARE=1 tools/emu-test.sh play` builds a
version that, every 20th frame, also draws the frame with the CPU renderer and saves both
to the virtual SD card's `3ds/smw3ds/compare/`:

```sh
python3 tools/emu/compare_summary.py .tools/emu-run/save/Azahar/sdmc/3ds/smw3ds/compare
python3 tools/emu/compare_view.py <that folder> out.png 012 013   # CPU | GPU | difference
```

### Game-logic checks (PC, compare mode)

These run the original ROM next to the C code, with the 3DS build's game-logic flags, and
compare RAM, VRAM, OAM and palettes after every frame:

```sh
tools/glitch-check.sh                  # invalid cheat values: the C code must match the SNES
tools/fuzz-check.sh all 7000-7003      # random input in every level, 4 setups each
```

### Widescreen on the PC

```sh
tools/wide-levels.sh                                    # every level on contact sheets (~30 s)
PLAY=1 tools/wide-pc.sh 2600 --level 0x105 --press right:2000-2600 --dump 1950,2599
```

These build the widescreen game logic with upstream's software renderer drawing the
400-pixel-wide view, headless; the frames go to `.tools/wide/out/`.

## 8. Repository layout

| Path | What |
|---|---|
| `src/smw_*.c`, `src/snes/`, `src/*.c` | upstream's C reimplementation of the game and the SNES hardware it needs, plus the port's hooks |
| `src/smw_wide.c`, `src/smw_luigi.c`, `src/smw_cheats.c`, ... | the port's game-side features (widescreen, Luigi, cheats) |
| `src/platform/3ds/` | everything 3DS: main loop, GPU and CPU renderers, 3D, audio, input, bottom-screen menu, save states |
| `assets/` | upstream's asset extractor (`restool.py`) and the All-Stars Luigi extractor |
| `tools/` | build, install and test scripts (`tools/emu/`: the emulator harness and scenarios; `tools/banner/`: the `.cia` banner; `tools/cia/`: makerom/bannertool setup and the `.rsf`) |
| `smb1/`, `smbll/` | upstream's partial Super Mario Bros. / Lost Levels code, built into the PC program, unused by the port |
| `docs/` | this guide, [ARCHITECTURE.md](ARCHITECTURE.md), [CHEATS.md](CHEATS.md), and upstream's original docs |
