"""Exercise the isolated validation library and installed targets without vendor packages."""

import json
import subprocess
import sys
from pathlib import Path

import pytest


@pytest.mark.parametrize("compiler", ["cl", "clang-cl"] if sys.platform == "win32" else ["c++"])
def test_installed_catalog_without_exceptions(tmp_path, compiler):
    """Build both sides without EH or RTTI and exercise the installed C++20 contract."""
    root = Path.cwd().as_posix()
    kit = tmp_path / "installed kit"
    producer = tmp_path / "producer"
    consumer = tmp_path / "consumer"
    (tmp_path / "CMakeLists.txt").write_text(
        f"""
cmake_minimum_required(VERSION 3.25)
project(validation LANGUAGES CXX)
include("{root}/cmake/atlas_target_options.cmake")
include("{root}/cmake/atlas_exports.cmake")
add_library(atlas::instrumentation INTERFACE IMPORTED)
string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${{CMAKE_CXX_FLAGS}}")
if(MSVC)
    add_compile_options(/EHs-c- /D_HAS_EXCEPTIONS=0)
else()
    add_compile_options(-fno-exceptions)
endif()
add_subdirectory("{root}/libs/result" result)
add_subdirectory("{root}/libs/localization/validation" validation)
install(EXPORT atlas_localization_exports FILE localization.cmake
        NAMESPACE atlas:: DESTINATION share/atlas)
install(DIRECTORY "{root}/libs/localization/include/" DESTINATION include)
""",
        encoding="utf-8",
    )
    options = [
        "-G",
        "Ninja",
        f"-DCMAKE_CXX_COMPILER={compiler}",
        "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
    ]
    for source, build, setting in [
        (tmp_path, producer, f"-DCMAKE_INSTALL_PREFIX={kit}"),
        ("tests/localization/consumer", consumer, f"-Dkit={kit}"),
    ]:
        subprocess.run(["cmake", "-S", source, "-B", build, *options, setting], check=True)
        commands = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
        assert commands
        for entry in commands:
            flags = entry["command"].split()
            assert {"/GR-", "/EHs-c-"} <= set(flags) or {"-fno-rtti", "-fno-exceptions"} <= set(
                flags
            )
            assert "/EHsc" not in flags
        subprocess.run(["cmake", "--build", build], check=True)
        if build == producer:
            subprocess.run(["cmake", "--install", build], check=True)
    subprocess.run(["ctest", "--test-dir", consumer, "--no-tests=error"], check=True)
