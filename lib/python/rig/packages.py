# SPDX-License-Identifier: Apache-2.0
"""Verified package caches and prepared file bundles."""

import fcntl
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

from rig.artifacts import download as fetch_url, sha256, verify


def download(name, expected, cache, *, url):
    path = cache / Path(name).name
    for cached in (path, cache.parent / path.name):
        if cached.exists():
            verify(cached, expected)
            return cached
    print(f"Downloading {path.name}", flush=True)
    return fetch_url(url, path, expected=expected)


def prepare(output, name, pins, files, *, download, populate, required=(),
            cache_name="packages"):
    """Extract pinned archives and atomically publish a verified file manifest.

    populate receives the extraction root and returns the directory to publish.
    Existing files are adopted only after verification. Required files must
    already exist when adopting a manually prepared directory.
    """
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    destination = output / name
    with (output / ".lock").open("a+b") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        manifest_path = destination / "manifest.json"
        if manifest_path.exists():
            manifest = json.loads(manifest_path.read_text())
            if (not isinstance(manifest, dict) or manifest.get("packages") != pins
                    or not isinstance(manifest.get("files"), dict)
                    or set(manifest["files"]) != set(files)):
                raise RuntimeError(
                    f"Prepared component metadata does not match pinned packages: {destination}")
            for entry in files:
                verify(destination / entry, manifest["files"][entry])
            return destination
        if not shutil.which("bsdtar"):
            raise RuntimeError("Missing package extraction tool: bsdtar")
        cache = output / cache_name
        cache.mkdir(exist_ok=True)
        archives = [download(entry, digest, cache) for entry, digest in pins.items()]
        with tempfile.TemporaryDirectory(prefix=".extract-", dir=output) as temporary:
            root = Path(temporary)
            for archive in archives:
                subprocess.run(["bsdtar", "-xf", str(archive), "-C", str(root)], check=True)
            prepared = populate(root)
            (prepared / "manifest.json").write_text(json.dumps({
                "packages": pins,
                "files": {entry: sha256(prepared / entry) for entry in files},
            }, indent=2) + "\n")
            if destination.exists():
                if (not destination.is_dir() or destination.is_symlink()
                        or any(path.is_symlink() for path in destination.rglob("*"))):
                    raise RuntimeError(
                        f"Existing prepared files must not contain symbolic links: {destination}")
                for entry in files:
                    path = destination / entry
                    if path.exists() or entry in required:
                        verify(path, sha256(prepared / entry))
                for entry in files:
                    path = destination / entry
                    if not path.exists():
                        path.parent.mkdir(parents=True, exist_ok=True)
                        shutil.copyfile(prepared / entry, path)
                (prepared / "manifest.json").replace(manifest_path)
            else:
                prepared.rename(destination)
    return destination
