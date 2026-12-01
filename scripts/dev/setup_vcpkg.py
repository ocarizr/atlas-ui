"""Install the registry-matched Windows x64 vcpkg tool with verified, bounded retries."""

import argparse
import hashlib
import os
import re
import tempfile
from http.client import IncompleteRead
from pathlib import Path
from time import sleep
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen
from uuid import uuid4

from scripts.ci.config import read_yaml


def specification(root):
    """Reject unpinned tools or a tool release that differs from the checked-out registry."""
    pin = read_yaml(root / ".ci/vcpkg_tool.yaml")
    if (
        not isinstance(pin, dict)
        or set(pin) != {"version", "sha256", "size"}
        or not isinstance(pin["version"], str)
        or not re.fullmatch(r"\d{4}-\d{2}-\d{2}", pin["version"])
        or not isinstance(pin["sha256"], str)
        or not re.fullmatch(r"[0-9a-f]{64}", pin["sha256"])
        or type(pin["size"]) is not int
        or not 0 < pin["size"] <= 16 * 1024 * 1024
    ):
        raise ValueError("Invalid Windows x64 vcpkg tool pin")
    metadata = root / ".tools/vcpkg/scripts/vcpkg-tool-metadata.txt"
    releases = [
        line.partition("=")[2]
        for line in metadata.read_text(encoding="utf-8").splitlines()
        if line.startswith("VCPKG_TOOL_RELEASE_TAG=")
    ]
    if releases != [pin["version"]]:
        raise ValueError("Pinned vcpkg tool release does not match registry metadata")
    return pin


def verify(data, pin):
    """Never publish an error page, partial response or changed release executable."""
    if len(data) != pin["size"]:
        raise ValueError("Windows x64 vcpkg tool size mismatch")
    if hashlib.sha256(data).hexdigest() != pin["sha256"]:
        raise ValueError("Windows x64 vcpkg tool SHA-256 mismatch")


def download(pin):
    """Refresh signed release redirects on every attempt, including after HTTP 618."""
    base = (
        "https://github.com/microsoft/vcpkg-tool/releases/download/" + pin["version"] + "/vcpkg.exe"
    )
    for attempt in range(4):
        request = Request(
            base + "?atlas_bootstrap=" + uuid4().hex,
            headers={"User-Agent": "Atlas-vcpkg-Setup", "Cache-Control": "no-cache"},
        )
        try:
            with urlopen(request, timeout=60) as response:
                data = response.read(pin["size"] + 1)
            verify(data, pin)
            return data
        except (URLError, TimeoutError, IncompleteRead, ConnectionError) as error:
            if isinstance(error, HTTPError) and error.code not in {
                408,
                429,
                500,
                502,
                503,
                504,
                618,
            }:
                raise
            if attempt == 3:
                raise
            delay = 2**attempt
            reason = f"HTTP {error.code}" if isinstance(error, HTTPError) else "transport failure"
            print(f"vcpkg tool {reason}; retry {attempt + 2}/4 in {delay}s", flush=True)
            sleep(delay)
    raise AssertionError("Unreachable vcpkg download state")


def install(root):
    """Reuse verified bytes or atomically replace them only after a complete verified download."""
    root = Path(root)
    pin = specification(root)
    destination = root / ".tools/vcpkg/vcpkg.exe"
    if destination.is_file() and destination.stat().st_size == pin["size"]:
        try:
            verify(destination.read_bytes(), pin)
            print("Verified cached Windows x64 vcpkg tool", flush=True)
            return destination
        except ValueError:
            pass
    data = download(pin)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(
            dir=destination.parent, prefix="vcpkg-", suffix=".tmp", delete=False
        ) as output:
            temporary = Path(output.name)
            output.write(data)
        os.replace(temporary, destination)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)
    print("Installed verified Windows x64 vcpkg tool", flush=True)
    return destination


def main():
    """Prepare a tool for an already checked-out pinned registry, without executing it."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path.cwd())
    args = parser.parse_args()
    install(args.root)


if __name__ == "__main__":
    main()
