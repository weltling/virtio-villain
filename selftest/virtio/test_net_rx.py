# SPDX-License-Identifier: Apache-2.0
"""Receive chain, header and mergeable buffer checks."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


@unittest.skipUnless(shutil.which("cc"), "C compiler required")
class NetRxTests(unittest.TestCase):
    def test_receive_helpers_reject_malformed_completions(self):
        with tempfile.TemporaryDirectory() as build:
            binary = Path(build) / "test"
            subprocess.run(
                ["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-ffunction-sections",
                 "-I", str(ROOT / "include"), '-DRIG_TAG="vv"',
                 "-Wl,--gc-sections,--wrap=usleep", "-o", str(binary),
                 str(ROOT / "selftest/virtio/test_net_rx.c")],
                check=True, capture_output=True, text=True)
            result = subprocess.run([str(binary)], capture_output=True, text=True,
                                    timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
