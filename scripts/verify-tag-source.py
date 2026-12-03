#!/usr/bin/env python3
# Navi5 — check that a release tag is the commit a third-party source asset was built from.
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run after tagging and before publishing; read-only, offline.

    python3 -B scripts/verify-tag-source.py Navi5-<version>-third-party-source.tar.gz <tag>

The asset no longer carries Navi5's own source: recipients take the host's
automatic source archive of the release tag. That only works if the tag is
exactly the commit recorded in the asset's source/manifest.json, and if that
archive has the same tracked files as the export validated during the build.
The tree holds the placeholder contentVersion 00.000.000; the build stamps the
tag's version, so the receipt must name the tag as the version it built.
"""
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tarfile

ROOT = Path(__file__).resolve().parents[1]


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def members(asset):
    """{name: bytes} of the gzip tar asset; only plain, unique, relative regular files."""
    files = {}
    with tarfile.open(asset, mode='r:gz') as tar:
        for member in tar:
            parts = member.name.split('/')
            require(member.isreg() and not member.name.startswith('/') and '..' not in parts and '' not in parts,
                    'unsafe asset member: ' + member.name)
            require(member.name not in files, 'duplicate asset member: ' + member.name)
            files[member.name] = tar.extractfile(member).read()
    return files


def verify(asset, tag, repo=ROOT):
    files = members(asset)
    names = set(files)
    require(not any(Path(n).name == 'navi5.tar' for n in names), 'asset still carries a repository export')
    for sums, prefix in (('SHA256SUMS', ''), ('source/SHA256SUMS', 'source/')):
        listed = set()
        for line in files[sums].decode().splitlines():
            expected, name = line.split('  ', 1)
            require(prefix + name in files and digest(files[prefix + name]) == expected, 'checksum mismatch: ' + prefix + name)
            listed.add(prefix + name)
        scope = {n for n in names if n.startswith(prefix) and n != sums} if prefix else names - {sums}
        require(listed == scope, sums + ' does not cover exactly the shipped files')
    manifest = json.loads(files['source/manifest.json'])
    receipt = json.loads(files['validation.json'])
    notes = files['DISTRIBUTION.md'].decode()
    revision = manifest.get('revision')
    require(isinstance(revision, str) and re.fullmatch(r'[0-9a-f]{40}', revision), 'manifest revision is not a full commit hash')
    require(manifest.get('status') == 'COMPLETE', 'source manifest is not COMPLETE')
    require(receipt.get('revision') == revision, 'validation receipt names another commit')
    require(revision in notes, 'DISTRIBUTION.md names another commit')
    require(receipt.get('version') == tag, f"asset was built as version {receipt.get('version')}, not {tag}")
    commit = subprocess.check_output(['git', 'rev-parse', '--verify', '--quiet', tag + '^{commit}'],
                                     cwd=repo, text=True).strip()
    require(commit == revision, f'tag {tag} is commit {commit}, but the asset was built from {revision}')
    # export-ignore (.gitattributes) keeps host archives equal to the validated export.
    export = subprocess.check_output(['git', 'archive', '--format=tar', commit], cwd=repo)
    recorded = re.search(r'SHA-256 ([0-9a-f]{64})\) is not', notes)
    require(recorded is not None, 'DISTRIBUTION.md lacks the validated export digest')
    require(digest(export) == recorded.group(1), 'tag archive content differs from the export validated at build time')
    print(f'PASS: tag {tag} is commit {revision} and the built version; tag archive matches the validated source export')
    return revision


if __name__ == '__main__':
    try:
        require(len(sys.argv) == 3, 'usage: verify-tag-source.py ASSET.tar.gz TAG')
        verify(sys.argv[1], sys.argv[2])
    except (ValueError, OSError, KeyError, EOFError, subprocess.CalledProcessError, tarfile.TarError) as error:
        print(f'ERROR: {error}', file=sys.stderr)
        sys.exit(1)
