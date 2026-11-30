#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Explicitly requested host tuning for sanitizer instrumented VMMs."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lib/python"))
from rig import host  # noqa: E402


class _CP:
    """Minimal stand in for subprocess.CompletedProcess."""

    def __init__(self, returncode=0, stdout="", stderr=""):
        self.returncode = returncode
        self.stdout = stdout
        self.stderr = stderr


class HostTests(unittest.TestCase):
    def test_effective_capability_requires_effective_and_permitted(self):
        self.assertTrue(host.has_effective_capability("cap_net_admin=ep", "cap_net_admin"))
        self.assertTrue(host.has_effective_capability(
            "cap_net_admin,cap_sys_ptrace=ep", "cap_net_admin"))
        for expression in ("cap_net_admin=p", "cap_net_admin=e", "cap_sys_ptrace=ep", None):
            with self.subTest(expression=expression):
                self.assertFalse(host.has_effective_capability(expression, "cap_net_admin"))

    def setUp(self):
        saved = dict(vars(host))
        self.addCleanup(lambda: (vars(host).clear(), vars(host).update(saved)))

    def test_sysctl_path_mapping(self):
        """Dotted sysctl names map to their /proc/sys path."""
        assert (host._sysctl_path("kernel.yama.ptrace_scope")
                == "/proc/sys/kernel/yama/ptrace_scope")

    def test_apply_sysconfigs_changes_only_differing(self):
        """Only entries whose value differs from want are changed."""
        reads = {"kernel.a": "1", "kernel.b": "0"}
        writes = []
        host._sysctl_read = lambda key: reads.get(key)
        host._sysctl_write = lambda key, val: (writes.append((key, val))
                                               or True)
        configs = [
            {"key": "kernel.a", "want": "0", "why": "x"},
            {"key": "kernel.b", "want": "0", "why": "y"},
        ]
        restore = host.apply_sysconfigs(configs)
        # kernel.a differed (1 -> 0) and was changed; kernel.b already 0.
        assert writes == [("kernel.a", "0")]
        assert restore == {"kernel.a": "1"}

    def test_apply_sysconfigs_skips_absent(self):
        """Absent sysctls are skipped, not changed."""
        writes = []
        host._sysctl_read = lambda key: None
        host._sysctl_write = lambda key, val: (writes.append((key, val))
                                               or True)
        configs = [{"key": "kernel.missing", "want": "0", "why": "x"}]
        restore = host.apply_sysconfigs(configs)
        assert writes == []
        assert restore == {}

    def test_apply_sysconfigs_records_only_successful_writes(self):
        """A failed write is not recorded for revert."""
        host._sysctl_read = lambda key: "1"
        host._sysctl_write = lambda key, val: False
        configs = [{"key": "kernel.a", "want": "0", "why": "x"}]
        restore = host.apply_sysconfigs(configs)
        assert restore == {}

    def test_apply_sysconfigs_warns_on_failure(self):
        """A needed change that fails to write emits a warning summary."""
        import io
        import contextlib
        host._sysctl_read = lambda key: "1"
        host._sysctl_write = lambda key, val: False
        configs = [{"key": "kernel.a", "want": "0", "why": "x"}]
        buf = io.StringIO()
        with contextlib.redirect_stderr(buf):
            restore = host.apply_sysconfigs(configs)
        assert restore == {}
        text = buf.getvalue()
        assert "WARNING" in text
        assert "kernel.a" in text

    def test_revert_sysconfigs_restores_values(self):
        """revert_sysconfigs writes back the saved old values and clears."""
        writes = []
        host._sysctl_write = lambda key, val: (writes.append((key, val))
                                               or True)
        restore = {"kernel.a": "1", "kernel.b": "2"}
        host.revert_sysconfigs(restore)
        assert sorted(writes) == [("kernel.a", "1"), ("kernel.b", "2")]
        assert restore == {}

    def test_getcap_parses_expression(self):
        """getcap "PATH cap=ep" yields the capability expression."""
        orig_which = host.shutil.which
        orig_run = host.subprocess.run
        try:
            host.shutil.which = lambda c: "/usr/sbin/" + c
            host.subprocess.run = lambda *a, **k: _CP(
                0, "/path/to/vmm cap_net_admin=ep\n")
            assert host.get_capabilities("/path/to/vmm") == "cap_net_admin=ep"
        finally:
            host.shutil.which = orig_which
            host.subprocess.run = orig_run

    def test_getcap_strips_equals_form(self):
        """An older "PATH = cap+ep" form is parsed to the bare expression."""
        orig_which = host.shutil.which
        orig_run = host.subprocess.run
        try:
            host.shutil.which = lambda c: "/usr/sbin/" + c
            host.subprocess.run = lambda *a, **k: _CP(
                0, "/path/to/vmm = cap_net_admin+ep\n")
            assert host.get_capabilities("/path/to/vmm") == "cap_net_admin+ep"
        finally:
            host.shutil.which = orig_which
            host.subprocess.run = orig_run

    def test_getcap_empty_when_no_caps(self):
        """A file with no capabilities yields the empty string, not None."""
        orig_which = host.shutil.which
        orig_run = host.subprocess.run
        try:
            host.shutil.which = lambda c: "/usr/sbin/" + c
            host.subprocess.run = lambda *a, **k: _CP(0, "")
            assert host.get_capabilities("/path/to/vmm") == ""
        finally:
            host.shutil.which = orig_which
            host.subprocess.run = orig_run

    def test_apply_ptrace_cap_appends_clause(self):
        """The grant appends cap_sys_ptrace, preserving existing caps."""
        orig_which = host.shutil.which
        orig_lsan = host._is_leak_sanitized
        orig_getcap = host.get_capabilities
        orig_apply = host._setcap_apply
        captured = []
        try:
            host.shutil.which = lambda c: "/usr/sbin/" + c
            host._is_leak_sanitized = lambda p: True
            host.get_capabilities = lambda p: "cap_net_admin=ep"
            host._setcap_apply = lambda expr, p: (captured.append(expr) or True)
            orig = host.apply_ptrace_cap(__file__)
            assert captured == ["cap_net_admin=ep cap_sys_ptrace=ep"]
            assert orig == "cap_net_admin=ep"
        finally:
            host.shutil.which = orig_which
            host._is_leak_sanitized = orig_lsan
            host.get_capabilities = orig_getcap
            host._setcap_apply = orig_apply

    def test_apply_ptrace_cap_no_existing_caps(self):
        """With no existing caps the grant is the sole clause."""
        orig_which = host.shutil.which
        orig_lsan = host._is_leak_sanitized
        orig_getcap = host.get_capabilities
        orig_apply = host._setcap_apply
        captured = []
        try:
            host.shutil.which = lambda c: "/usr/sbin/" + c
            host._is_leak_sanitized = lambda p: True
            host.get_capabilities = lambda p: ""
            host._setcap_apply = lambda expr, p: (captured.append(expr) or True)
            orig = host.apply_ptrace_cap(__file__)
            assert captured == ["cap_sys_ptrace=ep"]
            assert orig == ""
        finally:
            host.shutil.which = orig_which
            host._is_leak_sanitized = orig_lsan
            host.get_capabilities = orig_getcap
            host._setcap_apply = orig_apply

    def test_apply_ptrace_cap_skips_when_already_present(self):
        """If the cap is already set, nothing is changed or recorded."""
        orig_which = host.shutil.which
        orig_lsan = host._is_leak_sanitized
        orig_getcap = host.get_capabilities
        orig_apply = host._setcap_apply
        called = []
        try:
            host.shutil.which = lambda c: "/usr/sbin/" + c
            host._is_leak_sanitized = lambda p: True
            host.get_capabilities = lambda p: "cap_sys_ptrace=ep"
            host._setcap_apply = lambda expr, p: (called.append(expr) or True)
            assert host.apply_ptrace_cap(__file__) is None
            assert called == []
        finally:
            host.shutil.which = orig_which
            host._is_leak_sanitized = orig_lsan
            host.get_capabilities = orig_getcap
            host._setcap_apply = orig_apply

    def test_apply_ptrace_cap_skips_non_lsan(self):
        """A VMM without the LeakSanitizer runtime is not touched."""
        orig_which = host.shutil.which
        orig_lsan = host._is_leak_sanitized
        orig_apply = host._setcap_apply
        called = []
        try:
            host.shutil.which = lambda c: "/usr/sbin/" + c
            host._is_leak_sanitized = lambda p: False
            host._setcap_apply = lambda expr, p: (called.append(expr) or True)
            assert host.apply_ptrace_cap(__file__) is None
            assert called == []
        finally:
            host.shutil.which = orig_which
            host._is_leak_sanitized = orig_lsan
            host._setcap_apply = orig_apply

    def test_revert_ptrace_cap_reapplies_original(self):
        """A non empty original is restored with setcap."""
        orig_apply = host._setcap_apply
        orig_remove = host._setcap_remove
        applied = []
        removed = []
        try:
            host._setcap_apply = lambda expr, p: (applied.append((expr, p))
                                                  or True)
            host._setcap_remove = lambda p: (removed.append(p) or True)
            host.revert_ptrace_cap("/path/vmm", "cap_net_admin=ep")
            assert applied == [("cap_net_admin=ep", "/path/vmm")]
            assert removed == []
        finally:
            host._setcap_apply = orig_apply
            host._setcap_remove = orig_remove

    def test_revert_ptrace_cap_clears_when_originally_none(self):
        """An empty original means the VMM had no caps; clear them."""
        orig_apply = host._setcap_apply
        orig_remove = host._setcap_remove
        applied = []
        removed = []
        try:
            host._setcap_apply = lambda expr, p: (applied.append((expr, p))
                                                  or True)
            host._setcap_remove = lambda p: (removed.append(p) or True)
            host.revert_ptrace_cap("/path/vmm", "")
            assert removed == ["/path/vmm"]
            assert applied == []
        finally:
            host._setcap_apply = orig_apply
            host._setcap_remove = orig_remove

    def test_revert_ptrace_cap_noop_when_unchanged(self):
        """A None token means nothing was granted, so nothing is reverted."""
        orig_apply = host._setcap_apply
        orig_remove = host._setcap_remove
        touched = []
        try:
            host._setcap_apply = lambda expr, p: (touched.append(1) or True)
            host._setcap_remove = lambda p: (touched.append(1) or True)
            host.revert_ptrace_cap("/path/vmm", None)
            assert touched == []
        finally:
            host._setcap_apply = orig_apply
            host._setcap_remove = orig_remove


if __name__ == "__main__":
    unittest.main()
