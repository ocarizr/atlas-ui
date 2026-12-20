"""Version/ABI identity and reproducible manifests for compiled vendor products."""

import hashlib
import json
import os
import re
import subprocess
from pathlib import Path

from scripts.ci.config import read_yaml

TOOLCHAIN_METADATA = "atlas-toolchain.txt"
OVERLAY_TRIPLETS = "dependencies/vcpkg_triplets"


def manifest_for(root, group):
    """Build a pinned minimal vcpkg manifest for one registered vendor group."""
    root = Path(root)
    groups = read_yaml(root / ".ci/dependencies.yaml")["groups"]
    if group not in groups:
        raise ValueError(f"Unknown dependency group: {group}")
    source = json.loads((root / "vcpkg.json").read_text(encoding="utf-8"))
    packages = {
        item if isinstance(item, str) else item["name"]: item for item in source["dependencies"]
    }
    return {
        "name": f"atlas-vendor-{group}",
        "version-semver": "1.0.0",
        "builtin-baseline": source["builtin-baseline"],
        "dependencies": [packages[name] for name in groups[group]],
    }


def windows_abi(environment):
    """Read the MSVC and Windows SDK versions selected by the initializer."""
    msvc = environment.get("ATLAS_MSVC_VERSION", "")
    sdk = environment.get("ATLAS_WINDOWS_SDK_VERSION", "")
    if not re.fullmatch(r"14\.\d+\.\d+", msvc) or not re.fullmatch(r"10\.\d+\.\d+\.\d+", sdk):
        raise ValueError("Initialize the Windows toolchain before identifying dependency products")
    return msvc, sdk


def verify_installed_toolchain(installed, expected):
    """Reject unversioned or mismatched installed products before configuring CMake."""
    metadata = installed / TOOLCHAIN_METADATA
    actual = metadata.read_text(encoding="utf-8").strip() if metadata.is_file() else "missing"
    if actual != expected:
        raise ValueError(
            f"Incompatible vcpkg toolchain metadata in {installed}: expected {expected}, found {actual}"
        )
    return actual


def toolchain_identity():
    """Capture compiler/SDK/build-tool versions that affect binary compatibility."""
    msvc, sdk = windows_abi(os.environ)
    llvm = subprocess.run(["clang-cl", "--version"], check=True, capture_output=True, text=True)
    return {
        "msvc": msvc,
        "sdk": sdk,
        "llvm": llvm.stdout.splitlines()[0],
        "triplet": "x64-windows",
    }


def fingerprint(root, group, toolchain):
    """Hash vendor inputs and toolchain identity for reusable binary-product lookup."""
    root = Path(root)
    manifest = manifest_for(root, group)
    digest = hashlib.sha256(
        json.dumps(
            {"schema": 3, "manifest": manifest, "toolchain": toolchain}, sort_keys=True
        ).encode()
    )
    digest.update((root / "vcpkg-configuration.json").read_bytes())
    digest.update((root / OVERLAY_TRIPLETS / "x64-windows.cmake").read_bytes())
    for item in manifest["dependencies"]:
        name = item if isinstance(item, str) else item["name"]
        for path in sorted((root / "dependencies/vcpkg-ports" / name).rglob("*")):
            if path.is_file():
                digest.update(path.relative_to(root).as_posix().encode())
                digest.update(path.read_bytes())
    return digest.hexdigest()


def prepare_manifest(root, group, destination):
    """Write the selected vendor manifest and configuration into the dependency workspace."""
    root, destination = Path(root), Path(destination)
    destination.mkdir(parents=True, exist_ok=True)
    (destination / "vcpkg.json").write_text(json.dumps(manifest_for(root, group)), encoding="utf-8")
    configuration = json.loads((root / "vcpkg-configuration.json").read_text(encoding="utf-8"))
    configuration["overlay-ports"] = [
        str((root / path).resolve()) for path in configuration.get("overlay-ports", [])
    ]
    configuration["overlay-triplets"] = [str((root / OVERLAY_TRIPLETS).resolve())]
    (destination / "vcpkg-configuration.json").write_text(
        json.dumps(configuration), encoding="utf-8"
    )
