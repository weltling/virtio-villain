#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Release tarballs with the pinned rig embedded."""

import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lib/python"))
from rig import release, revision  # noqa: E402


def git(root, *arguments):
    return subprocess.run(["git", "-C", str(root), "-c", "user.name=t", "-c", "user.email=t@t",
                           *arguments], check=True, capture_output=True, text=True).stdout.strip()


def repository(path, files):
    path.mkdir()
    git(path, "init", "-q")
    for name, text in files.items():
        (path / name).write_text(text)
    git(path, "add", "-A")
    git(path, "commit", "-qm", "initial")
    return git(path, "rev-parse", "HEAD")


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name)
        self.pinned = repository(self.work / "rig", {"file": "rig\n"})
        self.suite = self.work / "suite"
        repository(self.suite, {"suite.toml": self.config(self.pinned), ".gitignore": "target/\n"})
        git(self.suite, "tag", "v1")
        root = patch.object(revision, "ROOT", self.work / "rig")
        root.start()
        self.addCleanup(root.stop)
        environment = patch.dict(os.environ, {"RIG_DIR": ""})
        environment.start()
        self.addCleanup(environment.stop)

    @staticmethod
    def config(pinned):
        return (f'schema_version = 1\n\n[core]\nname = "rig"\nrepository = "x"\n'
                f'revision = "{pinned}"\n\n[suite]\nid = "example"\nmodule = "example"\n'
                'modes = ["run"]\n')

    def test_tarball_embeds_the_pinned_rig(self):
        tarball = release.build(self.suite, self.suite / "target/release")
        self.assertEqual(tarball.name, "example-v1.tar.gz")
        with tarfile.open(tarball) as stream:
            names = set(stream.getnames())
            stamp = stream.extractfile("example-v1/rig/REVISION").read().decode()
            suite_stamp = stream.extractfile("example-v1/REVISION").read().decode()
        self.assertTrue({"example-v1/suite.toml", "example-v1/rig/file"} <= names)
        self.assertEqual(stamp, self.pinned + "\n")
        self.assertEqual(suite_stamp, git(self.suite, "rev-parse", "HEAD") + "\n")
        self.assertEqual([path.name for path in tarball.parent.iterdir()], [tarball.name])

    def test_refusals(self):
        output = self.suite / "target/release"
        with patch.dict(os.environ, {"RIG_DIR": "../rig"}):
            with self.assertRaisesRegex(RuntimeError, "Unset RIG_DIR"):
                release.build(self.suite, output)
        (self.suite / "suite.toml").write_text(self.config("b" * 40))
        with self.assertRaisesRegex(RuntimeError, "uncommitted changes"):
            release.build(self.suite, output)
        git(self.suite, "commit", "-qam", "pin")
        with self.assertRaisesRegex(RuntimeError, "is not the pinned revision"):
            release.build(self.suite, output)
        (self.suite / "suite.toml").write_text(self.config(self.pinned))
        git(self.suite, "commit", "-qam", "pin back")
        (self.work / "rig/file").write_text("changed\n")
        with self.assertRaisesRegex(RuntimeError, "with local changes"):
            release.build(self.suite, output)
        self.assertFalse(output.exists() and any(output.iterdir()))


if __name__ == "__main__":
    unittest.main()
