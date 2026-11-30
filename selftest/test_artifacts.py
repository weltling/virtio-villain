#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Guest kernel selection from verified release caches."""

import contextlib
import hashlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "lib/python"))
from villain import bootstrap  # noqa: E402
bootstrap.load()
from rig import artifacts  # noqa: E402
from villain import vmm  # noqa: E402

REPOSITORY = "example/project"
ASSET = "firmware.fd"


class ArtifactTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.cache = Path(temporary.name) / "cache"
        self.directory = self.cache / REPOSITORY / ASSET
        self.body = b"release asset fixture"
        self.digest = hashlib.sha256(self.body).hexdigest()
        self.metadata = {
            "tag_name": "v1",
            "assets": [{
                "name": ASSET, "digest": f"sha256:{self.digest}",
                "browser_download_url": (
                    f"https://github.com/{REPOSITORY}/releases/download/v1/{ASSET}"),
            }],
        }

    def resolve(self, **kwargs):
        return artifacts.github_release_asset(REPOSITORY, ASSET, self.cache, **kwargs)

    def network(self, metadata=None, body=None):
        metadata = self.metadata if metadata is None else metadata
        body = self.body if body is None else body
        return patch.object(artifacts, "urlopen", side_effect=[
            io.BytesIO(json.dumps(metadata).encode()), io.BytesIO(body)])

    def populate(self):
        with self.network():
            return self.resolve()

    def assert_no_partial_files(self):
        for pattern in (".download-*", ".metadata-*"):
            self.assertEqual(list(self.directory.glob(pattern)), [])

    def test_guest_kernel_uses_verified_cache_and_rejects_changed_bytes(self):
        name = "vmlinux-x86_64"
        repository = vmm.KERNEL_REPOSITORY
        self.metadata["assets"][0].update(
            name=name, browser_download_url=(
                f"https://github.com/{repository}/releases/download/v1/{name}"))
        with patch.object(vmm, "_SCRIPT_DIR", str(self.cache.parent)), \
             patch.object(vmm.platform, "machine", return_value="x86_64"):
            with self.network() as opened:
                path = Path(vmm.fetch_kernel())
            self.assertEqual(opened.call_count, 2)
            self.assertEqual(path, self.cache.parent / "target/kernel-cache" /
                             repository / name / self.digest / name)
            self.assertEqual(path.read_bytes(), self.body)
            with patch.object(artifacts, "urlopen") as opened:
                self.assertEqual(vmm.fetch_kernel(), str(path))
            opened.assert_not_called()
            path.write_bytes(b"corrupt")
            with patch.object(artifacts, "urlopen") as opened, \
                 self.assertRaisesRegex(
                     RuntimeError, "Cannot acquire guest kernel.*SHA256 mismatch"):
                vmm.fetch_kernel()
            opened.assert_not_called()

    def test_guest_kernel_keeps_existing_local_images_without_modifying_them(self):
        root = self.cache.parent
        local = root / "target/vmlinux-x86_64"
        local.parent.mkdir()
        local.write_bytes(b"local kernel")
        before = local.stat().st_mtime_ns
        with patch.object(vmm, "_SCRIPT_DIR", str(root)), \
             patch.object(vmm.platform, "machine", return_value="x86_64"), \
             patch.object(artifacts, "urlopen") as opened, \
             contextlib.redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(vmm.fetch_kernel(), str(local))
        opened.assert_not_called()
        self.assertIn("without a recorded release checksum", errors.getvalue())
        self.assertEqual(local.read_bytes(), b"local kernel")
        self.assertEqual(local.stat().st_mtime_ns, before)
        self.assertFalse((root / "target/kernel-cache").exists())

    def test_guest_kernel_selection_preserves_architecture_and_mmio_defaults(self):
        for arch, mmio, name in (
                ("x86_64", False, "vmlinux-x86_64"),
                ("x86_64", True, "bzImage-x86_64"),
                ("aarch64", False, "Image-arm64"),
                ("aarch64", True, "Image-arm64")):
            with self.subTest(arch=arch, mmio=mmio), \
                 patch.object(vmm, "_SCRIPT_DIR", str(self.cache.parent)), \
                 patch.object(vmm.platform, "machine", return_value=arch), \
                 patch.object(artifacts, "github_release_asset",
                              return_value=Path("/cache") / name) as resolve:
                self.assertEqual(vmm.fetch_kernel(mmio), "/cache/" + name)
            resolve.assert_called_once_with(
                vmm.KERNEL_REPOSITORY, name, self.cache.parent / "target/kernel-cache",
                prefer_cached=True)

    def test_guest_kernel_reports_unsupported_architecture_and_cache_errors(self):
        with patch.object(vmm.platform, "machine", return_value="unknown"), \
             patch.object(artifacts, "github_release_asset") as resolve, \
             self.assertRaisesRegex(RuntimeError, "Use --kernel"):
            vmm.fetch_kernel()
        resolve.assert_not_called()
        with patch.object(vmm, "_SCRIPT_DIR", str(self.cache.parent)), \
             patch.object(vmm.platform, "machine", return_value="x86_64"), \
             patch.object(artifacts, "github_release_asset",
                          side_effect=PermissionError("Cache is not writable")), \
             self.assertRaisesRegex(RuntimeError, "Cannot acquire guest kernel.*not writable"):
            vmm.fetch_kernel()
