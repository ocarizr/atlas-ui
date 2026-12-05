"""Reject misleading instrumentation reports before comparing local performance evidence."""

import json
import sys
import xml.etree.ElementTree as ET

import pytest

from scripts.dev.job_profile_report import check_configuration, invoke
from scripts.dev.job_profile_schema import distribution, read_study, validate_trace


@pytest.fixture
def partial_study():
    """Build one isolated report case to exercise rejection before the full-matrix check."""
    root = ET.Element(
        "job_overhead_study",
        schema_version="1",
        profiling_compiled="0",
        jobs_checker="0",
        samples="1",
    )
    case = ET.SubElement(
        root, "case", mode="none", workers="1", producers="1", rounds="0", tasks="64"
    )
    ET.SubElement(case, "sample", elapsed_ns="100", submission_ns="90")
    ET.SubElement(
        case,
        "census",
        **{
            name: "0"
            for name in (
                "calls",
                "requested_bytes",
                "capture_events",
                "capture_strings",
                "capture_dropped",
                "capture_errors",
                "notify_all",
                "notify_one",
                "parks",
                "wake_checks",
                "empty_checks",
                "log_dropped",
                "log_errors",
                "native_records",
                "native_dropped",
                "native_pending",
                "profile_storage_bytes",
                "native_record_bytes",
            )
        },
    )
    for index in range(10):
        metric = ET.SubElement(
            case, "metric", index=str(index), count="0", max_ns="0", total_ns="0"
        )
        for bucket in range(64):
            ET.SubElement(metric, "bucket", index=str(bucket), count="0")
    return root


@pytest.mark.parametrize(
    ("path", "field", "value", "diagnostic"),
    [
        ("case/sample", "elapsed_ns", "0", "Submission exceeds"),
        ("case/sample", "submission_ns", "101", "Submission exceeds"),
        ("case/census", "capture_errors", "1", "Capture errors"),
        ("case/census", "capture_events", "1", "Disabled capture"),
        ("case/metric/bucket", "count", "1", "histogram accounting"),
        ("case/metric", "max_ns", "1", "maximum exceeds"),
    ],
    ids=[
        "zero-time",
        "wrong-phase-units",
        "capture-failure",
        "unexpected-capture",
        "histogram-loss",
        "invalid-maximum",
    ],
)
def test_report_rejects_invalid_evidence_before_comparison(
    partial_study, path, field, value, diagnostic
):
    """Bad timing, loss and accounting evidence must not enter a performance comparison."""
    partial_study.find(path).set(field, value)
    with pytest.raises(ValueError, match=diagnostic):
        read_study(ET.tostring(partial_study, encoding="unicode"))


@pytest.mark.parametrize(
    "values", [[], [0], [-1], [float("nan")]], ids=["empty", "zero", "negative", "nan"]
)
def test_distribution_requires_positive_finite_wall_samples(values):
    """Missing or invalid samples must never become a successful performance result."""
    with pytest.raises(ValueError, match="positive finite"):
        distribution(values)


def test_distribution_keeps_tail_and_reports_work_rate():
    """Nearest-rank percentiles keep the slowest sample rather than filtering it as noise."""
    result = distribution([1, 2, 3, 100])
    assert result["p50_ns"] == 2
    assert result["p95_ns"] == 100
    assert result["p99_ns"] == 100
    assert result["batches_per_second"] == pytest.approx(4e9 / 106)


def test_clock_resolution_does_not_invent_scope_throughput():
    """A disabled smoke scope may be faster than the clock's tick; throughput is then unavailable."""
    result = distribution([0, 0], allow_zero=True)
    assert result["p50_ns"] == 0
    assert result["batches_per_second"] is None


@pytest.mark.parametrize(
    "policy", [None, "jobs_checker"], ids=["ordinary-comparison", "checker-study"]
)
def test_policy_comparison_still_rejects_changed_compiler(policy):
    """Explicit instrumentation comparisons must not hide a changed compiler or build profile."""
    with pytest.raises(ValueError, match="provenance"):
        check_configuration(
            {"compiler": "one", "jobs_checker": "0"},
            {"compiler": "two", "jobs_checker": "1"},
            policy,
        )


def test_policy_comparison_requires_explicit_instrumentation_axis():
    """Only the requested policy axis may differ between otherwise equivalent executables."""
    before = {"jobs_checker": "0", "profiling_compiled": "1"}
    after = {"jobs_checker": "1", "profiling_compiled": "1"}
    with pytest.raises(ValueError, match="provenance"):
        check_configuration(before, after)
    check_configuration(before, after, "jobs_checker")


def test_probe_failure_preserves_native_diagnostic():
    """A failed native probe must expose its diagnostic instead of only a generic exit status."""
    with pytest.raises(RuntimeError, match="controlled probe failure"):
        invoke(
            sys.executable,
            "-c",
            "import sys; sys.stderr.write('controlled probe failure'); sys.exit(7)",
        )


@pytest.mark.parametrize(
    "xml",
    [
        "<wrong/>",
        '<job_overhead_study schema_version="1" profiling_compiled="0" jobs_checker="0"/>',
    ],
    ids=["root", "empty-matrix"],
)
def test_report_requires_complete_configuration_matrix(xml):
    """An executable returning success without the required cases is not validated evidence."""
    with pytest.raises(ValueError, match="overhead study|matrix"):
        read_study(xml)


def test_trace_requires_paired_flows_and_valid_loss_metadata():
    """A flow start with no matching endpoint cannot be described as a complete graph."""
    document = {
        "traceEvents": [{"ph": "s", "id": 1, "ts": 1}],
        "metadata": {
            "missing_edges": 0,
            "captures": [{"runtime_id": 1, "pending": 0, "dropped": 0}],
        },
    }
    with pytest.raises(ValueError, match="flow"):
        validate_trace(json.dumps(document))


def test_trace_rejects_backward_dependency_flow():
    """Clock/unit errors cannot silently produce an apparently causal timeline."""
    document = {
        "traceEvents": [{"ph": "s", "id": 1, "ts": 2}, {"ph": "f", "id": 1, "ts": 1}],
        "metadata": {
            "missing_edges": 0,
            "captures": [{"runtime_id": 1, "pending": 0, "dropped": 0}],
        },
    }
    with pytest.raises(ValueError, match="backward"):
        validate_trace(json.dumps(document))


def test_trace_rejects_flow_ids_that_native_importers_cannot_parse():
    """Chrome JSON flow identifiers must be numeric, rather than arbitrary correlation labels."""
    document = {
        "traceEvents": [
            {"ph": "s", "id": "1:batch:edge", "ts": 1},
            {"ph": "f", "id": "1:batch:edge", "ts": 2},
        ],
        "metadata": {
            "missing_edges": 0,
            "captures": [{"runtime_id": 1, "pending": 0, "dropped": 0}],
        },
    }
    with pytest.raises(ValueError, match="flow identity"):
        validate_trace(json.dumps(document))


def test_trace_requires_explicit_endpoint_attachment():
    """Paired timestamps alone do not ensure the viewer binds arrows to the intended task markers."""
    document = {
        "traceEvents": [{"ph": "s", "id": 1, "ts": 1}, {"ph": "f", "id": 1, "ts": 2}],
        "metadata": {
            "missing_edges": 0,
            "captures": [{"runtime_id": 1, "pending": 0, "dropped": 0}],
        },
    }
    with pytest.raises(ValueError, match="endpoint"):
        validate_trace(json.dumps(document))


def test_study_fixture_parses_as_xml(tmp_path):
    """Test output paths remain isolated and ordinary XML parse errors remain actionable."""
    path = tmp_path / "truncated.xml"
    path.write_text("<job_overhead_study>", encoding="utf-8")
    with pytest.raises(ET.ParseError):
        read_study(path.read_text(encoding="utf-8"))
