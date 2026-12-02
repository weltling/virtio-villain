# SPDX-License-Identifier: Apache-2.0
"""Virtio entry point modes."""


def run(context, argv):
    from virtio import runner
    return runner.entry(argv)


def fuzz(context, argv):
    from virtio import fuzz as fuzzer
    return fuzzer.main(argv)


def perf(context, argv):
    from virtio import perf as measurement
    return measurement.main(argv)


def kernel(context, argv):
    from rig import kernel as builder
    defaults = ["--profile-dir", str(context.root / "kernel/virtio"),
                "--build-user", "virt-villain"]
    if not any(arg == "--cache-dir" or arg.startswith("--cache-dir=") for arg in argv):
        defaults += ["--cache-dir", str(context.target / "virtio-kernel")]
    return builder.main([*defaults, *argv])
