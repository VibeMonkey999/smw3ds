# Building, installing and testing

Just want to play? Download a release instead: see the README's
[Download and install](../README.md#download-and-install). This guide is for building the
port yourself and for its tests.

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
`dist/`, the banner in `.tools/banner/`). Only `.tools/banner/original/` is ours: the
port's own icon, banner and sound (`tools/banner/original.py`), which builds made without
your ROM use.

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
tools/stage-sd.sh           # ROM-free build → dist/share/, ready for the SD card (can be shared)
tools/stage-sd.sh --with-rom  # the game data from your ROM inside → dist/sd/ (yours only)
tools/build-3ds.sh          # just the program: src/platform/3ds/smw3ds.3dsx and smw3ds.cia
tools/build-3ds.sh clean
```

`tools/stage-sd.sh` makes the ROM-free build by default (next section): nothing from the
ROM inside, the game asks for the ROM on the SD card in its ROM picker.

`tools/stage-sd.sh --with-rom` builds the game data **into** the `.3dsx` and the `.cia`
(their RomFS) instead, and makes the `.cia`'s icon, banner and banner sound from your ROM.
Copy the *contents* of `dist/sd/` (or `dist/share/` for the default build) to the root
of the SD card:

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
version. Without either, the game opens the ROM picker (below).

### Shared builds: the ROM picked on the console

`tools/stage-sd.sh` (the default; `--rom-free` is accepted too) makes a build that holds
nothing from the ROM (`dist/share/`: no game data inside at all, original icon and
banner), so it can be shared; the releases are this build. It needs no ROM to build
(with a ROM in `roms/`, it also checks that no piece of it ended up in the files). Whoever
plays it copies their own Super Mario World (USA) ROM (`.sfc` or `.smc`, with or without
a 512-byte copier header) anywhere on the SD card. On the first start the **ROM picker**
opens: a file browser from the SD root (D-pad, A opens a folder or picks a file, B goes
up, L/R page, touch works too). Each `.sfc`/`.smc` is labelled from its header (USA,
JAPAN, EUROPE, a hack's Lunar Magic version (LM 2.53) or ROM HACK, SA-1, EXLOROM, NOT SMW;
`.zip`/`.7z`: UNZIP IT); only the USA game can
be picked, and only if it's the unmodified one (checked by its CRC-32). The
All-Stars ROM is labelled ALL-STARS: it's for Luigi's look (LUIGI ROM, below). The game
data is then built from it by the port's built-in converter (the same one as for ROM
hacks; about a second) and the game starts. Lunar Magic ROM hacks can be picked
too (not SA-1, or hacks over 4 MB): the box says what of the hack's own code runs (UberASM, custom
sprites, AddmusicK), whether it should play (green) or some of its custom code may not run
(orange), and when its music may crackle on an Old 3DS (see the README's ROM hacks section).

The picked ROM is remembered (`[Game] Rom = ...` in `smw.ini`) and loaded at every
start; if it's gone or changed, the picker opens again and says why. To play another
one, press **CHANGE ROM** on the menu's GAME page (above RESET GAME; it shows where the
current data came from: BUILT-IN, DATA FILE or ROM FILE): the picker opens over the paused game, and the
game restarts with what you pick, no restart of the program (save files stay; B at the
root or START goes back without changing anything). **Holding SELECT while the game
starts** opens the picker too. Builds with the game data inside, and
`smw_assets.dat` in the data folder, are listed at the top of the root as well; a ROM
picked in such a build is converted the same way.
Until something is picked, the first source found is used as before: the data inside
the program, `smw_assets.dat`, then `smw.sfc`/`smw.smc` in `sdmc:/3ds/smw3ds/`.

**Luigi's All-Stars look without the PC:** copy the All-Stars ROM (USA or Europe,
`.sfc`/`.smc`, any file name, SMC header or not) to the SD card, then in the menu's GAME
page press **LUIGI ROM**: the ROM picker opens for it. Browse to the ROM and press A, or
use **SCAN SD** at the top of the root to have the game look for it in
`sdmc:/3ds/smw3ds/`, the SD card root, `sdmc:/roms/`, `sdmc:/roms/snes/` and the folder of
the picked Super Mario World ROM. That reads the 2.5 MB ROM once (about a second); the
result is kept as `sdmc:/3ds/smw3ds/luigi_assets.dat` (replacing the one there was),
after which the ROM isn't needed any more, and LUIGI ROM says READY. With no
`luigi_assets.dat` at all (none inside the program, none on the SD card) the game also
does that search by itself at start. Other files cost nothing: only `.sfc`/`.smc` files of
the All-Stars ROM's exact size and header title are read, and its SHA-1 must match.
While a ROM hack is loaded, LUIGI ROM and LUIGI LOOK aren't on the GAME page and a hack's
Luigi always has the hack's own graphics: the All-Stars look is only for the unmodified
game (LUIGI LOOK's setting stays as it is for it). The same goes for HALLOWEEN PALETTE: a
hack shows the Special World's passed look as its ROM does on the SNES.

**Sound** needs the console's DSP firmware, dumped once to `sdmc:/3ds/dspfirm.cdc` with the
[DSP1](https://github.com/zoogie/DSP1) homebrew. Without it the game runs silently and the
bottom screen says so.

### Over Wi-Fi (no SD card swapping)

| Goal | On the 3DS | On the PC |
|---|---|---|
| Try a build right now | Homebrew Launcher → press **Y** (NetLoader) | `tools/send-3ds.sh` |
| Install or update the files on the SD card | start **ftpd** (e.g. from Universal-Updater) | `tools/ftp-push.sh <address ftpd shows>` |

- `send-3ds.sh` builds (ROM-free, as `stage-sd.sh`), sends the `.3dsx` with `3dslink`
  and starts it. It finds the 3DS on the network by itself, or takes its address
  (`tools/send-3ds.sh 192.168.1.50`).
- `ftp-push.sh` builds both files (ROM-free) and uploads them to `sdmc:/3ds/smw3ds/`
  and `sdmc:/cias/` (ftpd's default port 5000).
- Both take `--with-rom` for the build with the game data from your ROM inside (then no
  ROM has to be on the SD card, and Luigi has his All-Stars look from `roms/`).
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
`saves/state1.sav` to `state10.sav`. That folder is the unmodified game's, whichever way
it was loaded (built-in data, `smw_assets.dat` or the USA ROM). Other game data (a ROM
hack, or a `smw_assets.dat` made from one) has its own folder with the same files,
`saves/hacks/<name>/`: `<name>` is the ROM file's name without its extension
(`smw_assets` for a `smw_assets.dat`), so a renamed ROM starts with empty saves and a
new version of a hack under the same name keeps them. CHANGE ROM switches the folder
with the game.

Test setting (AddmusicK music crackling on an Old 3DS): where the
sound is generated. In `smw.ini`, `[Sound]` `AudioCore = auto` (the default: core 1 on an
Old 3DS, core 2 on a New 3DS), `1`, `2` or `main` (the main core, next to the game, at a
higher priority than it). (`idle` was a test that was removed; an `smw.ini` that still has
it gets `auto`.) The game keeps a line written by hand (it writes `AudioCore` back only
when it isn't `auto`). The DEBUG page's footer button `C1 50%` switches it live and isn't
saved: right / A steps audio's share of core 1 (80 to 30 %), then `MAIN`, then back to
core 1 (New 3DS: `C2` and `MAIN`). The page's AUDIO line names the core; its line 8 shows
the sound chip's work per block (`SPC`, `DSP`, ms). A second test, `[Sound]`
`ApuCode = auto` (the default), `o3`, `o2` or `os`:
which compiled copy of the sound chip code runs. `auto` is `os` while an AddmusicK hack's
music plays (the smallest copy fits an Old 3DS's instruction cache best: ~23 % less work
per block there) and `o3` for the game's own sound; the sound is the same with each. The
game writes `ApuCode` back only when it isn't `auto`. A third, `[Sound]` `AmkDriver = c`
(the default) or `spc700`: an AddmusicK hack's sound
engine done in C where it is a known AddmusicK version (1.0.5-1.0.11, an earlier 1.0.x,
1.0.5 built with the P-switch song as a sound effect), or always on the
emulated SPC700 as before; the sound is the same. With a hack, the DEBUG page's line 8 then
reads `WAKE x SPC x C x DSP x` and which engine plays (`1.0.8`: that version in C,
`<1.0.5` an AddmusicK before 1.0.5, `1.0.5 PSW` 1.0.5 with `!PSwitchIsSFX`;
`SPC700`: an engine the C driver doesn't know; `?`: not known yet, e.g. right after a song
upload; `OFF`: `AmkDriver = spc700`). The game writes `AmkDriver` back only when it is
`spc700`.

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

- `frame_NNNNN.png`: both screens (top 400×240 above bottom 320×240), pixel-exact: the
  harness undoes the core's one-row shift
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
