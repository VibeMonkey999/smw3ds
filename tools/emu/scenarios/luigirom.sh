# Scenario "luigirom" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# luigirom: Luigi's All-Stars look made on the console: no luigi_assets.dat on the virtual
#   SD card, the All-Stars ROM at its root (with a copier header) and a decoy .sfc of the
#   same size in roms/; the start-up screen, then LUIGI GAME into Yoshi's Island 1. At the
#   end: the luigi_assets.dat the game wrote == assets/extract_luigi.py's, byte for byte
# shellcheck shell=bash disable=SC2034
SCEN_FULL_INTRO=1           # the extraction runs at power-on, which a fast start skips
PLAYER="${PLAYER:-luigi}"
scenario_args() {
  local rom
  rom="$(python3 -I - "$MAIN/roms" <<'PY'
import hashlib, os, sys
want = {'be560f0a8de05e432b34be768198ef3defb13cb6', 'd245e41a2b590f7d63666b0772cbddfb26f254a2'}
d = sys.argv[1]
for n in sorted(os.listdir(d)) if os.path.isdir(d) else []:
    p = os.path.join(d, n)
    if os.path.isfile(p) and os.path.getsize(p) < 16 << 20:
        b = open(p, 'rb').read()
        if hashlib.sha1(b[512:] if len(b) % 1024 == 512 else b).hexdigest() in want:
            print(p)
            break
PY
)"
  [ -n "$rom" ] || { echo "luigirom: no All-Stars + SMW ROM in $MAIN/roms/" >&2; exit 2; }
  [ -f "$DATA/luigi_assets.dat" ] || { echo "luigirom: no $DATA/luigi_assets.dat to compare with" >&2; exit 2; }
  [ -z "$ROMFS_ARG" ] || { echo "luigirom: not with EMBEDDED=1 (the data is inside)" >&2; exit 2; }
  # The ROM and the decoy never stay on the virtual SD card for later runs.
  trap 'rm -f "$SD/allstars.sfc" "$SD/roms/decoy.sfc"' EXIT
  rm -f "$SD/3ds/smw3ds/luigi_assets.dat"
  { head -c 512 /dev/zero; cat "$rom"; } > "$SD/allstars.sfc"
  mkdir -p "$SD/roms"
  head -c $((0x280000)) /dev/zero > "$SD/roms/decoy.sfc"
  LUIGI_SHOTS="${LUIGI_SHOTS:-60,150,300,2950}"
  ARGS=(--frames 2960 --shot "$LUIGI_SHOTS" "${INTRO[@]}" --press right:2900-2960)
}
scenario_after() {
  local made="$SD/3ds/smw3ds/luigi_assets.dat"
  if cmp -s "$made" "$DATA/luigi_assets.dat"; then
    echo "luigirom: OK, the game made luigi_assets.dat ($(stat -c %s "$made") bytes) == extract_luigi.py's"
  else
    echo "luigirom: FAILED: $( [ -f "$made" ] && echo "the game's luigi_assets.dat differs" || echo "no luigi_assets.dat written")" >&2
    exit 1
  fi
}
