# SPDX-License-Identifier: Apache-2.0
"""Run selected tests as work items and report each result as it completes.

A work item is a list of test names run by one call of the caller supplied
function, one VM per item. Results are (name, status, output) tuples.
"""

from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import os
import random
import sys
import threading

from rig import execution, process, reporting
from rig import results as outcome


def order(tests, mode, slow=lambda name: False):
    """Return tests in the requested order: default, fast, alpha, random or reverse.

    fast shuffles the tests and spreads the slow ones evenly between the
    others so parallel workers do not all hit slow tests at once.
    """
    tests = list(tests)
    if mode == "fast":
        slow_tests = [name for name in tests if slow(name)]
        fast_tests = [name for name in tests if not slow(name)]
        random.shuffle(slow_tests)
        random.shuffle(fast_tests)
        if not slow_tests:
            return fast_tests
        step = max(1, len(fast_tests) // (len(slow_tests) + 1))
        merged = []
        index = 0
        for position, name in enumerate(fast_tests):
            if index < len(slow_tests) and position > 0 and position % step == 0:
                merged.append(slow_tests[index])
                index += 1
            merged.append(name)
        merged.extend(slow_tests[index:])
        return merged
    if mode == "alpha":
        return sorted(tests)
    if mode == "random":
        random.shuffle(tests)
        return tests
    if mode == "reverse":
        return sorted(tests, reverse=True)
    return tests


def batches(tests, size, solo=lambda name: False):
    """Group tests into work items of up to size tests.

    Tests for which solo returns True always run alone, after the batches.
    """
    if size <= 1:
        return [[name] for name in tests]
    together = [name for name in tests if not solo(name)]
    items = [together[index:index + size] for index in range(0, len(together), size)]
    items.extend([name] for name in tests if solo(name))
    return items


def retry_wedged(results, rerun, tag):
    """Rerun WEDGED tests of a batch alone.

    When a test crashes inside a batch, the later tests never run and
    appear as WEDGED. The first WEDGED test was running when the VM died,
    so it keeps its verdict and the tests after it are rerun. A batch that
    the deadline stopped has no culprit, so its first WEDGED test is rerun
    as well. rerun(name) returns the results of one solo run.
    """
    if not any(status == "WEDGED" for _, status, _ in results):
        return results
    timed_out = outcome.timeout_marker(tag) in (results[0][2] if results else "")
    first = next(index for index, (_, status, _) in enumerate(results) if status == "WEDGED")
    keep = first if timed_out else first + 1
    final = list(results[:keep])
    for name, status, output in results[keep:]:
        if status == "WEDGED":
            final.extend(rerun(name))
        else:
            final.append((name, status, output))
    return final


def retry_failures(results, retries, rerun, tag, batched=False):
    """Rerun failing tests alone up to retries more times.

    Acceptable verdicts are left untouched. A failing test stops at its
    first acceptable verdict and is folded by results.fold_retries. The
    output of a batched first attempt covers the whole batch, so only solo
    attempts provide detail.
    """
    if retries <= 0:
        return results
    folded = []
    for name, status, output in results:
        if status not in outcome.FAILURES:
            folded.append((name, status, output))
            continue
        statuses = [status]
        details = [] if batched else [(status, output)]
        for _ in range(retries):
            attempt = rerun(name)
            if len(attempt) != 1:
                break
            _, status, output = attempt[0]
            statuses.append(status)
            details.append((status, output))
            if status not in outcome.FAILURES:
                break
        folded.append(outcome.fold_retries(name, statuses, details, tag))
    return folded


class Session:
    """Report results of one run on a terminal and in an optional log directory.

    test_info maps a test name to (description, spec_version,
    spec_section). triage(output) returns a security tier and rationale
    for failing output. human receives the result rows and summaries.
    """

    LISTS = (
        ("WEDGED", "\033[33m", "WEDGED (device needs reset):"),
        ("XFAIL", "\033[34m", "XFAIL (expected failure, known bug or limitation):"),
        ("XPASS", "\033[31m", "XPASS (xfail marker is stale, remove it):"),
    )

    def __init__(self, test_info, names, *, tag, triage, human, console=False, log_dir=None,
                 stream=None, lock=None):
        self.test_info = test_info
        self.tag = tag
        self.triage = triage
        self.human = human
        self.console = console
        self.log_dir = log_dir
        self.stream = stream or sys.stdout
        self.lock = lock or threading.Lock()
        self.tty = self.stream.isatty()
        self.results = []
        self.retried = []
        self.retried_attempts = {}
        self.width = max((len(self.info(name)[0]) for name in names), default=10)

    def info(self, name):
        return self.test_info.get(name, ("", "", ""))

    def progress(self, done, total, current=""):
        """Draw the progress line at the bottom of a terminal."""
        if not self.tty or self.console:
            return
        counts = Counter(status for _, status, _ in self.results)
        counts["RETRIED"] = len(self.retried)
        self.stream.write(reporting.format_progress(
            counts, done, total, current, reporting.terminal_width(self.stream)))
        self.stream.flush()

    def clear(self):
        if self.tty and not self.console:
            self.stream.write("\r\033[K")
            self.stream.flush()

    def report(self, name, status, output):
        """Record one result and print it immediately."""
        self.results.append((name, status, output))
        prefix = outcome.attempts_prefix(self.tag)
        recovered = outcome.recovered_on_retry(status, output or "", self.tag)
        lines = output.splitlines() if output else []
        attempts = lines[0] if lines and lines[0].startswith(prefix) else ""
        if recovered:
            self.retried.append(name)
            self.retried_attempts[name] = attempts[len(prefix):]
        if not self.console:
            self.clear()
            print(reporting.format_test_line(
                name, status, self.info(name), self.width,
                reporting.terminal_width(self.stream), self.tty), file=self.human)

        def emit(line):
            print(reporting.format_detail(line, self.tty), file=self.human)

        if self.log_dir and output:
            path = os.path.join(self.log_dir, f"{name}.log")
            with open(path, "w") as stream:
                stream.write(output)
            if status == "FAIL":
                print(f"       log: {path}", file=self.human)
        if recovered or self.console:
            return
        if attempts:
            emit(attempts)
        if status in outcome.FAILURES and output:
            tier, why = self.triage(output)
            line = f"       security: {tier} -- {why}"
            print(f"{reporting.DIM}{line}{reporting.RESET}" if self.tty else line,
                  file=self.human)
        if output and (status == "FAIL" or attempts):
            for line in lines[-10:]:
                if line and line != attempts:
                    emit(line)

    def run(self, items, run_item, finish, *, jobs, total, done=0, stop=None):
        """Run work items serially or on jobs threads and report every result.

        finish(results) post processes the results of one item, for
        example retries. On interruption every tracked process is killed
        and KeyboardInterrupt propagates.
        """
        stop = stop or threading.Event()

        def interrupted():
            stop.set()
            self.clear()
            print("\n\nInterrupted. Killing live VMMs...")

        if jobs > 1 and not self.console:
            pool = ThreadPoolExecutor(max_workers=jobs)
            work = execution.CompletionQueue(
                pool, run_item, items, limit=max(jobs, len(items)), stop=stop)
            self.progress(done, total, "starting...")
            try:
                for _, future in work:
                    for name, status, output in finish(future.result()):
                        done += 1
                        with self.lock:
                            self.report(name, status, output)
                            self.progress(done, total)
            except KeyboardInterrupt:
                interrupted()
                pool.shutdown(wait=False, cancel_futures=True)
                process.kill_all_processes()
                for future in work.pending:
                    if future.cancelled():
                        continue
                    try:
                        future.result(timeout=10)
                    except (Exception, KeyboardInterrupt):
                        pass
                raise
            finally:
                try:
                    pool.shutdown(wait=True)
                except Exception:
                    pass
            return
        try:
            for item in items:
                self.progress(done, total, item[0])
                for name, status, output in finish(run_item(item)):
                    done += 1
                    self.report(name, status, output)
                    self.progress(done, total)
        except KeyboardInterrupt:
            interrupted()
            process.kill_all_processes()
            raise

    def names(self, status):
        return [name for name, result, _ in self.results if result == status]

    def summary(self):
        """Print the totals and the lists of notable results. Return the exit status."""
        counts = Counter(status for _, status, _ in self.results)
        counts["RETRIED"] = len(self.retried)
        print(reporting.format_summary(counts, len(self.results), self.tty), file=self.human)
        failed = self.names("FAIL")
        if failed:
            print(reporting.format_failure_list(
                [(name, self.info(name)[0]) for name in failed], color=self.tty),
                file=self.human)
        for status, color, title in self.LISTS:
            self._list(self.names(status), color, title)
        self._list(self.retried, "\033[93m", "RETRIED (failed first, recovered on rerun):",
                   self.retried_attempts)
        return 0 if not failed and not self.names("WEDGED") and not self.names("XPASS") else 1

    def _list(self, names, color, title, attempts=None):
        if not names:
            return
        print(f"\n{color}{title}\033[0m" if self.tty else f"\n{title}", file=self.human)
        for name in names:
            sequence = (attempts or {}).get(name, "")
            tail = f"   [{sequence}]" if sequence else ""
            print(f"  {name:<7} {self.info(name)[0]}{tail}", file=self.human)
