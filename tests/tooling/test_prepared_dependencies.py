"""Merge prepared vendor installations and restore runtime search paths safely."""

import os
from pathlib import Path

import pytest

from scripts.ci.prepared_dependencies import merge_installed, prepared_environment


@pytest.fixture
def vendor_environment(tmp_path, monkeypatch):
    """Create a versioned vendor input with its bundled CMake toolchain."""
    monkeypatch.chdir(tmp_path)
    vendor = tmp_path / "vendor/testing"
    toolchain = vendor / "toolchain/scripts/buildsystems/vcpkg.cmake"
    toolchain.parent.mkdir(parents=True)
    toolchain.write_text("# fixture", encoding="utf-8")
    installed = vendor / "installed"
    header = installed / "x64-windows/include/header.h"
    header.parent.mkdir(parents=True)
    header.write_text("unchanged source", encoding="utf-8")
    (installed / "atlas-toolchain.txt").write_text("14.44.35207/10.0.26100.0\n", encoding="utf-8")
    environment = {
        "ATLAS_CI_ARTIFACTS": "1",
        "ATLAS_VENDOR_ROOT": str(vendor.parent),
        "ATLAS_MSVC_VERSION": "14.44.35207",
        "ATLAS_WINDOWS_SDK_VERSION": "10.0.26100.0",
    }
    config = {"components": {"jobs": {"vendors": ["testing"]}}}
    return environment, config, installed


def test_combines_disjoint_vendor_packages_and_identical_helpers(tmp_path):
    """Verify combines disjoint vendor packages and identical helpers."""
    roots = [tmp_path / name for name in ("testing", "ipc")]
    for root in roots:
        (root / "x64-windows/lib").mkdir(parents=True)
        (root / "x64-windows/lib/common.lib").write_bytes(b"same")
        (root / "x64-windows/lib" / f"{root.name}.lib").write_bytes(root.name.encode())
    destination = tmp_path / "installed"
    merge_installed(roots, destination)
    assert sorted(path.name for path in (destination / "x64-windows/lib").iterdir()) == [
        "common.lib",
        "ipc.lib",
        "testing.lib",
    ]


def test_conflicting_dependency_outputs_fail_before_configuration(tmp_path):
    """Verify conflicting dependency outputs fail before configuration."""
    roots = [tmp_path / name for name in ("a", "b")]
    for root in roots:
        (root / "x64-windows").mkdir(parents=True)
        (root / "x64-windows/header.h").write_text(root.name)
    with pytest.raises(ValueError, match="Conflicting dependency product"):
        merge_installed(roots, tmp_path / "installed")


def test_merged_tree_does_not_share_vcpkg_manifest_status_files(tmp_path):
    """Verify merged tree does not share vcpkg manifest status files."""
    root = tmp_path / "source"
    (root / "vcpkg").mkdir(parents=True)
    (root / "vcpkg/status").write_text("per-group database")
    (root / "x64-windows/include").mkdir(parents=True)
    (root / "x64-windows/include/header.h").write_text("header")
    destination = tmp_path / "installed"
    merge_installed([root], destination)
    assert not (destination / "vcpkg").exists()


def test_vendor_build_metadata_stays_in_the_original_products(tmp_path):
    """Independently prepared ports retain both kinds of build-specific metadata."""
    roots = [tmp_path / name for name in ("testing", "content")]
    for root in roots:
        package = root / "x64-windows/share/vcpkg-cmake"
        package.mkdir(parents=True)
        (package / "vcpkg.spdx.json").write_text(root.name, encoding="utf-8")
        (package / "vcpkg_abi_info.txt").write_text(f"cmake {root.name}", encoding="utf-8")
        (package / "copyright").write_text("same license", encoding="utf-8")
        (package / "vcpkg-port-config.cmake").write_text("# same helper", encoding="utf-8")

    destination = tmp_path / "installed"
    merge_installed(roots, destination)

    package = destination / "x64-windows/share/vcpkg-cmake"
    assert sorted(path.name for path in package.iterdir()) == [
        "copyright",
        "vcpkg-port-config.cmake",
    ]
    assert (package / "copyright").read_text(encoding="utf-8") == "same license"
    for root in roots:
        original = root / "x64-windows/share/vcpkg-cmake"
        assert (original / "vcpkg.spdx.json").read_text(encoding="utf-8") == root.name
        assert (original / "vcpkg_abi_info.txt").read_text(encoding="utf-8") == f"cmake {root.name}"


def test_conflicting_vcpkg_cmake_helpers_are_still_rejected(tmp_path):
    """The metadata rule never bypasses a collision in a shared port's CMake code."""
    roots = [tmp_path / name for name in ("testing", "content")]
    for root in roots:
        package = root / "x64-windows/share/vcpkg-cmake"
        package.mkdir(parents=True)
        (package / "vcpkg-port-config.cmake").write_text(f"# {root.name}", encoding="utf-8")

    with pytest.raises(ValueError, match=r"Conflicting dependency product: .*port-config\.cmake"):
        merge_installed(roots, tmp_path / "installed")


@pytest.mark.parametrize("configuration,first", [("Debug", "debug/bin"), ("Release", "bin")])
def test_runtime_search_order_matches_configuration_and_cleanup_runs_on_error(
    vendor_environment, configuration, first
):
    """Verify runtime search order matches configuration and cleanup runs on error."""
    environment, config, source = vendor_environment
    environment["ATLAS_BUILD_CONFIGURATION"] = configuration
    with pytest.raises(RuntimeError, match="build failure"):
        with prepared_environment(environment, config, ["jobs"]) as prepared:
            installed = Path(prepared["ATLAS_CI_INSTALLED_DIR"])
            assert prepared["PATH"].split(os.pathsep)[0] == str(installed / "x64-windows" / first)
            assert (installed / "atlas-toolchain.txt").read_bytes() == (
                source / "atlas-toolchain.txt"
            ).read_bytes()
            raise RuntimeError("build failure")
    assert not installed.parent.exists()
    assert (source / "x64-windows/include/header.h").read_text(
        encoding="utf-8"
    ) == "unchanged source"


@pytest.mark.parametrize(
    "field,value",
    [("ATLAS_MSVC_VERSION", "14.38.33130"), ("ATLAS_WINDOWS_SDK_VERSION", "10.0.22621.0")],
    ids=["different-msvc", "different-sdk"],
)
def test_incompatible_product_is_rejected_before_assembly(vendor_environment, field, value):
    """A prepared product cannot cross MSVC or SDK boundaries."""
    environment, config, _ = vendor_environment
    environment[field] = value
    with pytest.raises(ValueError, match="Incompatible vcpkg toolchain metadata"):
        with prepared_environment(environment, config, ["jobs"]):
            pytest.fail("An incompatible product reached the consumer")
    assert not Path("build").exists()
