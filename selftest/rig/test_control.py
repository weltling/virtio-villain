#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""VMM control channels."""

import os
import subprocess
import threading
import time
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lib/python"))
from rig import console, control  # noqa: E402


class ControlTests(unittest.TestCase):
    def test_unit_find_ch_remote_sibling(self):
        """find_ch_remote prefers a binary next to cloud-hypervisor."""
        with tempfile.TemporaryDirectory() as td:
            ch = os.path.join(td, "cloud-hypervisor")
            rem = os.path.join(td, "ch-remote")
            open(ch, "w").close()
            open(rem, "w").close()
            os.chmod(ch, 0o755)
            os.chmod(rem, 0o755)
            assert control.find_ch_remote(ch) == rem

    def test_unit_find_ch_remote_path_fallback(self):
        """find_ch_remote falls back to PATH when no sibling exists."""
        with tempfile.TemporaryDirectory() as td:
            ch = os.path.join(td, "cloud-hypervisor")
            open(ch, "w").close()
            os.chmod(ch, 0o755)
            path_dir = tempfile.mkdtemp()
            try:
                rem = os.path.join(path_dir, "ch-remote")
                open(rem, "w").close()
                os.chmod(rem, 0o755)
                old_path = os.environ.get("PATH", "")
                os.environ["PATH"] = path_dir + os.pathsep + old_path
                try:
                    got = control.find_ch_remote(ch)
                    assert got == rem, got
                finally:
                    os.environ["PATH"] = old_path
            finally:
                shutil.rmtree(path_dir, ignore_errors=True)

    def test_unit_qmp_roundtrip(self):
        """Speak QMP over a local fake socket and verify request shape."""
        import json
        import socket as _socket
        import threading

        sock_path = tempfile.mktemp(suffix=".qmp")
        captured = {}
        ready = threading.Event()

        def server():
            srv = _socket.socket(_socket.AF_UNIX, _socket.SOCK_STREAM)
            srv.bind(sock_path)
            srv.listen(1)
            ready.set()
            c, _ = srv.accept()
            try:
                c.sendall(b'{"QMP":{"version":"x"}}\n')
                buf = b""
                while b"\n" not in buf:
                    chunk = c.recv(4096)
                    if not chunk:
                        break
                    buf += chunk
                captured["caps"] = buf.split(b"\n", 1)[0]
                c.sendall(b'{"event":"RESET"}\n{"return":{}}\n')
                buf = b""
                while b"\n" not in buf:
                    chunk = c.recv(4096)
                    if not chunk:
                        break
                    buf += chunk
                captured["cmd"] = buf.split(b"\n", 1)[0]
                c.sendall(b'{"event":"STOP"}\n'
                          b'{"event":"RESUME"}\n'
                          b'{"return":{"status":"running"}}\n')
            finally:
                c.close()
                srv.close()

        t = threading.Thread(target=server, daemon=True)
        t.start()
        assert ready.wait(timeout=2.0), "server not ready"
        try:
            out = control.qmp(sock_path, "query-status", timeout=2.0)
            t.join(timeout=2)
            assert out == {"return": {"status": "running"}}, out
            assert json.loads(captured["caps"]) == {
                "execute": "qmp_capabilities"}
            assert json.loads(captured["cmd"]) == {
                "execute": "query-status"}
        finally:
            try:
                os.unlink(sock_path)
            except FileNotFoundError:
                pass

    def test_unit_qmp_socket_missing_raises(self):
        try:
            control.qmp("/tmp/does-not-exist-vv-selftest.api", "query-status", timeout=0.2)
        except OSError:
            return
        raise AssertionError("expected OSError when api socket is absent")


REPL = r"""
import os, sys, tty
tty.setraw(0)
print("ready", flush=True)
while os.read(0, 1) != b"\x11":
    pass
print("openvmm> ", flush=True)
for line in sys.stdin:
    command = line.strip()
    reply = {
        "pause": "pause complete",
        "resume": "ERROR command failed",
        "pulse-save-restore":
            "ERROR repl: pulse save/restore failed error=reset not supported",
    }[command]
    print(reply, file=sys.stderr, flush=True)
"""


class OpenVmmConsoleTests(unittest.TestCase):
    def console(self):
        master, slave = os.openpty()
        proc = subprocess.Popen([sys.executable, "-c", REPL], stdin=slave,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        os.close(slave)
        out, err = [], []
        threads = [threading.Thread(target=console.drain_stream, args=(stream, sink, False),
                                    daemon=True)
                   for stream, sink in ((proc.stdout, out), (proc.stderr, err))]
        for thread in threads:
            thread.start()

        def cleanup():
            proc.kill()
            proc.wait()
            for thread in threads:
                thread.join(timeout=5)
            proc.stdout.close()
            proc.stderr.close()
            os.close(master)
        self.addCleanup(cleanup)
        deadline = time.monotonic() + 10
        while b"ready" not in b"".join(out) and time.monotonic() < deadline:
            time.sleep(0.01)
        return control.OpenVmmConsole(proc, master, out, err, threads[1].is_alive)

    def test_commands_wait_for_acknowledgement_or_error(self):
        console = self.console()
        reply = console.command("pause", timeout=10)
        self.assertIn("pause complete", reply.stderr)
        with self.assertRaisesRegex(RuntimeError, "OpenVMM resume failed"):
            console.command("resume", timeout=10)
        with self.assertRaisesRegex(control.Unsupported, "reset not supported"):
            console.command("pulse-save-restore", timeout=10)

    def test_unknown_command_is_rejected_before_writing(self):
        with self.assertRaisesRegex(ValueError, "unsupported OpenVMM command"):
            control.OpenVmmConsole(None, -1, [], [], lambda: True).command(
                "reset", timeout=1)


if __name__ == "__main__":
    unittest.main()
