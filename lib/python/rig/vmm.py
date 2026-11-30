# SPDX-License-Identifier: Apache-2.0
"""VMM launch mechanics for direct kernel and UEFI firmware boot without device fixtures."""

from dataclasses import dataclass, replace
import os
import platform
from typing import Optional, Sequence, Union


@dataclass(frozen=True)
class SmbiosIdentity:
    """SMBIOS Type 1 serial number, version and SKU strings."""

    serial: str
    version: str
    sku: str

    def __post_init__(self):
        for value in (self.serial, self.version, self.sku):
            if not isinstance(value, str) or any(char in value for char in ",=\0\r\n"):
                raise ValueError(f"Invalid SMBIOS string: {value!r}")


@dataclass(frozen=True)
class LaunchConfig:
    """Portable resources with direct kernel boot or UEFI firmware boot.

    Direct boot sets kernel and usually initramfs and cmdline. Firmware boot
    sets firmware and boot_disk, a read only raw image that holds the ESP.
    """

    cpus: int
    memory: str
    kernel: Optional[Union[str, os.PathLike[str]]] = None
    initramfs: Optional[Union[str, os.PathLike[str]]] = None
    cmdline: Optional[str] = None
    firmware: Optional[Union[str, os.PathLike[str]]] = None
    boot_disk: Optional[Union[str, os.PathLike[str]]] = None
    smbios: Optional[SmbiosIdentity] = None

    def __post_init__(self):
        if isinstance(self.cpus, bool) or not isinstance(self.cpus, int) or self.cpus < 1:
            raise ValueError("CPU count must be a positive integer")
        if not isinstance(self.memory, str) or not self.memory.strip():
            raise ValueError("Memory size must be a nonempty string")
        if self.firmware is not None and self.kernel is not None:
            raise ValueError("Select either direct kernel boot or firmware boot")
        if self.smbios is not None and not isinstance(self.smbios, SmbiosIdentity):
            raise ValueError("SMBIOS identity must be a SmbiosIdentity")


class VmmBackend:
    name = None

    def __init__(self, binary):
        self.binary = binary

    def build_launch_cmd(self, config: LaunchConfig) -> list[str]:
        raise NotImplementedError(f"{self.name} does not implement launch command building")

    def _unsupported(self, config: LaunchConfig, *fields):
        for field in fields:
            if getattr(config, field) is not None:
                raise ValueError(
                    f"{self.name} {field} is not supported by this launch builder")

    def _boot_args(self, config: LaunchConfig, *, kernel: str, initramfs: str,
                   cmdline: str, firmware: Optional[str] = None) -> list[str]:
        command = []
        for field, flag in (("kernel", kernel), ("initramfs", initramfs),
                            ("cmdline", cmdline), ("firmware", firmware)):
            value = getattr(config, field)
            if value is not None:
                if flag is None:
                    raise ValueError(
                        f"{self.name} {field} boot is not supported by this launch builder")
                command.extend((flag, str(value)))
        return command

    def _qemu_launch_cmd(self, config: LaunchConfig, *, machine: Optional[str] = None,
                         cpu_model: Optional[str] = None, platform_args: Sequence[str] = (),
                         kvm: bool = False, accel: Optional[str] = None,
                         nographic: bool = False, no_reboot: bool = False,
                         memory_max: Optional[str] = None,
                         memory_slots: Optional[int] = None) -> list[str]:
        command = [self.binary]
        if machine is not None:
            command.extend(("-M", machine))
        use_kvm = accel == "kvm" if accel is not None else kvm
        if cpu_model is None and use_kvm and platform.machine() == "aarch64":
            cpu_model = "host"
        if cpu_model is not None:
            command.extend(("-cpu", cpu_model))
        command.extend(platform_args)
        if accel is not None:
            command.extend(("-accel", accel))
        elif kvm:
            command.append("-enable-kvm")
        command.extend(self._boot_args(
            config, kernel="-kernel", initramfs="-initrd", cmdline="-append", firmware="-bios"))
        if nographic:
            command.append("-nographic")
        if no_reboot:
            command.append("-no-reboot")
        memory = config.memory
        if memory_max is not None:
            memory += f",maxmem={memory_max}"
        if memory_slots is not None:
            memory += f",slots={memory_slots}"
        command.extend(("-m", memory, "-smp", str(config.cpus)))
        if config.boot_disk is not None:
            command.extend(("-drive",
                            f"file={config.boot_disk},format=raw,if=virtio,readonly=on"))
        if config.smbios is not None:
            command.extend(("-smbios", f"type=1,serial={config.smbios.serial},"
                            f"version={config.smbios.version},sku={config.smbios.sku}"))
        return command


class CloudHypervisor(VmmBackend):
    name = "ch"

    def build_launch_cmd(self, config: LaunchConfig, *, serial: Optional[str] = None,
                         console: Optional[str] = None, seccomp: Optional[bool] = None,
                         debug: bool = False, nested: bool = False, memory_shared: bool = False,
                         memory_hotplug_size: Optional[str] = None,
                         memory_hotplug_method: Optional[str] = None) -> list[str]:
        command = [self.binary]
        if debug:
            command.append("-vv")
        command.extend(self._boot_args(
            config, kernel="--kernel", initramfs="--initramfs",
            cmdline="--cmdline", firmware="--firmware"))
        cpus = f"boot={config.cpus}" + (",nested=on" if nested else "")
        memory = f"size={config.memory}" + (",shared=on" if memory_shared else "")
        if memory_hotplug_size is not None:
            memory += f",hotplug_size={memory_hotplug_size}"
        if memory_hotplug_method is not None:
            memory += f",hotplug_method={memory_hotplug_method}"
        command.extend(("--cpus", cpus, "--memory", memory))
        if serial is not None:
            command.extend(("--serial", serial))
        if console is not None:
            command.extend(("--console", console))
        if seccomp is not None:
            command.extend(("--seccomp", "true" if seccomp else "false"))
        if config.boot_disk is not None:
            command.extend(("--disk", f"path={config.boot_disk},image_type=raw,readonly=on"))
        if config.smbios is not None:
            command.extend(("--platform",
                            f"system_serial_number={config.smbios.serial},"
                            f"system_version={config.smbios.version},"
                            f"system_sku_number={config.smbios.sku}"))
        return command


class Qemu(VmmBackend):
    name = "qemu"

    @staticmethod
    def trace_args(events, output):
        if not events:
            return []
        command = ["-D", str(output)]
        for event in events:
            command.extend(("--trace", event))
        return command

    def build_launch_cmd(self, config: LaunchConfig, *, cpu_model: Optional[str] = None,
                         kvm: bool = False, accel: Optional[str] = None,
                         nographic: bool = False, no_reboot: bool = False,
                         memory_max: Optional[str] = None,
                         memory_slots: Optional[int] = None) -> list[str]:
        return self._qemu_launch_cmd(
            config, machine="virt" if platform.machine() == "aarch64" else None,
            cpu_model=cpu_model, kvm=kvm, accel=accel, nographic=nographic,
            no_reboot=no_reboot, memory_max=memory_max, memory_slots=memory_slots)


class QemuMicrovm(VmmBackend):
    name = "qemu-mmio"

    def build_launch_cmd(self, config: LaunchConfig, *, kvm: bool = False,
                         accel: Optional[str] = None, nographic: bool = False,
                         no_reboot: bool = False) -> list[str]:
        self._unsupported(config, "firmware", "boot_disk", "smbios")
        return self._qemu_launch_cmd(
            config, machine="virt" if platform.machine() == "aarch64" else "microvm,rtc=off",
            kvm=kvm, accel=accel, nographic=nographic, no_reboot=no_reboot)


class OpenVmm(VmmBackend):
    name = "openvmm"

    def build_launch_cmd(self, config: LaunchConfig, *, hypervisor: Optional[str] = None,
                         hyperv: bool = False, single_process: bool = False,
                         serial: Optional[str] = None, uefi_console: str = "com1",
                         exit_on_guest_end: bool = False,
                         crash_exit_code: Optional[int] = None) -> list[str]:
        """Build OpenVMM arguments.

        exit_on_guest_end makes guest shutdown and reset end the VMM process.
        crash_exit_code makes a guest crash end it with that status.
        """
        command = [self.binary]
        if hypervisor is not None:
            command.extend(("--hypervisor", hypervisor))
        if hyperv:
            command.append("--hv")
        if single_process:
            command.append("--single-process")
        command.extend(self._boot_args(
            replace(config, firmware=None), kernel="-k", initramfs="-r", cmdline="-c"))
        command.extend(("-m", config.memory, "-p", str(config.cpus)))
        if serial is not None:
            command.extend(("--com1", serial))
        if config.firmware is not None:
            command.extend(("--uefi", f"firmware={config.firmware},console={uefi_console}"))
        if config.boot_disk is not None:
            command.extend(("--disk", f"file:{config.boot_disk},ro"))
        if config.smbios is not None:
            command.extend(("--smbios", f"type=1,serial={config.smbios.serial},"
                            f"version={config.smbios.version},sku={config.smbios.sku}"))
        if exit_on_guest_end:
            command.extend(("--guest-shutdown-action", "exit",
                            "--guest-reset-action", "exit"))
        if crash_exit_code is not None:
            command.extend(("--guest-crash-action", f"exit:{crash_exit_code}"))
        return command


BACKENDS = {backend.name: backend for backend in (CloudHypervisor, Qemu, QemuMicrovm, OpenVmm)}


def detect(binary):
    """Return the backend name implied by an executable name, or None."""
    base = os.path.basename(binary)
    if "cloud-hypervisor" in base or base == "ch":
        return CloudHypervisor.name
    if base.startswith("qemu-system"):
        return Qemu.name
    if "openvmm" in base:
        return OpenVmm.name
    return None
