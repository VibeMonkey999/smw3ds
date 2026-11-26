#!/usr/bin/env bash
# A shareable video of an emulator run: the harness's lossless capture (--video FILE.mkv,
# e.g. EMU_OPTS="--video $PWD/run.mkv" tools/emu-test.sh ...) and the run's audio.wav,
# muxed into an H.264/AAC .mp4, scaled 2x (nearest neighbour), with a strip under the
# screens showing the emulator frame and the time, so a moment can be pointed at.
#
#   tools/emu-video.sh [--right RIGHT.mkv] RUN.mkv AUDIO.wav OUT.mp4 [FROM_FRAME [TO_FRAME]]
#
# --right: 3D, two runs of one TEST_STEREO build (TEST_STEREO=left gives RUN.mkv, =right
# RIGHT.mkv): both eyes' top screens side by side (left eye left), the bottom screen once.
# FROM/TO: emulator frames (the harness's numbering, frame_NNNNN.png; with the fast start
# that is the scenario's frame minus 2250). The shown frame is that numbering too.
# Needs ffmpeg with libopenh264 (Fedora's ffmpeg-free has no libx264) and drawtext.
set -euo pipefail
RIGHT=
[ "${1:-}" = --right ] && { RIGHT=$2; shift 2; }
[ $# -ge 3 ] || { sed -n '2,13s/^# \{0,1\}//p' "$0" >&2; exit 2; }
IN=$1 WAV=$2 OUT=$3 FROM=${4:-0} TO=${5:-}
FPS=$(ffprobe -v error -select_streams v:0 -show_entries stream=r_frame_rate -of csv=p=0 "$IN")
FONT=$(fc-match -f '%{file}' monospace)
SS=$(python3 -c "from fractions import Fraction as F; print(float($FROM / F('$FPS')))")
DUR=()
[ -n "$TO" ] && DUR=(-t "$(python3 -c "from fractions import Fraction as F; print(float(($TO - $FROM + 1) / F('$FPS')))")")
INPUTS=(-ss "$SS" "${DUR[@]}" -i "$IN" -ss "$SS" "${DUR[@]}" -i "$WAV")
TEXT="frame %{frame_num}    %{pts\\:hms}"
LAYOUT="[0:v]null"
if [ -n "$RIGHT" ]; then  # top screens (400x240) side by side; the bottom (320x240 at x 40) once
  INPUTS+=(-ss "$SS" "${DUR[@]}" -i "$RIGHT")
  LAYOUT="[0:v]split[l0][l1];[l0]crop=400:240:0:0[lt];[2:v]crop=400:240:0:0[rt];"
  LAYOUT+="[l1]crop=320:240:40:240,pad=800:240:240:0:black[bot];[lt][rt]hstack[top];[top][bot]vstack"
  TEXT+="    3D\\: left eye | right eye"
fi
VF="$LAYOUT,scale=iw*2:ih*2:flags=neighbor,pad=iw:ih+40:0:0:black"
VF+=",drawtext=fontfile=$FONT:fontsize=26:fontcolor=white:x=12:y=h-33"
VF+=":start_number=$FROM:text='$TEXT'[v]"
ffmpeg -hide_banner -loglevel error -y "${INPUTS[@]}" -filter_complex "$VF" -map '[v]' -map 1:a \
  -c:v libopenh264 -b:v 8M -pix_fmt yuv420p \
  -c:a aac -b:a 192k -shortest -movflags +faststart "$OUT"
echo "video: $OUT ($(ffprobe -v error -show_entries format=duration -of csv=p=0 "$OUT") s)"
