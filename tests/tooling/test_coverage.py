"""Keep coverage consolidation within Windows command-line limits without dropping profiles."""

import json
import subprocess
from types import SimpleNamespace

import pytest

from scripts.ci.coverage import collect_coverage, coverage_executables


def test_change_report_counts_each_branch_and_only_modified_lines(tmp_path):
    """A covered test harness cannot compensate for an uncovered library branch."""
    from scripts.ci.coverage import changed_coverage

    diff = "+++ b/libs/a.cpp\n@@ -1 +2,2 @@ fn\n+++ b/tests/a.cpp\n@@ -0,0 +5 @@"
    lines = [
        f"SF:{tmp_path / 'libs/a.cpp'}",
        "DA:1,3",
        "DA:2,0",
        "DA:3,9",
        "BRDA:3,0,0,9",
        "BRDA:3,0,1,-",
        "end_of_record",
        f"SF:{tmp_path / 'tests/a.cpp'}",
        "DA:5,8",
        "end_of_record",
        f"SF:{tmp_path / 'build/vendor/a.cpp'}",
        "DA:1,20",
        "end_of_record",
    ]
    report = changed_coverage(tmp_path, diff, lines)
    assert report["libs/a.cpp"] == {"group": "library", "lines": [1, 2], "branches": [1, 2]}
    assert report["tests/a.cpp"]["group"] == "harness"
    assert report["tests/a.cpp"]["lines"] == [1, 1]
    assert "build/vendor/a.cpp" not in report


def test_native_harness_uses_owned_child_instead_of_python(tmp_path):
    """A Python protocol driver contributes its instrumented native child to LLVM reports."""
    build = tmp_path / "build"
    host = build / "tools/Debug/host.exe"
    interpreter = tmp_path / "python/python.exe"
    inventory = {"tests": [{"command": [str(interpreter), "smoke.py", str(host)]}]}
    assert coverage_executables(inventory, build) == [str(host.resolve())]


def test_cmake_script_definitions_use_owned_executable_values(tmp_path):
    """CMake script arguments contribute the native tools rather than their option strings."""
    build = tmp_path / "build"
    cook = build / "Debug/atlas_cook.exe"
    package = build / "Debug/atlas_package.exe"
    verifier = build / "verification = tools/atlas_content_tools_verify.exe"
    inventory = {
        "tests": [
            {
                "command": [
                    str(tmp_path / "cmake/bin/cmake.exe"),
                    f"-Dcook={cook}",
                    f"-Dpackage={package}",
                    f"-Dverify:FILEPATH={verifier}",
                    "-P",
                    "cli.cmake",
                ]
            }
        ]
    }

    assert coverage_executables(inventory, build) == sorted(
        str(path.resolve()) for path in (cook, package, verifier)
    )


def test_external_uninstrumented_command_cannot_be_reported_as_owned(tmp_path):
    """A foreign interpreter is not an instrumented Atlas test product."""
    inventory = {"tests": [{"command": [str(tmp_path / "python/python.exe"), "smoke.py"]}]}
    with pytest.raises(ValueError, match="owned native"):
        coverage_executables(inventory, tmp_path / "build")


@pytest.mark.parametrize(
    "directory", ["profiles", "profile data, with spaces"], ids=["plain", "spaces-and-comma"]
)
def test_many_profiles_merge_without_expanding_command_line(tmp_path, monkeypatch, directory):
    """A file-list merge retains every profile even when positional paths exceed Windows limits."""
    profiles = tmp_path / directory
    profiles.mkdir()
    names = [f"run-{index:05}.profraw" for index in range(500)]
    for name in names:
        (profiles / name).write_bytes(b"")
    invocations = []

    def run(command, **options):
        """Model the Windows limit and the registered native test inventory."""
        if len(subprocess.list2cmdline(command)) > 32767:
            raise OSError(206, "command line too long")
        invocations.append((command, options))
        if command[0] == "ctest":
            return SimpleNamespace(stdout=json.dumps({"tests": [{"command": ["renderer.exe"]}]}))
        return SimpleNamespace(stdout="coverage report\n")

    monkeypatch.setattr("scripts.ci.coverage.subprocess.run", run)
    collect_coverage(tmp_path / "build", "Debug", "renderer", profiles)
    merge, options = invocations[0]
    assert "--input-files=inputs.txt" in merge
    assert options["cwd"] == profiles
    assert (profiles / "inputs.txt").read_text(encoding="utf-8").splitlines() == names
    assert (profiles / "report.txt").read_text(encoding="utf-8") == "coverage report\n"


def test_missing_profiles_fail_before_invoking_tools(tmp_path, monkeypatch):
    """An empty capture never becomes a passing coverage report."""

    def run(*args, **options):
        """Reject unexpected native commands when no tests produced data."""
        pytest.fail("tools must not run without profiles")

    monkeypatch.setattr("scripts.ci.coverage.subprocess.run", run)
    with pytest.raises(ValueError, match="no LLVM coverage profiles"):
        collect_coverage(tmp_path / "build", "Debug", "renderer", tmp_path / "profiles")
