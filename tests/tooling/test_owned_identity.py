"""Check source, ABI and validation identities for reusable owned products."""

import pytest

from scripts.ci.owned_identity import product_key


@pytest.fixture
def source_tree(tmp_path):
    """Provide a small producer, consumer and unrelated library without a Git dependency."""
    config = {
        "components": {
            "jobs": {"paths": ["libs/jobs/**"], "vendors": ["testing"]},
            "streaming": {"paths": ["libs/streaming/**"], "build_requires": ["jobs"]},
            "ui": {"paths": ["libs/ui/**"]},
        },
        "global_paths": ["cmake/**", "scripts/**"],
    }
    files = [
        "libs/jobs/include/api.hpp",
        "libs/streaming/src/pump.cpp",
        "libs/ui/src/ui.cpp",
        "cmake/policy.cmake",
        "scripts/ci/build.py",
    ]
    for name in files:
        path = tmp_path / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(name, encoding="utf-8")

    def key(component="streaming", **overrides):
        """Compute an identity while permitting one compatibility dimension to vary."""
        options = dict(
            configure="windows-msvc",
            configuration="Debug",
            version="development",
            toolchain={"msvc": "1", "sdk": "2"},
            vendor_keys={"testing": "v1"},
        )
        options.update(overrides)
        return product_key(tmp_path, config, files, component, **options)

    return tmp_path, files, key


@pytest.mark.parametrize(
    "path",
    [
        "libs/jobs/include/api.hpp",
        "cmake/policy.cmake",
        "scripts/ci/build.py",
        "libs/streaming/src/pump.cpp",
    ],
)
def test_owned_and_transitive_sources_and_shared_policy_invalidate(source_tree, path):
    """Implementation, public headers and build/validation policy all affect compatibility."""
    root, _, key = source_tree
    before = key()
    (root / path).write_text("changed", encoding="utf-8")
    assert key() != before


def test_streaming_edit_preserves_unchanged_jobs_identity(source_tree):
    """A downstream edit must not force upstream validation again."""
    root, _, key = source_tree
    before = key("jobs")
    (root / "libs/streaming/src/pump.cpp").write_text("changed", encoding="utf-8")
    assert key("jobs") == before


@pytest.mark.parametrize(
    "overrides",
    [
        {"configure": "windows-asan"},
        {"configuration": "Release"},
        {"version": "1.2.3"},
        {"toolchain": {"msvc": "2", "sdk": "2"}},
        {"vendor_keys": {"testing": "v2"}},
    ],
)
def test_profile_toolchain_version_and_vendor_changes_invalidate(source_tree, overrides):
    """Products cannot cross runtime, instrumentation, compiler or dependency identities."""
    _, _, key = source_tree
    assert key(**overrides) != key()


def test_added_deleted_and_unrelated_files(source_tree):
    """File membership matters, while unrelated sources leave the product reusable."""
    root, files, key = source_tree
    before = key()
    (root / "libs/ui/src/ui.cpp").write_text("changed", encoding="utf-8")
    assert key() == before
    files.remove("libs/jobs/include/api.hpp")
    assert key() != before
    files.append("libs/jobs/include/new.hpp")
    (root / files[-1]).write_text("new", encoding="utf-8")
    assert key() != before
