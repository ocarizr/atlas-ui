"""Exercise the compiled range strategy experiment and its machine-readable evidence."""

import os
import subprocess
import xml.etree.ElementTree as ET
from pathlib import Path

import pytest

pytestmark = pytest.mark.jobs_probe


@pytest.fixture
def report():
    """Parse native smoke output; skip when no benchmark binary is explicitly selected."""
    if "ATLAS_JOBS_BENCHMARK" not in os.environ:
        pytest.skip("Set ATLAS_JOBS_BENCHMARK to exercise a compiled benchmark")
    executable = Path(os.environ["ATLAS_JOBS_BENCHMARK"])
    completed = subprocess.run(
        [str(executable), "--range-study-smoke"],
        check=True,
        capture_output=True,
        text=True,
        timeout=30,
    )
    return ET.fromstring(completed.stdout)


def test_range_matrix_checks_outputs_and_releases_records(report):
    """Check smoke schema, dimensions and bounded admission-record release."""
    assert report.tag == "job_range_study"
    assert report.attrib["schema_version"] == "2"
    cases = report.findall("case")
    assert {case.attrib["size"] for case in cases} == {"0", "17", "257"}
    assert {case.attrib["shape"] for case in cases} == {"regular", "uneven"}
    assert {case.attrib["workers"] for case in cases} == {"1", "4"}
    assert {case.attrib["producers"] for case in cases} == {"1", "4"}
    for case in cases:
        samples = case.findall("sample")
        assert len(samples) == 14
        assert {sample.attrib["strategy"] for sample in samples} == {
            "sequential",
            "chunks",
            "single_task",
            "partitions",
            "cyclic",
            "claim_1",
            "claim_8",
        }
        for sample in samples:
            assert int(sample.attrib["elapsed_ns"]) > 0
            assert int(sample.attrib["submission_ns"]) >= 0
            assert sample.attrib["verified"] == "1"
        censuses = case.findall("census")
        assert len(censuses) == 7
        for census in censuses:
            assert int(census.attrib["requests"]) >= 0
            assert int(census.attrib["requested_bytes"]) >= 0
            assert census.attrib["remaining_records"] == "0"
        lifecycles = case.findall("lifecycle")
        assert len(lifecycles) == 7
        for lifecycle in lifecycles:
            assert lifecycle.attrib["capacity"] == "65536"
            assert lifecycle.attrib["remaining_records"] == "0"
            if lifecycle.attrib["strategy"] != "sequential":
                assert int(lifecycle.attrib["peak_records"]) > 0


@pytest.mark.parametrize("strategy", ["partitions", "cyclic", "claim_1", "claim_8"])
def test_runner_count_is_bounded_without_losing_work(report, strategy):
    """Check task counts for empty, single-chunk and multi-runner ranges."""
    for case in report.findall("case"):
        size = int(case.attrib["size"])
        grain = int(case.attrib["grain"])
        producers = int(case.attrib["producers"])
        workers = int(case.attrib["workers"])
        chunks = (size + grain - 1) // grain
        censuses = {item.attrib["strategy"]: item for item in case.findall("census")}
        assert int(censuses["chunks"].attrib["tasks"]) == producers * (
            1 + (chunks if size > grain else 0)
        )
        assert int(censuses[strategy].attrib["tasks"]) == producers * (
            1 + (min(workers, chunks) if size > grain else 0)
        )
        assert censuses["sequential"].attrib["tasks"] == "0"
        assert int(censuses["single_task"].attrib["tasks"]) == producers
