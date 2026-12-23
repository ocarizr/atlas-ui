"""Exercise LuaPanda smoke checks across a real loopback connection in both Python modes."""

import io
import subprocess
import sys

import pytest

from scripts.dev import debug_smoke


@pytest.mark.parametrize(
    "frame",
    [
        b"{}",
        b'{"cmd":"stopOnStep"}',
        b'{"cmd":"stopOnStep","stack":[{}]}',
    ],
    ids=["missing-command", "ack-without-stop", "empty-frame"],
)
def test_incomplete_step_names_the_pending_command(frame):
    """A partial reply is insufficient evidence that the selected script stopped."""
    stream = io.BytesIO(frame + b"|*|\n")
    with pytest.raises(ValueError, match="stopOnStep"):
        debug_smoke.observations(stream, "stopOnStep", "stack")


@pytest.fixture
def peer(tmp_path):
    """Run a small protocol peer in place of the C++ host with one selected bad reply."""
    script = tmp_path / "peer.py"
    script.write_text(
        """
import json
import socket
import sys

source, fault, port, *domain = sys.argv
answer = "71" if domain == ["application"] else "41"
with socket.create_connection(("127.0.0.1", int(port)), timeout=5) as client:
    with client.makefile("rb") as stream:
        for line in stream:
            command = json.loads(line[:-4])["cmd"]
            reply = {"cmd": command}
            if command == "setBreakPoint":
                reply.update(cmd="stopOnBreakpoint", stack=[{"file": source}])
            if command in ("getVariable", "getWatchedVariable"):
                reply["info"] = [{"name": "answer", "value": answer}]
            if command.startswith("stopOnStep"):
                reply["stack"] = [{"file": source}]
            if command == fault:
                reply.update(stack=[], info=[])
            if fault == "disconnect" and command == "stopOnStepIn":
                break
            client.sendall(json.dumps(reply).encode() + b"|*|\\n")
            if command == "continue":
                break
if fault != "output":
    if domain:
        print("Completed UI sibling tick")
        print("Completed UI peer tick")
        print("Completed application domain tick")
    else:
        print("Completed owner-thread tick")
""",
        encoding="utf-8",
    )
    return script


@pytest.mark.parametrize("flags", [[], ["-O"]], ids=["normal", "optimized"])
@pytest.mark.parametrize(
    ("fault", "diagnostic"),
    [
        ("none", ""),
        ("setBreakPoint", "stopOnBreakpoint"),
        ("getVariable", "getVariable"),
        ("getWatchedVariable", "getWatchedVariable"),
        ("stopOnStepIn", "stopOnStepIn"),
        ("stopOnStepOut", "stopOnStepOut"),
        ("stopOnStep", "stopOnStep"),
        ("disconnect", "disconnected"),
        ("output", "Completed application domain tick"),
    ],
    ids=[
        "valid",
        "breakpoint",
        "locals",
        "watch",
        "step-in",
        "step-out",
        "step-over",
        "eof",
        "ticks",
    ],
)
def test_debug_smoke_protocol(peer, flags, fault, diagnostic):
    """A missing observation must stop the smoke check even under python -O."""
    result = subprocess.run(
        [
            sys.executable,
            *flags,
            "-m",
            "scripts.dev.debug_smoke",
            sys.executable,
            fault,
            peer,
            "--domain",
            "application",
        ],
        capture_output=True,
        text=True,
        timeout=20,
    )
    if diagnostic:
        assert result.returncode != 0
        assert diagnostic in result.stderr
        assert "disconnect passed" not in result.stdout
    else:
        assert result.returncode == 0, result.stderr
        assert "disconnect passed" in result.stdout


@pytest.mark.parametrize(
    ("fault", "diagnostic"),
    [("stopOnStepIn", "stopOnStepIn"), ("output", "Completed owner-thread tick")],
    ids=["connected", "exited"],
)
def test_failed_smoke_reaps_peer_and_closes_pipes(peer, monkeypatch, fault, diagnostic):
    """Early protocol rejection and a missing tick both release the process resources."""
    launched = []
    popen = subprocess.Popen

    def launch(*args, **kwargs):
        """Observe the real host's lifetime without changing its behavior."""
        process = popen(*args, **kwargs)
        launched.append(process)
        return process

    monkeypatch.setattr(debug_smoke.subprocess, "Popen", launch)
    with pytest.raises(ValueError, match=diagnostic):
        debug_smoke.run(sys.executable, fault, peer)
    (process,) = launched
    assert process.returncode is not None
    assert process.stdout.closed and process.stderr.closed
