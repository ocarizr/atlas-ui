"""Reject untrusted or unsuccessful owned-product producers before downloading."""

import pytest

from scripts.ci.owned_artifacts import find_product


@pytest.fixture
def catalog():
    """Provide exact artifact and producer responses without accessing GitHub."""
    artifact = dict(
        id=1,
        name="owned-trusted-jobs-windows-msvc-Debug-key",
        expired=False,
        workflow_run={"id": 10, "head_sha": "abc"},
    )
    run = dict(
        head_sha="abc",
        head_branch="main",
        event="push",
        path=".github/workflows/delivery.yml",
        head_repository={"full_name": "owner/repo"},
    )
    job = dict(
        name="validation / jobs / jobs / windows-msvc / Debug",
        status="completed",
        conclusion="success",
    )

    def fetch(path):
        """Serve only the first artifact page and the selected run/job metadata."""
        if "/artifacts?" in path:
            return {"artifacts": [artifact]} if "page=1&" in path else {"artifacts": []}
        return {"jobs": [job]} if "/jobs?" in path else run

    return artifact, run, job, fetch


def test_exact_successful_main_profile_is_reusable(catalog):
    """An unrelated failed workflow job does not invalidate a successful producer."""
    _, run, _, fetch = catalog
    run["conclusion"] = "failure"
    assert find_product(fetch, "owner/repo", "jobs", "windows-msvc", "Debug", "key", 20) == {
        "artifact-id": "1",
        "run-id": "10",
        "revision": "abc",
    }


@pytest.mark.parametrize(
    "mutation",
    [
        "expired",
        "pr",
        "fork",
        "workflow",
        "failed",
        "running",
        "profile",
        "revision",
        "same-run",
        "branch",
    ],
)
def test_untrusted_or_unavailable_products_fall_back_to_production(catalog, mutation):
    """A rejected product cannot reach input restoration or bypass the producer."""
    artifact, run, job, fetch = catalog
    if mutation == "expired":
        artifact["expired"] = True
    elif mutation == "pr":
        run["event"] = "pull_request"
    elif mutation == "fork":
        run["head_repository"]["full_name"] = "fork/repo"
    elif mutation == "workflow":
        run["path"] = ".github/workflows/pr.yml"
    elif mutation == "failed":
        job["conclusion"] = "failure"
    elif mutation == "running":
        job["status"] = "in_progress"
    elif mutation == "profile":
        artifact["name"] = "owned-trusted-jobs-windows-asan-Debug-key"
    elif mutation == "revision":
        run["head_sha"] = "other"
    elif mutation == "same-run":
        artifact["workflow_run"]["id"] = 20
    elif mutation == "branch":
        run["head_branch"] = "feature/repository/change"
    assert find_product(fetch, "owner/repo", "jobs", "windows-msvc", "Debug", "key", 20) == {}
