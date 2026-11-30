# SPDX-License-Identifier: Apache-2.0
"""File digests, verified downloads and cached GitHub release assets."""

import fcntl
import hashlib
from http.client import HTTPException
import json
from pathlib import Path
import re
import shutil
import tempfile
from urllib.parse import quote, urlsplit
from urllib.request import Request, urlopen

NETWORK_TIMEOUT = 30
USER_AGENT = "rig"
CHUNK_SIZE = 1024 * 1024


def sha256(path):
    """Return the SHA256 hex digest of a file."""
    digest = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for chunk in iter(lambda: stream.read(CHUNK_SIZE), b""):
            digest.update(chunk)
    return digest.hexdigest()


def verify(path, expected):
    """Raise RuntimeError unless the file has the expected SHA256 digest."""
    actual = sha256(path)
    if actual != expected:
        raise RuntimeError(f"SHA256 mismatch for {path}: expected {expected}, actual {actual}")


def download(url, destination, *, expected=None, headers=None, timeout=NETWORK_TIMEOUT):
    """Download url and publish it at destination only when complete and verified.

    The partial file is kept in a temporary directory beside destination and
    removed on failure. Network errors propagate to the caller.
    """
    destination = Path(destination)
    destination.parent.mkdir(parents=True, exist_ok=True)
    request = Request(url, headers={"User-Agent": USER_AGENT, **(headers or {})})
    with tempfile.TemporaryDirectory(prefix=".download-", dir=destination.parent) as temporary:
        partial = Path(temporary) / destination.name
        with urlopen(request, timeout=timeout) as response, partial.open("wb") as stream:
            shutil.copyfileobj(response, stream)
        if expected is not None:
            verify(partial, expected)
        partial.replace(destination)
    return destination


def _release_asset(metadata, repository, name):
    if not isinstance(metadata, dict):
        raise RuntimeError("Expected a GitHub release metadata object")
    tag = metadata.get("tag_name")
    assets = metadata.get("assets")
    if not isinstance(tag, str) or not tag or not isinstance(assets, list):
        raise RuntimeError("GitHub release metadata is missing its tag or assets")
    matches = [asset for asset in assets
               if isinstance(asset, dict) and asset.get("name") == name]
    if len(matches) != 1:
        raise RuntimeError(f"{repository} release {tag}: expected one asset named {name}")
    asset = matches[0]
    digest = asset.get("digest")
    if not isinstance(digest, str) or not re.fullmatch(r"sha256:[0-9a-fA-F]{64}", digest):
        raise RuntimeError(f"{repository} release {tag}: {name} has no published SHA256")
    url = asset.get("browser_download_url")
    if not isinstance(url, str):
        raise RuntimeError(f"{repository} release {tag}: {name} has no download URL")
    parsed = urlsplit(url)
    if (parsed.scheme != "https" or parsed.netloc != "github.com"
            or not parsed.path.startswith(f"/{repository}/releases/download/")
            or not parsed.path.endswith("/" + quote(name, safe=""))
            or parsed.query or parsed.fragment):
        raise RuntimeError(f"{repository} release {tag}: invalid download URL for {name}")
    return url, digest.removeprefix("sha256:").lower()


def _request(url):
    return urlopen(Request(url, headers={
        "User-Agent": USER_AGENT, "Accept": "application/vnd.github+json",
    }), timeout=NETWORK_TIMEOUT)


def _cached_metadata(manifest):
    try:
        return json.loads(manifest.read_text())
    except (ValueError, UnicodeError) as error:
        raise RuntimeError(f"Invalid cached release metadata: {manifest}: {error}") from error


def github_release_asset(repository, name, cache, *, offline=False, prefer_cached=False):
    """Return a verified release asset using the selected cache policy.

    An online call resolves the latest release even when an older release is
    cached unless prefer_cached selects existing metadata. That policy verifies
    cached bytes before reuse and downloads missing bytes from the same release.
    Failures never silently select another release. Offline calls neither access
    the network nor write to the cache.
    """
    if (not re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", repository)
            or any(part in (".", "..") for part in repository.split("/"))):
        raise ValueError(f"Invalid GitHub repository: {repository}")
    if not name or name in (".", "..") or Path(name).name != name or "\\" in name:
        raise ValueError(f"Invalid release asset name: {name}")
    directory = Path(cache) / repository / name
    manifest = directory / "latest.json"
    if offline or (prefer_cached and manifest.is_file()):
        try:
            metadata = _cached_metadata(manifest)
        except FileNotFoundError as error:
            raise RuntimeError(f"Offline release metadata not cached: {manifest}") from error
        _, digest = _release_asset(metadata, repository, name)
        path = directory / digest / name
        try:
            verify(path, digest)
        except FileNotFoundError as error:
            if offline:
                raise RuntimeError(f"Offline release asset not cached: {path}") from error
        else:
            return path

    directory.mkdir(parents=True, exist_ok=True)
    with (directory / ".lock").open("a+b") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        cached_metadata = prefer_cached and manifest.is_file()
        if cached_metadata:
            metadata = _cached_metadata(manifest)
        else:
            url = f"https://api.github.com/repos/{repository}/releases/latest"
            try:
                with _request(url) as response:
                    metadata = json.load(response)
            except (OSError, HTTPException, ValueError, UnicodeError) as error:
                raise RuntimeError(
                    f"Cannot resolve latest {repository} release: {error}") from error
        url, digest = _release_asset(metadata, repository, name)
        path = directory / digest / name
        try:
            verify(path, digest)
        except FileNotFoundError:
            try:
                download(url, path, expected=digest,
                         headers={"Accept": "application/octet-stream"})
            except (OSError, HTTPException) as error:
                raise RuntimeError(f"Cannot download {url}: {error}") from error
        if not cached_metadata:
            with tempfile.TemporaryDirectory(prefix=".metadata-", dir=directory) as temporary:
                staged = Path(temporary) / "latest.json"
                staged.write_text(json.dumps({
                    "tag_name": metadata["tag_name"],
                    "assets": [{"name": name, "digest": f"sha256:{digest}",
                                "browser_download_url": url}],
                }, indent=2) + "\n")
                staged.replace(manifest)
    return path
