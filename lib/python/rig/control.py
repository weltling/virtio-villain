# SPDX-License-Identifier: Apache-2.0
"""Control channels of running VMs: ch-remote, QMP and the OpenVMM console."""

import json
import os
import re
import shutil
import socket
import subprocess
import time


class Unsupported(Exception):
    """The VMM reported that it cannot perform the requested operation."""


def request(api_socket, backend, command, args=None, *, timeout):
    """Dispatch a socket control request to the selected backend."""
    name = getattr(backend, "name", None)
    if name == "ch":
        return ch_remote(backend.binary, api_socket, command, args, timeout=timeout)
    if name in ("qemu", "qemu-mmio"):
        return qmp(api_socket, command, args, timeout=timeout)
    raise ValueError(f"vm_api unsupported backend: {backend}")


def wait_for_socket(path, timeout):
    deadline = time.time() + timeout
    while not os.path.exists(path):
        if time.time() > deadline:
            raise OSError(f"api socket not ready: {path}")
        time.sleep(0.02)
    return deadline


def find_ch_remote(vmm_binary):
    """Locate ch-remote next to the cloud-hypervisor binary, then in PATH."""
    sibling = os.path.join(os.path.dirname(os.path.abspath(vmm_binary)), "ch-remote")
    if os.path.isfile(sibling) and os.access(sibling, os.X_OK):
        return sibling
    return shutil.which("ch-remote")


def ch_remote(vmm_binary, api_socket, command, args=None, *, timeout):
    """Run one ch-remote subcommand and return the CompletedProcess."""
    wait_for_socket(api_socket, timeout)
    client = find_ch_remote(vmm_binary)
    if not client:
        raise FileNotFoundError(
            "ch-remote not found next to the cloud-hypervisor binary or in PATH")
    command = [client, "--api-socket", api_socket, command, *(args or [])]
    return subprocess.run(command, capture_output=True, text=True, timeout=timeout)


def qmp(api_socket, command, args=None, *, timeout):
    """Execute one QMP command and return its reply.

    Asynchronous events are skipped. A reply that is not JSON is
    returned as raw bytes.
    """
    deadline = wait_for_socket(api_socket, timeout)
    connection = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    connection.settimeout(timeout)
    connection.connect(api_socket)
    try:
        with connection.makefile("rb") as stream:
            def read_reply():
                while True:
                    remaining = deadline - time.time()
                    if remaining <= 0:
                        raise TimeoutError(f"QMP {command} timed out")
                    connection.settimeout(remaining)
                    line = stream.readline().rstrip(b"\r\n")
                    try:
                        reply = json.loads(line.decode())
                    except (ValueError, UnicodeDecodeError):
                        return line
                    if not isinstance(reply, dict) or "event" not in reply:
                        return reply

            greeting = read_reply()
            if not isinstance(greeting, dict) or "QMP" not in greeting:
                raise RuntimeError(f"invalid QMP greeting: {greeting!r}")
            connection.sendall(b'{"execute":"qmp_capabilities"}\n')
            capabilities = read_reply()
            if (not isinstance(capabilities, dict) or "return" not in capabilities
                    or "error" in capabilities):
                raise RuntimeError(f"QMP capabilities failed: {capabilities!r}")
            request = {"execute": command}
            if args is not None:
                request["arguments"] = args
            connection.sendall((json.dumps(request) + "\n").encode())
            return read_reply()
    finally:
        connection.close()


class OpenVmmConsole:
    """Send commands to the OpenVMM REPL on its controlling terminal.

    The caller owns the process and drains its streams into
    stdout_chunks and stderr_chunks. stderr_open returns whether the
    stderr drain is still running. The first command switches the
    console into command mode with Ctrl+Q.
    """

    ACKNOWLEDGEMENTS = {
        "pause": b"pause complete",
        "resume": b"resumed complete",
        "pulse-save-restore": b"pulse save/restore complete",
    }
    _UNSUPPORTED = re.compile(
        rb"\bERROR\b[^\r\n]*pulse save/restore failed "
        rb'error=(?:"reset not supported"|reset not supported)[ \t\r]*$')

    def __init__(self, proc, terminal, stdout_chunks, stderr_chunks, stderr_open):
        self.proc = proc
        self.terminal = terminal
        self.stdout_chunks = stdout_chunks
        self.stderr_chunks = stderr_chunks
        self.stderr_open = stderr_open
        self.command_mode = False

    def _enter_command_mode(self, deadline):
        os.write(self.terminal, b"\x11")
        while b"openvmm> " not in (b"".join(self.stdout_chunks)
                                   + b"".join(self.stderr_chunks)):
            if self.proc.poll() is not None:
                raise RuntimeError("OpenVMM exited before command prompt")
            if time.monotonic() >= deadline:
                raise TimeoutError("OpenVMM command prompt timed out")
            time.sleep(0.01)
        self.command_mode = True

    def command(self, command, arguments=(), *, timeout):
        """Run one acknowledged command and return its CompletedProcess.

        Raises Unsupported when OpenVMM reports that the operation is
        not available for this VM.
        """
        if command not in self.ACKNOWLEDGEMENTS or arguments:
            raise ValueError(f"unsupported OpenVMM command: {command}")
        deadline = time.monotonic() + timeout
        if not self.command_mode:
            self._enter_command_mode(deadline)
        start = len(self.stderr_chunks)
        os.write(self.terminal, command.encode() + b"\n")
        while True:
            stderr_closed = not self.stderr_open()
            reply = b"".join(self.stderr_chunks[start:])
            if self.ACKNOWLEDGEMENTS[command] in reply:
                return subprocess.CompletedProcess(
                    [command], 0, "", reply.decode(errors="replace"))
            complete = reply if stderr_closed else reply[:reply.rfind(b"\n") + 1]
            for line in complete.splitlines():
                if b"ERROR" not in line and b"error:" not in line:
                    continue
                if command == "pulse-save-restore" and self._UNSUPPORTED.search(line):
                    raise Unsupported("reset not supported")
                raise RuntimeError(
                    f"OpenVMM {command} failed: {reply.decode(errors='replace')}")
            if self.proc.poll() is not None and stderr_closed:
                raise RuntimeError(f"OpenVMM exited during {command}")
            if time.monotonic() >= deadline:
                raise TimeoutError(f"OpenVMM {command} timed out")
            time.sleep(0.01)
