"""Exercise component build commands and owned-product export contracts."""

import subprocess
import sys
from contextlib import nullcontext
from types import SimpleNamespace

import pytest

from scripts.ci import build_component


@pytest.fixture
def selected_build(monkeypatch):
    """Provide a minimal component build configuration with reusable mocked execution records."""
    config = {
        "profiles": [{"configure": "windows-msvc", "configuration": "Debug"}],
        "components": {
            "jobs": {"build_targets": ["atlas_jobs", "atlas_jobs_tests"], "test_labels": ["jobs"]},
            "ui": {
                "build_targets": ["atlas_jobs", "atlas_ui_tests"],
                "test_labels": ["ui.behavior", "jobs"],
            },
        },
    }
    commands = []
    monkeypatch.setattr(build_component, "read_yaml", lambda _: config)
    monkeypatch.setattr(
        build_component.subprocess, "run", lambda command, **_: commands.append(command)
    )
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "build_component",
            "--component",
            "jobs",
            "ui",
            "--configure",
            "windows-msvc",
            "--configuration",
            "Debug",
        ],
    )
    return commands


def test_selected_components_build_shared_targets_once(selected_build):
    """Verify selected components build shared targets once."""
    build_component.main()
    command = next(item for item in selected_build if item[:2] == ["cmake", "--build"])
    assert command[command.index("--target") + 1 :] == [
        "atlas_jobs",
        "atlas_jobs_tests",
        "atlas_ui_tests",
    ]


def test_ctest_label_union_uses_cmake_supported_groups(selected_build):
    """Verify ctest label union uses cmake supported groups."""
    build_component.main()
    command = next(item for item in selected_build if item[0] == "ctest")
    assert command[command.index("-L") + 1] == r"^(jobs|ui\.behavior)$"
    assert "--no-tests=error" in command


def test_profile_rejects_excluded_components_before_building(selected_build):
    """Verify profile rejects excluded components before building."""
    build_component.read_yaml(None)["profiles"][0]["exclude_components"] = ["ui"]
    with pytest.raises(ValueError, match="excluded by this profile"):
        build_component.main()
    assert selected_build == []


def test_export_rejects_multiple_components_before_any_build(selected_build, monkeypatch):
    """Verify export rejects multiple components before any build."""
    monkeypatch.setattr(sys, "argv", [*sys.argv, "--export-products"])
    with pytest.raises(ValueError, match="exactly one component"):
        build_component.main()
    assert selected_build == []


def test_delivery_version_reaches_component_configuration(selected_build, monkeypatch):
    """Verify delivery version reaches component configuration."""
    monkeypatch.setenv("ATLAS_BUILD_VERSION", "1.2.3")
    build_component.main()
    assert "-DATLAS_VERSION=1.2.3" in selected_build[0]


def test_component_inventory_and_smokes(selected_build):
    """Run the configured report and require every compatibility label separately."""
    build_component.read_yaml(None)["components"]["jobs"]["test_labels"].append(
        "compatibility-jobs"
    )
    build_component.main()
    assert any("scripts.ci.cpp_inventory" in command for command in selected_build)
    assert [cmd[-1] for cmd in selected_build if cmd[0] == "ctest"] == [
        r"^(compatibility\-jobs)$",
        "^(jobs)$",
        r"^(ui\.behavior)$",
    ]


@pytest.fixture
def coverage_build(selected_build, monkeypatch, tmp_path):
    """Drive the coverage profile with scripted Ninja output and record each build attempt."""
    monkeypatch.chdir(tmp_path)
    config = build_component.read_yaml(None)
    config["pr_build_target"] = "atlas_validation"
    config["profiles"][0]["configure"] = "windows-coverage"
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "build_component",
            "--component",
            "jobs",
            "--configure",
            "windows-coverage",
            "--configuration",
            "Debug",
            "--pr",
        ],
    )
    monkeypatch.setenv("CMAKE_BUILD_PARALLEL_LEVEL", "4")
    results = []
    builds = []

    def launch(command, **kwargs):
        """Each build streams its own output and returns a distinct exit code."""
        builds.append((command, kwargs["env"]["CMAKE_BUILD_PARALLEL_LEVEL"]))
        status, output = results.pop(0)
        return nullcontext(
            SimpleNamespace(stdout=output.splitlines(keepends=True), wait=lambda: status)
        )

    monkeypatch.setattr(build_component.subprocess, "Popen", launch)
    monkeypatch.setattr(build_component, "collect_coverage", lambda *_: None)
    return results, builds, selected_build


LOCKED_LINK = (
    "FAILED: tests/ui_content/Debug/atlas_ui_content_tests.exe \n"
    "cmake -E vs_link_exe -- lld-link.exe && vcpkg.exe z-applocal\n"
    "The process cannot access the file because it is being used by another process.\n"
)


def test_coverage_retries_only_the_locked_build_then_runs_tests_once(coverage_build, capsys):
    """Keep the first diagnostic and the original target without repeating setup or tests."""
    results, builds, commands = coverage_build
    results.extend([(1, LOCKED_LINK), (0, "Linked successfully\n")])
    build_component.main()
    assert len(builds) == 2
    assert builds[0][0][-1] == "atlas_validation"
    assert builds[1] == (builds[0][0], "1")
    assert builds[0][1] == "4"
    assert [command[0] for command in commands] == ["cmake", sys.executable, "ctest"]
    assert LOCKED_LINK in capsys.readouterr().out


@pytest.mark.parametrize(
    "output",
    [
        pytest.param("FAILED: tests/app.exe\nlld-link: error: undefined symbol\n", id="link-error"),
        pytest.param(
            LOCKED_LINK.replace("tests/ui_content/Debug/atlas_ui_content_tests.exe", "a.obj"),
            id="compile",
        ),
        pytest.param(LOCKED_LINK + "FAILED: another.obj\nerror: compile failed\n", id="mixed"),
    ],
)
def test_coverage_does_not_retry_unrelated_failures(coverage_build, output):
    """An ordinary failure must stop validation before CTest."""
    results, builds, commands = coverage_build
    results.append((7, output))
    with pytest.raises(subprocess.CalledProcessError, match="exit status 7"):
        build_component.main()
    assert len(builds) == 1
    assert not any(command[0] == "ctest" for command in commands)


def test_persistent_coverage_lock_stops_after_one_retry(coverage_build):
    """Surface the retry exit code and never test stale binaries."""
    results, builds, commands = coverage_build
    results.extend([(1, LOCKED_LINK), (9, LOCKED_LINK)])
    with pytest.raises(subprocess.CalledProcessError, match="exit status 9"):
        build_component.main()
    assert len(builds) == 2
    assert not any(command[0] == "ctest" for command in commands)


def test_coverage_test_failure_never_restarts_the_build(coverage_build, monkeypatch):
    """Even the same diagnostic during CTest must fail without a second invocation."""
    results, builds, _ = coverage_build
    results.append((0, ""))
    suites = []

    def run(command, **kwargs):
        """Simulate a failing test after successful configuration and linking."""
        if command[0] == "ctest":
            suites.append(command)
            raise subprocess.CalledProcessError(8, command, output=LOCKED_LINK)

    monkeypatch.setattr(build_component.subprocess, "run", run)
    with pytest.raises(subprocess.CalledProcessError, match="exit status 8"):
        build_component.main()
    assert len(builds) == len(suites) == 1


@pytest.mark.parametrize("behavior", [True, False], ids=["mixed", "compatibility-only"])
def test_coverage_isolation(coverage_build, monkeypatch, behavior):
    """Shared executables must contribute separate profiles and filtered inventories."""
    results, builds, _ = coverage_build
    results.append((0, ""))
    config = build_component.read_yaml(None)
    labels = ["compatibility-ipc"]
    if behavior:
        labels.append("ipc")
    config["components"]["jobs"]["test_labels"] = labels
    runs = {}
    reports = {}

    def run(command, **kwargs):
        """Capture the profile destination during each invocation."""
        if command[0] == "ctest":
            runs[command[-1]] = kwargs["env"]["LLVM_PROFILE_FILE"]

    monkeypatch.setattr(build_component.subprocess, "run", run)
    monkeypatch.setattr(
        build_component,
        "collect_coverage",
        lambda build, config, pattern, profiles: reports.update({pattern: profiles.resolve()}),
    )
    build_component.main()
    assert len(builds) == 1
    assert len(reports) == len(labels)
    assert set(reports) == set(runs)
    assert len(set(runs.values())) == len(labels)
    for pattern, path in reports.items():
        assert str(path / "run-%m-%p.profraw") == runs[pattern]
        assert (path.name == "compatibility") == ("compatibility" in pattern)
