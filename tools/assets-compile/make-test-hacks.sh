#!/usr/bin/env bash
# Lunar Magic 3.33 test hacks for tools/assets-check.sh, made from the user's ROM with the
# patches upstream keeps in github.com/snesrev/smw_hacks (assets/util.py's kHackInfo: the
# hack's IPS/BPS + the ROM, patched by a bsdiff file; every file and result SHA-1-checked).
# Writes <main checkout>/.tools/hacks/{enhanced,redrawn,nsmb,return_dino_land}.sfc (git-ignored,
# shared by every worktree). Needs network once (the patches) and makes a venv with bsdiff4.
#   tools/assets-compile/make-test-hacks.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MAIN="$ROOT"
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
H="$MAIN/.tools/hacks"
mkdir -p "$H"
if [ ! -d "$H/smw_hacks/mods" ]; then
  echo "downloading snesrev/smw_hacks ..."
  rm -rf "$H/smw_hacks.tmp" && mkdir -p "$H/smw_hacks.tmp"
  curl -fsSL https://codeload.github.com/snesrev/smw_hacks/tar.gz/refs/heads/main |
    tar -xz -C "$H/smw_hacks.tmp" --strip-components=1
  mv "$H/smw_hacks.tmp" "$H/smw_hacks"
fi
if [ ! -x "$H/venv/bin/python" ]; then
  python3 -m venv "$H/venv"
  "$H/venv/bin/pip" install -q bsdiff4
fi
ROM="$("$ROOT/tools/make-data.sh" --find-rom)"
[ -n "$ROM" ] || { echo "no Super Mario World (USA) ROM in $MAIN/roms/"; exit 1; }
"$H/venv/bin/python" - "$ROOT/assets" "$ROM" "$H" <<'PY'
import hashlib, os, sys
sys.path.insert(0, sys.argv[1])
import util, bsdiff4
rom, out = open(sys.argv[2], 'rb').read(), sys.argv[3]
if (len(rom) & 0x7fff) == 0x200:  # util.get_hacked_variant wants the ROM without a copier header
  rom = rom[0x200:]
assert hashlib.sha1(rom).hexdigest().upper() == util.SMW_SHA1_US, 'not the USA ROM'
mods, bad = os.path.join(out, 'smw_hacks/mods'), 0
for name, (ips_name, ips_hash, diff_name, diff_hash, patched_hash) in util.kHackInfo.items():
  try:
    ips = open(os.path.join(mods, ips_name), 'rb').read()
    assert hashlib.sha1(ips).hexdigest() == ips_hash, ips_name + ': wrong SHA-1'
    diff = open(os.path.join(mods, diff_name), 'rb').read()
    assert hashlib.sha1(diff).hexdigest() == diff_hash, diff_name + ': wrong SHA-1'
    p = bsdiff4.patch(ips + rom, diff)
    assert hashlib.sha1(p).hexdigest() == patched_hash, 'patched ROM: wrong SHA-1'
    open(os.path.join(out, name + '.sfc'), 'wb').write(p)
    print('%-18s %8d bytes  %s' % (name, len(p), os.path.join(out, name + '.sfc')))
  except Exception as e:
    print('%-18s FAILED: %s' % (name, e)); bad = 1
sys.exit(bad)
PY
