#!/usr/bin/env bash
# Navi5 — the GitHub Actions cache key of the release build's PS5 toolchain.
# SPDX-License-Identifier: GPL-3.0-or-later
#
#   bash scripts/toolchain-cache-key.sh   # navi5-toolchain-<os>-<image>-llvm<version>-<inputs hash>
#
# The same input hash that tags the Forgejo CI image (scripts/ci-inputs.sh: ci/ plus
# ci/toolchain-inputs), plus the runner OS and image and the host LLVM the toolchain
# was compiled with, so a new runner image or LLVM never reuses an old toolchain.
set -euo pipefail
export LC_ALL=C
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
: "${RUNNER_OS:?}" "${ImageOS:?}" "${LLVM_CONFIG:?}"
inputs="$(bash "${ROOT}/scripts/ci-inputs.sh" --hash)"
llvm="$("${LLVM_CONFIG}" --version)"
[[ "${inputs}" =~ ^[0-9a-f]{64}$ && "${llvm}" =~ ^[0-9][0-9.]*$ ]] || { echo "bad cache key inputs" >&2; exit 1; }
echo "navi5-toolchain-${RUNNER_OS}-${ImageOS}-llvm${llvm}-${inputs}"
