"""Require each end-to-end contract when CI runs its owning suite."""

import xml.etree.ElementTree as ET

import pytest

from scripts.ci.suite_evidence import require_cases, required_cases


@pytest.mark.parametrize(
    "owner,case",
    [
        ("editor", "recovery_test.LockedWidgetRecoversModelAndReopensCleanly"),
        ("editor", "editor_tools.DeniedProjectCommandCannotReplayAfterReload"),
        ("tools", "atlas_content_tools.runtime"),
        ("game", "game_input_presentation.KeyboardActivationMatchesScaledPixelsAndSemantics"),
        ("game", "game_input_presentation.CloseDrainsAcceptedFramesDuringResizeAndRestore"),
        ("editor-flow", "preview_runtime_test.RetiredFocusExitDoesNotNavigateTheReloadedScreen"),
        ("ui-content", "flow_runtime_test.FailedCancelledAndStaleLoadsLeaveCurrentScreen"),
        ("ipc", "protocol_tests.reads_version_one_session_bytes"),
    ],
    ids=["reopen", "lua", "package", "keyboard", "drain", "preview", "stale", "wire"],
)
def test_incomplete_journey_fails_even_when_its_suite_passes(tmp_path, owner, case):
    """An unrelated success cannot hide an omitted or skipped journey."""
    required = required_cases([owner], "windows-msvc")
    suite = ET.Element("testsuite")
    ET.SubElement(suite, "testcase", name="unrelated")
    for name in sorted(required - {case}):
        ET.SubElement(suite, "testcase", name=name)
    report = tmp_path / "suite.xml"
    tree = ET.ElementTree(suite)
    tree.write(report)
    with pytest.raises(ValueError, match="Missing required tests") as error:
        require_cases(report, required)
    assert case in str(error.value)

    test = ET.SubElement(suite, "testcase", name=case)
    ET.SubElement(test, "skipped", message="missing fixture")
    tree.write(report)
    with pytest.raises(ValueError, match="skipped: missing fixture"):
        require_cases(report, required)
    test.remove(test.find("skipped"))
    tree.write(report)
    require_cases(report, required)


def test_portable_selection_keeps_cross_platform_consumers():
    """Keep portable runtime checks even without the native editor and presentation host."""
    labels = ["tools", "editor-flow", "ui-content", "editor", "game"]
    portable = required_cases(labels, "windows-portable")
    assert "atlas_content_tools.runtime" in portable
    assert "flow_runtime_test.FailedCancelledAndStaleLoadsLeaveCurrentScreen" in portable
    assert not required_cases(["editor", "game"], "windows-portable")
    assert portable < required_cases(labels, "windows-clang")
