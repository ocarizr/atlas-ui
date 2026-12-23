"""Stream native tool output with elapsed deadlines and scoped process-tree cleanup."""

import os
import queue
import signal
import subprocess
import threading
import time
from contextlib import contextmanager


@contextmanager
def process_tree(process):
    """Keep descendants that inherit the output pipe within the same termination boundary."""
    if os.name != "nt":
        yield lambda: os.killpg(process.pid, signal.SIGKILL)
        return

    import ctypes
    from ctypes import wintypes

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateJobObjectW.restype = wintypes.HANDLE
    kernel.AssignProcessToJobObject.argtypes = (wintypes.HANDLE, wintypes.HANDLE)
    kernel.TerminateJobObject.argtypes = (wintypes.HANDLE, wintypes.UINT)
    kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
    job = kernel.CreateJobObjectW(None, None)
    if not job:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        # Popen owns the Windows process handle for the duration of this context.
        if not kernel.AssignProcessToJobObject(job, int(process._handle)):
            error = ctypes.get_last_error()
            if process.poll() is None:
                raise ctypes.WinError(error)

        def terminate():
            """Terminate only members of this invocation, even after the root has exited."""
            if not kernel.TerminateJobObject(job, 1):
                raise ctypes.WinError(ctypes.get_last_error())

        yield terminate
    finally:
        kernel.CloseHandle(job)


def drain(process, consume, timeout, heartbeat):
    """Drain both streams until EOF, counting output and post-EOF waits against one deadline."""
    deadline = time.monotonic() + timeout
    lines = queue.Queue(maxsize=256)
    stopping = threading.Event()

    def enqueue(item):
        """Bound buffered diagnostics without blocking shutdown when the sink fails."""
        while not stopping.is_set():
            try:
                lines.put(item, timeout=0.1)
                return
            except queue.Full:
                continue

    def read():
        """Signal EOF or an output failure to the thread that owns the subprocess."""
        try:
            for line in process.stdout:
                if stopping.is_set():
                    break
                enqueue(line)
        except Exception as error:
            enqueue(error)
        finally:
            enqueue(None)

    def remaining():
        """Progress output must never reset the command deadline."""
        left = deadline - time.monotonic()
        if left <= 0:
            raise subprocess.TimeoutExpired(process.args, timeout)
        return left

    with process_tree(process) as terminate:
        reader = threading.Thread(target=read)
        reader.start()
        try:
            while True:
                try:
                    line = lines.get(timeout=min(30, remaining()))
                except queue.Empty:
                    remaining()
                    if heartbeat:
                        consume(heartbeat())
                    continue
                if line is None:
                    break
                if isinstance(line, Exception):
                    raise line
                consume(line)
            try:
                return process.wait(timeout=remaining())
            except subprocess.TimeoutExpired:
                raise subprocess.TimeoutExpired(process.args, timeout) from None
        except BaseException as error:
            stopping.set()
            try:
                terminate()
            except OSError as cleanup:
                error.add_note(f"Process tree cleanup: {cleanup}")
                process.kill()
            finally:
                process.wait()
            raise
        finally:
            reader.join()


def stream(command, consume, *, timeout, env=None, heartbeat=None):
    """Return the native exit status and release all process and pipe handles on failure."""
    with subprocess.Popen(
        command,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        start_new_session=os.name != "nt",
    ) as process:
        try:
            return drain(process, consume, timeout, heartbeat)
        except BaseException:
            # Also cover errors setting up the job or starting the reader.
            if process.poll() is None:
                process.kill()
            raise
