# Scenario "romkept" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# romkept: a build with the game data inside (EMBEDDED=1, as tools/stage-sd.sh --with-rom makes)
#   starts with smw.ini remembering a ROM picked in the ROM-free build (the two share
#   sdmc:/3ds/smw3ds/smw.ini). Nothing is pressed: the game must read and convert that ROM
#   (assets_rom.c) and reach the title, without the
#   picker; smw.ini must still remember the ROM. Issue 20261204-184625.
# shellcheck shell=bash disable=SC2034
EMBEDDED=1
SCEN_FULL_INTRO=1   # the data load at power-on is what this checks
SCEN_SHEET_FULL=1   # the picker would be on the bottom screen
ROMKEPT_ROM="sdmc:/roms/snes/Super Mario World (USA).sfc"
SCEN_INI=$'[Game]\nRom = '"$ROMKEPT_ROM"

scenario_args() {
  local rom
  rom="$("$ROOT/tools/make-data.sh" --find-rom)"
  [ -n "$rom" ] || { echo "romkept: no Super Mario World (USA) ROM in $MAIN/roms/" >&2; exit 2; }
  rm -rf "$SD/roms/snes"
  mkdir -p "$SD/roms/snes"
  cp "$rom" "$SD/roms/snes/${ROMKEPT_ROM##*/}"
  # 120: where the picker would be up; then the title from the ROM's data.
  ARGS=(--frames 500 --shot "${SHOTS:-120,250,350,499}")
}

scenario_after() {
  rm -rf "$SD/roms/snes"  # no ROM stays on the virtual SD card
  if grep -qxF "Rom = $ROMKEPT_ROM" "$SD/3ds/smw3ds/smw.ini" 2>/dev/null; then
    echo "romkept: OK, smw.ini still remembers the ROM (look at the sheet: title, no picker)"
  else
    echo "romkept: FAILED: smw.ini no longer remembers $ROMKEPT_ROM; it holds:" >&2
    sed 's/^/  /' "$SD/3ds/smw3ds/smw.ini" >&2 2>/dev/null || echo "  (no smw.ini)" >&2
    exit 1
  fi
}
