# Scenario "hackmidway" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# hackmidway: a Lunar Magic hack's midway entrance with its own settings (issue
#   20261205-152037: "dying after the checkpoint and reentering the level spawns you in the
#   floor"). Default: All in a Day's World, Pom's Cavern (level 0x101, translevel 0x25): the
#   TEST_LEVEL 0x4101 build makes the first level tile entered from the overworld that level,
#   TEST_MIDWAY=1 enters it at its midway point (with star power, a death undone). The hack's
#   title and intro (A every 90 frames), the overworld, the level: Mario has to stand at
#   X 0x9C0, Y 0x160 (the ROM's), not in the floor at X 0x910 (before the fix).
#   HACKMIDWAY_HACK (default <main>/.tools/hacks/web/allday.sfc) is converted by the
#   console's converter (src/platform/3ds/assets_compile.c --lenient, the PC build of
#   tools/hack-survey/build.sh) into the data folder's smw_assets.dat. Another level:
#   RUN_LEVEL=0x4xxx (a level on the overworld); the timing may differ.
# shellcheck shell=bash disable=SC2034
SCEN_FULL_INTRO=1      # the fast start's state is the unmodified game's
SCEN_NAME=smw3ds-testlevel-0x4101
SCEN_BUILD_ARGS=(TEST_LEVEL=0x4101 TEST_MIDWAY=1)
HACKMIDWAY_HACK="${HACKMIDWAY_HACK:-$MAIN/.tools/hacks/web/allday.sfc}"

scenario_args() {
  local conv="$ROOT/.tools/hack-survey/assets_compile" f
  [ -z "$ROMFS_ARG" ] || { echo "hackmidway: not with EMBEDDED=1 or ASSETS=romfree" >&2; exit 2; }
  [ "${ASSETS:-dat}" = dat ] || { echo "hackmidway: only with the default ASSETS=dat" >&2; exit 2; }
  [ -f "$HACKMIDWAY_HACK" ] || { echo "hackmidway: no $HACKMIDWAY_HACK" >&2; exit 2; }
  [ -x "$conv" ] || "$ROOT/tools/hack-survey/build.sh" > /dev/null
  "$conv" "$HACKMIDWAY_HACK" "$SD/3ds/smw3ds/smw_assets.dat" --lenient > "$RUN/hackmidway-convert.txt" 2>&1 ||
    { echo "hackmidway: the converter refused the hack:" >&2; cat "$RUN/hackmidway-convert.txt" >&2; exit 2; }
  rm -f "$SD/3ds/smw3ds/luigi_assets.dat"
  ARGS=(--frames 3000 --shot "${SHOTS:-1800,2100,2400,2700,2999}"
        --press start:420-424 --press a:540-544 --press a:620-624)
  for f in $(seq 900 90 3000); do ARGS+=(--press "a:$f-$((f + 6))"); done
}
