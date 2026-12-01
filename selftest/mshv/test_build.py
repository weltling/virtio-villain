#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Verify build target ordering and parallel goal deduplication."""

import gzip
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "lib/python"))
from mshv import bootstrap  # noqa: E402
RIG = bootstrap.resolve()
bootstrap.load()


def install_shared_files(root):
    """Copy what make and run need before rig is available."""
    for name in ("Makefile", "run", "suite.toml"):
        if not (root / name).exists():
            shutil.copy2(ROOT / name, root / name)
    package = root / "lib/python/mshv"
    package.mkdir(parents=True, exist_ok=True)
    for name in ("__init__.py", "bootstrap.py", "__main__.py"):
        if not (package / name).exists():
            shutil.copyfile(ROOT / "lib/python/mshv" / name, package / name)


def install_suite(root):
    """Copy the suite files into root, keeping files a test already wrote."""
    package = root / "lib/python/mshv"
    package.mkdir(parents=True, exist_ok=True)
    for source in (ROOT / "lib/python/mshv").glob("*.py"):
        if not (package / source.name).exists():
            shutil.copyfile(source, package / source.name)
    install_shared_files(root)
    (root / "kernel").mkdir(exist_ok=True)
    for source in (*(ROOT / "kernel").glob("*.config"), ROOT / "kernel/manifest.json"):
        destination = root / "kernel" / source.name
        if not destination.exists():
            shutil.copyfile(source, destination)
    if not (root / "include").exists():
        shutil.copytree(ROOT / "include", root / "include")
    for name in ("bin/mshv.c", "lib/appliance.c", "lib/lifecycle.c", "lib/registers.c",
                 "lib/translation.c"):
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        if not path.exists():
            path.write_text("/* fixture source */\n")


def install_build_fixture(root, framework):
    """Create a Rig checkout with stubbable modules and a suite tree."""
    library = framework / "lib/python/rig"
    library.mkdir(parents=True, exist_ok=True)
    for source in (RIG / "lib/python/rig").glob("*.py"):
        destination = library / source.name
        if not destination.exists():
            shutil.copyfile(source, destination)
    install_suite(root)


class KernelConfigTests(unittest.TestCase):
    @staticmethod
    def effective(arch):
        from rig import kernel
        _, configs = kernel.profile(arch, ROOT / "kernel")
        return {f"{key}={value}" for key, value in
                kernel.config_values(kernel.merge_configs(configs)).items()}

    def test_x86_profile_preserves_required_appliance_options(self):
        self.assertEqual(self.effective("x86_64"), {
            "CONFIG_64BIT=y", "CONFIG_MSHV_ROOT=y", "CONFIG_HYPERV=y",
            "CONFIG_HYPERV_VMBUS=y", "CONFIG_EFI_STUB=y",
            "CONFIG_EFI_HANDOVER_PROTOCOL=y", "CONFIG_BLK_DEV_INITRD=y",
            "CONFIG_RD_GZIP=y", "CONFIG_BINFMT_ELF=y",
            "CONFIG_SERIAL_8250_CONSOLE=y", "CONFIG_DEVTMPFS=y",
            "CONFIG_PROC_FS=y", "CONFIG_SYSFS=y", "CONFIG_DMI=y", "CONFIG_DMIID=y",
            "CONFIG_PRINTK=y", "CONFIG_TTY=y", "CONFIG_X86_64=y", "CONFIG_SERIAL_8250=y"})

    def test_arm64_profile_requires_4k_pages_without_x86_boot_options(self):
        arm = self.effective("aarch64")
        self.assertTrue({
            "CONFIG_ARM64=y", "CONFIG_ARM64_4K_PAGES=y", "CONFIG_EFI=y",
            "CONFIG_ACPI=y", "CONFIG_SERIAL_AMBA_PL011=y",
            "CONFIG_SERIAL_AMBA_PL011_CONSOLE=y", "CONFIG_MSHV_ROOT=y"}.issubset(arm))
        self.assertNotIn("CONFIG_EFI_HANDOVER_PROTOCOL=y", arm)
        self.assertNotIn("CONFIG_SERIAL_8250_CONSOLE=y", arm)


@unittest.skipUnless(shutil.which("make"), "Make required for build checks")
class BuildTests(unittest.TestCase):
    def test_relocated_selftests_import_rig_from_rig_dir(self):
        with tempfile.TemporaryDirectory() as temporary:
            suite = Path(temporary) / "suite"
            install_suite(suite)
            tests = suite / "selftest"
            tests.mkdir()
            modules = ("test_build", "test_mshv", "test_boot_image", "test_policy")
            for name in modules:
                shutil.copyfile(ROOT / "selftest" / f"{name}.py", tests / f"{name}.py")
            environment = dict(os.environ, PYTHONPATH=str(tests), RIG_DIR=str(RIG),
                               PYTHONDONTWRITEBYTECODE="1")
            result = subprocess.run([
                sys.executable, "-c",
                "import importlib\n"
                "from pathlib import Path\n"
                f"expected = Path({str(RIG)!r})\n"
                f"for name in {modules!r}:\n"
                "    module = importlib.import_module(name)\n"
                "    assert module.RIG == expected, name\n"
                "import mshv, rig\n"
                "assert Path(rig.__file__).resolve().parent == expected / 'lib/python/rig'\n"
                "assert Path(mshv.__file__).resolve().parent == "
                f"Path({str(suite / 'lib/python/mshv')!r})\n",
            ], cwd=temporary, env=environment, capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_build_and_run_resolve_relative_rig_dir_from_the_suite(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / "suite"
            install_build_fixture(root, Path(temporary) / "unused")
            shutil.copytree(ROOT / "tests", root / "tests")
            relative = os.path.relpath(RIG, root)
            environment = dict(os.environ, RIG_DIR=relative)
            listed = subprocess.run(
                [str(root / "run"), "--list-tsv"], cwd=temporary, env=environment,
                capture_output=True, text=True, timeout=20)
            self.assertEqual(listed.returncode, 0, listed.stderr)
            self.assertIn("ML0001\t", listed.stdout)
            built = subprocess.run([
                "make", "--no-print-directory", "-n", "-C", str(root),
                f"RIG_DIR={relative}", "init",
            ], capture_output=True, text=True, timeout=20)
            self.assertEqual(built.returncode, 0, built.stderr)
            self.assertIn("Build dry run", built.stdout)
            self.assertFalse((root / "target").exists())

    def test_missing_rig_is_actionable_and_help_and_clean_work_without_it(self):
        environment = dict(os.environ)
        for name in ("RIG_DIR", "MAKEFLAGS", "MFLAGS", "MAKELEVEL"):
            environment.pop(name, None)
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / "suite"
            install_suite(root)
            missing = Path(temporary) / "missing"
            (root / "suite.toml").write_text((root / "suite.toml").read_text().replace(
                "https://github.com/weltling/rig.git", str(missing)))
            subprocess.run(["git", "init", "-q", str(root)], check=True)
            pinned = re.search(r'^revision = "([0-9a-f]{40})"$',
                               (root / "suite.toml").read_text(), re.M).group(1)
            for command, message in (
                    ([str(root / "run"), "--list"], "is not provisioned"),
                    (["make", "--no-print-directory", "-C", str(root), "deps", "OFFLINE=1"],
                     "is not provisioned"),
                    (["make", "--no-print-directory", "-C", str(root), "init"],
                     f"Cannot provision rig {pinned} from {missing}")):
                with self.subTest(command=command):
                    result = subprocess.run(command, cwd=temporary, env=environment,
                                            capture_output=True, text=True, timeout=20)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(message, result.stderr)
            for goal in ("help", "clean", "clean-deps"):
                with self.subTest(goal=goal):
                    result = subprocess.run(
                        ["make", "--no-print-directory", "-C", str(root), goal],
                        cwd=temporary, env=environment, capture_output=True,
                        text=True, timeout=20)
                    self.assertEqual(result.returncode, 0, result.stderr)
            self.assertFalse((root / ".deps").exists())

    def test_source_selection_failure_stops_the_build(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            shutil.copyfile(ROOT / "Makefile", root / "Makefile")
            (root / "lib").mkdir()
            (root / "lib/python/mshv").mkdir(parents=True)
            (root / "lib/python/mshv/sources.py").write_text(
                "raise SystemExit('fixture source selection failure')\n")
            framework = root / "framework"
            framework.mkdir()
            marker = root / "unexpected-build"
            (framework / "Makefile").write_text(
                f"appliance:\n\t@touch '{marker}'\n")
            install_build_fixture(root, framework)
            result = subprocess.run([
                "make", "--no-print-directory", "-C", str(root),
                f"RIG_DIR={framework}", "init",
            ], capture_output=True, text=True, timeout=20)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("fixture source selection failure", result.stderr)
            self.assertFalse(marker.exists())

    def test_kernel_target_disables_rust_probing_without_a_command_line_override(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            framework = root / "framework"
            framework.mkdir()
            (framework / "Makefile").write_text(
                ".PHONY: appliance\nappliance:\n"
                '\tpython3 "$(CURDIR)/build.py" "$(APPLIANCE_TARGET)"\n')
            (framework / "build.py").write_text(
                "from pathlib import Path\n"
                "import struct, sys\n"
                "output = Path(sys.argv[1])\n"
                "output.mkdir(parents=True, exist_ok=True)\n"
                "elf = bytearray(64)\n"
                "elf[:6] = b'\\x7fELF\\x02\\x01'\n"
                "struct.pack_into('<HH', elf, 54, 56, 0)\n"
                "(output / 'init').write_bytes(elf)\n")
            (root / "lib").mkdir()
            source = root / "source tree"
            source.mkdir()
            config = source / "Microsoft/configs/x86/mshv_defconfig"
            config.parent.mkdir(parents=True)
            config.write_text("CONFIG_RUSTC_VERSION=0\nCONFIG_RUSTC_LLVM_VERSION=0\n")
            (source / "configure.py").write_text(
                "from pathlib import Path\n"
                "import os, re, sys\n"
                "output = Path(sys.argv[1])\n"
                "output.mkdir(parents=True, exist_ok=True)\n"
                "version = '0' if sys.argv[2] == 'false' else '1'\n"
                "text = Path(os.environ['KCONFIG_ALLCONFIG']).read_text()\n"
                "for name in ('CONFIG_RUSTC_VERSION', 'CONFIG_RUSTC_LLVM_VERSION'):\n"
                "    text = re.sub('^' + name + '=.*$', name + '=' + version, "
                "text, flags=re.MULTILINE)\n"
                "(output / '.config').write_text(text)\n"
                "(output / 'compiler-origin').write_text(sys.argv[3])\n")
            (source / "Makefile").write_text(
                "RUSTC = rustc\n"
                ".PHONY: allnoconfig vmlinux bzImage\n"
                "allnoconfig:\n"
                '\tpython3 configure.py "$(O)" "$(RUSTC)" "$(origin RUSTC)"\n'
                "vmlinux:\n"
                '\tprintf "%s" "$(RUSTC)" > "$(O)/vmlinux-rustc"\n'
                '\tprintf "fixture image" > "$(O)/vmlinux"\n'
                "bzImage:\n"
                '\tprintf "%s" "$(RUSTC)" > "$(O)/bzImage-rustc"\n'
                '\tmkdir -p "$(O)/arch/x86/boot"\n'
                '\tprintf "fixture image" > "$(O)/arch/x86/boot/bzImage"\n')
            record = root / "kernel-command.json"
            install_build_fixture(root, framework)
            builder = framework / "lib/python/rig/kernel.py"
            real = str(RIG / "lib/python/rig/kernel.py")
            builder.write_text(
                "import json, os, runpy, sys\n"
                "from pathlib import Path\n"
                "if __name__ != '__main__':\n"
                f"    globals().update(runpy.run_path({real!r}))\n"
                "else:\n"
                f"    Path({str(record)!r}).write_text(json.dumps("
                "{'rustc': os.environ.get('RUSTC'), 'argv': sys.argv[1:]}))\n"
                "    for name in ('MAKEFLAGS', 'MAKEOVERRIDES'):\n"
                "        os.environ.pop(name, None)\n"
                f"    runpy.run_path({real!r}, run_name='__main__')\n")
            base, fragment, rust = (root / name for name in (
                "base.config", "fragment.config", "rust.config"))
            base.write_text(config.read_text() + "CONFIG_FIXTURE=m\n")
            fragment.write_text("CONFIG_FIXTURE=y\n")
            rust.write_text("CONFIG_RUSTC_VERSION=1\nCONFIG_RUSTC_LLVM_VERSION=1\n")
            default = root / "target/kernel"
            strict_output = root / "strict-kernel"
            custom = root / "custom-kernel"
            rust_output = root / "rust-kernel"
            environment = dict(os.environ, RUSTC="rustc")
            environment.pop("KERNEL_CONFIGS", None)
            cases = (
                ([], [config], "false", default),
                (["KERNEL_CONFIGS=   "], [config], "false", default),
                ([f'KERNEL_CONFIGS="{config}"', f"KERNEL_ARGS=--output {strict_output}"],
                 [config], "false", strict_output),
                ([f'KERNEL_CONFIGS="{config}"', "RUSTC=false",
                  f"KERNEL_ARGS=--output {strict_output}"], [config], "false", strict_output),
                ([f"KERNEL_CONFIGS={base} {fragment}",
                  f"KERNEL_ARGS=--output {custom} --jobs 2"], [base, fragment], "false", custom),
                ([f"KERNEL_CONFIGS={rust}", "RUSTC=rustc",
                  f"KERNEL_ARGS=--output {rust_output} --jobs 2"], [rust], "rustc", rust_output))
            for case in cases:
                overrides, configs, compiler, output = case
                goals = ["init", "initramfs", "kernel", *overrides]
                with self.subTest(goals=goals):
                    subprocess.run([
                        "make", "--no-print-directory", "-j8", "-C", str(root),
                        f"RIG_DIR={framework}",
                        f"MSHV_SOURCE={source}", *goals,
                    ], env=environment,
                        check=True, capture_output=True, text=True, timeout=20)
                    command = json.loads(record.read_text())
                    self.assertEqual(command["rustc"], compiler)
                    arguments = command["argv"]
                    default_config = not any(
                        arg.startswith("KERNEL_CONFIGS=") and arg.split("=", 1)[1].strip()
                        for arg in overrides)
                    profile = [RIG / "kernel/common.config", RIG / "kernel/x86_64.config",
                               RIG / "kernel/fragments/hyperv/common.config",
                              RIG / "kernel/fragments/efi/common.config",
                              RIG / "kernel/fragments/efi/x86_64.config",
                              root / "kernel/common.config"]
                    expected_configs = profile if default_config else configs
                    self.assertEqual([
                        arguments[index + 1] for index, argument in enumerate(arguments)
                        if argument == "--config"], [str(path) for path in expected_configs])
                    if default_config:
                        self.assertEqual(arguments[arguments.index("--base-config") + 1],
                                         str(config))
                    else:
                        self.assertNotIn("--base-config", arguments)
                    self.assertIn("--offline", arguments)
                    self.assertTrue((root / "target/initramfs.cpio.gz").is_file())
                    self.assertTrue(
                        (output / "images/bzImage-x86_64").is_file())
                    selected = json.loads((root / "target/kernel-result.json").read_text())
                    self.assertEqual(selected, {
                        "image": str(output / "images/bzImage-x86_64"),
                        "arch": "x86_64", "format": "bzImage"})
                    self.assertEqual(
                        (output / "x86_64/compiler-origin").read_text(),
                        "command line")
                    for target in ("vmlinux", "bzImage"):
                        self.assertEqual(
                            (output / f"x86_64/{target}-rustc").read_text(), compiler)
                    if configs == [base, fragment]:
                        text = (output / "images/config-x86_64").read_text()
                        self.assertIn("CONFIG_FIXTURE=y", text)
                        self.assertNotIn("CONFIG_FIXTURE=m", text)

    def test_kernel_source_must_be_explicit(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            framework = root / "framework"
            framework.mkdir()
            install_build_fixture(root, framework)
            environment = dict(os.environ)
            environment.pop("MSHV_SOURCE", None)
            environment.pop("KERNEL_CONFIGS", None)
            for overrides, expected in (
                    ([], "Set MSHV_SOURCE"),
                    (["MSHV_SOURCE=   "], "Set MSHV_SOURCE")):
                with self.subTest(overrides=overrides):
                    result = subprocess.run([
                        "make", "--no-print-directory", "-C", str(root),
                        f"RIG_DIR={framework}",
                        "kernel", *overrides,
                    ], env=environment, capture_output=True, text=True, timeout=20)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(expected, result.stderr)
            self.assertFalse((root / "target/kernel").exists())

    def test_help_exposes_build_configuration(self):
        result = subprocess.run([
            "make", "--no-print-directory", "-C", str(ROOT), "help",
        ], check=True, capture_output=True, text=True, timeout=20)
        for text in (
                "initramfs", "kernel", "MSHV_SOURCE", "RIG_DIR", "TARGET",
                "KERNEL_CONFIGS", "KERNEL_ARGS", "RUSTC", "--output", "--jobs",
                "Later files override earlier values",
                "Microsoft/configs/x86/mshv_defconfig", "replaces the default config"):
            self.assertIn(text, result.stdout)

    def test_clean_removes_the_whole_selected_output_tree(self):
        for target in ("target", "custom output"):
            with self.subTest(target=target), tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary)
                source = root / "lib/suite.py"
                source.parent.mkdir()
                source.write_text("fixture source\n")
                install_shared_files(root)
                subprocess.run(["git", "init", "-q", str(root)], check=True)
                subprocess.run(["git", "-C", str(root), "add", "lib"], check=True)
                output = root / target
                for name in (
                        "init", "initramfs.cpio.gz", "obj/test.o",
                        "stale.h", "results/results.json",
                        "kernel/images/kernel", "kernel-cache/source",
                        "nested-hyperv/runs/test/boot.img", "boot-components/esp/shim"):
                    path = output / name
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_bytes(b"generated")
                inputs = root / "boot-inputs"
                inputs.mkdir()
                (inputs / "shim").write_bytes(b"input")
                for _ in range(2):
                    result = subprocess.run([
                        "make", "--no-print-directory", "-C", str(root),
                        f"TARGET={target}", "clean",
                    ], capture_output=True, text=True, timeout=20)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertFalse(output.exists())
                    self.assertTrue(source.is_file())
                    self.assertEqual((inputs / "shim").read_bytes(), b"input")

    def test_clean_rejects_source_and_checkout_paths(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source = root / "lib/suite.py"
            source.parent.mkdir()
            source.write_text("fixture source\n")
            install_shared_files(root)
            subprocess.run(["git", "init", "-q", str(root)], check=True)
            subprocess.run(["git", "-C", str(root), "add", "lib"], check=True)
            for target in ("lib", ".", ".deps"):
                with self.subTest(target=target):
                    result = subprocess.run([
                        "make", "--no-print-directory", "-C", str(root),
                        f"TARGET={target}", "clean",
                    ], capture_output=True, text=True, timeout=20)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn("Refusing to clean", result.stderr)
                    self.assertTrue(source.is_file())

    def test_standard_targets_and_aliases_share_one_build(self):
        for goals in (["init"], ["initramfs"],
                      ["init", "initramfs", "mshv", "mshv-initramfs"], []):
            with self.subTest(goals=goals), tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary)
                framework = root / "framework"
                (root / "lib").mkdir()
                (framework / "lib/python/rig").mkdir(parents=True)
                events = root / "events"
                (framework / "Makefile").write_text(
                    ".PHONY: appliance\nappliance:\n"
                    '\tpython3 "$(CURDIR)/build.py" "$(APPLIANCE_TARGET)"\n')
                (framework / "build.py").write_text(
                    "from pathlib import Path\n"
                    "import struct, sys\n"
                    f"with Path({str(events)!r}).open('a') as stream:\n"
                    "    stream.write('link\\n')\n"
                    "output = Path(sys.argv[1])\n"
                    "output.mkdir(parents=True, exist_ok=True)\n"
                    "elf = bytearray(64)\n"
                    "elf[:6] = b'\\x7fELF\\x02\\x01'\n"
                    "struct.pack_into('<HH', elf, 54, 56, 0)\n"
                    "(output / 'init').write_bytes(elf)\n")
                (framework / "lib/python/rig/initramfs.py").write_text(
                    "from pathlib import Path\n"
                    "import runpy\n"
                    f"_real = runpy.run_path({str(RIG / 'lib/python/rig/initramfs.py')!r})\n"
                    "archive = _real['archive']\n"
                    "def build(*args, **kwargs):\n"
                    f"    with Path({str(events)!r}).open('a') as stream:\n"
                    "        stream.write('pack\\n')\n"
                    "    return _real['build'](*args, **kwargs)\n")
                install_build_fixture(root, framework)
                subprocess.run([
                    "make", "--no-print-directory", "-j8", "-C", str(root),
                    f"RIG_DIR={framework}",
                    f"MSHV_SOURCE={root / 'nonexistent kernel source'}", *goals,
                ], check=True, capture_output=True, text=True, timeout=20)
                archive = root / "target/initramfs.cpio.gz"
                self.assertTrue((root / "target/init").is_file())
                self.assertFalse((root / "target/contract.h").exists())
                self.assertFalse((root / "target/mshv").exists())
                expected = ["link"]
                if goals != ["init"]:
                    expected.append("pack")
                    self.assertIn(b"init\0", gzip.decompress(archive.read_bytes()))
                else:
                    self.assertFalse(archive.exists())
                self.assertEqual(events.read_text().splitlines(), expected)
