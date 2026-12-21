"""Protect the migration boundary and compatibility selections."""

import pytest

from scripts.ci.config import read_yaml
from scripts.ci.impact import select_components


@pytest.mark.parametrize(
    "component,label,path",
    [
        ("ipc", "compatibility-ipc", "tests/ipc/protocol_tests.cpp"),
        ("dependencies", "compatibility-dependencies", "tests/dependencies/dependency_tests.cpp"),
        ("scripting", "compatibility-lua", "tests/scripting/lua/fixture_suite.lua"),
    ],
)
def test_smoke_selection(component, label, path):
    """Keep each smoke reachable from its original component."""
    config = read_yaml(".ci/components.yaml")
    assert component in select_components(config, [path])
    assert label in config["components"][component]["test_labels"]


@pytest.mark.parametrize(
    "code,token",
    [
        ("dynamic_cast<child*>(base)", "dynamic_cast"),
        ("std::dynamic_pointer_cast<const child>(base)", "dynamic_pointer_cast"),
        ("typeid(value)", "typeid"),
        ("throw error();", "throw"),
        ("try {}", "try"),
        ("catch (...) {}", "catch"),
        ("std::exception_ptr saved;", "exception_ptr"),
        ("std::current_exception()", "current_exception"),
        ("std::rethrow_exception(saved)", "rethrow_exception"),
        ("std::make_exception_ptr(e)", "make_exception_ptr"),
        ("EXPECT_THROW(f(), error)", "EXPECT_THROW"),
        ("ASSERT_NO_THROW(f())", "ASSERT_NO_THROW"),
        ("EXPECT_ANY_THROW(f())", "EXPECT_ANY_THROW"),
        ("thr\\\now x;", "throw"),
    ],
)
def test_new_file(code, token):
    """Report the source and forbidden category even outside existing target lists."""
    from scripts.ci.cpp_migration import compare

    with pytest.raises(ValueError, match=f"new.hpp:1: {token}"):
        compare({}, {"new.hpp": code}, {}, {})


def test_replacement():
    """A removed use cannot fund a different use."""
    from scripts.ci.cpp_migration import compare

    with pytest.raises(ValueError, match="a.cpp:2: throw"):
        compare({"a.cpp": "throw old();"}, {"a.cpp": "\nthrow other();"}, {}, {})


def test_control():
    """Accept clean reductions, RAII, virtual dispatch and literals."""
    from scripts.ci.cpp_migration import compare

    compare(
        {"a.cpp": "throw old();"},
        {
            "a.cpp": r"""
    template<class T> struct holder { virtual ~holder() = default; T item; };
    auto p = std::make_unique<holder<int>>(); // try catch
    auto s = R"tag("throw" typeid)tag"; /* EXPECT_THROW */
    auto c = '"'; auto count = 1'000; auto name = "dynamic_cast";
    """
        },
        {},
        {},
    )


def test_new_owner():
    """A new component cannot inherit debt unnoticed."""
    from scripts.ci.cpp_migration import compare

    files = {"shared.hpp": "throw error();"}
    with pytest.raises(ValueError, match="second.*throw"):
        compare(
            files,
            files,
            {"first": {"paths": ["*.hpp"]}},
            {"first": {"paths": ["*.hpp"]}, "second": {"paths": ["*.hpp"]}},
        )


def test_git_base(tmp_path):
    """Cover committed, staged and untracked input and an accepted reduction."""
    import subprocess

    from scripts.ci.cpp_migration import validate_migration

    def git(*args):
        """Keep history and identity local to the temporary repository."""
        subprocess.run(["git", *args], cwd=tmp_path, check=True)

    git("init", "-b", "fixture")
    (tmp_path / ".ci").mkdir()
    (tmp_path / ".ci/components.yaml").write_text(
        "components: {core: {paths: ['**']}}", encoding="utf-8"
    )
    source = tmp_path / "a.cpp"
    source.write_text("throw old();\n", encoding="utf-8")
    git("add", ".")
    git("-c", "user.name=fixture", "-c", "user.email=test@example.org", "commit", "-m", "base")
    git("tag", "base")
    source.write_text("return;\n", encoding="utf-8")
    validate_migration(tmp_path, "base")
    header = tmp_path / "new.ipp"
    header.write_text("throw old();\n", encoding="utf-8")
    for command in (
        [],
        ["add", "."],
        [
            "-c",
            "user.name=fixture",
            "-c",
            "user.email=test@example.org",
            "commit",
            "-m",
            "replacement",
        ],
    ):
        if command:
            git(*command)
        with pytest.raises(ValueError, match="new.ipp:1: throw"):
            validate_migration(tmp_path, "base")


def test_partial_reduction():
    """Removing one site leaves an unchanged neighbor legal."""
    from scripts.ci.cpp_migration import compare

    compare(
        {"a.cpp": "if (one) throw first(); throw second();"}, {"a.cpp": "throw second();"}, {}, {}
    )


def test_exposed_code():
    """Opening a block comment cannot conceal a newly active site from a line diff."""
    from scripts.ci.cpp_migration import compare

    with pytest.raises(ValueError, match="a.cpp:2: throw"):
        compare({"a.cpp": "/*\nthrow x;\n*/"}, {"a.cpp": "\nthrow x;\n"}, {}, {})
