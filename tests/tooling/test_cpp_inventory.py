"""Exercise target attribution against CMake configuration output."""

import subprocess
from pathlib import Path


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
