# Scenario "luigipick" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# luigipick: the All-Stars ROM picked for Luigi's look from the menu (GAME page, LUIGI
#   ROM), browsed to by hand: no luigi_assets.dat, the USA All-Stars ROM in sdmc:/luigipick/
#   (a folder the search doesn't look in) with Super Mario World and a file of zeros next
#   to it. As Luigi in Yoshi's Island 1: the menu, LUIGI ROM, SCAN SD (finds nothing),
#   into luigipick/ (labels), Super Mario World (its message), the All-Stars ROM: the
#   menu says the look is made, LUIGI LOOK and LUIGI ROM change; START, walk (Luigi's
#   All-Stars look). At the end: the luigi_assets.dat the game wrote ==
#   assets/extract_luigi.py's from that ROM, byte for byte.
# luigiscan (scenario of its own, luigiscan.sh): SCAN SD finds the ROM instead.
#
# Timing (env, frames at 60 fps): LUIGIPICK_HOLD/LUIGIPICK_GAP (each press: held, then
# released), LUIGIPICK_OPEN (wait after A on a folder or the picker opening),
# LUIGIPICK_MSG (wait after a press that gives a message), LUIGIPICK_MAKE (after A on the
# ROM or SCAN SD that finds it: reading 2.5 MB, SHA-1, the graphics, the picker closing;
# the menu's message stays 180 frames).
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1      # the picker is on the bottom screen
PLAYER="${PLAYER:-luigi}"
LUIGI_ASSETS=0         # no luigi_assets.dat from the PC: the game makes it
LUIGIPICK_HOW="${LUIGIPICK_HOW:-browse}"
LUIGIPICK_HOLD="${LUIGIPICK_HOLD:-4}"
LUIGIPICK_GAP="${LUIGIPICK_GAP:-6}"
LUIGIPICK_OPEN="${LUIGIPICK_OPEN:-40}"
LUIGIPICK_MSG="${LUIGIPICK_MSG:-40}"
LUIGIPICK_MAKE="${LUIGIPICK_MAKE:-150}"

# luigipick_rom REGION: the All-Stars + World ROM of that region (USA, Europe) in roms/.
luigipick_rom() {
  python3 -I - "$MAIN/roms" "$1" <<'PY'
import hashlib, os, sys
want = {'USA': 'd245e41a2b590f7d63666b0772cbddfb26f254a2',
        'Europe': 'be560f0a8de05e432b34be768198ef3defb13cb6'}[sys.argv[2]]
d = sys.argv[1]
for n in sorted(os.listdir(d)) if os.path.isdir(d) else []:
    p = os.path.join(d, n)
    if os.path.isfile(p) and os.path.getsize(p) < 16 << 20:
        b = open(p, 'rb').read()
        if hashlib.sha1(b[512:] if len(b) % 1024 == 512 else b).hexdigest() == want:
            print(p)
            break
PY
}

# luigipick_index DIR ENTRY [root]: ENTRY's row in the picker (0 = the first): its rules
# (at the root SCAN SD first; elsewhere ".."; folders, then .sfc/.smc/.zip/.7z files,
# case-insensitive; '.' names hidden).
luigipick_index() {
  python3 -I - "$1" "$2" "${3:-}" <<'PY'
import os, sys
d, entry, root = sys.argv[1], sys.argv[2], sys.argv[3] == 'root'
out = ['SCAN SD' if root else '..']
names = [n for n in os.listdir(d) if not n.startswith('.')]
out += sorted((n + '/' for n in names if os.path.isdir(os.path.join(d, n))), key=str.lower)
out += sorted((n for n in names if os.path.isfile(os.path.join(d, n))
               and os.path.splitext(n)[1].lower() in ('.sfc', '.smc', '.zip', '.7z')), key=str.lower)
if entry not in out:
    sys.exit('luigipick: no entry %s in %s (%s)' % (entry, d, out))
print(out.index(entry))
PY
}

luigipick_press() {  # KEY [COUNT]: COUNT presses from frame t on
  local i
  for ((i = 0; i < ${2:-1}; i++)); do
    ARGS+=(--press "$1:$t-$((t + LUIGIPICK_HOLD - 1))"); t=$((t + LUIGIPICK_HOLD + LUIGIPICK_GAP))
  done
}

scenario_args() {
  local smw t shots=() n_dir n_smw n_rom
  [ -z "$ROMFS_ARG" ] || { echo "luigipick: not with EMBEDDED=1 (the data is inside)" >&2; exit 2; }
  smw="$("$ROOT/tools/make-data.sh" --find-rom)"
  # The ROM and the other files never stay on the virtual SD card for later runs.
  trap 'rm -rf "$SD/luigipick" "$SD/allstars.sfc" "$SD/3ds/smw3ds/luigi_assets.tmp"' EXIT
  rm -rf "$SD/luigipick" "$SD/allstars.sfc" "$SD/3ds/smw3ds/luigi_assets.dat"
  if [ "$LUIGIPICK_HOW" = scan ]; then
    # The Europe ROM, with a copier header, at the SD root (a folder the search looks in),
    # and a luigi_assets.dat that isn't usable: the game doesn't search at start (there
    # is a file), so only SCAN SD finds the ROM, and its file replaces the old one.
    LUIGIPICK_ROM="$(luigipick_rom Europe)"
    [ -n "$LUIGIPICK_ROM" ] || { echo "luigiscan: no All-Stars + SMW (Europe) ROM in $MAIN/roms/" >&2; exit 2; }
    { head -c 512 /dev/zero; cat "$LUIGIPICK_ROM"; } > "$SD/allstars.sfc"
    { printf 'SMWLUIGI'; head -c 56 /dev/zero; } > "$SD/3ds/smw3ds/luigi_assets.dat"
  else
    LUIGIPICK_ROM="$(luigipick_rom USA)"
    [ -n "$LUIGIPICK_ROM" ] || { echo "luigipick: no All-Stars + SMW (USA) ROM in $MAIN/roms/" >&2; exit 2; }
    [ -n "$smw" ] || { echo "luigipick: no Super Mario World (USA) ROM in $MAIN/roms/" >&2; exit 2; }
    mkdir -p "$SD/luigipick"
    LUIGIPICK_NAME="Super Mario All-Stars + Super Mario World (USA).sfc"
    cp "$LUIGIPICK_ROM" "$SD/luigipick/$LUIGIPICK_NAME"
    cp "$smw" "$SD/luigipick/Super Mario World (USA).sfc"
    head -c $((0x280000)) /dev/zero > "$SD/luigipick/zeros.sfc"
    n_dir=$(luigipick_index "$SD" luigipick/ root)
    n_smw=$(luigipick_index "$SD/luigipick" "Super Mario World (USA).sfc")
    n_rom=$(luigipick_index "$SD/luigipick" "$LUIGIPICK_NAME")
  fi
  # Yoshi's Island 1 as Luigi (original look), walk a bit; the menu (GAME page, cursor on
  # PLAYER), down: LUIGI ROM (LUIGI LOOK is off: no data), A: the picker (on SCAN SD).
  ARGS=("${INTRO[@]}" --press right:2900-2940 --touch 160,120:2960-2962 --press down:2972-2974)
  shots+=(2950 2990)
  t=3000
  luigipick_press a; t=$((t + LUIGIPICK_OPEN)); shots+=($((t - 1)))       # the picker's root
  if [ "$LUIGIPICK_HOW" = scan ]; then
    luigipick_press a; shots+=($((t + 10))); t=$((t + LUIGIPICK_MAKE)); shots+=($((t - 1)))  # SCAN SD: made, the menu
  else
    luigipick_press a; t=$((t + LUIGIPICK_MSG)); shots+=($((t - 1)))      # SCAN SD: nothing found
    luigipick_press down "$n_dir"; luigipick_press a; t=$((t + LUIGIPICK_OPEN))
    luigipick_press down "$n_smw"; luigipick_press a; t=$((t + LUIGIPICK_MSG))
    shots+=($((t - 1)))                                                   # labels, SMW's message
    luigipick_press up "$n_smw"; luigipick_press down "$n_rom"
    luigipick_press a; shots+=($((t + 10))); t=$((t + LUIGIPICK_MAKE)); shots+=($((t - 1)))  # reading; made: the menu
  fi
  # Back to the game: Luigi's All-Stars look.
  luigipick_press start; ARGS+=(--press "right:$((t + 20))-$((t + 80))")
  shots+=($((t + 90)))
  ARGS=(--frames $((t + 91)) --shot "$(IFS=,; echo "${shots[*]}")" "${ARGS[@]}")
}

scenario_after() {
  local made="$SD/3ds/smw3ds/luigi_assets.dat" want="$RUN/luigipick-want.dat" name=luigipick
  [ "$LUIGIPICK_HOW" = scan ] && name=luigiscan
  python3 "$ROOT/assets/extract_luigi.py" --rom "$LUIGIPICK_ROM" -o "$want" > /dev/null
  if cmp -s "$made" "$want"; then
    echo "$name: OK, the game made luigi_assets.dat ($(stat -c %s "$made") bytes) == extract_luigi.py's"
  else
    echo "$name: FAILED: $( [ -f "$made" ] && echo "the game's luigi_assets.dat differs" || echo "no luigi_assets.dat written")" >&2
    exit 1
  fi
  if [ -e "$SD/3ds/smw3ds/luigi_assets.tmp" ]; then
    echo "$name: FAILED: luigi_assets.tmp left behind" >&2
    exit 1
  fi
}
