# SPDX-License-Identifier: Apache-2.0
"""
virtio-villain test runner.

Spawns one VM per test to isolate VMM crashes. Collects serial output
and exit codes, prints a summary.
"""

import argparse
from contextlib import ExitStack
import json
import os
from pathlib import Path
import re
import shlex
import signal
import subprocess
import sys
import shutil
import tempfile
import threading
import time

from rig import cache, cli, control, execution, images, process
from rig import results as outcome
from rig import revision, session, sidecar
from rig.cli import (
    ShortFirstHelpFormatter, normalize_memory as _normalize_mem,
    canonicalize_tests as _canonicalize_tests,
)
from rig.console import (
    merge_streams as _merge_streams,
    restore_terminal as _restore_term, save_terminal as _save_term,
    drain_stream,
)
from villain import TAG
from villain.cli import print_banner
from rig.diagnostics import security_triage as _security_triage
from rig.host import enable_sysconfigs
from rig.process import (
    install_termination_as_interrupt as _install_termination_as_interrupt,
    kill_all_processes as _kill_all_live_procs, kill_process as _kill_proc,
)
from villain.vmm import (
    DEFAULT_VMM_TRACE_FILE, CloudHypervisor, Qemu, QemuMicrovm,
    detect_vmm, fetch_kernel,
)

_SCRIPT_DIR = str(Path(__file__).resolve().parents[3])

sys.stdout.reconfigure(line_buffering=True)

_print_lock = threading.Lock()


INIT_BINARY = os.path.join(_SCRIPT_DIR, "target", "init")
INITRAMFS = os.path.join(_SCRIPT_DIR, "target", "initramfs.cpio.gz")
DISK_SIZE = 16 * 1024 * 1024  # 16 MiB
PMEM_SIZE = 128 * 1024 * 1024
DISK_FORMATS = images.FORMATS


def get_test_list(init_binary=INIT_BINARY):
    """Get available tests by running target/init --list-tsv on the host.

    Returns (list of test IDs, dict mapping ID to (desc, ver, section),
    dict mapping ID to {device_id, flags}).
    The --list-tsv output is TAB separated:
        name<TAB>desc<TAB>version<TAB>section[<TAB>device_id<TAB>flags]
    """
    result = subprocess.run(
        [init_binary, "--list-tsv"],
        capture_output=True, text=True
    )
    if result.returncode != 0:
        sys.exit(f"Failed to list tests: {result.stderr}")
    tests = []
    info = {}
    meta = {}
    for line in result.stdout.splitlines():
        if not line:
            continue
        fields = line.split("\t")
        if len(fields) < 4:
            continue
        tid, desc, ver, sec = fields[0], fields[1], fields[2], fields[3]
        tests.append(tid)
        info[tid] = (desc, ver, sec)
        if len(fields) >= 6:
            meta[tid] = {
                "device_id": int(fields[4], 16),
                "flags": int(fields[5]),
                "required_features": int(fields[6], 16) if len(fields) >= 7 else 0,
                "min_queues": int(fields[7]) if len(fields) >= 8 else 0,
            }
    return tests, info, meta


_LOG_PATTERNS = (r"cloud-hypervisor:[^\n]*(?:\n|$)", outcome.KERNEL_LOG)


def _parse_result(output, returncode):
    return outcome.parse_verdict(output, returncode, TAG, _LOG_PATTERNS)


def _parse_batch_results(output, test_names):
    return outcome.parse_batch(output, test_names, _LOG_PATTERNS)


def _clean_result_output(output):
    return outcome.clean_output(output, _LOG_PATTERNS)


def _find_virtiofsd():
    """Locate a virtiofsd binary on the host. Returns path or None.

    Checked locations in order. The first match wins.
    """
    for cand in ("virtiofsd",
                 "/usr/libexec/virtiofsd",
                 "/usr/lib/virtiofsd",
                 "/usr/lib/qemu/virtiofsd"):
        p = shutil.which(cand) if "/" not in cand else cand
        if p and os.path.exists(p) and os.access(p, os.X_OK):
            return p
    return None


# Default timeout for VMM API control calls. Scaled at startup by the
# host oversubscription factor so sidecars do not flake with a hard
# 5s ceiling when ch-remote and the CH API thread are CPU starved.
_VM_API_TIMEOUT = 5.0
_SIDECAR_JOIN_TIMEOUT = 5.0
_PROBE_CACHE_DIR = f"/dev/shm/virtio-villain-probes-{os.getuid()}"


def _probe_cache_key(backend, kernel, initramfs, opts):
    return cache.key((backend.binary, kernel, initramfs, __file__),
                     (backend.name, opts))


def _probe_records(output):
    records = []
    cleaned = _clean_result_output(output.decode(errors="replace"))
    for line in cleaned.splitlines():
        if not line.startswith("PROBE\t"):
            continue
        parts = line.split("\t")
        if len(parts) < 4:
            raise ValueError(f"incomplete probe record: {line!r}")
        records.append((
            int(parts[1], 16), int(parts[2], 16), int(parts[3]),
            int(parts[4]) if len(parts) >= 5 else 1,
            int(parts[5]) if len(parts) >= 6 else 1))
    if not records:
        raise ValueError("probe returned no device records")
    return records


def _probe_payload(records):
    return "".join(
        f"PROBE\t{dev:x}\t{features:x}\t{queues}\t{isr}\t{cfg}\n"
        for dev, features, queues, isr, cfg in records).encode()


def _cached_probe(key, probe, decode=_probe_records, encode=_probe_payload):
    """Reuse shared probe results independently of the launching process."""
    return cache.shared(_PROBE_CACHE_DIR, key, probe, decode, encode)


def _mmio_boots(backend, kernel, initramfs):
    def probe():
        with tempfile.TemporaryDirectory(prefix="vv-mmio-boot-") as directory:
            disk = os.path.join(directory, "disk.raw")
            images.create_raw(disk, DISK_SIZE)
            command = backend.build_cmd(
                kernel, initramfs, disk,
                f"console={backend.console_device} vv.test=list")
            try:
                result = process.capture(command, timeout=2)
                return result.stdout
            except subprocess.TimeoutExpired as error:
                return error.stdout or b""
            except OSError as error:
                print(f"Note: MMIO boot probe failed: {error}",
                      file=sys.stderr)
                return b""

    def ready(output):
        return True if outcome.guest_marker(TAG).encode() in output else None

    try:
        return bool(_cached_probe(
            lambda: _probe_cache_key(
                backend, kernel, initramfs, {"probe": "mmio-boot"}),
            probe, decode=ready, encode=lambda result: outcome.guest_marker(TAG).encode()))
    except (OSError, ValueError, RuntimeError) as error:
        print(f"Warning: MMIO boot probe cache unavailable: {error}. "
              "Checking boot without cache.", file=sys.stderr)
        return bool(ready(probe()))


def vm_api(api_socket, backend, command, args=None, timeout=None):
    """Send a control request to a running VM through its API socket.

    Cloud Hypervisor runs the ch-remote subcommand with args passed
    verbatim and returns the CompletedProcess. QEMU executes the QMP
    command with the args dict and returns the reply.
    """
    if timeout is None:
        timeout = _VM_API_TIMEOUT
    if isinstance(backend, CloudHypervisor):
        return control.ch_remote(backend.binary, api_socket, command, args,
                                 timeout=timeout)
    if isinstance(backend, (Qemu, QemuMicrovm)):
        return control.qmp(api_socket, command, args, timeout=timeout)
    raise ValueError(f"vm_api unsupported backend: {backend}")


class _Ctx(sidecar.Context):
    """Sidecar context whose default control channel is ch-remote or QMP."""

    def default_control(self, command, args, timeout):
        return vm_api(self.api_sock, self.backend, command, args, timeout=timeout)


def _find_sidecar(test_name):
    """Return the sidecar next to the C source of test_name, or None."""
    directory = _test_dir(test_name)
    if not directory:
        return None
    return sidecar.find(os.path.join(_SCRIPT_DIR, "tests", directory), test_name)


def _load_sidecar(path):
    return sidecar.load(path, TAG)


def run_test(backend, kernel, test_name, timeout, verbose=0, console=False,
             disk_format="raw", opts=None, stop=None):
    """Run one or more tests in a fresh VM.

    test_name is a single test ID string or a list of IDs. When a
    list is given, the tests are submitted as a comma separated
    batch and each gets its own verdict line in the output. Sidecar
    scripts are only supported for single test runs.

    opts["initramfs"] selects a guest archive without changing source paths.

    Returns a list of (name, status, output) tuples.
    """
    if stop is not None and stop.is_set():
        raise KeyboardInterrupt
    if isinstance(test_name, str):
        test_names = [test_name]
    else:
        test_names = list(test_name)
    batch = len(test_names) > 1
    sidecar_path = _find_sidecar(test_names[0]) if not batch else None
    sidecar_mod = _load_sidecar(sidecar_path) if sidecar_path else None
    if sidecar_mod is not None:
        reason = sidecar.unavailable(
            sidecar_mod, sidecar_path, backend.name,
            lambda tool: (control.find_ch_remote(backend.binary)
                          if backend.name == "ch" and tool == "ch-remote"
                          else shutil.which(tool)))
        if reason:
            return [(test_names[0], "SKIP", f"[{TAG}-sidecar] SKIP: {reason}\n")]
    # A batch runs every test in one VM, so the timeout budget scales
    # with the number of tests. A single per test timeout routinely
    # trips under heavy parallelism and kills the VM mid batch, wedging
    # the tests that had not run yet. A single test keeps its own
    # budget since the factor is one.
    effective_timeout = timeout * len(test_names)
    suffix = {"raw": ".raw", "qcow2": ".qcow2", "vhd": ".vhd",
              "vhdx": ".vhdx"}[disk_format]
    disk_path = tempfile.mktemp(suffix=suffix)
    images.create(disk_path, DISK_SIZE, image_format=disk_format)

    # Optional per test sidecar (single test only). It may declare launch
    # requirements via vmm_config() and/or a run(ctx) host actor.
    sidecar_cfg = {}
    if sidecar_mod is not None and hasattr(sidecar_mod, "vmm_config"):
        sidecar_cfg = sidecar_mod.vmm_config() or {}

    # Guest kernel initcalls to skip. The block device is always present,
    # so keep its guest driver from claiming it. A test whose sidecar
    # drives a device the kernel would otherwise own adds more here (for
    # example the net repro that owns the net and iommu devices itself).
    skip_initcalls = [
        "virtio_blk_init",
        "virtio_scsi_init",
        "virtio_net_driver_init",
        "virtio_console_init",
        "virtio_balloon_driver_init",
        "virtio_rng_driver_init",
        "virtio_mem_driver_init",
        "virtio_pmem_driver_init",
        "virtio_iommu_drv_init",
        "virtio_fs_init",
        "p9_virtio_init",
        "virtio_vsock_init",
        "virtio_rtc_drv_init",
        "virtio_watchdog_driver_init",
        "virtio_input_driver_init",
        "virtio_crypto_driver_init",
        # Subsystems unused by the harness
        "ext4_init_fs",
        "fuse_init",
        "audit_init",
        "cpufreq_core_init",
    ]
    skip_initcalls += list(sidecar_cfg.get("skip_initcalls", []))
    wait_scale = (opts or {}).get("wait_scale", 1)
    transport = "mmio" if backend.name == "qemu-mmio" else "pci"
    cmdline = (f"console={backend.console_device} "
               f"initcall_blacklist={','.join(skip_initcalls)} "
               f"vv.wait_scale={wait_scale} "
               f"vv.transport={transport} "
               f"vv.test={','.join(test_names)}")
    # Create pmem backing file
    pmem_path = disk_path.rsplit(".", 1)[0] + ".pmem"
    images.create_raw(pmem_path, PMEM_SIZE)
    # Copy so per test mutations do not leak into the shared opts
    # dict that the caller reuses across every test.
    opts = dict(opts) if opts else {}
    opts["pmem_path"] = pmem_path

    # Create the virtio-scsi backing file so a SCSI READ has real data
    # to return from the block backend.
    scsi_path = disk_path.rsplit(".", 1)[0] + ".scsi"
    images.create_raw(scsi_path, DISK_SIZE)
    opts["scsi_path"] = scsi_path
    # Second backing file for the 4K block LUN at LUN 1.
    scsi_path2 = disk_path.rsplit(".", 1)[0] + ".scsi2"
    images.create_raw(scsi_path2, DISK_SIZE)
    opts["scsi_path2"] = scsi_path2

    api_socket = None
    openvmm_control = bool(opts.get("api_enabled") and backend.name == "openvmm")
    if opts.get("api_enabled") and backend.name in ("ch", "qemu", "qemu-mmio"):
        api_socket = disk_path.rsplit(".", 1)[0] + ".api"
        opts["api_socket"] = api_socket
    else:
        opts.pop("api_socket", None)
    opts.pop("api_enabled", None)

    # Spawn virtiofsd if this test targets virtio-fs and a daemon is
    # available. The shared directory is a fresh empty tmpdir per test.
    fs_proc = None
    fs_socket = None
    fs_sharedir = None
    if test_names[0].upper().startswith("F"):
        fs_daemon = _find_virtiofsd()
        if fs_daemon:
            fs_socket = disk_path.rsplit(".", 1)[0] + ".fsd"
            fs_sharedir = tempfile.mkdtemp(prefix="vvfs.")
            fs_proc = subprocess.Popen(
                [fs_daemon, "--socket-path", fs_socket,
                 "--shared-dir", fs_sharedir,
                 "--cache", "never"],
                stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                start_new_session=True,
            )
            # Wait briefly for the socket to appear so CH/QEMU can connect.
            for _ in range(50):
                if os.path.exists(fs_socket):
                    break
                time.sleep(0.02)
            opts["fs_socket"] = fs_socket
    p9_sharedir = None
    if test_names[0].upper().startswith("PLAN9"):
        p9_sharedir = tempfile.mkdtemp(prefix="vvp9.")
        opts["p9_sharedir"] = p9_sharedir
    # Apply any VMM opts the sidecar declared (for example placing the
    # net device behind the vIOMMU). These are generic opts the backend
    # build_cmd already understands, so the runner stays test agnostic.
    for key, value in sidecar_cfg.get("opts", {}).items():
        opts[key] = value
    cmd = backend.build_cmd(
        kernel, opts.get("initramfs", INITRAMFS), disk_path, cmdline, opts)

    if verbose >= 1:
        with _print_lock:
            print(f"  $ {shlex.join(cmd)}")

    # Stop the VM once every test printed its verdict, since not every
    # VMM cleanly exits on guest reboot (notably CH on triple fault, and
    # any teardown wedged by a test).
    scanner = outcome.VerdictScanner(test_names, _LOG_PATTERNS)

    saved_term = _save_term() if console else None
    proc = None
    openvmm_master = None
    processes = ExitStack()
    actor = sidecar.Actor(TAG, console)
    sidecar_tmpdir = None
    output_lock = threading.Lock()
    output = ""
    parse_text = ""
    status = "FAIL"
    # The VMM writes the guest serial, which carries the verdict
    # markers, to its stdout, and its own log lines to stderr. Merging
    # the two into one pipe lets a log line splice into a marker at a
    # byte boundary and corrupt it, which surfaces as a spurious WEDGED
    # for whichever test provoked a VMM log at verdict time. Keep stderr
    # on its own pipe so the marker stream stays clean, and drain it in
    # a thread. In console mode the drain thread also streams stderr live.
    err_chunks = []
    err_thread = None
    try:
        old_sigint = None
        if console:
            old_sigint = signal.signal(signal.SIGINT, signal.SIG_IGN)
        proc, openvmm_master = processes.enter_context(process.spawn(
            cmd, terminal=backend.name == "openvmm", start_new_session=not console,
            stop=stop, stdout=subprocess.PIPE, stderr=subprocess.PIPE))
        if proc.stderr is not None:
            err_thread = threading.Thread(
                target=drain_stream,
                args=(proc.stderr, err_chunks, console),
                name=f"stderr-{test_names[0]}", daemon=True)
            err_thread.start()
        chunks = []
        if sidecar_mod is not None and hasattr(sidecar_mod, "run"):
            sidecar_tmpdir = tempfile.mkdtemp(prefix=f"vv-sc-{test_names[0]}.")
            ctx = _Ctx(
                test_id=test_names[0],
                backend=backend,
                vmm_pid=proc.pid,
                tmpdir=sidecar_tmpdir,
                api_sock="repl" if openvmm_control else opts.get("api_socket"),
                disk=disk_path,
                log=actor.log,
                output_buf=chunks,
                output_lock=output_lock,
                stop_event=actor.stop,
            )
            if openvmm_control:
                repl = control.OpenVmmConsole(
                    proc, openvmm_master, chunks, err_chunks,
                    err_thread.is_alive)

                def _openvmm_command(command, arguments, timeout):
                    try:
                        return repl.command(
                            command, arguments,
                            timeout=_VM_API_TIMEOUT if timeout is None else timeout)
                    except control.Unsupported as error:
                        ctx.skip(f"OpenVMM {command} unavailable: {error}")

                ctx._control = _openvmm_command

            actor.start(sidecar_mod, ctx, test_names[0])

        def _on_chunk(chunk):
            if console:
                sys.stdout.buffer.write(chunk)
                sys.stdout.buffer.flush()
            with output_lock:
                chunks.append(chunk)
                joined = b"" if scanner.done else b"".join(chunks)
            return scanner.complete(joined)

        timed_out = process.watch(
            proc, effective_timeout, _on_chunk,
            proc.kill if console else _kill_proc)
        if old_sigint is not None:
            signal.signal(signal.SIGINT, old_sigint)
        if timed_out:
            raise subprocess.TimeoutExpired(cmd, effective_timeout)
        if err_thread is not None:
            err_thread.join(timeout=5)
        parse_text = b"".join(chunks).decode(errors="replace")
        status = _parse_result(parse_text, proc.returncode)
        output = _merge_streams(parse_text, err_chunks)
    except subprocess.TimeoutExpired:
        if proc:
            proc.kill()
            proc.wait()
        if err_thread is not None:
            err_thread.join(timeout=5)
        # Keep everything the VM already printed. A batch runs many
        # tests in one VM, so discarding the captured output here would
        # erase the verdicts of tests that already reported and mark the
        # whole batch WEDGED. Preserve the real output so only the tests
        # that never printed a marker stay WEDGED; append a timeout note
        # for the single test case where the run itself is the failure.
        parse_text = (b"".join(chunks).decode(errors="replace")
                      + outcome.timeout_note(TAG, effective_timeout))
        output = _merge_streams(parse_text, err_chunks)
        status = "FAIL"
    except KeyboardInterrupt:
        if proc:
            if console:
                proc.kill()
            else:
                _kill_proc(proc)
            proc.wait()
        raise
    except Exception as e:
        output = str(e)
        status = "FAIL"
    finally:
        if proc and proc.poll() is None:
            _kill_proc(proc, process_group=not console or backend.name == "openvmm")
        if err_thread is not None and err_thread.is_alive():
            err_thread.join(timeout=5)
        status, extra = actor.finish(
            status, _SIDECAR_JOIN_TIMEOUT,
            lambda: re.search(r"\[SKIP\]\s+" + re.escape(test_names[0])
                              + r"\s+\(no device 0x[0-9a-fA-F]+\)", parse_text))
        output += extra
        if sidecar_tmpdir:
            shutil.rmtree(sidecar_tmpdir, ignore_errors=True)
        processes.close()
        _restore_term(saved_term)
        if console:
            signal.signal(signal.SIGINT, signal.default_int_handler)
        if fs_proc:
            try:
                fs_proc.terminate()
                fs_proc.wait(timeout=2)
            except (subprocess.TimeoutExpired, OSError):
                try:
                    fs_proc.kill()
                except OSError:
                    pass
        if fs_socket:
            try:
                os.unlink(fs_socket)
            except FileNotFoundError:
                pass
            try:
                os.unlink(fs_socket + ".pid")
            except FileNotFoundError:
                pass
        if fs_sharedir:
            shutil.rmtree(fs_sharedir, ignore_errors=True)
        if p9_sharedir:
            shutil.rmtree(p9_sharedir, ignore_errors=True)
        os.unlink(disk_path)
        try:
            os.unlink(pmem_path)
        except FileNotFoundError:
            pass
        try:
            os.unlink(scsi_path)
        except FileNotFoundError:
            pass
        try:
            os.unlink(scsi_path2)
        except FileNotFoundError:
            pass
        if api_socket:
            try:
                os.unlink(api_socket)
            except FileNotFoundError:
                pass
        vsock_sock = disk_path.replace(suffix, ".vsock")
        try:
            os.unlink(vsock_sock)
        except FileNotFoundError:
            pass

    if batch:
        verdicts = _parse_batch_results(parse_text, test_names)
        return [(n, verdicts[n], output) for n in test_names]
    return [(test_names[0], status, output)]


def _solo(backend, kernel, timeout, verbose, disk_format, opts):
    """Return a function that reruns one test alone."""
    def rerun(name):
        return run_test(backend, kernel, name, timeout, verbose, False, disk_format, opts)
    return rerun


def _retry_wedged(batch_results, backend, kernel, timeout, verbose, disk_format, opts):
    """Rerun WEDGED tests of a batch alone."""
    return session.retry_wedged(
        batch_results, _solo(backend, kernel, timeout, verbose, disk_format, opts), TAG)


# Maps test name prefix (leading uppercase letters) to the source
# directory under tests/. Keep in sync with the layout in README.md.
PREFIX_DIR = {
    "T": "vring",
    "P": "packed",
    "PCI": "pci",
    "M": "mmio",
    "S": "state",
    "A": "admin",
    "B": "blk",
    "Z": "blk",
    "SCSI": "scsi",
    "N": "net",
    "C": "console",
    "RNG": "rng",
    "V": "vsock",
    "L": "balloon",
    "E": "pmem",
    "R": "mem",
    "D": "watchdog",
    "I": "iommu",
    "RTC": "rtc",
    "F": "fs",
    "PLAN9": "plan9",
    "CR": "crypto",
    "SND": "sound",
}

# Reverse: directory name to set of accepted prefixes.
DIR_PREFIXES = {}
for _p, _d in PREFIX_DIR.items():
    DIR_PREFIXES.setdefault(_d, set()).add(_p)

# Maps test name prefix to the PCI device ID that must be present.
# Transport tests (T, PCI, S) use BLK as the default probe device.
PREFIX_DEVICE_ID = {
    "B": 0x1042, "Z": 0x1042,   # blk
    "SCSI": 0x1048,             # scsi
    "N": 0x1041,                 # net
    "C": 0x1043,                 # console
    "RNG": 0x1044,               # rng
    "L": 0x1045,                 # balloon
    "V": 0x1053,                 # vsock
    "I": 0x1057,                 # iommu
    "R": 0x1058,                 # mem
    "E": 0x105b,                 # pmem
    "D": 0x1063,                 # watchdog
    "RTC": 0x1051,               # rtc
    "F": 0x105a,                 # fs
    "PLAN9": 0x1049,             # 9p
    "CR": 0x1054,                # crypto
    "SND": 0x1059,               # sound
}


def _test_prefix(name):
    """Return the recognized leading test prefix, or ''."""
    m = re.match(r"^(?:PLAN9|[A-Z]+)", name)
    return m.group(0) if m else ""


def _test_dir(name):
    """Return source directory for a test name, or None if unknown.

    Matches the longest known prefix so that 'RTC0016' maps to 'rtc'
    rather than 'R' or 'RT'.
    """
    pref = _test_prefix(name)
    while pref:
        if pref in PREFIX_DIR:
            return PREFIX_DIR[pref]
        pref = pref[:-1]
    return None


def filter_tests(tests, includes, excludes, dirs, exclude_dirs):
    """Apply include and exclude globs and test directory filters."""
    return cli.select_tests(tests, includes, excludes, dirs, exclude_dirs,
                            group_of=_test_dir, known_groups=DIR_PREFIXES)


def _apply_retries(batch_results, retries, backend, kernel, timeout,
                   verbose, disk_format, opts, batched=False):
    """Rerun failing tests alone to absorb transient failures."""
    return session.retry_failures(
        batch_results, retries, _solo(backend, kernel, timeout, verbose, disk_format, opts),
        TAG, batched)


def build_results_doc(results, test_info, *, backend_name, vmm, rig=None):
    """Normalize run results into the virtio-villain report document."""
    return outcome.results_doc(results, test_info, tool="virtio-villain", tag=TAG,
                               backend=backend_name, vmm=vmm,
                               triage=_security_triage, rig=rig)


def _qemu_aio_forces_direct(backend_name, io_engine, direct):
    """Whether the runner must enable direct IO implicitly and warn.

    QEMU aio=native needs O_DIRECT, so selecting the aio engine turns
    direct IO on, but only for the QEMU backends. CH has no such
    requirement, so a CH run must not print the note.
    """
    return (io_engine == "aio" and not direct
            and backend_name.startswith("qemu"))


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="virtio-villain test runner",
        formatter_class=ShortFirstHelpFormatter,
        add_help=False,
        epilog=(
            "examples\n"
            "  run -m ./cloud-hypervisor\n"
            "        run all tests on Cloud Hypervisor\n"
            "  run -m ./qemu-system-x86_64 --order fast -j 4\n"
            "        QEMU, pool friendly order, four in parallel\n"
            "  run -m ./cloud-hypervisor -i 'B*' -x 'B02*'\n"
            "        block tests, excluding the B02 hotplug family\n"
            "  run -m ./qemu-system-x86_64 --io-engine io_uring B0001\n"
            "        one test with the io_uring block engine\n"
        ),
    )

    g_vmm = parser.add_argument_group("VMM and guest")
    g_vmm.add_argument("-m", "--vmm", required=True, metavar="PATH",
                       help="Path to the VMM binary (required)")
    g_vmm.add_argument("-k", "--kernel", default=None, metavar="PATH",
                       help="Guest kernel, fetched automatically if omitted")
    g_vmm.add_argument("--transport", choices=("pci", "mmio"), default=None,
                       help="Select the QEMU virtio transport")
    g_vmm.add_argument("--accel", choices=("kvm", "tcg"), default=None,
                       help="QEMU accelerator (default: kvm)")
    g_vmm.add_argument("--init", default=None, metavar="PATH",
                       help="Host executable for test discovery "
                            "(default: target/init)")
    g_vmm.add_argument("--initramfs", default=INITRAMFS, metavar="PATH",
                       help="Guest archive (default: target/initramfs.cpio.gz)")
    g_vmm.add_argument("-s", "--cpus", type=int, default=None, metavar="N",
                       help="vCPUs per VM (default: 4 CH, 1 QEMU)")
    g_vmm.add_argument("-M", "--memory", default="512M", type=_normalize_mem,
                       metavar="SIZE",
                       help="Guest memory size (default: 512M)")
    g_vmm.add_argument("-d", "--disk-type", choices=DISK_FORMATS,
                       default="raw",
                       help="Disk image format (default: raw)")
    g_vmm.add_argument("--blk-queues", type=int, default=4, metavar="N",
                       help="Block device queues (default: 4)")
    g_vmm.add_argument("--net-queues", type=int, default=4, metavar="N",
                       help="Net device queue pairs (default: 4)")
    g_vmm.add_argument("--packed", action="store_true", default=True,
                       help="Use packed virtqueues (default)")
    g_vmm.add_argument("--no-packed", action="store_true",
                       help="Use split virtqueues")
    g_vmm.add_argument("--io-engine",
                       choices=["default", "io_uring", "aio", "sync"],
                       default="default",
                       help="Block IO engine, one of default, io_uring, aio "
                            "(Linux AIO) or sync (default: default)")
    g_vmm.add_argument("--direct", action="store_true",
                       help="Open block backing files with O_DIRECT")

    g_sel = parser.add_argument_group("test selection")
    g_sel.add_argument("tests", nargs="*", metavar="TEST",
                       help="Test IDs to run (default: all)")
    g_sel.add_argument("-i", "--include", action="append", default=[],
                       metavar="GLOB",
                       help="Run tests matching shell GLOB, repeatable")
    g_sel.add_argument("-x", "--exclude", action="append", default=[],
                       metavar="GLOB",
                       help="Skip tests matching shell GLOB, repeatable")
    g_sel.add_argument("--dir", action="append", default=[], dest="dirs",
                       metavar="NAME",
                       help="Run tests from directory NAME under tests/, "
                            "repeatable")
    g_sel.add_argument("--exclude-dir", action="append", default=[],
                       metavar="NAME",
                       help="Skip tests from directory NAME, repeatable")
    g_sel.add_argument("--skip-unsupported", action="store_true",
                       help="Probe the VMM and drop tests it cannot run")
    g_sel.add_argument("--order",
                       choices=["default", "fast", "alpha", "random",
                                "reverse"],
                       default="default",
                       help="Execution order, one of default, fast, alpha, "
                            "random or reverse (default: default)")
    g_sel.add_argument("--batch", type=int, default=0, metavar="N",
                       help="Run N tests per VM boot, 0 disables (default: 0)")

    g_exec = parser.add_argument_group("execution")
    g_exec.add_argument("-j", "--jobs", type=int, default=1, metavar="N",
                        help="Run N tests in parallel (default: 1)")
    g_exec.add_argument("-t", "--timeout", type=int, default=30,
                        metavar="SEC",
                        help="Per test timeout in seconds (default: 30)")
    g_exec.add_argument("--retries", type=int, default=0, metavar="N",
                        help="Retry a failing test up to N times to spot "
                             "flakiness (default: 0)")

    g_out = parser.add_argument_group("output and reporting")
    g_out.add_argument("-c", "--console", action="store_true",
                       help="Stream VM output directly to stdout")
    g_out.add_argument("-l", "--log-dir", default=None, metavar="DIR",
                       help="Save per test output into this directory")
    g_out.add_argument("-v", "--verbose", action="count", default=0,
                       help="Increase verbosity (-v commands, -vv full "
                            "output)")
    g_out.add_argument("--format", choices=["text", "json", "junit"],
                       default="text",
                       help="Report format, one of text, json or junit "
                            "(default: text)")
    g_out.add_argument("--output", default=None, metavar="FILE",
                       help="Write the report to FILE instead of stdout")

    g_diag = parser.add_argument_group("diagnostics and host")
    g_diag.add_argument("--vmm-trace", action="append", default=[],
                        metavar="EVENTS",
                        help="Enable VMM tracepoints, comma separated globs, "
                             "repeatable")
    g_diag.add_argument("--vmm-trace-file", default=None, metavar="PATH",
                        help=f"Trace log path for --vmm-trace "
                             f"(default: {DEFAULT_VMM_TRACE_FILE})")
    g_diag.add_argument("--apply-sysconfig", action="store_true",
                        help="Apply sanitizer host settings via sudo, "
                             "reverted on exit")
    g_diag.add_argument("--no-api-socket", action="store_true",
                        help="Disable the per VM control socket")

    g_other = parser.add_argument_group("other")
    g_other.add_argument("-h", "--help", action="help",
                         default=argparse.SUPPRESS,
                         help="Show this help message and exit")
    args = parser.parse_args(argv)
    if args.init is not None:
        if not os.path.isfile(args.init) or not os.access(args.init, os.X_OK):
            sys.exit(f"{args.init} is not an executable init binary")
    print_banner(sys.stderr, init_binary=args.init or INIT_BINARY)

    _install_termination_as_interrupt()

    if args.retries < 0:
        sys.exit("--retries must not be negative")

    if args.apply_sysconfig:
        enable_sysconfigs(args.vmm)

    machine_report = args.format != "text"
    human = sys.stderr if (machine_report and not args.output) else sys.stdout
    profraw_dir = os.path.join(_SCRIPT_DIR, "target", "profraw")
    os.makedirs(profraw_dir, exist_ok=True)
    os.environ["LLVM_PROFILE_FILE"] = os.path.join(
        profraw_dir, "%m_%p.profraw")

    if args.no_packed:
        args.packed = False
        if not args.exclude_dir:
            args.exclude_dir = []
        args.exclude_dir.append("packed")

    backend = detect_vmm(args.vmm)
    if args.transport is not None:
        if not isinstance(backend, Qemu):
            sys.exit("--transport is only supported for QEMU")
        if args.transport == "mmio":
            backend = QemuMicrovm(args.vmm)
    if args.accel is not None and not isinstance(backend, (Qemu, QemuMicrovm)):
        sys.exit("--accel is only supported for QEMU")
    kernel = args.kernel

    vmm_trace = []
    for spec in args.vmm_trace:
        vmm_trace += [e.strip() for e in spec.split(",") if e.strip()]
    if vmm_trace and not backend.supports_trace:
        sys.exit(f"--vmm-trace is not supported by the '{backend.name}' "
                 f"backend")

    vm_opts = {
        "initramfs": args.initramfs,
        "cpus": args.cpus if args.cpus else (
            4 if backend.name in ("ch", "openvmm") else 1),
        "memory": args.memory,
        "blk_queues": args.blk_queues,
        "net_queues": args.net_queues,
        "packed": args.packed,
        "api_enabled": not args.no_api_socket,
        "vmm_trace": vmm_trace,
        "vmm_trace_file": args.vmm_trace_file,
        "io_engine": args.io_engine,
        "direct": args.direct,
    }
    if args.accel is not None:
        vm_opts["accel"] = args.accel

    # Scale the per VM wall clock deadline by the host oversubscription
    # factor. When the user requests more total guest vCPUs than the
    # host has cores, each VM thread gets only a fraction of real CPU
    # time, so a test that normally completes in a few seconds of wall
    # clock can exceed the fixed --timeout and be killed before it can
    # emit a verdict marker. That manifests as random WEDGED results
    # across unrelated tests. Honor an explicit user override by only
    # extending, never shrinking, the requested timeout.
    host_cpus = os.cpu_count() or 1
    per_vm_cpus = max(1, int(vm_opts["cpus"]))
    oversub = execution.oversubscription(args.jobs, per_vm_cpus, host_cpus)
    scaled_timeout = int(args.timeout * oversub)
    if scaled_timeout > args.timeout:
        print(f"Note: scaling per test timeout from {args.timeout}s to "
              f"{scaled_timeout}s for oversubscription factor "
              f"{oversub:.1f}x ({args.jobs} jobs x {per_vm_cpus} vCPUs "
              f"on {host_cpus} host CPUs)",
              file=sys.stderr)
        args.timeout = scaled_timeout

    # Propagate the oversubscription factor to the guest so the positive
    # wait helpers extend their window under the same CPU starvation. A
    # device response that arrives late because the guest vCPUs are
    # starved is then still caught instead of being misread as silence
    # and reported as a spurious REJECT. The expect reject path in the
    # guest ignores this and keeps its short silence window.
    vm_opts["wait_scale"] = max(1, int(oversub))

    # Scale the sidecar VMM API call timeout by the same factor so
    # ch-remote and the CH API thread have headroom when CPU starved.
    global _VM_API_TIMEOUT
    _VM_API_TIMEOUT = 5.0 * oversub

    # QEMU refuses aio=native without O_DIRECT, so the aio engine turns
    # direct IO on. Warn when the QEMU backend does so implicitly.
    if _qemu_aio_forces_direct(backend.name, args.io_engine, args.direct):
        print("Note: --io-engine aio requires direct IO on QEMU, "
              "enabling cache.direct=on", file=sys.stderr)

    if args.log_dir:
        os.makedirs(args.log_dir, exist_ok=True)

    if not os.path.isfile(args.initramfs):
        sys.exit(f"{args.initramfs} not found. Run 'make initramfs' first "
                 "or select an archive with --initramfs.")
    try:
        rig_revision = revision.check(os.path.dirname(os.path.abspath(args.initramfs)))
    except RuntimeError as error:
        sys.exit(f"error: {error}")

    if args.tests:
        tests = args.tests
        if args.init is not None:
            known, test_info, _test_meta = get_test_list(args.init)
        else:
            try:
                known, test_info, _test_meta = get_test_list()
            except (FileNotFoundError, OSError, SystemExit):
                known, test_info, _test_meta = [], {}, {}
        if known and not os.environ.get("VV_ALLOW_UNKNOWN_TESTS"):
            tests, unknown = _canonicalize_tests(tests, known)
            if unknown:
                sys.exit(f"Unknown test name(s): {', '.join(unknown)}")
    else:
        tests, test_info, _test_meta = get_test_list(args.init or INIT_BINARY)

    tests = filter_tests(tests, args.include, args.exclude,
                         args.dirs, args.exclude_dir)

    if not tests:
        sys.exit("No tests found.")

    if args.skip_unsupported:
        supported_tests = []
        for name in tests:
            sidecar_path = _find_sidecar(name)
            sidecar = _load_sidecar(sidecar_path) if sidecar_path else None
            supported = getattr(sidecar, "SUPPORTED_BACKENDS", None)
            if supported is None or backend.name in supported:
                supported_tests.append(name)
        if len(supported_tests) != len(tests):
            print("Note: skipping tests whose sidecars do not support "
                  f"{backend.name}.", file=human)
        tests = supported_tests

    mmio_tests = [t for t in tests if t.startswith("M")]
    skipped_mmio = []
    if mmio_tests and not backend.mmio_transport:
        reason = (
            f"MMIO transport is unavailable on the selected VMM {args.vmm}.")
        print(f"Note: skipping MMIO tests. {reason}", file=human)
        if not args.skip_unsupported:
            skipped_mmio = [(name, "SKIP", reason) for name in mmio_tests]
        tests = [t for t in tests if not t.startswith("M")]

    if tests and kernel is None:
        try:
            kernel = fetch_kernel(mmio=backend.name == "qemu-mmio")
        except RuntimeError as error:
            sys.exit(str(error))

    if backend.name == "qemu-mmio" and mmio_tests:
        probe_ok = _mmio_boots(backend, kernel, args.initramfs)
        if not probe_ok:
            reason = f"MMIO guest boot probe failed for {args.vmm}."
            print(f"Note: skipping MMIO tests. {reason}", file=human)
            skipped_mmio = [(name, "SKIP", reason) for name in mmio_tests]
            tests = [t for t in tests if not t.startswith("M")]

    # Probe VMM for available devices when --skip-unsupported is set.
    if args.skip_unsupported:
        def probe(probe_backend, probe_kernel, options):
            with tempfile.TemporaryDirectory(prefix="vv-probe-") as directory:
                probe_opts = dict(options)
                probe_disk = os.path.join(directory, "disk.raw")
                for path, size in (
                        (probe_disk, DISK_SIZE),
                        (os.path.join(directory, "pmem"), PMEM_SIZE),
                        (os.path.join(directory, "scsi"), DISK_SIZE),
                        (os.path.join(directory, "scsi2"), DISK_SIZE)):
                    images.create_raw(path, size)
                probe_opts["pmem_path"] = os.path.join(directory, "pmem")
                probe_opts["scsi_path"] = os.path.join(directory, "scsi")
                probe_opts["scsi_path2"] = os.path.join(directory, "scsi2")
                probe_opts["exit_on_guest_end"] = True
                probe_opts.pop("api_enabled", None)
                probe_opts.pop("api_socket", None)
                skip_ic = [
                    "virtio_blk_init", "virtio_scsi_init",
                    "virtio_net_driver_init",
                    "virtio_console_init", "virtio_balloon_driver_init",
                    "virtio_rng_driver_init", "virtio_mem_driver_init",
                    "virtio_pmem_driver_init", "virtio_iommu_drv_init",
                    "virtio_fs_init", "virtio_vsock_init",
                    "virtio_rtc_drv_init", "virtio_watchdog_driver_init",
                    "virtio_input_driver_init",
                ]
                transport = ("vv.transport=mmio "
                             if probe_backend.name == "qemu-mmio" else "")
                probe_cmdline = (f"console={probe_backend.console_device} "
                                 f"initcall_blacklist={','.join(skip_ic)} "
                                 f"{transport}vv.test=probe")
                probe_cmd = probe_backend.build_cmd(
                    probe_kernel, args.initramfs, probe_disk,
                    probe_cmdline, probe_opts)
                result = process.capture(
                    probe_cmd, timeout=args.timeout, terminal=probe_backend.name == "openvmm")
                cleaned = _clean_result_output(
                    result.stdout.decode(errors="replace"))
                if "PROBE\t" not in cleaned:
                    detail = (result.stdout + result.stderr).decode(
                        errors="replace").strip()
                    raise RuntimeError(
                        f"probe exited with status {result.returncode} "
                        f"without device records\n{detail[-2000:]}")
                return cleaned.encode()

        probes = {}
        filtered = []
        for t in tests:
            meta = _test_meta.get(t)
            if not meta:
                filtered.append(t)
                continue
            probe_backend, probe_kernel = backend, kernel
            options = dict(vm_opts)
            sidecar_path = _find_sidecar(t)
            if sidecar_path:
                sidecar = _load_sidecar(sidecar_path)
                if hasattr(sidecar, "vmm_config"):
                    config = sidecar.vmm_config() or {}
                    options.update(config.get("opts") or {})
            identity = (probe_backend.name, probe_kernel,
                        json.dumps(options, sort_keys=True))
            if identity not in probes:
                try:
                    records = _cached_probe(
                        lambda: _probe_cache_key(
                            probe_backend, probe_kernel,
                            args.initramfs, options),
                        lambda: probe(probe_backend, probe_kernel, options))
                    probes[identity] = {
                        dev_id: (features, nq, has_isr, has_cfg)
                        for dev_id, features, nq, has_isr, has_cfg in records}
                except (subprocess.TimeoutExpired, OSError,
                        ValueError, RuntimeError) as error:
                    print(f"Warning: capability probe unavailable for "
                          f"{probe_backend.name}: {error}. "
                          "Running without capability filtering for this "
                          "configuration.", file=human)
                    probes[identity] = None
            devices = probes[identity]
            if devices is None:
                filtered.append(t)
                continue
            dev_id = meta["device_id"]
            if dev_id and dev_id not in devices:
                continue
            features, nq, has_isr, has_cfg = devices.get(dev_id, (0, 0, 1, 1))
            required = meta["required_features"]
            if (required & features) != required:
                continue
            if nq < meta["min_queues"]:
                continue
            if (meta["flags"] & 8) and not has_isr:  # NEEDS_ISR
                continue
            if (meta["flags"] & 16) and not has_cfg:  # NEEDS_CFG
                continue
            filtered.append(t)
        skipped = len(tests) - len(filtered)
        tests = filtered
        if skipped:
            print(f"Note: {skipped} test(s) skipped "
                  f"(device or feature not available)", file=human)

    total_tests = len(tests) + len(skipped_mmio)
    print(f"Running {total_tests} test(s) against {args.vmm} ({backend.name})\n",
          file=human)

    saved_term = _save_term()
    report = session.Session(
        test_info, tests + [name for name, _, _ in skipped_mmio], tag=TAG,
        triage=_security_triage, human=human, console=args.console, log_dir=args.log_dir,
        lock=_print_lock)
    for name, status, output in skipped_mmio:
        report.report(name, status, output)

    stopped = threading.Event()
    # Sidecar tests need their own host actor and VM configuration and
    # expected failures need their own verdict, so they run alone and
    # last in the fast order.
    sidecar_ids = re.compile(r'[A-Z]+0[23]\d\d', re.IGNORECASE)

    def expected_failure(name):
        meta = _test_meta.get(name)
        return bool(meta and meta["flags"] & 4)  # TEST_FLAG_XFAIL

    def slow(name):
        return bool(sidecar_ids.match(name)
                    or name.upper().startswith(("F0", "P0", "N0", "I0"))
                    or expected_failure(name))

    tests = session.order(tests, args.order, slow)
    batch_size = args.batch
    work_items = session.batches(
        tests, batch_size,
        lambda name: bool(sidecar_ids.match(name) or _find_sidecar(name)
                          or expected_failure(name)))

    def run_item(item):
        return run_test(
            backend, kernel, item if len(item) > 1 else item[0],
            args.timeout, args.verbose, args.console, args.disk_type, vm_opts, stopped)

    def finish_results(batch_results):
        if batch_size > 1:
            batch_results = _retry_wedged(
                batch_results, backend, kernel, args.timeout, args.verbose,
                args.disk_type, vm_opts)
        if args.retries > 0:
            batch_results = _apply_retries(
                batch_results, args.retries, backend, kernel, args.timeout,
                args.verbose, args.disk_type, vm_opts, batch_size > 1)
        return batch_results

    try:
        report.run(work_items, run_item, finish_results, jobs=args.jobs,
                   total=total_tests, done=len(skipped_mmio), stop=stopped)
    except KeyboardInterrupt:
        report.clear()
        print("\nInterrupted.")
    finally:
        report.clear()
        _restore_term(saved_term)
        # Final safety net: anything still tracked gets SIGKILL'd.
        _kill_all_live_procs()

    status = report.summary()
    results = report.results

    if machine_report:
        doc = build_results_doc(results, test_info,
                                backend_name=backend.name, vmm=args.vmm, rig=rig_revision)
        report = (outcome.format_json(doc) if args.format == "json"
                  else outcome.format_junit(doc))
        if args.output:
            with open(args.output, "w") as f:
                f.write(report + "\n")
            print(f"Wrote {args.format} report to {args.output}", file=human)
        else:
            sys.stdout.write(report + "\n")

    sys.exit(status)


def entry(argv):
    """Run the tests, or print a verified kernel path for fetch-kernel."""
    if argv[:1] == ["fetch-kernel"]:
        try:
            print(fetch_kernel())
        except RuntimeError as error:
            sys.exit(str(error))
        return 0
    return main(argv)
