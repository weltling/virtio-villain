#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Bundled guest kernel profile and its build entry points."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "lib/python"))
from rig import kernel  # noqa: E402

FIXTURE_MAKEFILE = """\
.PHONY: allnoconfig vmlinux bzImage Image
allnoconfig:
\tmkdir -p "$(O)"
\tcp "$(KCONFIG_ALLCONFIG)" "$(O)/.config"
vmlinux:
\tprintf 'fixture image' > "$(O)/vmlinux"
bzImage:
\tmkdir -p "$(O)/arch/x86/boot"
\tprintf 'fixture image' > "$(O)/arch/x86/boot/bzImage"
Image:
\tmkdir -p "$(O)/arch/arm64/boot"
\tprintf 'fixture image' > "$(O)/arch/arm64/boot/Image"
"""


def environment():
    variables = dict(os.environ)
    for name in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL"):
        variables.pop(name, None)
    return variables


class ProfileTests(unittest.TestCase):
    def test_bundled_profiles_enable_acpi_pci_hotplug(self):
        for arch in ("x86_64", "aarch64"):
            _, configs = kernel.profile(arch, ROOT / "kernel/virtio")
            values = kernel.config_values(kernel.merge_configs(configs))
            required = ("CONFIG_ACPI", "CONFIG_HOTPLUG_PCI", "CONFIG_HOTPLUG_PCI_ACPI")
            if arch == "aarch64":
                required += ("CONFIG_EFI",)
            for option in required:
                with self.subTest(arch=arch, option=option):
                    self.assertEqual(values.get(option), "y")


@unittest.skipUnless(sys.platform.startswith("linux"), "Linux kernel builds only")
class EntryPointTests(unittest.TestCase):
    def test_entry_point_runs_from_another_directory(self):
        with tempfile.TemporaryDirectory() as work:
            result = subprocess.run(
                [str(ROOT / "build-kernel"), "virtio", "--help"], cwd=work, env=environment(),
                capture_output=True, text=True, check=True)
        self.assertIn("--latest-stable", result.stdout)
        self.assertIn("--offline", result.stdout)

    def test_entry_point_applies_bundled_profile_and_build_user(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            source = root / "source"
            source.mkdir()
            (source / "Makefile").write_text(
                FIXTURE_MAKEFILE.replace(
                    'cp "$(KCONFIG_ALLCONFIG)" "$(O)/.config"\n',
                    'cp "$(KCONFIG_ALLCONFIG)" "$(O)/.config"\n'
                    '\tprintf "%s" "$(KBUILD_BUILD_USER)" > "$(O)/user"\n'))
            output = root / "output"
            variables = dict(environment(), TARGET=str(root / "target"))
            _, configs = kernel.profile("x86_64", ROOT / "kernel/virtio")
            subprocess.run([
                str(ROOT / "build-kernel"), "virtio", "--source", str(source),
                *(argument for path in configs for argument in ("--config", str(path))),
                "--output", str(output),
                "--offline", "--arch", "x86_64", "--jobs", "1"],
                check=True, capture_output=True, text=True, env=variables, timeout=30)
            self.assertTrue((root / "target/virtio/guest-kernel").is_dir())
            self.assertEqual((output / "x86_64/user").read_text(), "virt-villain")
            config = kernel.config_values((output / "images/config-x86_64").read_text())
            self.assertEqual(config.get("CONFIG_HOTPLUG_PCI_ACPI"), "y")

    def test_make_config_selection_and_argument_precedence(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            source = root / "source"
            source.mkdir()
            (source / "Makefile").write_text(FIXTURE_MAKEFILE)
            base, fragment, last = (root / name for name in (
                "base.config", "fragment.config", "last.config"))
            base.write_text("CONFIG_FIXTURE=m\n")
            fragment.write_text("CONFIG_FIXTURE=y\n")
            last.write_text("# CONFIG_FIXTURE is not set\n")
            for index, expected in enumerate(("m", "y", "n")):
                with self.subTest(expected=expected):
                    output = root / f"output-{index}"
                    arguments = (f"--source {source} --output {output} --arch x86_64 "
                                 f"--cache-dir {root / 'cache'} --offline --jobs 2")
                    variables = []
                    if index == 0:
                        arguments += f" --config {base}"
                    else:
                        variables.append(f"KERNEL_CONFIGS={base} {fragment}")
                    if index == 2:
                        arguments += f" --config {last}"
                    subprocess.run([
                        "make", "--no-print-directory", "-C", str(ROOT), "virtio-kernel",
                        *variables, f"KERNEL_ARGS={arguments}",
                    ], check=True, capture_output=True, text=True, timeout=30,
                        env=environment())
                    config = (output / "images/config-x86_64").read_text()
                    self.assertEqual(kernel.config_values(config)["CONFIG_FIXTURE"], expected)
                    self.assertTrue((output / "images/bzImage-x86_64").is_file())

    def test_make_and_builder_help_explain_config_selection(self):
        commands = (
            ["make", "--no-print-directory", "-C", str(ROOT), "help"],
            [str(ROOT / "build-kernel"), "virtio", "--help"])
        for command in commands:
            with self.subTest(command=command[0]):
                result = subprocess.run(command, check=True, capture_output=True,
                                        text=True, timeout=20, env=environment())
                text = " ".join(result.stdout.split())
                for expected in ("--output", "RUSTC", "Later files override earlier values"):
                    self.assertIn(expected, text)
                if command[0] == "make":
                    self.assertIn("KERNEL_CONFIGS", text)
                    self.assertIn("KERNEL_ARGS", text)
                else:
                    self.assertIn("--config", text)


if __name__ == "__main__":
    unittest.main()
