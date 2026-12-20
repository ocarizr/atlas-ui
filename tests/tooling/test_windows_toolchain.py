"""Exercise Windows tool selection and the configure-time vendor ABI guard."""

import os
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]

pytestmark = pytest.mark.skipif(os.name != "nt", reason="Requires the Windows x64 toolchain")


def run_powershell(command, environment):
    """Run the real initializer and optionally configure an isolated CMake tree."""
    return subprocess.run(
        ["pwsh", "-NoProfile", "-Command", command],
        cwd=ROOT,
        env=environment,
        capture_output=True,
        text=True,
        timeout=90,
    )


def test_initializer_selects_and_exports_the_vs2022_default(tmp_path):
    """Older side-by-side tools must not override the installed v143 default."""
    environment_file = tmp_path / "github_env"
    path_file = tmp_path / "github_path"
    result = run_powershell(
        ". ./scripts/initialize_toolchain.ps1 -ExportForGitHub; "
        "$selected = Split-Path $env:VCToolsInstallDir.TrimEnd('\\') -Leaf; "
        "$expected = (Get-Content -Raw (Join-Path $env:VCPKG_VISUAL_STUDIO_PATH "
        "'VC/Auxiliary/Build/Microsoft.VCToolsVersion.default.txt')).Trim(); "
        'if ($selected -ne $expected) { throw "Selected $selected, expected $expected" }; '
        "if ((Get-Command cl.exe).Source -ne "
        "(Join-Path $env:VCToolsInstallDir 'bin/Hostx64/x64/cl.exe')) { throw 'Unexpected cl.exe' }",
        dict(os.environ, GITHUB_ENV=str(environment_file), GITHUB_PATH=str(path_file)),
    )
    assert result.returncode == 0, result.stdout + result.stderr
    exported = dict(
        line.split("=", 1) for line in environment_file.read_text("utf-8-sig").splitlines()
    )
    assert exported["ATLAS_MSVC_VERSION"] == Path(exported["VCToolsInstallDir"]).name
    vs_root = Path(exported["VCPKG_VISUAL_STUDIO_PATH"])
    # Actions prepends each line, so the last entry has the highest priority.
    assert (
        Path(path_file.read_text("utf-8-sig").splitlines()[-1]) == vs_root / "VC/tools/Llvm/x64/bin"
    )


@pytest.mark.parametrize("metadata", [None, "14.00.00000/10.0.00000.0"], ids=["missing", "stale"])
def test_offline_prefix_rejected_before_compiler_detection(tmp_path, metadata):
    """A stale or unversioned vendor prefix must fail at the configure boundary."""
    installed = tmp_path / "installed"
    installed.mkdir()
    if metadata is not None:
        (installed / "atlas-toolchain.txt").write_text(metadata, encoding="utf-8")
    toolchain = tmp_path / "must_not_load.cmake"
    toolchain.write_text('message(FATAL_ERROR "Compiler discovery reached")\n', encoding="utf-8")
    result = run_powershell(
        ". ./scripts/initialize_toolchain.ps1; "
        "cmake --preset windows-portable -B $env:ATLAS_TEST_BINARY_DIR "
        "-DATLAS_USE_PREPARED_DEPENDENCIES=ON -DVCPKG_MANIFEST_INSTALL=OFF "
        '"-DCMAKE_TOOLCHAIN_FILE=$env:ATLAS_TEST_TOOLCHAIN" '
        '"-DVCPKG_INSTALLED_DIR=$env:ATLAS_TEST_INSTALLED"; exit $LASTEXITCODE',
        dict(
            os.environ,
            ATLAS_TEST_BINARY_DIR=str(tmp_path / "build"),
            ATLAS_TEST_TOOLCHAIN=str(toolchain),
            ATLAS_TEST_INSTALLED=str(installed),
        ),
    )
    assert result.returncode != 0
    assert "Incompatible vcpkg toolchain metadata" in result.stderr
    assert "Compiler discovery reached" not in result.stderr
