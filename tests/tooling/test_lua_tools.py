"""Reproducible Lua tooling rejects corrupt archives and incompatible debugger inputs."""

import hashlib
import io
import zipfile
from urllib.error import HTTPError

import pytest

from scripts.dev.setup_lua import adapt_debug_adapter, adapt_luapanda, install, unpack_verified


def archive(entries):
    """Create an isolated deterministic archive without downloading external tools."""
    output = io.BytesIO()
    with zipfile.ZipFile(output, "w") as stream:
        for name, content in entries.items():
            stream.writestr(name, content)
    return output.getvalue()


@pytest.fixture
def download(monkeypatch):
    """Exercise setup with scripted responses and no network access or real backoff."""
    payload = archive({"bin/tool.exe": "verified"})
    pin = {
        "url": "https://example.invalid/tool.zip",
        "sha256": hashlib.sha256(payload).hexdigest(),
        "version": "fixture",
    }
    outcomes, delays = [], []

    def open_request(request, timeout):
        """Check every attempt targets the pinned artifact with the original timeout."""
        assert request.full_url == pin["url"]
        assert request.get_header("User-agent") == "Atlas-Lua-Setup"
        assert timeout == 60
        outcome = outcomes.pop(0)
        if isinstance(outcome, HTTPError):
            raise outcome
        return io.BytesIO(outcome)

    monkeypatch.setattr("scripts.dev.setup_lua.urllib.request.urlopen", open_request)
    monkeypatch.setattr("scripts.dev.setup_lua.sleep", delays.append)
    return pin, payload, outcomes, delays


def test_unavailable_download_recovers_and_reuses_verified_cache(tmp_path, download):
    """A temporary upstream outage can recover without bypassing verified installation."""
    pin, payload, outcomes, delays = download
    busy = HTTPError(pin["url"], 503, "Backend.max_conn reached", {}, None)
    outcomes.extend([busy, payload])
    install(tmp_path, "tool", pin)
    install(tmp_path, "tool", pin)
    assert busy.closed
    assert delays == [1]
    base = tmp_path / ".tools/lua_dev"
    assert (base / "tool.download").read_bytes() == payload
    assert (base / "tool/bin/tool.exe").read_text() == "verified"


@pytest.mark.parametrize(
    "status, backoff", [(503, [1, 2, 4]), (404, [])], ids=["exhausted", "permanent"]
)
def test_http_failure_preserves_installation(tmp_path, download, status, backoff):
    """Surface the final HTTP error without publishing a download or replacing a tool."""
    pin, _, outcomes, delays = download
    base = tmp_path / ".tools/lua_dev"
    existing = base / "tool/bin/tool.exe"
    existing.parent.mkdir(parents=True)
    existing.write_bytes(b"previous")
    outcomes.extend(
        HTTPError(pin["url"], status, "unavailable", {}, None) for _ in range(len(backoff) + 1)
    )
    final = outcomes[-1]
    with pytest.raises(HTTPError, match=str(status)) as caught:
        install(tmp_path, "tool", pin)
    assert caught.value is final
    assert delays == backoff
    assert existing.read_bytes() == b"previous"
    assert not (base / "tool.download").exists()


def test_retry_rejects_mismatched_download_without_caching(tmp_path, download):
    """Recovery still authenticates the downloaded bytes before staging or caching."""
    pin, _, outcomes, delays = download
    outcomes.extend([HTTPError(pin["url"], 503, "busy", {}, None), b"changed"])
    with pytest.raises(ValueError, match="Lua tool SHA-256 mismatch"):
        install(tmp_path, "tool", pin)
    assert delays == [1]
    assert not any((tmp_path / ".tools/lua_dev").iterdir())


@pytest.mark.parametrize(
    "name", ["../escape", "/escape", "C:/escape"], ids=["parent", "absolute", "drive"]
)
def test_rejects_archive_escape(tmp_path, name):
    """No archive member may escape the selected installation directory."""
    data = archive({name: "bad"})
    with pytest.raises(ValueError, match="archive path"):
        unpack_verified(data, hashlib.sha256(data).hexdigest(), tmp_path / "install")
    assert not (tmp_path / "escape").exists()


def test_rejects_checksum_before_extracting(tmp_path):
    """A compromised download never creates installation files."""
    with pytest.raises(ValueError, match="SHA-256"):
        unpack_verified(archive({"tool.exe": "bad"}), "0" * 64, tmp_path)
    assert not (tmp_path / "tool.exe").exists()


def test_extracts_verified_archive(tmp_path):
    """Verified nested files remain inside the installation root."""
    data = archive({"bin/tool.exe": "verified"})
    unpack_verified(data, hashlib.sha256(data).hexdigest(), tmp_path)
    assert (tmp_path / "bin/tool.exe").read_text() == "verified"


def test_agent_patch_requires_exact_upstream_pattern():
    """A new upstream revision requires an explicit compatibility review."""
    with pytest.raises(ValueError, match="LuaPanda compatibility"):
        adapt_luapanda("return {}")


def test_agent_patch_preserves_loop_key():
    """Lua 5.5 generic-for control variables are immutable."""
    source = 'k = basicSerialize(k)\nname, k)\n"[%s]", k)'
    patched = adapt_luapanda(source)
    assert "local serializedKey = basicSerialize(k)" in patched
    assert "name, serializedKey)" in patched
    assert '"[%s]", serializedKey)' in patched


def test_adapter_binds_loopback_only():
    """The developer editor must not expose the debugger server on every interface."""
    name = "extension/out/debug/luaDebug.js"
    data = archive({name: ".listen(this.TCPPort, 0, function () {});", "LICENSE": "retained"})
    with zipfile.ZipFile(io.BytesIO(adapt_debug_adapter(data))) as patched:
        assert b'.listen(this.TCPPort, "127.0.0.1", function ()' in patched.read(name)
        assert patched.read("LICENSE") == b"retained"


def test_adapter_patch_rejects_changed_upstream():
    """Do not silently lose the loopback-only policy after upgrading a dependency."""
    with pytest.raises(ValueError, match="loopback adapter patch"):
        adapt_debug_adapter(archive({"extension/out/debug/luaDebug.js": "changed"}))


def test_verified_existing_installation_is_not_replaced(tmp_path, monkeypatch):
    """Repeated setup works while VS Code holds a verified tool's executable open."""
    data = b'k = basicSerialize(k)\nname, k)\n"[%s]", k)'
    cache = tmp_path / ".tools/lua_dev"
    cache.mkdir(parents=True)
    (cache / "luapanda.download").write_bytes(data)
    specification = {"version": "fixture", "sha256": hashlib.sha256(data).hexdigest()}
    install(tmp_path, "luapanda", specification)

    def replace(*args, **kwargs):
        """Reject replacement rather than interfering with temporary-directory cleanup."""
        pytest.fail("matching installation must remain in place")

    monkeypatch.setattr("scripts.dev.setup_lua.shutil.move", replace)
    install(tmp_path, "luapanda", specification)
    assert (cache / "luapanda/atlas_version.txt").read_text() == "fixture"


def test_luaunit_install_keeps_source_and_license(tmp_path):
    """Install the pinned LuaUnit files without adding upstream tests to the workspace."""
    revision = "pinned"
    prefix = f"luaunit-{revision}"
    data = archive(
        {
            f"{prefix}/luaunit.lua": "return {}",
            f"{prefix}/LICENSE.txt": "license text",
            f"{prefix}/test/upstream.lua": "error('not an Atlas test')",
        }
    )
    cache = tmp_path / ".tools/lua_dev"
    cache.mkdir(parents=True)
    (cache / "luaunit.download").write_bytes(data)
    install(
        tmp_path,
        "luaunit",
        {"version": "3.5", "sha256": hashlib.sha256(data).hexdigest(), "revision": revision},
    )
    installed = cache / "luaunit"
    assert (installed / "luaunit.lua").read_text() == "return {}"
    assert (installed / "LICENSE.txt").read_text() == "license text"
    assert not (installed / "test").exists()
