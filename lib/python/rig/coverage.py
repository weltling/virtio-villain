# SPDX-License-Identifier: Apache-2.0
"""LLVM coverage tools and counter based corpus selection."""

import functools
import os
import re
import shutil
import subprocess
import sys
import tempfile


class CoverageError(RuntimeError):
    """Coverage tools could not produce a usable measurement."""


@functools.lru_cache(maxsize=None)
def rustlib_bin():
    """Return the active Rust toolchain LLVM tools directory if available."""
    try:
        sysroot = subprocess.check_output(
            ["rustc", "--print", "sysroot"], text=True).strip()
        host = next(
            line.split("host: ", 1)[1].strip()
            for line in subprocess.check_output(
                ["rustc", "-vV"], text=True).splitlines()
            if line.startswith("host: "))
    except (OSError, subprocess.SubprocessError, StopIteration):
        return None
    return os.path.join(sysroot, "lib", "rustlib", host, "bin")


def find_llvm_tool(name, rustlib=None):
    """Resolve an environment override then PATH then Rust LLVM tools."""
    override = os.environ.get(name.upper().replace("-", "_"))
    if override and os.access(override, os.X_OK):
        return override
    found = shutil.which(name)
    if found:
        return found
    bindir = (rustlib or rustlib_bin)()
    if bindir:
        candidate = os.path.join(bindir, name)
        if os.access(candidate, os.X_OK):
            return candidate
    return None


def iter_toolchain_bins(rustlib=None):
    """Yield LLVM tools directories for installed Rust toolchains."""
    seen = set()
    default = (rustlib or rustlib_bin)()
    if default:
        seen.add(default)
        yield default
    try:
        listing = subprocess.check_output(
            ["rustup", "toolchain", "list"], text=True).splitlines()
    except (OSError, subprocess.SubprocessError):
        return
    for raw in listing:
        toolchain = raw.split(" ", 1)[0].strip()
        if not toolchain:
            continue
        try:
            sysroot = subprocess.check_output(
                ["rustc", f"+{toolchain}", "--print", "sysroot"], text=True,
                stderr=subprocess.DEVNULL).strip()
            host = next(
                line.split("host: ", 1)[1].strip()
                for line in subprocess.check_output(
                    ["rustc", f"+{toolchain}", "-vV"], text=True,
                    stderr=subprocess.DEVNULL).splitlines()
                if line.startswith("host: "))
        except (OSError, subprocess.SubprocessError, StopIteration):
            continue
        candidate = os.path.join(sysroot, "lib", "rustlib", host, "bin")
        if candidate not in seen:
            seen.add(candidate)
            yield candidate


def profraw_probe(binary):
    """Return a raw profile from --version or None when none is emitted.

    The caller owns the returned path.
    """
    fd, path = tempfile.mkstemp(suffix=".profraw", prefix="rig_probe_", dir=".")
    os.close(fd)
    env = os.environ.copy()
    env["LLVM_PROFILE_FILE"] = os.path.abspath(path)
    keep = False
    try:
        try:
            subprocess.run([binary, "--version"], env=env,
                           capture_output=True, timeout=30)
        except (OSError, subprocess.SubprocessError):
            return None
        keep = os.path.exists(path) and os.path.getsize(path) > 0
        return path if keep else None
    finally:
        if not keep and os.path.exists(path):
            os.unlink(path)


def has_coverage_instrumentation(binary):
    """Return True for LLVM symbols or None when symbols cannot be read."""
    nm = shutil.which("nm")
    if not nm:
        return None
    try:
        proc = subprocess.Popen([nm, binary], stdout=subprocess.PIPE,
                                stderr=subprocess.DEVNULL, text=True)
    except OSError:
        return None
    found = False
    saw_symbol = False
    try:
        for line in proc.stdout:
            saw_symbol = True
            if "__llvm_profile" in line:
                found = True
                break
    finally:
        proc.stdout.close()
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
    if found:
        return True
    return False if saw_symbol else None


def select_coverage_tools(binary, *, toolchain_bins=None, probe=None):
    """Return a matching LLVM profdata and cov pair without global state."""
    candidates = []
    env_pd = os.environ.get("LLVM_PROFDATA")
    env_cov = os.environ.get("LLVM_COV")
    if (env_pd and env_cov and os.access(env_pd, os.X_OK)
            and os.access(env_cov, os.X_OK)):
        candidates.append((env_pd, env_cov))
    path_pd = shutil.which("llvm-profdata")
    path_cov = shutil.which("llvm-cov")
    if path_pd and path_cov:
        candidates.append((path_pd, path_cov))
    for bindir in (toolchain_bins or iter_toolchain_bins)():
        pd = os.path.join(bindir, "llvm-profdata")
        cov = os.path.join(bindir, "llvm-cov")
        if os.access(pd, os.X_OK) and os.access(cov, os.X_OK):
            candidates.append((pd, cov))
    if not candidates:
        return None, None
    raw = (probe or profraw_probe)(binary)
    if raw is None:
        return candidates[0]
    try:
        for pd, cov in candidates:
            fd, out = tempfile.mkstemp(suffix=".profdata", dir=".")
            os.close(fd)
            try:
                result = subprocess.run(
                    [pd, "merge", "-sparse", raw, "-o", out],
                    capture_output=True)
                if result.returncode == 0:
                    return pd, cov
            finally:
                if os.path.exists(out):
                    os.unlink(out)
    except OSError as error:
        raise CoverageError(f"Cannot probe LLVM coverage tools: {error}") from error
    finally:
        os.unlink(raw)
    return None, None


_FUNCTION = re.compile(r"^  (.+):\s*$")


def iter_profdata_counts(lines, scope=None):
    """Yield covered function entry and block keys from profdata output."""
    func = None
    fhash = ""
    for line in lines:
        match = _FUNCTION.match(line)
        if match:
            func = match.group(1)
            fhash = ""
            continue
        if func is None or (scope and scope not in func):
            continue
        text = line.strip()
        if text.startswith("Hash:"):
            fhash = text.split(":", 1)[1].strip()
        elif text.startswith("Function count:"):
            if int(text.split(":", 1)[1]) > 0:
                yield f"{func}\t{fhash}\t-1"
        elif text.startswith("Block counts:"):
            if "[" not in text or not text.endswith("]"):
                raise ValueError("Invalid LLVM block counts")
            inside = text[text.find("[") + 1:-1]
            for index, value in enumerate(inside.split(",")):
                if value.strip() and int(value) > 0:
                    yield f"{func}\t{fhash}\t{index}"


def parse_profdata_counts(text, scope=None):
    """Return covered counter keys with optional function substring scope."""
    try:
        return set(iter_profdata_counts(text.splitlines(), scope))
    except ValueError as error:
        raise CoverageError(f"Invalid LLVM profile counters: {error}") from error


def reduce_counts_main():
    """Stream compact counter keys to stdout in a child interpreter."""
    import signal

    signal.signal(signal.SIGINT, signal.SIG_IGN)
    scope = sys.argv[1] if len(sys.argv) > 1 else None
    try:
        for edge in iter_profdata_counts(sys.stdin, scope):
            sys.stdout.write(edge + "\n")
    except BrokenPipeError:
        pass


REDUCE_COUNTS_SOURCE = (
    "import sys\n"
    f"sys.path.insert(0, {os.path.dirname(os.path.dirname(os.path.abspath(__file__)))!r})\n"
    "from rig.coverage import reduce_counts_main\n"
    "reduce_counts_main()\n"
)


def show_counts_offloaded(show_cmd, scope=None):
    """Return compact counters or None so the caller can retry in process."""
    show = None
    try:
        show = subprocess.Popen(show_cmd, stdout=subprocess.PIPE)
        try:
            reducer = subprocess.Popen(
                [sys.executable, "-c", REDUCE_COUNTS_SOURCE, scope or ""],
                stdin=show.stdout, stdout=subprocess.PIPE, text=True)
        finally:
            show.stdout.close()
        out, _ = reducer.communicate()
        if show.wait() != 0 or reducer.returncode != 0:
            return None
        return set(out.splitlines())
    except OSError:
        return None
    finally:
        if show is not None and show.poll() is None:
            show.terminate()
            show.wait()


def collect_coverage(binary, profdata_path, profraw_dir, scope=None, *,
                     profdata_tool=None, find_tool=None, offload=None,
                     parse_counts=None):
    """Merge raw profiles when needed and return covered counter keys.

    binary is retained for compatibility with callers supplying an ELF path.
    Missing profiles mean no coverage. Tool failures raise CoverageError.
    """
    raw = [os.path.join(profraw_dir, name)
           for name in os.listdir(profraw_dir) if name.endswith(".profraw")]
    if not raw:
        return set()
    tool = profdata_tool or (find_tool or find_llvm_tool)("llvm-profdata")
    if not tool:
        raise CoverageError("llvm-profdata is required to collect coverage")
    target = raw[0]
    try:
        if len(raw) > 1:
            result = subprocess.run(
                [tool, "merge", "-sparse", *raw, "-o", profdata_path],
                capture_output=True, text=True)
            if result.returncode:
                raise CoverageError(f"Cannot merge LLVM profiles: {result.stderr.strip()}")
            target = profdata_path
        command = [tool, "show", "--all-functions", "--counts", target]
        edges = (offload or show_counts_offloaded)(command, scope)
        if edges is not None:
            return edges
        result = subprocess.run(command, capture_output=True, text=True)
        if result.returncode:
            raise CoverageError(f"Cannot read LLVM counters: {result.stderr.strip()}")
        return (parse_counts or parse_profdata_counts)(result.stdout, scope)
    except OSError as error:
        raise CoverageError(f"Cannot run LLVM coverage tool: {error}") from error


class EmptyCoverageError(Exception):
    """No entry contributed coverage so corpus deletion would be unsafe."""


def select_minimal_corpus(entry_edges):
    """Select coverage contributing paths in descending edge count order."""
    covered = set()
    keep = []
    for path, edges in sorted(entry_edges, key=lambda entry: len(entry[1]), reverse=True):
        new = edges - covered
        if new:
            covered |= new
            keep.append(path)
    if not covered:
        raise EmptyCoverageError(len(entry_edges))
    return keep, covered
