# Scenario "amkhack" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# amkhack: a ROM hack with AddmusicK music (default nsmb.sfc): power-on, title, intro, a level; audio per second
#   The data folder's smw_assets.dat is the hack's (restool.py -f on AMK_HACK, default
#   <main>/.tools/hacks/nsmb.sfc, made by tools/assets-compile/make-test-hacks.sh; also
#   e.g. AMK_HACK=<main>/.tools/hacks/web/smb3levels.sfc; a .dat is used as it is, e.g. a
#   survey hack's hack.dat for hacks restool.py refuses). Nothing is picked, so the game
#   starts with it. Runs AMK_FRAMES frames (default 3000) with the usual power-on presses
#   (title, file select, the intro message, onto the overworld and into a level, with
#   jumps), then prints the audio level per second from audio.wav and fails if the music
#   plays in less than a third of the seconds (src/smw_amk.c; the development notes 2026-12-04).
#   SPC_CACHE_OFF=1: the emulated SPC700 without its decode cache ("[Menu] SpcCache = off";
#   src/snes/spc_decode.h), for its gain (A/B; PROFILE=1: SPC/DSP/AUDIO in profile.txt).
# shellcheck shell=bash disable=SC2034
SCEN_FULL_INTRO=1      # the fast start's state is the unmodified game's
[ "${SPC_CACHE_OFF:-0}" = 1 ] && SCEN_INI=$'[Menu]\nSpcCache = off'
AMK_HACK="${AMK_HACK:-$MAIN/.tools/hacks/nsmb.sfc}"
AMK_FRAMES="${AMK_FRAMES:-3000}"

scenario_args() {
  local hack_dir
  [ -z "$ROMFS_ARG" ] || { echo "amkhack: not with EMBEDDED=1 or ASSETS=romfree" >&2; exit 2; }
  [ "${ASSETS:-dat}" = dat ] || { echo "amkhack: only with the default ASSETS=dat" >&2; exit 2; }
  [ -f "$AMK_HACK" ] || { echo "amkhack: no $AMK_HACK (tools/assets-compile/make-test-hacks.sh)" >&2; exit 2; }
  hack_dir="$RUN/amkhack-data"
  rm -rf "$hack_dir"; mkdir -p "$hack_dir"
  if [ "${AMK_HACK%.dat}" != "$AMK_HACK" ]; then  # already converted (e.g. a survey's hack.dat)
    cp "$AMK_HACK" "$hack_dir/smw_assets.dat"
  else
    (cd "$hack_dir" && python3 "$ROOT/assets/restool.py" --rom "$AMK_HACK" -f > log.txt 2>&1) ||
      { echo "amkhack: restool.py -f failed on the hack:" >&2; cat "$hack_dir/log.txt" >&2; exit 2; }
  fi
  cp "$hack_dir/smw_assets.dat" "$SD/3ds/smw3ds/smw_assets.dat"
  rm -f "$SD/3ds/smw3ds/luigi_assets.dat"
  ARGS=(--frames "$AMK_FRAMES" --shot "${SHOTS:-450,900,1900,2400,$((AMK_FRAMES - 1))}"
        "${INTRO[@]}" --press right:2750-2999 --press b:2800-2815 --press b:2900-2915)
}

scenario_after() {
  rm -rf "$RUN/amkhack-data"  # nothing made from the hack stays behind
  python3 -I - "$OUT/audio.wav" <<'PY'
import sys, wave, array
w = wave.open(sys.argv[1]); sr = w.getframerate(); n = w.getnframes()
d = array.array('h', w.readframes(n))
secs = []
for s in range(n // sr):
    seg = d[s * sr * 2:(s + 1) * sr * 2]
    secs.append(round((sum(x * x for x in seg) / len(seg)) ** 0.5))
print("amkhack: audio rms per second:", " ".join(map(str, secs)))
loud = sum(r >= 200 for r in secs)
print(f"amkhack: {loud} of {len(secs)} seconds with sound (rms >= 200)")
if loud < len(secs) // 3:  # title, intro, overworld and level each have their song
    print("amkhack: FAILED: the hack's music doesn't play"); sys.exit(1)
PY
}
