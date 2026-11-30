# SPDX-License-Identifier: Apache-2.0
"""Optional host and executable metadata for measurement reports."""

import platform
import shutil
import subprocess

from rig import artifacts


def get_version(path):
    """Return the first version line or None if the executable is unavailable."""
    try:
        result = subprocess.run(
            [path, "--version"], capture_output=True, text=True, timeout=5)
    except (OSError, subprocess.TimeoutExpired):
        return None
    text = result.stdout.strip()
    if text:
        return text.splitlines()[0]
    if result.returncode != 0:
        return None
    text = result.stderr.strip()
    return text.splitlines()[0] if text else None


def get_binary_sha256(path):
    """Return the executable SHA256 or None if it cannot be read."""
    try:
        return artifacts.sha256(shutil.which(path) or path)
    except OSError:
        return None


def get_processor_model():
    """Read the processor model with a portable platform fallback."""
    try:
        with open("/proc/cpuinfo", encoding="utf-8") as cpuinfo:
            for line in cpuinfo:
                name, separator, value = line.partition(":")
                if separator and name.strip() in {"model name", "Hardware"}:
                    return value.strip()
    except OSError:
        pass
    return platform.processor() or None


def host_metadata(*, processor=None):
    """Return host architecture and operating system metadata."""
    return {
        "machine": platform.machine(),
        "system": platform.system(),
        "kernel": platform.release(),
        "processor": (processor or get_processor_model)(),
    }
