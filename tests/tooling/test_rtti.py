"""Exercise private compiler policy through a real standalone install and consumer."""

import json
import subprocess
from pathlib import Path

import pytest


@pytest.mark.parametrize(
    ("change", "diagnostic"),
    [
        ("", "missing private RTTI policy"),
        (
            "atlas_configure_target(example)\nadd_library(atlas_protocol STATIC example.cpp)",
            "requires generated sources",
        ),
        (
            "atlas_configure_target(example)\ntarget_compile_options(example INTERFACE /GR-)",
            "exports an RTTI policy",
        ),
        (
            """atlas_configure_target(example)
if(MSVC)
    set_source_files_properties(example.cpp PROPERTIES COMPILE_OPTIONS /GR)
else()
    set_source_files_properties(example.cpp PROPERTIES COMPILE_OPTIONS -frtti)
endif()""",
            "Atlas requires",
        ),
    ],
    ids=["missing-helper", "mixed-ipc", "leaked-option", "source-override"],
)
def test_rejects_rtti_policy_regressions(tmp_path, change, diagnostic):
    """Reject bypassed helpers, usage requirements and late overrides."""
    modules = Path("cmake").resolve().as_posix()
    build = tmp_path / "build with spaces"
    (tmp_path / "example.cpp").write_text("int value() { return 0; }\n", encoding="utf-8")
    (tmp_path / "CMakeLists.txt").write_text(
        f"""
cmake_minimum_required(VERSION 3.25)
project(policy LANGUAGES CXX)
add_library(atlas::instrumentation INTERFACE IMPORTED)
include("{modules}/atlas_target_options.cmake")
add_library(example STATIC example.cpp)
{change}
include("{modules}/atlas_cpp_inventory.cmake")
""",
        encoding="utf-8",
    )
    result = subprocess.run(
        ["cmake", "-S", tmp_path, "-B", build, "-G", "Ninja"], capture_output=True, text=True
    )
    if result.returncode == 0:
        result = subprocess.run(["cmake", "--build", build], capture_output=True, text=True)
    assert result.returncode != 0
    assert diagnostic in result.stdout + result.stderr


def test_installed_jobs_preserves_consumer_rtti(tmp_path):
    """Compile and run both consumer modes against the same installed library."""
    build = tmp_path / "jobs"
    prefix = tmp_path / "installed kit"
    consumer = tmp_path / "consumer"
    subprocess.run(
        [
            "cmake",
            "-S",
            "libs/jobs",
            "-B",
            build,
            "-G",
            "Ninja",
            "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
            f"-DCMAKE_INSTALL_PREFIX={prefix}",
        ],
        check=True,
    )
    commands = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
    assert commands
    for entry in commands:
        assert {"/GR-", "-fno-rtti"}.intersection(entry["command"].split()), entry["file"]
    subprocess.run(["cmake", "--build", build, "-j", "4", "--target", "install"], check=True)
    (tmp_path / "CMakeLists.txt").write_text(
        """
cmake_minimum_required(VERSION 3.25)
project(consumer LANGUAGES CXX)
find_package(atlas_jobs 1.1.0 CONFIG REQUIRED)
enable_testing()
foreach(mode default disabled)
    add_executable(${mode} main.cpp)
    target_link_libraries(${mode} PRIVATE atlas::jobs)
    add_test(NAME ${mode} COMMAND ${mode})
endforeach()
target_compile_definitions(disabled PRIVATE EXPECT_DISABLED)
if(MSVC)
    target_compile_options(disabled PRIVATE /GR-)
else()
    target_compile_options(disabled PRIVATE -fno-rtti)
endif()
""",
        encoding="utf-8",
    )
    (tmp_path / "main.cpp").write_text(
        """
#include <atlas/jobs/execution.hpp>
#include <atlas/jobs/job_system.hpp>
#if defined(_CPPRTTI) || defined(__GXX_RTTI)
#ifdef EXPECT_DISABLED
#error Expected disabled RTTI
#endif
#elif !defined(EXPECT_DISABLED)
#error Atlas changed the consumer default
#endif
int main() {
    {
        const atlas::jobs::nonblocking_scope observer;
        if (atlas::jobs::is_coordinator_thread()) return 2;
    }
    if (!atlas::jobs::is_coordinator_thread()) return 3;
    int result = 0;
    atlas::jobs::job_system workers{1};
    workers.wait(workers.submit([&] { result = 42; }));
    const auto task = workers.dispatcher().run("typed", [](atlas::jobs::job_context&) noexcept {
        return atlas::jobs::job_result::failure(
            atlas::jobs::job_failure{atlas::jobs::job_errc::callback_failed, 7});
    });
    const auto outcome = task.wait_result();
    return result == 42 && outcome.error_if() && outcome.error_if()->detail == 7 ? 0 : 1;
}
""",
        encoding="utf-8",
    )
    subprocess.run(
        ["cmake", "-S", tmp_path, "-B", consumer, "-G", "Ninja", f"-DCMAKE_PREFIX_PATH={prefix}"],
        check=True,
    )
    subprocess.run(["cmake", "--build", consumer], check=True)
    subprocess.run(
        ["ctest", "--test-dir", consumer, "--no-tests=error", "--timeout", "30"], check=True
    )
