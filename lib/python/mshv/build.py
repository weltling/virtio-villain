# SPDX-License-Identifier: Apache-2.0
"""Private source and kernel policy for the shared suite builder."""

import os
from pathlib import Path
import shlex
from rig import kernel as rig_kernel
from rig.build import BuildSpec
from .sources import build_sources

KERNEL_ARCH = "x86_64"


def kernel_source(context):
    source = context.variables.get("MSHV_SOURCE", "")
    if not source.strip():
        raise RuntimeError("Set MSHV_SOURCE to the kernel source directory")
    return Path(source)


def kernel(context):
    source = kernel_source(context)
    configs = shlex.split(context.variables.get("KERNEL_CONFIGS", ""))
    command = ["--source", source, "--arch", KERNEL_ARCH]
    if not configs:
        command.extend(["--base-config", source / "Microsoft/configs/x86/mshv_defconfig"])
        _, profile = rig_kernel.profile(KERNEL_ARCH, context.root / "kernel/mshv")
        configs = [str(path) for path in profile]
    for config in configs:
        command.extend(["--config", config])
    command.extend([
        "--output", context.target / "kernel",
        "--cache-dir", context.target / "kernel-cache", "--offline",
        "--build-user", "mshv-villain",
        "--jobs", str(len(os.sched_getaffinity(0)))])
    command.extend(shlex.split(context.variables.get("KERNEL_ARGS", "")))
    environment = dict(context.variables)
    overrides = context.variables.get("RIG_BUILD_OVERRIDES", "").split()
    environment["RUSTC"] = context.variables["RUSTC"] if "RUSTC" in overrides else "false"
    return context.build_kernel(command, expected_arch=KERNEL_ARCH, image="bzImage",
                                env=environment)


def create_build(root):
    return BuildSpec(
        root=root, sources=build_sources, directory=Path("."), target_subdir=Path("mshv"),
        cc="gcc",
        cppflags=lambda context: [f"-I{context.root / 'include'}"],
        kernel=kernel)


def main(argv=None):
    from rig.build import main as build
    build(create_build(Path(__file__).resolve().parents[3]), argv)


if __name__ == "__main__":
    main()
