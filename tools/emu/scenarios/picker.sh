# Scenario "picker" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# picker: the ROM picker in the ROM-free build, three cold boots on one virtual SD card:
#   1) no game data: the picker at sdmc:/, into roms/snes (labels), changed.sfc (CRC
#   message), the USA ROM: the game starts, smw.ini remembers it; 2) the game starts
#   without the picker; 3) SELECT held at start: the picker. One sheet (frame R-N: run R).
#
# The virtual SD card: the ROM-free build (no RomFS), nothing from the
# game in sdmc:/3ds/smw3ds (no smw.sfc, no smw_assets.dat), and in sdmc:/roms/snes/ the
# USA ROM as "Super Mario World (USA).sfc", a fake smw.zip, changed.sfc (the ROM with one
# code byte changed: a CRC error) and an empty folder zz_empty/. The down presses are
# counted from the folders as this script lists them, with the picker's rules (special
# entries at the root, "..", folders, then ROM files, case-insensitive; '.' names hidden).
#
# Timing (env, frames at 60 fps from power-on): PICKER_AT (first input; the picker must
# be up and reading keys by then), PICKER_HOLD/PICKER_GAP (each press: held, then
# released), PICKER_OPEN (wait after A on a folder), PICKER_MSG (wait after a picked file
# that gives a message; then X, which closes a message without doing anything else),
# PICKER_GAME (frames after the USA ROM's A: building the data, title screen).
# Measured 2026-12-04 in Azahar: the program reaches the data load by frame 20, and a
# ROM-free start shows the title ~150-180 frames after it (data built from the ROM).
# Before the picker exists, run 1 shows the "No ROM" error and the ini check fails.
# shellcheck shell=bash disable=SC2034
ASSETS=romfree      # the ROM-free build (also: no fast start, which would skip the picker)
SCEN_FULL_INTRO=1
SCEN_SHEET_FULL=1   # the picker is on the bottom screen
PICKER_AT="${PICKER_AT:-120}"
PICKER_HOLD="${PICKER_HOLD:-4}"
PICKER_GAP="${PICKER_GAP:-6}"
PICKER_OPEN="${PICKER_OPEN:-40}"
PICKER_MSG="${PICKER_MSG:-60}"
PICKER_GAME="${PICKER_GAME:-480}"
PICKER_USA="Super Mario World (USA).sfc"

# picker_list DIR [root]: the picker's entries for DIR, one per line.
picker_list() {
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
# picker_index DIR [root] ENTRY: ENTRY's row (0 = the first entry).
picker_index() {
  local n
  n="$(picker_list "$1" "${3:+$2}" | grep -nxF -- "${3:-$2}" | cut -d: -f1)"
  [ -n "$n" ] || { echo "picker: no entry ${3:-$2} in $1" >&2; exit 2; }
  echo $((n - 1))
}

scenario_args() {
  local rom t
  rom="$("$ROOT/tools/make-data.sh" --find-rom)"
  [ -n "$rom" ] || { echo "picker: no Super Mario World (USA) ROM in $MAIN/roms/" >&2; exit 2; }
  # The harness put the ROM in the data folder (ASSETS=romfree): the picker test has none.
  rm -f "$SD/3ds/smw3ds/smw.sfc" "$SD/3ds/smw3ds/smw.smc"
  # A fresh roms/snes/ (removed again at the end: no ROM stays on the virtual SD card).
  rm -rf "$SD/roms/snes"
  mkdir -p "$SD/roms/snes/zz_empty"
  cp "$rom" "$SD/roms/snes/$PICKER_USA"
  head -c 300 /dev/urandom > "$SD/roms/snes/smw.zip"
  # changed.sfc: one byte of code changed (the reset routine at $00:8000, file offset
  # 0 + a copier header if there is one), size and header untouched.
  python3 -I - "$rom" "$SD/roms/snes/changed.sfc" <<'PY'
import sys
b = bytearray(open(sys.argv[1], 'rb').read())
o = (512 if len(b) % 1024 == 512 else 0) + 0x0010
b[o] ^= 0xFF
open(sys.argv[2], 'wb').write(b)
PY
  echo "picker: virtual SD root as the picker lists it:"
  picker_list "$SD" root | sed 's/^/  /'
  echo "picker: roms/snes:"
  picker_list "$SD/roms/snes" | sed 's/^/  /'

  # The rows (an unknown entry stops the run here: set -e).
  local n_roms n_snes n_changed n_usa
  n_roms=$(picker_index "$SD" root roms/)
  n_snes=$(picker_index "$SD/roms" snes/)
  n_changed=$(picker_index "$SD/roms/snes" changed.sfc)
  n_usa=$(picker_index "$SD/roms/snes" "$PICKER_USA")
  # The input script: picker_press KEY [COUNT] at frame t (held PICKER_HOLD frames), t moves on.
  ARGS=(); SHOTS1=()
  t=$PICKER_AT
  SHOTS1+=($((t - 1)))                                  # the picker at sdmc:/
  picker_press down "$n_roms"; picker_press a; t=$((t + PICKER_OPEN))
  picker_press down "$n_snes"; picker_press a; t=$((t + PICKER_OPEN))
  SHOTS1+=($((t - 1)))                                  # roms/snes/ with the labels
  picker_press down "$n_changed"; picker_press a; t=$((t + PICKER_MSG))
  SHOTS1+=($((t - 1)))                                  # changed.sfc: the CRC message
  picker_press x; t=$((t + PICKER_OPEN))
  # From changed.sfc to the USA ROM: up to the top first (no wrap: extra ups do nothing),
  # so this works whether the message kept the cursor or put it back on the first row.
  picker_press up "$n_changed"; picker_press down "$n_usa"
  SHOTS1+=($((t - 1)))                                  # the cursor on the USA ROM
  picker_press a
  SHOTS1+=($((t + 60)) $((t + PICKER_GAME / 3)) $((t + PICKER_GAME * 2 / 3)) $((t + PICKER_GAME)))
  ARGS=(--frames $((t + PICKER_GAME + 1)) --shot "${SHOTS:-$(IFS=,; echo "${SHOTS1[*]}")}" "${ARGS[@]}")
}

picker_press() {  # KEY [COUNT]: COUNT presses from frame t (scenario_args' t) on
  local i
  for ((i = 0; i < ${2:-1}; i++)); do
    ARGS+=(--press "$1:$t-$((t + PICKER_HOLD - 1))"); t=$((t + PICKER_HOLD + PICKER_GAP))
  done
}

# picker_run R ARGS...: another cold boot on the same virtual SD card; its frames go in
# out/ as frame_R-NNNNN.png (on the sheet: frame R-NNNNN), its log in picker-runR/.
picker_run() {
  local r=$1 dir="$RUN/picker-run$1" f; shift
  rm -rf "$dir"; mkdir -p "$dir"
  harness "$RUN/save" "$dir" "$@" > "$dir/log.txt" 2>&1 || { tail -20 "$dir/log.txt"; FAILED=1; return; }
  if grep -q "UnmappedAccess" "$dir/log.txt"; then
    echo "picker: run $r: unmapped memory accesses (a crash on hardware):" >&2
    grep -m3 "UnmappedAccess" "$dir/log.txt" >&2; FAILED=1
  fi
  for f in "$dir"/frame_*.png; do [ -f "$f" ] && mv "$f" "$OUT/frame_$r-${f##*_}"; done
}

scenario_after() {
  local ini="$SD/3ds/smw3ds/smw.ini" want="sdmc:/roms/snes/$PICKER_USA"
  FAILED=0
  # Run 1 must have remembered the USA ROM: [Game] Rom = sdmc:/roms/snes/... (with # ; %
  # written as %23 %3B %25; this name has none).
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
    echo "picker: OK, smw.ini remembers the ROM: Rom = $want"
  else
    echo "picker: FAILED: smw.ini has no [Game] Rom = $want; it holds:" >&2
    sed 's/^/  /' "$ini" >&2 2>/dev/null || echo "  (no smw.ini)" >&2
    FAILED=1
  fi
  cp "$ini" "$OUT/smw.ini.run1" 2>/dev/null || true
  # Run 2: the same SD card, nothing pressed: the remembered ROM, the game without the picker.
  picker_run 2 --frames $((PICKER_AT + PICKER_GAME + 1)) \
    --shot "$PICKER_AT,$((PICKER_AT + PICKER_GAME / 2)),$((PICKER_AT + PICKER_GAME))"
  # Run 3: SELECT held from power-on until the picker is up: the picker (in roms/snes/).
  picker_run 3 --frames $((PICKER_AT + 61)) --press select:0-$((PICKER_AT + 20)) \
    --shot "$((PICKER_AT - 1)),$((PICKER_AT + 60))"
  rm -rf "$SD/roms/snes"  # no ROM stays on the virtual SD card
  python3 -I "$ROOT/tools/emu/contact_sheet.py" "$OUT/sheet.png" "$OUT"/frame_*.png --full
  echo "Screenshots of the three runs: $OUT/sheet.png"
  [ "$FAILED" = 0 ] || exit 1
}
