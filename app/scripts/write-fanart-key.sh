#!/usr/bin/env bash
# Navi5 — generate the ignored, optional Fanart.tv project-key header.
# SPDX-License-Identifier: GPL-3.0-or-later
# usage: write-fanart-key.sh OUTPUT [KEY_FILE]
# build.sh resolves the key source and passes a file; no KEY_FILE (or an empty
# one) is a keyless build. The header is replaced only when its content changes,
# so incremental builds do not recompile and relink for nothing.
set -euo pipefail
umask 077
out="${1:?usage: write-fanart-key.sh OUTPUT [KEY_FILE]}"
key_file="${2:-}"
key=""
if [[ -n "${key_file}" ]]; then
    [[ -f "${key_file}" && -r "${key_file}" ]] || { echo 'Fanart.tv key file is missing or unreadable' >&2; exit 1; }
    key="$(<"${key_file}")"
fi
if [[ -n "${key}" && ! "${key}" =~ ^[A-Za-z0-9_-]{1,128}$ ]]; then
    echo 'Fanart.tv project key has an invalid format' >&2
    exit 1
fi
mkdir -p "$(dirname "${out}")"
tmp="${out}.tmp"
printf '/* Generated at build time; do not commit. */\n#define NAVI5_FANART_PROJECT_KEY "%s"\n' "${key}" > "${tmp}"
if cmp -s "${tmp}" "${out}"; then rm -f "${tmp}"; else mv "${tmp}" "${out}"; fi
