#!/usr/bin/env bash
# Navi5 — validate an injected Fanart.tv project key before it is baked into a build.
# SPDX-License-Identifier: GPL-3.0-or-later
# No key configured: keyless build, nothing to validate. A key that fails the
# live probe stops the build so a bad or revoked key never ships. The key is
# never printed; curl errors and the header keep it out of logs.
set -euo pipefail

key="${NAVI5_FANART_PROJECT_KEY:-}"
if [[ -n "${NAVI5_FANART_PROJECT_KEY_FILE:-}" ]]; then
    [[ -z "${key}" ]] || { echo 'Use only one Fanart.tv key source' >&2; exit 1; }
    [[ -f "${NAVI5_FANART_PROJECT_KEY_FILE}" && -r "${NAVI5_FANART_PROJECT_KEY_FILE}" ]] || {
        echo 'Fanart.tv key file is missing or unreadable' >&2; exit 1;
    }
    key="$(<"${NAVI5_FANART_PROJECT_KEY_FILE}")"
fi
[[ -n "${key}" ]] || exit 0   # keyless build: valid by definition
if [[ ! "${key}" =~ ^[A-Za-z0-9_-]{1,128}$ ]]; then
    echo 'Fanart.tv project key has an invalid format' >&2
    exit 1
fi

# Kendrick Lamar's MusicBrainz ID: a stable artist with fanart.tv backgrounds,
# so a valid key yields HTTP 200; an invalid or revoked key yields 403.
code="$(curl -sS -o /dev/null -m 15 -w '%{http_code}' \
    -H "api-key: ${key}" \
    "https://webservice.fanart.tv/v3.2/music/381086ea-f511-4aba-bdf9-71c753dc5077" 2>/dev/null)" || {
    echo "Fanart.tv key validation failed: probe request error (network or DNS)" >&2
    exit 1
}
case "${code}" in
    200) echo "Fanart.tv project key validated" ;;
    403) echo "Fanart.tv key validation failed: key rejected by fanart.tv (invalid or revoked)" >&2; exit 1 ;;
    *)   echo "Fanart.tv key validation failed: unexpected probe HTTP ${code}" >&2; exit 1 ;;
esac
