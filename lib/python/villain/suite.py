# SPDX-License-Identifier: Apache-2.0
"""Virtio Villain adapter for the rig suite contract."""


def run(context, argv):
    from villain import runner
    return runner.entry(argv)


def fuzz(context, argv):
    from villain import fuzz as fuzzer
    return fuzzer.main(argv)


def perf(context, argv):
    from villain import perf as measurement
    return measurement.main(argv)
