# Scenario "hackswitch" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# hackswitch: a Lunar Magic hack's switch palace switch, from power-on (issue 20261205-133642:
#   it froze the 3DS). Default: Logic World's yellow switch room (level 0x0CA, translevel
#   0x14: the TEST_LEVEL 0x1410CA build sends the first level's door there). The hack's
#   title and intro (A every 90 frames), a level from the overworld, its door into the room,
#   right and jumps onto the switch (~frame 2412), Lunar Magic's switch message with the
#   switch-block icons, back to the overworld and its flying switch blocks (~3150-3320).
#   In the game's default display mode (WIDESCREEN; MODE=original for the 256-wide one).
#   HACKSWITCH_HACK (default <main>/.tools/hacks/web/logic1.sfc) is converted by the
#   console's converter (src/platform/3ds/assets_compile.c --lenient, the PC build of
#   tools/hack-survey/build.sh) into the data folder's smw_assets.dat. Other palaces of
#   that hack: RUN_LEVEL (0x0810C9 green, 0x4511D7 blue, 0x3F11D8 red); the timing may differ.
# shellcheck shell=bash disable=SC2034
SCEN_FULL_INTRO=1      # the fast start's state is the unmodified game's
SCEN_NAME=smw3ds-testlevel-0x1410CA
SCEN_BUILD_ARGS=(TEST_LEVEL=0x1410CA)
SCEN_MODE=             # the game's default, WIDESCREEN
HACKSWITCH_HACK="${HACKSWITCH_HACK:-$MAIN/.tools/hacks/web/logic1.sfc}"

scenario_args() {
  local conv="$ROOT/.tools/hack-survey/assets_compile" f
  [ -z "$ROMFS_ARG" ] || { echo "hackswitch: not with EMBEDDED=1 or ASSETS=romfree" >&2; exit 2; }
  [ "${ASSETS:-dat}" = dat ] || { echo "hackswitch: only with the default ASSETS=dat" >&2; exit 2; }
  [ -f "$HACKSWITCH_HACK" ] || { echo "hackswitch: no $HACKSWITCH_HACK" >&2; exit 2; }
  [ -x "$conv" ] || "$ROOT/tools/hack-survey/build.sh" > /dev/null
  "$conv" "$HACKSWITCH_HACK" "$SD/3ds/smw3ds/smw_assets.dat" --lenient > "$RUN/hackswitch-convert.txt" 2>&1 ||
    { echo "hackswitch: the converter refused the hack:" >&2; cat "$RUN/hackswitch-convert.txt" >&2; exit 2; }
  rm -f "$SD/3ds/smw3ds/luigi_assets.dat"
  ARGS=(--frames 3400 --shot "${SHOTS:-1950,2420,2440,2500,3200,3260,3330,3399}"
        --press start:420-424 --press a:540-544 --press a:620-624 --press right:1900-2700)
  for f in $(seq 900 90 3400); do ARGS+=(--press "a:$f-$((f + 6))"); done
  for f in $(seq 1900 40 2700); do ARGS+=(--press "b:$f-$((f + 12))"); done
}
