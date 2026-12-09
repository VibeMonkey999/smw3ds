# Releasing

Every tag `vX.Y.Z` pushed to GitHub runs the release workflow
([.github/workflows/release.yml](../.github/workflows/release.yml)). It builds the ROM-free 3DS
build (the same as `tools/stage-sd.sh`, nothing from the game inside) and makes a **draft**
release "smw3ds X.Y.Z" with:

- `smw3ds-X.Y.Z.zip`: `3ds/smw3ds/smw3ds.3dsx`, `cias/smw3ds.cia`, `README.txt` (what to
  copy where, the ROM picker) and `LICENSE.txt`, in the SD card's folders
- `smw3ds.3dsx` and `smw3ds.cia` on their own, and `SHA256SUMS`
- notes: the version's section of `CHANGELOG.md`
- public repository only: `smw3ds-cia-qr.png` (also in `SHA256SUMS`), a QR code of the
  release's own `smw3ds.cia` download link, shown at the end of the notes with "Install
  with FBI" (FBI → Remote Install → Scan QR Code downloads and installs it). The image is a
  release file, so it shows once the draft is published

The runner has no ROM, and needs none: the build has no game data inside. The console
makes the game data from the player's own Super Mario World (USA) ROM with the port's
built-in converter (the same one that converts ROM hacks; the USA ROM is recognized by its
CRC-32). So the release builds from the source alone, with no secret and nothing made
from a ROM. `tools/release/ci-build.sh` is what the workflow runs; it runs the same way on
your PC.

## One-time setup (in each repository that makes releases)

**Settings → Actions → General**: Actions allowed. The workflow asks for
`contents: write` itself (to create the release). Nothing else is needed.

## Each release

1. `VERSION` holds X.Y.Z. In `CHANGELOG.md`, the heading of the changes since the last
   release must name that same version when you tag: rename `## [1.1.0] - Unreleased` to
   the version in `VERSION` (it may have moved on, e.g. `1.1.2`) and the date,
   `## [1.1.2] - 2026-12-20`. Commit.
2. Tag and push the tag: `git tag vX.Y.Z && git push origin main vX.Y.Z`. The workflow
   fails at once if the tag isn't `v` + `VERSION`. A few minutes later the draft is on the
   repository's Releases page.
3. For the public repository: bring its tree up to the same commit's snapshot, commit, tag
   `vX.Y.Z` there and push the tag: it builds its own draft the same way, from its own source.
4. Download each draft's `smw3ds-X.Y.Z.zip` and `SHA256SUMS` into an empty folder and,
   with the tag checked out, check it against your ROM:

   ```sh
   tools/release/verify.sh ~/Downloads/smw3ds-X.Y.Z/smw3ds-X.Y.Z.zip [path/to/rom]
   ```

   It checks the zip's files and sums, that the `.3dsx` and `.cia` have no RomFS (no game
   data inside), that icon and banner are the port's own art, and that no 32-byte
   piece of the ROM is anywhere outside the program's code. It must end with `verified`.
   Inside the program's code, upstream's C code has tables from the game, so pieces there
   are only counted; to compare them too, build the tag yourself (`tools/stage-sd.sh`) and
   add `ELF=src/platform/3ds/smw3ds.elf` in front of the command.
5. Publish the draft (Edit → Publish release).

## QR codes

`tools/release/qr.py URL OUT.png [--scale N]` makes a QR code PNG (standard library only,
so the runner needs nothing extra; 8 px per module by default, large enough for the 3DS's
camera aimed at a monitor). `ci-build.sh` makes the release's code when the workflow says
the repository is public (`REPO_PRIVATE` = `github.event.repository.private` is `false`):
downloads from a private repository's releases need a login that FBI can't give, so a
private repository's release has no QR code. Locally, `QR_REPO=owner/repo
tools/release/ci-build.sh` (TAG default `v` + `VERSION`) makes one to look at.

The README's code, `docs/images/install-qr.png`, holds GitHub's link to the newest
release's `.cia`, which never changes, so it needs no update per release. To make it again
(e.g. if the repository moves):

```sh
python3 -I tools/release/qr.py \
  https://github.com/VibeMonkey999/smw3ds/releases/latest/download/smw3ds.cia \
  docs/images/install-qr.png
```

## Building a tag again

To build a tag again (e.g. after a failed run): **Actions → Release → Run workflow**
with the tag. It replaces a draft's files and notes; a published release is left alone.
