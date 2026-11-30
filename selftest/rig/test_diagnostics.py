#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""VMM fault classification and security triage."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "lib/python"))
from rig import diagnostics  # noqa: E402

LSAN_PTRACE_NOISE = (
    "==1234==WARNING: ptrace appears to be blocked "
    "(is seccomp enabled?). LeakSanitizer may hang.\n"
    "==1234==LeakSanitizer has encountered a fatal error.\n"
    "==1234==HINT: LeakSanitizer does not work under ptrace (strace, gdb)\n"
)


class DiagnosticsTests(unittest.TestCase):
    def test_unit_security_triage_from_output_only(self):
        """The runner triages from captured output without an exit code."""
        tier, _ = diagnostics.security_triage("device rejected the input")
        assert tier == "NONE"
        tier, _ = diagnostics.security_triage("TIMEOUT after 30s")
        assert tier == "HIGH"

    def test_sanitizer_artifact_detected_for_ptrace_noise(self):
        """Pure ptrace teardown noise is recognised as a non crash."""
        assert diagnostics.is_sanitizer_ptrace_artifact(LSAN_PTRACE_NOISE) is True

    def test_sanitizer_artifact_false_on_empty_output(self):
        """No output is a timeout, not a sanitizer artifact."""
        assert diagnostics.is_sanitizer_ptrace_artifact("") is False

    def test_sanitizer_artifact_false_when_real_asan_report(self):
        """A genuine AddressSanitizer report is never masked."""
        output = (
            LSAN_PTRACE_NOISE
            + "==1234==ERROR: AddressSanitizer: heap-use-after-free\n"
            + "SUMMARY: AddressSanitizer: heap-use-after-free foo.rs:1\n"
        )
        assert diagnostics.is_sanitizer_ptrace_artifact(output) is False

    def test_sanitizer_artifact_false_when_real_leak_report(self):
        """A real detected leak is never masked."""
        output = (
            "==1234==ERROR: LeakSanitizer: detected memory leaks\n"
            "Direct leak of 16 byte(s) in 1 object(s)\n"
        )
        assert diagnostics.is_sanitizer_ptrace_artifact(output) is False

    def test_sanitizer_artifact_true_with_benign_block_rejection(self):
        """Graceful block request rejections do not defeat the artifact match.

        Cloud Hypervisor logs malformed descriptor chains at ERROR level
        from block/src/io/request.rs while continuing to run. Such a run
        that exits non zero only because of the LSan ptrace teardown is not
        a crash.
        """
        output = (
            "cloud-hypervisor: <_disk0_q0> ERROR:block/src/io/request.rs:155 "
            "-- Need a data descriptor: request = Request { request_type: In }\n"
            "cloud-hypervisor: <_disk0_q0> WARN:virtio-devices/src/block.rs:290 "
            "-- Failed to parse virtio-blk request at head 0: too few descriptors\n"
            + LSAN_PTRACE_NOISE
        )
        assert diagnostics.is_sanitizer_ptrace_artifact(output) is True

    def test_sanitizer_artifact_false_block_error_with_real_panic(self):
        """A real panic alongside a benign block rejection is still a crash."""
        output = (
            "cloud-hypervisor: ERROR:block/src/io/request.rs:91 "
            "-- Missing head descriptor\n"
            "thread '<_disk0_q0>' panicked at 'index out of bounds'\n"
            + LSAN_PTRACE_NOISE
        )
        assert diagnostics.is_sanitizer_ptrace_artifact(output) is False

    def test_classify_ptrace_noise_not_seccomp(self):
        """The ptrace warning must not be classified as a seccomp violation."""
        cls = diagnostics.classify_vmm_output(LSAN_PTRACE_NOISE)
        assert "seccomp" not in cls
        assert "ptrace teardown" in cls

    def test_classify_real_seccomp_still_detected(self):
        """A genuine seccomp kill is still classified as such."""
        output = "ERROR: seccomp: killing process due to bad syscall\n"
        cls = diagnostics.classify_vmm_output(output)
        assert cls == "seccomp violation"

    def test_classify_real_error_after_ptrace_noise(self):
        """A real ERROR line is reported even when ptrace noise precedes it."""
        output = (
            "==1234==WARNING: ptrace appears to be blocked "
            "(is seccomp enabled?).\n"
            "cloud-hypervisor: ERROR:foo.rs:9 -- something genuinely broke\n"
        )
        cls = diagnostics.classify_vmm_output(output)
        assert "something genuinely broke" in cls

    def test_sanitizer_noise_matches_tracer_child_exit(self):
        """The residual sanitizer tracer exit line counts as teardown noise."""
        assert diagnostics.is_sanitizer_noise_line(
            "==1497092==Child exited with signal 42.") is True
        # A plain VMM log line that happens to mention a child exit, without
        # the sanitizer == prefix, is not swallowed.
        assert diagnostics.is_sanitizer_noise_line(
            "worker: Child exited with signal 9") is False

    def test_sanitizer_artifact_recovered_run_is_not_a_crash(self):
        """With CAP_SYS_PTRACE the scan recovers; only soft noise remains."""
        output = (
            "==1497092==WARNING: ptrace appears to be blocked "
            "(is seccomp enabled?). LeakSanitizer may hang.\n"
            "==1497092==Child exited with signal 42.\n"
        )
        assert diagnostics.is_sanitizer_ptrace_artifact(output) is True

    def test_fault_class_rust_panic(self):
        out = "thread 'vcpu0' panicked at src/foo.rs:42:\nindex out of bounds\n"
        assert diagnostics.fault_class(1, out) is not None

    def test_fault_class_guest_kernel_panic_is_not_a_vmm_fault(self):
        """A guest Linux kernel panic is the guest reacting to the input, not
        the VMM process faulting, so it is not a VMM crash."""
        out = ("[    0.8] Kernel panic - not syncing: Attempted to kill init! "
               "exitcode=0x00000000\n")
        assert diagnostics.fault_class(1, out) is None

    def test_fault_class_panic_cmdline_param_is_not_a_fault(self):
        """The panic= kernel command line parameter is not a panic."""
        out = "[    0.0] Command line: panic=-1 debug console=ttyS0\n"
        assert diagnostics.fault_class(1, out) is None

    def test_fault_class_address_sanitizer(self):
        out = "==1==ERROR: AddressSanitizer: heap-buffer-overflow on 0xdead\n"
        assert diagnostics.fault_class(-6, out) is not None

    def test_fault_class_fatal_signal_empty_output(self):
        assert diagnostics.fault_class(-11, "") == "fatal signal SIGSEGV"

    def test_fault_class_needs_reset_is_not_a_fault(self):
        out = "cloud-hypervisor: <vcpu0> ERROR: device set to NEEDS_RESET\n"
        assert diagnostics.fault_class(1, out) is None

    def test_fault_class_handled_block_error_is_not_a_fault(self):
        out = ("cloud-hypervisor: ERROR:block/src/io/request.rs:117 -- "
               "Only head descriptor present\n")
        assert diagnostics.fault_class(1, out) is None

    def test_fault_class_guest_reboot_nonzero_exit_is_not_a_fault(self):
        assert diagnostics.fault_class(1, "some benign guest reboot log\n") is None

    def test_fault_class_invalid_queue_size_error_is_not_a_fault(self):
        out = ("cloud-hypervisor: <vcpu0> ERROR:virtio-queue-0.18.0/src/queue.rs:"
               "368 -- virtio queue with invalid size: 256\n")
        assert diagnostics.fault_class(1, out) is None

    def test_fault_class_ptrace_artifact_is_not_a_fault(self):
        assert diagnostics.fault_class(-6, LSAN_PTRACE_NOISE) is None

    def test_classify_signal_death_labeled(self):
        assert diagnostics.classify_vmm_output("", -11) == "fatal signal SIGSEGV"

    def test_security_triage_critical_on_asan_uaf(self):
        """An AddressSanitizer use-after-free is CRITICAL."""
        output = (
            "==123==ERROR: AddressSanitizer: heap-use-after-free on address "
            "0x602000000010\n"
            "    #0 0x55 in foo block/src/io/request.rs:42\n"
        )
        tier, why = diagnostics.security_triage(output, 1)
        assert tier == "CRITICAL"
        assert "corruption" in why

    def test_security_triage_critical_on_segv_signal(self):
        """A VMM killed by SIGSEGV is CRITICAL even without output."""
        tier, _ = diagnostics.security_triage("", -11)
        assert tier == "CRITICAL"

    def test_security_triage_high_on_panic(self):
        """A Rust panic that takes down the VMM is HIGH."""
        output = "thread '<_disk0_q0>' panicked at 'index out of bounds'\n"
        tier, why = diagnostics.security_triage(output, 101)
        assert tier == "HIGH"
        assert "panic" in why

    def test_security_triage_high_on_timeout(self):
        """A hang with no output is HIGH (guest stalls the VMM)."""
        tier, why = diagnostics.security_triage("", -1)
        assert tier == "HIGH"
        assert "hang" in why or "timeout" in why

    def test_security_triage_low_on_needs_reset(self):
        """A device wedge via NEEDS_RESET is LOW, not a host compromise."""
        output = (
            "cloud-hypervisor: <_disk0_q0> WARN:virtio-devices/src/lib.rs:86 "
            "-- Corrupted request detected ... Setting device status to "
            "'NEEDS_RESET' and stopping processing queues until reset.\n"
            + LSAN_PTRACE_NOISE
        )
        tier, why = diagnostics.security_triage(output, 1)
        assert tier == "LOW"
        assert "wedged" in why or "DoS" in why

    def test_security_triage_none_on_graceful_rejection(self):
        """A graceful block rejection plus LSan teardown is NONE."""
        output = (
            "cloud-hypervisor: <_disk0_q0> ERROR:block/src/io/request.rs:155 "
            "-- Need a data descriptor\n"
            + LSAN_PTRACE_NOISE
        )
        tier, _ = diagnostics.security_triage(output, 1)
        assert tier == "NONE"

    def test_security_triage_critical_outranks_benign_rejection(self):
        """Real corruption wins even when a benign rejection is also logged."""
        output = (
            "cloud-hypervisor: ERROR:block/src/io/request.rs:91 "
            "-- Missing head descriptor\n"
            "==123==ERROR: AddressSanitizer: heap-buffer-overflow\n"
        )
        tier, _ = diagnostics.security_triage(output, 1)
        assert tier == "CRITICAL"


if __name__ == "__main__":
    unittest.main()
