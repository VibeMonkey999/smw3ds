# Scenario "luigiscan" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# luigiscan: as luigipick, but SCAN SD finds the ROM: the All-Stars ROM (Europe, with a
#   copier header) at the SD root and a luigi_assets.dat that isn't usable (so the game
#   doesn't search at start). The menu, LUIGI ROM, SCAN SD: the look is made and the file
#   replaced; START, walk. At the end: luigi_assets.dat == extract_luigi.py's.
# shellcheck shell=bash disable=SC2034
LUIGIPICK_HOW=scan
# shellcheck source=luigipick.sh
. "$SCENARIOS/luigipick.sh"
