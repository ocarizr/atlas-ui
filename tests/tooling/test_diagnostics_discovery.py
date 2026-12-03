"""Keep hosted GoogleTest discovery independent from individual case limits."""

import re
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]


@pytest.mark.parametrize(
    ("component", "case_timeout"),
    [
        ("diagnostics", 20),
        ("renderer", 30),
        ("renderer_jobs", 60),
        ("renderer_content", 60),
        ("window", 30),
        ("ui", 30),
    ],
    ids=["diagnostics", "renderer", "renderer-jobs", "renderer-content", "window", "ui"],
)
def test_instrumented_discovery_has_its_own_startup_budget(tmp_path, component, case_timeout):
    """Configure the real test target and inspect the effective PRE_TEST discovery invocation."""
    project = tmp_path / "CMakeLists.txt"
    project.write_text(
        "cmake_minimum_required(VERSION 3.25)\n"
        "project(discovery_policy LANGUAGES CXX)\n"
        "include(CTest)\n"
        "include(GoogleTest)\n"
        "add_library(instrumentation INTERFACE)\n"
        "add_library(atlas::instrumentation ALIAS instrumentation)\n"
        "add_library(diagnostics INTERFACE)\n"
        "add_library(atlas::diagnostics ALIAS diagnostics)\n"
        "add_library(renderer INTERFACE)\n"
        "add_library(atlas::renderer ALIAS renderer)\n"
        "add_library(renderer_jobs INTERFACE)\n"
        "add_library(atlas::renderer_jobs ALIAS renderer_jobs)\n"
        "add_library(renderer_content INTERFACE)\n"
        "add_library(atlas::renderer_content ALIAS renderer_content)\n"
        "add_library(window INTERFACE)\n"
        "add_library(atlas::window ALIAS window)\n"
        "add_library(ui INTERFACE)\n"
        "add_library(atlas::ui ALIAS ui)\n"
        "add_library(pugixml INTERFACE)\n"
        "add_library(pugixml::pugixml ALIAS pugixml)\n"
        "add_library(gtest_main INTERFACE)\n"
        "add_library(GTest::gtest_main ALIAS gtest_main)\n"
        f'include("{(ROOT / "cmake/atlas_target_options.cmake").as_posix()}")\n'
        f'add_subdirectory("{(ROOT / "tests" / component).as_posix()}" {component})\n',
        encoding="utf-8",
    )
    build = tmp_path / "build"
    result = subprocess.run(
        ["cmake", "-S", str(tmp_path), "-B", str(build), "-G", "Ninja"],
        capture_output=True,
        text=True,
        timeout=120,
    )
    assert result.returncode == 0, result.stdout + result.stderr
    includes = list((build / component).glob("*_include.cmake"))
    assert includes, "GoogleTest must generate a discovery invocation"
    discovery = "\n".join(path.read_text(encoding="utf-8") for path in includes)
    budget = re.search(r"TEST_DISCOVERY_TIMEOUT\s+\[==\[(\d+)\]==\]", discovery)
    assert budget, discovery
    assert int(budget[1]) == 30, "Cold hosted startup needs its own 30-second discovery budget"
    label = component.replace("_", "-")
    assert f"LABELS;{label};TIMEOUT;{case_timeout}" in discovery, (
        f"Individual case limits must remain {case_timeout} seconds"
    )


@pytest.mark.parametrize(
    "path",
    [
        path
        for path in sorted((ROOT / "tests").rglob("CMakeLists.txt"))
        + [ROOT / "cmake/atlas_applications.cmake"]
        if re.search(r"\bgtest_discover_tests\s*\(", path.read_text(encoding="utf-8"))
    ],
    ids=lambda path: path.relative_to(ROOT).as_posix(),
)
def test_owned_suites_do_not_fall_back_to_five_second_discovery(path):
    """Guard every owned GoogleTest registration, including application test targets."""
    calls = re.findall(
        r"\bgtest_discover_tests\s*\(([^)]*)\)", path.read_text(encoding="utf-8"), re.DOTALL
    )
    assert calls, f"No GoogleTest registration found in {path}"
    for call in calls:
        assert re.search(r"\bDISCOVERY_TIMEOUT\s+30\b", call), (
            f"{path.relative_to(ROOT)} must give discovery its own 30-second budget: {call}"
        )
