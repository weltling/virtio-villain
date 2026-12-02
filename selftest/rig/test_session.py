#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Run ordering, batching, retries and result reporting."""

import io
import os
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "lib/python"))
from rig import results as outcome  # noqa: E402
from rig import session  # noqa: E402


class OrderTests(unittest.TestCase):
    def test_unit_order_modes(self):
        tests = ["B2", "A1", "C3"]
        self.assertEqual(session.order(tests, "default"), tests)
        self.assertEqual(session.order(tests, "alpha"), ["A1", "B2", "C3"])
        self.assertEqual(session.order(tests, "reverse"), ["C3", "B2", "A1"])
        self.assertEqual(sorted(session.order(tests, "random")), sorted(tests))

    def test_unit_fast_spreads_slow_tests(self):
        tests = [f"T{index}" for index in range(9)] + ["S1", "S2"]
        result = session.order(tests, "fast", slow=lambda name: name.startswith("S"))
        self.assertEqual(sorted(result), sorted(tests))
        self.assertNotIn(result[0], ("S1", "S2"))
        self.assertNotEqual(result.index("S2") - result.index("S1"), 1)


class BatchTests(unittest.TestCase):
    def test_unit_batches_put_solo_tests_last(self):
        items = session.batches(["A", "B", "X", "C"], 2, solo=lambda name: name == "X")
        self.assertEqual(items, [["A", "B"], ["C"], ["X"]])

    def test_unit_batch_size_one_runs_each_alone(self):
        self.assertEqual(session.batches(["A", "B"], 1), [["A"], ["B"]])


class RetryTests(unittest.TestCase):
    def test_unit_wedged_culprit_keeps_verdict(self):
        results = [("A", "PASS", ""), ("B", "WEDGED", ""), ("C", "WEDGED", "")]
        reruns = []

        def rerun(name):
            reruns.append(name)
            return [(name, "PASS", "solo")]

        final = session.retry_wedged(results, rerun, "ex")
        self.assertEqual(reruns, ["C"])
        self.assertEqual([status for _, status, _ in final], ["PASS", "WEDGED", "PASS"])

    def test_unit_timed_out_batch_reruns_first_wedged(self):
        marker = outcome.timeout_marker("ex")
        results = [("A", "PASS", f"{marker} 5s"), ("B", "WEDGED", ""), ("C", "WEDGED", "")]
        reruns = []
        session.retry_wedged(results, lambda name: reruns.append(name) or [(name, "PASS", "")],
                             "ex")
        self.assertEqual(reruns, ["B", "C"])

    def test_unit_retry_failures_stops_at_first_pass(self):
        attempts = iter([("A", "FAIL", "again"), ("A", "PASS", "ok"), ("A", "PASS", "unused")])
        final = session.retry_failures(
            [("A", "FAIL", "first"), ("B", "PASS", "")], 3, lambda name: [next(attempts)], "ex")
        self.assertEqual(final[0][1], "PASS")
        self.assertTrue(final[0][2].startswith(outcome.attempts_prefix("ex")))
        self.assertEqual(final[1], ("B", "PASS", ""))
        self.assertEqual(next(attempts)[2], "unused")

    def test_unit_retry_disabled_returns_results(self):
        results = [("A", "FAIL", "")]
        self.assertIs(session.retry_failures(results, 0, None, "ex"), results)


class SessionTests(unittest.TestCase):
    def make(self, **kwargs):
        human = io.StringIO()
        info = {"A": ("first test", "", ""), "B": ("second test", "", "")}
        run = session.Session(info, ["A", "B"], tag="ex", human=human, stream=io.StringIO(),
                              triage=lambda output: ("low", "checked"), **kwargs)
        return run, human

    def test_unit_report_and_summary(self):
        run, human = self.make()
        run.run([["A"], ["B"]], lambda item: [(item[0], "PASS" if item[0] == "A" else "FAIL",
                                               "line\n")],
                lambda results: results, jobs=1, total=2)
        self.assertEqual(run.summary(), 1)
        text = human.getvalue()
        self.assertIn("security: low -- checked", text)
        self.assertIn("second test", text)
        self.assertEqual(run.names("FAIL"), ["B"])

    def test_unit_parallel_run_reports_every_result(self):
        run, _ = self.make()
        run.run([["A"], ["B"]], lambda item: [(item[0], "PASS", "")],
                lambda results: results, jobs=2, total=2)
        self.assertEqual(sorted(name for name, _, _ in run.results), ["A", "B"])
        self.assertEqual(run.summary(), 0)

    def test_unit_report_writes_log(self):
        with tempfile.TemporaryDirectory() as log_dir:
            run, human = self.make(log_dir=log_dir)
            run.report("B", "FAIL", "trace\n")
            with open(os.path.join(log_dir, "B.log")) as stream:
                self.assertEqual(stream.read(), "trace\n")
            self.assertIn("log: ", human.getvalue())

    def test_unit_recovered_test_is_listed_as_retried(self):
        run, human = self.make()
        name, status, output = outcome.fold_retries(
            "A", ["FAIL", "PASS"], [("FAIL", "x"), ("PASS", "y")], "ex")
        run.report(name, status, output)
        self.assertEqual(run.retried, ["A"])
        self.assertEqual(run.summary(), 0)
        self.assertIn("RETRIED", human.getvalue())


if __name__ == "__main__":
    unittest.main()
