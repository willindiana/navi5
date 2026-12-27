# Release builds and publication

Development and pull requests happen on the maintainer's self-hosted Forgejo.
It push-mirrors every branch and tag to GitHub, which publishes releases. All
workflows use SHA-pinned actions and `persist-credentials: false`; the only
stored secret is `PACKAGES_TOKEN` for the CI image (below). The Forgejo repository is private and only the maintainer's own
branches open PRs there; its runner never executes code from outside contributors.

## Every pull request (Forgejo)

- `host-tests.yml`: the offline suites (`scripts/ci-host-tests.sh`). Documentation-only
  PRs (the same path rules as below) skip the suite inside the `host` job, which
  always runs so its required check reports.
- `release-build.yml`: the full `scripts/ci-release.sh` RELEASE build with the
  source delivery gate. Documentation-only PRs (Markdown under `docs/`,
  `docs/media/`, `README.md`, `AGENTS.md`, `CLAUDE.md`, the PR template; both
  sides of a rename count) skip the build itself: `scripts/release-build-paths.py`
  decides inside the `build` job, which then runs only
  `scripts/ci-release.sh --checks-only` (its offline tests and the source gate's
  builder-root scan of the repository export). The job always runs, so its required
  check always reports; anything else, a failed diff or a manual run builds.
- `pr-checks.yml`, skipped while the title starts with `WIP:`:
  - **PS5 test note**: app-behavior changes need a console test with
    `Result: pass` (see [AGENTS.md](../AGENTS.md)).
  - **Release label and notes**: exactly one of `release:major`,
    `release:minor`, `release:patch`, `release:skip`. For the first three the
    PR's `## Release notes` section must hold viewer-facing notes (at most 200
    words, no lines starting with `#`, links relative to the repository root);
    `release:skip` may write `N/A`. No notes file is needed; the version bump is
    one command (see Versions).

`host-tests.yml` and `release-build.yml` do not run again on the merge: `master`
takes only PRs that are up to date with it, so the merge commit is the tree its PR
already checked. Both can still be run by hand on `master` (workflow dispatch).

## Versions

`app/sce_sys/param.json` holds the real `contentVersion` (`NN.NNN.NNN`), so a
release tag's source, its build, its install ZIP and the store catalog (which
reads `param.json` at the tag) all carry the same number. A PR labelled
`release:major`/`minor`/`patch` sets it to the last release bumped by its label:

    python3 scripts/release-version.py bump release:patch

and commits that change; a `release:skip` PR keeps the last release's version.
The `release-label` PR check, the tag job and the GitHub `plan` job each refuse a
tree whose `contentVersion` is not the version its label releases. If another
release merges first, update the PR from `master` and run `bump` again.
`app/scripts/build.sh` uses `param.json` as is; the release workflow's
`NAVI5_CONTENT_VERSION` (the tag's version) must equal it.

## CI image

Both Forgejo workflows run their heavy job in a CI image (`ci/Dockerfile`: the
runner's default job image plus the build and test packages). Its tag is a hash
of `ci/` plus the toolchain inputs named in `ci/toolchain-inputs`
(`scripts/ci-inputs.sh`). A short `image` job (`scripts/ci-image.sh`) reuses the
published tag from the Forgejo container registry, or builds and pushes it when an
input changed, from a staging context holding only those files. The PR that changes
an input pushes the new tag; the merge has the same inputs, so nothing on `master`
needs to build it. It logs in with
`PACKAGES_TOKEN`, the owner's shared package read/write secret and the only stored
secret any workflow uses; the heavy jobs pull the image with the same token. Add a
dependency in `ci/Dockerfile`, never as an install step in a workflow.

The image also bakes the PS5 toolchain at `/opt/navi5/toolchain` (payload SDK with
the merged pacbrew sysroot, host zlib, the AV1 prefix and the checksum-verified
third-party source archives), stamped with the input hash and named by
`NAVI5_BAKED_TOOLCHAIN`. `scripts/setup-toolchain.sh` links it as `toolchain/` only
when the stamp matches the checkout and fails otherwise; without the variable
(local development) it sets up from scratch as before. The RELEASE build still
verifies every source pin and rebuilds its release FFmpeg and modified FriBidi.
A new script the bake runs goes into `ci/toolchain-inputs`;
`scripts/test-ci-image.py` fails when one is missing.

## Merge to master

1. **Tag (Forgejo, `tag-release.yml`)**: the job looks up the merged PR of the
   pushed commit (`GET /repos/{owner}/{repo}/commits/{sha}/pull`).
   `scripts/release-version.py plan` checks its label and notes again, bumps the
   newest release tag by the label (`release:skip`: nothing) and refuses a merge
   whose history lacks the newest release (an older merge never releases after a
   newer one). The merge commit is tagged `vX.Y.Z` through the Forgejo API as an
   annotated tag whose message is `Navi5 vX.Y.Z` plus the PR's release notes. A
   commit that already has a release tag is skipped, and an existing tag is never
   moved. The tag is created on Forgejo because the push mirror makes GitHub an
   exact copy: a tag created only on GitHub would be removed by the next sync.
   Only the merging PR's notes are used; every non-skip merge is its own release.
2. The push mirror brings the tag to GitHub (on push, and at least every 10 minutes).
3. **Release (GitHub, `release.yml`)**, on the `v*` tag:
   - **plan**: the tag must be a final `vX.Y.Z` above every other release, point
     at a commit on `master` and contain the previous release
     (`release-version.py check-tag`); the annotated tag must carry release notes
     (`release-version.py notes`, rendered into the run summary).
   - **build**: `scripts/ci-release.sh` with `NAVI5_CONTENT_VERSION` set to the
     tag's version, which must produce exactly `Navi5-<contentVersion>.zip` and
     `Navi5-<contentVersion>-third-party-source.tar.gz`. The install ZIP is the
     only `.zip`: store update bots pick the release's single `.zip` asset, and
     catalogs match `Navi5-NN.NNN.NNN.zip`. Both are kept as the run artifact
     `Navi5-vX.Y.Z` for 30 days; their SHA-256 sums are in the run summary.
     Before the build it restores the PS5 toolchain from the Actions cache (below);
     on a miss it builds it from scratch as before.
   - **publish** waits for approval of the protected `release` environment. This
     is the hardware gate: download the run artifact, install
     `Navi5-<contentVersion>.zip` as `NAVI00001` (`scripts/deploy.py --prod`, after
     closing the app), run the release lines of
     [V1_HARDWARE_CHECKLIST.md](V1_HARDWARE_CHECKLIST.md), then approve. These exact
     bytes are published; nothing is rebuilt. The job refuses an environment
     without required reviewers and an existing release, checks the tag is the
     built commit, runs `scripts/verify-tag-source.py`, and creates the GitHub
     release on the existing tag with both assets. The body is the tag message's
     notes followed by the standard download text in
     [releases/DOWNLOADS.md](releases/DOWNLOADS.md), with relative links pinned
     to the tag.
   - **verify**: the published assets must hash to the tested artifact. A store
     catalog check runs for information; "pending" is normal until the catalog
     PR is merged.

### Toolchain cache (GitHub)

`release.yml` restores `toolchain/` (payload SDK with the pacbrew sysroot, host
zlib, the AV1 prefix and the pinned source archives) from the Actions cache under
`scripts/toolchain-cache-key.sh`: the same input hash that tags the Forgejo CI image,
plus the runner OS and image and the host LLVM version. It only restores, never
saves, and uses no partial-key fallback. A tag run can restore only caches of its own
tag or of the default branch, so `toolchain-cache.yml` keeps the entry on `master`:
on each mirrored push it looks the key up and builds and saves the toolchain only on
a miss (`setup-toolchain.sh --stamp` records the inputs); twice a week it restores
the entry so GitHub does not evict it after seven days without access. It builds
nothing else and needs no secrets. The restored toolchain is used only when its
stamp matches the checkout (`setup-toolchain.sh` fails otherwise), every part is
checked as in a fresh setup, and `ci-release.sh` re-verifies every source pin and
still rebuilds the release FFmpeg and modified FriBidi. A release whose toolchain
inputs changed in the same merge misses the cache once and builds from scratch.

If the PS5 test fails, reject the deployment. The tag stays without a release,
and the fix ships as the next patch version. Tags, releases and assets are never
moved, replaced, deleted or clobbered. `scripts/test-workflow-policy.py` enforces
these properties of both workflows.

Repository settings this relies on:

- Forgejo: `master` protected (no direct pushes, also for admins; PRs must be up
  to date), required status checks from the workflows above, labels
  `release:major|minor|patch|skip`, Actions enabled, a push mirror to GitHub.
- GitHub: `master` and tags only receive the mirror (no force pushes or
  deletion of `master`), environment `release` with the owner as required
  reviewer and deployments limited to `v*` tags; repository secret
  `NAVI5_FANART_PROJECT_KEY` (below).

### Fanart.tv project key

Release builds carry Navi5's fanart.tv **project key**, which identifies the app
to fanart.tv for the widescreen artist backgrounds. Like every key compiled into
a distributed client it is **public by design**: it is a plain string in the
release binary, and `fanart.o` inside the relink archive in the published
third-party source tarball carries it too. Finding it there is expected, not a
leak. It grants no access beyond fanart.tv's public artwork API. Users may add
their own personal key in the app, which is sent as `client-key`.

- **Where it lives**: the GitHub repository secret `NAVI5_FANART_PROJECT_KEY`.
  For local builds, keep it in a file outside the repository (mode `600`, the
  bare key only) and pass `NAVI5_FANART_PROJECT_KEY_FILE=<file>` to
  `app/scripts/build.sh` (`NAVI5_FANART_PROJECT_KEY` also works).
  `build.sh` resolves the key once and hands it to the two key scripts as a file.
  It is written to the ignored `app/build/generated/fanart_project_key.h` and never
  reaches logs, the environment of the rest of the build or a command line.
- **Builds**: DEV and pull-request builds may be keyless; the app then skips
  fanart.tv and hides the key setting. `release.yml` writes the secret to a `0600`
  file in its own step, which fails when the secret is missing or empty, and the
  release build requires a key (`NAVI5_REQUIRE_FANART_KEY=1`). A malformed key, or
  one fanart.tv rejects (401/403), fails the build. When fanart.tv is down or
  slow, the build retries once and then only warns, so an outage never blocks a
  release.
- **Rotation**: create a new project key at fanart.tv, update the secret and
  your local file, and ship a release. Installed releases keep sending the old
  key until it is revoked. After that they show the server's own artwork (artist
  portrait or blurred cover) instead of widescreen backgrounds; nothing else
  breaks. Revoke the old key once the new release is out, or at once if it is
  being abused.
- **At run time** the lookup is optional decoration. It has a 10-second
  timeout, the server's artwork shows first and stays when fanart.tv fails, and
  failures back off (from 5 seconds, doubling to 16 minutes; at least a minute
  after a rate limit or a rejected key) before anyone asks again.

## Read-only deployed store verification

Manual-only `.github/workflows/store-verify.yml` and the local command check a
store catalog against an exact tag, numeric contentVersion and install ZIP
SHA-256 taken from the release, never from the live catalog:

```sh
python3 -B scripts/check-store-release.py --tag "$TAG" \
  --content-version "$CONTENT_VERSION" --sha256 "$INSTALL_SHA256" \
  --attempts 20 --interval 60
```

Exit 0 means the catalog identity is verified, 2 means pending, unavailable or an
unsupported schema. Pending never justifies republishing: rerun later. Store
submissions are separate, owner-approved catalog PRs.

## Packaging and source

`build/ci-release/` holds exactly the install ZIP and the third-party source
`.tar.gz` (sorted members, fixed time and owner, gzip without name or time, so
the same kit gives the same bytes), with matching build/source identity and
checksums. Navi5's own source is the release tag's automatic source archive; the
third-party asset records the commit that tag must be and the version the build
used (its `validation.json` `version` must be the tag), which
`scripts/verify-tag-source.py` checks before publishing. The tag archive alone
reproduces the build inputs, version included. See
[RECIPIENT_RELINK.md](RECIPIENT_RELINK.md), [source identity](SOURCE.md) and
[build](DEVELOPMENT.md).

Offline checks: `python3 -B scripts/test-release-version.py`,
`python3 -B scripts/test-store-release.py`, `python3 -B scripts/test-ci-release.py`,
`python3 -B scripts/test-workflow-policy.py`, `ruby scripts/test-workflow-policy.rb`,
`bash -n scripts/ci-release.sh`.
