#!/usr/bin/env python3
# Navi5 — CI workflow policy, offline. SPDX-License-Identifier: GPL-3.0-or-later
"""Every workflow: no pull_request_target or tag triggers, read-only contents for
pull-request workflows, actions pinned to a commit, checkout without persisted
credentials, a job timeout, and no secrets except the shared package token
(Forgejo only, for the CI image registry login) and the Fanart.tv project key
(GitHub release build only, required there). Pull requests live on Forgejo, so the PR checks
are Forgejo workflows; GitHub is a push mirror and runs no PR workflows."""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
HOSTS = (".forgejo/workflows", ".github/workflows")
PR_CHECKS = ("host-tests.yml", "release-build.yml")
errors = []


def require(ok, message):
    if not ok:
        errors.append(message)


for host in HOSTS:
    for path in sorted((ROOT / host).glob("*.yml")):
        text, name = path.read_text(), f"{host}/{path.name}"
        code = "\n".join(line.split(" #")[0] for line in text.splitlines() if not line.lstrip().startswith("#"))
        require(not re.search(r"\bpull_request_target\b", code), f"{name}: pull_request_target trigger")
        if host == HOSTS[0]:
            # Forgejo ignores permissions (and warns); token scope is set in Forgejo itself.
            require(not re.search(r"^\s*permissions:", code, re.M), f"{name}: permissions has no effect on Forgejo")
        elif re.search(r"\bpull_request\b", code):
            require(re.search(r"^permissions:\n\s+contents: read\s*$", code, re.M), f"{name}: pull-request workflow without read-only contents")
        if name != f"{HOSTS[1]}/release.yml":
            require(not re.search(r"^\s+tags:", code, re.M), f"{name}: tag trigger")
        for line in code.splitlines():
            if "secrets." in line:
                allowed = host == HOSTS[0] and re.fullmatch(
                    r"\s+(CI_TOKEN|password): \$\{\{ secrets\.PACKAGES_TOKEN \}\}", line)
                if name == f"{HOSTS[1]}/release.yml":
                    allowed = allowed or re.fullmatch(
                        r"\s+NAVI5_FANART_PROJECT_KEY: \$\{\{ secrets\.NAVI5_FANART_PROJECT_KEY \}\}", line)
                require(allowed, f"{name}: secret outside an approved workflow use: {line.strip()}")
        require("timeout-minutes:" in code, f"{name}: no job timeout")
        require("docker.sock" not in code, f"{name}: host Docker socket")
        for action in re.findall(r"uses:\s*(\S+)", code):
            require(re.search(r"@[0-9a-f]{40}$", action), f"{name}: action not pinned to a commit: {action}")
        if "checkout@" in code:
            require("persist-credentials: false" in code, f"{name}: checkout keeps credentials")
for name in PR_CHECKS:
    path = ROOT / HOSTS[0] / name
    require(path.is_file() and re.search(r"^  pull_request:", path.read_text(), re.M), f"{HOSTS[0]}/{name}: must check pull requests")
    # master takes only up-to-date PRs: the merge is the tree the PR already checked.
    require(path.is_file() and not re.search(r"^  push:", path.read_text(), re.M), f"{HOSTS[0]}/{name}: must not repeat the PR's checks on push")
for path in sorted((ROOT / HOSTS[1]).glob("*.yml")):
    require(not re.search(r"\bpull_request\b", path.read_text()), f"{HOSTS[1]}/{path.name}: PRs are checked on Forgejo, not GitHub")
# Documentation-only PRs skip the RELEASE build inside the job, never by skipping the
# workflow or the job (a required check that never reports leaves the PR pending).
validation = (ROOT / HOSTS[0] / "release-build.yml").read_text()
require(not re.search(r"^\s+paths(-ignore)?:", validation, re.M), "release-build.yml: path filters would leave required checks pending")
build_job = validation.split("\n  build:\n", 1)[-1]
require("run: python3 -B scripts/release-build-paths.py" in build_job and "id: paths" in build_job,
        "release-build.yml: build job must decide with scripts/release-build-paths.py")
require(re.search(r"if: steps\.paths\.outputs\.build == 'true'\n(?:.*\n){1,3}?\s+run: bash scripts/ci-release\.sh\n", build_job),
        "release-build.yml: the full build must run exactly when the path decision says so")
require(re.search(r"if: steps\.paths\.outputs\.build != 'true'\n\s+run: bash scripts/ci-release\.sh --checks-only\n", build_job),
        "release-build.yml: a skipped build must still run the offline checks")
require(build_job.count("steps.paths.outputs.build") >= 3, "release-build.yml: artifact upload must follow the path decision")
# The host checks follow the same path decision: the suite runs unless the PR is documentation only.
hosts = (ROOT / HOSTS[0] / "host-tests.yml").read_text()
require(not re.search(r"^\s+paths(-ignore)?:", hosts, re.M), "host-tests.yml: path filters would leave required checks pending")
host_job = hosts.split("\n  host:\n", 1)[-1]
require("run: python3 -B scripts/release-build-paths.py" in host_job and "id: paths" in host_job,
        "host-tests.yml: host job must decide with scripts/release-build-paths.py")
require(re.search(r"if: steps\.paths\.outputs\.build == 'true'\n\s+run: bash scripts/ci-host-tests\.sh\n", host_job),
        "host-tests.yml: the host suite must run exactly when the path decision says so")
release = (ROOT / HOSTS[1] / "release.yml").read_text()
jobs = {m.group(1): m.group(2) for m in re.finditer(r"^  ([\w-]+):\n((?:    .*\n|\n)+)", release.split("\njobs:\n", 1)[1], re.M)}
require(re.search(r"^on:\n  push:\n    tags: \['v\*'\]\n(?!  )", release, re.M), "release.yml: must run only on pushed v* tags")
require(re.search(r"^permissions:\n  contents: read$", release, re.M), "release.yml: default permissions must be read-only")
require(set(jobs) == {"plan", "build", "publish", "verify"}, f"release.yml: unexpected jobs {sorted(jobs)}")
require("check-tag" in jobs.get("plan", ""), "release.yml: plan must validate the tag")
require("environment: release" in jobs.get("publish", ""), "release.yml: publish must wait for the protected release environment")
require("required_reviewers" in jobs.get("publish", ""), "release.yml: publish must refuse an unprotected environment")
require(all("contents: write" not in body for name, body in jobs.items() if name != "publish"), "release.yml: only publish may write")
require("verify-tag-source.py" in jobs.get("publish", "") and "--verify-tag" in jobs.get("publish", ""),
        "release.yml: publish must use the existing tag and verify it against the source asset")
for job in ("plan", "publish"):
    require("release-version.py notes" in jobs.get(job, ""), f"release.yml: {job} must take the release body from the tag message")
require("NAVI5_CONTENT_VERSION: ${{ needs.plan.outputs.version }}" in jobs.get("build", ""),
        "release.yml: build must stamp the tag's version")
fanart_key = "NAVI5_FANART_PROJECT_KEY: ${{ secrets.NAVI5_FANART_PROJECT_KEY }}"
require(jobs.get("build", "").count(fanart_key) == 1 and release.count(fanart_key) == 1,
        "release.yml: the Fanart.tv project key belongs only in the release build")
# The secret lives in one step that writes a 0600 file; the build step gets only that
# file and must require a key, so a missing secret can never ship a keyless release.
build_steps = re.split(r"\n      - ", jobs.get("build", ""))
key_steps = [step for step in build_steps if fanart_key in step]
require(len(key_steps) == 1 and "ci-release.sh" not in key_steps[0] and "umask 077" in key_steps[0]
        and "RUNNER_TEMP" in key_steps[0] and "exit 1" in key_steps[0],
        "release.yml: the Fanart.tv secret must stay in its own step, which fails when empty and writes a 0600 file")
ci_steps = [step for step in build_steps if "run: bash scripts/ci-release.sh" in step]
require(len(ci_steps) == 1 and "NAVI5_FANART_PROJECT_KEY_FILE: ${{ runner.temp }}/fanart-project-key" in ci_steps[0]
        and "NAVI5_REQUIRE_FANART_KEY: '1'" in ci_steps[0],
        "release.yml: the release build must take the key file and require a key")
require(build_steps.index(key_steps[0]) < build_steps.index(ci_steps[0]) if key_steps and ci_steps else False,
        "release.yml: write the Fanart.tv key file before the build")
require(".tar.gz" in jobs.get("publish", "") and len(re.findall(r'\.zip"', jobs.get("publish", ""))) == 1,
        "release.yml: publish exactly one .zip (the install ZIP) beside the source tar.gz")
require(not re.search(r"--clobber|delete|--force|-f\b|--target|git push", release), "release.yml: never create, move or replace tags, releases or assets")
tagger = (ROOT / HOSTS[0] / "tag-release.yml").read_text()
require(re.search(r"^on:\n  push:\n    branches: \[master\]\n(?!  )", tagger, re.M), "tag-release.yml: must run only on pushes to master")
require("release-version.py plan" in tagger and "/tags" in tagger and "/commits/${GITHUB_SHA}/pull" in tagger,
        "tag-release.yml: must tag only versions planned from the merged pull request")
require(not re.search(r"-X (DELETE|PATCH|PUT)|--force|git push", tagger), "tag-release.yml: never move or delete tags")
# Toolchain cache (GitHub only): keyed on the CI image's toolchain input hash plus the runner,
# holding only toolchain/. release.yml restores it before the build and never saves;
# toolchain-cache.yml on master is the only writer and builds nothing else.
key_script = (ROOT / "scripts/toolchain-cache-key.sh").read_text()
require('scripts/ci-inputs.sh" --hash' in key_script and "${RUNNER_OS}" in key_script and "${ImageOS}" in key_script
        and "--version" in key_script, "toolchain-cache-key.sh: key must include the toolchain inputs hash, runner and LLVM")
CACHE_KEY = "key: ${{ steps.key.outputs.key }}"
for host in HOSTS:
    for path in sorted((ROOT / host).glob("*.yml")):
        text, name = path.read_text(), f"{host}/{path.name}"
        uses = re.findall(r"uses:\s*\S*actions/cache\S*", text)
        if host == HOSTS[0] or path.name not in ("release.yml", "toolchain-cache.yml"):
            require(not uses, f"{name}: no actions/cache here")
            continue
        require(all(re.search(r"actions/cache/(restore|save)@", u) for u in uses), f"{name}: use cache/restore or cache/save, not the combined action")
        require("run: echo \"key=$(bash scripts/toolchain-cache-key.sh)\" >> \"$GITHUB_OUTPUT\"" in text, f"{name}: cache key must come from scripts/toolchain-cache-key.sh")
        blocks = re.findall(r"uses: actions/cache/.*\n((?:        .*\n)+)", text)
        require(len(blocks) == len(uses), f"{name}: unreadable cache step")
        for block in blocks:
            require("path: toolchain\n" in block and CACHE_KEY in block and "restore-keys" not in block,
                    f"{name}: the cache holds toolchain/ under the exact key only")
release_build = jobs.get("build", "")
require("actions/cache/save" not in release and release.count("actions/cache/restore@") == 1, "release.yml: restore the toolchain cache once, never save")
require("actions/cache/restore@" in release_build and release_build.index("actions/cache/restore@") < release_build.index("run: bash scripts/ci-release.sh"),
        "release.yml: restore the toolchain before the build")
warmer = (ROOT / HOSTS[1] / "toolchain-cache.yml").read_text()
require(re.search(r"^on:\n  push:\n    branches: \[master\]\n  schedule:\n(?:    .*\n)+  workflow_dispatch:\n(?!  )", warmer, re.M),
        "toolchain-cache.yml: only master pushes, the schedule and manual runs (the default branch's cache scope)")
require(re.search(r"^permissions:\n  contents: read$", warmer, re.M) and "contents: write" not in warmer, "toolchain-cache.yml: read-only")
require("scripts/setup-toolchain.sh --stamp" in warmer and "ci-release.sh" not in warmer and "gh " not in warmer,
        "toolchain-cache.yml: builds and stamps the toolchain only")
live = (ROOT / HOSTS[1] / "navidrome-live.yml").read_text()
require("push:" not in live, "navidrome-live.yml: must not gate pushes on a moving upstream image")
if errors:
    sys.exit("\n".join(errors))
print("workflow policy ok")
