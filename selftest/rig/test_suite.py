# SPDX-License-Identifier: Apache-2.0
"""Suite dispatch and generated path protection."""

import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "lib/python"))
from rig import clean, suite  # noqa: E402


class DispatchTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        library = self.root / "lib/python"
        library.mkdir(parents=True)
        for name, modes in (("example", ("run", "kernel")), ("other", ("perf",))):
            package = library / name
            package.mkdir()
            (package / "__init__.py").write_text('TAG = "ex"\nPROTOCOL_PREFIX = "EX"\n')
            (package / "suite.py").write_text("".join(
                f"def {mode}(context, argv):\n"
                "    print(context.root, context.name, context.mode, context.target, argv)\n"
                "    return 7\n" for mode in modes))
        (library / "not_a_suite").mkdir()
        sys.path.insert(0, str(library))
        self.addCleanup(sys.path.remove, str(library))
        for name in ("example", "other"):
            self.addCleanup(sys.modules.pop, name, None)
            self.addCleanup(sys.modules.pop, f"{name}.suite", None)
        root = patch.object(suite, "ROOT", self.root)
        root.start()
        self.addCleanup(root.stop)

    def call(self, mode, argv):
        output = io.StringIO()
        with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
            status = suite.main(mode, argv)
        return status, output.getvalue()

    def test_usage_lists_only_suites_supporting_the_mode(self):
        for mode, name in (("run", "example"), ("kernel", "example"), ("perf", "other")):
            for arguments, expected in (([], 2), (["--help"], 0), (["-h"], 0),
                                        (["--invalid"], 2), (["missing"], 2)):
                with self.subTest(mode=mode, argv=arguments):
                    status, output = self.call(mode, arguments)
                    self.assertEqual(status, expected)
                    self.assertIn(f"Suites for {mode}: {name}\n", output)
        self.assertEqual(self.call("fuzz", ["example"])[0], 2)

    def test_dispatch_preserves_arguments_and_resolves_output_from_root(self):
        with patch.dict(os.environ, {"TARGET": "custom"}):
            status, output = self.call("run", ["example", "--option", "A1"])
        self.assertEqual(status, 7)
        self.assertIn(f"{self.root} example run {self.root}/custom/example", output)
        self.assertIn("['--option', 'A1']", output)

    def test_program_name_includes_the_suite(self):
        with patch.object(sys, "argv", ["/somewhere/run", "example"]):
            self.call("run", ["example"])
            self.assertEqual(sys.argv[0], "run example")


class CleanTests(unittest.TestCase):
    def test_protected_paths_and_symlinks(self):
        with tempfile.TemporaryDirectory() as temporary, \
                tempfile.TemporaryDirectory() as outside:
            root = Path(temporary)
            subprocess.run(["git", "init", "-q", root], check=True)
            source = root / "source"
            source.write_text("tracked")
            subprocess.run(["git", "-C", root, "add", "source"], check=True)
            generated = root / "target"
            generated.mkdir()
            (generated / "file").write_text("generated")
            link = root / "link"
            link.symlink_to(outside, target_is_directory=True)
            with patch.object(clean, "ROOT", root):
                for path in (root, root.parent, root / ".git", source, Path(outside)):
                    with self.subTest(path=path), self.assertRaises(ValueError):
                        clean.clean([generated, path])
                    self.assertTrue(generated.exists())
                clean.clean([generated, link])
            self.assertFalse(generated.exists())
            self.assertFalse(link.is_symlink())
            self.assertTrue(Path(outside).is_dir())
            self.assertTrue(source.is_file())
