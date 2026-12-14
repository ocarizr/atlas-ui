"""Validate parallel workflow scheduling and artifact retention contracts."""

import os
import subprocess
from pathlib import Path

import pytest

from scripts.ci.config import read_yaml
from scripts.ci.impact import select_components

ROOT = Path(__file__).resolve().parents[2]


def test_streaming_source_change_does_not_mark_jobs_as_changed():
    """Change impact flows to consumers; link prerequisites are a separate scheduling concern."""
    config = read_yaml(ROOT / ".ci/components.yaml")
    selected = select_components(config, ["libs/streaming/src/file_pump.cpp"])
    assert "streaming" in selected
    assert "jobs" not in selected


@pytest.mark.parametrize("group", sorted(read_yaml(ROOT / ".ci/dependencies.yaml")["groups"]))
def test_each_vendor_product_is_restored_before_identity_validation(group):
    """A successful producer is insufficient unless the shared consumer action downloads its product."""
    steps = read_yaml(ROOT / ".github/actions/restore_inputs/action.yml")["runs"]["steps"]
    restore = [
        step
        for step in steps
        if step.get("with", {}).get("name", "").startswith(f"vendor-{group}-")
    ]
    assert len(restore) == 1, f"Missing or duplicated vendor restore: {group}"
    step = restore[0]
    assert step["with"]["path"] == f"build/vendor/{group}"
    assert f"['vendor-{group}'].outputs.run-id" in step["with"]["run-id"]
    assert f"'{group}'" in step["if"]
    verify = next(
        index
        for index, item in enumerate(steps)
        if item.get("name") == "Verify restored dependency identities"
    )
    assert steps.index(step) < verify


@pytest.mark.parametrize(
    "component,item",
    [
        (name, item)
        for name, item in read_yaml(ROOT / ".ci/components.yaml")["components"].items()
        if item.get("build_targets")
    ],
    ids=lambda value: value if isinstance(value, str) else "inputs",
)
def test_component_waits_for_all_declared_input_producers(component, item):
    """Do not allow restore to start before every required vendor and owned producer succeeds."""
    job = read_yaml(ROOT / ".github/workflows/reusable_validation.yml")["jobs"][component]
    expected = {
        "plan",
        *item.get("build_requires", []),
        *(f"vendor-{group}" for group in item.get("vendors", [])),
    }
    assert expected <= set(job["needs"])
    assert "success()" in job["if"]
    assert "always()" not in job["if"]


def test_library_jobs_do_not_wait_for_grpc_or_quality():
    """Verify library jobs do not wait for grpc or quality."""
    workflow = read_yaml(ROOT / ".github/workflows/reusable_validation.yml")
    needs = workflow["jobs"]["jobs"]["needs"]
    assert "vendor-testing" in needs
    assert "vendor-ipc" not in needs
    assert "quality" not in needs


def test_streaming_restores_openssl_without_the_atlas_ipc_library():
    """Use the shared Windows OpenSSL product while keeping native probes independent."""
    jobs = read_yaml(ROOT / ".github/workflows/reusable_validation.yml")["jobs"]
    assert "vendor-ipc" in jobs["streaming"]["needs"]
    assert "ipc" not in jobs["streaming"]["needs"]
    for name in ("windows", "dependencies"):
        assert "vendor-ipc" not in jobs[name]["needs"]
        assert "ipc" not in jobs[name]["needs"]


def test_component_outputs_are_current_run_profile_artifacts():
    """Verify component outputs are current run profile artifacts."""
    workflow = read_yaml(ROOT / ".github/workflows/reusable_build.yml")
    steps = workflow["jobs"]["component"]["steps"]
    uploads = [step for step in steps if "upload-artifact@" in step.get("uses", "")]
    assert any(
        "owned-" in step["with"]["name"] and "matrix.configure" in step["with"]["name"]
        for step in uploads
    )


def test_vendor_products_keep_their_independent_lookup_policy():
    """Vendor lookup and retention remain independent of owned-product recovery."""
    workflow = read_yaml(ROOT / ".github/workflows/reusable_dependencies.yml")
    steps = workflow["jobs"]["dependencies"]["steps"]
    lookup = next(step for step in steps if step.get("id") == "lookup")
    assert "scripts.ci.vendor_artifacts" in lookup["run"]
    upload = next(
        step
        for step in steps
        if "upload-artifact@" in step.get("uses", "")
        and step.get("name") == "Store compiled dependency product"
    )
    assert upload["with"]["retention-days"] == 14


def test_verified_vendor_products_are_published_before_exposing_current_run():
    """A cache hit must be copied into this run before any downstream consumer can start."""
    steps = read_yaml(ROOT / ".github/workflows/reusable_dependencies.yml")["jobs"]["dependencies"][
        "steps"
    ]
    verify = next(
        step for step in steps if step.get("name") == "Verify dependency product identity"
    )
    upload = next(step for step in steps if step.get("name") == "Store compiled dependency product")
    source = next(step for step in steps if step.get("id") == "source")
    assert upload.get("if", "success()") == "success()"
    assert source.get("if", "success()") == "success()"
    assert steps.index(verify) < steps.index(upload) < steps.index(source)
    assert upload["with"]["if-no-files-found"] == "error"
    assert upload["with"]["overwrite"] is True


@pytest.mark.parametrize(
    "restored",
    ["success", "failure", "skipped"],
    ids=["cache-hit", "recovery-failed", "cold-build"],
)
def test_vendor_source_run_is_always_the_current_run(tmp_path, restored):
    """Execute the published-output command with an older cache source, including cache hits."""
    steps = read_yaml(ROOT / ".github/workflows/reusable_dependencies.yml")["jobs"]["dependencies"][
        "steps"
    ]
    source = next(step for step in steps if step.get("id") == "source")
    output = tmp_path / "github-output.txt"
    environment = dict(
        os.environ,
        RESTORED=restored,
        SOURCE_RUN="older-main-run",
        GITHUB_RUN_ID="current-run",
        GITHUB_OUTPUT=str(output),
    )
    subprocess.run(
        ["pwsh", "-NoProfile", "-Command", source["run"]],
        env=environment,
        check=True,
        capture_output=True,
        text=True,
        timeout=30,
    )
    assert output.read_text(encoding="utf-8").strip() == "run-id=current-run"
