"""Plan independent library profiles and transitive link inputs."""

import re
from pathlib import Path

import pytest

from scripts.ci.config import read_yaml
from scripts.ci.impact import select_components
from scripts.ci.parallel_plan import plan_components


@pytest.fixture
def configuration():
    """Load the checked-in component policy used by the parallel planner."""
    return read_yaml(".ci/components.yaml")


def test_accessibility_imports_result_for_checked_publications(configuration):
    """Build channel consumers against both public prerequisites."""
    plan = plan_components(configuration, {"accessibility"})
    assert plan["prerequisites"]["accessibility"] == ["diagnostics", "result"]


def test_accessibility_host_benchmark_tracks_allocation_runtime(configuration):
    """The host benchmark uses the allocation runtime owned by the jobs component."""
    plan = plan_components(configuration, {"accessibility-host"})
    assert "jobs" in plan["prerequisites"]["accessibility-host"]
    affected = select_components(
        configuration, ["benchmarks/allocation_runtime/allocation_runtime.cpp"]
    )
    assert "accessibility-host" in affected


def test_asset_crypto_restores_the_result_kit(configuration):
    """The public cipher API needs the installed result headers in isolated builds."""
    plan = plan_components(configuration, {"asset-crypto"})
    assert plan["prerequisites"]["asset-crypto"] == ["result"]
    assert plan["components"] == ["asset-crypto", "result"]


def test_jobs_producer_needs_testing_but_not_grpc(configuration):
    """Verify jobs producer needs testing but not grpc."""
    plan = plan_components(configuration, {"jobs"})
    assert plan["vendors"]["jobs"] == ["testing"]
    assert plan["prerequisites"]["jobs"] == ["result"]


def test_application_restores_bootstrap_storage_without_a_reverse_dependency(configuration):
    """Bootstrap storage is available before the application constructs a catalog."""
    plan = plan_components(configuration, {"application"})
    assert "streaming" in plan["prerequisites"]["application"]
    assert "application" not in plan["prerequisites"]["streaming"]


def test_renderer_jobs_profile_includes_streaming_and_causal_capture(configuration):
    """The adapter validates streaming and causal capture without adding renderer dependencies."""
    renderer = plan_components(configuration, {"renderer"})
    assert not {"jobs", "jobs-diagnostics", "streaming", "asset-catalog", "ipc"} & set(
        renderer["components"]
    )
    adapter = plan_components(configuration, {"renderer-jobs"})
    assert set(adapter["components"]) == {
        "renderer-jobs",
        "result",
        "renderer",
        "jobs",
        "jobs-diagnostics",
        "input",
        "window",
        "diagnostics",
        "streaming",
        "asset-catalog",
        "asset-crypto",
    }
    assert "ipc" not in adapter["components"]


def test_renderer_jobs_library_keeps_streaming_in_the_benchmark():
    """The optional library links only renderer/jobs even when its probes load assets."""
    root = Path(__file__).resolve().parents[2]
    library = (root / "libs/renderer_jobs/CMakeLists.txt").read_text(encoding="utf-8")
    links = re.findall(r"target_link_libraries\(atlas_renderer_jobs\s+([^)]*)\)", library)
    assert len(links) == 1
    assert links[0].split() == ["PUBLIC", "atlas::renderer", "atlas::jobs"]


def test_editor_requires_link_inputs_without_selecting_game(configuration):
    """Verify editor requires link inputs without selecting game."""
    plan = plan_components(configuration, {"editor"})
    assert set(plan["components"]) == {
        "accessibility",
        "accessibility-host",
        "editor",
        "editor-flow",
        "ui",
        "ui-content",
        "ui-images",
        "ui-mvvm",
        "ui-scripting",
        "ui-text",
        "ui-renderer",
        "application",
        "asset-bundles",
        "asset-catalog",
        "asset-crypto",
        "ipc",
        "jobs",
        "diagnostics",
        "jobs-diagnostics",
        "localization",
        "memory",
        "mvvm",
        "mvvm-content",
        "render-host",
        "renderer",
        "renderer-content",
        "renderer-jobs",
        "result",
        "scripting",
        "streaming",
        "input",
        "window",
    }
    assert "game" not in plan["components"]
    assert plan["prerequisites"]["editor"] == [
        "accessibility",
        "accessibility-host",
        "application",
        "asset-bundles",
        "asset-catalog",
        "asset-crypto",
        "diagnostics",
        "editor-flow",
        "input",
        "ipc",
        "jobs",
        "jobs-diagnostics",
        "localization",
        "memory",
        "mvvm",
        "mvvm-content",
        "render-host",
        "renderer",
        "renderer-content",
        "renderer-jobs",
        "result",
        "scripting",
        "streaming",
        "ui",
        "ui-content",
        "ui-images",
        "ui-mvvm",
        "ui-renderer",
        "ui-scripting",
        "ui-text",
        "window",
    ]


def test_result_selects_jobs_graphics_and_other_consumers(configuration):
    """Keep the transport standalone and propagate header changes through both consumer levels."""
    plan = plan_components(configuration, {"result"})
    assert plan["components"] == ["result"]
    assert plan["vendors"]["result"] == ["testing"]
    affected = select_components(configuration, ["libs/result/include/atlas/result/result.hpp"])
    job_consumers = select_components(
        configuration, ["libs/jobs/include/atlas/jobs/job_result.hpp"]
    )
    assert {
        "jobs",
        "jobs-benchmark",
        "jobs-diagnostics",
        "streaming",
        "renderer-jobs",
    } <= job_consumers
    assert affected == job_consumers | {
        "result",
        "accessibility",
        "accessibility-host",
        "window",
        "asset-catalog",
        "asset-crypto",
        "localization",
        "memory",
        "memory-integration",
        "mvvm",
        "mvvm-content",
        "scripting",
        "renderer",
        "render-host",
        "renderer-readiness",
        "application",
        "game",
        "tools",
        "ui-text",
        "editor",
    }
    for component in ("renderer", "render-host", "renderer-content", "scripting", "mvvm-content"):
        assert "result" in plan_components(configuration, {component})["prerequisites"][component]
    assert plan_components(configuration, {"localization"})["prerequisites"]["localization"] == [
        "diagnostics",
        "result",
    ]


def test_diagnostics_producer_needs_content_but_not_grpc(configuration):
    """Verify diagnostics producer needs content but not grpc."""
    plan = plan_components(configuration, {"diagnostics"})
    assert plan["vendors"]["diagnostics"] == ["content", "testing"]
    assert plan["prerequisites"]["diagnostics"] == []


def test_jobs_adapter_imports_independent_packages(configuration):
    """Verify jobs adapter imports independent packages."""
    plan = plan_components(configuration, {"jobs-diagnostics"})
    assert set(plan["components"]) == {"jobs", "diagnostics", "jobs-diagnostics", "result"}
    assert plan["prerequisites"]["jobs-diagnostics"] == ["diagnostics", "jobs", "result"]


def test_each_matrix_row_validates_one_component(configuration):
    """Verify each matrix row validates one component."""
    plan = plan_components(configuration, {"jobs", "streaming"})
    for name, matrix in plan["matrices"].items():
        assert all(row["components"] == [name] for row in matrix["include"])


def test_only_unchanged_prerequisites_are_eligible_for_reuse(configuration):
    """Changed libraries and consumer regressions always validate; link inputs may recover."""
    plan = plan_components(configuration, {"streaming"})
    for name, matrix in plan["matrices"].items():
        assert all(row["validate"] == (name == "streaming") for row in matrix["include"])


def test_native_component_omits_portable_profile(configuration):
    """Verify native component omits portable profile."""
    plan = plan_components(configuration, {"windows"})
    assert all(
        row["configure"] != "windows-portable" for row in plan["matrices"]["windows"]["include"]
    )


def test_documentation_only_needs_no_compilation(configuration):
    """Verify documentation only needs no compilation."""
    plan = plan_components(configuration, set())
    assert plan["components"] == []
    assert plan["groups"] == []


def test_unknown_component_fails_before_planning(configuration):
    """Verify unknown component fails before planning."""
    with pytest.raises(ValueError, match="Unknown component"):
        plan_components(configuration, {"missing"})


def test_editor_tidy_keeps_full_build_budget_after_cold_restore(configuration):
    """A slow IPC download must not consume the editor's native validation allowance."""
    job = read_yaml(".github/workflows/reusable_build.yml")["jobs"]["component"]
    build = next(
        step for step in job["steps"] if step.get("name") == "Build component and run its tests"
    )
    restore = next(
        step for step in job["steps"] if step.get("uses", "").endswith("/restore_inputs")
    )
    plan = plan_components(configuration, {"editor"})
    row = next(
        row for row in plan["matrices"]["editor"]["include"] if row["configure"] == "windows-tidy"
    )
    assert job["timeout-minutes"] == "${{ matrix.timeout_minutes }}"
    assert restore["timeout-minutes"] >= 25  # The failed hosted run spent 19 minutes here.
    assert build["timeout-minutes"] == 45
    assert row["timeout_minutes"] >= restore["timeout-minutes"] + build["timeout-minutes"] + 5


def test_cold_restore_budget_does_not_expand_other_component_profiles(configuration):
    """The observed editor/tidy exception must not relax every validation job's limit."""
    plan = plan_components(configuration, set(configuration["components"]))
    for name, matrix in plan["matrices"].items():
        for row in matrix["include"]:
            if (name, row["configure"]) != ("editor", "windows-tidy"):
                assert row["timeout_minutes"] == 45
