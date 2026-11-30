#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Verdict parsing, retry folding, reports, probe caching and selection."""

import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lib/python"))
from rig import cache, cli  # noqa: E402
from rig import results as outcome  # noqa: E402


class RetryReportTests(unittest.TestCase):
    def test_unit_fold_retries_recovered_keeps_real_verdict(self):
        # A test that failed then passed keeps its real PASS verdict, not a
        # synthetic status, and carries the attempts note so it can be
        # listed as retried separately.
        name, status, out = outcome.fold_retries(
            "X0001", ["FAIL", "PASS"], [("FAIL", "fail out")], "ex")
        assert status == "PASS"
        assert out.startswith("[ex] attempts: FAIL, PASS\n")
        assert "fail out" in out
        assert outcome.recovered_on_retry(status, out, "ex") is True

    def test_unit_fold_retries_recovered_to_skip_keeps_skip(self):
        name, status, out = outcome.fold_retries(
            "X0001", ["WEDGED", "SKIP"], [("SKIP", "solo skip log")], "ex")
        assert status == "SKIP"
        assert out == "[ex] attempts: WEDGED, SKIP\nsolo skip log"
        assert outcome.recovered_on_retry(status, out, "ex") is True

    def test_unit_fold_retries_all_fail_is_hard_failure(self):
        # Every attempt failed, only the failure kind varied. This stays a
        # gating failure, most severe kind, and did not recover.
        name, status, out = outcome.fold_retries(
            "X0001", ["WEDGED", "FAIL"],
            [("WEDGED", "wedged out"), ("FAIL", "fail out")], "ex")
        assert status == "FAIL"
        assert out.startswith("[ex] attempts: WEDGED, FAIL\n")
        assert "fail out" in out
        assert outcome.recovered_on_retry(status, out, "ex") is False

    def test_unit_recovered_on_retry(self):
        # Retried and resolved to acceptable -> recovered.
        assert outcome.recovered_on_retry(
            "PASS", "[ex] attempts: FAIL, PASS\n", "ex") is True
        # Retried but still failing -> not recovered, it gates.
        assert outcome.recovered_on_retry(
            "FAIL", "[ex] attempts: FAIL, FAIL\n", "ex") is False
        # Not retried -> not recovered.
        assert outcome.recovered_on_retry("PASS", "boot ok", "ex") is False
        assert outcome.recovered_on_retry("SKIP", "", "ex") is False

    def test_unit_xml_safe_strips_illegal_chars(self):
        # A NUL and other C0 control bytes are illegal in XML 1.0.
        dirty = "ok\x00\x08bad\x1f"
        clean = outcome.xml_safe(dirty)
        assert "\x00" not in clean
        assert "\x08" not in clean
        assert "\x1f" not in clean
        # Tab, newline and carriage return are preserved.
        assert outcome.xml_safe("a\tb\nc\rd") == "a\tb\nc\rd"


class VerdictTests(unittest.TestCase):
    def test_kernel_log_spliced_into_marker_is_removed(self):
        output = "[ex] start\n[PA[    1.234567] usb 1-1: new device\nSS] T0001\n"
        self.assertEqual(outcome.parse_verdict(output, 0, "ex"), "PASS")
        self.assertEqual(outcome.parse_batch(output, ["T0001"]), {"T0001": "PASS"})

    def test_log_patterns_are_caller_supplied(self):
        output = "[ex] start\n[FAIL] T0001\nvmm: [PASS] noise\n"
        self.assertEqual(outcome.parse_verdict(output, 0, "ex"), "FAIL")
        spliced = "[ex] start\n[PA" + "vmm: log\n" + "SS] T0001\n"
        self.assertEqual(outcome.parse_verdict(spliced, 0, "ex"), "WEDGED")
        self.assertEqual(outcome.parse_verdict(spliced, 0, "ex", (r"vmm:[^\n]*\n",)), "PASS")

    def test_missing_verdict_distinguishes_boot_failure_from_wedge(self):
        self.assertEqual(outcome.parse_verdict("[ex] started\n", 0, "ex"), "WEDGED")
        self.assertEqual(outcome.parse_verdict("[ex] started\n", -9, "ex"), "FAIL")
        self.assertEqual(outcome.parse_verdict("no guest\n", 0, "ex"), "FAIL")
        self.assertEqual(outcome.parse_batch("[PASS] A1\n", ["A1", "A10"]),
                         {"A1": "PASS", "A10": "WEDGED"})


class ScannerTests(unittest.TestCase):
    def test_complete_lines_across_reads_and_spliced_logs(self):
        scanner = outcome.VerdictScanner(["A1", "A10"], (r"vmm:[^\n]*(?:\n|$)", outcome.KERNEL_LOG))
        stream = b"[PASS] A1\n[SKIP] A1"
        self.assertFalse(scanner.complete(stream))
        stream += b"0 (no dev"
        self.assertFalse(scanner.complete(stream))
        stream += b"vmm: log\nice)\n"
        self.assertTrue(scanner.complete(stream))
        self.assertEqual(scanner.reported, {b"A1", b"A10"})

    def test_kernel_log_inside_a_marker_is_removed(self):
        scanner = outcome.VerdictScanner(["T0001"])
        self.assertTrue(scanner.complete(b"[PA[    1.234567] usb: new\nSS] T0001\n"))


class ReportTests(unittest.TestCase):
    def test_junit_uses_tool_name_and_triage(self):
        results = [("A1", "PASS", "ok"), ("A2", "FAIL", "boom"), ("A3", "SKIP", "")]
        info = {"A2": ("second", "1.2", "2.1")}
        doc = outcome.results_doc(results, info, tool="suite", tag="ex", backend="qemu",
                                  vmm="/bin/qemu", triage=lambda out: ("low", out))
        self.assertEqual(doc["counts"]["fail"], 1)
        self.assertEqual(doc["tests"][0]["output"], "")
        self.assertEqual(doc["tests"][1]["security"], {"tier": "low", "rationale": "boom"})
        self.assertEqual(json.loads(outcome.format_json(doc)), doc)
        root = ET.fromstring(outcome.format_junit(doc).split("\n", 1)[1])
        self.assertEqual(root.get("name"), "suite")
        cases = root.findall("./testsuite/testcase")
        self.assertEqual({case.get("classname") for case in cases}, {"suite.qemu"})
        failure = cases[1].find("failure")
        self.assertEqual(failure.get("security"), "low")
        self.assertEqual(failure.text, "security: low -- boom\n\nboom")
        self.assertIsNotNone(cases[2].find("skipped"))

    def test_reports_carry_the_rig_revision(self):
        rig = {"commit": "a" * 40, "dirty": True, "path": "/rig"}
        doc = outcome.results_doc([("A1", "PASS", "")], {}, tool="suite", tag="ex",
                                  backend="b",
                                  vmm="v", rig=rig)
        self.assertEqual(json.loads(outcome.format_json(doc))["rig"], rig)
        root = ET.fromstring(outcome.format_junit(doc).split("\n", 1)[1])
        properties = {node.get("name"): node.get("value")
                      for node in root.findall("./testsuite/properties/property")}
        self.assertEqual(properties, {"rig.commit": "a" * 40, "rig.dirty": "true"})
        self.assertEqual(root.find("./testsuite")[0].tag, "properties")
        plain = outcome.results_doc([], {}, tool="suite", tag="ex", backend="b", vmm="v")
        self.assertNotIn("rig", plain)
        self.assertNotIn("<properties", outcome.format_junit(plain))

    def test_results_without_triage_carry_no_security(self):
        doc = outcome.results_doc([("A1", "FAIL", "x")], {}, tool="suite", tag="ex",
                                  backend="b", vmm="v")
        self.assertIsNone(doc["tests"][0]["security"])


class SelectionTests(unittest.TestCase):
    TESTS = ["AB0001", "AB0002", "C0001", "X0001"]

    @staticmethod
    def group(name):
        return {"AB": "alpha", "C": "gamma"}.get(name.rstrip("0123456789"))

    def select(self, includes=(), excludes=(), groups=(), exclude_groups=()):
        return cli.select_tests(self.TESTS, includes, excludes, groups, exclude_groups,
                                group_of=self.group, known_groups={"alpha", "gamma"})

    def test_globs_and_groups_form_the_allow_list(self):
        self.assertEqual(self.select(), self.TESTS)
        self.assertEqual(self.select(["ab*1"]), ["AB0001"])
        self.assertEqual(self.select(["x*"], groups=["G*"]), ["C0001", "X0001"])
        self.assertEqual(self.select(excludes=["*2"], exclude_groups=["gamma"]),
                         ["AB0001", "X0001"])

    def test_unknown_plain_group_exits_and_empty_glob_does_not(self):
        self.assertEqual(self.select(groups=["z*"]), [])
        with self.assertRaises(SystemExit) as raised:
            self.select(exclude_groups=["delta"])
        self.assertIn("--exclude-dir: delta", str(raised.exception))


class SharedCacheTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.directory = os.path.join(temporary.name, "cache")

    def shared(self, probe):
        return cache.shared(self.directory, "key", probe,
                            lambda data: bytes(data).decode().split(),
                            lambda records: " ".join(records).encode())

    def test_second_lookup_reuses_the_stored_result(self):
        self.assertEqual(self.shared(lambda: b"a b"), ["a", "b"])
        self.assertEqual(self.shared(lambda: self.fail("probed twice")), ["a", "b"])
        self.assertEqual(os.stat(self.directory).st_mode & 0o777, 0o700)

    def test_unsafe_directory_is_rejected(self):
        os.makedirs(self.directory, mode=0o755)
        os.chmod(self.directory, 0o755)
        with self.assertRaisesRegex(RuntimeError, "unsafe probe cache"):
            self.shared(lambda: b"a")

    def test_key_changes_with_file_identity_and_context(self):
        path = os.path.join(os.path.dirname(self.directory), "input")
        Path(path).write_text("one")
        first = cache.key([path], ["ctx"])
        self.assertEqual(first, cache.key([path], ["ctx"]))
        self.assertNotEqual(first, cache.key([path], ["other"]))
        Path(path).write_text("longer")
        self.assertNotEqual(first, cache.key([path], ["ctx"]))


if __name__ == "__main__":
    unittest.main()
