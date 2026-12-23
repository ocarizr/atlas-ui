"""Validate prepared dependency provenance and native build diagnostics."""

import subprocess
import sys

import pytest

from scripts.ci.configure import configure_command
from scripts.ci.dependency_cache import inventory
from scripts.ci.prepare_dependencies import native_progress, run_logged


def test_dependency_deadline_survives_output(tmp_path):
    """A heartbeat and fresh output must never extend the elapsed time budget."""
    command = [sys.executable, "-u", "-c", "print('started'); import time; time.sleep(15)"]
    log = tmp_path / "install.log"
    with pytest.raises(subprocess.TimeoutExpired, match="timed out"):
        run_logged(command, log, tmp_path, timeout=2)
    assert log.read_text(encoding="utf-8").startswith("started")
    log.unlink()


def test_dependency_log_drains_more_than_a_pipe(tmp_path):
    """Preserve diagnostic output and the tool's exit status under back pressure."""
    command = [
        sys.executable,
        "-c",
        "print(('a' * 256 + '\\n') * 1024, end=''); raise SystemExit(9)",
    ]
    log = tmp_path / "install.log"
    assert run_logged(command, log, tmp_path, timeout=10) == 9
    assert log.read_text(encoding="utf-8") == ("a" * 256 + "\n") * 1024


def test_failed_log_sink_stops_the_child_and_releases_its_pipe(tmp_path):
    """Preserve the first error when an output writer fails while a descendant holds stdout."""
    from scripts.ci.processes import stream

    lock = tmp_path / "child.lock"
    child = "import sys,time; f=open(sys.argv[1],'w'); print('ready',flush=True); time.sleep(30)"
    command = [
        sys.executable,
        "-c",
        "import subprocess,sys; subprocess.run([sys.executable,'-c',*sys.argv[1:]],check=True)",
        child,
        str(lock),
    ]

    def fail(line):
        """Fail only once the child has acquired the file and inherited the pipe."""
        assert line.strip() == "ready"
        raise OSError("sink full")

    with pytest.raises(OSError, match="sink full"):
        stream(command, fail, timeout=10)
    lock.unlink()


def test_configuration_requires_cached_binaries_in_ci():
    """Verify configuration requires cached binaries in ci."""
    command = configure_command(
        "windows-asan",
        environment={
            "ATLAS_REQUIRE_BINARY_CACHE": "1",
            "ATLAS_VCPKG_INSTALLED_DIR": "build/shared deps",
        },
    )
    assert command == [
        "cmake",
        "--preset",
        "windows-asan",
        "-DVCPKG_INSTALLED_DIR=build/shared deps",
        "-DVCPKG_INSTALL_OPTIONS=--only-binarycaching",
    ]


def test_local_configuration_keeps_normal_dependency_installation():
    """Verify local configuration keeps normal dependency installation."""
    assert configure_command("windows-msvc", environment={}) == [
        "cmake",
        "--preset",
        "windows-msvc",
    ]


def test_artifact_consumers_cannot_be_redirected_to_legacy_installation(tmp_path):
    """Verify artifact consumers cannot be redirected to legacy installation."""
    installed = tmp_path / "installed"
    command = configure_command(
        "windows-msvc",
        components=["jobs"],
        environment={
            "ATLAS_CI_ARTIFACTS": "1",
            "ATLAS_CI_INSTALLED_DIR": str(installed),
            "ATLAS_CI_TOOLCHAIN": str(tmp_path / "vcpkg.cmake"),
            "ATLAS_BUILD_CONFIGURATION": "Debug",
            "ATLAS_OWNED_ROOT": str(tmp_path / "owned"),
            "ATLAS_VCPKG_INSTALLED_DIR": "legacy",
            "ATLAS_REQUIRE_BINARY_CACHE": "1",
        },
    )
    assert [arg for arg in command if arg.startswith("-DVCPKG_INSTALLED_DIR=")] == [
        "-DVCPKG_INSTALLED_DIR=" + installed.resolve().as_posix()
    ]
    assert "-DVCPKG_MANIFEST_INSTALL=OFF" in command
    assert "--fresh" in command
    assert "-DCMAKE_CONFIGURATION_TYPES=Debug" in command


@pytest.mark.parametrize(
    ("preset", "configuration", "component", "shipping"),
    [
        pytest.param("windows-msvc", "Release", "game", True, id="game-delivery"),
        pytest.param("windows-msvc", "Release", "editor", True, id="editor-delivery"),
        pytest.param("windows-msvc", "Release", "tools", True, id="tool-delivery"),
        pytest.param("windows-msvc", "Release", "application", False, id="library-product"),
        pytest.param("windows-msvc", "Debug", "game", False, id="developer-game"),
        pytest.param("windows-coverage", "Debug", "editor", False, id="coverage-editor"),
    ],
)
def test_delivery_executables_use_shipping_build(preset, configuration, component, shipping):
    """Enable shipping policy on the exact application products consumed by packaging."""
    command = configure_command(
        preset,
        components=[component],
        environment={
            "ATLAS_CI_ARTIFACTS": "1",
            "ATLAS_CI_INSTALLED_DIR": "build/installed",
            "ATLAS_CI_TOOLCHAIN": "vcpkg.cmake",
            "ATLAS_BUILD_CONFIGURATION": configuration,
        },
    )
    assert ("-DATLAS_SHIPPING_BUILD=ON" in command) is shipping


def test_release_pr_hardens_executables_and_keeps_lua_validation():
    """A mixed Release PR build still needs the Lua developer test targets."""
    command = configure_command(
        "windows-msvc",
        components=["game", "editor", "tools", "scripting"],
        environment={
            "ATLAS_CI_ARTIFACTS": "1",
            "ATLAS_CI_INSTALLED_DIR": "build/installed",
            "ATLAS_CI_TOOLCHAIN": "vcpkg.cmake",
            "ATLAS_BUILD_CONFIGURATION": "Release",
        },
        pr=True,
    )
    assert "-DATLAS_PROTECT_EXECUTABLES=ON" in command
    assert "-DATLAS_SHIPPING_BUILD=ON" not in command


@pytest.mark.parametrize(
    "version",
    [
        pytest.param("", id="empty"),
        pytest.param("01.2.3", id="leading-zero"),
        pytest.param("v1.2.3", id="tag-prefix"),
        pytest.param("1.2", id="incomplete"),
        pytest.param("invalid", id="non-version"),
    ],
)
def test_package_configuration_rejects_invalid_versions(version):
    """Verify package configuration rejects invalid versions."""
    with pytest.raises(ValueError, match="Invalid package version"):
        configure_command("windows-msvc", version=version, environment={})


def test_cache_inventory_detects_new_archives_and_ignores_incomplete_files(tmp_path):
    """Verify cache inventory detects new archives and ignores incomplete files."""
    original = inventory(tmp_path)
    assert original["has-archives"] is False
    (tmp_path / "partial.tmp").write_bytes(b"incomplete")
    assert inventory(tmp_path) == original
    (tmp_path / "package.zip").write_bytes(b"compiled archive")
    updated = inventory(tmp_path)
    assert updated["has-archives"] is True
    assert updated["fingerprint"] != original["fingerprint"]
    assert inventory(tmp_path) == updated


@pytest.mark.parametrize(
    "code", [pytest.param(0, id="success"), pytest.param(7, id="build-failure")]
)
def test_dependency_runner_preserves_output_and_exit_status(tmp_path, capsys, code):
    """Verify dependency runner preserves output and exit status."""
    log = tmp_path / "install.log"
    command = [sys.executable, "-c", f"print('Building package'); raise SystemExit({code})"]
    assert run_logged(command, log, tmp_path) == code
    assert "Building package" in log.read_text(encoding="utf-8")
    assert "Building package" in capsys.readouterr().out


def test_heartbeat_reports_native_build_progress_without_dumping_commands(tmp_path):
    """Verify heartbeat reports native build progress without dumping commands."""
    log = tmp_path / "grpc/install-x64-windows-dbg-out.log"
    log.parent.mkdir()
    log.write_text("[125/1920] compiler with many arguments\n", encoding="utf-8")
    message = native_progress(tmp_path)
    assert "grpc" in message
    assert "125/1920" in message
    assert "many arguments" not in message
