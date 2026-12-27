"""Require successful execution of critical cases in CTest and pytest JUnit reports."""

import xml.etree.ElementTree as ET


def required_cases(labels, preset):
    """These integration contracts must actually execute within their selected suites."""
    cases = {
        "tools": {"atlas_content_tools.cli", "atlas_content_tools.runtime"},
        "ipc": {"protocol_tests.reads_version_one_session_bytes"},
        "editor-flow": {"preview_runtime_test.RetiredFocusExitDoesNotNavigateTheReloadedScreen"},
        "ui-content": {"flow_runtime_test.FailedCancelledAndStaleLoadsLeaveCurrentScreen"},
        "compatibility-lua": {"lua_fixture_smoke"},
        "scripting": {"lua_behavior_suites", "lua_debug_host_version"},
    }
    if preset != "windows-portable":
        cases["editor"] = {
            "editor_tools.DropsBothPanelsCommandsWhenTheProjectHandlerFails",
            "editor_tools.DeniedProjectCommandCannotReplayAfterReload",
            "recovery_test.LockedWidgetRecoversModelAndReopensCleanly",
            "flow_editor_preview.AppliesGraphThroughSharedStreamerAndKeepsUiAuthoringIndependent",
        }
        cases["game"] = {
            "game_input_presentation.KeyboardActivationMatchesScaledPixelsAndSemantics",
            "game_input_presentation.CloseDrainsAcceptedFramesDuringResizeAndRestore",
        }
        cases["scripting"].update(
            {
                "lua_debug_host_protocol",
                "lua_debug_host_ui_domain",
                "lua_debug_host_application_domain",
            }
        )
    return set().union(*(cases.get(label, set()) for label in labels))


def require_cases(report, required, *, strict=False):
    """A populated report cannot substitute for a skipped or undiscovered contract."""
    passed = set()
    for case in ET.parse(report).iter("testcase"):
        name = case.attrib["name"]
        if not strict and name not in required:
            continue
        for status in ("skipped", "failure", "error"):
            if (reason := case.find(status)) is not None:
                raise ValueError(f"{name} {status}: {reason.get('message', '')}")
        if case.get("status") in {"notrun", "disabled"}:
            raise ValueError(f"Required test skipped: {name}")
        passed.add(name)
    if not passed or required - passed:
        raise ValueError(f"Missing required tests: {sorted(required - passed)}")
