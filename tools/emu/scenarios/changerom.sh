# Scenario "changerom" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# changerom: CHANGE ROM on the menu's GAME page, without a restart of the program (R12).
#   The game starts with smw_assets.dat (found at start, not picked) and is played into
#   Yoshi's Island 1. Menu, GAME page, CHANGE ROM (value DATA FILE), A: the picker over
#   the paused game; B at its root: back to the menu. A again, into changerom/ (labels),
#   changed.sfc (the CRC message, nothing changes), the USA ROM: the game converts it
#   (assets_rom.c) and restarts (title screen, the menu hidden, "SAME
#   GAME DATA": the USA ROM's data is the .dat's, byte for byte). Then SAVE page, UNDO
#   RESET: back in the level where Mario was (the undo kept for the same data).
#   At the end: smw.ini remembers the ROM (the picker only returns once the ROM's data
#   loaded; the program's debug output isn't in the harness log, so the restart message
#   on the sheet is the other half of the proof), no unmapped memory access (harness).
#
# The virtual SD card: smw_assets.dat in the data folder (the harness's), and in sdmc:/changerom/
# the USA ROM and changed.sfc (one code byte changed). Removed at the end.
#
# Timing (env, frames at 60 fps, full-intro numbering): CHANGEROM_HOLD/CHANGEROM_GAP (each
# press: held, then released), CHANGEROM_OPEN (wait after the picker opening or A on a
# folder), CHANGEROM_MSG (wait after a press that gives a message), CHANGEROM_GAME (after
# A on the USA ROM: the data built, the game restarted, the title screen).
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1      # the picker is on the bottom screen
CHANGEROM_HOLD="${CHANGEROM_HOLD:-4}"
CHANGEROM_GAP="${CHANGEROM_GAP:-6}"
CHANGEROM_OPEN="${CHANGEROM_OPEN:-40}"
CHANGEROM_MSG="${CHANGEROM_MSG:-60}"
CHANGEROM_GAME="${CHANGEROM_GAME:-420}"
CHANGEROM_USA="Super Mario World (USA).sfc"

# changerom_list DIR [root]: the picker's entries for DIR, one per line (its rules:
# at the root the built-in data and smw_assets.dat if there, elsewhere ".."; folders,
# then .sfc/.smc/.zip/.7z files, case-insensitive; '.' names hidden).
changerom_list() {
  local romfs_dat=0 sd_dat=0
  if [ "${2:-}" = root ]; then
    [ -n "$ROMFS_ARG" ] && [ -f "$ROMFS_ARG/smw_assets.dat" ] && romfs_dat=1
    [ -f "$SD/3ds/smw3ds/smw_assets.dat" ] && sd_dat=1
  fi
  python3 -I - "$1" "${2:-}" "$romfs_dat" "$sd_dat" <<'PY'
import os, sys
d, where, romfs_dat, sd_dat = sys.argv[1], sys.argv[2], sys.argv[3] == '1', sys.argv[4] == '1'
out = []
if where == 'root':
    if romfs_dat: out.append('BUILT-IN GAME DATA')
    if sd_dat: out.append('SMW_ASSETS.DAT')
else:
    out.append('..')
names = [n for n in os.listdir(d) if not n.startswith('.')]
out += sorted((n + '/' for n in names if os.path.isdir(os.path.join(d, n))), key=str.lower)
out += sorted((n for n in names if os.path.isfile(os.path.join(d, n))
               and os.path.splitext(n)[1].lower() in ('.sfc', '.smc', '.zip', '.7z')), key=str.lower)
print('\n'.join(out))
PY
}
changerom_index() {  # DIR [root] ENTRY: ENTRY's row (0 = the first entry)
  local n
  n="$(changerom_list "$1" "${3:+$2}" | grep -nxF -- "${3:-$2}" | cut -d: -f1)"
  [ -n "$n" ] || { echo "changerom: no entry ${3:-$2} in $1" >&2; exit 2; }
  echo $((n - 1))
}

changerom_press() {  # KEY [COUNT]: COUNT presses from frame t on
  local i
  for ((i = 0; i < ${2:-1}; i++)); do
    ARGS+=(--press "$1:$t-$((t + CHANGEROM_HOLD - 1))"); t=$((t + CHANGEROM_HOLD + CHANGEROM_GAP))
  done
}

scenario_args() {
  local rom t shots=() n_dir n_changed n_usa
  [ -z "$ROMFS_ARG" ] || { echo "changerom: not with EMBEDDED=1 or ASSETS=romfree (the .dat run is the test)" >&2; exit 2; }
  [ "${ASSETS:-dat}" = dat ] || { echo "changerom: only with the default ASSETS=dat" >&2; exit 2; }
  rom="$("$ROOT/tools/make-data.sh" --find-rom)"
  [ -n "$rom" ] || { echo "changerom: no Super Mario World (USA) ROM in $MAIN/roms/" >&2; exit 2; }
  rm -rf "$SD/changerom"
  mkdir -p "$SD/changerom"
  cp "$rom" "$SD/changerom/$CHANGEROM_USA"
  python3 -I - "$rom" "$SD/changerom/changed.sfc" <<'PY'
import sys
b = bytearray(open(sys.argv[1], 'rb').read())
o = (512 if len(b) % 1024 == 512 else 0) + 0x0010   # a code byte of the reset routine
b[o] ^= 0xFF
open(sys.argv[2], 'wb').write(b)
PY
  echo "changerom: virtual SD root as the picker lists it:"
  changerom_list "$SD" root | sed 's/^/  /'
  n_dir=$(changerom_index "$SD" root changerom/)
  n_changed=$(changerom_index "$SD/changerom" changed.sfc)
  n_usa=$(changerom_index "$SD/changerom" "$CHANGEROM_USA")

  # Yoshi's Island 1, walk a bit; the menu (GAME page, cursor on PLAYER), down past the
  # Luigi rows, PLAY WITH MENU, WHILE PLAYING and MENU THEME to CHANGE ROM.
  ARGS=("${INTRO[@]}" --press right:2900-2940 --touch 160,120:2960-2962)
  t=2972
  changerom_press down $((LUIGI_ROWS + 3)); t=$((t + 10)); shots+=($((t - 1)))  # CHANGE ROM: DATA FILE
  changerom_press a; t=$((t + CHANGEROM_OPEN)); shots+=($((t - 1)))             # the picker's root
  changerom_press b; t=$((t + CHANGEROM_OPEN)); shots+=($((t - 1)))             # B: the menu again
  changerom_press a; t=$((t + CHANGEROM_OPEN))
  changerom_press down "$n_dir"; changerom_press a; t=$((t + CHANGEROM_OPEN))
  changerom_press down "$n_changed"; changerom_press a; t=$((t + CHANGEROM_MSG))
  shots+=($((t - 1)))                                                           # changed.sfc: refused
  changerom_press up "$n_changed"; changerom_press down "$n_usa"
  changerom_press a; shots+=($((t + 10)))                                       # loading
  shots+=($((t + 120)) $((t + CHANGEROM_GAME)))                                 # restarted: title
  t=$((t + CHANGEROM_GAME + 10))
  # SAVE page (R x4 from GAME), down 3 to UNDO RESET, A, START: back in Yoshi's Island 1.
  ARGS+=(--touch "160,120:$t-$((t + 2))"); t=$((t + 12))
  changerom_press r 4; changerom_press down 3; t=$((t + 10)); shots+=($((t - 1)))  # UNDO RESET
  changerom_press a; t=$((t + 20)); changerom_press start
  ARGS+=(--press "right:$((t + 20))-$((t + 60))"); shots+=($((t + 70)))
  ARGS=(--frames $((t + 71)) --shot "${SHOTS:-$(IFS=,; echo "${shots[*]}")}" "${ARGS[@]}")
}

scenario_after() {
  local ini="$SD/3ds/smw3ds/smw.ini" want="sdmc:/changerom/$CHANGEROM_USA" failed=0
  rm -rf "$SD/changerom"  # no ROM stays on the virtual SD card
  if python3 -I - "$ini" "$want" <<'PY'
import sys
sec, rom = '', None
try:
    lines = open(sys.argv[1], encoding='utf-8', errors='replace').read().splitlines()
except OSError:
    lines = []
for l in lines:
    s = l.strip()
    if s.startswith('['): sec = s.strip('[]').strip().lower()
    elif sec == 'game' and '=' in s and s.split('=', 1)[0].strip().lower() == 'rom':
        rom = s.split('=', 1)[1].strip()
sys.exit(0 if rom == sys.argv[2] else 1)
PY
  then
    echo "changerom: OK, smw.ini remembers the ROM: Rom = $want"
  else
    echo "changerom: FAILED: smw.ini has no [Game] Rom = $want; it holds:" >&2
    sed 's/^/  /' "$ini" >&2 2>/dev/null || echo "  (no smw.ini)" >&2
    failed=1
  fi
  [ "$failed" = 0 ] || exit 1
}
