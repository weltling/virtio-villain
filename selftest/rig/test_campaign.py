# SPDX-License-Identifier: Apache-2.0
"""Campaign coverage accounting and persistent crash evidence."""

from pathlib import Path
import tempfile
import unittest

from rig import campaign


class CampaignTests(unittest.TestCase):
    def test_only_new_edges_extend_the_corpus_and_all_results_are_accounted(self):
        corpus = [b"seed"]
        session = campaign.Campaign(corpus, ["execute"])
        self.assertTrue(session.record(
            b"new", crashed=True, edges={1, 2}, timings={"execute": 2}))
        self.assertFalse(session.record(
            b"repeat", crashed=False, edges={2}, timings={"execute": 3}))
        self.assertEqual(corpus, [b"seed", b"new"])
        self.assertEqual(session.phase_times, {"execute": 5})
        self.assertEqual(session.stats, {
            "iterations": 2, "crashes": 1, "new_edges": 2, "corpus_size": 2})
        without_coverage = campaign.Campaign(corpus, [], coverage=False)
        self.assertFalse(without_coverage.record(
            b"ignored", crashed=False, edges={3}, timings={}))
        self.assertEqual(corpus, [b"seed", b"new"])

    def test_duplicate_crash_keeps_the_first_input_and_evidence(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "crash.bin"
            self.assertTrue(campaign.save_case(path, b"first", evidence="signal", unique=True))
            self.assertFalse(campaign.save_case(path, b"second", evidence="timeout", unique=True))
            self.assertEqual(path.read_bytes(), b"first")
            self.assertEqual(Path(str(path) + ".log").read_text(), "signal")
