# SPDX-License-Identifier: Apache-2.0
"""I0201 sidecar. Hot adds a vDPA block device behind the virtio IOMMU."""

import json
import os
from pathlib import Path
import subprocess

from virtio.sidecar_helpers import ch_command, qmp, wait_ready

SUPPORTED_BACKENDS = ("ch", "qemu")
REQUIRED_TOOLS = {"ch": ("ch-remote", "vdpa"), "qemu": ("vdpa",)}


def vmm_config():
    return {"opts": {"vdpa_hotplug": True, "fuzz_device": "iommu"}}


def find_vdpa_block():
    directory = Path("/sys/bus/vdpa/devices")
    try:
        directory.stat()
    except FileNotFoundError:
        return None
    devices = subprocess.check_output(["vdpa", "-j", "dev", "show"],
                                      timeout=5)
    for name, info in json.loads(devices).get("dev", {}).items():
        if info["type"] != "block":
            continue
        for entry in (directory / name).glob("vhost-vdpa-*"):
            node = Path("/dev", entry.name)
            if os.access(node, os.R_OK | os.W_OK):
                return node
    return None


def run(ctx):
    wait_ready(ctx)
    path = find_vdpa_block()
    if path is None:
        ctx.skip("no accessible vhost-vDPA block device found")
    if not ctx.wait_text("vv-vdpa-ready", timeout=20.0):
        raise RuntimeError("guest did not become ready for vDPA hotplug")
    if ctx.backend.name == "ch":
        ch_command(ctx, "add-vdpa", [
            f"path={path},id=vv-vdpa,num_queues=1,pci_segment=1,iommu=virtio",
        ])
    else:
        qmp(ctx, "device_add", {
            "driver": "vhost-vdpa-device-pci-non-transitional",
            "vhostdev": str(path), "id": "vv-vdpa", "iommu_platform": True,
        })
    ctx.log("vDPA disk added")
