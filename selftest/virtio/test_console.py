# SPDX-License-Identifier: Apache-2.0
"""Console multiport control queue registration and submission checks."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]

MULTIPORT_SOURCES = (
    "tests/virtio/console/c0032_ctrl_unknown_event.c",
    "tests/virtio/console/c0033_ctrl_bad_port.c",
    "tests/virtio/console/c0034_ctrl_short_buffer.c",
    "tests/virtio/console/c0038_ctrl_port_id_at_max.c",
    "tests/virtio/console/c0039_port_ready_unannounced.c",
    "tests/virtio/console/c0040_driver_sends_port_name.c",
    "tests/virtio/console/c0041_port_open_bad_value.c",
    "tests/virtio/console/c0043_multiport_device_ready.c",
    "tests/virtio/console/c0044_multiport_port_ready.c",
    "tests/virtio/console/c0045_multiport_port_add.c",
    "tests/virtio/console/c0046_multiport_console_port.c",
    "tests/virtio/console/c0047_multiport_resize_event.c",
    "tests/virtio/console/c0048_multiport_port_open_close.c",
)

MULTIPORT_IDS = (
    "C0032", "C0033", "C0034", "C0038", "C0039", "C0040", "C0041",
    "C0043", "C0044", "C0045", "C0046", "C0047", "C0048",
)


@unittest.skipUnless(shutil.which("cc"), "C compiler required")
class ConsoleMultiportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.build.cleanup)
        cls.binary = Path(cls.build.name) / "test"
        subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-ffunction-sections",
             "-I", str(ROOT / "include"), '-DRIG_TAG="vv"',
             "-Wl,--gc-sections,--wrap=usleep,--wrap=pread,"
             "--wrap=virtio_pci_kick,--wrap=vring_attach,--wrap=vring_submit",
             "-o", str(cls.binary),
             str(ROOT / "selftest/virtio/test_console.c"),
             *(str(ROOT / src) for src in MULTIPORT_SOURCES),
             str(ROOT / "lib/virtio/vring.c")],
            check=True, capture_output=True, text=True)

    def check_scenario(self, scenario):
        result = subprocess.run(
            [str(self.binary), scenario],
            capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_multiport_registry_selects_control_queues_and_features(self):
        self.check_scenario("registry")

    def test_multiport_tests_skip_without_feature(self):
        self.check_scenario("skip-no-multiport")

    def test_multiport_tests_drive_pre_enabled_control_queues(self):
        for tid in MULTIPORT_IDS:
            with self.subTest(test=tid):
                self.check_scenario(tid)

    def test_c0038_fails_on_missing_truncated_or_invalid_device_config(self):
        scenarios = (
            "C0038-no-cfg",
            "C0038-short-cfg-4",
            "C0038-short-cfg-7",
            "C0038-zero-ports",
            "C0038-all-ones-ports",
        )
        for scenario in scenarios:
            with self.subTest(scenario=scenario):
                self.check_scenario(scenario)

    def test_c0038_accepts_minimal_multiport_config(self):
        self.check_scenario("C0038-min-cfg")

    def test_c0043_observes_polling_completion_before_kick(self):
        self.check_scenario("C0043-polling")

    def test_c0045_reports_wedged_when_device_resets(self):
        self.check_scenario("C0045-wedged")

    def test_c0048_submits_open_and_close_on_single_slot_ring(self):
        self.check_scenario("C0048-size1")
