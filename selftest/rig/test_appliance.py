#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Generic suite API tests; no external suite or hypervisor is required."""

import contextlib
import gzip
import importlib.util
import io
import json
import os
from pathlib import Path
import shlex
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "lib/python"))
from rig import appliance, artifacts, execution, initramfs, reporting, vmm  # noqa: E402

IDENTITY = {"tag": "ex", "protocol_prefix": "EX"}


def output(verdict="PASS"):
    counts = {"PASS": "1 0 0 0", "FAIL": "0 1 0 0", "SKIP": "0 0 1 1",
              "XFAIL": "0 0 0 0 1 0", "XPASS": "0 0 0 0 0 1"}
    code = {"PASS": 0, "FAIL": 1, "SKIP": 2, "XFAIL": 0, "XPASS": 1}[verdict]
    return ("EX-BEGIN token example-v1\nEX-RUN token EX001\n"
            f"EX-RESULT token EX001 {verdict}\n"
            f"EX-SUMMARY token {counts[verdict]}\nEX-END token {code}\n")


def parse(text, selected=("EX001",)):
    return appliance.parse_results(text, selected, "token", "example-v1", "EX")


def write_policy(root, source):
    """Write policy.py with runner.py and launch.py entry points, then load it."""
    (root / "policy.py").write_text(source)
    prelude = ("import sys\n"
               f"sys.path[:0] = [{str(ROOT / 'lib/python')!r}, {str(root)!r}]\n"
               "from policy import create\n")
    (root / "runner.py").write_text(
        prelude + "from rig.appliance import main\nsys.exit(main(create()))\n")
    (root / "launch.py").write_text(
        prelude + "from rig.appliance import execute_main\nsys.exit(execute_main(create()))\n")
    spec = importlib.util.spec_from_file_location(f"policy_{id(root)}", root / "policy.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.create()


LAUNCH = ("    def build_command(self, args, selected, token):\n"
          "        return [sys.executable, str(Path(__file__).with_name('launch.py')), "
          "*self.launch_arguments(args, selected, token)]\n")


class ResultTests(unittest.TestCase):
    def test_listing_modes_skip_execution_requirements_and_reject_conflicts(self):
        suite = appliance.Appliance("example", "example-v1", Path("/missing/init"), None,
                                    **IDENTITY)
        for option in ("--list", "--list-tsv"):
            with self.subTest(option=option):
                args = appliance.parse_args(suite, [option])
                self.assertTrue(args.list)
                self.assertEqual(args.list_tsv, option == "--list-tsv")
                for extra in (["--build"], ["EX001"]):
                    with self.subTest(extra=extra), \
                         contextlib.redirect_stderr(io.StringIO()) as errors, \
                         self.assertRaises(SystemExit):
                        appliance.parse_args(suite, [option, *extra])
                    self.assertIn(option, errors.getvalue())
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            appliance.parse_args(suite, ["--list", "--list-tsv"])

    def test_pass_fail_and_unsupported(self):
        for verdict, status in (("PASS", 0), ("FAIL", 1), ("SKIP", 2),
                                ("XFAIL", 0), ("XPASS", 1)):
            with self.subTest(verdict=verdict):
                self.assertEqual(parse(output(verdict))["status"], status)

    def test_missing_prerequisite(self):
        text = ("EX-BEGIN token example-v1\nex-infra prerequisite missing\n"
                "EX-SUMMARY token 0 0 0 1\nEX-END token 2\n")
        self.assertEqual(parse(text)["status"], 2)

    def test_invalid_transcripts(self):
        valid = output()
        broken = [
            "", valid.replace("example-v1", "unreviewed"),
            valid.replace("token", "stale"), valid.replace("EX-END token 0\n", ""),
            valid.replace("EX-RUN token EX001\n", ""),
            valid.replace("EX-RESULT token EX001 PASS", "EX-RESULT token EX002 PASS"),
            valid.replace("1 0 0 0", "0 0 0 0"),
            valid.replace("EX-END token 0", "EX-END token 1"),
            valid + "EX-END token 0\n", valid.replace("EX-SUMMARY", "EX-UNKNOWN"),
            valid.replace("1 0 0 0", "-1 0 0 0"),
            valid.replace("EX-RESULT token EX001 PASS",
                          "EX-RESULT token EX001 PASS\nEX-RESULT token EX001 PASS"),
            output("SKIP").replace("0 0 1 1", "0 0 1 0").replace("token 2\n", "token 0\n"),
            output("XFAIL").replace("0 0 0 0 1 0", "0 0 0 0"),
            output("XPASS").replace("0 0 0 0 0 1", "0 0 0 0"),
            output("XPASS").replace("EX-END token 1", "EX-END token 0"),
        ]
        for text in broken:
            with self.subTest(text=text), self.assertRaises(RuntimeError):
                parse(text)
        with self.assertRaises(RuntimeError):
            parse(valid, ("EX001", "EX002"))

    def test_custom_protocol_prefix(self):
        result = appliance.parse_results(output().replace("EX-", "DEMO-"),
                                         ["EX001"], "token", "example-v1", "DEMO")
        self.assertEqual(result["status"], 0)

    def test_numeric_options(self):
        suite = appliance.Appliance("example", "example-v1", Path("init"), Path("archive"),
                                    **IDENTITY)
        for value in ("0", "-1", "nan", "inf"):
            with self.subTest(value=value), contextlib.redirect_stderr(io.StringIO()), \
                 self.assertRaises(SystemExit):
                appliance.parse_args(suite, ["--list", "--timeout", value])
        for value in ("0", "-1", "nan", "1.5"):
            with self.subTest(jobs=value), contextlib.redirect_stderr(io.StringIO()), \
                 self.assertRaises(SystemExit):
                appliance.parse_args(suite, ["--list", "--jobs", value])
        self.assertEqual(appliance.parse_args(suite, ["--list"]).jobs, 1)
        self.assertEqual(appliance.parse_args(suite, ["--list", "-j", "16"]).jobs, 16)
        for option in ("-c", "--console"):
            self.assertTrue(appliance.parse_args(suite, ["--list", option]).console)

    def test_catalog_validation(self):
        for text in ("", "EX001 missing-tab", "EX001\ta\nEX001\tb", "EX001\ta\nex001\tb",
                     "invalid id\ta",
                     "EX001\t", "EX001\ta\tb"):
            with self.subTest(text=text), \
                 patch.object(appliance, "executable", return_value="init"), \
                 patch.object(appliance.subprocess, "run",
                              return_value=subprocess.CompletedProcess([], 0, text)), \
                 self.assertRaises(RuntimeError):
                appliance.catalog("init")

    def test_catalog_preserves_optional_specification_fields(self):
        text = ("EX001\tregister values\t6.0b\t7.8\n"
                "EX002\tlegacy case\n")
        self.assertEqual(appliance.parse_catalog(text), {
            "EX001": "register values", "EX002": "legacy case"})
        self.assertEqual(appliance.parse_catalog(text, metadata=True), {
            "EX001": ("register values", "6.0b", "7.8"),
            "EX002": ("legacy case", "", "")})
        for invalid in (
                "EX001\tcase\tTLFS\t",
                "EX001\tcase\t\tInterface",
                "EX001\tcase\tTLFS\tInterface\textra"):
            with self.subTest(invalid=invalid), self.assertRaises(RuntimeError):
                appliance.parse_catalog(invalid)

    def test_invalid_policy_identity_is_rejected(self):
        for name, contract, tag, prefix in (
                ("", "example-v1", "ex", "EX"), ("example", "invalid contract", "ex", "EX"),
                ("example", "example-v1", "ex", "ex"), ("example", "example-v1", "EX", "EX"),
                ("example", "example-v1", "", "EX"), ("example", "example-v1", "ex", "")):
            with self.subTest(name=name, contract=contract, tag=tag, prefix=prefix), \
                 self.assertRaisesRegex(RuntimeError, "Invalid appliance"):
                appliance.Appliance(name, contract, Path("init"), Path("archive"),
                                    tag=tag, protocol_prefix=prefix)

    def test_policy_errors_during_execution_are_infrastructure(self):
        class Broken(appliance.Appliance):
            def list_tests(self, binary):
                raise RuntimeError("Catalog unavailable")

        policy = Broken("example", "example-v1", Path("init"), Path("archive"), **IDENTITY)
        with contextlib.redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(appliance.main(policy, ["--list"]), 2)
        self.assertIn("[INFRA] Catalog unavailable", errors.getvalue())


class SmbiosIdentityTests(unittest.TestCase):
    def test_run_id_is_split_at_the_firmware_string_limit(self):
        serial = "0123456789abcdef0123456789abcdef"
        self.assertEqual(appliance.smbios_identity(serial + "-1-ML0001", ["ML0001", "MR0001"],
                                                   "ex"),
                         vmm.SmbiosIdentity(serial, "ex:-1-ML0001", "ML0001+MR0001"))
        self.assertEqual(appliance.smbios_identity("token", ["EX001"], "ex"),
                         vmm.SmbiosIdentity("token", "ex:", "EX001"))
        self.assertEqual(appliance.smbios_identity("a" * 61, ["E" * 32], "ex").version,
                         "ex:" + "a" * 29)

    def test_invalid_run_ids_and_selections_are_rejected(self):
        for token, tests, message in (
                ("", ["ML001"], "Invalid run identifier"),
                ("invalid token", ["ML001"], "Invalid run identifier"),
                ("token,field", ["ML001"], "Invalid run identifier"),
                ("a" * 62, ["ML001"], "transport limit"),
                ("token", [], "test selection"), ("token", [""], "test selection"),
                ("token", ["M" * 33], "test selection"),
                ("token", ["ML001+MR001"], "test selection"),
                ("token", ["ML001\n"], "test selection")):
            with self.subTest(token=token, tests=tests), \
                 self.assertRaisesRegex(ValueError, message):
                appliance.smbios_identity(token, tests, "ex")


class KernelSelectionTests(unittest.TestCase):
    def test_default_and_override_reach_the_appliance_and_report(self):
        script = (
            "import sys\n"
            "print('Kernel: ' + sys.argv[1], flush=True)\n"
            f"print({output()!r}.replace('token', sys.argv[2]), end='')\n")

        class Example(appliance.Appliance):
            def build_command(self, args, selected, run_id):
                return [sys.executable, "-c", script, str(args.kernel), run_id]

        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            kernel, override, archive = (root / name for name in ("kernel", "override", "archive"))
            for path in (kernel, override, archive):
                path.write_bytes(path.name.encode())
            suite = Example("example", "example-v1", root / "init", archive, kernel=kernel,
                            **IDENTITY)
            for name, options, selected in (
                    ("default", [], kernel), ("override", ["--kernel", str(override)], override)):
                with self.subTest(name=name):
                    results = root / (name + "-results")
                    args = appliance.parse_args(suite, ["--output", str(results), *options])
                    self.assertEqual(args.kernel, selected)
                    with contextlib.redirect_stdout(io.StringIO()):
                        self.assertEqual(appliance.launch(suite, args, ["EX001"]), 0)
                    report = json.loads((results / "results.json").read_text())
                    self.assertEqual(report["kernel"], str(selected))
                    self.assertEqual(report["kernel_sha256"], artifacts.sha256(selected))
                    log = Path(report["runs"][0]["console"]).read_text()
                    self.assertIn("Kernel: " + str(selected), log)
                if name == "default":
                    kernel.unlink()

    def test_records_are_parsed_only_from_launcher_stdout(self):
        script = (
            "import sys\n"
            "sys.stderr.write('EX-BOOT diagnostic\\n')\n"
            "sys.stderr.flush()\n"
            f"print({output()!r}.replace('token', sys.argv[1]), end='')\n")

        class Example(appliance.Appliance):
            def build_command(self, args, selected, run_id):
                return [sys.executable, "-c", script, run_id]

        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            kernel = root / "kernel"
            kernel.write_bytes(b"kernel")
            suite = Example("example", "example-v1", root / "init", kernel, kernel=kernel,
                            **IDENTITY)
            args = appliance.parse_args(suite, ["--output", str(root / "results")])
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(appliance.launch(suite, args, ["EX001"]), 0)
            run = json.loads((root / "results/results.json").read_text())["runs"][0]
            self.assertNotIn("EX-BOOT", Path(run["console"]).read_text())
            self.assertEqual(Path(run["stderr"]).read_text(), "EX-BOOT diagnostic\n")

    def test_missing_or_empty_default_reports_build_hint_before_launch(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            archive = root / "archive"
            archive.write_bytes(b"archive")
            for name in ("missing", "empty"):
                with self.subTest(name=name):
                    kernel = root / name
                    if name == "empty":
                        kernel.touch()
                    suite = appliance.Appliance(
                        "example", "example-v1", root / "init", archive,
                        kernel=kernel, kernel_build_hint="Run make kernel.", **IDENTITY)
                    with patch.object(appliance, "catalog") as catalog, \
                         patch.object(appliance, "launch") as launch, \
                         patch.object(appliance.subprocess, "run") as run, \
                         contextlib.redirect_stderr(io.StringIO()) as errors, \
                         self.assertRaises(SystemExit) as exit:
                        appliance.main(suite, [])
                    self.assertEqual(exit.exception.code, 2)
                    self.assertIn(str(kernel), errors.getvalue())
                    self.assertIn("Run make kernel.", errors.getvalue())
                    catalog.assert_not_called()
                    launch.assert_not_called()
                    run.assert_not_called()
                    self.assertEqual(
                        appliance.parse_args(suite, ["--list"]).kernel, kernel)

    def test_invalid_explicit_kernel_is_not_replaced_by_the_default(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            image = root / "image"
            image.write_bytes(b"image")
            suite = appliance.Appliance(
                "example", "example-v1", root / "init", image, kernel=image,
                kernel_build_hint="Run make kernel.", **IDENTITY)
            for name in ("missing", "empty", "directory"):
                with self.subTest(name=name):
                    override = root / name
                    if name == "empty":
                        override.touch()
                    elif name == "directory":
                        override.mkdir()
                    with contextlib.redirect_stderr(io.StringIO()) as errors, \
                         self.assertRaises(SystemExit) as exit:
                        appliance.parse_args(suite, ["--kernel", str(override)])
                    self.assertEqual(exit.exception.code, 2)
                    self.assertIn(str(override), errors.getvalue())
                    self.assertNotIn("Run make kernel.", errors.getvalue())

    def test_kernel_defaults_preserve_explicit_kernel_and_control_requirements(self):
        with tempfile.TemporaryDirectory() as work:
            image = Path(work) / "image"
            image.write_bytes(b"image")
            for kernel, control, expected in (
                    (None, False, "--kernel"), (image, True, "--control")):
                with self.subTest(kernel=kernel, control=control):
                    suite = appliance.Appliance(
                        "example", "example-v1", image, image,
                        kernel=kernel, requires_control=control, **IDENTITY)
                    with contextlib.redirect_stderr(io.StringIO()) as errors, \
                         self.assertRaises(SystemExit) as exit:
                        appliance.parse_args(suite, [])
                    self.assertEqual(exit.exception.code, 2)
                    self.assertIn("execution requires " + expected, errors.getvalue())


class ExecutionTests(unittest.TestCase):
    def test_base_policy_has_no_execution_step(self):
        policy = appliance.Appliance("example", "example-v1", Path("init"), Path("archive"),
                                     **IDENTITY)
        with contextlib.redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(appliance.execute_main(policy, []), 2)
        self.assertIn("[INFRA]", errors.getvalue())

    def test_preparation_is_supervised_and_cannot_report_a_false_success(self):
        for mode in ("pass", "fail", "return", "timeout"):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as work:
                root = Path(work)
                image = root / "image"
                image.write_bytes(b"image")
                policy = write_policy(root, (
                    "import os, sys, time\n"
                    "from pathlib import Path\n"
                    "from rig.appliance import Appliance\n"
                    f"ROOT = Path({str(root)!r})\n"
                    "class Example(Appliance):\n"
                    + LAUNCH +
                    "    def launch_arguments(self, args, selected, token):\n"
                    f"        return [selected[0], token, {mode!r}, str(args.workspace)]\n"
                    "    def execute(self, argv):\n"
                    "        name, token, mode, workspace = argv\n"
                    "        (ROOT / 'pid').write_text(str(os.getpid()))\n"
                    "        (Path(workspace) / 'prepared').write_text(token)\n"
                    "        print('Preparing appliance', flush=True)\n"
                    "        if mode == 'fail': raise RuntimeError('Preparation failed')\n"
                    "        if mode == 'return': return\n"
                    "        if mode == 'timeout': time.sleep(10)\n"
                    f"        text = {output()!r}.replace('token', token)\n"
                    "        os.execvp(sys.executable, [sys.executable, '-c', "
                    "\"print(\" + repr(text) + \", end='')\"])\n"
                    "def create():\n"
                    f"    return Example('example', 'example-v1', "
                    f"{str(image)!r}, {str(image)!r}, tag='ex', protocol_prefix='EX')\n"))
                # Allow cold interpreter startup on slower hosts.
                args = appliance.parse_args(policy, [
                    "--kernel", str(image), "--console", "--timeout", "5",
                    "--output", str(root / "results")])
                with contextlib.redirect_stdout(io.StringIO()) as captured:
                    status = appliance.launch(policy, args, ["EX001"])
                self.assertEqual(status, 0 if mode == "pass" else 2, captured.getvalue())
                run = json.loads((root / "results/results.json").read_text())["runs"][0]
                self.assertEqual((Path(run["workspace"]) / "prepared").read_text(),
                                 run["run_id"])
                log = Path(run["console"]).read_text()
                errors = Path(run["stderr"]).read_text()
                self.assertIn("Preparing appliance", log)
                self.assertIn("Preparing appliance", captured.getvalue())
                if mode == "fail":
                    self.assertIn("[INFRA] Preparation failed", errors)
                elif mode == "return":
                    self.assertIn("returned without replacing the process", errors)
                elif mode == "timeout":
                    self.assertTrue(run["timed_out"])
                with self.assertRaises(ProcessLookupError):
                    os.kill(int((root / "pid").read_text()), 0)

    def test_preparation_runs_in_parallel_instead_of_blocking_command_construction(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            image = root / "image"
            image.write_bytes(b"image")
            policy = write_policy(root, (
                "import os, sys, time\n"
                "from pathlib import Path\n"
                "from rig.appliance import Appliance\n"
                "class Example(Appliance):\n"
                + LAUNCH +
                "    def launch_arguments(self, args, selected, token):\n"
                "        return [selected[0], token]\n"
                "    def execute(self, argv):\n"
                "        name, token = argv\n"
                f"        root = Path({str(root)!r})\n"
                "        (root / name).touch()\n"
                "        while not all((root / case).exists() for case in ('EX001', 'EX002')):\n"
                "            time.sleep(0.01)\n"
                f"        text = {output()!r}.replace('token', token).replace('EX001', name)\n"
                "        os.execvp(sys.executable, [sys.executable, '-c', "
                "\"print(\" + repr(text) + \", end='')\"])\n"
                "def create():\n"
                f"    return Example('example', 'example-v1', {str(image)!r}, {str(image)!r},\n"
                "                   tag='ex', protocol_prefix='EX')\n"))
            args = appliance.parse_args(policy, [
                "--kernel", str(image), "--jobs", "2", "--timeout", "2",
                "--output", str(root / "results")])
            with contextlib.redirect_stdout(io.StringIO()) as captured:
                status = appliance.launch(policy, args, ["EX001", "EX002"])
            self.assertEqual(status, 0, captured.getvalue())
            runs = json.loads((root / "results/results.json").read_text())["runs"]
            self.assertEqual([run["status"] for run in runs], [0, 0])


class ProcessCleanupTests(unittest.TestCase):
    def check_cleanup(self, mode, jobs):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            image = root / "image"
            image.write_bytes(b"image")
            binary = root / "init"
            binary.write_text(
                f"#!{sys.executable}\n"
                "print('EX001\\tfirst test\\nEX002\\tsecond test\\nEX003\\tthird test')\n")
            binary.chmod(0o755)
            write_policy(root, (
                "import json, os, signal, subprocess, sys\n"
                "from pathlib import Path\n"
                "from rig.appliance import Appliance\n"
                f"root = Path({str(root)!r})\n"
                f"mode = {mode!r}\n"
                "class Example(Appliance):\n"
                + LAUNCH +
                "    def launch_arguments(self, args, selected, token):\n"
                "        return [selected[0], token]\n"
                "    def execute(self, argv):\n"
                "        name, token = argv\n"
                "        child = subprocess.Popen([\n"
                "            sys.executable, '-c', 'import signal; signal.pause()'],\n"
                "            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,\n"
                "            stderr=subprocess.DEVNULL)\n"
                "        (root / (name + '.json')).write_text(json.dumps(\n"
                "            {'launcher': os.getpid(), 'child': child.pid}))\n"
                "        (root / (name + '.ready')).touch()\n"
                "        if mode in ('exit', 'shutdown'):\n"
                f"            text = {output()!r}.replace('token', token).replace('EX001', name)\n"
                "            if mode == 'exit':\n"
                "                os.execvp(sys.executable, [sys.executable, '-c',\n"
                "                    'print(' + repr(text) + ', end=\"\", flush=True)'])\n"
                "            print(text + 'ex-appliance-stop ' + token, flush=True)\n"
                "        signal.pause()\n"
                "def create():\n"
                "    return Example('example', 'example-v1', root / 'init', root / 'image',\n"
                "                   host_shutdown=mode == 'shutdown',\n"
                "                   tag='ex', protocol_prefix='EX')\n"))
            script = (
                "import ctypes, json, os, signal, subprocess, sys, time\n"
                "from pathlib import Path\n"
                "assert ctypes.CDLL(None, use_errno=True).prctl(36, 1, 0, 0, 0) == 0\n"
                f"root = Path({str(root)!r})\n"
                f"mode, jobs = {mode!r}, {jobs}\n"
                "interrupted = isinstance(mode, int)\n"
                "selected = ['EX001', 'EX002', 'EX003'] if interrupted else ['EX001', 'EX002']\n"
                "command = [sys.executable, str(root / 'runner.py'),\n"
                "           '--kernel', str(root / 'image'),\n"
                "           '--output', str(root / 'results'), '--jobs', str(jobs),\n"
                "           '--timeout', '2' if mode == 'timeout' else '10', *selected]\n"
                "runner = subprocess.Popen(command, stdout=subprocess.PIPE,\n"
                "                          stderr=subprocess.PIPE, text=True)\n"
                "try:\n"
                "    if interrupted:\n"
                "        deadline = time.monotonic() + 5\n"
                "        while len(list(root.glob('*.ready'))) < jobs:\n"
                "            assert time.monotonic() < deadline, 'Launchers did not start'\n"
                "            assert runner.poll() is None, 'Runner exited before interruption'\n"
                "            time.sleep(0.01)\n"
                "        runner.send_signal(mode)\n"
                "    stdout, stderr = runner.communicate(timeout=15)\n"
                "    expected = 2 if interrupted or mode == 'timeout' else 0\n"
                "    assert runner.returncode == expected, (runner.returncode, stdout, stderr)\n"
                "    report = json.loads((root / 'results/results.json').read_text())\n"
                "    assert report['status'] == expected, report\n"
                "    if interrupted:\n"
                "        assert report['interrupted'], report\n"
                "        assert len(report['runs']) == jobs, report\n"
                "        assert all(run['interrupted'] for run in report['runs']), report\n"
                "        assert not (root / 'EX003.ready').exists()\n"
                "    elif mode == 'timeout':\n"
                "        assert all(run['timed_out'] for run in report['runs']), report\n"
                "    elif mode == 'shutdown':\n"
                "        assert all(run['host_shutdown'] for run in report['runs']), report\n"
                "    for path in root.glob('*.json'):\n"
                "        pid = json.loads(path.read_text())['child']\n"
                "        deadline = time.monotonic() + 2\n"
                "        while True:\n"
                "            reaped, status = os.waitpid(pid, os.WNOHANG)\n"
                "            if reaped:\n"
                "                assert os.waitstatus_to_exitcode(status) == -signal.SIGKILL\n"
                "                break\n"
                "            assert time.monotonic() < deadline, 'Preparation child survived'\n"
                "            time.sleep(0.01)\n"
                "finally:\n"
                "    if runner.poll() is None:\n"
                "        runner.kill()\n"
                "    runner.communicate(timeout=5)\n"
                "    for path in root.glob('*.json'):\n"
                "        for pid in json.loads(path.read_text()).values():\n"
                "            try: os.kill(pid, signal.SIGKILL)\n"
                "            except ProcessLookupError: pass\n"
                "            try: os.waitpid(pid, 0)\n"
                "            except ChildProcessError: pass\n")
            result = subprocess.run(
                [sys.executable, "-c", script], capture_output=True, text=True, timeout=25)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_termination_signals_stop_and_report_serial_and_parallel_runs(self):
        for sig in (signal.SIGTERM, signal.SIGHUP):
            for jobs in (1, 2):
                with self.subTest(signal=sig, jobs=jobs):
                    self.check_cleanup(int(sig), jobs)

    def test_cleanup_stops_preparation_children_after_timeout_exit_and_host_shutdown(self):
        for mode in ("timeout", "exit", "shutdown"):
            for jobs in (1, 2):
                with self.subTest(mode=mode, jobs=jobs):
                    self.check_cleanup(mode, jobs)


class WorkspaceTests(unittest.TestCase):
    def test_workspace_is_under_the_default_or_explicit_diagnostics_directory(self):
        script = (
            "import sys\n"
            "from pathlib import Path\n"
            "workspace, token = sys.argv[1:]\n"
            "(Path(workspace) / 'artifact').write_text(token)\n"
            f"print({output()!r}.replace('token', token), end='')\n")

        class Example(appliance.Appliance):
            def build_command(self, args, selected, run_id):
                return [sys.executable, "-c", script, str(args.workspace), run_id]

        for explicit in (False, True):
            with self.subTest(explicit=explicit), tempfile.TemporaryDirectory() as work:
                root = Path(work)
                image = root / "image"
                image.write_bytes(b"image")
                suite = Example("example", "example-v1", root / "init", image, **IDENTITY)
                options = ["--output", str(root / "custom diagnostics")] if explicit else []
                args = appliance.parse_args(suite, ["--kernel", str(image), *options])
                with contextlib.redirect_stdout(io.StringIO()):
                    self.assertEqual(appliance.launch(suite, args, ["EX001"]), 0)
                directory = (root / "custom diagnostics" if explicit else
                             next((root / "results").iterdir()))
                run = json.loads((directory / "results.json").read_text())["runs"][0]
                workspace = directory / "artifacts/1-EX001"
                self.assertEqual(Path(run["workspace"]), workspace)
                self.assertEqual((workspace / "artifact").read_text(), run["run_id"])
                self.assertEqual(Path(run["console"]).parent, directory)
                self.assertFalse(hasattr(args, "workspace"))
                self.assertEqual(image.read_bytes(), b"image")

    def test_workspace_creation_failure_is_reported_without_launching(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            image = root / "image"
            image.write_bytes(b"image")
            directory = root / "results"
            workspace = directory / "artifacts/1-EX001"
            suite = appliance.Appliance("example", "example-v1", root / "init", image, **IDENTITY)
            args = appliance.parse_args(suite, [
                "--kernel", str(image), "--output", str(directory)])
            mkdir = Path.mkdir

            def create_directory(path, *args, **kwargs):
                if path == workspace:
                    raise PermissionError("Workspace is not writable")
                return mkdir(path, *args, **kwargs)

            with patch.object(Path, "mkdir", create_directory), \
                 patch.object(suite, "build_command") as build, \
                 patch.object(appliance.subprocess, "Popen") as popen, \
                 contextlib.redirect_stdout(io.StringIO()) as captured:
                self.assertEqual(appliance.launch(suite, args, ["EX001"]), 2)
            build.assert_not_called()
            popen.assert_not_called()
            run = json.loads((directory / "results.json").read_text())["runs"][0]
            self.assertEqual(run["workspace"], str(workspace))
            self.assertIn("Workspace is not writable", run["error"])
            self.assertIn("Workspace is not writable", captured.getvalue())


class SourceCatalogTests(unittest.TestCase):
    def test_expected_failure_registration_preserves_source_metadata(self):
        with tempfile.TemporaryDirectory() as work:
            source = Path(work) / "expected.c"
            source.write_text(
                'EX_REGISTER_TEST_SPEC_XFAIL(registry, EX003, first, '
                '"expected failure", "Example 1.0", "2.3");\n')
            self.assertEqual(appliance.source_catalog(
                [source], "EX_REGISTER_TEST_SPEC", metadata=True),
                {"EX003": ("expected failure", "Example 1.0", "2.3")})

    def test_source_listing_is_padded_and_tsv_preserves_complete_fields(self):
        tests = {
            "TL0001": ("x" * 150, "6.0b", "7.8"),
            "ML0001": ("Linux UAPI", "", ""),
        }

        class Example(appliance.Appliance):
            def list_tests(self, binary):
                return tests

        suite = Example("example", "example-v1", Path("/missing/init"), None, **IDENTITY)
        with patch.object(appliance.reporting, "terminal_width", return_value=140) as width, \
             contextlib.redirect_stdout(io.StringIO()) as captured:
            self.assertEqual(appliance.main(suite, ["--list"]), 0)
        width.assert_called_once_with(sys.stderr)
        self.assertEqual(captured.getvalue().splitlines(), [
            f"TL0001 {'x' * 119}~ {'6.0b':<4} {'7.8':<7}",
            f"ML0001 {'Linux UAPI':<120} {'':<4} {'':<7}",
        ])
        with patch.object(appliance.reporting, "terminal_width") as width, \
             contextlib.redirect_stdout(io.StringIO()) as captured:
            self.assertEqual(appliance.main(suite, ["--list-tsv"]), 0)
        width.assert_not_called()
        self.assertEqual(captured.getvalue(),
                         f"TL0001\t{'x' * 150}\t6.0b\t7.8\nML0001\tLinux UAPI\t\t\n")

    def test_named_specification_version_uses_the_declared_release(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            header, source = root / "spec.h", root / "case.c"
            header.write_text(
                '/* #define TLFS_SPEC_V6_0B "wrong" */\n'
                '#define TLFS_SPEC_V6_0B "6.0b"\n')
            source.write_text(
                'REGISTER_CASE(EX001, first, "register values", TLFS_SPEC_V6_0B, "7.8");\n')
            self.assertEqual(appliance.source_catalog(
                [source], "REGISTER_CASE", metadata=True, definitions=[header]),
                {"EX001": ("register values", "6.0b", "7.8")})
            self.assertEqual(appliance.source_catalog(
                [source], "REGISTER_CASE", definitions=[header]),
                {"EX001": "register values"})
            with self.assertRaisesRegex(RuntimeError, "specification constant"):
                appliance.source_catalog([source], "REGISTER_CASE", metadata=True)
            header.write_text(
                '#define TLFS_SPEC_V6_0B "6.0b"\n'
                '#define TLFS_SPEC_V6_0B "5.0c"\n')
            with self.assertRaisesRegex(RuntimeError, "Conflicting specification constant"):
                appliance.source_catalog(
                    [source], "REGISTER_CASE", metadata=True, definitions=[header])

    def test_source_ids_and_descriptions_without_building(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            first, second = root / "first.c", root / "second.c"
            first.write_text(
                '/*\nREGISTER_CASE(EX999, ignored, "commented out");\n*/\n'
                '// REGISTER_CASE(EX998, ignored, "also ignored");\n'
                'REGISTER_CASE(EX002, second, "second \\"quoted\\" case");\n')
            second.write_text('REGISTER_CASE(EX001, first, "see https://example.org");\n')
            self.assertEqual(appliance.source_catalog([first, second], "REGISTER_CASE"), {
                "EX001": "see https://example.org",
                "EX002": 'second "quoted" case',
            })
            second.write_text('EX_REGISTER_TEST(registry, EX003, third, "third case");\n')
            self.assertEqual(appliance.source_catalog([second], "EX_REGISTER_TEST"),
                             {"EX003": "third case"})

    def test_literal_specification_fields_match_compiled_catalogs(self):
        with tempfile.TemporaryDirectory() as work:
            source = Path(work) / "case.c"
            source.write_text(
                'REGISTER_CASE(EX001, first, "register values",\n'
                '              "6.0b", "7.8");\n'
                'REGISTER_CASE(EX002, second, "legacy case");\n'
                'REGISTER_CASE(EX003, third, "no specification", "", "");\n')
            expected = {
                "EX001": ("register values", "6.0b", "7.8"),
                "EX002": ("legacy case", "", ""),
                "EX003": ("no specification", "", "")}
            self.assertEqual(
                appliance.source_catalog([source], "REGISTER_CASE", metadata=True), expected)
            self.assertEqual(appliance.source_catalog([source], "REGISTER_CASE"), {
                name: info[0] for name, info in expected.items()})
            source.write_text(
                'EX_REGISTER_TEST_SPEC(registry, EX001, first, "register values",\n'
                '                      "6.0b", "7.8");\n')
            self.assertEqual(appliance.source_catalog(
                [source], "EX_REGISTER_TEST_SPEC", metadata=True), {"EX001": expected["EX001"]})

    def test_empty_duplicate_and_nonliteral_registrations_are_errors(self):
        with tempfile.TemporaryDirectory() as work:
            source = Path(work) / "case.c"
            for text in (
                    "", '/* REGISTER_CASE(EX001, first, "disabled"); */',
                    'REGISTER_CASE(EX001, first, DESCRIPTION);',
                    'REGISTER_CASE(EX001, first, "");',
                    'REGISTER_CASE(EX001, first, "one" "two");',
                    'REGISTER_CASE(EX001, first, "bad\\nline");',
                    'REGISTER_CASE(EX001, first, "one");\n'
                    'REGISTER_CASE(EX001, second, "two");'):
                source.write_text(text)
                with self.subTest(text=text), self.assertRaises(RuntimeError):
                    appliance.source_catalog([source], "REGISTER_CASE")
            with self.assertRaises(RuntimeError):
                appliance.source_catalog([], "REGISTER_CASE")

    def test_cli_source_listing_needs_no_executable_but_execution_still_does(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            source = root / "case.c"
            source.write_text('REGISTER_CASE(EX001, first, "first source case");\n')
            image = root / "image"
            image.write_bytes(b"image")

            class SourceSuite(appliance.Appliance):
                def list_tests(self, binary):
                    return appliance.source_catalog([source], "REGISTER_CASE")

                def preflight(self, args):
                    raise AssertionError("Source listing must not run host preflight")

            suite = SourceSuite("example", "example-v1", root / "missing-init", image, **IDENTITY)
            stdout, stderr = io.StringIO(), io.StringIO()
            with patch.object(appliance.subprocess, "run") as run, \
                 contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
                self.assertEqual(appliance.main(suite, [
                    "--binary", str(root / "missing-init"), "--list-tsv"]), 0)
                self.assertEqual(stdout.getvalue(), "EX001\tfirst source case\t\t\n")
                self.assertEqual(stderr.getvalue(), "")
                self.assertEqual(appliance.main(suite, [
                    "--kernel", str(image), "EX001"]), 2)
                self.assertIn("Executable not found", stderr.getvalue())
                run.assert_not_called()


class PackageLocationTests(unittest.TestCase):
    def setUp(self):
        self.environment = os.environ.copy()
        self.environment.pop("PYTHONPATH", None)

    def test_consumer_entry_point_runs_from_another_directory(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work) / "consumer"
            root.mkdir()
            write_policy(root, (
                "from rig.appliance import Appliance\n"
                "class Example(Appliance):\n"
                "    def list_tests(self, binary):\n"
                "        return {'EX001': 'Source case'}\n"
                "def create():\n"
                "    return Example('example', 'example-v1', '/missing/init',\n"
                "                   '/missing/archive', tag='ex', protocol_prefix='EX')\n"))
            result = subprocess.run(
                [sys.executable, str(root / "runner.py"), "--list-tsv"], cwd=work,
                env=self.environment, capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, "EX001\tSource case\t\t\n")

    def test_packager_runs_from_another_directory_without_pythonpath(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            elf = bytearray(64)
            elf[:6] = b"\x7fELF\x02\x01"
            struct.pack_into("<HH", elf, 54, 56, 0)
            (root / "init").write_bytes(elf)
            result = subprocess.run(
                [sys.executable, str(ROOT / "lib/python/rig/initramfs.py"),
                 "--init", "init", "--output", "archive.cpio.gz"],
                cwd=work, env=self.environment, capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual((root / "archive.cpio.gz").read_bytes(), initramfs.archive(elf))


class PackageTests(unittest.TestCase):
    @staticmethod
    def static_elf():
        elf = bytearray(64)
        elf[:6] = b"\x7fELF\x02\x01"
        struct.pack_into("<HH", elf, 54, 56, 0)
        return bytes(elf)

    def test_static_elf_and_reproducible_archive(self):
        elf = self.static_elf()
        packed = initramfs.archive(elf)
        self.assertEqual(packed, initramfs.archive(elf))
        data = gzip.decompress(packed)
        fast = initramfs.archive(elf, compresslevel=1)
        self.assertEqual(fast, gzip.compress(data, compresslevel=1, mtime=0))
        self.assertEqual(fast, initramfs.archive(elf, compresslevel=1))
        offset = 0
        entries = {}
        while offset < len(data):
            self.assertEqual(data[offset:offset + 6], b"070701")
            fields = [int(data[offset + 6 + i * 8:offset + 14 + i * 8], 16)
                      for i in range(13)]
            self.assertEqual(fields[2:4], [0, 0])
            self.assertEqual(fields[5], 0)
            offset += 110
            name = data[offset:offset + fields[11] - 1].decode()
            offset = (offset + fields[11] + 3) & ~3
            entries[name] = (fields[1], data[offset:offset + fields[6]])
            offset = (offset + fields[6] + 3) & ~3
        self.assertEqual(set(entries), {".", "dev", "proc", "sys", "init", "TRAILER!!!"})
        self.assertEqual(entries["init"], (0o100755, elf))
        for name in (".", "dev", "proc", "sys"):
            self.assertEqual(entries[name], (0o40755, b""))

    def test_strip_uses_a_temporary_copy_and_accepts_command_arguments(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            source = root / "host init"
            original = self.static_elf() + b"debug"
            source.write_bytes(original)
            source.chmod(0o751)
            before = source.stat()
            output = root / "archive/initramfs.cpio.gz"
            command = shlex.join([
                sys.executable, "-c",
                "from pathlib import Path; import sys; "
                "path = Path(sys.argv[-1]); path.write_bytes(path.read_bytes()[:-5])"])
            initramfs.build(source, output, strip=command, compresslevel=1)
            self.assertEqual(output.read_bytes(),
                             initramfs.archive(self.static_elf(), compresslevel=1))
            self.assertEqual(source.read_bytes(), original)
            self.assertEqual(source.stat().st_mode, before.st_mode)
            self.assertEqual(source.stat().st_mtime_ns, before.st_mtime_ns)

    def test_invalid_strip_command_does_not_replace_an_existing_archive(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            source = root / "init"
            source.write_bytes(self.static_elf())
            output = root / "archive.cpio.gz"
            output.write_bytes(b"previous archive")
            for command, error in (("", ValueError),
                                   (str(root / "missing-strip"), FileNotFoundError)):
                with self.subTest(command=command), self.assertRaises(error):
                    initramfs.build(source, output, strip=command)
                self.assertEqual(output.read_bytes(), b"previous archive")
                self.assertEqual(source.read_bytes(), self.static_elf())

    def test_strip_failure_is_reported_by_the_cli_and_cleans_up(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            source = root / "init"
            source.write_bytes(self.static_elf())
            output = root / "archive.cpio.gz"
            output.write_bytes(b"previous archive")
            command = shlex.join([sys.executable, "-c", "raise SystemExit(7)"])
            result = subprocess.run([
                sys.executable, str(ROOT / "lib/python/rig/initramfs.py"),
                "--init", str(source), "--output", str(output), "--strip", command,
            ], env=dict(os.environ, TMPDIR=work), capture_output=True,
                text=True, timeout=20)
            self.assertEqual(result.returncode, 2)
            self.assertIn("exit status 7", result.stderr)
            self.assertEqual(output.read_bytes(), b"previous archive")
            self.assertEqual(source.read_bytes(), self.static_elf())
            self.assertEqual(set(root.iterdir()), {source, output})

    def test_reject_dynamic_or_invalid_init(self):
        elf = bytearray(120)
        elf[:6] = b"\x7fELF\x02\x01"
        struct.pack_into("<Q", elf, 32, 64)
        struct.pack_into("<HH", elf, 54, 56, 1)
        struct.pack_into("<I", elf, 64, 3)
        for value in (b"not ELF", elf, elf[:70]):
            with self.subTest(value=value), self.assertRaises(ValueError):
                initramfs.archive(value)


class HostShutdownTests(unittest.TestCase):
    def test_validated_completion_and_failure_paths(self):
        for mode in ("PASS", "FAIL", "invalid", "missing", "stale", "duplicate",
                     "panic", "exit", "crash"):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as work:
                root = Path(work)
                image = root / "image"
                image.write_bytes(b"image")
                transcript = output("FAIL" if mode == "FAIL" else "PASS")
                if mode == "invalid":
                    transcript = transcript.replace("EX-END token 0\n", "")
                marker = "ex-appliance-stop token\n"
                if mode in ("missing", "exit"):
                    marker = ""
                elif mode == "stale":
                    marker = "ex-appliance-stop stale\n"
                elif mode == "duplicate":
                    marker *= 2
                elif mode == "panic":
                    marker += "Kernel panic - not syncing: Fatal exception\n"
                script = (
                    "import signal, sys\n"
                    f"print(({transcript + marker!r}).replace('token', sys.argv[1]), "
                    "end='', flush=True)\n"
                    + ("sys.exit(3)\n" if mode == "crash" else
                       "sys.exit(0)\n" if mode == "exit" else "signal.pause()\n")
                )

                class ExampleSuite(appliance.Appliance):
                    def build_command(self, args, selected, token):
                        return [sys.executable, "-u", "-c", script, token]

                suite = ExampleSuite("example", "example-v1", root / "init", image,
                                     host_shutdown=True, **IDENTITY)
                args = appliance.parse_args(suite, [
                    "--kernel", str(image), "--timeout", "1",
                    "--output", str(root / "results")])
                with contextlib.redirect_stdout(io.StringIO()), \
                     contextlib.redirect_stderr(io.StringIO()):
                    status = appliance.launch(suite, args, ["EX001"])
                expected = 0 if mode == "PASS" else 1 if mode == "FAIL" else 2
                self.assertEqual(status, expected)
                run = json.loads((root / "results/results.json").read_text())["runs"][0]
                self.assertEqual(run.get("host_shutdown", False), mode in ("PASS", "FAIL"))
                if mode in ("missing", "stale"):
                    self.assertTrue(run["timed_out"])
                elif mode == "panic":
                    self.assertIn("kernel panic", run["error"])


class ConsoleExecutionTests(unittest.TestCase):
    def test_live_output_precedes_exit_and_console_runs_serially(self):
        for host in (False, True):
            for tty in (False, True):
                with self.subTest(host=host, tty=tty), tempfile.TemporaryDirectory() as work:
                    root = Path(work)
                    image = root / "image"
                    image.write_bytes(b"image")
                    seen = set()
                    boots = []
                    case = self

                    class LiveOutput(io.StringIO):
                        def isatty(self):
                            return tty

                        def write(self, text):
                            count = super().write(text)
                            for line in self.getvalue().splitlines():
                                if line.startswith("LIVE "):
                                    token = line.split(" ", 1)[1]
                                    if token not in seen:
                                        case.assertFalse((root / f"done-{token}").exists())
                                        seen.add(token)
                                        (root / f"release-{token}").touch()
                            return count

                    script = (
                        "import signal, sys, time\n"
                        "from pathlib import Path\n"
                        f"root = Path({str(root)!r})\n"
                        "name, token = sys.argv[1:]\n"
                        "print('LIVE ' + token, flush=True)\n"
                        "while not (root / f'release-{token}').exists(): time.sleep(0.01)\n"
                        "(root / f'done-{token}').touch()\n"
                        f"print({output()!r}.replace('token', token).replace('EX001', name), "
                        "end='', flush=True)\n"
                        + ("print('ex-appliance-stop ' + token, flush=True)\n"
                           "signal.pause()\n" if host else "")
                    )

                    class ExampleSuite(appliance.Appliance):
                        def build_command(self, args, selected, token):
                            case.assertEqual(len(list(root.glob("done-*"))), len(boots))
                            boots.append(selected[0])
                            return [sys.executable, "-u", "-c", script, selected[0], token]

                    suite = ExampleSuite("example", "example-v1", root / "init", image,
                                         host_shutdown=host, **IDENTITY)
                    args = appliance.parse_args(suite, [
                        "--kernel", str(image), "--console", "--jobs", "16",
                        "--timeout", "2", "--output", str(root / "results")])
                    captured = LiveOutput()
                    with contextlib.redirect_stdout(captured):
                        status = appliance.launch(suite, args, ["EX001", "EX002"])
                    self.assertEqual(status, 0, captured.getvalue())
                    self.assertEqual(boots, ["EX001", "EX002"])
                    self.assertEqual(len(seen), 2)
                    report = json.loads((root / "results/results.json").read_text())
                    self.assertEqual(report["jobs"], 1)
                    self.assertEqual(len(report["runs"]), 2)
                    for run in report["runs"]:
                        log = Path(run["console"]).read_text()
                        self.assertIn("LIVE " + run["run_id"], log)
                        self.assertIn("EX-END " + run["run_id"] + " 0", log)
                        self.assertEqual(run.get("host_shutdown", False), host)
                    self.assertNotIn("[PASS]", captured.getvalue())
                    self.assertNotIn("\r\033[K", captured.getvalue())
                    self.assertIn("2/2 tests passed", captured.getvalue())

    def test_timeout_retains_output_recovers_and_continues(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            image = root / "image"
            image.write_bytes(b"image")
            script = (
                "import os, sys, time\n"
                "from pathlib import Path\n"
                "name, token = sys.argv[1:]\n"
                f"(Path({str(root)!r}) / name).write_text(str(os.getpid()))\n"
                "print('Starting ' + name, flush=True)\n"
                "if name == 'EX001': time.sleep(10)\n"
                f"print({output()!r}.replace('token', token).replace('EX001', name), "
                "end='', flush=True)\n"
            )

            class ExampleSuite(appliance.Appliance):
                def build_command(self, args, selected, token):
                    return [sys.executable, "-u", "-c", script, selected[0], token]

            suite = ExampleSuite("example", "example-v1", root / "init", image, **IDENTITY)
            args = appliance.parse_args(suite, [
                "--kernel", str(image), "-c", "--timeout", "0.5",
                "--control", sys.executable, "--output", str(root / "results")])
            captured = io.StringIO()
            with patch.object(appliance, "control") as control, \
                 contextlib.redirect_stdout(captured):
                status = appliance.launch(suite, args, ["EX001", "EX002"])
            self.assertEqual(status, 2)
            report = json.loads((root / "results/results.json").read_text())
            self.assertEqual([run["status"] for run in report["runs"]], [2, 0])
            self.assertTrue(report["runs"][0]["timed_out"])
            self.assertIn("Starting EX001", captured.getvalue())
            self.assertIn("1/2 tests passed", captured.getvalue())
            self.assertEqual(Path(report["runs"][0]["console"]).read_text(), "Starting EX001\n")
            self.assertEqual([call.args[1] for call in control.call_args_list],
                             ["arm", "recover", "disarm", "arm", "disarm"])
            with self.assertRaises(ProcessLookupError):
                os.kill(int((root / "EX001").read_text()), 0)

    def test_interrupt_retains_output_reaps_launcher_and_stops_new_boots(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            image = root / "image"
            image.write_bytes(b"image")
            script = (
                "import os, signal\n"
                "from pathlib import Path\n"
                f"Path({str(root / 'pid')!r}).write_text(str(os.getpid()))\n"
                "print('Interrupt here', flush=True)\n"
                "signal.pause()\n"
            )
            boots = []

            class InterruptOutput(io.StringIO):
                interrupted = False

                def write(self, text):
                    count = super().write(text)
                    if "Interrupt here" in text and not self.interrupted:
                        self.interrupted = True
                        raise KeyboardInterrupt
                    return count

            class ExampleSuite(appliance.Appliance):
                def build_command(self, args, selected, token):
                    boots.append(selected[0])
                    return [sys.executable, "-u", "-c", script]

            suite = ExampleSuite("example", "example-v1", root / "init", image, **IDENTITY)
            args = appliance.parse_args(suite, [
                "--kernel", str(image), "--console", "--jobs", "16",
                "--timeout", "2", "--control", sys.executable,
                "--output", str(root / "results")])
            with patch.object(appliance, "control") as control, \
                 contextlib.redirect_stdout(InterruptOutput()) as captured:
                status = appliance.launch(suite, args, ["EX001", "EX002"])
            self.assertEqual(status, 2)
            self.assertEqual(boots, ["EX001"])
            report = json.loads((root / "results/results.json").read_text())
            self.assertTrue(report["interrupted"])
            self.assertTrue(report["runs"][0]["interrupted"])
            self.assertIn("Interrupted.", captured.getvalue())
            self.assertEqual(Path(report["runs"][0]["console"]).read_text(), "Interrupt here\n")
            self.assertEqual([call.args[1] for call in control.call_args_list],
                             ["arm", "recover", "disarm"])
            with self.assertRaises(ProcessLookupError):
                os.kill(int((root / "pid").read_text()), 0)

    def test_host_shutdown_failures_remain_failures_during_streaming(self):
        for mode in ("FAIL", "duplicate", "missing"):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as work:
                root = Path(work)
                image = root / "image"
                image.write_bytes(b"image")
                transcript = output("FAIL" if mode == "FAIL" else "PASS")
                marker = "ex-appliance-stop token\n"
                marker = "" if mode == "missing" else marker * (2 if mode == "duplicate" else 1)
                script = (
                    "import signal, sys\n"
                    f"print({transcript + marker!r}.replace('token', sys.argv[1]), "
                    "end='', flush=True)\n"
                    "signal.pause()\n"
                )

                class ExampleSuite(appliance.Appliance):
                    def build_command(self, args, selected, token):
                        return [sys.executable, "-u", "-c", script, token]

                suite = ExampleSuite("example", "example-v1", root / "init", image,
                                     host_shutdown=True, **IDENTITY)
                args = appliance.parse_args(suite, [
                    "--kernel", str(image), "--console", "--timeout", "0.5",
                    "--output", str(root / "results")])
                with contextlib.redirect_stdout(io.StringIO()):
                    status = appliance.launch(suite, args, ["EX001"])
                self.assertEqual(status, 1 if mode == "FAIL" else 2)
                report = json.loads((root / "results/results.json").read_text())
                run = report["runs"][0]
                self.assertEqual(run.get("host_shutdown", False), mode == "FAIL")
                if mode == "missing":
                    self.assertTrue(run["timed_out"])
                elif mode == "duplicate":
                    self.assertIn("Duplicate host shutdown marker", run["error"])

    def test_console_close_failure_is_infrastructure_and_stops_new_boots(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            image = root / "image"
            image.write_bytes(b"image")
            boots = []

            class BrokenFollower(appliance.FileFollower):
                def close(self):
                    super().close()
                    raise OSError("Console flush failed")

            class ExampleSuite(appliance.Appliance):
                def build_command(self, args, selected, token):
                    boots.append(selected[0])
                    script = f"print({output()!r}.replace('token', {token!r}), end='')"
                    return [sys.executable, "-u", "-c", script]

            suite = ExampleSuite("example", "example-v1", root / "init", image, **IDENTITY)
            args = appliance.parse_args(suite, [
                "--kernel", str(image), "--console", "--control", sys.executable,
                "--output", str(root / "results")])
            with patch.object(appliance, "FileFollower", BrokenFollower), \
                 patch.object(appliance, "control") as control, \
                 contextlib.redirect_stdout(io.StringIO()) as captured:
                status = appliance.launch(suite, args, ["EX001", "EX002"])
            self.assertEqual(status, 2)
            self.assertEqual(boots, ["EX001"])
            report = json.loads((root / "results/results.json").read_text())
            self.assertEqual(report["runs"][0]["console_error"], "Console flush failed")
            self.assertIn("Console flush failed", captured.getvalue())
            self.assertEqual([call.args[1] for call in control.call_args_list],
                             ["arm", "recover", "disarm"])


class ParallelTests(unittest.TestCase):
    def test_parallel_progress_matches_virtio_and_reports_each_completion_immediately(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            image = root / "image"
            image.write_bytes(b"image")
            script = (
                "import sys, time\n"
                "from pathlib import Path\n"
                f"root = Path({str(root)!r})\n"
                "name, token = sys.argv[1:]\n"
                "(root / name).touch()\n"
                "while not all((root / case).exists() for case in ('EX001', 'EX002')):\n"
                "    time.sleep(0.01)\n"
                "if name == 'EX002':\n"
                "    while not (root / 'release').exists(): time.sleep(0.01)\n"
                "(root / f'done-{name}').touch()\n"
                f"print({output()!r}.replace('token', token).replace('EX001', name), "
                "end='', flush=True)\n"
            )

            class ExampleSuite(appliance.Appliance):
                def build_command(self, args, selected, token):
                    return [sys.executable, "-u", "-c", script, selected[0], token]

            class ProgressOutput(io.StringIO):
                released = False

                def __init__(self):
                    super().__init__()
                    self.frames = []

                def isatty(self):
                    return True

                def write(self, text):
                    count = super().write(text)
                    if text.startswith("\r\033[K") and text != "\r\033[K":
                        self.frames.append(text)
                    if "[PASS]" in text and "EX001" in text:
                        self.released = not (root / "done-EX002").exists()
                        (root / "release").touch()
                    return count

            suite = ExampleSuite("example", "example-v1", root / "init", image, **IDENTITY)
            args = appliance.parse_args(suite, [
                "--kernel", str(image), "--jobs", "16", "--timeout", "3",
                "--output", str(root / "results")])
            captured = ProgressOutput()
            with contextlib.redirect_stdout(captured):
                status = appliance.launch(suite, args, ["EX001", "EX002"])
            self.assertTrue(captured.released, captured.getvalue())
            self.assertEqual(status, 0, captured.getvalue())
            self.assertEqual(captured.frames, [
                reporting.format_progress({}, 0, 2, "starting..."),
                reporting.format_progress({"PASS": 1}, 1, 2),
                reporting.format_progress({"PASS": 2}, 2, 2),
            ])
            self.assertIn("2/2 tests passed", captured.getvalue())
            self.assertEqual(captured.getvalue().count("[PASS]"), 2)

    def test_interruption_cleans_up_active_vms_and_stops_new_boots(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            image = root / "image"
            image.write_bytes(b"image")
            script = (
                "import os, signal, sys\n"
                "from pathlib import Path\n"
                f"(Path({str(root)!r}) / sys.argv[1]).write_text(str(os.getpid()))\n"
                "signal.pause()\n"
            )

            class ExampleSuite(appliance.Appliance):
                def build_command(self, args, selected, token):
                    return [sys.executable, "-u", "-c", script, selected[0]]

            suite = ExampleSuite("example", "example-v1", root / "init", image, **IDENTITY)
            args = appliance.parse_args(suite, [
                "--kernel", str(image), "--jobs", "2", "--timeout", "5",
                "--output", str(root / "results")])
            original_wait = execution.wait
            interrupted = False

            def interrupt_once(*args, **kwargs):
                nonlocal interrupted
                if not interrupted:
                    deadline = time.monotonic() + 4
                    while not all((root / name).exists() for name in ("EX001", "EX002")):
                        if time.monotonic() >= deadline:
                            self.fail("Parallel launchers did not start")
                        time.sleep(0.01)
                    interrupted = True
                    raise KeyboardInterrupt
                return original_wait(*args, **kwargs)

            with patch.object(execution, "wait", side_effect=interrupt_once), \
                 contextlib.redirect_stdout(io.StringIO()), \
                 contextlib.redirect_stderr(io.StringIO()):
                status = appliance.launch(suite, args, ["EX001", "EX002", "EX003"])
            self.assertEqual(status, 2)
            self.assertFalse((root / "EX003").exists())
            report = json.loads((root / "results/results.json").read_text())
            self.assertTrue(report["interrupted"])
            self.assertEqual(len(report["runs"]), 2)
            for run in report["runs"]:
                self.assertTrue(run["interrupted"])
                pid = int((root / run["test"]).read_text())
                with self.assertRaises(ProcessLookupError):
                    os.kill(pid, 0)

    def test_timeout_does_not_block_later_parallel_boots(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            image = root / "image"
            image.write_bytes(b"image")
            script = (
                "import sys, time\n"
                "name, token = sys.argv[1:]\n"
                "if name == 'EX001': time.sleep(5)\n"
                f"print({output()!r}.replace('token', token).replace('EX001', name), "
                "end='', flush=True)\n"
            )

            class ExampleSuite(appliance.Appliance):
                def build_command(self, args, selected, token):
                    return [sys.executable, "-u", "-c", script, selected[0], token]

            suite = ExampleSuite("example", "example-v1", root / "init", image, **IDENTITY)
            args = appliance.parse_args(suite, [
                "--kernel", str(image), "--jobs", "2", "--timeout", "1",
                "--output", str(root / "results")])
            with contextlib.redirect_stdout(io.StringIO()), \
                 contextlib.redirect_stderr(io.StringIO()):
                status = appliance.launch(suite, args, ["EX001", "EX002", "EX003"])
            self.assertEqual(status, 2)
            runs = json.loads((root / "results/results.json").read_text())["runs"]
            self.assertTrue(runs[0]["timed_out"])
            self.assertEqual([run["status"] for run in runs], [2, 0, 0])

    def test_concurrent_boot_limit_repeats_and_failure_aggregation(self):
        for jobs in (2, 16):
            with self.subTest(jobs=jobs), tempfile.TemporaryDirectory() as work:
                root = Path(work)
                image = root / "image"
                image.write_bytes(b"image")
                script = (
                    "import json, signal, sys, time\n"
                    "from pathlib import Path\n"
                    f"root = Path({str(root)!r})\n"
                    "name, token, workspace = sys.argv[1:]\n"
                    "iteration = int(token.rsplit('-', 2)[1]) - 1\n"
                    "index = iteration * 4 + int(name[2:]) - 1\n"
                    f"group = index // {jobs}\n"
                    "start = time.monotonic_ns()\n"
                    "(root / f'ready-{group}-{index}').touch()\n"
                    "deadline = time.monotonic() + 4\n"
                    f"while len(list(root.glob(f'ready-{{group}}-*'))) < min({jobs}, 8):\n"
                    "    if time.monotonic() >= deadline: sys.exit(3)\n"
                    "    time.sleep(0.01)\n"
                    "(root / f'interval-{index}.json').write_text("
                    "json.dumps([start, time.monotonic_ns()]))\n"
                    "(Path(workspace) / 'run-id').write_text(token)\n"
                    f"transcript = {output()!r}\n"
                    "if name == 'EX001':\n"
                    f"    transcript = {output('FAIL')!r}\n"
                    "print(transcript.replace('token', token).replace('EX001', name), "
                    "end='', flush=True)\n"
                    "print(f'ex-appliance-stop {token}', flush=True)\n"
                    "signal.pause()\n"
                )

                class ExampleSuite(appliance.Appliance):
                    def build_command(self, args, selected, token):
                        assert len(selected) == 1
                        return [sys.executable, "-u", "-c", script,
                                selected[0], token, str(args.workspace)]

                suite = ExampleSuite("example", "example-v1", root / "init", image,
                                     host_shutdown=True, **IDENTITY)
                args = appliance.parse_args(suite, [
                    "--kernel", str(image), "--jobs", str(jobs), "--repeat", "2",
                    "--timeout", "5", "--output", str(root / "results")])
                selected = ["EX001", "EX002", "EX003", "EX004"]
                with contextlib.redirect_stdout(io.StringIO()), \
                     contextlib.redirect_stderr(io.StringIO()):
                    status = appliance.launch(suite, args, selected)
                self.assertEqual(status, 1)
                report = json.loads((root / "results/results.json").read_text())
                self.assertEqual(report["jobs"], jobs)
                self.assertEqual([run["test"] for run in report["runs"]], selected * 2)
                self.assertEqual(len({run["run_id"] for run in report["runs"]}), 8)
                self.assertEqual(len({run["console"] for run in report["runs"]}), 8)
                self.assertEqual(len({run["workspace"] for run in report["runs"]}), 8)
                self.assertFalse(hasattr(args, "workspace"))
                for run in report["runs"]:
                    self.assertTrue(run["host_shutdown"])
                    self.assertEqual(run["status"], 1 if run["test"] == "EX001" else 0)
                    workspace = Path(run["workspace"])
                    self.assertEqual(workspace, root / "results/artifacts" /
                                     f"{run['iteration']}-{run['test']}")
                    self.assertEqual((workspace / "run-id").read_text(), run["run_id"])
                events = []
                for path in root.glob("interval-*.json"):
                    start, end = json.loads(path.read_text())
                    events.extend(((start, 1), (end, -1)))
                self.assertEqual(len(events), 16)
                active = peak = 0
                for _, change in sorted(events):
                    active += change
                    peak = max(peak, active)
                self.assertEqual(active, 0)
                self.assertEqual(peak, min(jobs, 8))

    def test_failed_control_arm_stops_scheduling(self):
        class ExampleSuite(appliance.Appliance):
            def build_command(self, args, selected, token):
                return [sys.executable, token]

        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            image = root / "image"
            image.write_bytes(b"image")
            suite = ExampleSuite("example", "example-v1", root / "init", image, **IDENTITY)
            args = appliance.parse_args(suite, [
                "--kernel", str(image), "--jobs", "2", "--control", sys.executable,
                "--output", str(root / "results")])
            with patch.object(appliance, "control", side_effect=RuntimeError("arm failed")), \
                 patch.object(appliance.subprocess, "Popen") as popen, \
                 contextlib.redirect_stdout(io.StringIO()), \
                 contextlib.redirect_stderr(io.StringIO()):
                status = appliance.launch(suite, args, ["EX001", "EX002", "EX003"])
            self.assertEqual(status, 2)
            popen.assert_not_called()
            report = json.loads((root / "results/results.json").read_text())
            self.assertGreaterEqual(len(report["runs"]), 1)
            self.assertLessEqual(len(report["runs"]), 2)
            for run in report["runs"]:
                self.assertEqual(run["status"], 2)
                self.assertIn("arm failed", run["error"])


class HumanOutputTests(unittest.TestCase):
    def test_specification_columns_are_aligned_across_tests_and_repetitions(self):
        info = {
            "EX001": ("x" * 100, "6.0b", "7.8"),
            "EX002": ("short", "6.0b", "7.2"),
            "EX003": ("register validation", "6.0b", "7.10.1"),
        }
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            image = root / "image"
            image.write_bytes(b"image")

            class ExampleSuite(appliance.Appliance):
                def build_command(self, args, selected, token):
                    text = output().replace("token", token).replace("EX001", selected[0])
                    return [sys.executable, "-c", f"print({text!r}, end='')"]

            suite = ExampleSuite("example", "example-v1", root / "init", image, **IDENTITY)
            args = appliance.parse_args(suite, [
                "--kernel", str(image), "--output", str(root / "results"), "--repeat", "2"])
            with contextlib.redirect_stdout(io.StringIO()) as captured:
                self.assertEqual(appliance.launch(suite, args, list(info), info), 0)
            rows = [line for line in captured.getvalue().splitlines()
                    if line.startswith("[PASS]")]
            self.assertEqual(len(rows), 6)
            for row in rows:
                self.assertEqual(row.index("6.0b"), 63)
                self.assertEqual(row[68:].strip(), info[row.split()[1]][2])

    def test_specification_fields_survive_repetitions_and_failed_runs(self):
        info = ("register values", "6.0b", "7.8")
        for verdict, status in (("PASS", 0), ("FAIL", 1), ("INFRA", 2),
                                ("XFAIL", 0), ("XPASS", 1)):
            with self.subTest(verdict=verdict), tempfile.TemporaryDirectory() as work:
                root = Path(work)
                image = root / "image"
                image.write_bytes(b"image")

                class ExampleSuite(appliance.Appliance):
                    def build_command(self, args, selected, token):
                        text = "no guest result\n" if verdict == "INFRA" else output(verdict)
                        return [sys.executable, "-c",
                                f"print({text.replace('token', token)!r}, end='')"]

                suite = ExampleSuite("example", "example-v1", root / "init", image, **IDENTITY)
                args = appliance.parse_args(suite, [
                    "--kernel", str(image), "--output", str(root / "results"), "--repeat", "2"])
                with contextlib.redirect_stdout(io.StringIO()) as captured:
                    self.assertEqual(
                        appliance.launch(suite, args, ["EX001"], {"EX001": info}), status)
                rows = [line for line in captured.getvalue().splitlines()
                        if line.startswith(f"[{verdict}]")]
                self.assertEqual(len(rows), 2)
                for row in rows:
                    self.assertIn(f"{info[1]} {info[2]}", row)
                report = json.loads((root / "results/results.json").read_text())
                for run in report["runs"]:
                    self.assertEqual(run["description"], info[0])
                    self.assertEqual(run["spec_version"], info[1])
                    self.assertEqual(run["spec_section"], info[2])

    def test_standard_rows_summary_and_failure_output_in_plain_and_tty_modes(self):
        for tty in (False, True):
            for mode in ("PASS", "FAIL", "infra", "disarm"):
                with self.subTest(tty=tty, mode=mode), tempfile.TemporaryDirectory() as work:
                    root = Path(work)
                    image = root / "image"
                    image.write_bytes(b"image")

                    class Console(io.StringIO):
                        def isatty(self):
                            return tty

                    class ExampleSuite(appliance.Appliance):
                        def build_command(self, args, selected, token):
                            return [sys.executable, token]

                    suite = ExampleSuite("example", "example-v1", root / "init", image, **IDENTITY)
                    options = ["--control", sys.executable] if mode == "disarm" else []
                    args = appliance.parse_args(suite, [
                        "--kernel", str(image), "--output", str(root / "results"), *options])

                    def popen(command, **kwargs):
                        verdict = "FAIL" if mode == "FAIL" else "PASS"
                        text = "operation: expected 0, actual -1\n" + output(verdict)
                        kwargs["stdout"].write(text.replace("token", command[-1]).encode())
                        proc = Mock()
                        proc.wait.return_value = 1 if mode == "infra" else 0
                        proc.poll.return_value = 0
                        return proc

                    def control(command, action, token, timeout, log):
                        if action == "disarm":
                            raise RuntimeError("disarm failed")

                    captured = Console()
                    description = "create initialized partition"
                    with patch.object(appliance.subprocess, "Popen", side_effect=popen), \
                         patch.object(appliance.process, "kill_process"), \
                         patch.object(appliance, "control", side_effect=control), \
                         contextlib.redirect_stdout(captured):
                        status = appliance.launch(suite, args, ["EX001"],
                                                  {"EX001": description})
                    expected = "INFRA" if mode in ("infra", "disarm") else mode
                    counts = {expected: 1}
                    self.assertEqual(status, 2 if expected == "INFRA" else
                                     1 if expected == "FAIL" else 0)
                    text = captured.getvalue()
                    self.assertIn(reporting.format_test_line(
                        "EX001", expected, (description, "", ""), len(description),
                        color=tty), text)
                    self.assertIn(reporting.format_summary(counts, 1, tty), text)
                    self.assertNotIn("[RUN]", text)
                    self.assertNotIn("overall:", text)
                    self.assertEqual("\033[" in text, tty)
                    if expected != "PASS":
                        self.assertIn("log:", text)
                        self.assertIn("operation: expected 0, actual -1", text)
                        self.assertIn("INFRASTRUCTURE:" if expected == "INFRA" else
                                      "FAILED:", text)
                        if mode == "disarm":
                            self.assertIn("disarm failed", text)
                            self.assertNotIn("[PASS]", text)


class ControlTests(unittest.TestCase):
    def test_group_cleanup_failure_recovers_and_stops_new_boots(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            image = root / "image"
            image.write_bytes(b"image")
            boots = []

            class ExampleSuite(appliance.Appliance):
                def build_command(self, args, selected, token):
                    boots.append(selected[0])
                    script = f"print({output()!r}.replace('token', {token!r}), end='')"
                    return [sys.executable, "-c", script]

            suite = ExampleSuite("example", "example-v1", root / "init", image, **IDENTITY)
            args = appliance.parse_args(suite, [
                "--kernel", str(image), "--control", sys.executable,
                "--output", str(root / "results")])
            with patch.object(appliance.process, "kill_process",
                              side_effect=OSError("Group cleanup failed")), \
                 patch.object(appliance, "control") as control, \
                 contextlib.redirect_stdout(io.StringIO()) as captured:
                status = appliance.launch(suite, args, ["EX001", "EX002"])
            self.assertEqual(status, 2)
            self.assertEqual(boots, ["EX001"])
            report = json.loads((root / "results/results.json").read_text())
            self.assertEqual(report["runs"][0]["termination_error"], "Group cleanup failed")
            self.assertIn("Group cleanup failed", captured.getvalue())
            self.assertEqual([call.args[1] for call in control.call_args_list],
                             ["arm", "recover", "disarm"])

    def test_each_case_has_its_own_boot_and_continues_after_guest_failure(self):
        class ExampleSuite(appliance.Appliance):
            def build_command(self, args, selected, token):
                assert len(selected) == 1
                return [sys.executable, selected[0], token]

        for failure in ("assertion", "crash", "timeout", "incomplete"):
            with self.subTest(failure=failure), tempfile.TemporaryDirectory() as work:
                root = Path(work)
                image = root / "image"
                image.write_bytes(b"image")
                suite = ExampleSuite("example", "example-v1", root / "init", image, **IDENTITY)
                args = appliance.parse_args(suite, [
                    "--kernel", str(image), "--initramfs", str(image), "--repeat", "2",
                    "--output", str(root / "results")])
                boots = []

                def popen(command, **kwargs):
                    name, token = command[-2:]
                    boots.append((name, token))
                    verdict = "FAIL" if name == "EX001" and failure == "assertion" else "PASS"
                    text = output(verdict).replace("token", token).replace("EX001", name)
                    if name == "EX001" and failure == "incomplete":
                        text = ""
                    kwargs["stdout"].write(text.encode())
                    proc = Mock()
                    proc.poll.return_value = 0
                    proc.wait.return_value = 1 if name == "EX001" and failure == "crash" else 0
                    if name == "EX001" and failure == "timeout":
                        proc.poll.return_value = None
                        proc.wait.side_effect = [subprocess.TimeoutExpired(command, 0.01), 0, 0]
                    return proc

                with patch.object(appliance.subprocess, "Popen", side_effect=popen), \
                     patch.object(appliance.process, "kill_process"), \
                     contextlib.redirect_stdout(io.StringIO()) as progress, \
                     contextlib.redirect_stderr(io.StringIO()):
                    status = appliance.launch(suite, args, ["EX001", "EX002"])
                self.assertEqual(status, 1 if failure == "assertion" else 2)
                self.assertEqual([name for name, _ in boots],
                                 ["EX001", "EX002", "EX001", "EX002"])
                self.assertEqual(len({token for _, token in boots}), 4)
                self.assertNotIn("[RUN]", progress.getvalue())
                self.assertEqual(progress.getvalue().count("[PASS]"), 2)
                self.assertIn("2/4 tests passed", progress.getvalue())
                self.assertIn(" (run 2)", progress.getvalue())
                report = json.loads((root / "results/results.json").read_text())
                self.assertEqual(len(report["runs"]), 4)
                self.assertEqual(len({run["console"] for run in report["runs"]}), 4)
                for run in report["runs"]:
                    if run["test"] == "EX002":
                        self.assertEqual(run["tests"], {"EX002": "PASS"})
                        self.assertEqual(run["status"], 0)
                self.assertEqual(report["status"], status)

    def test_launch_failure_and_recovery_controls(self):
        class ExampleSuite(appliance.Appliance):
            def build_command(self, args, selected, token):
                return [sys.executable, token]

        modes = ("PASS", "FAIL", "infra", "timeout", "recovery_failure", "arm_failure",
                 "disarm_failure")
        for mode in modes:
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as work:
                root = Path(work)
                kernel, image = root / "kernel", root / "archive"
                kernel.write_bytes(b"kernel")
                image.write_bytes(b"archive")
                suite = ExampleSuite("example", "example-v1", root / "init", image, **IDENTITY)
                args = appliance.parse_args(suite, [
                    "--kernel", str(kernel), "--control", sys.executable,
                    "--output", str(root / "results")])
                actions = []

                def fake_control(command, action, token, timeout, log):
                    actions.append(action)
                    if (mode, action) in (("recovery_failure", "recover"),
                                          ("arm_failure", "arm"), ("disarm_failure", "disarm")):
                        raise RuntimeError("control failed")

                def popen(command, **kwargs):
                    text = "" if mode in ("infra", "recovery_failure") else output(
                        "FAIL" if mode == "FAIL" else "PASS")
                    kwargs["stdout"].write(text.replace("token", command[-1]).encode())
                    proc = Mock()
                    proc.wait.return_value = 0
                    proc.poll.return_value = 0
                    if mode == "timeout":
                        proc.wait.side_effect = subprocess.TimeoutExpired(command, 0.01)
                        proc.poll.return_value = None
                    return proc

                with patch.object(appliance, "control", side_effect=fake_control), \
                     patch.object(appliance.subprocess, "Popen", side_effect=popen), \
                     patch.object(appliance.process, "kill_process"), \
                     contextlib.redirect_stdout(io.StringIO()), \
                     contextlib.redirect_stderr(io.StringIO()):
                    status = appliance.launch(suite, args, ["EX001"])
                self.assertEqual(status, 0 if mode == "PASS" else 1 if mode == "FAIL" else 2)
                expected = {
                    "PASS": ["arm", "disarm"], "FAIL": ["arm", "disarm"],
                    "infra": ["arm", "recover", "disarm"],
                    "timeout": ["arm", "recover", "disarm"],
                    "recovery_failure": ["arm", "recover"], "arm_failure": ["arm"],
                    "disarm_failure": ["arm", "disarm"],
                }
                self.assertEqual(actions, expected[mode])
                report = json.loads((root / "results/results.json").read_text())
                self.assertEqual(report["status"], status)


@unittest.skipUnless(shutil.which("cc"), "C compiler required")
class ApplianceStartupTests(unittest.TestCase):
    def test_cmdline_value_matches_whole_words(self):
        source = r'''
#include <assert.h>
#include "rig/cmdline.h"
int main(void)
{
    char value[8];
    const char *line = "xex.test=no ex.tests=all ex.test=B0001 ex.test=B0002\n";
    assert(rig_cmdline_value(line, "ex.test", value, sizeof(value)));
    assert(!strcmp(value, "B0001"));
    assert(rig_cmdline_value(line, "ex.tests", value, sizeof(value)));
    assert(!strcmp(value, "all"));
    assert(rig_cmdline_value("ex.scale=\n", "ex.scale", value, sizeof(value)));
    assert(!strcmp(value, ""));
    assert(!rig_cmdline_value("ex.test=B00000001\n", "ex.test", value, sizeof(value)));
    assert(!rig_cmdline_value("ex.test\n", "ex.test", value, sizeof(value)));
    assert(!rig_cmdline_value("", "ex.test", value, sizeof(value)));
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as work:
            fixture, binary = Path(work) / "cmdline.c", Path(work) / "cmdline"
            fixture.write_text(source)
            subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "include"),
                            str(fixture), "-o", str(binary)], check=True, capture_output=True)
            subprocess.run([str(binary)], check=True, timeout=5)

    def test_cmdline_and_smbios_startup_preserve_shutdown(self):
        source = r'''
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <unistd.h>
#include "rig/appliance.h"

pid_t __wrap_getpid(void) { return 1; }
int __wrap_mount(const char *source, const char *target, const char *type,
                 unsigned long flags, const void *data)
{
    assert(source && target && type && flags == 0 && data == NULL);
    return 0;
}
FILE *__wrap_fopen(const char *path, const char *mode)
{
    assert(!strcmp(mode, "r"));
    const char *value = NULL;
    if (!strcmp(path, "/sys/class/dmi/id/product_serial"))
        value = getenv("EX_TEST_SERIAL");
    else if (!strcmp(path, "/sys/class/dmi/id/product_version"))
        value = getenv("EX_TEST_VERSION");
    else if (!strcmp(path, "/sys/class/dmi/id/product_sku"))
        value = getenv("EX_TEST_SKU");
    else
        assert(!strcmp(path, "/proc/cmdline"));
    if (strcmp(path, "/proc/cmdline") && !value) {
        errno = ENOENT;
        return NULL;
    }
    FILE *stream = tmpfile();
    assert(stream);
    if (value)
        fputs(value, stream);
    else if (getenv("EX_TEST_SMBIOS"))
        fprintf(stream, "%s\n", getenv("EX_TEST_CMDLINE"));
    else
        fprintf(stream, "ex.run=token ex.tests=EX001 %s\n", getenv("EX_TEST_CMDLINE"));
    rewind(stream);
    return stream;
}
void __wrap_sync(void) { puts("SYNC"); }
int __wrap_reboot(int command)
{
    assert(command == RB_POWER_OFF);
    puts("POWEROFF");
    return -1;
}
int __wrap_pause(void) { exit(0); }
void rig_list_tests(const struct rig_appliance *suite) { assert(suite); }
int rig_run_tests(const struct rig_appliance *suite, const char *selection,
                 const char *token, int ready)
{
    assert(suite);
    if (getenv("EX_TEST_SMBIOS")) {
        assert(!strcmp(token, getenv("EX_TEST_EXPECT_TOKEN")));
        const char *expected = getenv("EX_TEST_EXPECT_SELECTION");
        assert(expected ? selection && !strcmp(selection, expected) : !selection);
    } else {
        assert(!strcmp(selection, "EX001") && !strcmp(token, "token"));
    }
    printf("RUN ready=%d\n", ready);
    return ready ? 0 : 2;
}
int main(int argc, char **argv)
{
    const struct rig_appliance suite = {.tag = "ex"};
    return rig_appliance_main(argc, argv, &suite);
}
'''
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            fixture, binary = root / "startup.c", root / "startup"
            fixture.write_text(source)
            wrappers = ("getpid", "mount", "fopen", "sync", "reboot", "pause")
            subprocess.run([
                "cc", "-O2", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "include"),
                str(fixture), str(ROOT / "lib/rig/init.c"), str(ROOT / "lib/rig/guest.c"),
                *(f"-Wl,--wrap={name}" for name in wrappers), "-o", str(binary),
            ], check=True, capture_output=True)
            for cmdline, ready, host in (
                    ("", 1, False), ("ex.shutdown=poweroff", 1, False),
                    ("ex.shutdown=host", 1, True), ("ex.shutdown=invalid", 0, False),
                    ("ex.shutdown=host ex.shutdown=host", 0, True)):
                with self.subTest(cmdline=cmdline):
                    result = subprocess.run([str(binary)], capture_output=True, text=True,
                                            env={**os.environ, "EX_TEST_CMDLINE": cmdline},
                                            check=True, timeout=5)
                    self.assertIn(f"RUN ready={ready}\nSYNC\n", result.stdout)
                    self.assertEqual("POWEROFF" in result.stdout, not host)
                    self.assertEqual("SYNC\nex-appliance-stop token\n" in result.stdout, host)
            serial = "0123456789abcdef0123456789abcdef"
            cases = (
                ("ex.config=smbios", serial + "\n", "ex:-1-EX001\n", "EX001+EX002\n",
                 serial + "-1-EX001", "EX001,EX002", 1),
                ("ex.config=smbios", "token\n", "ex:\n", "EX001\n", "token", "EX001", 1),
                ("ex.config=smbios", serial + "\n", "ex:" + "x" * 29 + "\n", "E" * 32 + "\n",
                 serial + "x" * 29, "E" * 32, 1),
                ("ex.config=smbios", None, "ex:\n", "EX001\n", "missing", "EX001", 0),
                ("ex.config=smbios", "token\n", None, "EX001\n", "missing", "EX001", 0),
                ("ex.config=smbios", "token\n", "invalid\n", "EX001\n",
                 "missing", "EX001", 0),
                ("ex.config=smbios", "invalid token\n", "ex:\n", "EX001\n",
                 "missing", "EX001", 0),
                ("ex.config=smbios", "token\n", "ex:\n", None, "token", None, 0),
                ("ex.config=smbios", "token\n", "ex:\n", "E" * 33 + "\n",
                 "token", None, 0),
                ("ex.config=smbios", "token\n", "ex:\n", "EX001 bad\n",
                 "token", "EX001 bad", 0),
                ("ex.config=smbios", "token", "ex:\n", "EX001\n", "missing", "EX001", 0),
                ("ex.config=invalid", None, None, None, "missing", None, 0),
                ("ex.config=smbios ex.run=token ex.tests=EX001", None, None, None,
                 "token", "EX001", 0),
                ("ex.config=smbios ex.config=smbios", "token\n", "ex:\n", "EX001\n",
                 "token", "EX001", 0),
            )
            for cmdline, serial, version, sku, token, selection, ready in cases:
                with self.subTest(cmdline=cmdline, serial=serial, version=version, sku=sku):
                    environment = dict(
                        os.environ, EX_TEST_SMBIOS="1", EX_TEST_CMDLINE=cmdline,
                        EX_TEST_EXPECT_TOKEN=token)
                    for name, value in (
                            ("EX_TEST_SERIAL", serial), ("EX_TEST_VERSION", version),
                            ("EX_TEST_SKU", sku), ("EX_TEST_EXPECT_SELECTION", selection)):
                        if value is not None:
                            environment[name] = value
                        else:
                            environment.pop(name, None)
                    result = subprocess.run(
                        [str(binary)], capture_output=True, text=True, env=environment,
                        check=True, timeout=5)
                    self.assertIn(f"RUN ready={ready}\nSYNC\n", result.stdout)


@unittest.skipUnless(shutil.which("cc"), "C compiler required")
class IntegrationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work = tempfile.TemporaryDirectory(prefix="rig-appliance-")
        cls.root = Path(cls.work.name)
        cls.build = cls.root / "build"
        subprocess.run(["make", "-s", "-C", str(ROOT), "appliance", "CC=cc",
                        f"APPLIANCE_SRCS={ROOT / 'selftest/rig/test_appliance.c'}",
                        f"APPLIANCE_TARGET={cls.build}"],
                       check=True, capture_output=True)
        cls.binary = cls.build / "init"
        initramfs.build(cls.binary, cls.build / "initramfs.cpio.gz")
        write_policy(cls.root, (
            "from pathlib import Path\n"
            "from rig.appliance import Appliance\n"
            "class Example(Appliance):\n"
            "    def build_command(self, args, selected, token):\n"
            "        return [str(args.binary), '--launcher', 'pass', ','.join(selected), token]\n"
            "def create():\n"
            f"    return Example('example', 'example-v1', Path({str(cls.binary)!r}), "
            f"Path({str(cls.build / 'initramfs.cpio.gz')!r}), tag='ex', protocol_prefix='EX')\n"))
        cls.runner = [sys.executable, str(cls.root / "runner.py")]

    @classmethod
    def tearDownClass(cls):
        cls.work.cleanup()

    def test_expected_failure_verdicts_and_cleanup_precedence(self):
        for mode, verdict, status in (
                ("xfail", "XFAIL", 0), ("xfail-pass", "XPASS", 1),
                ("xfail-cleanup", "FAIL", 1), ("xfail-skip", "SKIP", 2),
                ("xfail-wedged", "FAIL", 1)):
            with self.subTest(mode=mode):
                result = subprocess.run(
                    [str(self.binary), mode, "EX003"], capture_output=True, text=True)
                self.assertEqual(result.returncode, status, result.stderr + result.stdout)
                parsed = parse(result.stdout, ("EX003",))
                self.assertEqual(parsed["status"], status)
                self.assertEqual(parsed["tests"], {"EX003": verdict})
                self.assertEqual(parsed["summary"][verdict.lower()], 1)

    def test_expected_failures_reach_host_reports_and_exit_status(self):
        for mode, verdict, status in (("xfail", "XFAIL", 0), ("xfail-pass", "XPASS", 1)):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as work:
                root = Path(work)
                binary = self.binary

                class ExamplePolicy(appliance.Appliance):
                    def build_command(self, args, selected, token):
                        return [str(binary), "--launcher", mode, ",".join(selected), token]

                suite = ExamplePolicy("example", "example-v1", binary,
                                      self.build / "initramfs.cpio.gz", **IDENTITY)
                args = appliance.parse_args(suite, [
                    "--kernel", str(binary), "--output", str(root / "results")])
                with contextlib.redirect_stdout(io.StringIO()) as captured:
                    self.assertEqual(appliance.launch(suite, args, ["EX003"]), status)
                self.assertIn(f"[{verdict}]", captured.getvalue())
                self.assertIn(f"1 {verdict.lower()}", captured.getvalue())
                report = json.loads((root / "results/results.json").read_text())
                self.assertEqual(report["status"], status)
                self.assertEqual(report["runs"][0]["tests"], {"EX003": verdict})
                self.assertEqual(report["runs"][0]["summary"][verdict.lower()], 1)

    def test_binary_catalog_carries_reference_fields_for_every_entry(self):
        listed = subprocess.run([str(self.binary), "--list"], check=True,
                                capture_output=True, text=True)
        self.assertEqual(sorted(line.split("\t") for line in listed.stdout.splitlines()), [
            ["EX001", "first example test", "Example 1.0", "2.3"],
            ["EX002", "second example test", "", ""],
        ])

    def test_registered_specification_reaches_listing_execution_and_json(self):
        self.assertEqual(appliance.catalog(self.binary, metadata=True), {
            "EX001": ("first example test", "Example 1.0", "2.3"),
            "EX002": ("second example test", "", "")})
        for option in ("--list", "--list-tsv"):
            with self.subTest(option=option):
                listed = subprocess.run([*self.runner, option],
                                        capture_output=True, text=True, check=True)
                if option == "--list":
                    self.assertNotIn("\t", listed.stdout)
                    self.assertIn("first example test", listed.stdout)
                    self.assertIn("Example 1.0 2.3", listed.stdout)
                    self.assertIn("second example test", listed.stdout)
                else:
                    self.assertIn("EX001\tfirst example test\tExample 1.0\t2.3\n", listed.stdout)
                    self.assertIn("EX002\tsecond example test\t\t\n", listed.stdout)
        for console in (False, True):
            with self.subTest(console=console):
                directory = self.root / f"specification-results-{console}"
                result = subprocess.run([
                    *self.runner,
                    "--kernel", str(self.binary), "--output", str(directory),
                    *(["--console"] if console else []), "EX001"],
                    capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn("Example 1.0", result.stdout)
                self.assertIn("2.3", result.stdout)
                report = json.loads((directory / "results.json").read_text())
                run = report["runs"][0]
                self.assertEqual(run["spec_version"], "Example 1.0")
                self.assertEqual(run["spec_section"], "2.3")
                log = Path(run["console"]).read_text()
                self.assertIn("ex-spec EX001 Example 1.0 2.3\n", log)

    def test_registry_execution_cleanup_and_selection(self):
        for mode, code in (("pass", 0), ("fail", 1), ("skip", 2), ("infra", 2), ("cleanup", 1)):
            with self.subTest(mode=mode):
                result = subprocess.run([str(self.binary), mode], capture_output=True, text=True)
                self.assertEqual(result.returncode, code, result.stderr)
                parsed = parse(result.stdout, ("EX001", "EX002"))
                self.assertEqual(parsed["status"], code)
        for selection in ("EX002", "EX001", "EX002,EX001"):
            with self.subTest(selection=selection):
                result = subprocess.run([str(self.binary), "pass", selection],
                                        capture_output=True, text=True, check=True)
                self.assertEqual(set(parse(result.stdout, selection.split(","))["tests"]),
                                 set(selection.split(",")))

    def test_invalid_selection_executes_nothing(self):
        for selection in ("", ",EX001", "EX001,", "EX001,,EX002", "EX001,EX001", "UNKNOWN"):
            with self.subTest(selection=selection):
                result = subprocess.run([str(self.binary), "pass", selection],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(parse(result.stdout)["tests"], {})

    def test_consumer_runner_preserves_selection(self):
        listed = subprocess.run([*self.runner, "--list-tsv"],
                                capture_output=True, text=True, check=True)
        self.assertIn("EX001\t", listed.stdout)
        self.assertIn("EX002\t", listed.stdout)
        directory = self.root / "results"
        result = subprocess.run([*self.runner,
                                 "--kernel", str(self.binary), "--output", str(directory),
                                 "--repeat", "2", "EX002"], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        report = json.loads((directory / "results.json").read_text())
        self.assertEqual(len(report["runs"]), 2)
        for run in report["runs"]:
            self.assertEqual(run["tests"], {"EX002": "PASS"})

    def test_consumer_runner_boots_each_selected_case_separately(self):
        directory = self.root / "isolated-results"
        result = subprocess.run([*self.runner,
                                 "--kernel", str(self.binary), "--output", str(directory),
                                 "--repeat", "2", "EX001", "EX002"],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        report = json.loads((directory / "results.json").read_text())
        self.assertEqual([run["test"] for run in report["runs"]],
                         ["EX001", "EX002", "EX001", "EX002"])
        for run in report["runs"]:
            self.assertEqual(run["tests"], {run["test"]: "PASS"})
            self.assertEqual(run["command"][-2], run["test"])

    def test_consumer_runner_accepts_test_ids_in_any_letter_case(self):
        for index, selection in enumerate((("ex002", "ex001"), ("eX002", "Ex001"))):
            with self.subTest(selection=selection):
                directory = self.root / f"case-selection-{index}"
                result = subprocess.run([
                    *self.runner,
                    "--kernel", str(self.binary), "--output", str(directory),
                    *selection], capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stderr)
                report = json.loads((directory / "results.json").read_text())
                self.assertEqual(report["selected"], ["EX002", "EX001"])
                self.assertEqual([run["test"] for run in report["runs"]], ["EX002", "EX001"])
                for run in report["runs"]:
                    self.assertEqual(run["tests"], {run["test"]: "PASS"})
                    self.assertEqual(run["command"][-2], run["test"])

    def test_consumer_runner_rejects_unknown_and_duplicate_ids_before_launch(self):
        selections = (("ex001", "EX001"), ("ex001", "ex001"), ("ex001", "unknown"))
        for index, selection in enumerate(selections):
            with self.subTest(selection=selection):
                directory = self.root / f"invalid-selection-{index}"
                result = subprocess.run([
                    *self.runner,
                    "--kernel", str(self.binary), "--output", str(directory),
                    *selection], capture_output=True, text=True)
                self.assertEqual(result.returncode, 2)
                self.assertIn("Unknown or duplicate test selection", result.stderr)
                self.assertFalse(directory.exists())

    def test_no_implicit_source_wildcard(self):
        result = subprocess.run(["make", "-s", "-C", str(ROOT), "appliance",
                                 f"APPLIANCE_TARGET={self.root / 'empty'}"],
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("set APPLIANCE_SRCS explicitly", result.stderr + result.stdout)


if __name__ == "__main__":
    unittest.main()
