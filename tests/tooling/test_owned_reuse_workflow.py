"""Guard cache recovery, fallback and current-run publication in component workflows."""

import pytest

from scripts.ci.config import read_yaml


@pytest.fixture
def steps():
    """Read actual workflow steps instead of maintaining a duplicate pipeline."""
    return read_yaml(".github/workflows/reusable_build.yml")["jobs"]["component"]["steps"]


def test_only_unchanged_prerequisites_request_cross_run_lookup(steps):
    """Changed components and selected consumer suites must execute even with warm products."""
    prepare = next(step for step in steps if step.get("id") == "owned-key")
    assert "matrix.validate" in prepare["env"]["VALIDATE"]
    assert "--lookup" in prepare["run"]
    assert "'false'" in prepare["run"]


def test_download_is_exact_and_expiry_can_fall_back(steps):
    """Artifact deletion between lookup and download must recover through a fresh producer."""
    download = next(step for step in steps if step.get("id") == "owned-download")
    assert download["continue-on-error"] is True
    assert download["with"]["artifact-ids"] == "${{ steps.owned-key.outputs.artifact-id }}"
    assert download["with"]["run-id"] == "${{ steps.owned-key.outputs.run-id }}"
    adopt = next(step for step in steps if step.get("id") == "owned-adopt")
    assert "steps.owned-download.outcome == 'success'" in adopt["if"]
    assert adopt["env"]["SOURCE_REVISION"] == "${{ steps.owned-key.outputs.revision }}"


def test_verified_hits_skip_inputs_build_tests_and_coverage(steps):
    """A hit skips all native work, while fallback still runs the normal validation path."""
    work = [
        step
        for step in steps
        if step.get("uses", "").endswith("/restore_inputs")
        or step.get("name")
        in {
            "Build component and run its tests",
            "Retain component coverage",
            "Prepare embedded Lua test and debugger tooling",
        }
    ]
    assert len(work) == 4
    assert all("steps.owned-adopt.outputs.hit != 'true'" in step["if"] for step in work)
    share = next(step for step in steps if step.get("name") == "Share compiled component")
    assert share.get("if", "success()") == "success()"
    assert share["with"]["if-no-files-found"] == "error"


def test_trusted_products_are_only_published_by_main_after_fresh_validation(steps):
    """A PR cache copy must never become a producer for another PR."""
    publish = next(step for step in steps if step.get("name") == "Retain trusted compiled product")
    assert "github.event_name == 'push'" in publish["if"]
    assert "github.ref == 'refs/heads/main'" in publish["if"]
    assert "steps.owned-adopt.outputs.hit != 'true'" in publish["if"]
    assert "steps.owned-key.outputs.key" in publish["with"]["name"]
    assert publish["with"]["retention-days"] == 14
    build = next(step for step in steps if step.get("name") == "Build component and run its tests")
    record = next(step for step in steps if step.get("name") == "Record validated product identity")
    assert steps.index(build) < steps.index(record) < steps.index(publish)
