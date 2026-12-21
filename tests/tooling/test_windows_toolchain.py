"""Exercise Windows tool selection and the configure-time vendor ABI guard."""

import os
import shutil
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


def test_github_path_export_allows_initialization_in_the_next_step(tmp_path):
    """The runner's prepend operation must leave room for another VsDevCmd invocation."""
    windows = Path(os.environ["SystemRoot"])
    original = [windows / "System32", windows, Path(shutil.which("pwsh")).parent]
    while len(";".join(map(str, original))) < 5000:
        original.append(tmp_path / f"host-tool-{len(original)}")
    inherited_path = ";".join(map(str, original))
    environment_file = tmp_path / "github_env"
    path_file = tmp_path / "github_path"
    environment = dict(
        os.environ,
        PATH=inherited_path,
        ATLAS_TEST_HOST_TOOL=str(original[-1]),
        GITHUB_ENV=str(environment_file),
        GITHUB_PATH=str(path_file),
    )
    setup = run_powershell(". ./scripts/initialize_toolchain.ps1 -ExportForGitHub", environment)
    assert setup.returncode == 0, setup.stdout + setup.stderr

    for line in environment_file.read_text("utf-8-sig").splitlines():
        name, value = line.split("=", 1)
        environment[name.upper()] = value
    exported = path_file.read_text("utf-8-sig").splitlines()
    environment["PATH"] = ";".join([*reversed(exported), inherited_path])
    next_step = run_powershell(
        ". ./scripts/initialize_toolchain.ps1; "
        "if ($env:ATLAS_TEST_HOST_TOOL -notin ($env:Path -split ';')) "
        "{ throw 'The initialized PATH lost an inherited tool directory' }",
        environment,
    )
    assert next_step.returncode == 0, next_step.stdout + next_step.stderr
    assert str(original[-1]) not in exported


@pytest.mark.parametrize("older_stl", [False, True], ids=["extra-search-paths", "older-stl"])
def test_initializer_validates_and_exports_the_vs2022_default(tmp_path, older_stl):
    """Accept additional SDK paths and keep the selected compiler and STL coherent."""
    environment_file = tmp_path / "github_env"
    path_file = tmp_path / "github_path"
    (tmp_path / "link.exe").touch()
    result = run_powershell(
        "$task_real_cmd = $env:ComSpec; "
        "function Invoke-TestDevCmd { try { $env:ComSpec = $task_real_cmd; "
        "& $task_real_cmd @args | ForEach-Object { "
        "if ($_ -match '^INCLUDE=(.*)$') { "
        "$task_prefix = if ($env:ATLAS_TEST_OLDER_STL -eq '1') { "
        "Join-Path $env:ATLAS_TEST_PATH 'MSVC/14.38.33130/include' "
        "} else { $env:ATLAS_TEST_PATH }; "
        '"INCLUDE=$task_prefix;$($Matches[1])" '
        "} elseif ($_ -match '^PATH=(.*)$') { "
        '"PATH=$env:ATLAS_TEST_PATH;$($Matches[1])" '
        "} else { $_ } } } finally { $env:ComSpec = 'Invoke-TestDevCmd' } }; "
        "$env:ComSpec = 'Invoke-TestDevCmd'; "
        ". ./scripts/initialize_toolchain.ps1 -ExportForGitHub; "
        "$selected = Split-Path $env:VCToolsInstallDir.TrimEnd('\\') -Leaf; "
        "$expected = (Get-Content -Raw (Join-Path $env:VCPKG_VISUAL_STUDIO_PATH "
        "'VC/Auxiliary/Build/Microsoft.VCToolsVersion.default.txt')).Trim(); "
        'if ($selected -ne $expected) { throw "Selected $selected, expected $expected" }; '
        "if ((Get-Command cl.exe).Source -ne "
        "(Join-Path $env:VCToolsInstallDir 'bin/Hostx64/x64/cl.exe')) { throw 'Unexpected cl.exe' }",
        dict(
            os.environ,
            ATLAS_TEST_PATH=str(tmp_path),
            ATLAS_TEST_OLDER_STL=str(int(older_stl)),
            GITHUB_ENV=str(environment_file),
            GITHUB_PATH=str(path_file),
        ),
    )
    if older_stl:
        assert result.returncode != 0
        assert "Unexpected MSVC include directory" in result.stderr
        assert not environment_file.exists()
        assert not path_file.exists()
        return
    assert result.returncode == 0, result.stdout + result.stderr
    exported = dict(
        line.split("=", 1) for line in environment_file.read_text("utf-8-sig").splitlines()
    )
    assert exported["ATLAS_MSVC_VERSION"] == Path(exported["VCToolsInstallDir"]).name
    vs_root = Path(exported["VCPKG_VISUAL_STUDIO_PATH"])
    # Actions prepends each line, so the last entry has the highest priority.
    paths = path_file.read_text("utf-8-sig").splitlines()
    assert Path(paths[-1]) == Path(exported["VCToolsInstallDir"]) / "bin/Hostx64/x64"
    assert Path(paths[-2]) == vs_root / "VC/tools/Llvm/x64/bin"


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
