#!/usr/bin/env bash
# Navi5 — RELEASE validation builds; never creates tags or releases.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
# Dynamic Python imports must not create untracked source-tree bytecode.
export LC_ALL=C PYTHONDONTWRITEBYTECODE=1
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
# --checks-only: documentation-only PRs (scripts/release-build-paths.py) run the offline
# checks below and the source gate's builder-root scan of the repository export, no build.
checks_only=0
case "${1:-}" in --checks-only) checks_only=1 ;; '') ;; *) echo "usage: $0 [--checks-only]" >&2; exit 2 ;; esac
[[ -z "$(git status --porcelain --untracked-files=normal)" ]] || { echo 'Commit reviewed source first' >&2; exit 1; }
[[ ! -e app/build && ! -e build/ci-release && ! -e build/ci-delivery && ! -e build/ci-source && ! -e build/ci-sdk && ! -e build/ci-ffmpeg && ! -e build/ci-modified-fribidi && ! -e build/recipient-relink.tar && ! -e build/recipient-verification ]] || { echo 'Fresh build directories required; preserve previous artifacts elsewhere' >&2; exit 1; }
# Fanart.tv project key: only as a file, handed to build.sh alone (docs/CI_RELEASE.md).
# The published release (NAVI5_REQUIRE_FANART_KEY=1) refuses to start without one;
# validation builds stay keyless.
[[ -z "${NAVI5_FANART_PROJECT_KEY:-}" ]] || { echo 'Pass the Fanart.tv key as NAVI5_FANART_PROJECT_KEY_FILE' >&2; exit 1; }
fanart_key_file="${NAVI5_FANART_PROJECT_KEY_FILE:-}"
unset NAVI5_FANART_PROJECT_KEY_FILE
if [[ "${NAVI5_REQUIRE_FANART_KEY:-0}" == 1 ]]; then
    bash app/scripts/validate-fanart-key.sh --require --offline ${fanart_key_file:+"$fanart_key_file"}
fi
# Never inherit local development destinations, overrides or remote logging.
unset JELLY5_REMOTE_LOG JELLY5_LOG_HOST JELLY5_LOG_PORT NUVIO_BUILD_IMAGE EVO_ROOT JELLY5_AV1_PREFIX
export NAVI5_DEV_TOOLS=0 JELLY5_AV1=1
# The release workflow passes the tag's version (build.sh checks it equals param.json); validation builds use param.json.
NAVI5_CONTENT_VERSION="${NAVI5_CONTENT_VERSION:-$(python3 -B scripts/release-version.py describe)}"
[[ "$NAVI5_CONTENT_VERSION" =~ ^[0-9]{2}\.[0-9]{3}\.[0-9]{3}$ ]] || { echo "Bad NAVI5_CONTENT_VERSION '$NAVI5_CONTENT_VERSION'" >&2; exit 1; }
export NAVI5_CONTENT_VERSION
echo "contentVersion ${NAVI5_CONTENT_VERSION}"
python3 -B scripts/test-package-release.py
python3 -B scripts/test-store-release.py
python3 -B scripts/test-verify-tag-source.py
python3 -B scripts/test-ci-release.py
python3 -B scripts/test-source-privacy.py
python3 -B scripts/test-prepare-ci-inputs.py
if (( checks_only )); then
    # The same export and exclusions as assemble-source.py; the same test as check_source_privacy.
    if git archive --format=tar HEAD -- . ':!docs/media' ':!app/assets/brand' ':!scripts/__pycache__' |
            grep -qaF "$HOME/"; then
        echo 'private builder root in the repository export' >&2; exit 1
    fi
    echo 'Documentation only: offline checks passed, RELEASE build skipped'
    exit 0
fi
# In the CI image this links its baked toolchain after checking the input stamp;
# elsewhere it sets up from scratch. Source pins are verified again below either way.
bash scripts/setup-toolchain.sh
eval "$(bash scripts/setup-toolchain.sh --env)"
command -v llvm-readelf >/dev/null
bash app/tests/host/input.sh
bash app/tests/host/shell.sh
python3 -B scripts/prepare-ci-inputs.py --fetch-only
bash scripts/build-release-ffmpeg.sh build/ci-ffmpeg
export JELLY5_AV1_PREFIX="$ROOT/build/ci-ffmpeg/av1-prefix"
# Strip debug sections only on private delivery copy; retain symbols for relinking.
mkdir -p build/ci-sdk
cp -R toolchain/ps5-payload-sdk/. build/ci-sdk/
# Use actual linker inputs, not unrelated SDK archives (including LLVM bitcode).
# Keep audited curl bytes intact: app build verifies pin before symbol rewrite.
PS5_SYSROOT="$ROOT/build/ci-sdk/target" HB="$ROOT/build/ci-sdk/target/user/homebrew"
source app/scripts/sdk-link-inputs.sh
for archive in "${SDK_HOMEBREW_ARCHIVES[@]}" "${CXX_RUNTIME[@]}" "$LIBC_ARCHIVE"; do
    [[ "${archive##*/}" == libcurl.a ]] || llvm-strip --strip-debug "$archive"
done
export PS5_PAYLOAD_SDK="$ROOT/build/ci-sdk"
export PATH="$PS5_PAYLOAD_SDK/bin:$PATH"
python3 -B scripts/test-ci-staging.py "$PS5_PAYLOAD_SDK"
revision="$(git rev-parse HEAD)"
(cd app && NAVI5_FANART_PROJECT_KEY_FILE="$fanart_key_file" bash scripts/build.sh --release)
[[ "$revision" == "$(git rev-parse HEAD)" && -z "$(git status --porcelain --untracked-files=normal)" ]] || { echo 'Source changed during build' >&2; exit 1; }
printf '%s\n' "$revision" > app/build/source-revision.txt
python3 scripts/check-ci-release.py
# Shared fresh-run preparation; pins verified before use, replacement built from source.
python3 -B scripts/prepare-ci-inputs.py --offline
NAVI5_MODIFIED_FRIBIDI="$ROOT/build/ci-modified-fribidi/fribidi-1.0.15/lib/.libs/libfribidi.a"
NAVI5_MODIFIED_FRIBIDI_SOURCE="$ROOT/build/ci-modified-fribidi/fribidi-1.0.15/lib/fribidi.c"
python3 scripts/prepare-relink.py app/build/relink.tar build/recipient-relink.tar
python3 scripts/verify-recipient.py build/recipient-relink.tar "$NAVI5_MODIFIED_FRIBIDI" build/recipient-verification
# Offline source assembly: no binary-only fallback, no automatic source downloads.
python3 scripts/assemble-source.py --cache toolchain/source-cache --output build/ci-source \
  --relink app/build/relink.tar --verification build/recipient-verification/verification.json \
  --modified-library "$NAVI5_MODIFIED_FRIBIDI" --modified-source "$NAVI5_MODIFIED_FRIBIDI_SOURCE"
python3 scripts/check-ci-release.py --delivery
# Both host workflows collect ci-release; preserve full validated delivery separately.
mv build/ci-release build/ci-delivery
python3 -B scripts/package-release.py "app/build/app/Navi5-${NAVI5_CONTENT_VERSION}.zip" build/ci-delivery build/ci-release
