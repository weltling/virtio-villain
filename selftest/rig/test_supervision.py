#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Supervised guest streams, batch deadlines and host action failures."""

from pathlib import Path
import sys
from types import SimpleNamespace
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "lib/python"))
from rig import results, supervision  # noqa: E402


class SupervisionTests(unittest.TestCase):
    def execute(self, script, names, **options):
        return supervision.execute(
            [sys.executable, "-c", script], options.pop("timeout", 5),
            tag="ex", test_id=names[0], backend=SimpleNamespace(name="fixture"),
            scanner=results.VerdictScanner(names),
            parse_result=lambda text, code: results.parse_verdict(text, code, "ex"),
            **options)

    def test_batch_waits_for_complete_lines_and_ignores_stderr_verdicts(self):
        status, text, output = self.execute(
            "import os,time\n"
            "os.write(1,b'[PASS] EX001\\n[PASS] EX002')\n"
            "os.write(2,b'[FAIL] EX002\\n')\n"
            "time.sleep(0.05)\n"
            "os.write(1,b' (detail)\\n')\n"
            "time.sleep(10)\n", ["EX001", "EX002"])
        self.assertEqual(status, "PASS")
        self.assertTrue(text.endswith("[PASS] EX002 (detail)\n"), text)
        self.assertNotIn("[FAIL]", text)
        self.assertIn("[FAIL] EX002", output)

    def test_timeout_keeps_completed_verdicts(self):
        status, text, _ = self.execute(
            "import os,time\nos.write(1,b'[PASS] EX001\\n')\ntime.sleep(10)\n",
            ["EX001", "EX002"], timeout=0.2)
        self.assertEqual(status, "FAIL")
        self.assertEqual(results.parse_batch(text, ["EX001", "EX002"]),
                         {"EX001": "PASS", "EX002": "WEDGED"})

    def test_host_action_failure_overrides_pass_and_cleans_workspace(self):
        directories = []

        def action(ctx):
            directories.append(Path(ctx.tmpdir))
            raise RuntimeError("action failed")

        status, _, output = self.execute(
            "print('[PASS] EX001',flush=True)", ["EX001"],
            actor_module=SimpleNamespace(run=action))
        self.assertEqual(status, "FAIL")
        self.assertIn("action failed", output)
        self.assertEqual(len(directories), 1)
        self.assertFalse(directories[0].exists())


if __name__ == "__main__":
    unittest.main()
