"""Merge validated same-revision Release artifacts without recompiling sources."""

import hashlib
import zipfile
from xml.etree import ElementTree

import pytest

from scripts.ci.owned_products import write_product
from scripts.ci.owned_reuse import record_product
from scripts.ci.package_products import main, merge_products


@pytest.fixture
def products(tmp_path):
    """Create compatible owned artifact trees in the isolated test directory."""
    roots = []
    for name in ("game", "editor", "tools"):
        root = tmp_path / name
        write_product(root, name, "windows-msvc", "Release", "abc", "100")
        (root / "bin").mkdir()
        (root / "bin" / f"{name}.exe").write_bytes(name.encode())
        (root / "LICENSE").write_text("same notices")
        roots.append(root)
    return roots


def test_merges_release_products_without_building_sources(products, tmp_path):
    """Verify merges release products without building sources."""
    destination = tmp_path / "package"
    merge_products(products, destination, "abc", "100")
    assert sorted(path.name for path in (destination / "bin").iterdir()) == [
        "editor.exe",
        "game.exe",
        "tools.exe",
    ]
    assert (destination / "LICENSE").read_text() == "same notices"


def test_conflicting_runtime_binaries_fail_instead_of_overwriting(products, tmp_path):
    """Verify conflicting runtime binaries fail instead of overwriting."""
    for index, root in enumerate(products):
        (root / "bin" / "shared.dll").write_bytes(bytes([index]))
    with pytest.raises(ValueError, match="Conflicting package product"):
        merge_products(products, tmp_path / "package", "abc", "100")


def test_wrong_revision_cannot_be_packaged(products, tmp_path):
    """Verify wrong revision cannot be packaged."""
    with pytest.raises(ValueError, match="Incompatible compiled component"):
        merge_products(products, tmp_path / "package", "other", "100")


def test_reuse_manifests_do_not_count_as_application_provenance(products, tmp_path):
    """Package cold-built products carrying both current-run provenance and reuse hashes."""
    for root in products:
        record_product(root, root.name, "trusted-key")
    destination = tmp_path / "package"
    merge_products(products, destination, "abc", "100")
    assert sorted(path.name for path in (destination / "bin").iterdir()) == [
        "editor.exe",
        "game.exe",
        "tools.exe",
    ]
    assert not (destination / "share/atlas").exists()


@pytest.mark.parametrize("invalid", ["missing", "duplicate", "wrong-revision"])
def test_reuse_manifest_preserves_provenance_rejection(products, tmp_path, invalid):
    """Reuse hashes neither replace current-run provenance nor make ambiguity acceptable."""
    root = products[0]
    record_product(root, root.name, "trusted-key")
    metadata = root / "share/atlas/ci/game.yaml"
    if invalid == "missing":
        metadata.unlink()
    elif invalid == "duplicate":
        write_product(root, "unexpected", "windows-msvc", "Release", "abc", "100")
    else:
        write_product(root, "game", "windows-msvc", "Release", "other", "100")
    diagnostic = (
        "Incompatible compiled component"
        if invalid == "wrong-revision"
        else "exactly one provenance"
    )
    destination = tmp_path / "package"
    with pytest.raises(ValueError, match=diagnostic):
        merge_products(products, destination, "abc", "100")
    assert not destination.exists()


@pytest.mark.parametrize(
    ("version", "expected"), [("development", "0.1.0"), ("1.2.3", "1.2.3")], ids=["main", "tag"]
)
def test_packages_reuse_bearing_products_with_manifest_and_checksum(
    products, tmp_path, monkeypatch, version, expected
):
    """The delivery entry point writes a versioned ZIP and matching checksum without CI metadata."""
    inputs = tmp_path / "build/package_inputs"
    inputs.mkdir(parents=True)
    for root in products:
        (root / "package_manifest.xml").write_text('<package version="0.0.0"/>', encoding="utf-8")
        record_product(root, root.name, "trusted-key")
        root.rename(inputs / root.name)
    monkeypatch.chdir(tmp_path)
    monkeypatch.setenv("GITHUB_SHA", "abc")
    monkeypatch.setenv("GITHUB_RUN_ID", "100")
    monkeypatch.setattr("sys.argv", ["package_products", "--version", version])
    main()
    archive = tmp_path / f"build/packages/atlas_ui-{expected}-windows-x64.zip"
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    assert archive.with_suffix(".zip.sha256").read_text() == f"{digest}  {archive.name}\n"
    with zipfile.ZipFile(archive) as package:
        assert {"bin/game.exe", "bin/editor.exe", "bin/tools.exe", "LICENSE"} <= set(
            package.namelist()
        )
        assert not any(name.startswith("share/atlas/") for name in package.namelist())
        assert (
            ElementTree.fromstring(package.read("package_manifest.xml")).get("version") == expected
        )
