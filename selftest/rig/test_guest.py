#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Optional guest library sources compiled into suite appliances."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
FLAGS = ["-O2", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "include"),
         '-DRIG_TAG="ex"']


@unittest.skipUnless(shutil.which("cc"), "C compiler required")
class GuestLibraryTests(unittest.TestCase):
    def build_and_run(self, *sources, flags=()):
        with tempfile.TemporaryDirectory() as work:
            binary = Path(work) / "test"
            subprocess.run(["cc", *FLAGS, *flags, "-o", str(binary), *map(str, sources)],
                           check=True, capture_output=True, text=True)
            return subprocess.run([str(binary)], capture_output=True, text=True, timeout=30)

    def test_mmio_accessors_and_page_allocation(self):
        result = self.build_and_run(ROOT / "selftest/rig/test_mmio.c")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertNotIn("[FAIL]", result.stdout)

    def test_irq_observer_host_checks(self):
        result = self.build_and_run(ROOT / "selftest/rig/test_irq.c", ROOT / "lib/rig/irq.c")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("IRQ observer host checks passed", result.stdout)

    def test_guest_catalog_io_pci_and_performance_helpers(self):
        result = self.build_and_run(*(ROOT / source for source in (
            "selftest/rig/test_guest_core.c", "lib/rig/io.c", "lib/rig/perf.c",
            "lib/rig/pci.c", "lib/rig/clock.c")))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_guest_pid1_mounts_and_shutdown(self):
        result = self.build_and_run(
            ROOT / "selftest/rig/test_guest_runtime.c", ROOT / "lib/rig/guest.c",
            flags=("-Wl,--wrap=getpid,--wrap=mount,--wrap=reboot",))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_sources_use_the_suite_tag_and_require_it(self):
        with tempfile.TemporaryDirectory() as work:
            for source in ("lib/rig/pci.c", "lib/rig/irq.c"):
                subprocess.run(["cc", *FLAGS, "-c", "-o", str(Path(work) / "out.o"),
                                str(ROOT / source)], check=True, capture_output=True)
                if source == "lib/rig/irq.c":
                    data = (Path(work) / "out.o").read_bytes()
                    self.assertIn(b"ex-irq-open %s", data)
                    self.assertIn(b"ex-irq-close %s", data)
                missing = subprocess.run(
                    ["cc", *FLAGS[:-1], "-c", "-o", str(Path(work) / "out.o"),
                     str(ROOT / source)], capture_output=True, text=True)
                self.assertNotEqual(missing.returncode, 0)
                self.assertIn("Define RIG_TAG", missing.stderr)


if __name__ == "__main__":
    unittest.main()
