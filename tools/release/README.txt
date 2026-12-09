smw3ds @VERSION@ - Super Mario World for the Nintendo 3DS
=========================================================

This is a fan-made native 3DS port of Super Mario World, based on snesrev/smw (a C
reimplementation of the game). It holds nothing from the game: you need your own copy
of Super Mario World (USA) as a ROM file.

What to copy where
------------------
Copy the folders in this zip to the root of your SD card (either file is enough):

  3ds/smw3ds/smw3ds.3dsx   -> sdmc:/3ds/smw3ds/smw3ds.3dsx   (start it from the Homebrew Launcher)
  cias/smw3ds.cia          -> sdmc:/cias/smw3ds.cia          (or install it with FBI, then delete it)

Your ROM
--------
Copy your Super Mario World (USA) ROM (.sfc or .smc, with or without a 512-byte copier
header, any file name) anywhere on the SD card, e.g. sdmc:/roms/snes/. On the first
start the ROM picker opens: browse with the D-pad (A opens a folder or picks a file, B
goes up, L/R page, touch works too) and pick the ROM. Only the unmodified USA game can
be picked as Super Mario World; Lunar Magic ROM hacks (not SA-1 or ExLoROM) can be
picked too. The game data is built from it (about a second) and the game starts.

The picked ROM is remembered (sdmc:/3ds/smw3ds/smw.ini) and loaded at every start. To
play another one, use CHANGE ROM on the menu's GAME page, or hold SELECT while the game
starts. Settings and saves are kept in sdmc:/3ds/smw3ds/; the .3dsx and the installed
.cia share them.

LICENSE.txt is the license of the source code. Super Mario World is a trademark of
Nintendo; this port is not affiliated with or endorsed by Nintendo.
