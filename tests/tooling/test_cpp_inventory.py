"""Exercise target attribution against CMake configuration output."""

import subprocess
from pathlib import Path

import pytest


def test_configured_link_requires_a_build_and_impact_path():
    """A behavioral dependency alone does not make a compiled library available."""
    from scripts.ci.cpp_inventory import validate_links

    config = {
        "profiles": [],
        "components": {
            "ui": {"build_targets": ["atlas_ui"], "depends_on": ["jobs"]},
            "jobs": {"build_targets": ["atlas_jobs"]},
        },
    }
    targets = {"atlas_ui": {"links": ["atlas::jobs"], "components": ["ui"]}}
    with pytest.raises(ValueError, match="atlas_ui.*atlas::jobs.*build_requires"):
        validate_links(targets, config)
    config["components"]["ui"].update(build_requires=["jobs"], depends_on=[])
    with pytest.raises(ValueError, match="atlas_ui.*atlas::jobs.*depends_on"):
        validate_links(targets, config)
    config["components"]["ui"]["depends_on"] = ["jobs"]
    validate_links(targets, config)


def test_target_inventory(tmp_path):
    """Separate generated, vendor and installed inputs from shared owned source."""
    module = Path("cmake/atlas_cpp_inventory.cmake").resolve().as_posix()
    (tmp_path / "CMakeLists.txt").write_text(
        """
cmake_minimum_required(VERSION 3.25)
project(inventory NONE)
set(ATLAS_PREBUILT_ROOT "${CMAKE_SOURCE_DIR}/installed")
add_library(vendor IMPORTED INTERFACE)
add_library(atlas::jobs IMPORTED INTERFACE)
foreach(name atlas_tool atlas_tests)
    add_library(${name} STATIC shared.cpp "${CMAKE_BINARY_DIR}/generated.cpp")
    set_target_properties(${name} PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(${name} PRIVATE include "${ATLAS_PREBUILT_ROOT}/include")
endforeach()
target_link_libraries(atlas_tests PRIVATE atlas_tool atlas::jobs)
include("{module}")
""".replace("{module}", module),
        encoding="utf-8",
    )
    for path, content in {
        "shared.cpp": "#include <atlas/local.hpp>\n#include <atlas/import.hpp>\nthrow error();",
        "include/atlas/local.hpp": "try {}",
        "installed/include/atlas/import.hpp": "throw external();",
        "out/generated.cpp": "throw generated();",
    }.items():
        file = tmp_path / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(content, encoding="utf-8")
    build = tmp_path / "out"
    subprocess.run(
        ["cmake", "-S", str(tmp_path), "-B", str(build), "-DCMAKE_BUILD_TYPE=Debug"], check=True
    )
    from scripts.ci.cpp_inventory import inventory

    report = inventory(tmp_path, build, "Debug", {"shared.cpp", "include/atlas/local.hpp"})
    assert report["imports"] == {"vendor": "vendor", "atlas::jobs": "installed"}
    assert report["targets"]["atlas_tests"]["links"] == ["atlas::jobs", "atlas_tool"]
    assert report["file_debt"] == {
        "shared.cpp": {"throw": 1},
        "include/atlas/local.hpp": {"try": 1},
    }
    for name in ("atlas_tool", "atlas_tests"):
        target = report["targets"][name]
        assert target["generated"] == ["generated.cpp"]
        assert target["installed"] == ["atlas/import.hpp"]
        assert target["public"] == ["include/atlas/local.hpp"]
        assert target["debt"] == {"throw": 1, "try": 1}
        assert target["sources"] == ["shared.cpp"]
