"""Exercise component build commands and owned-product export contracts."""

import sys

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


@pytest.mark.parametrize("behavior", [True, False], ids=["mixed", "compatibility-only"])
def test_coverage_isolation(selected_build, monkeypatch, tmp_path, behavior):
    """Shared executables must contribute separate profiles and filtered inventories."""
    monkeypatch.chdir(tmp_path)
    config = build_component.read_yaml(None)
    config["pr_build_target"] = "atlas_validation"
    config["profiles"][0]["configure"] = "windows-coverage"
    labels = ["compatibility-ipc"]
    if behavior:
        labels.append("ipc")
    config["components"]["jobs"]["test_labels"] = labels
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
    assert len(reports) == len(labels)
    assert set(reports) == set(runs)
    assert len(set(runs.values())) == len(labels)
    for pattern, path in reports.items():
        assert str(path / "run-%m-%p.profraw") == runs[pattern]
        assert (path.name == "compatibility") == ("compatibility" in pattern)
