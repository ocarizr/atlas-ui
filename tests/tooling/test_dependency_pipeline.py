"""Keep dependency reuse and validation workflows independently executable."""

from pathlib import Path

from scripts.ci.config import read_yaml

ROOT = Path(__file__).resolve().parents[2]


def test_quality_does_not_compile_dependencies():
    """Verify quality does not compile dependencies."""
    workflow = read_yaml(ROOT / ".github/workflows/reusable_quality.yml")
    commands = [step.get("run", "") for step in workflow["jobs"]["quality"]["steps"]]
    assert not any("cmake --preset" in command for command in commands)


def test_dependency_timeout_leaves_time_to_save_partial_cache():
    """Verify dependency timeout leaves time to save partial cache."""
    workflow = read_yaml(ROOT / ".github/workflows/reusable_dependencies.yml")
    job = workflow["jobs"]["dependencies"]
    install = next(step for step in job["steps"] if step.get("id") == "install")
    assert job["timeout-minutes"] >= install["timeout-minutes"] + 20
    save = next(step for step in job["steps"] if "/save@" in step.get("uses", ""))
    assert "always()" in save["if"]


def test_pr_requires_all_selected_profiles_without_delivery_exports():
    """Only delivery needs a separate producer workflow per component."""
    workflow = read_yaml(ROOT / ".github/workflows/pr.yml")
    assert "native" in workflow["jobs"]["required"]["needs"]
    steps = workflow["jobs"]["native"]["steps"]
    assert any("--pr" in step.get("run", "") for step in steps)
    assert all("--export-products" not in step.get("run", "") for step in steps)
    assert workflow["jobs"]["vendor"]["uses"].endswith("/reusable_dependencies.yml")


def test_cache_restores_previous_compatible_snapshots():
    """Verify cache restores previous compatible snapshots."""
    action = read_yaml(ROOT / ".github/workflows/reusable_dependencies.yml")
    restores = [
        step
        for step in action["jobs"]["dependencies"]["steps"]
        if "/restore@" in step.get("uses", "")
    ]
    assert len(restores) == 1
    assert restores[0]["with"]["restore-keys"].strip()
