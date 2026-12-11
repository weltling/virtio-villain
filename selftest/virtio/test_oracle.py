# SPDX-License-Identifier: Apache-2.0
"""Host tests for the x86-64 Linux userspace Virtio oracle runner."""

import os
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
IS_X86_64_LINUX = platform.system() == "Linux" and platform.machine() == "x86_64"


@unittest.skipUnless(
    IS_X86_64_LINUX and shutil.which("cc") and shutil.which("make"),
    "x86-64 Linux with cc and make required",
)
class OracleRunnerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.work.cleanup)
        cls.work_path = Path(cls.work.name)
        cls.target = cls.work_path / "target"

        env = dict(os.environ)
        for name in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL"):
            env.pop(name, None)
        cls.make_env = env

        subprocess.run(
            [
                "make",
                f"-j{os.cpu_count() or 1}",
                "--no-print-directory",
                "-C",
                str(ROOT),
                "virtio-oracle",
                f"TARGET={cls.target}",
                "VIRTIO_ORACLE_CATEGORIES=mmio pci vring",
            ],
            check=True,
            capture_output=True,
            text=True,
            env=cls.make_env,
            timeout=120,
        )
        cls.runner = cls.target / "virtio/oracle"
        cls.mock_oracle = ROOT / "selftest/virtio/mock_oracle.py"

    def run_runner(self, *args, oracle_bin=None, extra_env=None):
        with tempfile.TemporaryDirectory(dir=self.work_path) as tmpdir:
            env = dict(os.environ)
            env["TMPDIR"] = tmpdir
            if oracle_bin is not None:
                env["LEAN_VIRTIO_ORACLE"] = str(oracle_bin)
            if extra_env:
                env.update(extra_env)
            result = subprocess.run(
                [str(self.runner), *args],
                env=env,
                capture_output=True,
                text=True,
                timeout=10,
            )
            leftovers = list(Path(tmpdir).iterdir())
            return result, leftovers

    def test_x86_mmio_decode_unit_suite(self):
        binary = self.work_path / "test_x86_mmio_decode"
        compile_res = subprocess.run(
            [
                "cc",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-I",
                str(ROOT / "bin/virtio/oracle"),
                "-I",
                str(ROOT / "include"),
                '-DRIG_TAG="vv"',
                "-o",
                str(binary),
                str(ROOT / "selftest/virtio/test_x86_mmio_decode.c"),
                str(ROOT / "bin/virtio/oracle/x86_mmio_decode.c"),
            ],
            capture_output=True,
            text=True,
            timeout=30,
        )
        self.assertEqual(
            compile_res.returncode, 0, compile_res.stdout + compile_res.stderr
        )
        result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("x86_mmio_decode selftest passed", result.stdout)

    def test_non_x86_64_guard_rejects_unsupported_architecture(self):
        result = subprocess.run(
            [
                "cc",
                "-E",
                "-U__x86_64__",
                "-I",
                str(ROOT / "bin/virtio/oracle"),
                str(ROOT / "bin/virtio/oracle/x86_mmio_decode.h"),
            ],
            capture_output=True,
            text=True,
            timeout=10,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("requires x86-64 Linux", result.stderr)

    def test_help_and_list_and_cli_errors(self):
        help_res = subprocess.run(
            [str(self.runner), "--help"], capture_output=True, text=True, timeout=10
        )
        self.assertEqual(help_res.returncode, 0, help_res.stderr)
        self.assertIn("--oracle PATH", help_res.stdout)
        self.assertIn("--list-tsv", help_res.stdout)

        for flag in ("--list", "--list-tsv"):
            list_res = subprocess.run(
                [str(self.runner), flag], capture_output=True, text=True, timeout=10
            )
            self.assertEqual(list_res.returncode, 0, list_res.stderr)
            names = [line.split("\t")[0] for line in list_res.stdout.splitlines() if line]
            self.assertIn("M0034", names)
            self.assertIn("PCI0103", names)
            self.assertIn("T0006", names)

        unknown = subprocess.run(
            [str(self.runner), "NO_SUCH_TEST"], capture_output=True, text=True, timeout=10
        )
        self.assertEqual(unknown.returncode, 2)
        self.assertIn("Unknown test", unknown.stderr)

        extra = subprocess.run(
            [str(self.runner), "M0034", "M0035"], capture_output=True, text=True, timeout=10
        )
        self.assertEqual(extra.returncode, 2)
        self.assertIn("unexpected extra argument", extra.stderr)

    def test_mmio_pci_and_vring_tests_run_against_mock_oracle(self):
        for test_id in ("M0034", "M0035", "PCI0026", "PCI0103", "PCI0104", "T0006"):
            with self.subTest(test_id=test_id):
                result, leftovers = self.run_runner(
                    "--oracle", str(self.mock_oracle), test_id
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn(f"[PASS] {test_id}", result.stdout)
                self.assertEqual(leftovers, [])

    def test_oracle_failures_abort_cleanly_and_clean_sysfs(self):
        missing = self.work_path / "does_not_exist"
        res_missing, leftovers = self.run_runner("--oracle", str(missing), "M0034")
        self.assertNotEqual(res_missing.returncode, 0)
        self.assertIn("not executable", res_missing.stderr)
        self.assertEqual(leftovers, [])

        res_init, leftovers = self.run_runner(
            "--oracle",
            str(self.mock_oracle),
            "M0034",
            extra_env={"MOCK_ORACLE_MODE": "fail_init"},
        )
        self.assertNotEqual(res_init.returncode, 0)
        self.assertIn("DEV_INIT failed", res_init.stderr)
        self.assertEqual(leftovers, [])

        res_crash, leftovers = self.run_runner(
            "--oracle",
            str(self.mock_oracle),
            "M0034",
            extra_env={"MOCK_ORACLE_MODE": "crash_read"},
        )
        self.assertNotEqual(res_crash.returncode, 0)
        self.assertNotIn("[PASS]", res_crash.stdout)
        self.assertIn("oracle process exited", res_crash.stderr)
        self.assertEqual(leftovers, [])

    def test_clean_target_removes_oracle_outputs(self):
        # rig.clean rejects paths outside ROOT, so test clean-virtio-oracle under ROOT/target.
        clean_target = ROOT / "target/selftest-oracle-clean"
        self.addCleanup(shutil.rmtree, clean_target, ignore_errors=True)
        subprocess.run(
            [
                "make",
                f"-j{os.cpu_count() or 1}",
                "--no-print-directory",
                "-C",
                str(ROOT),
                "virtio-oracle",
                f"TARGET={clean_target}",
                "VIRTIO_ORACLE_CATEGORIES=mmio",
            ],
            check=True,
            capture_output=True,
            text=True,
            env=self.make_env,
            timeout=60,
        )
        self.assertTrue((clean_target / "virtio/oracle").is_file())
        self.assertTrue((clean_target / "virtio/obj/oracle").is_dir())
        subprocess.run(
            [
                "make",
                "--no-print-directory",
                "-C",
                str(ROOT),
                "clean-virtio-oracle",
                f"TARGET={clean_target}",
            ],
            check=True,
            capture_output=True,
            text=True,
            env=self.make_env,
            timeout=30,
        )
        self.assertFalse((clean_target / "virtio/oracle").exists())
        self.assertFalse((clean_target / "virtio/obj/oracle").exists())
        help_out = subprocess.check_output(
            ["make", "--no-print-directory", "-C", str(ROOT), "help"],
            text=True,
            env=self.make_env,
            timeout=10,
        )
        self.assertIn("virtio-oracle:", help_out)
        self.assertIn("clean-virtio-oracle:", help_out)
        self.assertIn("VIRTIO_ORACLE_CATEGORIES", help_out)


if __name__ == "__main__":
    unittest.main()
