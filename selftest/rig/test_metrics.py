# SPDX-License-Identifier: Apache-2.0
"""Reusable performance aggregation and comparison."""

import unittest

from rig import metrics


class MetricsTests(unittest.TestCase):
    def test_pooled_rate_is_weighted_by_duration_not_round_count(self):
        result = metrics.summarize_rates([10, 20, 30], [10, 20, 90],
                                         [1_000_000_000, 1_000_000_000, 3_000_000_000])
        self.assertEqual(result["operations_per_second"], 24)
        self.assertEqual(result["operations_per_second_median"], 20)
        self.assertEqual(result["operations_per_second_mad"], 10)
        self.assertEqual(result["operations_per_second_mad_percent"], 50)

    def test_selected_and_ignored_fields_do_not_hide_other_differences(self):
        left = {"execution": {"id": 1}, "vmm": {"backend": "a", "path": "/one"},
                "queue": {"size": 1}}
        right = {"execution": {"id": 2}, "vmm": {"backend": "b", "path": "/two"},
                 "queue": {"size": 2}}
        self.assertEqual(metrics.field_mismatches(
            left, right, ignored={"execution"}, selected={"vmm": {"backend"}}),
            ["queue.size", "vmm.backend"])

    def test_rate_comparison_checks_ranges_and_nonfinite_values(self):
        result = metrics.compare_rates(10, 12, [9, 11], [11, 13])
        self.assertAlmostEqual(result["change_percent"], 20)
        self.assertTrue(result["round_ranges_overlap"])
        for rate, limits in ((float("nan"), [9, 11]), (0, [0, 0]), (10, [11, 12])):
            with self.subTest(rate=rate, limits=limits), self.assertRaises(RuntimeError):
                metrics.compare_rates(rate, 12, limits, [11, 13])
