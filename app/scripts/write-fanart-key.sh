#!/usr/bin/env bash
# Navi5 — generate the ignored, optional Fanart.tv project-key header.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
umask 077
out="${1:?usage: write-fanart-key.sh OUTPUT}"
key="${NAVI5_FANART_PROJECT_KEY:-}"
if [[ -n "${NAVI5_FANART_PROJECT_KEY_FILE:-}" ]]; then
    [[ -z "${key}" ]] || { echo 'Use only one Fanart.tv key source' >&2; exit 1; }
    [[ -f "${NAVI5_FANART_PROJECT_KEY_FILE}" && -r "${NAVI5_FANART_PROJECT_KEY_FILE}" ]] || {
        echo 'Fanart.tv key file is missing or unreadable' >&2; exit 1;
    }
    key="$(<"${NAVI5_FANART_PROJECT_KEY_FILE}")"
fi
if [[ -n "${key}" && ! "${key}" =~ ^[A-Za-z0-9_-]{1,128}$ ]]; then
    echo 'Fanart.tv project key has an invalid format' >&2
    exit 1
fi
mkdir -p "$(dirname "${out}")"
tmp="${out}.tmp"
printf '/* Generated at build time; do not commit. */\n#define NAVI5_FANART_PROJECT_KEY "%s"\n' "${key}" > "${tmp}"
mv "${tmp}" "${out}"
