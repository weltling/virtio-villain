#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""The suite follows the layout shared by all rig suites."""

from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "lib/python"))
from villain import bootstrap  # noqa: E402
bootstrap.load()
from rig import suite  # noqa: E402


class LayoutTests(unittest.TestCase):
    def test_suite_conforms_to_the_shared_layout(self):
        self.assertEqual(suite.conformance(ROOT), [])


if __name__ == "__main__":
    unittest.main()
