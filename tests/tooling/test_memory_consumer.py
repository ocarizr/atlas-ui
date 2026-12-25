"""Check the installed allocator from external clients with and without unwinding."""

import subprocess
import sys
from pathlib import Path

import pytest


@pytest.mark.parametrize("compiler", ["cl", "clang-cl"] if sys.platform == "win32" else ["c++"])
def test_installed_memory_modes(tmp_path, compiler):
    """Keep PMR refusal and cleanup in the exception-enabled client of a checked library."""
    root = Path.cwd().as_posix()
    kit = tmp_path / "installed kit"
    producer = tmp_path / "producer"
    consumer = tmp_path / "consumer"
    options = ["-G", "Ninja", f"-DCMAKE_CXX_COMPILER={compiler}"]
    (tmp_path / "CMakeLists.txt").write_text(
        f"""
cmake_minimum_required(VERSION 3.25)
project(memory_kit LANGUAGES CXX)
include("{root}/cmake/atlas_target_options.cmake")
include("{root}/cmake/atlas_exports.cmake")
add_library(atlas::instrumentation INTERFACE IMPORTED)
set(ATLAS_REQUIRE_NO_EXCEPTIONS ON)
set(atlas_memory_backend system)
add_subdirectory("{root}/libs/result" result)
add_subdirectory("{root}/libs/memory" memory)
atlas_verify_target_options(atlas_memory)
""",
        encoding="utf-8",
    )
    subprocess.run(["cmake", "-S", tmp_path, "-B", producer, *options], check=True)
    subprocess.run(["cmake", "--build", producer], check=True)
    subprocess.run(["cmake", "--install", producer, "--prefix", kit], check=True)

    (tmp_path / "CMakeLists.txt").write_text(
        """
cmake_minimum_required(VERSION 3.25)
project(memory_client LANGUAGES CXX)
include("${kit}/share/atlas/result.cmake")
include("${kit}/share/atlas/memory.cmake")
enable_testing()
if(NO_UNWIND)
    if(MSVC)
        string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
        add_compile_options(/EHs-c- /WX)
    else()
        add_compile_options(-fno-exceptions -Werror)
    endif()
    add_executable(client checked.cpp)
    add_executable(unsupported EXCLUDE_FROM_ALL pmr.cpp)
    target_link_libraries(unsupported PRIVATE atlas::memory)
else()
    add_executable(client pmr.cpp)
endif()
target_link_libraries(client PRIVATE atlas::memory)
add_test(NAME memory_client COMMAND client)
""",
        encoding="utf-8",
    )
    (tmp_path / "checked.cpp").write_text(
        """
#include <atlas/memory/checked_resource.hpp>
int main() {
    atlas::memory::checked_resource resource;
    auto refused = resource.try_allocate(8, 3);
    if (!refused.error_if() ||
        *refused.error_if() != atlas::memory::allocation_errc::invalid_alignment) return 1;
    return resource.try_allocate(8).has_value() ? 0 : 2;
}
""",
        encoding="utf-8",
    )
    (tmp_path / "pmr.cpp").write_text(
        """
#include <atlas/memory/memory_resource.hpp>
#include <limits>
#include <vector>
int main() {
    auto owner = atlas::memory::make_resource({true});
    std::pmr::memory_resource& resource = *owner;
    try {
        std::pmr::vector<int> live(16, 1, &resource);
        (void)resource.allocate(std::numeric_limits<std::size_t>::max());
        return 1;
    } catch (const std::bad_alloc&) {
        const auto stats = owner->statistics();
        if (!stats.allocation_calls || stats.allocation_calls != stats.deallocation_calls ||
            stats.live_requested_bytes) return 2;
    }
    return owner->try_allocate(8).has_value() ? 0 : 3;
}
""",
        encoding="utf-8",
    )
    for mode in ("OFF", "ON"):
        subprocess.run(
            [
                "cmake",
                "-S",
                tmp_path,
                "-B",
                consumer,
                *options,
                f"-Dkit={kit}",
                f"-DNO_UNWIND={mode}",
            ],
            check=True,
        )
        subprocess.run(["cmake", "--build", consumer], check=True)
        subprocess.run(["ctest", "--test-dir", consumer, "--no-tests=error"], check=True)
    rejected = subprocess.run(
        ["cmake", "--build", consumer, "--target", "unsupported"], capture_output=True, text=True
    )
    assert rejected.returncode != 0
    assert "Standard PMR failures require unwinding" in rejected.stdout + rejected.stderr
