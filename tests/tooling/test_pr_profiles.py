"""Verify that pull requests share builds without dropping consumer checks."""

import json
import os
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

from scripts.ci import build_component, impact
from scripts.ci.config import read_yaml
from scripts.ci.configure import configure_command
from scripts.ci.parallel_plan import plan_components


@pytest.fixture
def config():
    """Read the same dependency graph used on hosted runners."""
    return read_yaml(".ci/components.yaml")


def test_global_pr_splits_only_static_analysis_profiles(config):
    """Each analysis job validates one owner and builds its affected parents for linking."""
    selected = set(config["components"])
    rows = impact.pr_profiles(config, selected)["include"]
    plan = plan_components(config, selected)
    assert len(rows) < 256
    for profile in config["profiles"]:
        preset = profile["configure"]
        jobs = [
            row
            for row in rows
            if row["configure"] == preset and row["configuration"] == profile["configuration"]
        ]
        expected = sorted(
            set(plan["components"])
            - (
                set()
                if preset == "windows-msvc" and profile["configuration"] == "Release"
                else {"jobs-benchmark"}
            )
            - set(profile.get("exclude_components", []))
        )
        split = preset in {"windows-analysis", "windows-tidy"}
        assert [row["components"] for row in jobs] == (
            [[name] for name in expected] if split else [expected]
        )
        for row in jobs:
            assert row["prerequisites"] == []
            owner = row["components"][0]
            assert row["suffix"] == (f"-{owner}" if split else "")
            assert row["build_only"] == (plan["prerequisites"][owner] if split else [])
    assert "jobs-benchmark" in plan["components"]


@pytest.mark.parametrize(
    "selected",
    [set(), {"core"}],
    ids=["documentation", "no-targets"],
)
def test_no_native_pr_jobs_for_empty_profiles(config, selected):
    """Empty selections cannot trigger a default full CMake build."""
    assert impact.pr_profiles(config, selected) == {"include": []}


def test_benchmark_only_change_executes_the_release_contract(config):
    """A benchmark change must exercise the compiled Python contracts even without library edits."""
    rows = impact.pr_profiles(config, {"jobs-benchmark"})["include"]
    assert [(row["configure"], row["configuration"], row["components"]) for row in rows] == [
        ("windows-msvc", "Release", ["jobs-benchmark"])
    ]
    assert "jobs" in rows[0]["prerequisites"]


def test_release_probes_use_build_products(commands, monkeypatch):
    """The selected native target must reach the Python test phase after successful CTest."""
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "build_component",
            "--pr",
            "--component",
            "ui-content",
            "--configure",
            "windows-msvc",
            "--configuration",
            "Release",
        ],
    )
    build_component.main()
    assert "-DATLAS_BUILD_BENCHMARKS=ON" in commands[0]
    assert any("atlas_ui_readiness_benchmark" in arg for arg in commands[0])
    assert "scripts.ci.benchmark_checks" in commands[-1]
    assert "ui-content" in commands[-1]
    assert commands[-2][0] == "ctest"


def test_pr_separates_affected_consumers_from_reusable_prerequisites(config):
    """An unchanged transitive dependency may be reused, a consumer never may."""
    selected = impact.select_components(config, ["libs/streaming/src/file_pump.cpp"])
    rows = impact.pr_profiles(config, selected)["include"]
    assert "editor" in selected
    for row in rows:
        owners = set(row["components"])
        parents = set(plan_components(config, owners)["components"]) - owners
        assert set(row["prerequisites"]) == parents - selected
        assert set(row["build_only"]) == parents & selected
        if "editor" in owners:
            assert "jobs" in row["prerequisites"]
            assert "streaming" in owners | set(row["build_only"])


def test_native_only_change_skips_portable(config):
    """Profile exclusions are applied before resolving prerequisites."""
    rows = impact.pr_profiles(config, {"windows"})["include"]
    assert len(rows) == len(config["profiles"]) - 1
    assert all(row["configure"] != "windows-portable" for row in rows)


def test_clang_release_validates_only_renderer_and_builds_its_prerequisites(config):
    """The targeted profiling-off build must enter the actual PR validation matrix."""
    rows = impact.pr_profiles(config, {"renderer", "window", "editor", "ipc"})["include"]
    [probe] = [row for row in rows if row["configure"] == "windows-clang"]
    assert probe["configuration"] == "Release"
    assert probe["components"] == ["renderer"]
    assert set(probe["build_only"]) == set(
        plan_components(config, {"renderer"})["prerequisites"]["renderer"]
    )
    assert not probe["prerequisites"]
    assert not any(
        row["configure"] == "windows-clang"
        for row in impact.pr_profiles(config, {"ipc"})["include"]
    )
    command = configure_command(
        probe["configure"],
        environment={"ATLAS_BUILD_CONFIGURATION": probe["configuration"]},
        components=probe["components"],
        pr=True,
    )
    assert "-DATLAS_PROFILING=off" in command


@pytest.fixture
def commands(monkeypatch, tmp_path):
    """Run the real CLI planner with an isolated build directory and recorded subprocesses."""
    config = read_yaml(".ci/components.yaml")
    monkeypatch.chdir(tmp_path)
    monkeypatch.setattr(build_component, "read_yaml", lambda _: config)
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "build_component",
            "--component",
            "jobs",
            "memory",
            "--configure",
            "windows-msvc",
            "--configuration",
            "Debug",
            "--pr",
        ],
    )
    calls = []

    def launch(command, consume, **_):
        """Record streamed builds without launching a real CMake process."""
        calls.append(command)
        return 0

    def run(command, **_):
        """Emit the runtime result before the release benchmark phase."""
        calls.append(command)
        if command[0] == "ctest" and command[-1] == r"^(ui\-content)$":
            report = Path(command[command.index("--output-junit") + 1])
            report.parent.mkdir(parents=True, exist_ok=True)
            report.write_text(
                '<testsuite><testcase name="flow_runtime_test.'
                'FailedCancelledAndStaleLoadsLeaveCurrentScreen"/>'
                "</testsuite>",
                encoding="utf-8",
            )

    monkeypatch.setattr(build_component, "stream", launch)
    monkeypatch.setattr(build_component.subprocess, "run", run)
    return calls


def test_pr_builds_once_and_requires_tests_for_each_label(commands):
    """A populated suite must not mask an empty one or cause a repeated compilation."""
    build_component.main()
    assert "-DATLAS_BUILD_BENCHMARKS=OFF" in commands[0]
    builds = [cmd for cmd in commands if cmd[:2] == ["cmake", "--build"]]
    assert len(builds) == 1
    assert not any(
        "benchmark" in arg for arg in commands[0] if arg.startswith("-DATLAS_VALIDATION_TARGETS=")
    )
    assert builds[0][-1] == "atlas_validation"
    tests = [cmd for cmd in commands if cmd[0] == "ctest"]
    assert all("--no-tests=error" in cmd and "--stop-on-failure" in cmd for cmd in tests)
    assert [cmd[cmd.index("-L") + 1] for cmd in tests] == ["^(jobs)$", "^(memory)$"]
    assert not any("--install" in cmd for cmd in commands)


def test_analysis_build_only_parents_skip_tests_and_imports(commands, monkeypatch):
    """An affected parent builds from source and gets its own analysis job."""
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "build_component",
            "--pr",
            "--component",
            "asset-catalog",
            "--configure",
            "windows-tidy",
            "--configuration",
            "Debug",
            "--build-only",
            "diagnostics",
        ],
    )
    build_component.main()
    assert "-DATLAS_COMPONENTS=asset-catalog" in commands[0]
    assert "-DATLAS_BUILD_ONLY=diagnostics" in commands[0]
    assert [cmd[-1] for cmd in commands if cmd[0] == "ctest"] == [r"^(asset\-catalog)$"]


def test_profile_verifies_only_external_parents(commands):
    """An in-tree library needs no downloaded artifact, but a missing import must fail."""
    config = build_component.read_yaml(None)
    args = SimpleNamespace(
        configure="windows-msvc",
        configuration="Debug",
        component=["jobs-diagnostics"],
        build_only=["diagnostics"],
        pr=True,
    )
    with pytest.raises(ValueError, match="Missing compiled component: jobs$"):
        build_component.execute_build(
            args,
            config,
            [],
            [],
            dict(ATLAS_CI_ARTIFACTS="1", GITHUB_SHA="sha", GITHUB_RUN_ID="run"),
        )
    assert not commands


def test_pr_gate_rejects_skipped_selected_jobs():
    """The stable branch protection check must cover the actual pull request graph."""
    jobs = read_yaml(".github/workflows/pr.yml")["jobs"]
    assert jobs["required"]["name"] == "PR validation"
    assert set(jobs["required"]["needs"]) == set(jobs) - {"required"}
    assert jobs["native"]["strategy"]["fail-fast"] is True
    assert "needs.plan.outputs.profiles" in jobs["native"]["strategy"]["matrix"]
    assert "matrix.suffix" in jobs["native"]["name"]
    upload = next(
        step for step in jobs["native"]["steps"] if step.get("name", "").startswith("Retain Lua")
    )
    assert "matrix.suffix" in upload["with"]["name"]
    assert "vendor" in jobs["native"]["needs"]
    assert "strategy" not in jobs["format"]
    assert "has-build" in jobs["required"]["steps"][0]["run"]


@pytest.mark.parametrize(
    "job,result",
    [
        ("native", "skipped"),
        ("native", "cancelled"),
        ("vendor", "failure"),
        ("format", "skipped"),
        ("reference", "failure"),
        ("quality", "cancelled"),
        ("plan", "failure"),
        (None, "success"),
        (None, "skipped"),
    ],
    ids=[
        "native-skipped",
        "native-cancelled",
        "vendor-failed",
        "format-skipped",
        "reference-failed",
        "quality-cancelled",
        "plan-failed",
        "full",
        "docs-only",
    ],
)
def test_required_check_executes_the_planned_policy(job, result):
    """Execute the real PowerShell gate, including a valid documentation-only selection."""
    gate = read_yaml(".github/workflows/pr.yml")["jobs"]["required"]
    results = {name: {"result": "success"} for name in gate["needs"]}
    flag = "true" if job or result == "success" else "false"
    results["plan"]["outputs"] = {"has-build": flag, "has-formatting": flag}
    if job:
        results[job]["result"] = result
    elif flag == "false":
        for name in ["format", "vendor", "native"]:
            results[name]["result"] = "skipped"
    process = subprocess.run(
        ["pwsh", "-NoProfile", "-Command", gate["steps"][0]["run"]],
        env=dict(os.environ, RESULTS=json.dumps(results)),
        capture_output=True,
        text=True,
        timeout=30,
    )
    if job:
        assert process.returncode != 0
        assert f"Required check failed: {job}" in process.stderr
    else:
        assert process.returncode == 0, process.stderr
