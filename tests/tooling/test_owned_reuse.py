"""Verify cached payloads before exposing them as strict current-run products."""

import sys

import pytest

from scripts.ci import owned_reuse
from scripts.ci.config import read_yaml
from scripts.ci.owned_products import validate_products, write_product
from scripts.ci.owned_reuse import adopt_product, record_product


def test_pr_batches_only_one_trusted_run_and_leaves_other_products_to_build(monkeypatch):
    """A download cannot mix artifact IDs from different producer runs."""
    from scripts.ci import pr_products

    monkeypatch.setenv("GITHUB_REPOSITORY", "owner/repo")
    monkeypatch.setenv("GITHUB_RUN_ID", "30")
    keys = {"jobs": "a", "memory": "b", "diagnostics": "c", "ipc": "d"}
    monkeypatch.setattr(pr_products, "current_keys", lambda *args: keys)

    def find(fetch, repository, name, configure, configuration, key, current_run):
        """Return two compatible products, an older product and a miss."""
        if name == "ipc":
            return {}
        return {"run-id": "10" if name == "memory" else "20", "artifact-id": key}

    monkeypatch.setattr(pr_products, "find_product", find)
    products = pr_products.lookup(list(keys), "windows-msvc", "Debug")
    assert set(products) == {"jobs", "diagnostics"}
    assert products["diagnostics"]["key"] == "c"


@pytest.mark.parametrize("intact", [True, False], ids=["verified", "corrupt"])
def test_pr_imports_only_intact_prerequisites(product, tmp_path, monkeypatch, intact):
    """A failed import returns to the profile build without exposing unverified headers."""
    from scripts.ci.pr_products import restore

    root, _, _ = product
    monkeypatch.chdir(tmp_path)
    monkeypatch.setenv("GITHUB_SHA", "def")
    monkeypatch.setenv("GITHUB_RUN_ID", "20")
    if not intact:
        (root / "include/generated.hpp").write_text("bad", encoding="utf-8")
    candidates = {"jobs": {"key": "key", "revision": "abc", "run-id": "10"}}
    hits = restore(root, candidates, "windows-msvc", "Debug")
    assert hits == ({"jobs"} if intact else set())
    assert (tmp_path / "build/owned/include/generated.hpp").exists() == intact
    if intact:
        validate_products("build/owned", ["jobs"], "windows-msvc", "Debug", "def", "20")


@pytest.fixture
def product(tmp_path):
    """Create a relocatable product with a generated header and original provenance."""
    root = tmp_path / "download"
    header = root / "include/generated.hpp"
    header.parent.mkdir(parents=True)
    header.write_text("generated", encoding="utf-8")
    write_product(root, "jobs", "windows-msvc", "Debug", "abc", "10")
    record_product(root, "jobs", "key")
    destination = tmp_path / "products/jobs"

    def adopt(**overrides):
        """Adopt only the expected exact key and trusted producer provenance."""
        options = dict(
            component="jobs",
            configure="windows-msvc",
            configuration="Debug",
            key="key",
            source_revision="abc",
            source_run="10",
            revision="def",
            run="20",
        )
        options.update(overrides)
        return adopt_product(root, destination, **options)

    return root, destination, adopt


def test_cache_hit_rebinds_verified_payload_to_current_run(product):
    """Consumers retain all existing same-run revision/profile checks after recovery."""
    _, destination, adopt = product
    adopt()
    validate_products(destination, ["jobs"], "windows-msvc", "Debug", "def", "20")
    assert (destination / "include/generated.hpp").read_text(encoding="utf-8") == "generated"
    with pytest.raises(ValueError, match="Incompatible compiled component"):
        validate_products(destination, ["jobs"], "windows-msvc", "Debug", "abc", "10")


@pytest.mark.parametrize(
    "overrides",
    [
        {"key": "different"},
        {"source_revision": "different"},
        {"source_run": "11"},
        {"configure": "windows-asan"},
        {"configuration": "Release"},
    ],
)
def test_mismatched_metadata_never_exposes_product(product, overrides):
    """A compatible name alone cannot replace payload provenance checks."""
    _, destination, adopt = product
    with pytest.raises(ValueError, match="Incompatible"):
        adopt(**overrides)
    assert not destination.exists()


@pytest.mark.parametrize("mutation", ["modified", "deleted", "extra", "missing-metadata"])
def test_corrupt_payload_never_exposes_partial_inputs(product, mutation):
    """Verify public/generated headers and all installed file membership before copying."""
    root, destination, adopt = product
    header = root / "include/generated.hpp"
    if mutation == "modified":
        header.write_text("corrupted", encoding="utf-8")
    elif mutation == "deleted":
        header.unlink()
    elif mutation == "extra":
        (root / "include/extra.hpp").write_text("extra", encoding="utf-8")
    else:
        (root / "share/atlas/ci/jobs.reuse.yaml").unlink()
    with pytest.raises(ValueError, match="Incompatible"):
        adopt()
    assert not destination.exists()


def test_payload_manifest_includes_generated_headers(product):
    """Generated installed files are covered in addition to their repository generation inputs."""
    root, _, _ = product
    assert "include/generated.hpp" in read_yaml(root / "share/atlas/ci/jobs.reuse.yaml")["files"]


def test_missing_candidate_falls_back_without_partial_destination(tmp_path, monkeypatch):
    """An expired or incomplete downloaded candidate produces a miss for the normal build path."""
    monkeypatch.chdir(tmp_path)
    output = tmp_path / "output"
    for name, value in dict(
        GITHUB_OUTPUT=str(output),
        OWNED_KEY="key",
        SOURCE_REVISION="abc",
        SOURCE_RUN="10",
        GITHUB_SHA="def",
        GITHUB_RUN_ID="20",
    ).items():
        monkeypatch.setenv(name, value)
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "owned_reuse",
            "adopt",
            "--component",
            "jobs",
            "--configure",
            "windows-msvc",
            "--configuration",
            "Debug",
        ],
    )
    owned_reuse.main()
    assert output.read_text(encoding="utf-8") == "hit=false\n"
    assert not (tmp_path / "build/products/jobs").exists()


@pytest.mark.parametrize(
    "hit,validate,mode",
    [
        ("true", "false", "trusted main reuse"),
        ("", "false", "cold prerequisite validation"),
        ("", "true", "affected validation"),
    ],
)
def test_summary_distinguishes_measured_cold_and_warm_paths(
    tmp_path, monkeypatch, hit, validate, mode
):
    """Hosted runs retain actual elapsed time and status without presenting reused coverage as fresh."""
    summary = tmp_path / "summary"
    for name, value in dict(
        GITHUB_STEP_SUMMARY=str(summary),
        OWNED_STARTED="10",
        OWNED_HIT=hit,
        VALIDATE=validate,
        VALIDATION_STATUS="success",
    ).items():
        monkeypatch.setenv(name, value)
    monkeypatch.setattr(owned_reuse, "monotonic", lambda: 12.5)
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "owned_reuse",
            "summary",
            "--component",
            "jobs",
            "--configure",
            "windows-msvc",
            "--configuration",
            "Debug",
        ],
    )
    owned_reuse.main()
    text = summary.read_text(encoding="utf-8")
    assert mode in text
    assert "2.50 s" in text
    assert "success" in text
