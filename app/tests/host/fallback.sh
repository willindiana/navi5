#!/usr/bin/env bash
# Navi5 — songs only the server can convert, against a loopback server that behaves
# like Navidrome's stream endpoint. SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
out="$root/build/host-tests/fallback"
rm -rf "$out"
mkdir -p "$out"
ffmpeg -v error -y -f lavfi -i 'aevalsrc=0.3*sin(2*PI*(220*t+30*t*t))|0.2*sin(2*PI*(330*t+20*t*t)):s=44100:d=6.17' \
    -sample_fmt s16 "$out/song.flac"
ffmpeg -v error -y -i "$out/song.flac" -c:a tta "$out/song.tta"
ffmpeg -v error -y -f lavfi -i 'sine=frequency=880:sample_rate=44100:duration=0.6' -ac 2 "$out/next.flac"
# Quiet, then dense: a guess from the first bitrate is far off for the whole file.
ffmpeg -v error -y -f lavfi -i 'aevalsrc=if(lt(t\,10)\,0\,0.5*(random(0)*2-1)):s=44100:d=20' -c:a aac -b:a 160k "$out/guess.aac"
clang -O1 -fsanitize=address,undefined -I "$root/app/engine/addons/include" -c "$root/app/engine/addons/src/cJSON.c" -o "$out/cJSON.o"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -I "$root/app/src" -I "$root/app/engine/addons/include" $(pkg-config --cflags libavformat libavcodec libswresample libavutil libcurl) \
    "$root/app/tests/host/fallback_test.cpp" "$root/app/src/app/smoke_session.cpp" "$root/app/src/app/recent_contexts.cpp" \
    "$root/app/src/app/audio_player.cpp" "$root/app/src/app/play_queue.cpp" "$root/app/src/app/play_reporter.cpp" \
    "$root/app/src/ui/music_state.cpp" "$root/app/src/subsonic/subsonic.cpp" "$root/app/src/subsonic/api_key.cpp" "$out/cJSON.o" \
    $(pkg-config --libs libavformat libavcodec libswresample libavutil libcurl) -o "$out/fallback-test"
python3 "$root/app/tests/host/fallback_server.py" "$out"
