"""Discover exact owned products from successful main delivery producers only."""

from urllib.error import HTTPError
from urllib.parse import quote


def producer_succeeded(fetch, repository, run_id, component, configure, configuration):
    """Check the exact component/profile job, including paginated workflow job lists."""
    suffix = f"{component} / {configure} / {configuration}"
    page = 1
    while True:
        jobs = fetch(f"/repos/{repository}/actions/runs/{run_id}/jobs?page={page}&per_page=100")[
            "jobs"
        ]
        if any(
            job["name"].endswith(" / " + suffix)
            and job.get("status") == "completed"
            and job.get("conclusion") == "success"
            for job in jobs
        ):
            return True
        if len(jobs) < 100:
            return False
        page += 1


def find_product(fetch, repository, component, configure, configuration, key, current_run):
    """Return immutable artifact ID and verified origin, or a cold producer on cache miss."""
    name = f"owned-trusted-{component}-{configure}-{configuration}-{key}"
    page = 1
    while True:
        artifacts = fetch(
            f"/repos/{repository}/actions/artifacts?name={quote(name)}&page={page}&per_page=100"
        )["artifacts"]
        for artifact in artifacts:
            if artifact.get("expired") or artifact["name"] != name:
                continue
            origin = artifact.get("workflow_run", {})
            run_id = origin.get("id")
            if not run_id or run_id == current_run:
                continue
            try:
                run = fetch(f"/repos/{repository}/actions/runs/{run_id}")
                if (
                    run.get("head_branch") != "main"
                    or run.get("event") != "push"
                    or run.get("path") != ".github/workflows/delivery.yml"
                    or run.get("head_repository", {}).get("full_name") != repository
                    or not run.get("head_sha")
                    or run["head_sha"] != origin.get("head_sha")
                ):
                    continue
                if producer_succeeded(
                    fetch, repository, run_id, component, configure, configuration
                ):
                    return {
                        "artifact-id": str(artifact["id"]),
                        "run-id": str(run_id),
                        "revision": run["head_sha"],
                    }
            except HTTPError as error:
                if error.code not in {404, 410}:
                    raise
        if len(artifacts) < 100:
            return {}
        page += 1
