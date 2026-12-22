"""Resolve only the prebuilt libraries required by one component."""

import json
import sys

import pytest

from scripts.ci import verify_vendor_inputs


@pytest.mark.parametrize(
    "component,groups,pattern",
    [
        pytest.param("result", ["testing"], "@()", id="independent-library"),
        pytest.param("jobs", ["testing"], "@(result)", id="job-result"),
        pytest.param(
            "streaming",
            ["ipc", "testing", "media", "content"],
            "@(asset-catalog|asset-crypto|diagnostics|jobs|result)",
            id="streaming-prerequisites",
        ),
        pytest.param(
            "editor",
            ["testing", "memory", "ipc", "content", "graphics"],
            "@(accessibility|accessibility-host|application|asset-bundles|asset-catalog|"
            "asset-crypto|diagnostics|editor-flow|input|ipc|jobs|jobs-diagnostics|localization|"
            "memory|mvvm|mvvm-content|render-host|renderer|renderer-content|renderer-jobs|"
            "result|scripting|streaming|ui|ui-content|ui-images|ui-mvvm|ui-renderer|ui-scripting|"
            "ui-text|window)",
            id="transitive-prerequisites",
        ),
    ],
)
def test_input_plan_restores_only_required_products(
    tmp_path, monkeypatch, component, groups, pattern
):
    """Verify input plan restores only required products."""
    destination = tmp_path / "outputs"
    monkeypatch.setenv("COMPONENT", component)
    monkeypatch.setenv("GITHUB_OUTPUT", str(destination))
    monkeypatch.delenv("KEYS", raising=False)
    monkeypatch.setattr(sys, "argv", ["verify_vendor_inputs", "--plan"])
    verify_vendor_inputs.main()
    outputs = dict(line.split("=", 1) for line in destination.read_text().splitlines())
    assert json.loads(outputs["groups"]) == groups
    assert outputs["owned-pattern"] == pattern
    assert outputs["has-owned"] == ("false" if component == "result" else "true")


def test_profile_unions_vendors_and_does_not_download_in_tree_libraries(tmp_path, monkeypatch):
    """All link inputs in a profile are built locally or recovered before vendor restore."""
    destination = tmp_path / "outputs"
    monkeypatch.setenv("COMPONENT", "result jobs diagnostics jobs-diagnostics")
    monkeypatch.setenv("GITHUB_OUTPUT", str(destination))
    monkeypatch.setattr(sys, "argv", ["verify_vendor_inputs", "--plan"])
    verify_vendor_inputs.main()
    outputs = dict(line.split("=", 1) for line in destination.read_text().splitlines())
    assert json.loads(outputs["groups"]) == ["testing", "content"]
    assert outputs["has-owned"] == "false"
