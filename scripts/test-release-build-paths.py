#!/usr/bin/env python3
# Navi5 — offline tests for release-build-paths.py. SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import tempfile

spec = importlib.util.spec_from_file_location("paths", Path(__file__).with_name("release-build-paths.py"))
paths = importlib.util.module_from_spec(spec)
spec.loader.exec_module(paths)

# Documentation only: skipped.
for docs in (["docs/QUEUE.md"], ["README.md", "AGENTS.md", "CLAUDE.md"], ["docs/releases/v1.0.2.md"],
             ["docs/media/navi5/player.png", "docs/CI_RELEASE.md"], [".forgejo/pull_request_template.md"]):
    assert not paths.needs_build(docs), docs
# Anything that can reach the build, its checks or the CI image: built.
for build in (["app/src/main.cpp"], ["app/tests/host/input.sh"], ["app/licenses/README.md"],
              ["app/assets/CA-BUNDLE.md"], ["app/sce_sys/param.json"], ["toolkit/README.md"],
              ["scripts/ci-release.sh"], ["scripts/release-build-paths.py"], ["ci/Dockerfile"],
              ["ci/toolchain-inputs"], [".forgejo/workflows/release-build.yml"],
              [".github/workflows/release.yml"], ["LICENSE"], ["THIRD_PARTY_NOTICES.md"],
              ["docs/FONT_METADATA.json"], ["docs/SDK_INCLUDED_HEADERS.json"], ["tools/shaders/build.sh"],
              [".gitattributes"], [".gitignore"], ["NEW.md"], ["docs"], ["docs/notes.txt"]):
    assert paths.needs_build(build), build
    assert paths.needs_build(["docs/QUEUE.md", *build]), build
assert paths.needs_build([]), "an empty diff builds"

# Not a pull request (manual dispatch), or no usable commits: always builds.
assert paths.decide({"GITHUB_EVENT_NAME": "workflow_dispatch"})[0]
assert paths.decide({})[0]
assert paths.decide({"GITHUB_EVENT_NAME": "pull_request"})[0]
assert paths.decide({"BASE_SHA": "main", "HEAD_SHA": "f" * 40})[0]

# Real diffs from a pull request event: docs only, rename out of app/, unknown commit.
with tempfile.TemporaryDirectory() as directory:
    repo = Path(directory)
    env = {**os.environ, "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@example.invalid",
           "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@example.invalid"}

    def git(*args):
        return subprocess.check_output(["git", *args], cwd=repo, env=env, text=True).strip()

    def commit(message):
        git("add", "-A")
        git("commit", "-q", "-m", message)
        return git("rev-parse", "HEAD")

    git("init", "-q")
    (repo / "app").mkdir()
    (repo / "docs").mkdir()
    (repo / "app/notes.md").write_text("app notes, packaged\n" * 20)
    (repo / "docs/QUEUE.md").write_text("queue\n")
    base = commit("base")
    (repo / "docs/QUEUE.md").write_text("queue, edited\n")
    docs_head = commit("docs")
    git("mv", "app/notes.md", "docs/notes.md")
    rename_head = commit("rename")

    def run(base_sha, head_sha):
        event = repo / "event.json"
        event.write_text(json.dumps({"pull_request": {"base": {"sha": base_sha}, "head": {"sha": head_sha}}}))
        cwd = os.getcwd()
        os.chdir(repo)
        try:
            return paths.decide({"GITHUB_EVENT_NAME": "pull_request", "GITHUB_EVENT_PATH": str(event)})
        finally:
            os.chdir(cwd)

    assert run(base, docs_head) == (False, "documentation only (1 path(s)): RELEASE build skipped")
    # Without --no-renames this would list only docs/notes.md.
    build, reason = run(docs_head, rename_head)
    assert build and "app/notes.md" in reason, reason
    assert run(base, "0" * 40)[0], "a failed diff builds"
    assert run(base, base)[0], "an empty diff builds"
print("release build paths ok")
