#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Verified prepared file reuse and adoption without network access."""

from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "lib/python"))
from rig import packages  # noqa: E402


class PackageTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.output = Path(temporary.name)

    def prepare(self):
        def populate(root):
            prepared = root / "files"
            prepared.mkdir()
            (prepared / "boot").write_bytes(b"boot image")
            (prepared / "license").write_bytes(b"license")
            return prepared

        return packages.prepare(
            self.output, "prepared", {"example.rpm": "pin"}, ("boot", "license"),
            download=lambda *args: self.output / "example.rpm",
            populate=populate, required=("boot",))

    def test_reuses_manifest_without_extraction_and_rejects_modified_file(self):
        with patch.object(packages.shutil, "which", return_value="/tool"), \
                patch.object(packages.subprocess, "run"):
            directory = self.prepare()
        with patch.object(packages.shutil, "which", side_effect=AssertionError("tool lookup")):
            self.assertEqual(self.prepare(), directory)
            (directory / "boot").write_bytes(b"modified")
            with self.assertRaisesRegex(RuntimeError, "SHA256 mismatch"):
                self.prepare()

    def test_adoption_requires_matching_boot_and_only_copies_missing_files(self):
        directory = self.output / "prepared"
        directory.mkdir()
        boot = directory / "boot"
        boot.write_bytes(b"wrong")
        with patch.object(packages.shutil, "which", return_value="/tool"), \
                patch.object(packages.subprocess, "run"):
            with self.assertRaisesRegex(RuntimeError, "SHA256 mismatch"):
                self.prepare()
            self.assertFalse((directory / "license").exists())
            self.assertFalse((directory / "manifest.json").exists())
            boot.write_bytes(b"boot image")
            self.assertEqual(self.prepare(), directory)
        self.assertEqual((directory / "license").read_bytes(), b"license")

    def test_extraction_failure_does_not_publish_partial_output(self):
        with patch.object(packages.shutil, "which", return_value="/tool"), \
                patch.object(packages.subprocess, "run", side_effect=OSError("extract failed")):
            with self.assertRaisesRegex(OSError, "extract failed"):
                self.prepare()
        self.assertFalse((self.output / "prepared").exists())
        self.assertEqual(list(self.output.glob(".extract-*")), [])


if __name__ == "__main__":
    unittest.main()
