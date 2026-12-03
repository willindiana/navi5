#!/usr/bin/env python3
# Navi5 — does a pull request need the RELEASE validation build?
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline, read-only. Writes build=true|false to GITHUB_OUTPUT (and prints it).

Only documentation is exempt: Markdown under docs/, anything under docs/media/
(left out of the source export), README.md, AGENTS.md, CLAUDE.md and the PR
template. Everything else builds: app/, toolkit/, scripts/, ci/, the workflows,
licences and notices, docs/*.json (read by source checks), new top-level files.
Both sides of a rename count. Anything but a pull request, a commit that is not a
full hash, a failed or empty diff: build. The job always runs, so its required
check always reports; only its heavy steps are conditional.

In CI the PR comes from the runner's event file; BASE_SHA and HEAD_SHA override it
for local runs. Nothing from the event is ever executed."""
import json
import os
import re
import subprocess
import sys

DOC_FILES = {"README.md", "AGENTS.md", "CLAUDE.md", ".forgejo/pull_request_template.md"}


def documentation(path):
    return (path in DOC_FILES or path.startswith("docs/media/")
            or (path.startswith("docs/") and path.endswith(".md")))


def needs_build(paths):
    """True unless there is at least one changed path and every one is documentation."""
    return not paths or not all(documentation(p) for p in paths)


def changed_paths(base, head):
    # --no-renames lists a renamed file under its old path too (app/x.c -> docs/x.md builds).
    out = subprocess.check_output(["git", "diff", "--no-renames", "--name-only", f"{base}...{head}"], text=True)
    return [line for line in out.splitlines() if line]


def decide(environ):
    """(build, reason) for this run."""
    event = {}
    if environ.get("GITHUB_EVENT_PATH"):
        with open(environ["GITHUB_EVENT_PATH"]) as stream:
            event = json.load(stream)
    pr = event.get("pull_request") or {}
    base = environ.get("BASE_SHA") or (pr.get("base") or {}).get("sha", "")
    head = environ.get("HEAD_SHA") or (pr.get("head") or {}).get("sha", "")
    if not (environ.get("BASE_SHA") or environ.get("GITHUB_EVENT_NAME") == "pull_request"):
        return True, f"{environ.get('GITHUB_EVENT_NAME') or 'local run'}: always builds"
    if not (re.fullmatch(r"[0-9a-f]{40}", base) and re.fullmatch(r"[0-9a-f]{40}", head)):
        return True, "no full base and head commit: builds"
    try:
        paths = changed_paths(base, head)
    except (OSError, subprocess.CalledProcessError) as error:
        return True, f"diff failed ({error}): builds"
    if needs_build(paths):
        other = [p for p in paths if not documentation(p)]
        return True, f"{len(other)} build-relevant path(s), e.g. {other[0]}" if other else "empty diff: builds"
    return False, f"documentation only ({len(paths)} path(s)): RELEASE build skipped"


if __name__ == "__main__":
    build, reason = decide(os.environ)
    print(f"build={'true' if build else 'false'}: {reason}")
    if os.environ.get("GITHUB_OUTPUT"):
        with open(os.environ["GITHUB_OUTPUT"], "a") as output:
            output.write(f"build={'true' if build else 'false'}\n")
    sys.exit(0)
