"""Exercise private compiler policy through a real standalone install and consumer."""

import json
import subprocess
import sys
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


@pytest.mark.parametrize("compiler", ["cl", "clang-cl"] if sys.platform == "win32" else ["c++"])
def test_installed_jobs_preserves_consumer_modes(tmp_path, compiler):
    """Exercise legacy scheduler clients and a nonthrowing client of the same jobs kit."""
    build = tmp_path / "jobs"
    prefix = tmp_path / "installed kit"
    options = ["-G", "Ninja", f"-DCMAKE_CXX_COMPILER={compiler}"]
    subprocess.run(
        [
            "cmake",
            "-S",
            "libs/jobs",
            "-B",
            build,
            *options,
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
find_package(atlas_jobs 2.0.0 CONFIG REQUIRED)
enable_testing()
if(NO_UNWIND)
    add_compile_definitions(EXPECT_NO_UNWIND)
    if(MSVC)
        string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
        add_compile_options(/EHs-c- /WX)
    else()
        add_compile_options(-fno-exceptions -Werror)
    endif()
endif()
foreach(mode default no_rtti)
    add_executable(${mode} main.cpp)
    target_link_libraries(${mode} PRIVATE atlas::jobs)
    add_test(NAME ${mode} COMMAND ${mode})
endforeach()
target_compile_definitions(no_rtti PRIVATE EXPECT_NO_RTTI)
if(MSVC)
    target_compile_options(no_rtti PRIVATE /GR-)
else()
    target_compile_options(no_rtti PRIVATE -fno-rtti)
endif()
""",
        encoding="utf-8",
    )
    (tmp_path / "main.cpp").write_text(
        """
#ifdef _HAS_EXCEPTIONS
#error Atlas exported an STL exception setting
#endif
// The consumer owns this choice. MSVC's chrono header otherwise instantiates a handler.
#if defined(EXPECT_NO_UNWIND) && defined(_MSC_VER) && !defined(__clang__)
#define _HAS_EXCEPTIONS 0
#endif
#include <atlas/jobs/execution.hpp>
#include <atlas/jobs/job_result.hpp>
#include <atlas/jobs/job_observer.hpp>
#include <atlas/jobs/job_trace.hpp>
#include <atlas/jobs/job_system.hpp>
#if defined(_CPPRTTI) || defined(__GXX_RTTI)
#ifdef EXPECT_NO_RTTI
#error Expected disabled RTTI
#endif
#elif !defined(EXPECT_NO_RTTI)
#error Atlas changed the consumer RTTI default
#endif
#if defined(_CPPUNWIND) || defined(__cpp_exceptions) || defined(__EXCEPTIONS)
#ifdef EXPECT_NO_UNWIND
#error Expected disabled exceptions
#endif
#elif !defined(EXPECT_NO_UNWIND)
#error Atlas changed the consumer exception default
#endif
#ifdef __clang__
#ifdef EXPECT_NO_UNWIND
static_assert(!__has_feature(cxx_exceptions));
#else
static_assert(__has_feature(cxx_exceptions));
#endif
#endif
int main() {
    {
        const atlas::jobs::nonblocking_scope observer;
        if (atlas::jobs::is_coordinator_thread()) return 2;
    }
    if (!atlas::jobs::is_coordinator_thread()) return 3;
#ifdef EXPECT_NO_UNWIND
    using namespace atlas::jobs;
    const task_event event{.status = job_status::failed,
                           .failure = job_failure{job_errc::callback_failed, 7, 1}};
    if (!event.failure || event.failure->origin != 1) return 4;
    job_system workers{1};
    const auto refused = workers.dispatcher().parallel_for(
        "invalid", std::span<int>{}, 0, [](job_context&, std::span<int>) noexcept {});
    const auto failure = refused.outcome();
    if (!failure.error_if() || failure.error_if()->code != job_errc::invalid_range) return 5;
    static_assert(noexcept(nonblocking_scope{}));
    static_assert(noexcept(is_coordinator_thread()));
    static_assert(noexcept(job_result::failure(job_failure{job_errc::callback_failed, 7})));
    const auto outcome = job_result::failure(job_failure{job_errc::callback_failed, 7});
    return outcome.error_if() && outcome.error_if()->detail == 7 ? 0 : 1;
#else
    int result = 0;
    atlas::jobs::job_system workers{1};
    if (!workers.wait_result(workers.submit([&] { result = 42; })).has_value()) return 1;
    const auto task = workers.dispatcher().run("typed", [](atlas::jobs::job_context&) noexcept {
        return atlas::jobs::job_result::failure(
            atlas::jobs::job_failure{atlas::jobs::job_errc::callback_failed, 7});
    });
    const auto outcome = task.wait_result();
    return result == 42 && outcome.error_if() && outcome.error_if()->detail == 7 ? 0 : 1;
#endif
}
""",
        encoding="utf-8",
    )
    for no_unwind in ("OFF", "ON"):
        consumer = tmp_path / f"consumer-no-unwind-{no_unwind}"
        subprocess.run(
            [
                "cmake",
                "-S",
                tmp_path,
                "-B",
                consumer,
                *options,
                f"-DCMAKE_PREFIX_PATH={prefix}",
                f"-DNO_UNWIND={no_unwind}",
            ],
            check=True,
        )
        subprocess.run(["cmake", "--build", consumer], check=True)
        subprocess.run(
            ["ctest", "--test-dir", consumer, "--no-tests=error", "--timeout", "30"], check=True
        )
