#!/usr/bin/env python3
# Navi5 — offline tests for release-version.py. SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
import json
from pathlib import Path

spec = importlib.util.spec_from_file_location("rv", Path(__file__).with_name("release-version.py"))
rv = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rv)


def raises(call, text=""):
    try:
        call()
    except ValueError as error:
        assert text in str(error), error
        return
    raise AssertionError("accepted")


BETA = {"v0.8.0-beta.1"}
released = rv.released(BETA | {"not-a-tag", "v01.0.0"})
assert released == {(0, 8, 0)}
assert rv.parse("01.000.000") == (1, 0, 0) and rv.content_version((1, 2, 3)) == "01.002.003"
assert rv.tag_of((1, 0, 0)) == "v1.0.0"
for bad in ("1.0.0", "01.00.000", "", None):
    raises(lambda: rv.parse(bad))
raises(lambda: rv.content_version((1, 1000, 0)), "does not fit")

# The template holds the placeholder; builds stamp the real version into their copy.
template = (rv.ROOT / "app/sce_sys/param.json").read_text()
assert json.loads(template)["contentVersion"] == rv.PLACEHOLDER
stamped = rv.stamp(template, "01.000.002")
assert json.loads(stamped)["contentVersion"] == "01.000.002"
assert stamped.replace("01.000.002", rv.PLACEHOLDER) == template   # only the value changes
raises(lambda: rv.stamp(template, "1.0.2"))
raises(lambda: rv.stamp("{}", "01.000.002"), "exactly one")

NOTES = "Play Next now works from the **search results**. See [saved login](docs/SAVED_LOGIN.md).\n"


def body(notes, extra=""):
    return f"## Summary\n\nx\n\n## Release notes\n\n<!-- viewer-facing -->\n{notes}\n## PS5 test\n\nN/A: docs{extra}"


# Notes section: comments removed, ends at the next heading, absent when missing.
assert rv.notes_section(body(NOTES)) == NOTES.strip()
assert rv.notes_section(body("<!--\nhint\n-->")) == ""
assert rv.notes_section("## Summary\n\nx") is None
assert rv.notes_section(body(NOTES).replace("\n", "\r\n")) == NOTES.strip()

# Exactly one known release label.
for labels in ([], ["release:major", "release:skip"], ["release:huge"]):
    assert "exactly one" in rv.check_pr(labels, body(NOTES))[0]
# Release labels need real notes; skip may leave them empty or N/A.
for label in ("release:major", "release:minor", "release:patch"):
    assert rv.check_pr([label, "bug"], body(NOTES)) == []
    assert "needs viewer-facing" in rv.check_pr([label], body(""))[0]
    assert "needs viewer-facing" in rv.check_pr([label], body("N/A: internal"))[0]
    assert "missing" in rv.check_pr([label], "## Summary\n\nx")[0]
for notes in ("", "N/A", "N/A: CI only", NOTES):
    assert rv.check_pr(["release:skip"], body(notes)) == []
assert rv.check_pr(["release:skip"], "no template") == []
assert "201 words" in rv.check_pr(["release:patch"], body("word " * 201))[0]
assert rv.check_pr(["release:patch"], body("word " * 200)) == []
# Git's tag-message cleanup would drop heading lines, so they are refused up front.
assert "headings" in rv.check_pr(["release:patch"], body("Fixed.\n### Limits\nNone."))[0]

# Plan: the merged PR's label decides the tag; the notes become the tag message.
SHA = "a" * 40
v101 = released | {(1, 0, 0), (1, 0, 1)}


def pr(label, notes=NOTES, sha=SHA, merged=True):
    return {"number": 7, "merged": merged, "merge_commit_sha": sha,
            "labels": [{"name": label}], "body": body(notes)}


for label, tag in (("release:patch", "v1.0.2"), ("release:minor", "v1.1.0"), ("release:major", "v2.0.0")):
    got, message = rv.plan(pr(label), SHA, v101, [], True)
    assert got == tag and message == f"Navi5 {tag}\n\n{NOTES.strip()}\n", message
assert rv.plan(pr("release:patch"), SHA, released, [], True)[0] == "v0.8.1"
assert rv.plan(pr("release:patch"), SHA, set(), [], True)[0] == "v0.0.1"
assert rv.plan(pr("release:skip", "N/A"), SHA, v101, [], True) is None
assert rv.plan(pr("release:patch"), SHA, v101, ["v1.0.1"], True) is None   # rerun on a tagged commit
raises(lambda: rv.plan(pr("release:patch", ""), SHA, v101, [], True), "needs viewer-facing")
raises(lambda: rv.plan(pr("release:patch", sha="b" * 40), SHA, v101, [], True), "not merged as")
raises(lambda: rv.plan(pr("release:patch", merged=False), SHA, v101, [], True), "not merged as")
raises(lambda: rv.plan({**pr("release:patch"), "labels": []}, SHA, v101, [], True), "exactly one")
raises(lambda: rv.plan(pr("release:patch"), SHA, v101, [], False), "older merge")

# Tag message -> release body; the tag must be annotated, name its commit and carry notes.
raw = f"object {SHA}\ntype commit\ntag v1.0.2\ntagger x <x@example.invalid> 0 +0000\n\nNavi5 v1.0.2\n\n{NOTES}"
assert rv.tag_notes(raw, "v1.0.2", SHA) == NOTES.strip()
assert rv.tag_notes(raw + "-----BEGIN PGP SIGNATURE-----\nxyz\n", "v1.0.2", SHA) == NOTES.strip()
raises(lambda: rv.tag_notes(raw, "v1.0.3", SHA), "not an annotated tag")
raises(lambda: rv.tag_notes(raw, "v1.0.2", "b" * 40), "names")
raises(lambda: rv.tag_notes(raw.split("\n\nNavi5")[0] + "\n\nNavi5 v1.0.2\n", "v1.0.2", SHA), "no release notes")
raises(lambda: rv.tag_notes(f"object {SHA}\ntype commit\ntag v1.0.2\n", "v1.0.2", SHA), "not an annotated")
downloads = (rv.ROOT / rv.DOWNLOADS).read_text()
page = rv.release_body(rv.tag_notes(raw, "v1.0.2", SHA), downloads, "v1.0.2", "owner/navi5")
assert page.startswith("Play Next now works from the **search results**. See "
                       "[saved login](https://github.com/owner/navi5/blob/v1.0.2/docs/SAVED_LOGIN.md).")
assert "`Navi5-01.000.002.zip`" in page and "`Navi5-01.000.002-third-party-source.tar.gz`" in page
assert "{" not in page and "](../" not in page and "](docs/" not in page
assert "https://github.com/owner/navi5/blob/v1.0.2/docs/RECIPIENT_RELINK.md" in page
# Link pinning: relative links resolve against their file; escapes are refused.
pinned = rv.pin_links("[a](../SAVED_LOGIN.md) [b](../../README.md#controls) [c](https://x.org/y) [d](#z)",
                      "v1.0.0", "owner/navi5", "docs/releases/v1.0.0.md")
assert pinned == ("[a](https://github.com/owner/navi5/blob/v1.0.0/docs/SAVED_LOGIN.md) "
                  "[b](https://github.com/owner/navi5/blob/v1.0.0/README.md#controls) [c](https://x.org/y) [d](#z)"), pinned
raises(lambda: rv.pin_links("[x](../../../etc/passwd)", "v1.0.0", "o/r", "docs/releases/v1.0.0.md"), "leaves")
raises(lambda: rv.pin_links("[x](../etc)", "v1.0.0", "o/r", "README.md"), "leaves")

# Mirrored tags: final vX.Y.Z, newest, on master, containing the previous release.
assert rv.check_tag("v1.0.2", v101, True, True) == []
assert rv.check_tag("v1.0.0", released, True, True) == []
assert "not above" in rv.check_tag("v1.0.1", v101, True, True)[0]
assert "not a final" in rv.check_tag("v1.1.0-beta.1", v101, True, True)[0]
assert "not a final" in rv.check_tag("v01.0.2", v101, True, True)[0]
assert "not point at a commit on master" in rv.check_tag("v1.0.2", v101, False, True)[0]
assert "previous release" in rv.check_tag("v1.0.2", v101, True, False)[0]
# describe: this checkout's newest reachable release, or the placeholder.
assert rv.parse(rv.describe())
assert rv.describe("0" * 40) == rv.PLACEHOLDER   # not a commit: as without Git
print("release version ok")
