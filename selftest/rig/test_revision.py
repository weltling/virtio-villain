#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Rig revision identity, build records and run time checks."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lib/python"))
from rig import revision  # noqa: E402


def git(root, *arguments):
    return subprocess.run(["git", "-C", str(root), *arguments], check=True,
                          capture_output=True, text=True).stdout.strip()


class RevisionTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name)
        self.rig = self.work / "rig"
        self.rig.mkdir()
        git(self.rig, "init", "-q")
        (self.rig / "file").write_text("one\n")
        git(self.rig, "add", "file")
        git(self.rig, "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "one")
        root = patch.object(revision, "ROOT", self.rig)
        root.start()
        self.addCleanup(root.stop)
        self.build = self.work / "target"

    def commit(self, text):
        (self.rig / "file").write_text(text)
        git(self.rig, "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qam", text)
        return git(self.rig, "rev-parse", "HEAD")

    def test_current_reports_commit_and_tracked_changes_only(self):
        head = git(self.rig, "rev-parse", "HEAD")
        self.assertEqual(revision.current(),
                         {"commit": head, "dirty": False, "path": str(self.rig)})
        (self.rig / "untracked").write_text("x")
        self.assertFalse(revision.current()["dirty"])
        (self.rig / "file").write_text("changed\n")
        self.assertTrue(revision.current()["dirty"])

    def test_record_keeps_an_unchanged_file(self):
        path = revision.record(self.build)
        stamp = path.stat().st_mtime_ns
        self.assertEqual(revision.record(self.build).stat().st_mtime_ns, stamp)
        self.assertEqual(json.loads(path.read_text()), revision.current())

    def test_check_detects_another_revision(self):
        self.assertEqual(revision.check(self.build), revision.current())
        revision.record(self.build)
        built = revision.current()["commit"]
        self.assertEqual(revision.check(self.build)["commit"], built)
        newer = self.commit("two\n")
        message = f"used Rig {built} but this run uses Rig {newer}"
        with self.assertRaisesRegex(RuntimeError, message):
            revision.check(self.build)
        revision.record(self.build)
        self.assertEqual(revision.check(self.build)["commit"], newer)

    def test_checkout_without_git_is_identified_by_path(self):
        plain = self.work / "plain"
        plain.mkdir()
        with patch.object(revision, "ROOT", plain):
            revision.record(self.build)
            self.assertEqual(revision.check(self.build)["commit"], "unknown")
        with self.assertRaisesRegex(RuntimeError, "unknown revision at"):
            revision.check(self.build)

    def test_exported_tree_is_identified_by_its_stamp(self):
        plain = self.work / "plain"
        plain.mkdir()
        (plain / revision.STAMP).write_text("a" * 40 + "\n")
        self.assertEqual(revision.identify(plain),
                         {"commit": "a" * 40, "dirty": False, "path": str(plain)})
        (plain / revision.STAMP).write_text("short\n")
        self.assertEqual(revision.identify(plain)["commit"], "unknown")

    def test_unreadable_record_is_an_error(self):
        self.build.mkdir()
        (self.build / revision.RECORD).write_text("{")
        with self.assertRaisesRegex(RuntimeError, "Unreadable Rig build record"):
            revision.check(self.build)


if __name__ == "__main__":
    unittest.main()
