#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Suite contract, the shared bootstrap and the shared run wrapper."""

import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

RIG = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(RIG / "lib/python"))
from rig import revision, suite  # noqa: E402

REVISION = "0123456789abcdef0123456789abcdef01234567"


def config(revision=REVISION, repository="https://example.invalid/rig.git",
           module="example.adapter", extra=""):
    return (f'schema_version = 1\n\n[core]\nname = "rig"\nrepository = "{repository}"\n'
            f'revision = "{revision}"\n\n[suite]\nid = "example"\nmodule = "{module}"\n'
            f'modes = ["run", "fuzz"]\n{extra}')


class ContractTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()

    def write(self, text):
        (self.root / suite.FILE).write_text(text)

    def test_valid_contract(self):
        self.write(config())
        loaded = suite.load(self.root)
        self.assertEqual((loaded.id, loaded.module, loaded.modes),
                         ("example", "example.adapter", ("run", "fuzz")))
        self.assertEqual(loaded.core["revision"], REVISION)

    def test_invalid_contracts_name_the_reason(self):
        cases = (
            (config().replace("schema_version = 1", "schema_version = 2"), "schema_version"),
            (config(revision="v1.0"), "full revision"),
            (config(extra="contract_version = 1\n"), "unknown entries"),
            (config().replace('modes = ["run", "fuzz"]', "modes = []"), "list the suite modes"),
            (config(module="../x"), "suite module name"),
            (config(extra="label = 1\n"), r"unknown entries in \[suite\]"),
            ("[core\n", "Invalid TOML"),
        )
        for text, message in cases:
            with self.subTest(message=message):
                self.write(text)
                with self.assertRaisesRegex(RuntimeError, message):
                    suite.load(self.root)
        with self.assertRaisesRegex(RuntimeError, "must be absolute"):
            suite.load(Path("relative"))

    def test_main_validates_mode_build_and_pin_before_dispatch(self):
        package = self.root / "lib/python/example"
        package.mkdir(parents=True)
        (package / "__init__.py").write_text("")
        (package / "adapter.py").write_text(
            "def run(context, argv):\n"
            "    print(context.suite.id, context.mode, argv, context.override)\n"
            "    return 7\n")
        current = patch.object(revision, "current", return_value={
            "commit": REVISION, "dirty": False, "path": "/rig"})
        current.start()
        self.addCleanup(current.stop)
        self.write(config(revision="a" * 40))
        sys.path.insert(0, str(self.root / "lib/python"))
        self.addCleanup(sys.path.remove, str(self.root / "lib/python"))
        self.addCleanup(sys.modules.pop, "example.adapter", None)
        self.addCleanup(sys.modules.pop, "example", None)
        output, errors = io.StringIO(), io.StringIO()
        with patch("sys.stderr", errors):
            self.assertEqual(suite.main(self.root, "run", []), 2)
        self.assertIn(f"is not the pinned revision {'a' * 40}", errors.getvalue())
        self.write(config())
        with patch("sys.stdout", output), patch("sys.stderr", errors):
            self.assertEqual(suite.main(self.root, "run", ["A1"]), 7)
            self.assertEqual(suite.main(self.root, "perf", []), 2)
            self.assertEqual(suite.main(self.root, "fuzz", []), 2)
        self.assertEqual(output.getvalue(), "example run ['A1'] None\n")
        self.assertIn("has no perf mode", errors.getvalue())
        self.assertIn("Module example.adapter does not implement fuzz", errors.getvalue())

        self.write(config(revision="a" * 40))
        with patch("sys.stderr", errors):
            with patch("sys.stdout", io.StringIO()):
                self.assertEqual(suite.main(self.root, "run", [], override=Path("/dev")), 7)
            self.assertIn("Using rig override /dev at", errors.getvalue())

        target = self.root / "target"
        target.mkdir()
        (target / revision.RECORD).write_text(
            '{"commit": "%s", "dirty": false, "path": "/rig"}' % ("f" * 40))
        with patch("sys.stderr", errors), patch("sys.stdout", io.StringIO()):
            self.assertEqual(suite.main(self.root, "run", [], override=Path("/dev")), 7)
        self.assertIn(f"warning: The build in {target} used Rig {'f' * 40}", errors.getvalue())


class ConformanceTests(unittest.TestCase):
    def test_conformance_reports_departures_from_the_layout(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            self.assertIn("missing suite.toml", suite.conformance(root))
            for name in suite.LAYOUT:
                if name not in ("suite.toml", "run", "Makefile"):
                    (root / name).mkdir(parents=True, exist_ok=True)
            (root / "Makefile").write_text("")
            (root / suite.FILE).write_text(config())
            package = root / "lib/python/example"
            package.mkdir()
            for name in suite.PACKAGE:
                (package / name).write_text("")
            for name in ("run", "run-fuzz"):
                (root / name).write_text("")
                (root / name).chmod(0o755)
            self.assertEqual(suite.conformance(root), [])
            (package / "bootstrap.py").unlink()
            (root / "run-fuzz").chmod(0o644)
            (root / "include").rmdir()
            self.assertEqual(suite.conformance(root), [
                "missing include", "missing lib/python/example/bootstrap.py",
                "run-fuzz is not executable"])


if __name__ == "__main__":
    unittest.main()
