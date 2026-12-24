"""Exercise the embedded C++ Lua host over real loopback TCP without requiring VS Code."""

import argparse
import json
import socket
import subprocess
from pathlib import Path


def exchange(connection, command, info=None, sequence="1"):
    """Send one LuaPanda protocol command with the upstream framing delimiter."""
    data = {"cmd": command, "callbackId": sequence, "info": info or {}}
    connection.sendall(json.dumps(data).encode() + b"|*|\n")


def next_message(stream):
    """Read one bounded newline frame and reject a disconnected or malformed peer."""
    line = stream.readline(1048577)
    if not line or len(line) > 1048576 or not line.endswith(b"|*|\n"):
        raise ValueError("Invalid or disconnected LuaPanda protocol peer")
    return json.loads(line[:-4])


def until(stream, command, stack=False):
    """Ignore unrelated logging/acknowledgements while bounding unexpected protocol traffic."""
    for _ in range(100):
        try:
            message = next_message(stream)
        except (ValueError, OSError) as error:
            raise ValueError(f"Failed while waiting for LuaPanda {command}: {error}") from error
        if not isinstance(message, dict) or not isinstance(message.get("cmd"), str):
            raise ValueError(f"Missing cmd while waiting for LuaPanda {command}")
        if message["cmd"] == command and (not stack or "stack" in message):
            return message
    raise ValueError(f"Missing LuaPanda message: {command}")


def observations(stream, command, key):
    """Validate the shape of LuaPanda's returned stack or variable entries."""
    message = until(stream, command, stack=key == "stack")
    entries = message.get(key)
    if (
        not isinstance(entries, list)
        or not entries
        or not all(isinstance(entry, dict) for entry in entries)
    ):
        raise ValueError(f"LuaPanda {command} expected a nonempty {key} list")
    if key == "stack" and not any(
        isinstance(frame.get("file"), str) and frame["file"] for frame in entries
    ):
        raise ValueError(f"LuaPanda {command} stack has no source file")
    return entries


def check_protocol(connection, stream, source, expected):
    """Advance each request only after checking the preceding observation."""
    exchange(
        connection,
        "initSuccess",
        {
            "luaFileExtension": "lua",
            "TempFilePath": "",
            "cwd": Path(source).parent.as_posix(),
            "useCHook": "false",
            "stopOnEntry": "false",
            "autoPathMode": "false",
            "logLevel": "2",
            "adapterVersion": "3.3.0",
        },
    )
    until(stream, "initSuccess")
    exchange(connection, "setBreakPoint", {"path": source, "bks": [{"line": 9, "type": 2}]})
    stack = observations(stream, "stopOnBreakpoint", "stack")
    if not any(
        isinstance(frame.get("file"), str) and frame["file"].lower() == source.lower()
        for frame in stack
    ):
        raise ValueError(f"LuaPanda stopOnBreakpoint did not stop in {source}")
    exchange(connection, "getVariable", {"varRef": "10000", "stackId": "2"})
    local_values = observations(stream, "getVariable", "info")
    if not any(
        entry.get("name") == "answer" and entry.get("value") == expected for entry in local_values
    ):
        raise ValueError(f"LuaPanda getVariable expected local answer={expected}")
    exchange(connection, "getWatchedVariable", {"varName": "answer", "stackId": "2"})
    watched = observations(stream, "getWatchedVariable", "info")
    if not any(entry.get("value") == expected for entry in watched):
        raise ValueError(f"LuaPanda getWatchedVariable expected answer={expected}")
    for command in ("stopOnStepIn", "stopOnStepOut", "stopOnStep"):
        exchange(connection, command)
        observations(stream, command, "stack")
    exchange(connection, "continue")
    until(stream, "continue")


def check_ticks(output, domain):
    """Verify that the selected owner and its peers resumed after disconnect."""
    if domain:
        expected = [
            "Completed UI sibling tick",
            f"Completed {'application' if domain == 'ui' else 'UI'} peer tick",
            f"Completed {domain} domain tick",
        ]
        if output.splitlines() != expected:
            raise ValueError(f"Expected {expected!r}, received {output!r}")
    elif "Completed owner-thread tick" not in output:
        raise ValueError(f"Expected Completed owner-thread tick, received {output!r}")


def run(host, agent, script, domain=None):
    """Validate actual breakpoints, stack, locals, watches, stepping and clean disconnect."""
    source = Path(script).resolve().as_posix()
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen(1)
        listener.settimeout(10)
        command = [str(host), source, str(agent), str(listener.getsockname()[1])]
        if domain:
            command.append(domain)
        expected = "71" if domain == "application" else "41"
        with subprocess.Popen(
            command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
        ) as process:
            try:
                with listener.accept()[0] as connection:
                    connection.settimeout(10)
                    with connection.makefile("rb") as stream:
                        check_protocol(connection, stream, source, expected)
                output, errors = process.communicate(timeout=10)
            finally:
                if process.poll() is None:
                    process.kill()
            if process.returncode:
                raise RuntimeError(f"Lua debug host failed: {output}\n{errors}")
            check_ticks(output, domain)
    print(
        "Embedded Lua 5.5.1 C++: breakpoints, locals, watch, stack, step in/out/over and disconnect passed"
    )


def main():
    """Use explicit developer-tool paths, keeping generated content outside shipped assets."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", type=Path)
    parser.add_argument("agent", type=Path)
    parser.add_argument("script", type=Path)
    parser.add_argument("--domain", choices=("ui", "application"))
    arguments = parser.parse_args()
    run(arguments.host, arguments.agent, arguments.script, arguments.domain)


if __name__ == "__main__":
    main()
