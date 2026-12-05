# SPDX-License-Identifier: Apache-2.0
"""Appliance selection, supervision, protocol checks and reporting."""

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
import json
import math
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
from typing import Optional
import uuid
from rig import execution, process, reporting
from rig.artifacts import sha256
from rig.build import BuildSpec
from rig.cli import canonicalize_tests
from rig.console import FileFollower
from rig.vmm import SmbiosIdentity

SMBIOS_FIELD_LIMIT = 32
SMBIOS_SELECTION_LIMIT = 32


def host_shutdown_option(tag):
    """Kernel command line option that makes lib/rig/init.c wait for the host."""
    return f"{tag}.shutdown=host"


def smbios_selection_option(tag):
    """Kernel command line option that makes lib/rig/init.c read SMBIOS."""
    return f"{tag}.config=smbios"


@dataclass
class Appliance:
    """Launch policy for a guest appliance.

    Rig owns selection, supervision, protocol checks and reporting. The
    consumer constructs the policy and supplies launch arguments. tag
    prefixes guest diagnostics and kernel command line options and
    protocol_prefix prefixes the verdict records, as in struct rig_appliance.
    """

    name: str
    contract: str
    binary: Path
    initramfs: Path
    tag: str = ""
    protocol_prefix: str = ""
    requires_control: bool = False
    host_shutdown: bool = False
    kernel: Optional[Path] = None
    kernel_build_hint: Optional[str] = None
    build_spec: Optional[BuildSpec] = None

    def __post_init__(self):
        if (not self.name or not isinstance(self.contract, str)
                or not re.fullmatch(r"\S+", self.contract)
                or not re.fullmatch(r"[a-z][a-z0-9_]*", self.tag)
                or not re.fullmatch(r"[A-Z][A-Z0-9_]*", self.protocol_prefix)):
            raise RuntimeError("Invalid appliance name, contract, tag, or protocol prefix")
        if self.build_spec is not None:
            if not isinstance(self.build_spec, BuildSpec):
                raise RuntimeError("Appliance build metadata must be a BuildSpec")
            self.configure_build()

    def list_tests(self, binary):
        """Return descriptions or description, version and section tuples."""
        return catalog(binary, metadata=True)

    def add_arguments(self, parser):
        """Register launch options without changing the shared CLI."""

    def configure_build(self, target=None):
        if self.build_spec is None:
            raise RuntimeError("Appliance does not provide build metadata")
        context = self.build_spec.context(target)
        self.binary = context.binary
        self.initramfs = context.initramfs
        return context

    def preflight(self, args):
        """Raise an actionable error when host prerequisites are missing."""

    def build_command(self, args, selected, run_id):
        """Return launch argv with guest console records on stdout.

        Diagnostics on stderr are retained separately and never parsed.
        args.workspace is the retained directory for this execution.
        """
        raise NotImplementedError

    def execute(self, argv):
        """Prepare an appliance in a supervised child and replace it with the VMM.

        Consumers that need this step return a command from build_command()
        that calls execute_main() with the same policy.
        """
        raise NotImplementedError


def smbios_identity(run_id, tests, tag):
    """Encode a run ID and test selection for guests that read SMBIOS.

    The serial number holds the first 32 run ID characters and the version
    holds TAG: and the rest. The SKU holds the selected IDs joined with +.
    """
    if not re.fullmatch(r"[A-Za-z0-9_-]+", run_id):
        raise ValueError("Invalid run identifier")
    if len(run_id) > 2 * SMBIOS_FIELD_LIMIT - 1 - len(tag):
        raise ValueError("Run identifier exceeds the SMBIOS transport limit")
    selection = "+".join(tests)
    if (not tests or any(not re.fullmatch(r"[A-Za-z0-9_]+", test) for test in tests)
            or len(selection) > SMBIOS_SELECTION_LIMIT):
        raise ValueError("Invalid SMBIOS test selection")
    return SmbiosIdentity(run_id[:SMBIOS_FIELD_LIMIT],
                          f"{tag}:" + run_id[SMBIOS_FIELD_LIMIT:], selection)


def executable(value):
    path = shutil.which(str(value))
    if path is None:
        raise RuntimeError(f"Executable not found: {value}")
    return str(Path(path).resolve())


def catalog(binary, *, metadata=False):
    result = subprocess.run([executable(binary), "--list"], check=True,
                            capture_output=True, text=True, timeout=10)
    return parse_catalog(result.stdout, metadata=metadata)


def parse_catalog(text, *, metadata=False):
    tests = {}
    names = set()
    for line in text.splitlines():
        fields = line.split("\t")
        if len(fields) not in (2, 4):
            raise RuntimeError(f"Invalid test catalog entry: {line!r}")
        name, description = fields[:2]
        version, section = fields[2:] if len(fields) == 4 else ("", "")
        if (not description or bool(version) != bool(section)
                or not re.fullmatch(r"[A-Za-z][A-Za-z0-9_.-]*", name)
                or name.upper() in names):
            raise RuntimeError(f"Invalid test catalog entry: {line!r}")
        tests[name] = (description, version, section) if metadata else description
        names.add(name.upper())
    if not tests:
        raise RuntimeError("Test catalog contains no tests")
    return dict(sorted(tests.items()))


def source_catalog(paths, macro, *, metadata=False, definitions=()):
    """Read registrations with literal or declared specification versions."""
    identifier = r"[A-Za-z_][A-Za-z0-9_]*"
    literal = r'"(?:[^"\\\r\n]|\\[^\r\n])*"'
    start = rf"^[ \t]*{re.escape(macro)}(?:_XFAIL)?\s*\("
    registration = re.compile(
        start + rf"\s*(?:{identifier}\s*,\s*)?({identifier})\s*,\s*"
        + rf"{identifier}\s*,\s*({literal})"
        + rf"(?:\s*,\s*({literal}|{identifier})\s*,\s*({literal}))?\s*\)\s*;?[ \t]*$",
        re.MULTILINE)
    comments = re.compile(r'"(?:\\.|[^"\\])*"|/\*.*?\*/|//[^\n]*', re.DOTALL)

    def source_text(path):
        return comments.sub(
            lambda match: match[0] if match[0].startswith('"') else
            "\n" * match[0].count("\n"), path.read_text())

    constants = {}
    definition = re.compile(
        rf"^[ \t]*#[ \t]*define[ \t]+({identifier})[ \t]+({literal})[ \t]*$",
        re.MULTILINE)
    for path in sorted(map(Path, definitions)):
        for match in definition.finditer(source_text(path)):
            try:
                value = json.loads(match[2])
            except json.JSONDecodeError as error:
                raise RuntimeError(f"Unsupported specification constant in {path}: {error}") \
                    from error
            if match[1] in constants and constants[match[1]] != value:
                raise RuntimeError(f"Conflicting specification constant {match[1]} in {path}")
            constants[match[1]] = value
    entries = []
    for path in sorted(map(Path, paths)):
        text = source_text(path)
        matches = list(registration.finditer(text))
        if not matches or len(matches) != len(re.findall(start, text, re.MULTILINE)):
            raise RuntimeError(f"Expected literal {macro} registrations in {path}")
        for match in matches:
            try:
                fields = []
                for value in match.groups()[1:]:
                    if value is None:
                        continue
                    if value.startswith('"'):
                        fields.append(json.loads(value))
                    elif value in constants:
                        fields.append(constants[value])
                    else:
                        raise RuntimeError(f"Unknown specification constant {value} in {path}")
            except json.JSONDecodeError as error:
                raise RuntimeError(f"Unsupported registration literal in {path}: {error}") \
                    from error
            if any(char in value for value in fields for char in "\r\n\t"):
                raise RuntimeError(f"Invalid test registration field in {path}")
            entries.append("\t".join((match[1], *fields)))
    return parse_catalog("\n".join(entries), metadata=metadata)


def _catalog_info(tests):
    return {name: (info, "", "") if isinstance(info, str) else info
            for name, info in tests.items()}


def parse_results(text, selected, token, contract, prefix):
    records = [line.strip().split() for line in text.splitlines()
               if line.startswith(prefix + "-")]
    if not records or records[0] != [prefix + "-BEGIN", token, contract]:
        raise RuntimeError("Missing/incorrect BEGIN contract or run ID")
    verdicts = {}
    running = None
    summary = None
    ended = False
    status = None
    for fields in records[1:]:
        if len(fields) < 2 or fields[1] != token or ended:
            raise RuntimeError(f"Unexpected appliance record: {fields}")
        kind = fields[0]
        if kind == prefix + "-RUN" and len(fields) == 3 and summary is None:
            name = fields[2]
            if running or name not in selected or name in verdicts:
                raise RuntimeError(f"Unexpected/duplicate test start: {name}")
            running = name
        elif kind == prefix + "-RESULT" and len(fields) == 4 and summary is None:
            name, verdict = fields[2:]
            if name != running or verdict not in ("PASS", "FAIL", "SKIP", "XFAIL", "XPASS"):
                raise RuntimeError(f"Unexpected test result: {fields}")
            verdicts[name] = verdict
            running = None
        elif kind == prefix + "-SUMMARY" and len(fields) in (6, 8) and summary is None:
            if running or any(not re.fullmatch(r"[0-9]+", value) for value in fields[2:]):
                raise RuntimeError("Incomplete test or invalid summary counts")
            summary = dict(zip(("pass", "fail", "skip", "infra", "xfail", "xpass"),
                               map(int, fields[2:])))
        elif kind == prefix + "-END" and len(fields) == 3 and summary is not None:
            expected = 2 if summary["infra"] else 1 if (
                summary["fail"] or summary.get("xpass", 0)) else 0
            if fields[2] != str(expected):
                raise RuntimeError("END disagrees with summary")
            status = expected
            ended = True
        else:
            raise RuntimeError(f"Malformed or out-of-order appliance record: {fields}")
    if not ended:
        raise RuntimeError("Appliance did not report a complete END record")
    for verdict in ("PASS", "FAIL", "SKIP", "XFAIL", "XPASS"):
        if summary.get(verdict.lower(), 0) != list(verdicts.values()).count(verdict):
            raise RuntimeError("Summary disagrees with individual test results")
    if not summary["infra"] and set(verdicts) != set(selected):
        raise RuntimeError("Selected tests were not all executed")
    if not any(summary.get(key, 0) for key in ("pass", "fail", "infra", "xfail", "xpass")):
        raise RuntimeError("Entirely unexecuted/unsupported run cannot pass")
    return {"status": status, "summary": summary, "tests": verdicts}


def control(command, action, token, timeout, log):
    args = [command, action, "--run-id", token]
    if action == "arm":
        args += ["--timeout", str(timeout)]
    result = subprocess.run(args, stdout=log, stderr=subprocess.STDOUT, timeout=30)
    if result.returncode:
        raise RuntimeError(f"External control {action} failed: exit {result.returncode}")


def wait_for_appliance(proc, appliance, args, selected, run_id, log_path, outcome, stop=None,
                       followers=()):
    if not appliance.host_shutdown and stop is None and not followers:
        return proc.wait(timeout=args.timeout)
    deadline = time.monotonic() + args.timeout
    marker = f"{appliance.tag}-appliance-stop {run_id}"
    while True:
        if stop is not None and stop.is_set():
            raise KeyboardInterrupt
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise subprocess.TimeoutExpired(proc.args, args.timeout)
        try:
            returncode = proc.wait(timeout=min(0.1, remaining))
        except subprocess.TimeoutExpired:
            returncode = None
        for follower in followers:
            follower.pump()
        if not appliance.host_shutdown:
            if returncode is not None:
                return returncode
            continue
        if log_path.stat().st_size > 16 * 1024 * 1024:
            raise RuntimeError("Console exceeds 16 MiB parsing limit; full log retained")
        text = log_path.read_text(errors="replace")
        if "Kernel panic - not syncing:" in text:
            raise RuntimeError(f"Guest kernel panic; inspect {log_path}")
        markers = text.splitlines().count(marker)
        if markers > 1:
            raise RuntimeError("Duplicate host shutdown marker")
        if markers == 1:
            parse_results(text, selected, run_id, appliance.contract, appliance.protocol_prefix)
            if returncode is None:
                proc.terminate()
                try:
                    returncode = proc.wait(timeout=5)
                except subprocess.TimeoutExpired as error:
                    raise RuntimeError("Launcher did not stop within 5s of guest completion") \
                        from error
                if returncode not in (0, -signal.SIGTERM):
                    raise RuntimeError(f"Launcher exited {returncode} during host shutdown")
                outcome["host_shutdown"] = True
                return 0
            return returncode
        if returncode is not None:
            if returncode == 0:
                raise RuntimeError("Launcher exited without the host shutdown marker")
            return returncode


def launch(appliance, args, selected, descriptions=None):
    if appliance.requires_control and not args.control:
        raise RuntimeError("This appliance requires external watchdog/recovery controls")
    token = uuid.uuid4().hex
    directory = (args.output or appliance.binary.parent / "results" /
                 (time.strftime("%Y%m%d-%H%M%S") + "-" + token[:8])).resolve()
    directory.mkdir(parents=True, exist_ok=False)
    jobs = 1 if args.console else args.jobs
    report = {"suite": appliance.name, "contract": appliance.contract, "run_id": token,
              "selected": selected, "jobs": jobs, "runs": [], "status": 2,
              "kernel": str(args.kernel), "kernel_sha256": sha256(args.kernel),
              "initramfs": str(args.initramfs), "initramfs_sha256": sha256(args.initramfs)}
    control_command = executable(args.control) if args.control else None
    stopped = threading.Event()
    policy_lock = threading.Lock()
    output_lock = threading.Lock()
    completed = {}
    human_results = []
    test_info = _catalog_info(descriptions or {})
    color = sys.stdout.isatty()
    total = len(selected) * args.repeat
    suffix = f" (run {args.repeat})" if args.repeat > 1 else ""
    longest_desc = max((len(test_info.get(name, ("", "", ""))[0]) + len(suffix)
                        for name in selected), default=10)
    tasks = iter(enumerate((iteration, test) for iteration in range(args.repeat)
                           for test in selected))
    launcher = getattr(args, "launcher", None) or getattr(args, "vmm", None) or appliance.name
    print(f"Running {total} test(s) against {launcher} ({appliance.name})\n", flush=True)

    def clear_progress():
        if color and not args.console:
            sys.stdout.write("\r\033[K")
            sys.stdout.flush()

    def progress(current=""):
        if color and not args.console:
            counts = Counter(status for _, status, _ in human_results)
            sys.stdout.write(reporting.format_progress(
                counts, len(human_results), total, current,
                reporting.terminal_width(sys.stdout)))
            sys.stdout.flush()

    def show_outcome(outcome):
        name = outcome["test"]
        status = "INFRA" if outcome["status"] == 2 else outcome["tests"].get(name, "INFRA")
        description, version, section = test_info.get(name, ("", "", ""))
        if args.repeat > 1:
            description += f" (run {outcome['iteration']})"
        info = (description, version, section)
        with output_lock:
            clear_progress()
            human_results.append((name, status, info))
            if not args.console:
                print(reporting.format_test_line(
                    name, status, info, longest_desc, reporting.terminal_width(sys.stdout),
                    color), flush=True)
            if status in ("FAIL", "XPASS", "INFRA"):
                for field in ("error", "termination_error", "console_error",
                              "recovery_error", "disarm_error"):
                    if field in outcome:
                        print(reporting.format_detail(outcome[field], color), flush=True)
                for field, label in (("console", "log"), ("stderr", "stderr")):
                    if field not in outcome or args.console:
                        continue
                    log_path = Path(outcome[field])
                    if field == "stderr" and (not log_path.is_file()
                                              or not log_path.stat().st_size):
                        continue
                    print(reporting.format_detail(f"{label}: {log_path}", color), flush=True)
                    if log_path.is_file():
                        with log_path.open("rb") as stream:
                            stream.seek(max(0, log_path.stat().st_size - 8192))
                            tail = stream.read().decode(errors="replace").splitlines()[-10:]
                        for line in tail:
                            if line:
                                print(reporting.format_detail(line, color), flush=True)
            progress()

    def record(index, outcome):
        if outcome is not None:
            completed[index] = outcome
            if outcome.get("interrupted"):
                report["interrupted"] = True
            report["runs"] = [completed[key] for key in sorted(completed)]
            report["status"] = max(run["status"] for run in report["runs"])
        if report.get("interrupted"):
            report["status"] = 2
        (directory / "results.json").write_text(json.dumps(report, indent=2) + "\n")
        if outcome is not None:
            show_outcome(outcome)

    with (directory / "control.log").open("wb", buffering=0) as control_log:
        def run_one(iteration, test):
            if stopped.is_set():
                return None
            run_id = token + f"-{iteration + 1}-{test}"
            workspace = directory / "artifacts" / f"{iteration + 1}-{test}"
            description, version, section = test_info.get(test, ("", "", ""))
            outcome = {"run_id": run_id, "test": test, "iteration": iteration + 1,
                       "workspace": str(workspace), "tests": {}, "status": 2,
                       "description": description,
                       "spec_version": version, "spec_section": section}
            armed = False
            control_ready = control_command is None
            proc = None
            followers = []
            try:
                workspace.mkdir(parents=True, exist_ok=False)
                run_args = argparse.Namespace(**vars(args))
                run_args.workspace = workspace
                with policy_lock:
                    command = appliance.build_command(run_args, [test], run_id)
                if (not isinstance(command, list) or not command
                        or any(not isinstance(arg, str) for arg in command)):
                    raise RuntimeError("Appliance build_command() must return a nonempty argv list")
                command[0] = executable(command[0])
                log_path = directory / f"console-{iteration + 1}-{test}.log"
                error_path = directory / f"stderr-{iteration + 1}-{test}.log"
                outcome.update(command=command, console=str(log_path), stderr=str(error_path))
                if control_command:
                    control(control_command, "arm", run_id, args.timeout, control_log)
                    armed = True
                    control_ready = True
                if stopped.is_set():
                    raise KeyboardInterrupt
                # Records are parsed from stdout only. VMM diagnostics on stderr
                # are retained separately so they cannot splice into records.
                with log_path.open("wb", buffering=0) as console, \
                        error_path.open("wb", buffering=0) as errors:
                    if args.console:
                        followers.append(FileFollower(log_path, sys.stdout))
                        followers.append(FileFollower(error_path, sys.stderr))
                    proc = subprocess.Popen(command, stdout=console, stderr=errors,
                                            stdin=subprocess.DEVNULL, start_new_session=True)
                    try:
                        returncode = wait_for_appliance(
                            proc, appliance, args, [test], run_id, log_path, outcome,
                            stopped if jobs > 1 else None, followers)
                    except subprocess.TimeoutExpired:
                        outcome["timed_out"] = True
                        raise RuntimeError(f"Appliance exceeded {args.timeout}s deadline")
                if returncode:
                    raise RuntimeError(f"Launcher exited {returncode}; inspect {log_path}")
                if log_path.stat().st_size > 16 * 1024 * 1024:
                    raise RuntimeError("Console exceeds 16 MiB parsing limit; full log retained")
                outcome.update(parse_results(log_path.read_text(errors="replace"), [test],
                                             run_id, appliance.contract, appliance.protocol_prefix))
            except (OSError, RuntimeError, ValueError,
                    subprocess.SubprocessError, KeyboardInterrupt) as error:
                outcome["error"] = str(error) or "Interrupted"
                outcome["status"] = 2
                if isinstance(error, KeyboardInterrupt):
                    outcome["interrupted"] = True
            finally:
                if proc is not None:
                    try:
                        process.kill_process(proc)
                        proc.wait(timeout=5)
                    except (OSError, subprocess.TimeoutExpired) as error:
                        outcome["termination_error"] = str(error)
                        outcome["status"] = 2
                for follower in followers:
                    try:
                        follower.close()
                    except (OSError, ValueError) as error:
                        outcome["console_error"] = str(error)
                        outcome["status"] = 2
                if armed:
                    if outcome["status"] == 2:
                        try:
                            control(control_command, "recover", run_id, args.timeout, control_log)
                        except (OSError, RuntimeError, subprocess.SubprocessError) as error:
                            outcome["recovery_error"] = str(error)
                    if "recovery_error" not in outcome:
                        try:
                            control(control_command, "disarm", run_id, args.timeout, control_log)
                        except (OSError, RuntimeError, subprocess.SubprocessError) as error:
                            outcome["disarm_error"] = str(error)
                            outcome["status"] = 2
            if not control_ready or any(field in outcome for field in (
                    "interrupted", "termination_error", "console_error",
                    "recovery_error", "disarm_error")):
                stopped.set()
            return outcome

        if jobs == 1:
            for index, (iteration, test) in tasks:
                progress(test)
                record(index, run_one(iteration, test))
                if stopped.is_set():
                    break
        else:
            with ThreadPoolExecutor(max_workers=jobs) as pool:
                progress("starting...")
                work = execution.CompletionQueue(
                    pool, lambda task: run_one(*task[1]), tasks, limit=jobs, stop=stopped)
                try:
                    while True:
                        try:
                            for (index, _), future in work:
                                record(index, future.result())
                            break
                        except KeyboardInterrupt:
                            report["interrupted"] = True
                            stopped.set()
                            record(None, None)
                finally:
                    stopped.set()
    clear_progress()
    counts = Counter(status for _, status, _ in human_results)
    if report.get("interrupted"):
        print("\nInterrupted.")
        if not counts["INFRA"]:
            counts["INFRA"] = 1
    print(reporting.format_summary(counts, len(human_results), color))
    for status in ("FAIL", "XPASS", "INFRA"):
        entries = [(name, info[0]) for name, verdict, info in human_results if verdict == status]
        if entries:
            print(reporting.format_failure_list(entries, status, color))
    print(f"Diagnostics: {directory}", flush=True)
    return report["status"]


def parse_args(appliance, argv):
    parser = argparse.ArgumentParser(description=f"{appliance.name} appliance suite",
                                     allow_abbrev=False)
    parser.add_argument("tests", nargs="*", help="Test IDs in any letter case. Defaults to all.")
    listing = parser.add_mutually_exclusive_group()
    listing.add_argument("--list", action="store_true", help="Show the padded test listing")
    listing.add_argument("--list-tsv", action="store_true",
                         help="Show the complete tab separated test catalog")
    parser.add_argument("--build", action="store_true",
                        help="Build the suite executable and initramfs before execution")
    parser.add_argument("--build-dir", type=Path,
                        help="Suite output root, relative to the suite source directory")
    parser.add_argument("-c", "--console", action="store_true",
                        help="Stream VM output directly to stdout (runs serially)")
    parser.add_argument("--binary", type=Path, default=appliance.binary)
    parser.add_argument("--kernel", type=Path, default=appliance.kernel,
                        help="Kernel image override; defaults to the suite image when configured")
    parser.add_argument("--initramfs", type=Path, default=appliance.initramfs)
    parser.add_argument("--control", help="External watchdog/recovery control executable")
    parser.add_argument("--timeout", type=float, default=120)
    parser.add_argument("--repeat", type=int, default=1)
    parser.add_argument("-j", "--jobs", type=int, default=1, metavar="N",
                        help="Maximum concurrent appliance VMs (default: 1)")
    parser.add_argument("--output", type=Path,
                        help="New directory for diagnostics and runtime artifacts")
    appliance.add_arguments(parser)
    args = parser.parse_args(argv)
    args.list = args.list or args.list_tsv
    list_option = "--list-tsv" if args.list_tsv else "--list"
    if args.list and args.build:
        parser.error(f"{list_option} cannot be combined with --build")
    provided = {option.split("=", 1)[0] for option in argv}
    if appliance.build_spec is not None or args.build or args.build_dir is not None:
        if args.build and provided & {"--binary", "--initramfs"}:
            parser.error("--build cannot be combined with --binary or --initramfs")
        context = appliance.configure_build(args.build_dir)
        if "--binary" not in provided:
            args.binary = context.binary
        if "--initramfs" not in provided:
            args.initramfs = context.initramfs
        if "--kernel" not in provided and not args.list:
            args.kernel = context.kernel_image or args.kernel
    if args.repeat < 1 or not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("--repeat and --timeout must be positive and finite")
    if args.jobs < 1:
        parser.error("--jobs must be a positive integer")
    if args.list and args.tests:
        parser.error(f"{list_option} cannot be combined with test selection")
    if not args.list:
        if not args.kernel:
            if appliance.build_spec is not None and appliance.build_spec.kernel is not None:
                hint = appliance.kernel_build_hint or "Build the kernel."
                parser.error(f"No recorded kernel build result. {hint} "
                             "Or select an existing image with --kernel PATH.")
            parser.error("execution requires --kernel when no default kernel is configured")
        if appliance.requires_control and not args.control:
            parser.error("execution requires --control for this appliance")
        for name in ("kernel", "initramfs"):
            path = getattr(args, name).resolve()
            if not (args.build and name == "initramfs") and (
                    not path.is_file() or path.stat().st_size == 0):
                message = f"{name} must be a nonempty file: {path}"
                if (name == "kernel" and appliance.kernel is not None
                        and path == Path(appliance.kernel).resolve()):
                    hint = appliance.kernel_build_hint or (
                        "Build the kernel or select another image with --kernel PATH.")
                    message += f". {hint}"
                parser.error(message)
            setattr(args, name, path)
    return args


def run(appliance, argv):
    """Parse shared options, then list, build or launch the selected tests."""
    args = parse_args(appliance, argv)
    if args.list:
        tests = _catalog_info(appliance.list_tests(args.binary))
        if args.list_tsv:
            for name, info in tests.items():
                print("\t".join((name, *info)))
        else:
            for line in reporting.format_test_list(
                    tests, reporting.terminal_width(sys.stderr)):
                print(line)
        return 0
    if args.build:
        appliance.build_spec.context(args.build_dir).build(["initramfs"])
    tests = catalog(args.binary, metadata=True)
    args.tests, unknown = canonicalize_tests(args.tests, tests)
    if unknown or len(set(args.tests)) != len(args.tests):
        raise RuntimeError("Unknown or duplicate test selection; use --list")
    appliance.preflight(args)
    return launch(appliance, args, args.tests or list(tests), tests)


def main(appliance, argv=None):
    """Run with termination cleanup and report failures as infrastructure errors."""
    process.install_termination_as_interrupt()
    argv = list(sys.argv[1:] if argv is None else argv)
    try:
        return run(appliance, argv)
    except (OSError, RuntimeError, subprocess.SubprocessError, ImportError,
            AttributeError, ValueError, TypeError, SyntaxError) as error:
        print(f"[INFRA] {error}", file=sys.stderr)
        return 2


def execute_main(appliance, argv=None):
    """Run appliance.execute() and report a return or failure as infrastructure."""
    argv = list(sys.argv[1:] if argv is None else argv)
    try:
        appliance.execute(argv)
        raise RuntimeError("Appliance execute() returned without replacing the process")
    except (OSError, RuntimeError, subprocess.SubprocessError, ImportError,
            AttributeError, ValueError, TypeError, SyntaxError) as error:
        print(f"[INFRA] {error}", file=sys.stderr)
        return 2
