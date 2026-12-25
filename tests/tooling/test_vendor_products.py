"""Fingerprint pinned vendor manifests and toolchain compatibility."""

import json
from copy import deepcopy
from pathlib import Path

import pytest

from scripts.ci.config import read_yaml
from scripts.ci.parallel_plan import plan_components
from scripts.ci.vendor_products import OVERLAY_TRIPLETS, fingerprint, manifest_for, prepare_manifest

ROOT = Path(__file__).resolve().parents[2]
TOOLCHAIN = {"msvc": "14.44", "sdk": "10.0.26100.0", "llvm": "19.1", "triplet": "x64-windows"}


def test_jobs_testing_manifest_has_no_grpc():
    """Verify jobs testing manifest has no grpc."""
    assert manifest_for(ROOT, "testing")["dependencies"] == ["gtest"]


@pytest.mark.parametrize("field", ["msvc", "sdk", "llvm", "triplet"])
def test_toolchain_changes_invalidate_vendor_product(field):
    """Verify toolchain changes invalidate vendor product."""
    changed = deepcopy(TOOLCHAIN)
    changed[field] += "-changed"
    assert fingerprint(ROOT, "testing", TOOLCHAIN) != fingerprint(ROOT, "testing", changed)


def test_prepared_manifest_points_to_the_toolchain_overlay(tmp_path):
    """A generated manifest resolves the same triplet as the local CMake build."""
    prepare_manifest(ROOT, "testing", tmp_path)
    config = json.loads((tmp_path / "vcpkg-configuration.json").read_text(encoding="utf-8"))
    assert [Path(path) for path in config["overlay-triplets"]] == [ROOT / OVERLAY_TRIPLETS]


def test_triplet_edit_invalidates_vendor_cache(tmp_path):
    """Pins and flags in the triplet belong to the binary product identity."""
    files = [".ci/dependencies.yaml", "vcpkg.json", "vcpkg-configuration.json"]
    for name in files:
        destination = tmp_path / name
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_bytes((ROOT / name).read_bytes())
    triplet = tmp_path / OVERLAY_TRIPLETS / "x64-windows.cmake"
    triplet.parent.mkdir(parents=True)
    triplet.write_bytes((ROOT / triplet.relative_to(tmp_path)).read_bytes())
    before = fingerprint(tmp_path, "testing", TOOLCHAIN)
    triplet.write_text("set(VCPKG_LIBRARY_LINKAGE static)\n", encoding="utf-8")
    assert fingerprint(tmp_path, "testing", TOOLCHAIN) != before


def test_content_group_does_not_include_unrelated_grpc_or_media():
    """Verify content group does not include unrelated grpc or media."""
    assert manifest_for(ROOT, "content")["dependencies"] == [
        "entt",
        "pugixml",
        "yaml-cpp",
        "libyaml",
        {"name": "lua", "features": ["cpp"]},
        "zstd",
    ]


def test_unknown_vendor_group_is_rejected():
    """Verify unknown vendor group is rejected."""
    with pytest.raises(ValueError, match="Unknown dependency group"):
        manifest_for(ROOT, "unknown")


def test_openssl_has_one_vendor_owner_for_all_crypto_consumers():
    """A composed build must receive OpenSSL from the same product as gRPC."""
    config = read_yaml(ROOT / ".ci/components.yaml")
    assert "openssl" in manifest_for(ROOT, "ipc")["dependencies"]
    assert "openssl" not in manifest_for(ROOT, "content")["dependencies"]
    for name, component in config["components"].items():
        if (
            component["build_targets"]
            and "asset-crypto" in plan_components(config, {name})["components"]
        ):
            assert "ipc" in component["vendors"], name
