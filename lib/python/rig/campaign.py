# SPDX-License-Identifier: Apache-2.0
"""Fuzz campaign accounting, evidence storage and bounded worker ownership."""

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import queue
import threading

from rig import execution


class Campaign:
    def __init__(self, corpus, phases, *, coverage=True):
        self.corpus = corpus
        self.coverage = coverage
        self.lock = threading.RLock()
        self.edges = set()
        self.stats = {"iterations": 0, "crashes": 0, "new_edges": 0,
                      "corpus_size": len(corpus)}
        self.phase_times = dict.fromkeys(phases, 0.0)

    def record(self, blob, *, crashed, edges, timings):
        """Account for a completed input and return whether it adds coverage."""
        with self.lock:
            self.stats["iterations"] += 1
            self.stats["crashes"] += bool(crashed)
            for phase, duration in timings.items():
                self.phase_times[phase] += duration
            new_edges = set(edges) - self.edges if self.coverage else set()
            if new_edges:
                self.edges.update(new_edges)
                self.stats["new_edges"] += len(new_edges)
                self.corpus.append(blob)
                self.stats["corpus_size"] = len(self.corpus)
            return bool(new_edges)


def save_case(path, data, *, evidence=None, unique=False):
    """Write an input and optional log. Return False for an existing unique input."""
    path = Path(path)
    try:
        stream = path.open("xb" if unique else "wb")
    except FileExistsError:
        return False
    with stream:
        stream.write(data)
    if evidence is not None:
        Path(str(path) + ".log").write_text(evidence)
    return True


def run(iterations, jobs, worker, record, *, stop, terminate):
    """Run worker(iteration, slot), preserving each slot until its worker exits."""
    if isinstance(jobs, bool) or not isinstance(jobs, int) or jobs < 1:
        raise ValueError("Worker count must be a positive integer")
    if jobs == 1:
        for iteration in range(iterations):
            if stop.is_set():
                break
            result = worker(iteration, 0)
            if result is None:
                break
            record(result)
        return

    slots = queue.Queue()
    for slot in range(jobs):
        slots.put(slot)

    def invoke(iteration):
        if stop.is_set():
            return None
        slot = slots.get()
        finished = False
        try:
            result = worker(iteration, slot)
            finished = True
            return result
        finally:
            if not finished:
                stop.set()
            slots.put(slot)

    pool = ThreadPoolExecutor(max_workers=jobs)
    try:
        work = execution.CompletionQueue(
            pool, invoke, range(iterations), limit=jobs * 2, stop=stop)
        for _, future in work:
            result = future.result()
            if result is not None:
                record(result)
    finally:
        stop.set()
        pool.shutdown(wait=False, cancel_futures=True)
        try:
            terminate()
        finally:
            pool.shutdown(wait=True)
