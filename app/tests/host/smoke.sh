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
    "$root/app/tests/host/smoke_test.cpp" "$root/app/src/app/smoke_session.cpp" "$root/app/src/app/artist_art.cpp" "$root/app/src/app/fanart.cpp" "$root/app/src/app/fanart_store.cpp" \
    "$root/app/src/app/recent_contexts.cpp" "$root/app/src/app/audio_player.cpp" "$root/app/src/app/play_queue.cpp" "$root/app/src/ui/music_state.cpp" "$root/app/src/subsonic/subsonic.cpp" "$root/app/src/subsonic/api_key.cpp" "$out/cJSON.o" \
    $(pkg-config --libs libavformat libavcodec libswresample libavutil libcurl) -o "$out/smoke-test"
"$out/smoke-test"
# Fanart.tv project-key scripts: file input only, empty fallback, no rewrite when
# unchanged, no secret echo, required for releases, outage-tolerant probe.
keys="$out/fanart-key"
rm -rf "$keys"
mkdir -p "$keys"
writer="$root/app/scripts/write-fanart-key.sh"
bash "$writer" "$keys/empty.h"
grep -Fq '#define NAVI5_FANART_PROJECT_KEY ""' "$keys/empty.h"
printf '%s\n' 'file_fixture-key' > "$keys/project-key"
bash "$writer" "$keys/file.h" "$keys/project-key"
grep -Fq '#define NAVI5_FANART_PROJECT_KEY "file_fixture-key"' "$keys/file.h"
[[ "$(stat -c %a "$keys/file.h" 2>/dev/null || stat -f %Lp "$keys/file.h")" == 600 ]]
touch -t 202001010000 "$keys/file.h"
bash "$writer" "$keys/file.h" "$keys/project-key"
[[ -z "$(find "$keys/file.h" -newermt 2020-01-02)" ]] || { echo 'unchanged Fanart.tv header was rewritten' >&2; exit 1; }
printf '%s' 'bad"key' > "$keys/bad-key"
if bash "$writer" "$keys/rejected.h" "$keys/bad-key" 2> "$keys/error"; then
    echo 'unsafe Fanart.tv key accepted' >&2
    exit 1
fi
! grep -Fq 'bad"key' "$keys/error"
if bash "$writer" "$keys/rejected.h" "$keys/missing" 2> /dev/null; then
    echo 'missing Fanart.tv key file accepted' >&2
    exit 1
fi
validator="$root/app/scripts/validate-fanart-key.sh"
# Keyless builds pass; a published release (--require) without a key fails.
bash "$validator"
: > "$keys/empty-key"
bash "$validator" "$keys/empty-key"
for missing in "" "$keys/empty-key"; do
    if bash "$validator" --require --offline ${missing:+"$missing"} 2> "$keys/error"; then
        echo 'release accepted a missing Fanart.tv key' >&2
        exit 1
    fi
    grep -Fq 'require a Fanart.tv project key' "$keys/error"
done
bash "$validator" --require --offline "$keys/project-key"
printf '%s' 'bad key!' > "$keys/bad-key"
if bash "$validator" --offline "$keys/bad-key" 2> "$keys/error"; then
    echo 'validator accepted a malformed Fanart.tv key' >&2
    exit 1
fi
! grep -Fq 'bad key!' "$keys/error"
# The live probe, against a fake curl: the key never appears in argv; only 401/403
# fail; outages and odd statuses retry once and then warn.
fakebin="$keys/bin"
mkdir -p "$fakebin"
cat > "$fakebin/curl" <<'FAKE'
#!/usr/bin/env bash
printf '%s\n' "$*" >> "$FAKE_CURL_LOG"
grep -Fxq 'api-key: file_fixture-key' || exit 3
[[ "$FAKE_CURL_CODE" == fail ]] && exit 6
printf '%s' "$FAKE_CURL_CODE"
FAKE
chmod +x "$fakebin/curl"
probe() {
    : > "$keys/curl.log"
    PATH="$fakebin:$PATH" FAKE_CURL_LOG="$keys/curl.log" FAKE_CURL_CODE="$1" NAVI5_FANART_PROBE_RETRY_S=0 \
        bash "$validator" "$keys/project-key" 2> "$keys/error"
}
probe 200
[[ "$(wc -l < "$keys/curl.log")" -eq 1 ]]
! grep -Fq 'file_fixture-key' "$keys/curl.log"
for code in 401 403; do
    if probe "$code"; then echo "validator accepted a rejected key (HTTP $code)" >&2; exit 1; fi
    grep -Fq 'rejected' "$keys/error"
done
for code in fail 404 429 503; do
    probe "$code" || { echo "fanart.tv outage (HTTP $code) failed the build" >&2; exit 1; }
    grep -Fq 'WARNING' "$keys/error"
    [[ "$(wc -l < "$keys/curl.log")" -eq 2 ]]
done
! grep -Fq 'file_fixture-key' "$keys/curl.log" "$keys/error"
