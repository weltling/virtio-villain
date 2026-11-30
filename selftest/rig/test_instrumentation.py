#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Host instrumentation mechanisms independent of appliance suites."""

import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, Mock, patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "lib/python"))
from rig import coverage, elf, metadata, metrics, sockets  # noqa: E402

COUNTERS = (
    "Counters:\n"
    "  compute::work:\n"
    "    Hash: 0x1234\n"
    "    Function count: 2\n"
    "    Block counts: [0, 3, 0]\n"
    "  runtime::idle:\n"
    "    Hash: 0x5678\n"
    "    Function count: 1\n"
    "    Block counts: []\n"
)


class DirectoryTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(dir=".")
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)


class CoverageTests(DirectoryTest):
    def test_tool_lookup_precedence_and_rust_fallback(self):
        with patch.dict(os.environ, {"LLVM_PROFDATA": "/override"}), \
             patch.object(coverage.os, "access", return_value=True), \
             patch.object(coverage.shutil, "which", return_value="/path/tool") as which:
            self.assertEqual(coverage.find_llvm_tool("llvm-profdata"), "/override")
            which.assert_not_called()
        with patch.dict(os.environ, {"LLVM_PROFDATA": ""}), \
             patch.object(coverage.shutil, "which", return_value="/path/tool"):
            self.assertEqual(coverage.find_llvm_tool("llvm-profdata"), "/path/tool")
        with patch.dict(os.environ, {"LLVM_PROFDATA": ""}), \
             patch.object(coverage.shutil, "which", return_value=None), \
             patch.object(coverage.os, "access", return_value=True):
            self.assertEqual(coverage.find_llvm_tool(
                "llvm-profdata", rustlib=lambda: "/rust/bin"), "/rust/bin/llvm-profdata")

    def test_matching_tools_try_other_toolchains_and_clean_profiles(self):
        raw = self.directory / "probe.profraw"
        raw.write_bytes(b"profile")
        outputs = []

        def merge(command, **kwargs):
            outputs.append(Path(command[-1]))
            self.assertTrue(outputs[-1].exists())
            return subprocess.CompletedProcess(command, len(outputs) == 1)

        with patch.dict(os.environ, {"LLVM_PROFDATA": "", "LLVM_COV": ""}), \
             patch.object(coverage.shutil, "which", side_effect=["/path/pd", "/path/cov"]), \
             patch.object(coverage.os, "access", return_value=True), \
             patch.object(coverage.subprocess, "run", side_effect=merge):
            pair = coverage.select_coverage_tools(
                "instrumented", toolchain_bins=lambda: ["/matching"],
                probe=lambda binary: str(raw))
        self.assertEqual(pair, ("/matching/llvm-profdata", "/matching/llvm-cov"))
        self.assertFalse(raw.exists())
        self.assertTrue(all(not output.exists() for output in outputs))

    def test_tool_probe_failure_is_reported_and_cleans_profiles(self):
        raw = self.directory / "probe.profraw"
        raw.write_bytes(b"profile")
        with patch.dict(os.environ, {"LLVM_PROFDATA": "", "LLVM_COV": ""}), \
             patch.object(coverage.shutil, "which", side_effect=["/path/pd", "/path/cov"]), \
             patch.object(coverage.subprocess, "run", side_effect=OSError("cannot execute")), \
             self.assertRaisesRegex(coverage.CoverageError, "cannot execute"):
            coverage.select_coverage_tools(
                "binary", toolchain_bins=lambda: [], probe=lambda binary: str(raw))
        self.assertFalse(raw.exists())

    def test_probe_cleanup_on_failure_and_returned_path_ownership(self):
        before = set(Path(".").glob("rig_probe_*.profraw"))
        with patch.object(coverage.subprocess, "run",
                          side_effect=subprocess.TimeoutExpired("binary", 30)):
            self.assertIsNone(coverage.profraw_probe("binary"))
        self.assertEqual(set(Path(".").glob("rig_probe_*.profraw")), before)

        def emit(command, **kwargs):
            Path(kwargs["env"]["LLVM_PROFILE_FILE"]).write_bytes(b"raw")

        with patch.object(coverage.subprocess, "run", side_effect=emit):
            raw = Path(coverage.profraw_probe("binary"))
        try:
            self.assertEqual(raw.read_bytes(), b"raw")
        finally:
            raw.unlink()

    def test_instrumentation_probe_reaps_killed_process(self):
        proc = Mock(stdout=io.StringIO("000 T __llvm_profile_write_file\n"))
        proc.wait.side_effect = [subprocess.TimeoutExpired("nm", 5), 0]
        with patch.object(coverage.shutil, "which", return_value="/bin/nm"), \
             patch.object(coverage.subprocess, "Popen", return_value=proc):
            self.assertTrue(coverage.has_coverage_instrumentation("binary"))
        self.assertTrue(proc.stdout.closed)
        proc.kill.assert_called_once()
        self.assertEqual(proc.wait.call_count, 2)

    def test_scoped_parser_and_offloaded_reducer_agree(self):
        self.assertEqual(coverage.parse_profdata_counts(COUNTERS, "compute"), {
            "compute::work\t0x1234\t-1", "compute::work\t0x1234\t1"})
        command = [sys.executable, "-c", f"print({COUNTERS!r})"]
        for scope in (None, "compute", "absent"):
            with self.subTest(scope=scope):
                self.assertEqual(coverage.show_counts_offloaded(command, scope),
                                 coverage.parse_profdata_counts(COUNTERS, scope))
        environment = os.environ.copy()
        environment.pop("PYTHONPATH", None)
        child = subprocess.run(
            [sys.executable, "-c", coverage.REDUCE_COUNTS_SOURCE, "compute"],
            cwd=self.directory, env=environment, input=COUNTERS,
            capture_output=True, text=True, check=True)
        self.assertEqual(set(child.stdout.splitlines()),
                         coverage.parse_profdata_counts(COUNTERS, "compute"))

    def test_invalid_counters_raise_instead_of_reporting_coverage(self):
        self.assertEqual(coverage.parse_profdata_counts("unrelated\n"), set())
        for field in ("Function count: bad", "Block counts: [bad]", "Block counts: 1"):
            with self.subTest(field=field), \
                 self.assertRaises(coverage.CoverageError):
                coverage.parse_profdata_counts(f"  work:\n    {field}\n")

    def test_pipeline_launch_failure_reaps_show(self):
        show = Mock(stdout=io.BytesIO(), poll=Mock(return_value=None))
        with patch.object(coverage.subprocess, "Popen",
                          side_effect=[show, OSError("no interpreter")]):
            self.assertIsNone(coverage.show_counts_offloaded(["show"]))
        self.assertTrue(show.stdout.closed)
        show.terminate.assert_called_once()
        show.wait.assert_called_once()
        self.assertIsNone(coverage.show_counts_offloaded(
            [sys.executable, "-c", "raise SystemExit(4)"]))

    def test_profile_collection_skips_single_merge_and_merges_multiple(self):
        raw = self.directory / "one.profraw"
        raw.write_bytes(b"one")
        output = str(self.directory / "merged.profdata")
        offload = Mock(return_value={"edge"})
        with patch.object(coverage.subprocess, "run") as run:
            self.assertEqual(coverage.collect_coverage(
                "binary", output, self.directory, "compute",
                profdata_tool="profdata", offload=offload), {"edge"})
            run.assert_not_called()
        self.assertEqual(offload.call_args.args,
                         (["profdata", "show", "--all-functions", "--counts", str(raw)],
                          "compute"))
        (self.directory / "two.profraw").write_bytes(b"two")
        with patch.object(coverage.subprocess, "run",
                          return_value=subprocess.CompletedProcess([], 0)) as run:
            coverage.collect_coverage("binary", output, self.directory,
                                      profdata_tool="profdata", offload=offload)
        self.assertEqual(run.call_args.args[0][:3], ["profdata", "merge", "-sparse"])
        self.assertEqual(set(run.call_args.args[0][3:-2]),
                         {str(raw), str(self.directory / "two.profraw")})
        self.assertEqual(offload.call_args.args[0][-1], output)

    def test_collection_fallback_and_errors(self):
        output = str(self.directory / "merged.profdata")
        self.assertEqual(coverage.collect_coverage(
            "binary", output, self.directory, find_tool=lambda name: None), set())
        (self.directory / "one.profraw").write_bytes(b"one")
        with self.assertRaisesRegex(coverage.CoverageError, "required"):
            coverage.collect_coverage("binary", output, self.directory,
                                      find_tool=lambda name: None)
        with patch.object(coverage.subprocess, "run",
                          return_value=subprocess.CompletedProcess([], 0, COUNTERS)):
            self.assertEqual(coverage.collect_coverage(
                "binary", output, self.directory, profdata_tool="pd",
                offload=lambda command, scope: None),
                coverage.parse_profdata_counts(COUNTERS))
        for multiple in (False, True):
            if multiple:
                (self.directory / "two.profraw").write_bytes(b"two")
            with self.subTest(multiple=multiple), \
                 patch.object(coverage.subprocess, "run",
                              return_value=subprocess.CompletedProcess([], 1, "", "bad profile")), \
                 self.assertRaisesRegex(coverage.CoverageError, "bad profile"):
                coverage.collect_coverage(
                    "binary", output, self.directory, profdata_tool="pd",
                    offload=lambda command, scope: None)

    def test_corpus_selection_retains_union_and_rejects_empty_measurements(self):
        entries = [("small", {1}), ("large", {1, 2}), ("other", {3}), ("same", {1, 2})]
        self.assertEqual(coverage.select_minimal_corpus(entries),
                         (["large", "other"], {1, 2, 3}))
        with self.assertRaises(coverage.EmptyCoverageError):
            coverage.select_minimal_corpus([("one", set()), ("two", set())])


class ElfTests(DirectoryTest):
    def test_exact_section_lookup_and_tool_failure(self):
        output = (
            "  [ 1] .input.extra PROGBITS 0000000000000000 000080 000010 00 WA 0 0 1\n"
            "  [12] .input PROGBITS 0000000000000000 000120 000010 00 WA 0 0 1\n"
        )
        with patch.object(elf.subprocess, "run",
                          return_value=subprocess.CompletedProcess([], 0, output)):
            self.assertEqual(elf.section_offset("binary", ".input"), 0x120)
            self.assertIsNone(elf.section_offset("binary", ".absent"))
        with patch.object(elf.subprocess, "run",
                          return_value=subprocess.CompletedProcess([], 1, "", "not ELF")), \
             self.assertRaisesRegex(RuntimeError, "not ELF"):
            elf.section_offset("binary", ".input")

    def test_patching_preserves_size_and_surrounding_data(self):
        path = self.directory / "binary"
        path.write_bytes(b"prefixINPUTsuffix")
        elf.patch_bytes(path, b"PATCH", 6)
        self.assertEqual(path.read_bytes(), b"prefixPATCHsuffix")
        for offset in (-1, 16):
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                elf.patch_bytes(path, b"invalid", offset)
            self.assertEqual(path.read_bytes(), b"prefixPATCHsuffix")


def stat_record(name="worker (io)", user=7, kernel=3, start=99):
    fields = ["S", "1"] + ["0"] * 9 + [str(user), str(kernel)] + ["0"] * 6 + [str(start)]
    return f"123 ({name}) {' '.join(fields)}"


class MetricsTests(unittest.TestCase):
    def test_proc_records_with_parentheses_and_missing_status_fields(self):
        self.assertEqual(metrics.parse_proc_stat(stat_record()), {
            "name": "worker (io)", "ppid": 1, "user_ticks": 7,
            "kernel_ticks": 3, "start_ticks": 99})
        self.assertEqual(metrics.parse_proc_status("Name: worker\nvoluntary_ctxt_switches: 5"), {
            "voluntary_context_switches": 5, "involuntary_context_switches": 0})
        for text in ("invalid", "123 (short) S 1", stat_record(user="bad")):
            with self.subTest(text=text), self.assertRaises(ValueError):
                metrics.parse_proc_stat(text)

    def test_rank_boundaries_and_input_validation(self):
        values = [5, 1, 4, 3, 2]
        self.assertEqual(metrics.nearest_rank(values, 0.1), 1)
        self.assertEqual(metrics.nearest_rank(values, 50), 3)
        self.assertEqual(metrics.nearest_rank(values, 100), 5)
        self.assertEqual(values, [5, 1, 4, 3, 2])
        for values, percentile in (([], 50), ([1], 0), ([1], 101)):
            with self.subTest(values=values, percentile=percentile), self.assertRaises(ValueError):
                metrics.nearest_rank(values, percentile)

    def test_accounting_keeps_tid_reuse_separate_and_converts_ticks(self):
        accounting = metrics.ThreadAccounting(sys.executable)
        accounting.clock_ticks = 100
        task = SimpleNamespace(path="/proc/8/task/9", name="9")
        tasks = MagicMock()
        tasks.__iter__.return_value = [task]
        with patch.object(accounting, "_descendants", return_value={8}), \
             patch.object(accounting, "_matches_executable", return_value=True), \
             patch.object(metrics.os, "scandir", return_value=tasks), \
             patch.object(accounting, "_read", side_effect=[
                 stat_record(start=99), "voluntary_ctxt_switches: 5",
                 stat_record(start=100), "nonvoluntary_ctxt_switches: 2"]):
            accounting._sample()
            accounting._sample()
        result = accounting.stop()
        self.assertEqual(len(result), 2)
        self.assertEqual(result[0]["user_cpu_ns"], 70_000_000)
        self.assertEqual(result[0]["kernel_cpu_ns"], 30_000_000)
        self.assertEqual(result[0]["voluntary_context_switches"], 5)
        self.assertEqual(result[1]["involuntary_context_switches"], 2)

    def test_sampler_failure_is_reported_by_stop(self):
        accounting = metrics.ThreadAccounting(sys.executable)
        with patch.object(accounting, "_sample", side_effect=RuntimeError("sample failed")):
            accounting._run()
        with self.assertRaisesRegex(RuntimeError, "sample failed"):
            accounting.stop()


class MetadataTests(DirectoryTest):
    def test_version_selection_and_unavailable_metadata(self):
        for result, expected in (
                (subprocess.CompletedProcess([], 0, "version\nextra", ""), "version"),
                (subprocess.CompletedProcess([], 0, "", "stderr version\nextra"), "stderr version"),
                (subprocess.CompletedProcess([], 1, "", "error"), None)):
            with self.subTest(result=result), \
                 patch.object(metadata.subprocess, "run", return_value=result):
                self.assertEqual(metadata.get_version("binary"), expected)
        with patch.object(metadata.subprocess, "run", side_effect=OSError("missing")):
            self.assertIsNone(metadata.get_version("binary"))
        with patch.object(metadata.shutil, "which", return_value=None):
            self.assertIsNone(metadata.get_binary_sha256(self.directory / "missing"))
            path = self.directory / "binary"
            path.write_bytes(b"abc")
            self.assertEqual(metadata.get_binary_sha256(str(path)),
                             "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")

    def test_host_metadata_uses_supplied_processor_lookup(self):
        with patch.object(metadata.platform, "machine", return_value="arch"), \
             patch.object(metadata.platform, "system", return_value="system"), \
             patch.object(metadata.platform, "release", return_value="release"):
            self.assertEqual(metadata.host_metadata(processor=lambda: "processor"), {
                "machine": "arch", "system": "system", "kernel": "release",
                "processor": "processor"})


class SocketTests(unittest.TestCase):
    def test_stream_lifecycle_closes_accepted_connections(self):
        listener_socket = Mock()
        worker = Mock()
        connection = Mock()
        listener = sockets.StreamListener(
            sockets.socket.AF_UNIX, "endpoint",
            socket_factory=Mock(return_value=listener_socket),
            thread_factory=Mock(return_value=worker))
        listener.start()
        listener.connections.append(connection)
        listener.stop()
        listener_socket.bind.assert_called_once_with("endpoint")
        listener_socket.close.assert_called_once()
        worker.join.assert_called_once_with(timeout=1)
        connection.close.assert_called_once()

    def test_worker_failures_surface_after_resources_are_closed(self):
        sender = sockets.DatagramSender(1, 2, b"caller payload")
        sender.socket = Mock()
        sender.socket.sendto.side_effect = OSError("send failed")
        sender.running = True
        sender._send()
        with self.assertRaisesRegex(RuntimeError, "send failed"):
            sender.stop()
        sender.socket.close.assert_called_once()
        listener = sockets.StreamListener(sockets.socket.AF_UNIX, "endpoint")
        listener.listener = Mock()
        listener.listener.accept.side_effect = OSError("accept failed")
        listener.running = True
        listener._accept()
        with self.assertRaisesRegex(RuntimeError, "accept failed"):
            listener.stop()
        listener.listener.close.assert_called_once()

    def test_failed_udp_setup_and_port_lookup_close_sockets(self):
        for operation in ("sender", "port"):
            udp = Mock()
            udp.bind.side_effect = OSError("bind failed")
            with self.subTest(operation=operation):
                if operation == "sender":
                    sender = sockets.DatagramSender(
                        1, 2, b"payload", socket_factory=Mock(return_value=udp))
                    with self.assertRaisesRegex(RuntimeError, "bind failed"):
                        sender.start()
                else:
                    with patch.object(sockets.socket, "socket", return_value=udp), \
                         self.assertRaisesRegex(OSError, "bind failed"):
                        sockets.unused_udp_port()
                udp.close.assert_called_once()


class ImportTests(unittest.TestCase):
    def test_imports_do_not_load_suites_or_start_host_actions(self):
        script = """
import socket
import ssl
import subprocess
import sys
import threading

def forbidden(*args, **kwargs):
    raise AssertionError("host action on import")

subprocess.run = forbidden
subprocess.Popen = forbidden
socket.socket = forbidden
threading.Thread = forbidden
from rig import coverage, elf, metadata, metrics, sockets
assert not any(name.split(".")[0] in {"virtio", "mshv"} for name in sys.modules)
"""
        subprocess.run([sys.executable, "-c", script], check=True)


if __name__ == "__main__":
    unittest.main()
