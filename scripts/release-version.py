#!/usr/bin/env python3
# Navi5 — release labels, release notes, versions and the release decision. SPDX-License-Identifier: GPL-3.0-or-later
"""Offline and read-only; uses only the local Git repository (with tags) and the files named.

    release-version.py check-pr                         (PR from GITHUB_EVENT_PATH; PR_LABELS, PR_BODY override)
    release-version.py bump LABEL                       (write the version LABEL releases into param.json)
    release-version.py plan HEAD_SHA PR_JSON PAYLOAD    (Forgejo, on master: tag this merge? writes the tag API payload)
    release-version.py check-tag TAG SHA BRANCH         (GitHub, on a tag: is it a valid new release?)
    release-version.py notes TAG REPO TAG_OBJECT OUT    (release body from the annotated tag's message)
    release-version.py describe                         (contentVersion in this checkout's param.json)
    release-version.py stamp SRC DST CONTENT_VERSION    (copy param.json with contentVersion set)

Every PR to master carries exactly one release label and a "## Release notes" section:
  release:major / release:minor / release:patch -> the merge is tagged with the last released
      version bumped accordingly; the notes (viewer-facing, at most 200 words) are required
      and become the annotated tag's message, which the GitHub release uses as its body;
  release:skip -> nothing is tagged; the notes may be empty or N/A.
app/sce_sys/param.json holds the real contentVersion (NN.NNN.NNN): a release PR sets it to
the last release bumped by its label (run `bump`), every other PR keeps the last release's.
check-pr, plan and check-tag refuse a tree whose contentVersion is not that version, so a
release tag's source, its build and its install ZIP always carry the same number.
plan and check-tag write their results to GITHUB_OUTPUT when set."""
import json
import os
from pathlib import Path
import posixpath
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
PARAM = "app/sce_sys/param.json"
LABELS = ("release:major", "release:minor", "release:patch", "release:skip")
TAG = re.compile(r"^v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(-[0-9A-Za-z.-]+)?$")
FINAL = re.compile(r"^v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$")
MAX_WORDS = 200
DOWNLOADS = "docs/releases/DOWNLOADS.md"


def git(*args):
    return subprocess.check_output(["git", *args], text=True, cwd=ROOT)


def parse(content_version):
    if not re.fullmatch(r"\d{2}\.\d{3}\.\d{3}", content_version or ""):
        raise ValueError(f"contentVersion {content_version!r} is not NN.NNN.NNN")
    return tuple(int(p) for p in content_version.split("."))


def tag_of(version):
    return "v%d.%d.%d" % version


def content_version(version):
    if not all(0 <= n <= limit for n, limit in zip(version, (99, 999, 999))):
        raise ValueError(f"{tag_of(version)} does not fit contentVersion NN.NNN.NNN")
    return "%02d.%03d.%03d" % version


def numbers(tag):
    match = TAG.match(tag)
    return tuple(int(g) for g in match.groups()[:3]) if match else None


def released(tags):
    """Numeric versions of release tags; prerelease tags count by their numbers."""
    return {numbers(t) for t in tags if numbers(t)}


def bump(last, label):
    major, minor, patch = last
    return {"release:major": (major + 1, 0, 0), "release:minor": (major, minor + 1, 0),
            "release:patch": (major, minor, patch + 1)}[label]


def expected(released_versions, label):
    """contentVersion a tree with this label must hold: the last release, bumped unless release:skip."""
    last = max(released_versions, default=(0, 0, 0))
    return content_version(last if label == "release:skip" else bump(last, label))


def source_version(text):
    """contentVersion of a param.json text."""
    value = json.loads(text).get("contentVersion")
    parse(value)
    return value


def check_source(label, released_versions, source):
    """Errors when the tree's contentVersion is not what its label releases."""
    want = expected(released_versions, label)
    if source == want:
        return []
    action = ("keep the last release's version" if label == "release:skip"
              else f"run: python3 scripts/release-version.py bump {label}")
    return [f"{PARAM} has contentVersion {source}, {label} needs {want} ({action})"]


def notes_section(body):
    """Text of the "## Release notes" section, without HTML comments; None if absent."""
    text = re.sub(r"<!--.*?-->", "", (body or "").replace("\r\n", "\n"), flags=re.S)
    match = re.search(r"^##\s*Release notes\s*$(.*?)(?=^##\s|\Z)", text, flags=re.M | re.S | re.I)
    return match.group(1).strip() if match else None


def check_pr(labels, body):
    chosen = [name for name in labels if name.startswith("release:")]
    if len(chosen) != 1 or chosen[0] not in LABELS:
        return [f"add exactly one label of {', '.join(LABELS)} (found: {', '.join(chosen) or 'none'})"]
    if chosen[0] == "release:skip":
        return []
    notes = notes_section(body)
    if notes is None:
        return ['missing "## Release notes" section (use the PR template)']
    if not notes or re.match(r"(?i)n/?a\b", notes):
        return [f"{chosen[0]} needs viewer-facing release notes (N/A is only for release:skip)"]
    errors = []
    words = len(notes.split())
    if words > MAX_WORDS:
        errors.append(f"release notes have {words} words; keep them to {MAX_WORDS} (download boilerplate is added)")
    # The notes become a Git tag message, whose default cleanup drops lines starting with "#".
    if re.search(r"^\s*#", notes, flags=re.M):
        errors.append("release notes cannot contain headings or lines starting with '#'; use **bold** instead")
    return errors


def plan(pr, head, released_versions, tags_at_head, newest_reachable, source):
    """Return (tag, message) for a merge that releases, None when nothing is tagged."""
    if tags_at_head:
        return None
    if pr.get("merged") is not True or pr.get("merge_commit_sha") != head:
        raise ValueError(f"pull request #{pr.get('number')} was not merged as {head}")
    labels = [label.get("name", "") for label in pr.get("labels") or []]
    errors = check_pr(labels, pr.get("body"))
    if errors:
        raise ValueError(f"pull request #{pr.get('number')}: " + "; ".join(errors))
    label = next(name for name in labels if name.startswith("release:"))
    if label == "release:skip":
        return None
    last = max(released_versions, default=(0, 0, 0))
    if not newest_reachable:
        raise ValueError(f"the last release {tag_of(last)} is not in the history of {head}: an older merge is never released after a newer one")
    version = bump(last, label)
    if source != content_version(version):
        raise ValueError(f"{PARAM} at {head} has contentVersion {source}, {tag_of(version)} needs {content_version(version)}")
    tag = tag_of(version)
    return tag, f"Navi5 {tag}\n\n{notes_section(pr.get('body'))}\n"


def tag_notes(raw, tag, commit):
    """Notes from `git cat-file tag` output: the message body after the "Navi5 vX.Y.Z" subject."""
    header, sep, message = raw.partition("\n\n")
    fields = dict(line.split(" ", 1) for line in header.splitlines() if " " in line)
    if not sep or fields.get("type") != "commit" or fields.get("tag") != tag:
        raise ValueError(f"{tag} is not an annotated tag of a commit")
    if fields.get("object") != commit:
        raise ValueError(f"tag object {tag} names {fields.get('object')}, not {commit}")
    message = message.split("-----BEGIN PGP SIGNATURE-----", 1)[0].split("-----BEGIN SSH SIGNATURE-----", 1)[0]
    subject, _, notes = message.partition("\n")
    if subject.strip() != f"Navi5 {tag}" or not notes.strip():
        raise ValueError(f"tag {tag} carries no release notes (expected 'Navi5 {tag}' and the notes)")
    return notes.strip()


def pin_links(text, tag, repo, path):
    """Relative links resolve against path's directory; release pages need absolute ones."""
    base = posixpath.dirname(path)

    def absolute(match):
        target = match.group(2)
        if re.match(r"^(https?:|mailto:|#)", target):
            return match.group(0)
        file, _, anchor = target.partition("#")
        resolved = posixpath.normpath(posixpath.join(base, file))
        if resolved.startswith("..") or resolved.startswith("/"):
            raise ValueError(f"link {target} leaves the repository")
        return f"{match.group(1)}(https://github.com/{repo}/blob/{tag}/{resolved}{'#' + anchor if anchor else ''})"

    return re.sub(r"(\[[^\]]*\])\(([^)\s]+)\)", absolute, text)


def release_body(notes, downloads, tag, repo):
    """The PR's notes (links relative to the repository root) plus the standard download text."""
    version = content_version(numbers(tag))
    tail = downloads.replace("{tag}", tag).replace("{version}", version)
    return f"{pin_links(notes, tag, repo, 'README.md')}\n\n{pin_links(tail, tag, repo, DOWNLOADS)}"


def check_tag(tag, others, on_branch, newest_reachable, source):
    """A mirrored tag is released only if it is a final vX.Y.Z above every other release,
    on master, and its commit contains the previous release."""
    errors = []
    if not FINAL.match(tag):
        return [f"{tag} is not a final release tag vX.Y.Z"]
    version = numbers(tag)
    if source != content_version(version):
        errors.append(f"{PARAM} at {tag} has contentVersion {source}, not {content_version(version)}")
    if others and version <= max(others):
        errors.append(f"{tag} is not above the last release {tag_of(max(others))}")
    if not on_branch:
        errors.append(f"tag {tag} does not point at a commit on master")
    if not newest_reachable:
        errors.append(f"tag {tag} does not contain the previous release")
    return errors


def stamp(text, version):
    """param.json text with contentVersion replaced in place (formatting kept)."""
    parse(version)
    result, count = re.subn(r'("contentVersion"\s*:\s*")\d{2}\.\d{3}\.\d{3}(")', rf"\g<1>{version}\g<2>", text)
    if count != 1:
        raise ValueError("param.json needs exactly one contentVersion")
    return result


def describe():
    """contentVersion of this checkout's param.json."""
    return source_version((ROOT / PARAM).read_text())


def bump_file(label, released_versions):
    """Set param.json's contentVersion to what label releases; returns it."""
    if label not in LABELS:
        raise ValueError(f"label must be one of {', '.join(LABELS)}")
    path = ROOT / PARAM
    want = expected(released_versions, label)
    path.write_text(stamp(path.read_text(), want))
    return want


def at(rev):
    """contentVersion of param.json at a revision."""
    return source_version(git("show", f"{rev}:{PARAM}"))


def newest_in_history(tags, sha):
    """True when every tag of the newest release among tags is an ancestor of sha (or there is none)."""
    versions = released(tags)
    if not versions:
        return True
    newest = [t for t in tags if numbers(t) == max(versions)]
    return all(subprocess.run(["git", "merge-base", "--is-ancestor", t, sha], cwd=ROOT,
                              capture_output=True).returncode == 0 for t in newest)


def event_pr():
    path = os.environ.get("GITHUB_EVENT_PATH")
    if not path:
        return {}
    with open(path) as event:
        return json.load(event).get("pull_request") or {}


def output(lines):
    with open(os.environ.get("GITHUB_OUTPUT") or os.devnull, "a") as out:
        out.write("\n".join(lines) + "\n")


def fail(errors):
    for error in errors:
        print(f"::error::{error}")
    return 1 if errors else 0


def main(argv):
    command, args = (argv[1] if len(argv) > 1 else ""), argv[2:]
    if command == "check-pr" and not args:
        pr = event_pr()
        labels = (json.loads(os.environ["PR_LABELS"] or "[]") if "PR_LABELS" in os.environ
                  else [label.get("name", "") for label in pr.get("labels") or []])
        body = os.environ["PR_BODY"] if "PR_BODY" in os.environ else pr.get("body")
        errors = check_pr(labels, body)
        if not errors:
            label = next(name for name in labels if name.startswith("release:"))
            errors = check_source(label, released(git("tag", "--list").split()), describe())
        if not errors:
            print(f"release label, notes and contentVersion {describe()} ok")
        return fail(errors)
    if command == "plan" and len(args) == 3:
        head, pr_json, payload = args
        head = git("rev-parse", "--verify", head + "^{commit}").strip()
        tags = git("tag", "--list").split()
        with open(pr_json) as src:
            pr = json.load(src)
        at_head = [t for t in git("tag", "--points-at", head).split() if TAG.match(t)]
        result = plan(pr, head, released(tags), at_head, newest_in_history(tags, head), at(head))
        if result is None:
            output(["release=false", "tag="])
            print(f"no release: already tagged {', '.join(at_head)}" if at_head else "no release: release:skip")
            return 0
        tag, message = result
        if tag in tags:
            raise ValueError(f"{tag} already exists; tags are never moved")
        with open(payload, "w") as dst:
            json.dump({"tag_name": tag, "target": head, "message": message}, dst)
        output(["release=true", f"tag={tag}", f"version={content_version(numbers(tag))}"])
        print(f"release {tag} from pull request #{pr.get('number')} ({next(l['name'] for l in pr['labels'] if l['name'].startswith('release:'))})")
        print(message)
        return 0
    if command == "check-tag" and len(args) == 3:
        tag, sha, branch = args
        tags = git("tag", "--list").split()
        others = [t for t in tags if t != tag]
        on_branch = subprocess.run(["git", "merge-base", "--is-ancestor", sha, branch], cwd=ROOT,
                                   capture_output=True).returncode == 0
        errors = check_tag(tag, released(others), on_branch, newest_in_history(others, sha), at(sha))
        if errors:
            return fail(errors)
        output([f"version={content_version(numbers(tag))}", f"tag={tag}"])
        print(f"release {tag} ({content_version(numbers(tag))})")
        return 0
    if command == "notes" and len(args) == 4:
        tag, repo, tag_object, out = args
        if not FINAL.match(tag) or not re.fullmatch(r"[\w.-]+/[\w.-]+", repo):
            raise ValueError("notes needs a release tag and owner/repo")
        commit = git("rev-parse", "--verify", tag + "^{commit}").strip()
        notes = tag_notes(git("cat-file", "tag", tag_object), tag, commit)
        with open(out, "w") as dst:
            dst.write(release_body(notes, (ROOT / DOWNLOADS).read_text(), tag, repo))
        print(f"release notes for {tag}: {len(notes.split())} words")
        return 0
    if command == "describe" and not args:
        print(describe())
        return 0
    if command == "bump" and len(args) == 1:
        print(f"{PARAM}: contentVersion {bump_file(args[0], released(git('tag', '--list').split()))}")
        return 0
    if command == "stamp" and len(args) == 3:
        src, dst, version = args
        Path(dst).write_text(stamp(Path(src).read_text(), version))
        return 0
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv))
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError) as error:
        print(f"::error::{error}")
        sys.exit(1)
