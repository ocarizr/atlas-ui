"""Validate pinned bootstrap downloads without relying on a live release server."""

import hashlib
import io
from http.client import IncompleteRead
from urllib.error import HTTPError, URLError

import pytest

from scripts.dev import setup_vcpkg


@pytest.fixture
def installation(tmp_path):
    """Provide isolated registry metadata, a binary pin and deterministic payload bytes."""
    payload = b"pinned executable fixture"
    (tmp_path / ".ci").mkdir()
    (tmp_path / ".tools/vcpkg/scripts").mkdir(parents=True)
    (tmp_path / ".ci/vcpkg_tool.yaml").write_text(
        "version: '2026-09-26'\n"
        f"sha256: {hashlib.sha256(payload).hexdigest()}\nsize: {len(payload)}\n",
        encoding="utf-8",
    )
    (tmp_path / ".tools/vcpkg/scripts/vcpkg-tool-metadata.txt").write_text(
        "VCPKG_TOOL_RELEASE_TAG=2026-09-26\n", encoding="utf-8"
    )
    return tmp_path, payload


@pytest.fixture
def network(monkeypatch):
    """Record requests and backoff while returning scripted responses or failures."""
    responses, requests, delays = [], [], []

    def open_request(request, timeout):
        """Consume exactly one scripted transport result for each bounded request."""
        requests.append(request)
        assert timeout == 60
        result = responses.pop(0)
        if isinstance(result, Exception):
            raise result
        return io.BytesIO(result)

    monkeypatch.setattr(setup_vcpkg, "urlopen", open_request)
    monkeypatch.setattr(setup_vcpkg, "sleep", delays.append)
    return responses, requests, delays


def test_installs_verified_binary_and_reuses_it_without_download(installation, network):
    """A matching cached executable needs no network or unpinned native bootstrap."""
    root, payload = installation
    responses, requests, _ = network
    (root / ".tools/vcpkg/vcpkg.exe").write_bytes(b"older binary")
    responses.append(payload)
    destination = setup_vcpkg.install(root)
    assert destination.read_bytes() == payload
    assert setup_vcpkg.install(root) == destination
    assert len(requests) == 1
    assert requests[0].full_url.startswith(
        "https://github.com/microsoft/vcpkg-tool/releases/download/2026-09-26/vcpkg.exe?"
    )
    assert requests[0].get_header("Cache-control") == "no-cache"
    assert list(destination.parent.glob("*.tmp")) == []


@pytest.mark.parametrize("code", [408, 429, 500, 502, 503, 504, 618], ids=str)
def test_transient_http_failure_uses_a_fresh_release_request(installation, network, code):
    """Expired redirect responses cannot force every retry through the same cached URL."""
    root, payload = installation
    responses, requests, delays = network
    responses.extend([HTTPError("release", code, "temporary", {}, None), payload])
    assert setup_vcpkg.install(root).read_bytes() == payload
    assert len(requests) == 2
    assert requests[0].full_url != requests[1].full_url
    assert delays == [1]


@pytest.mark.parametrize(
    "failure",
    [
        URLError("transport"),
        TimeoutError("timeout"),
        IncompleteRead(b"partial", 25),
        ConnectionError("reset"),
    ],
    ids=["transport", "timeout", "partial-response", "connection-reset"],
)
def test_transport_failure_retries_without_partial_install(installation, network, failure):
    """Only fully read and verified bytes become the executable."""
    root, payload = installation
    responses, requests, delays = network
    responses.extend([failure, payload])
    assert setup_vcpkg.install(root).read_bytes() == payload
    assert len(requests) == 2
    assert delays == [1]


def test_exhaustion_preserves_existing_binary_and_cleans_staging(installation, network):
    """Bounded retries fail explicitly without replacing an older executable."""
    root, _ = installation
    destination = root / ".tools/vcpkg/vcpkg.exe"
    destination.write_bytes(b"older binary")
    responses, requests, delays = network
    responses.extend(HTTPError("release", 618, "expired", {}, None) for _ in range(4))
    with pytest.raises(HTTPError, match="618"):
        setup_vcpkg.install(root)
    assert len(requests) == 4
    assert delays == [1, 2, 4]
    assert destination.read_bytes() == b"older binary"
    assert list(destination.parent.glob("*.tmp")) == []


@pytest.mark.parametrize("code", [401, 403, 404], ids=str)
def test_permanent_http_failure_is_not_retried(installation, network, code):
    """Authentication and missing-release failures need a correction rather than blind retries."""
    root, _ = installation
    responses, requests, delays = network
    responses.append(HTTPError("release", code, "permanent", {}, None))
    with pytest.raises(HTTPError, match=str(code)):
        setup_vcpkg.install(root)
    assert len(requests) == 1
    assert delays == []
    assert not (root / ".tools/vcpkg/vcpkg.exe").exists()


@pytest.mark.parametrize("payload", [b"x" * 25, b"x" * 26], ids=["checksum", "size"])
def test_invalid_payload_never_replaces_existing_binary(installation, network, payload):
    """Neither error pages nor oversized downloads may be published as tools."""
    root, _ = installation
    destination = root / ".tools/vcpkg/vcpkg.exe"
    destination.write_bytes(b"older binary")
    network[0].append(payload)
    with pytest.raises(ValueError, match="vcpkg tool"):
        setup_vcpkg.install(root)
    assert destination.read_bytes() == b"older binary"
    assert list(destination.parent.glob("*.tmp")) == []


def test_metadata_mismatch_fails_before_cache_or_network(installation, network):
    """A registry update must explicitly update its executable pin."""
    root, payload = installation
    (root / ".tools/vcpkg/vcpkg.exe").write_bytes(payload)
    (root / ".tools/vcpkg/scripts/vcpkg-tool-metadata.txt").write_text(
        "VCPKG_TOOL_RELEASE_TAG=2026-10-01\n", encoding="utf-8"
    )
    with pytest.raises(ValueError, match="release does not match"):
        setup_vcpkg.install(root)
    assert network[1] == []


def test_failed_atomic_replace_preserves_existing_binary_and_removes_staging(
    installation, network, monkeypatch
):
    """A locked executable cannot leave temporary output or destroy the previous installation."""
    root, payload = installation
    destination = root / ".tools/vcpkg/vcpkg.exe"
    destination.write_bytes(b"older binary")
    network[0].append(payload)

    def locked(source, target):
        """Model Windows refusing a replacement while another process holds the executable."""
        assert source.is_file()
        assert target == destination
        raise PermissionError("locked executable")

    monkeypatch.setattr(setup_vcpkg.os, "replace", locked)
    with pytest.raises(PermissionError, match="locked executable"):
        setup_vcpkg.install(root)
    assert destination.read_bytes() == b"older binary"
    assert list(destination.parent.glob("*.tmp")) == []


@pytest.mark.parametrize(
    "pin",
    [
        "version: latest\nsha256: wrong\nsize: 25",
        "version: '2026-09-26'\nsha256: wrong\nsize: 25",
        "version: '2026-09-26'\nsha256: " + "a" * 64 + "\nsize: 0",
    ],
    ids=["unpinned-version", "invalid-digest", "invalid-budget"],
)
def test_invalid_tool_pin_fails_before_network(installation, network, pin):
    """Pin mistakes cannot become arbitrary release URLs or unbounded downloads."""
    root, _ = installation
    (root / ".ci/vcpkg_tool.yaml").write_text(pin, encoding="utf-8")
    with pytest.raises(ValueError, match="Invalid Windows x64 vcpkg tool pin"):
        setup_vcpkg.install(root)
    assert network[1] == []
