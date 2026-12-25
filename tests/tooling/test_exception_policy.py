"""Exercise private exception options and the configured source inventory."""

import json
import subprocess
import sys
from pathlib import Path

import pytest

from scripts.ci.cpp_inventory import inventory

MODULES = Path("cmake").resolve().as_posix()
COMPILERS = ["cl", "clang-cl"] if sys.platform == "win32" else ["c++"]


@pytest.mark.parametrize("compiler", COMPILERS)
def test_public_services_do_not_import_unwinding(tmp_path, compiler):
    """A client of service-bearing APIs can measure failure without the legacy scope."""
    source = tmp_path / "services.cpp"
    source.write_text(
        """
#include <atlas/accessibility/channel.hpp>
#include <atlas/assets/catalog.hpp>
#include <atlas/input/input_system.hpp>
#include <atlas/localization/catalog.hpp>
#include <atlas/mvvm/schema.hpp>
#include <atlas/render_host/render_loop.hpp>
#include <atlas/renderer/renderer.hpp>
#include <atlas/ui/palette.hpp>

// An owned public API must not reintroduce the unwinding scope.
namespace atlas::diagnostics { class operation_scope; }
template <class T> concept complete = requires { sizeof(T); };
static_assert(!complete<atlas::diagnostics::operation_scope>);
void record(const atlas::diagnostics::services& services) noexcept {
    atlas::diagnostics::operation_measurement scope{services, {"attempt", "test"}};
    scope.fail();
}
""",
        encoding="utf-8",
    )
    options = (
        ["/nologo", "/std:c++20", "/Zs", "/WX", "/EHs-c-", "/GR-", "/D_HAS_EXCEPTIONS=0"]
        if sys.platform == "win32"
        else ["-std=c++20", "-fsyntax-only", "-Werror", "-fno-exceptions", "-fno-rtti"]
    )
    includes = [f"-I{path}" for path in sorted(Path("libs").glob("*/include"))]
    subprocess.run([compiler, *options, *includes, source], check=True, timeout=60)


@pytest.mark.parametrize(
    "path",
    [
        "libs/jobs_diagnostics/include/atlas/jobs_diagnostics/observer.hpp",
        "tests/platform/windows/windows_api_tests.cpp",
        "libs/localization/validation/fields.cpp",
        "libs/result/include/atlas/result/result.hpp",
    ],
    ids=["observer", "windows", "catalog", "result"],
)
def test_changes_schedule_compiler_controls(path):
    """Run compiler controls on targeted PRs even without a shared CMake change."""
    from scripts.ci.config import read_yaml
    from scripts.ci.impact import needs_tooling, select_components

    config = read_yaml(".ci/components.yaml")
    selected = select_components(config, [path])
    assert needs_tooling(config, selected, [path])


@pytest.mark.parametrize("compiler", COMPILERS)
def test_observation_declarations_do_not_require_scheduler_templates(tmp_path, compiler):
    """Borrow a snapshot and carry an observer without importing the submitting scheduler."""
    source = tmp_path / "client.cpp"
    source.write_text(
        """
#include <atlas/jobs_diagnostics/causal_trace.hpp>
#include <atlas/jobs_diagnostics/observer.hpp>

auto capture(const atlas::jobs::job_trace_report& report) noexcept {
    return atlas::jobs_diagnostics::causal_capture{report, 12};
}
bool attached(const std::shared_ptr<atlas::jobs::job_observer>& observer) noexcept {
    return static_cast<bool>(observer);
}
""",
        encoding="utf-8",
    )
    options = (
        ["/nologo", "/std:c++20", "/Zs", "/WX", "/EHs-c-", "/GR-"]
        if sys.platform == "win32"
        else ["-std=c++20", "-fsyntax-only", "-Werror", "-fno-exceptions", "-fno-rtti"]
    )
    includes = [
        f"-Ilibs/{library}/include"
        for library in ("jobs_diagnostics", "diagnostics", "jobs", "result")
    ]
    subprocess.run([compiler, *options, *includes, source], check=True, timeout=60)


def configure(root, compiler, change=""):
    """Use a separately unwinding consumer of an Atlas target and a test harness."""
    (root / "local.hpp").write_text("#pragma once\n", encoding="utf-8")
    (root / "owned.cpp").write_text(
        """
#include "local.hpp"
#include <chrono>
#include <variant>
struct resource {
    virtual ~resource() = default;
    virtual bool ready() const noexcept { return true; }
};
bool dispatch(const resource& r) noexcept { return r.ready(); }
template<class T> bool check() noexcept {
    std::variant<T, bool> value{true};
    return std::get_if<bool>(&value) != nullptr;
}
bool probe() noexcept {
    resource owner;
    return dispatch(owner) && check<resource>();
}
""",
        encoding="utf-8",
    )
    (root / "external.cpp").write_text(
        "int external() { try { throw 5; } catch (int x) { return x; } }\n", encoding="utf-8"
    )
    (root / "CMakeLists.txt").write_text(
        f"""
cmake_minimum_required(VERSION 3.25)
project(probe LANGUAGES CXX)
add_library(atlas::instrumentation INTERFACE IMPORTED)
include("{MODULES}/atlas_target_options.cmake")
atlas_mixed_exception_directory()
add_library(owned STATIC owned.cpp)
atlas_configure_target(owned)
add_library(harness STATIC owned.cpp)
atlas_configure_test(harness)
{change}
include("{MODULES}/atlas_cpp_inventory.cmake")
add_library(external STATIC external.cpp)
target_link_libraries(external PRIVATE owned)
""",
        encoding="utf-8",
    )
    return subprocess.run(
        [
            "cmake",
            "-S",
            root,
            "-B",
            root / "build",
            "-G",
            "Ninja",
            f"-DCMAKE_CXX_COMPILER={compiler}",
            "-DCMAKE_BUILD_TYPE=Debug",
            "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
        ],
        text=True,
        capture_output=True,
        timeout=90,
    )


@pytest.mark.parametrize("compiler", COMPILERS)
def test_private_exception_policy(tmp_path, compiler):
    """Both owned targets compile with disabled EH and leave consumer defaults intact."""
    setup = configure(tmp_path, compiler)
    assert setup.returncode == 0, setup.stdout + setup.stderr
    build = tmp_path / "build"
    subprocess.run(["cmake", "--build", build], check=True, timeout=90)
    report = inventory(tmp_path, build, "Debug", {"owned.cpp", "local.hpp"})
    assert {info["exceptions"] for info in report["targets"].values()} == {"disabled"}
    entries = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
    assert len(entries) == 3
    for entry in entries:
        flags = entry["command"].split()
        if sys.platform == "win32":
            assert ("/EHsc" in flags) == entry["file"].endswith("external.cpp")
        assert bool({"/EHs-c-", "-fno-exceptions"}.intersection(flags)) == entry["file"].endswith(
            "owned.cpp"
        )
        owned = entry["file"].endswith("owned.cpp")
        assert any("_HAS_EXCEPTIONS=0" in flag for flag in flags) == (owned and compiler == "cl")
        if not owned:
            assert not any("_HAS_EXCEPTIONS" in flag for flag in flags)


@pytest.mark.parametrize(
    "compiler,code",
    [
        (compiler, code)
        for compiler in COMPILERS
        for code in ("throw 7;", "try { extern void g(); g(); } catch (...) {}")
        if compiler != "cl" or code.startswith("try")
    ],
)
def test_compiler_rejects_unwinding(tmp_path, compiler, code):
    """Check the intended diagnostic independently of link failures and inventory checks."""
    setup = configure(tmp_path, compiler)
    assert setup.returncode == 0, setup.stdout + setup.stderr
    (tmp_path / "owned.cpp").write_text(f"void f() {{ {code} }}\n", encoding="utf-8")
    result = subprocess.run(
        ["cmake", "--build", tmp_path / "build", "--target", "owned"],
        capture_output=True,
        text=True,
        timeout=90,
    )
    log = result.stdout + result.stderr
    assert result.returncode != 0, log
    if compiler == "cl":
        assert "C4530" in log
    else:
        assert "exceptions disabled" in log or "exception handling disabled" in log


@pytest.mark.parametrize(
    "change,diagnostic",
    [
        ("target_compile_options(owned INTERFACE -fno-exceptions)", "exports an exception policy"),
        (
            "target_compile_definitions(owned PUBLIC _HAS_EXCEPTIONS=0)",
            "exports an exception policy",
        ),
        (
            "add_library(legacy STATIC external.cpp)\natlas_configure_target(legacy)\n"
            "set_property(TARGET legacy PROPERTY ATLAS_NO_EXCEPTIONS OFF)",
            "legacy requires",
        ),
        (
            """if(MSVC)
set_source_files_properties(owned.cpp PROPERTIES COMPILE_OPTIONS /EHsc)
else()
set_source_files_properties(owned.cpp PROPERTIES COMPILE_OPTIONS -fexceptions)
endif()""",
            "Atlas requires exceptions disabled",
        ),
    ],
    ids=["leaked-option", "leaked-stl-mode", "unconverted-target", "source-override"],
)
def test_exception_regressions(tmp_path, change, diagnostic):
    """Reject leaks and late overrides even if the source contains no exception syntax."""
    result = configure(tmp_path, COMPILERS[0], change)
    if result.returncode == 0:
        result = subprocess.run(
            ["cmake", "--build", tmp_path / "build"], text=True, capture_output=True, timeout=90
        )
    assert result.returncode != 0
    assert diagnostic in result.stdout + result.stderr


@pytest.mark.parametrize(
    "code,token",
    [
        ("void fail() { throw 7; }", "throw"),
        ("void fail() { try {} catch (...) {} }", "try"),
        ("std::exception_ptr stored;", "exception_ptr"),
        ("EXPECT_THROW(run(), failure);", "EXPECT_THROW"),
    ],
)
def test_inventory_rejects_existing_syntax_in_shared_header(tmp_path, code, token):
    """MSVC can compile a bare throw with unwinding disabled, so check owned headers as well."""
    setup = configure(tmp_path, COMPILERS[0])
    assert setup.returncode == 0, setup.stdout + setup.stderr
    (tmp_path / "local.hpp").write_text(code, encoding="utf-8")
    with pytest.raises(ValueError, match=rf"owned.*local.hpp:1: {token}"):
        inventory(tmp_path, tmp_path / "build", "Debug", {"owned.cpp", "local.hpp"})
