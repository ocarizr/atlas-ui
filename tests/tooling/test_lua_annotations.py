"""Compare LuaLS completion names with the embedded API's registration tables."""

import re
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]


@pytest.mark.parametrize(
    ("annotation", "table", "source", "method"),
    [
        ("atlas", "atlas_model", "lua_host", "initialize_environment"),
        ("atlas", "atlas_native", "lua_host", "initialize_environment"),
        ("atlas", "atlas_diagnostic", "lua_diagnostics", "install_diagnostics"),
        ("callables", "atlas_callable_context", "lua_callables", "push_callable_context"),
    ],
    ids=["model", "native-service", "opt-in-diagnostics", "callable-context"],
)
def test_lua_api_table_members(annotation, table, source, method):
    """Catch stale or missing declarations as the VM's registered methods evolve."""
    declarations = (ROOT / f"tools/lua_api/{annotation}.lua").read_text(encoding="utf-8")
    block = declarations.split(f"---@class {table}\n", 1)[1].split("\n\n", 1)[0]
    declared = re.findall(r"^---@field (\w+) fun\(", block, re.MULTILINE)
    implementation = (ROOT / f"libs/scripting/src/{source}.cpp").read_text(encoding="utf-8")
    body = implementation.split(f"lua_vm::{method}()", 1)[1].split("\n}", 1)[0]
    if table == "atlas_native":
        service = body.split("lua_pushcfunction(state, service_native);", 1)[1]
        registered = re.findall(r'lua_setfield\(state, -2, "(\w+)"\)', service)
    else:
        names = re.search(r"for\s*\(const auto\* name\s*:\s*\{([^}]+)\}", body)
        assert names, f"Missing {table} registration table"
        registered = re.findall(r'"(\w+)"', names[1])
    assert registered
    assert sorted(declared) == sorted(registered)


def test_callable_registrations_match_typed_entrypoints():
    """Action and condition descriptors have separate registrars and callback signatures."""
    declarations = (ROOT / "tools/lua_api/callables.lua").read_text(encoding="utf-8")
    implementation = (ROOT / "libs/scripting/src/lua_callables.cpp").read_text(encoding="utf-8")
    tables = re.findall(r'std::pair\{"(\w+)", -\d+\}', implementation)
    entrypoints = re.findall(
        r"---@type \{register: fun\(descriptor: (\w+)\)\}\n(\w+) =", declarations
    )
    assert sorted(tables) == sorted(name for _, name in entrypoints)
    assert {name: descriptor for descriptor, name in entrypoints} == {
        "actions": "atlas_action_descriptor",
        "navigation_conditions": "atlas_condition_descriptor",
    }
