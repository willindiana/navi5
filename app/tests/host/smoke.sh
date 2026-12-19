#!/usr/bin/env bash
# Navi5 — offline integration checks. SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
out="$root/build/host-tests/smoke"
mkdir -p "$out"
clang -O1 -fsanitize=address,undefined -I "$root/app/engine/addons/include" -c "$root/app/engine/addons/src/cJSON.c" -o "$out/cJSON.o"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -DNAVI5_FANART_PROJECT_KEY=\"fixture-key\" \
    -I "$root/app/src" -I "$root/app/engine/addons/include" \
    $(pkg-config --cflags libavformat libavcodec libswresample libavutil libcurl) \
    "$root/app/tests/host/smoke_test.cpp" "$root/app/src/app/smoke_session.cpp" \
    "$root/app/src/app/recent_contexts.cpp" "$root/app/src/app/audio_player.cpp" "$root/app/src/app/play_queue.cpp" "$root/app/src/app/fanart.cpp" "$root/app/src/ui/music_state.cpp" "$root/app/src/subsonic/subsonic.cpp" "$root/app/src/subsonic/api_key.cpp" "$out/cJSON.o" \
    $(pkg-config --libs libavformat libavcodec libswresample libavutil libcurl) -o "$out/smoke-test"
"$out/smoke-test"
# Optional project-key injection: ignored output, file input, empty fallback and no secret echo.
keys="$out/fanart-key"
rm -rf "$keys"
mkdir -p "$keys"
writer="$root/app/scripts/write-fanart-key.sh"
NAVI5_FANART_PROJECT_KEY= NAVI5_FANART_PROJECT_KEY_FILE= bash "$writer" "$keys/empty.h"
grep -Fq '#define NAVI5_FANART_PROJECT_KEY ""' "$keys/empty.h"
printf '%s\n' 'file_fixture-key' > "$keys/project-key"
NAVI5_FANART_PROJECT_KEY= NAVI5_FANART_PROJECT_KEY_FILE="$keys/project-key" bash "$writer" "$keys/file.h"
grep -Fq '#define NAVI5_FANART_PROJECT_KEY "file_fixture-key"' "$keys/file.h"
if NAVI5_FANART_PROJECT_KEY=direct_fixture NAVI5_FANART_PROJECT_KEY_FILE="$keys/project-key" bash "$writer" "$keys/rejected.h" 2> "$keys/error"; then
    echo 'two Fanart.tv key sources accepted' >&2
    exit 1
fi
! grep -Fq 'direct_fixture' "$keys/error"
if NAVI5_FANART_PROJECT_KEY='bad"key' NAVI5_FANART_PROJECT_KEY_FILE= bash "$writer" "$keys/rejected.h" 2> "$keys/error"; then
    echo 'unsafe Fanart.tv key accepted' >&2
    exit 1
fi
! grep -Fq 'bad"key' "$keys/error"
# The pre-build validator: keyless builds skip, malformed keys fail before any network use.
validator="$root/app/scripts/validate-fanart-key.sh"
NAVI5_FANART_PROJECT_KEY= NAVI5_FANART_PROJECT_KEY_FILE= bash "$validator"
if NAVI5_FANART_PROJECT_KEY='bad key!' NAVI5_FANART_PROJECT_KEY_FILE= bash "$validator" 2> "$keys/error"; then
    echo 'validator accepted a malformed Fanart.tv key' >&2
    exit 1
fi
! grep -Fq 'bad key!' "$keys/error"
if NAVI5_FANART_PROJECT_KEY=somekey NAVI5_FANART_PROJECT_KEY_FILE="$keys/project-key" bash "$validator" 2> "$keys/error"; then
    echo 'validator accepted two Fanart.tv key sources' >&2
    exit 1
fi
