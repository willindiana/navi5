#!/usr/bin/env bash
# Navi5 — validate a Fanart.tv project key before it is baked into a build.
# SPDX-License-Identifier: GPL-3.0-or-later
# usage: validate-fanart-key.sh [--require] [--offline] [KEY_FILE]
#   --require  a missing or empty key fails (published release builds)
#   --offline  check presence and format only, no probe request
# Without a key and without --require the build is keyless: nothing to check.
# A malformed key, or one fanart.tv rejects (401/403), stops the build. Any
# other probe result (no network, timeout, 404, 429, 5xx) is retried once and
# then only warns: fanart.tv being down must not block a release. The key is
# never printed and never on a command line; curl reads the header from stdin.
set -euo pipefail
require=0 offline=0 key_file=""
for arg in "$@"; do
    case "${arg}" in
        --require) require=1 ;;
        --offline) offline=1 ;;
        -*) echo "unknown option: ${arg}" >&2; exit 2 ;;
        *) key_file="${arg}" ;;
    esac
done
key=""
if [[ -n "${key_file}" ]]; then
    [[ -f "${key_file}" && -r "${key_file}" ]] || { echo 'Fanart.tv key file is missing or unreadable' >&2; exit 1; }
    key="$(<"${key_file}")"
fi
if [[ -z "${key}" ]]; then
    (( ! require )) && exit 0   # keyless build: valid by definition
    echo 'Release builds require a Fanart.tv project key (NAVI5_FANART_PROJECT_KEY secret)' >&2
    exit 1
fi
if [[ ! "${key}" =~ ^[A-Za-z0-9_-]{1,128}$ ]]; then
    echo 'Fanart.tv project key has an invalid format' >&2
    exit 1
fi
(( offline )) && exit 0

# Kendrick Lamar's MusicBrainz ID: a stable artist with fanart.tv backgrounds.
probe() {
    curl -sS -o /dev/null -m 15 -w '%{http_code}' -H @- \
        "https://webservice.fanart.tv/v3.2/music/381086ea-f511-4aba-bdf9-71c753dc5077" \
        2>/dev/null <<<"api-key: ${key}" || echo 000
}
for attempt in 1 2; do
    code="$(probe)"
    case "${code}" in
        200) echo "Fanart.tv project key validated"; exit 0 ;;
        401|403) echo "Fanart.tv key validation failed: key rejected by fanart.tv (invalid or revoked)" >&2; exit 1 ;;
    esac
    (( attempt == 1 )) && sleep "${NAVI5_FANART_PROBE_RETRY_S:-5}"
done
echo "WARNING: Fanart.tv key probe inconclusive (HTTP ${code}); the key format is valid, continuing" >&2
