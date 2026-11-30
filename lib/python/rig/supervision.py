# SPDX-License-Identifier: Apache-2.0
"""Guest stream supervision with an optional concurrent host action."""

from contextlib import ExitStack
import shutil
import signal
import subprocess
import sys
import tempfile
import threading

from rig import console as terminal, control, process, results, sidecar


def execute(command, timeout, *, tag, test_id, backend, scanner, parse_result,
            actor_module=None, disk=None, api_socket=None, console=False, stop=None,
            context_factory=sidecar.Context, api_timeout=5.0, join_timeout=5.0,
            unavailable=lambda output: False):
    """Return status, guest stdout and combined output after supervised execution."""
    saved_term = terminal.save_terminal() if console else None
    old_sigint = None
    proc = None
    processes = ExitStack()
    actor = sidecar.Actor(tag, console)
    output_lock = threading.Lock()
    chunks = []
    errors = []
    error_thread = None
    output = ""
    parse_text = ""
    status = "FAIL"
    private_terminal = backend.name == "openvmm"
    try:
        if console:
            old_sigint = signal.signal(signal.SIGINT, signal.SIG_IGN)
        proc, master = processes.enter_context(process.spawn(
            command, terminal=private_terminal, start_new_session=not console,
            stop=stop, stdout=subprocess.PIPE, stderr=subprocess.PIPE))
        if proc.stderr is not None:
            error_thread = threading.Thread(
                target=terminal.drain_stream, args=(proc.stderr, errors, console),
                name=f"stderr-{test_id}", daemon=True)
            error_thread.start()
        if actor_module is not None and hasattr(actor_module, "run"):
            temporary = tempfile.mkdtemp(prefix=f"{tag}-sc-{test_id}.")
            processes.callback(shutil.rmtree, temporary)
            ctx = context_factory(
                test_id=test_id, backend=backend, vmm_pid=proc.pid, tmpdir=temporary,
                api_sock=api_socket, disk=disk, log=actor.log, output_buf=chunks,
                output_lock=output_lock, stop_event=actor.stop)
            if private_terminal and api_socket:
                repl = control.OpenVmmConsole(
                    proc, master, chunks, errors,
                    error_thread.is_alive if error_thread is not None else lambda: False)

                def request(command, arguments, timeout):
                    try:
                        return repl.command(
                            command, arguments,
                            timeout=api_timeout if timeout is None else timeout)
                    except control.Unsupported as error:
                        ctx.skip(f"OpenVMM {command} unavailable: {error}")
            else:
                def request(command, arguments, timeout):
                    return control.request(
                        api_socket, backend, command, arguments,
                        timeout=api_timeout if timeout is None else timeout)

            if private_terminal and api_socket or context_factory is sidecar.Context:
                ctx._control = request
            actor.start(actor_module, ctx, test_id)

        def on_chunk(chunk):
            if console:
                sys.stdout.buffer.write(chunk)
                sys.stdout.buffer.flush()
            with output_lock:
                chunks.append(chunk)
                joined = b"" if scanner.done else b"".join(chunks)
            return scanner.complete(joined)

        kill = (lambda child: child.kill()) if console else process.kill_process
        timed_out = process.watch(proc, timeout, on_chunk, kill)
        if timed_out:
            raise subprocess.TimeoutExpired(command, timeout)
        if error_thread is not None:
            error_thread.join(timeout=5)
        parse_text = b"".join(chunks).decode(errors="replace")
        status = parse_result(parse_text, proc.returncode)
        output = terminal.merge_streams(parse_text, errors)
    except subprocess.TimeoutExpired:
        if proc is not None:
            process.kill_process(proc, process_group=not console or private_terminal)
        if error_thread is not None:
            error_thread.join(timeout=5)
        parse_text = (b"".join(chunks).decode(errors="replace")
                      + results.timeout_note(tag, timeout))
        output = terminal.merge_streams(parse_text, errors)
    except Exception as error:
        output = str(error)
        status = "FAIL"
    finally:
        try:
            if proc is not None and proc.poll() is None:
                process.kill_process(proc, process_group=not console or private_terminal)
            if error_thread is not None and error_thread.is_alive():
                error_thread.join(timeout=5)
            status, extra = actor.finish(
                status, join_timeout, lambda: unavailable(parse_text))
            output += extra
        finally:
            try:
                processes.close()
            finally:
                terminal.restore_terminal(saved_term)
                if old_sigint is not None:
                    signal.signal(signal.SIGINT, old_sigint)
    return status, parse_text, output
