"""Require executable evidence for every selected benchmark owner."""

import pytest

from scripts.ci.suite_evidence import require_cases


@pytest.mark.parametrize(
    "cases,reason",
    [
        ("", "Missing required tests"),
        ('<testcase name="other"/>', "Missing required tests.*study"),
        (
            '<testcase name="study"><skipped message="no probe"/></testcase>',
            "study skipped: no probe",
        ),
    ],
    ids=["empty", "missing", "skipped"],
)
def test_missing_benchmark_evidence(tmp_path, cases, reason):
    """A successful pytest exit alone is insufficient when the study was skipped."""
    report = tmp_path / "result.xml"
    report.write_text(f"<testsuite>{cases}</testsuite>", encoding="utf-8")
    with pytest.raises(ValueError, match=reason):
        require_cases(report, {"study"}, strict=True)
