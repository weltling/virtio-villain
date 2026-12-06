# SPDX-License-Identifier: Apache-2.0
"""Host actions that run beside a guest test.

A sidecar is an optional Python file next to a test source. Its run(ctx)
function runs on a thread while the guest test runs, for example to
pause the VM, change a backing file or call the VMM control channel. A
sidecar may stop itself with ctx.skip(reason) when a host prerequisite is
missing.
"""

import importlib.util
import os
import shutil
import threading
import time
import traceback

from rig import results as outcome


class Skip(Exception):
    """A sidecar prerequisite is absent."""


class Context:
    """What a sidecar run(ctx) receives."""

    def __init__(self, *, test_id, backend, vmm_pid, tmpdir, api_sock,
                 disk, log, output_buf, output_lock, stop_event, control=None):
        self.test_id = test_id
        self.backend = backend
        self.vmm_pid = vmm_pid
        self.tmpdir = tmpdir
        self.api_sock = api_sock
        self.disk = disk
        self.log = log
        self.stop = stop_event
        self._buf = output_buf
        self._lock = output_lock
        self._control = control

    def skip(self, reason):
        """Stop the host action because a required prerequisite is absent."""
        raise Skip(reason)

    def default_control(self, command, args, timeout):
        raise RuntimeError("no VMM control channel for this test")

    def vm_api(self, command, args=None, timeout=None):
        """Send a VMM control command. Responses and connection errors pass through.

        Raises RuntimeError if the control socket is disabled or the VMM
        already exited.
        """
        if self.api_sock is None:
            raise RuntimeError("api socket disabled for this test")
        if not self.vm_alive():
            raise RuntimeError(f"VMM exited before API command {command}")
        if self._control is not None:
            return self._control(command, args, timeout)
        return self.default_control(command, args, timeout)

    def vm_alive(self):
        """Return True while the VMM process exists."""
        if self.vmm_pid is None:
            return False
        try:
            os.kill(self.vmm_pid, 0)
        except OSError:
            return False
        return True

    def wait_text(self, pattern, timeout=10.0):
        """Wait until the VMM stdout contains pattern. False on timeout or stop."""
        needle = pattern.encode() if isinstance(pattern, str) else pattern
        deadline = time.time() + timeout
        while time.time() < deadline:
            # Output arrives before stop is set, so read stop first.
            stopped = self.stop.is_set()
            with self._lock:
                joined = b"".join(self._buf)
            if needle in joined:
                return True
            if stopped:
                return False
            time.sleep(0.05)
        return False


def find(directory, test_name):
    """Return the sidecar for test_name in directory, or None.

    The file stem is the test ID, optionally followed by an underscore
    and free text. Matching ignores case.
    """
    if not directory or not os.path.isdir(directory):
        return None
    low = test_name.lower()
    for entry in os.listdir(directory):
        if not entry.endswith(".py"):
            continue
        stem = entry[:-3].lower()
        if stem == low or stem.startswith(low + "_"):
            return os.path.join(directory, entry)
    return None


def load(path, tag):
    """Import a sidecar file as an anonymous module."""
    spec = importlib.util.spec_from_file_location(
        f"{tag}_sidecar_" + os.path.splitext(os.path.basename(path))[0], path)
    if spec is None or spec.loader is None:
        raise ImportError(f"cannot load sidecar: {path}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def unavailable(module, path, backend, locate=shutil.which):
    """Return why the sidecar cannot run with backend, or None.

    A sidecar may list SUPPORTED_BACKENDS and map backend names to
    REQUIRED_TOOLS that locate(tool) must find.
    """
    supported = getattr(module, "SUPPORTED_BACKENDS", None)
    if supported is not None and backend not in supported:
        return f"backend {backend} is not supported by {os.path.basename(path)}"
    for tool in getattr(module, "REQUIRED_TOOLS", {}).get(backend, ()):
        if not locate(tool):
            return f"required host tool {tool} not found"
    return None


class Actor:
    """Run one sidecar on a thread and fold its outcome into the test result."""

    def __init__(self, tag, console=False):
        self.prefix = f"[{tag}-sidecar]"
        self.console = console
        self.lines = []
        self.stop = threading.Event()
        self.skipped = None
        self.error = None
        self.thread = None

    def log(self, message):
        line = f"{self.prefix} {message}"
        self.lines.append(line)
        if self.console:
            print(line)

    def start(self, module, context, name):
        def run():
            try:
                module.run(context)
            except Skip as error:
                self.skipped = str(error)
            except BaseException as error:
                self.error = (error, traceback.format_exc())

        self.thread = threading.Thread(target=run, name=f"sidecar-{name}", daemon=True)
        self.thread.start()

    def finish(self, status, join_timeout, unavailable=lambda: False):
        """Stop the actor and return the folded status and the text to append.

        A skip turns an acceptable status into SKIP. An error fails the
        test unless unavailable() reports that the guest itself skipped
        for lack of the device.
        """
        self.stop.set()
        if self.thread is None:
            return status, ""
        self.thread.join(timeout=join_timeout)
        error = self.error
        if self.thread.is_alive():
            error = (RuntimeError(f"host action did not exit within {join_timeout:g}s"), "")
        extra = ""
        if self.lines:
            extra += "\n" + "\n".join(self.lines) + "\n"
        if self.skipped is not None:
            extra += f"\n{self.prefix} SKIP: {self.skipped}\n"
            if status not in outcome.FAILURES:
                status = "SKIP"
        if error is not None:
            if status == "SKIP" and unavailable():
                extra += (f"\n{self.prefix} SKIP: guest device unavailable"
                          f"; host action stopped: {error[0]}\n")
            else:
                extra += f"\n{self.prefix} FAIL: {error[0]}\n{error[1]}\n"
                if status != "WEDGED":
                    status = "FAIL"
        return status, extra
