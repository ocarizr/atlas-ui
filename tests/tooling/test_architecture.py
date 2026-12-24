"""Validate portability boundaries and owned-source naming."""

from pathlib import Path

import pytest

from scripts.ci.architecture import validate_architecture


@pytest.mark.parametrize(
    "path,source,reason",
    [
        ("benchmarks/jobs/probe.cpp", "#include <windows.h>", "Platform header"),
        ("libs/jobs/src/job.cpp", '#include "../../../apps/editor/view.hpp"', "Application"),
        ("libs/jobs/include/atlas/job.hpp", "struct view { HWND owner; };", "Native type"),
        (
            "libs/jobs/include/atlas/job.hpp",
            '#include "platform/windows/job.hpp"',
            "Platform header",
        ),
    ],
    ids=["benchmark", "reverse-dependency", "native-alias", "indirect-sdk"],
)
def test_component_boundaries(tmp_path, path, source, reason):
    """Application or platform dependencies cannot be smuggled through public contracts."""
    target = tmp_path / path
    target.parent.mkdir(parents=True)
    target.write_text(source, encoding="utf-8")
    with pytest.raises(ValueError, match=reason):
        validate_architecture(tmp_path)


@pytest.mark.parametrize(
    "statement",
    [
        pytest.param("std::ifstream input{path};", id="cpp-stream"),
        pytest.param("std::fstream input;", id="bidirectional-stream"),
        pytest.param("auto file = std::fopen(path, mode);", id="c-file"),
        pytest.param("auto doc = YAML::LoadFile(path);", id="parser"),
        pytest.param("CreateFileW(path, GENERIC_READ, 0, nullptr, 0, 0, nullptr);", id="native"),
    ],
)
def test_consumers_cannot_open_content(tmp_path, statement):
    """Keep direct storage operations behind the streamer's portable and native adapters."""
    source = tmp_path / "libs/ui/src/reader.cpp"
    source.parent.mkdir(parents=True)
    source.write_text(statement, encoding="utf-8")
    with pytest.raises(ValueError, match="Direct storage read outside streaming"):
        validate_architecture(tmp_path)


def test_storage_guard_distinguishes_comments_and_owned_backends(tmp_path):
    """An example in prose is not a consumer read."""
    for relative, text in (
        ("apps/game/main.cpp", '// std::ifstream input;\nconst char* text = "fopen(";'),
        ("libs/streaming/src/file.cpp", "std::ifstream input;"),
        ("libs/platform/windows/streaming/file.cpp", "CreateFileW(path, GENERIC_READ);"),
    ):
        source = tmp_path / relative
        source.parent.mkdir(parents=True, exist_ok=True)
        source.write_text(text, encoding="utf-8")
    validate_architecture(tmp_path)


@pytest.mark.parametrize(
    "header",
    [
        "Windows.h",
        "dxgi1_6.h",
        "d3d12sdklayers.h",
        "dxcapi.h",
        "d3d12shader.h",
        "D3D12MemAlloc.h",
        "directx/d3d12.h",
    ],
)
@pytest.mark.parametrize(
    "relative",
    [
        pytest.param("libs/jobs/include/atlas/jobs/job_system.hpp", id="portable-public-header"),
        pytest.param("tests/streaming/temporary_assets.hpp", id="portable-test-fixture"),
    ],
)
def test_platform_headers_cannot_leak_into_portable_layers(tmp_path, relative, header):
    """Verify platform headers cannot leak into portable layers."""
    source = tmp_path / relative
    source.parent.mkdir(parents=True)
    source.write_text(f"#include <{header}>\n", encoding="utf-8")
    with pytest.raises(ValueError, match="Platform header outside Windows boundary"):
        validate_architecture(tmp_path)


def test_windows_boundary_accepts_native_sdk_headers(tmp_path):
    """Verify windows boundary accepts native sdk headers."""
    source = tmp_path / "libs/platform/windows/graphics.cpp"
    source.parent.mkdir(parents=True)
    source.write_text("#include <d3d12.h>\n", encoding="utf-8")
    validate_architecture(tmp_path)


@pytest.mark.parametrize(
    "relative",
    [
        pytest.param("libs/Jobs/job_system.hpp", id="mixed-case-directory"),
        pytest.param("libs/jobs/MixedName.hpp", id="mixed-case-file"),
        pytest.param("libs/jobs/job-system.hpp", id="mixed-file-separator"),
        pytest.param("libs/ISSUE_TEMPLATE/work_item.md", id="github-exception-outside-github"),
        pytest.param(".github/ISSUE_TEMPLATE/WorkItem.md", id="mixed-case-issue-template"),
    ],
)
def test_owned_paths_use_snake_case(tmp_path, relative):
    """Verify owned paths use snake case."""
    source = tmp_path / relative
    source.parent.mkdir(parents=True)
    source.write_text("// Portable library\n", encoding="utf-8")
    with pytest.raises(ValueError, match="Owned path must use snake_case"):
        validate_architecture(tmp_path)


def test_repository_follows_the_architecture_contract():
    """Verify repository follows the architecture contract."""
    validate_architecture(Path(__file__).resolve().parents[2])


def test_github_issue_template_directory_is_a_tool_owned_exception(tmp_path):
    """Accept GitHub's required directory while retaining snake_case template names."""
    template = tmp_path / ".github/ISSUE_TEMPLATE/work_item.md"
    template.parent.mkdir(parents=True)
    template.write_text("## Purpose\n", encoding="utf-8")
    validate_architecture(tmp_path)
