# SPDX-License-Identifier: Apache-2.0
"""Host process accounting and numeric measurement helpers."""

import math
import os
import shutil
import statistics
import threading


def nearest_rank(values, percentile):
    if not values:
        raise ValueError("Percentile input must not be empty")
    if percentile <= 0 or percentile > 100:
        raise ValueError("Percentile must be greater than zero and at most 100")
    ordered = sorted(values)
    rank = math.ceil(percentile / 100 * len(ordered))
    return ordered[rank - 1]


def summarize_rates(rates, counts, durations_ns):
    """Pool operation counts and durations while retaining round dispersion."""
    median = statistics.median(rates)
    mad = statistics.median(abs(rate - median) for rate in rates)
    count = sum(counts)
    duration = sum(durations_ns)
    return {
        "total_requests": count,
        "total_duration_ns": duration,
        "operations_per_second": count * 1_000_000_000 / duration,
        "operations_per_second_median": median,
        "operations_per_second_mad": mad,
        "operations_per_second_mad_percent": mad / median * 100,
        "operations_per_second_min": min(rates),
        "operations_per_second_max": max(rates),
        "mean_service_time_ns": duration / count,
    }


def field_mismatches(left, right, *, ignored=(), selected=None):
    """Compare nested records with ignored paths and optional field subsets."""
    mismatches = []
    selected = selected or {}

    def compare(path, first, second):
        if path in ignored:
            return
        if isinstance(first, dict) and isinstance(second, dict):
            names = selected.get(path, first.keys() | second.keys())
            for name in sorted(names):
                compare(f"{path}.{name}" if path else name,
                        first.get(name), second.get(name))
        elif first != second:
            mismatches.append(path)

    compare("", left, right)
    return mismatches


def compare_rates(baseline, candidate, baseline_range, candidate_range):
    """Validate positive round ranges and compare their rates and dispersion."""
    values = [baseline, candidate, *baseline_range, *candidate_range]
    if (not all(isinstance(value, (int, float)) for value in values)
            or not all(math.isfinite(value) for value in values)):
        raise RuntimeError("Performance report throughput summary is invalid")
    if baseline <= 0 or candidate <= 0:
        raise RuntimeError("Performance report operation rate must be positive")
    for rate, limits in ((baseline, baseline_range), (candidate, candidate_range)):
        if (len(limits) != 2 or limits[0] <= 0 or limits[0] > limits[1]
                or not limits[0] <= rate <= limits[1]):
            raise RuntimeError("Performance report round range is invalid")
    return {
        "baseline_spread_percent": (baseline_range[1] - baseline_range[0]) / baseline * 100,
        "candidate_spread_percent": (candidate_range[1] - candidate_range[0]) / candidate * 100,
        "change_percent": (candidate / baseline - 1) * 100,
        "round_ranges_overlap": (
            baseline_range[0] <= candidate_range[1] and candidate_range[0] <= baseline_range[1]),
    }


def parse_proc_stat(text):
    name_start = text.find("(")
    name_end = text.rfind(")")
    if name_start < 0 or name_end <= name_start:
        raise ValueError("Invalid proc stat record")
    fields = text[name_end + 2:].split()
    if len(fields) < 20:
        raise ValueError("Incomplete proc stat record")
    return {
        "name": text[name_start + 1:name_end],
        "ppid": int(fields[1]),
        "user_ticks": int(fields[11]),
        "kernel_ticks": int(fields[12]),
        "start_ticks": int(fields[19]),
    }


def parse_proc_status(text):
    values = {}
    for line in text.splitlines():
        name, separator, value = line.partition(":")
        if separator and name in {
                "voluntary_ctxt_switches", "nonvoluntary_ctxt_switches"}:
            values[name] = int(value.strip())
    return {
        "voluntary_context_switches": values.get("voluntary_ctxt_switches", 0),
        "involuntary_context_switches": values.get("nonvoluntary_ctxt_switches", 0),
    }


class ThreadAccounting:
    """Sample matching descendants and retain the last reading per thread.

    Tasks can disappear between proc reads. Missing or unreadable task records
    are skipped while unexpected sampler failures are reported by stop().
    """

    def __init__(self, executable):
        self.executable = os.path.realpath(shutil.which(executable) or executable)
        self.parent_pid = os.getpid()
        self.clock_ticks = os.sysconf("SC_CLK_TCK")
        self.records = {}
        self.stop_event = threading.Event()
        self.thread = None
        self.error = None

    @staticmethod
    def _read(path):
        try:
            with open(path, encoding="utf-8") as proc_file:
                return proc_file.read()
        except (OSError, UnicodeError):
            return None

    def _descendants(self):
        descendants = set()
        pending = [self.parent_pid]
        while pending:
            parent = pending.pop()
            children = self._read(f"/proc/{parent}/task/{parent}/children")
            if children is None:
                continue
            for value in children.split():
                child = int(value)
                if child not in descendants:
                    descendants.add(child)
                    pending.append(child)
        return descendants

    def _matches_executable(self, pid):
        try:
            return os.path.samefile(self.executable, f"/proc/{pid}/exe")
        except OSError:
            return False

    def _sample(self):
        for pid in self._descendants():
            if not self._matches_executable(pid):
                continue
            try:
                tasks = os.scandir(f"/proc/{pid}/task")
            except OSError:
                continue
            with tasks:
                for task in tasks:
                    stat_text = self._read(f"{task.path}/stat")
                    status_text = self._read(f"{task.path}/status")
                    if stat_text is None or status_text is None:
                        continue
                    try:
                        stat = parse_proc_stat(stat_text)
                        switches = parse_proc_status(status_text)
                    except (TypeError, ValueError):
                        continue
                    tid = int(task.name)
                    key = (pid, tid, stat["start_ticks"])
                    self.records[key] = {
                        "pid": pid,
                        "tid": tid,
                        "name": stat["name"],
                        "user_ticks": stat["user_ticks"],
                        "kernel_ticks": stat["kernel_ticks"],
                        **switches,
                    }

    def _run(self):
        try:
            while not self.stop_event.is_set():
                self._sample()
                self.stop_event.wait(0.005)
        except Exception as error:
            self.error = error

    def start(self):
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def stop(self):
        self.stop_event.set()
        if self.thread is not None:
            self.thread.join(timeout=1)
            if self.thread.is_alive():
                raise RuntimeError("Thread accounting sampler did not stop")
        if self.error is not None:
            raise RuntimeError(f"Thread accounting failed: {self.error}") from self.error
        result = []
        for record in self.records.values():
            result.append({
                "pid": record["pid"],
                "tid": record["tid"],
                "name": record["name"],
                "user_cpu_ns": record["user_ticks"] * 1_000_000_000 // self.clock_ticks,
                "kernel_cpu_ns": record["kernel_ticks"] * 1_000_000_000 // self.clock_ticks,
                "voluntary_context_switches": record["voluntary_context_switches"],
                "involuntary_context_switches": record["involuntary_context_switches"],
            })
        return sorted(result, key=lambda item: (item["pid"], item["tid"]))
