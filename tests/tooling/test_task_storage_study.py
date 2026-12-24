"""Check the native task-storage probe's matrix and separation of timings from censuses."""

import os
import subprocess
import xml.etree.ElementTree as ET

import pytest

pytestmark = pytest.mark.jobs_probe


@pytest.fixture
def storage_report():
    """Run a selected compiled benchmark; ordinary tooling CI can run without native products."""
    executable = os.environ.get("ATLAS_JOBS_BENCHMARK")
    if executable is None:
        pytest.skip("Set ATLAS_JOBS_BENCHMARK to exercise the native task storage probe")
    completed = subprocess.run(
        [executable, "--task-storage-study-smoke"],
        check=True,
        capture_output=True,
        text=True,
        timeout=30,
    )
    return ET.fromstring(completed.stdout)


def test_storage_probe_reports_all_topologies_and_dimensions(storage_report):
    """Require all 24 cases with separate samples and one allocation census each."""
    assert storage_report.tag == "job_task_storage_study"
    assert storage_report.attrib["schema_version"] == "1"
    assert storage_report.attrib["tasks_per_producer"] == "128"
    cases = storage_report.findall("case")
    assert len(cases) == 24
    keys = {
        tuple(case.attrib[k] for k in ("topology", "workers", "producers", "rounds"))
        for case in cases
    }
    assert keys == {
        (shape, workers, producers, rounds)
        for shape in ("roots", "chain", "callbacks")
        for workers in ("1", "4")
        for producers in ("1", "4")
        for rounds in ("0", "128")
    }
    for case in cases:
        samples = case.findall("sample")
        assert len(samples) == 2
        for sample in samples:
            assert set(sample.attrib) == {"elapsed_ns", "submission_ns"}
            assert int(sample.attrib["elapsed_ns"]) > 0
            assert int(sample.attrib["submission_ns"]) > 0
        censuses = case.findall("census")
        assert len(censuses) == 1
        assert int(censuses[0].attrib["requests"]) > 0
        assert int(censuses[0].attrib["requested_bytes"]) > 0


def test_storage_censuses_do_not_depend_on_worker_count(storage_report):
    """Warmed thread startup and useful arithmetic do not change retained task allocation totals."""
    totals = {}
    for case in storage_report.findall("case"):
        key = (case.attrib["topology"], case.attrib["producers"])
        census = case.find("census").attrib
        observed = (int(census["requests"]), int(census["requested_bytes"]))
        assert totals.setdefault(key, observed) == observed
