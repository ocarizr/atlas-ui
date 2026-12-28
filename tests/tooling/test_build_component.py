"""Exercise component build commands and owned-product export contracts."""

import subprocess
import sys
from pathlib import Path

import pytest

from scripts.ci import build_component


@pytest.mark.parametrize(
    "case,reason",
    [
        ("", "Missing required"),
        ('<testcase name="lua_behavior_suites"><skipped/></testcase>', "skipped"),
    ],
    ids=["missing", "skipped"],
)
def test_another_case_cannot_hide_missing_lua_execution(tmp_path, case, reason):
    """The behavior suite must run even if another scripting test has passed."""
    report = tmp_path / "tests.xml"
    report.write_text(f'<testsuite><testcase name="other"/>{case}</testsuite>', encoding="utf-8")
    with pytest.raises(ValueError, match=reason):
        build_component.require_cases(report, {"lua_behavior_suites"})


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
def build_profile():
    """Use Ninja coverage by default and let parametrized cases select MSBuild."""
    return "windows-coverage"


@pytest.fixture
def scripted_build(selected_build, monkeypatch, tmp_path, build_profile):
    """Drive a PR profile with scripted build output and record each build attempt."""
    monkeypatch.chdir(tmp_path)
    config = build_component.read_yaml(None)
    config["pr_build_target"] = "atlas_validation"
    config["profiles"][0]["configure"] = build_profile
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "build_component",
            "--component",
            "jobs",
            "--configure",
            build_profile,
            "--configuration",
            "Debug",
            "--pr",
        ],
    )
    monkeypatch.setenv("CMAKE_BUILD_PARALLEL_LEVEL", "4")
    results = []
    builds = []

    def launch(command, consume, **kwargs):
        """Each build streams its own output and returns a distinct exit code."""
        builds.append((command, kwargs["env"]["CMAKE_BUILD_PARALLEL_LEVEL"]))
        status, output = results.pop(0)
        for line in output.splitlines(keepends=True):
            consume(line)
        return status

    def run(command, **kwargs):
        """A build that bypasses streaming must still surface its failure."""
        if command[:2] == ["cmake", "--build"]:
            status = launch(command, lambda _: None, **kwargs)
            if status:
                raise subprocess.CalledProcessError(status, command)
        else:
            selected_build.append(command)

    monkeypatch.setattr(build_component.subprocess, "run", run)
    monkeypatch.setattr(build_component, "stream", launch)
    monkeypatch.setattr(build_component, "collect_coverage", lambda *_: None)
    return results, builds, selected_build


LOCKED_LINK = (
    "FAILED: tests/ui_content/Debug/atlas_ui_content_tests.exe \n"
    "cmake -E vs_link_exe -- lld-link.exe && vcpkg.exe z-applocal\n"
    "The process cannot access the file because it is being used by another process.\n"
)


DEPLOYMENT_DENIED = r"""  Access is denied.
Cpp.targets(166,5): error MSB3075: The command "setlocal [ui.vcxproj]
Cpp.targets(166,5): error MSB3075: tools\vcpkg.exe z-applocal --target-binary=ui.exe --installed-bin-dir=bin [ui.vcxproj]
Cpp.targets(166,5): error MSB3075: if %errorlevel% neq 0 goto :cmEnd [ui.vcxproj]
Cpp.targets(166,5): error MSB3075: :VCEnd" exited with code 5. Please verify permissions. [ui.vcxproj]
"""

PORTABLE_DENIED = r"""FAILED: tests/jobs/Debug/jobs.exe
cmd.exe /C "cd . && cmake.exe -E vs_link_exe -- lld-link.exe && cmd.exe /C "cd /D D:\build\tests\jobs && D:\tools\vcpkg.exe z-applocal --target-binary=D:/build/tests/jobs/Debug/jobs.exe --installed-bin-dir=D:/installed/debug/bin""
Access is denied.
"""

RETRY_CASES = [
    pytest.param("windows-portable", PORTABLE_DENIED, id="portable-applocal"),
    pytest.param("windows-coverage", LOCKED_LINK, id="ninja-sharing-violation"),
    pytest.param("windows-asan", DEPLOYMENT_DENIED, id="asan-applocal"),
    pytest.param("windows-analysis", DEPLOYMENT_DENIED, id="analysis-applocal"),
    pytest.param("windows-msvc", DEPLOYMENT_DENIED, id="msvc-applocal"),
]


@pytest.mark.parametrize(("build_profile", "diagnostic"), RETRY_CASES)
def test_retry_keeps_target_and_runs_tests_once(scripted_build, capsys, diagnostic):
    """Keep the first diagnostic and the original target without repeating setup or tests."""
    results, builds, commands = scripted_build
    results.extend([(1, diagnostic), (0, "Linked successfully\n")])
    build_component.main()
    assert len(builds) == 2
    assert builds[0][0][-1] == "atlas_validation"
    assert builds[1] == (builds[0][0], "1")
    assert builds[0][1] == "4"
    assert [command[0] for command in commands] == ["cmake", sys.executable, "ctest"]
    assert diagnostic in capsys.readouterr().out


@pytest.mark.parametrize(
    ("build_profile", "output"),
    [
        pytest.param(
            "windows-coverage",
            "FAILED: tests/app.exe\nlld-link: error: undefined symbol\n",
            id="link-error",
        ),
        pytest.param(
            "windows-coverage",
            LOCKED_LINK.replace("tests/ui_content/Debug/atlas_ui_content_tests.exe", "a.obj"),
            id="compile",
        ),
        pytest.param(
            "windows-coverage",
            LOCKED_LINK + "FAILED: another.obj\nerror: compile failed\n",
            id="mixed-ninja",
        ),
        pytest.param(
            "windows-portable", PORTABLE_DENIED.replace("jobs.exe", "jobs.obj"), id="object"
        ),
        pytest.param(
            "windows-portable", PORTABLE_DENIED.replace("vcpkg.exe", "other.exe"), id="other-tool"
        ),
        pytest.param(
            "windows-portable",
            PORTABLE_DENIED.replace("D:/build/tests", "D:/other"),
            id="wrong-target",
        ),
        pytest.param(
            "windows-portable",
            PORTABLE_DENIED.replace('/bin"', '/bin && other.exe"'),
            id="extra-step",
        ),
        pytest.param(
            "windows-portable",
            PORTABLE_DENIED + "lld-link: error: missing symbol\n",
            id="mixed-link",
        ),
        pytest.param(
            "windows-portable", PORTABLE_DENIED.replace("cd /D", "other.exe /D"), id="other-step"
        ),
        pytest.param("windows-portable", PORTABLE_DENIED * 2, id="multiple-outputs"),
        pytest.param("windows-asan", "Access is denied.\n", id="unrelated-access-denied"),
        pytest.param(
            "windows-asan", DEPLOYMENT_DENIED.replace("vcpkg.exe", "other.exe"), id="other-command"
        ),
        pytest.param(
            "windows-asan", DEPLOYMENT_DENIED.replace("code 5.", "code 1."), id="other-exit"
        ),
        pytest.param("windows-asan", DEPLOYMENT_DENIED * 2, id="multiple-failures"),
        pytest.param(
            "windows-asan",
            DEPLOYMENT_DENIED + "main.cpp: error C2143: syntax error\n",
            id="mixed-msbuild",
        ),
        pytest.param("windows-asan", DEPLOYMENT_DENIED.replace("ui.exe", "ui.lib"), id="library"),
        pytest.param(
            "windows-asan",
            DEPLOYMENT_DENIED.replace(
                "5. Please verify permissions. [ui.vcxproj]", "5. [other.vcxproj]"
            ),
            id="different-projects",
        ),
        pytest.param(
            "windows-asan",
            DEPLOYMENT_DENIED.replace("if %errorlevel%", "copy other.dll"),
            id="extra-command",
        ),
        pytest.param(
            "windows-asan", DEPLOYMENT_DENIED.replace("Access is denied.", ""), id="missing-denial"
        ),
        pytest.param(
            "windows-asan", DEPLOYMENT_DENIED.replace("MSB3075", "MSB3073"), id="other-error"
        ),
    ],
)
def test_build_rejects_unrelated_diagnostics(scripted_build, output):
    """An ordinary build failure must stop validation before CTest."""
    results, builds, commands = scripted_build
    results.append((7, output))
    with pytest.raises(subprocess.CalledProcessError, match="exit status 7"):
        build_component.main()
    assert len(builds) == 1
    assert not any(command[0] == "ctest" for command in commands)


@pytest.mark.parametrize(("build_profile", "diagnostic"), RETRY_CASES)
def test_persistent_lock_stops_after_one_retry(scripted_build, diagnostic):
    """Surface the retry exit code and never test stale binaries."""
    results, builds, commands = scripted_build
    results.extend([(1, diagnostic), (9, diagnostic)])
    with pytest.raises(subprocess.CalledProcessError, match="exit status 9"):
        build_component.main()
    assert len(builds) == 2
    assert not any(command[0] == "ctest" for command in commands)


@pytest.mark.parametrize(("build_profile", "diagnostic"), RETRY_CASES)
def test_ctest_failure_never_restarts_the_build(scripted_build, monkeypatch, diagnostic):
    """Even the same diagnostic during CTest must fail without a second invocation."""
    results, builds, _ = scripted_build
    results.append((0, ""))
    suites = []

    def run(command, **kwargs):
        """Simulate a failing test after successful configuration and linking."""
        if command[0] == "ctest":
            suites.append(command)
            raise subprocess.CalledProcessError(8, command, output=diagnostic)

    monkeypatch.setattr(build_component.subprocess, "run", run)
    with pytest.raises(subprocess.CalledProcessError, match="exit status 8"):
        build_component.main()
    assert len(builds) == len(suites) == 1


@pytest.mark.parametrize("behavior", [True, False], ids=["mixed", "compatibility-only"])
def test_coverage_isolation(scripted_build, monkeypatch, behavior):
    """Shared executables must contribute separate profiles and filtered inventories."""
    results, builds, _ = scripted_build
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
            if command[-1] == "^(ipc)$":
                report = Path(command[command.index("--output-junit") + 1])
                report.write_text(
                    '<testsuite><testcase name="protocol_tests.reads_version_one_session_bytes"/>'
                    "</testsuite>",
                    encoding="utf-8",
                )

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
