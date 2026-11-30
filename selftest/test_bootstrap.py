#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Rig provisioning, offline use, overrides and cleanup through the bootstrap."""

from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = "villain"


def config(revision, repository):
    return (f'schema_version = 1\n\n[core]\nname = "rig"\nrepository = "{repository}"\n'
            f'revision = "{revision}"\n\n[suite]\nid = "example"\nmodule = "example"\n'
            'modes = ["run"]\n')


def git(cwd, *arguments):
    return subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t", *arguments],
                          cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()


@unittest.skipUnless(shutil.which("git"), "Git required")
class BootstrapTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name)
        self.upstream = self.work / "upstream"
        (self.upstream / "lib/python/rig").mkdir(parents=True)
        git(self.work, "init", "-q", str(self.upstream))
        self.first = self.publish("first")
        self.consumer = self.work / "consumer"
        self.consumer.mkdir()
        git(self.consumer, "init", "-q")
        package = self.consumer / "lib/python" / PACKAGE
        package.mkdir(parents=True)
        for name in ("__init__.py", "bootstrap.py", "__main__.py"):
            shutil.copy2(ROOT / "lib/python" / PACKAGE / name, package / name)
        shutil.copy2(ROOT / "run", self.consumer / "run")
        self.cache = self.consumer / ".deps/rig"
        self.pin(self.first)

    def publish(self, label):
        (self.upstream / "lib/python/rig/__init__.py").write_text(f"LABEL = {label!r}\n")
        (self.upstream / "lib/python/rig/suite.py").write_text(
            "def main(root, mode, argv, override=None):\n"
            "    print(root, mode, argv, override)\n"
            "    return 3\n")
        git(self.upstream, "add", "-A")
        git(self.upstream, "commit", "-qm", label)
        return git(self.upstream, "rev-parse", "HEAD")

    def pin(self, revision, repository=None):
        (self.consumer / "suite.toml").write_text(config(revision, repository or self.upstream))

    def execute(self, command, **environment):
        variables = {key: value for key, value in os.environ.items()
                     if key not in ("RIG_DIR", "PYTHONPATH")}
        variables["PYTHONDONTWRITEBYTECODE"] = "1"
        return subprocess.run(command, cwd=self.work, env={**variables, **environment},
                              capture_output=True, text=True, timeout=60)

    def call(self, *arguments, **environment):
        """Run ./run with arguments."""
        return self.execute([str(self.consumer / "run"), *arguments], **environment)

    def bootstrap(self, *arguments, **environment):
        """Run python3 -m PACKAGE with arguments."""
        return self.execute([sys.executable, "-m", PACKAGE, *arguments],
                            PYTHONPATH=str(self.consumer / "lib/python"), **environment)

    def test_explicit_provisioning_offline_reuse_and_dispatch(self):
        missing = self.call("A1")
        self.assertEqual(missing.returncode, 2)
        self.assertIn(f"rig {self.first} is not provisioned", missing.stderr)
        self.assertIn("Run make deps or set RIG_DIR", missing.stderr)
        offline = self.bootstrap("deps", "--offline")
        self.assertEqual(offline.returncode, 2)
        self.assertIn("OFFLINE is set", offline.stderr)
        self.assertFalse(self.cache.exists())
        fetched = self.bootstrap("deps")
        self.assertEqual(fetched.returncode, 0, fetched.stderr)
        self.assertIn(f"Fetching rig {self.first}", fetched.stderr)
        shutil.rmtree(self.upstream)
        self.assertEqual(self.bootstrap("deps", "--offline").returncode, 0)
        ran = self.call("A1")
        self.assertEqual(ran.returncode, 3, ran.stderr)
        self.assertEqual(ran.stdout, f"{self.consumer} run ['A1'] None\n")

    def test_pin_change_provisions_the_new_revision_beside_the_old(self):
        self.assertEqual(self.bootstrap("deps").returncode, 0)
        second = self.publish("second")
        self.pin(second)
        self.assertEqual(self.bootstrap("path").returncode, 2)
        self.assertEqual(self.bootstrap("deps").returncode, 0)
        self.assertEqual(self.bootstrap("path").stdout.strip(),
                         str(self.cache / second))
        self.assertTrue((self.cache / self.first).is_dir())

    def test_concurrent_provisioning_publishes_one_checkout(self):
        with ThreadPoolExecutor(8) as pool:
            results = list(pool.map(lambda _: self.bootstrap("deps"), range(8)))
        for result in results:
            self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(sorted(path.name for path in self.cache.iterdir()),
                         [".lock", self.first])

    def test_failures_name_the_cause(self):
        cases = (
            ("deadbeef", None, "must be a full commit ID"),
            ("1" * 40, None, f"Cannot provision rig {'1' * 40}"),
            (self.first, str(self.work / "missing"), "Cannot provision rig"),
        )
        for revision_id, repository, message in cases:
            with self.subTest(message=message):
                self.pin(revision_id, repository)
                result = self.bootstrap("deps")
                self.assertEqual(result.returncode, 2)
                self.assertIn(message, result.stderr)
                self.assertEqual(list(self.cache.glob(".partial-*")), [])
        self.pin(self.first)
        self.assertEqual(self.bootstrap("deps").returncode, 0)
        checkout = self.cache / self.first
        (checkout / "lib/python/rig/__init__.py").write_text("changed = True\n")
        self.assertIn("has modified files. Run make clean-deps and make deps.",
                      self.bootstrap("path").stderr)
        git(checkout, "checkout", "-q", "--", ".")
        git(checkout, "commit", "-q", "--allow-empty", "-m", "local")
        self.assertIn(f"instead of {self.first}", self.bootstrap("path").stderr)

    def test_rig_dir_is_used_as_is_and_never_modified(self):
        developer = self.work / "developer"
        shutil.copytree(self.upstream, developer)
        before = sorted(str(path.relative_to(developer)) for path in developer.rglob("*"))
        relative = os.path.relpath(developer, self.consumer)
        for action in ("path", "deps", "clean-deps"):
            result = self.bootstrap(action, RIG_DIR=relative)
            self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Nothing fetched", self.bootstrap("deps", RIG_DIR=relative).stderr)
        refused = self.bootstrap("clean", relative, RIG_DIR=relative)
        self.assertEqual(refused.returncode, 2)
        self.assertEqual(self.call("A1", RIG_DIR=relative).stdout,
                         f"{self.consumer} run ['A1'] {developer}\n")
        self.assertFalse(self.cache.exists())
        self.assertEqual(
            sorted(str(path.relative_to(developer)) for path in developer.rglob("*")), before)

    def test_embedded_rig_is_used_without_git_or_cache(self):
        embedded = self.consumer / "rig"
        shutil.copytree(self.upstream, embedded, ignore=shutil.ignore_patterns(".git"))
        (embedded / "REVISION").write_text(self.first + "\n")
        self.assertEqual(self.bootstrap("path").stdout.strip(), str(embedded))
        self.assertEqual(self.bootstrap("deps", "--offline").returncode, 0)
        self.assertEqual(self.call("A1").returncode, 3)
        self.assertEqual(self.bootstrap("clean", "rig").returncode, 2)
        self.assertFalse(self.cache.exists())
        (embedded / "REVISION").write_text("other\n")
        self.assertIn("holds rig other", self.bootstrap("path").stderr)

    def test_clean_removes_only_generated_paths(self):
        (self.consumer / "source.c").write_text("")
        git(self.consumer, "add", "source.c")
        (self.consumer / "target/obj").mkdir(parents=True)
        self.assertEqual(self.bootstrap("deps").returncode, 0)
        for output in (".", "..", "source.c", ".deps", ".git", "/tmp"):
            with self.subTest(output=output):
                self.assertEqual(self.bootstrap("clean", output).returncode, 2)
        self.assertEqual(self.bootstrap("clean", "target").returncode, 0)
        self.assertFalse((self.consumer / "target").exists())
        self.assertTrue((self.consumer / "source.c").exists())
        (self.consumer / ".deps/other").mkdir()
        self.assertEqual(self.bootstrap("clean-deps").returncode, 0)
        self.assertFalse(self.cache.exists())
        self.assertTrue((self.consumer / ".deps/other").is_dir())


if __name__ == "__main__":
    unittest.main()
