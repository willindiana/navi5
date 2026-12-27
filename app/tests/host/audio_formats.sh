#!/usr/bin/env bash
# Navi5 — every accepted container and codec, with generated files.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
out="$root/build/host-tests/audio-formats"
rm -rf "$out"
mkdir -p "$out"
make() { ffmpeg -v error -y "$@"; }
# A rising tone: every moment sounds different, so a wrong seek shows. The second
# source is too quiet for 16 bits, so it only survives a 24-bit or float path.
tone='aevalsrc=0.3*sin(2*PI*(220*t+60*t*t))|0.2*sin(2*PI*(330*t+40*t*t)):s=44100:d=3.17'
quiet='aevalsrc=0.000005*sin(2*PI*440*t):s=48000:d=1'
make -f lavfi -i "$tone" -sample_fmt s16 "$out/reference.flac"
make -f lavfi -i 'sine=frequency=880:sample_rate=44100:duration=0.6' -ac 2 "$out/next.flac"
make -f lavfi -i 'color=c=red:s=64x64:d=0.04' -frames:v 1 "$out/cover.png"
convert() { make -i "$out/reference.flac" "$@"; }
convert -c:a alac "$out/alac.m4a"
convert -c:a pcm_s16le "$out/pcm.wav"
convert -c:a pcm_s16be "$out/pcm.aiff"
convert -c:a wavpack "$out/pack.wv"
convert -c:a flac "$out/flac.mka"
convert -c:a pcm_s16le "$out/pcm.mka"
convert -c:a vorbis -strict experimental "$out/vorbis.ogg"
convert -c:a vorbis -strict experimental "$out/vorbis.webm"
convert -c:a libopus "$out/opus.webm"
convert -c:a aac "$out/aac.mka"
convert -c:a wmav1 -b:a 128k "$out/one.wma"
convert -c:a wmav2 -b:a 128k "$out/two.wma"
# Cover art beside the audio, as music taggers store it.
make -i "$out/reference.flac" -i "$out/cover.png" -map 0 -map 1 -c:a alac -c:v copy -disposition:v attached_pic "$out/cover.m4a"
make -i "$out/reference.flac" -i "$out/cover.png" -map 0 -map 1 -c:a pcm_s16be -c:v copy -write_id3v2 1 "$out/cover.aiff"
make -i "$out/reference.flac" -attach "$out/cover.png" -metadata:s:t mimetype=image/png -c:a flac "$out/cover.mka"
make -f lavfi -i 'color=c=blue:s=64x64:r=10:d=3' -i "$out/reference.flac" -map 0 -map 1 -c:v mjpeg -c:a flac "$out/video.mka"
make -f lavfi -i "$quiet" -c:a pcm_s24le "$out/quiet24.wav"
make -f lavfi -i "$quiet" -c:a pcm_f32le "$out/quietf32.wav"
make -f lavfi -i "$quiet" -c:a pcm_s24be "$out/quiet24.aiff"
make -f lavfi -i "$quiet" -c:a alac -sample_fmt s32p "$out/quiet24.m4a"
make -f lavfi -i "$quiet" -c:a wavpack -sample_fmt s32p "$out/quiet24.wv"
make -f lavfi -i "$quiet" -c:a pcm_s16le "$out/quiet16.wav"
make -f lavfi -i 'sine=frequency=440:sample_rate=48000:duration=1' -ac 6 -c:a pcm_s24le "$out/surround.wav"
make -f lavfi -i 'sine=frequency=440:sample_rate=48000:duration=1' -c:a pcm_u8 "$out/eight.wav"
# Refused by name, though FFmpeg could read them.
make -i "$out/reference.flac" -c:a tta "$out/refused.tta"
make -i "$out/reference.flac" -c:a pcm_mulaw "$out/refused.wav"
make -i "$out/reference.flac" -c:a ac3 "$out/refused.mka"
make -i "$out/reference.flac" -c:a ac3 "$out/refused.ac3"
make -i "$out/reference.flac" -c:a alac "$out/refused.caf"
python3 - "$out" <<'PY'
# Cut short, and with damage in the middle: what a failed copy leaves behind.
from pathlib import Path
import random, sys
root = Path(sys.argv[1])
noise = random.Random(5)
for name in ('alac.m4a', 'pcm.wav', 'pcm.aiff', 'pack.wv', 'flac.mka', 'vorbis.ogg', 'opus.webm', 'two.wma'):
    data = (root / name).read_bytes()
    (root / f'cut-{name}').write_bytes(data[:len(data) * 2 // 5])
    broken = bytearray(data)
    for start in range(len(data) // 5, len(data), len(data) // 5):
        broken[start:start + 200] = noise.randbytes(len(broken[start:start + 200]))
    (root / f'broken-{name}').write_bytes(broken)
    broken = bytearray(data)
    for at in range(8, min(4096, len(data)), 37):
        broken[at] = noise.randrange(256)
    (root / f'header-{name}').write_bytes(broken)
PY
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -I "$root/app/src" $(pkg-config --cflags libavformat libavcodec libswresample libavutil libcurl) \
    "$root/app/tests/host/audio_formats_test.cpp" "$root/app/src/app/audio_player.cpp" \
    $(pkg-config --libs libavformat libavcodec libswresample libavutil libcurl) -o "$out/audio-formats-test"
python3 "$root/app/tests/host/stream_server.py" "$out" audio-formats-test
