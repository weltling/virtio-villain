# SPDX-License-Identifier: Apache-2.0
"""MSHV launch policy using Rig orchestration and reporting."""

import argparse
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import rig
from rig import process
from rig.appliance import Appliance, executable, smbios_identity, source_catalog
from rig.vmm import CloudHypervisor, LaunchConfig, OpenVmm, detect
from . import PROTOCOL_PREFIX, TAG
from .boot_image import FIRMWARE, prepare_image, resolve_firmware, validate_boot_inputs
from .build import create_build
from .sources import test_sources

ROOT = Path(__file__).resolve().parents[3]


def vmm_backend(binary, backend):
    if backend == "openvmm" or (backend == "auto" and detect(binary) == OpenVmm.name):
        return OpenVmm(binary)
    return CloudHypervisor(binary)


class MshvSuite(Appliance):
    def list_tests(self, binary):
        return source_catalog(
            test_sources(ROOT), "REGISTER_MSHV_TEST", metadata=True,
            definitions=[ROOT / "include/mshv/mshv.h"])

    def add_arguments(self, parser):
        parser.epilog = (
            "Use --vmm to select the Cloud Hypervisor or OpenVMM executable. "
            "OpenVMM uses KVM and local MSVM.fd prepared with make mshv-firmware. "
            f"Cloud Hypervisor prefers installed UEFI firmware at {FIRMWARE}, otherwise download "
            "the latest cloud-hypervisor/edk2 CLOUDHV.fd with SHA256 verification. "
            "Boot files are checked before launching tests. "
            "Use make help in the suite directory for kernel config and build options.")
        parser.add_argument("--vmm", default="cloud-hypervisor",
                            help="Cloud Hypervisor MSHV or OpenVMM executable")
        parser.add_argument("--backend", choices=("auto", "ch", "openvmm"), default="auto",
                            help="VMM backend (default: OpenVMM when its name contains "
                            "'openvmm', otherwise Cloud Hypervisor)")
        parser.add_argument("--firmware", type=Path,
                            help="Local UEFI firmware override (OpenVMM default: selected "
                            "build output openvmm-firmware/MSVM.fd)")
        parser.add_argument("--esp", type=Path,
                            help="Local boot components (default: selected build output "
                            "mshv-boot-inputs/esp, prepared with make mshv-esp)")
        parser.add_argument("--offline", action="store_true",
                            help="Use installed or cached firmware without network access")

    def preflight(self, args):
        context = self.build_spec.context(args.build_dir)
        if args.esp is None:
            args.esp = context.target / "mshv-boot-inputs/esp"
            if not args.esp.is_dir():
                raise RuntimeError(
                    f"No prepared boot components at {args.esp}. "
                    "Run make mshv-esp with the matching TARGET or select --esp PATH.")
        args.esp = args.esp.resolve()
        backend = vmm_backend(args.vmm, args.backend)
        if isinstance(backend, OpenVmm):
            if args.firmware is None:
                args.firmware = context.target / "openvmm-firmware/MSVM.fd"
                if not args.firmware.is_file():
                    raise RuntimeError(
                        f"No prepared OpenVMM firmware at {args.firmware}. "
                        "Run make mshv-firmware with the matching TARGET "
                        "or select --firmware PATH.")
            args.firmware = args.firmware.resolve()
        else:
            args.firmware = resolve_firmware(args.firmware, offline=args.offline)
        validate_boot_inputs(args.kernel, args.initramfs, args.esp, firmware=args.firmware)
        executable(args.vmm)
        device = "/dev/kvm" if isinstance(backend, OpenVmm) else "/dev/mshv"
        fd = os.open(device, os.O_RDWR | os.O_CLOEXEC)
        os.close(fd)
        args.boot_image = prepare_image(
            context.target / "boot", args.kernel, args.initramfs, args.esp, args.firmware)

    def build_command(self, args, selected, run_id):
        return [sys.executable, str(Path(__file__).with_name("launch.py")), str(rig.LIBRARY),
                "--vmm", args.vmm, "--backend", args.backend,
                "--image", str(args.boot_image),
                "--firmware", str(args.boot_image.parent / "firmware.fd"),
                "--tests", ",".join(selected), "--run-id", run_id,
                "--output", str(args.workspace / "boot")]

    def execute(self, argv):
        parser = argparse.ArgumentParser(description="Boot the MSHV appliance")
        parser.add_argument("--vmm", required=True)
        parser.add_argument("--backend", choices=("auto", "ch", "openvmm"), default="auto")
        parser.add_argument("--image", required=True, type=Path)
        parser.add_argument("--firmware", required=True, type=Path)
        parser.add_argument("--tests", required=True)
        parser.add_argument("--run-id", required=True)
        parser.add_argument("--output", required=True, type=Path)
        args = parser.parse_args(argv)
        try:
            identity = smbios_identity(args.run_id, args.tests.split(","), TAG)
        except ValueError as error:
            parser.error(str(error))
        output = args.output
        output.mkdir(parents=True, exist_ok=False)
        (output / "launch.json").write_text(json.dumps({
            "image": str(args.image), "firmware": str(args.firmware),
            "image_manifest": str(args.image.parent / "manifest.json"),
            "run_id": args.run_id, "tests": args.tests.split(","),
        }, indent=2) + "\n")
        backend = vmm_backend(args.vmm, args.backend)
        config = LaunchConfig(cpus=2, memory="2G", firmware=args.firmware,
                              boot_disk=args.image, smbios=identity)
        if isinstance(backend, OpenVmm):
            command = backend.build_launch_cmd(
                config, hypervisor="kvm", serial="console", exit_on_guest_end=True,
                crash_exit_code=1)
            # Hyper-V expects PCI configuration space on segment 0 to use I/O ports.
            command += ["--nested-virt", "--pcie-root-complex", "rc0,segment=1"]
        else:
            command = backend.build_launch_cmd(
                config, nested=True, serial="tty", console="off")
        print("Nested Hyper-V launch: " + " ".join(command), flush=True)
        if isinstance(backend, OpenVmm):
            # Keep REPL stdin open without leaving the supervised process group.
            with process.spawn(command, stdin=subprocess.PIPE,
                               start_new_session=False) as (proc, _):
                sys.exit(proc.wait())
        os.execvp(args.vmm, command)


def create():
    build = create_build(ROOT)
    context = build.context()
    return MshvSuite(name="MSHV", contract="mshv-uapi-v1", binary=context.binary,
                     initramfs=context.initramfs, build_spec=build,
                     tag=TAG, protocol_prefix=PROTOCOL_PREFIX, host_shutdown=True,
                     kernel_build_hint=(
                         f"Build it with make -C {ROOT} mshv-kernel "
                         "MSHV_SOURCE=PATH, "
                         "or select another image with --kernel PATH."))


def run(context, argv):
    """Run the MSHV suite."""
    from rig.appliance import main
    return main(create(), argv)


def kernel(context, argv):
    """Apply the MSHV source and configuration policy to the shared builder."""
    from rig import kernel as builder
    if "-h" in argv or "--help" in argv:
        return builder.main(["--build-user", "mshv-villain",
                             "--cache-dir", str(context.target / "kernel-cache"), "--help"])
    parser = argparse.ArgumentParser(description="Build the MSHV kernel", add_help=False)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--config", action="append", default=[])
    options, extra = parser.parse_known_args(argv)
    build = create_build(context.root).context()
    configs = [*shlex.split(os.environ.get("KERNEL_CONFIGS", "")), *options.config]
    build.variables.update(MSHV_SOURCE=str(options.source.resolve()),
                           KERNEL_CONFIGS=shlex.join(configs),
                           KERNEL_ARGS=shlex.join(extra))
    try:
        build.build(["kernel"])
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(2, f"Kernel build failed: {error}\n")
    return 0
