"""Check owned path naming and keep native SDK headers behind platform boundaries."""

import re
from pathlib import Path

from scripts.ci.cpp_migration import SUFFIXES, TOKEN

READ_SITES = re.compile(
    r"\b(?:w?(?:i?fstream|filebuf)|basic_(?:i?fstream|filebuf)|GENERIC_READ|FILE_READ_DATA)\b"
    r"|\b(?:_?w?fopen(?:_s)?|[fF]reopen(?:_s)?|ReadFile(?:Ex)?|LoadFile|"
    r"fread|read_file_to_string|LoadFromFile|luaL_(?:loadfilex?|dofile))\s*\("
)


def direct_read(relative, source):
    """Check runtime consumers while leaving offline generation and native storage independent."""
    path = relative.as_posix()
    if not path.startswith(("apps/", "libs/")) or path.startswith(
        ("libs/streaming/", "libs/platform/windows/streaming/")
    ):
        return False
    # This picker imports a local ICO into a staged executable during offline packaging.
    if path == "libs/platform/windows/editor/project_package_icon.cpp":
        return False
    code = TOKEN.sub(lambda match: match["word"] or " ", source.replace("\\\n", ""))
    code = re.sub(r"^\s*#\s*include\s*<[^>\n]+>", "", code, flags=re.MULTILINE)
    return bool(READ_SITES.search(code))


OWNED_ROOTS = {
    "libs",
    "benchmarks",
    "apps",
    "tools",
    "tests",
    "protocols",
    "assets",
    "cmake",
    "scripts",
    "docs",
    ".github",
    ".ci",
}
LEGACY_ROOTS = {"Engine", "Apps", "Tools", "Tests", "Protocols"}
REQUIRED_NAMES = {"CMakeLists.txt", "README.md", "CODEOWNERS"}
WINDOWS_HEADERS = {
    "windows.h",
    "d3d12.h",
    "d3d12memalloc.h",
    "directx/d3d12.h",
    "d3d12sdklayers.h",
    "d3d12shader.h",
    "dxgi1_6.h",
    "dxcapi.h",
    "dxgi1_4.h",
    "dxgi.h",
    "dxguid.h",
    "xaudio2.h",
    "oaidl.h",
    "unknwn.h",
    "objbase.h",
    "wrl/client.h",
    "directx-dxc/dxcapi.h",
}


NATIVE_TYPES = re.compile(
    r"\b(?:HWND|HINSTANCE|HRESULT|HANDLE|DWORD|WPARAM|LPARAM|LRESULT|ID3D\w+|IDXGI\w+)\b"
)


def boundary_errors(relative, source, includes):
    """Keep application dependencies and SDK symbols out of shared interfaces."""
    path = relative.as_posix()
    headers = [header.replace("\\", "/").lower().split("/") for header in includes]
    if path.startswith("libs/") and any("apps" in parts for parts in headers):
        yield f"Application dependency in library: {path}"
    if path.startswith(("libs/platform/windows/", "tests/platform/windows/")):
        return
    if any(
        "/".join(parts) in WINDOWS_HEADERS
        or parts[-1] in WINDOWS_HEADERS
        or "platform/windows/" in "/".join(parts) + "/"
        for parts in headers
    ):
        yield f"Platform header outside Windows boundary: {path}"
    if path.startswith("libs/") and "include" in relative.parts:
        code = TOKEN.sub(lambda match: match["word"] or " ", source)
        if match := NATIVE_TYPES.search(code):
            yield f"Native type {match[0]} in public interface: {path}"


def validate_architecture(root):
    """Reject owned naming violations and native SDK includes outside the Windows boundary."""
    errors = []
    for entry in Path(root).iterdir():
        if entry.name in LEGACY_ROOTS:
            errors.append(f"Owned path must use snake_case: {entry.name}")
        if not entry.is_dir() or entry.name not in OWNED_ROOTS:
            continue
        for path in entry.rglob("*"):
            relative = path.relative_to(root)
            if "__pycache__" in relative.parts:
                continue
            for index, part in enumerate(relative.parts[1:], start=1):
                if relative.parts[0] == ".github" and index == 1 and part == "ISSUE_TEMPLATE":
                    continue
                if part not in REQUIRED_NAMES and not re.fullmatch(
                    r"[a-z0-9_]+(?:\.[a-z0-9_]+)*", part
                ):
                    errors.append(f"Owned path must use snake_case: {relative.as_posix()}")
                    break
            if path.suffix not in SUFFIXES or not path.is_file():
                continue
            source = path.read_text(encoding="utf-8")
            if direct_read(relative, source):
                errors.append(f"Direct storage read outside streaming: {relative.as_posix()}")
            includes = re.findall(
                r'^\s*#\s*include\s*[<"]([^>"\n]+)[>"]',
                source,
                re.MULTILINE,
            )
            errors.extend(boundary_errors(relative, source, includes))
    if errors:
        raise ValueError("\n".join(errors))
