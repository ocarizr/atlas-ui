"""Verify compiled consumer policy probes and isolated streamer load cleanup."""

import os
import subprocess

import pytest


@pytest.fixture
def ui_report():
    """Run a small authored frame probe beside real bounded file traffic."""
    executable = os.environ.get("ATLAS_UI_READINESS_BENCHMARK")
    if not executable:
        pytest.skip("Set ATLAS_UI_READINESS_BENCHMARK to a compiled probe")
    return subprocess.run(
        [executable, "--load-smoke"], check=True, capture_output=True, text=True, timeout=60
    ).stdout.splitlines()


def fields(line):
    """Read stable numeric report fields without interpreting adapter-name text."""
    return dict(item.split("=", 1) for item in line.split() if "=" in item)


@pytest.mark.ui_probe
def test_ui_policies_keep_exact_frames_and_record_each_sample(ui_report):
    """Native comparisons must cover all authored scenarios and all three overrides."""
    assert "schema=2" in ui_report[0]
    assert "stream_load=1" in ui_report[0]
    samples = [fields(line) for line in ui_report if line.startswith("sample ")]
    assert len(samples) == 6 * 3 * 3
    assert {sample["policy"] for sample in samples} == {"serial", "candidate", "single_task"}
    for sample in samples:
        assert float(sample["us"]) > 0
        assert float(sample["dispatch_us"]) >= 0
        assert float(sample["layout_us"]) >= 0
        assert float(sample["paint_us"]) >= 0


@pytest.mark.ui_probe
def test_streamer_load_is_bounded_verified_and_drained(ui_report):
    """Each scenario joins its external producer and releases every output reservation."""
    loads = [fields(line) for line in ui_report if line.startswith("stream_load ")]
    assert len(loads) == 6
    for load in loads:
        assert int(load["reads"]) > 0
        assert load["bytes_per_read"] == "262144"
        assert 0 < int(load["peak_resident"]) <= 262144
        assert load["resident_after"] == "0"
    urgent = [fields(line) for line in ui_report if line.startswith("urgent ")]
    assert len(urgent) == 6
    for observation in urgent:
        assert int(observation["samples"]) > 0
        assert float(observation["p50_us"]) > 0
        assert float(observation["p99_us"]) >= float(observation["p50_us"])


@pytest.mark.ui_probe
def test_ui_probe_supports_one_worker_without_blocking_cpu_jobs():
    """The same authored frames and load drain correctly with only one CPU worker."""
    executable = os.environ.get("ATLAS_UI_READINESS_BENCHMARK")
    if not executable:
        pytest.skip("Set ATLAS_UI_READINESS_BENCHMARK to a compiled probe")
    result = subprocess.run(
        [executable, "--load-smoke", "--workers=1"],
        check=True,
        capture_output=True,
        text=True,
        timeout=60,
    )
    assert "workers=1" in result.stdout.splitlines()[0]
    assert result.stdout.count("stream_load reads=") == 6


@pytest.mark.renderer_probe
def test_renderer_policy_probe_preserves_equal_worker_plans():
    """WARP exact readback checks cover one/four workers without requiring a display."""
    executable = os.environ.get("ATLAS_RENDERER_POLICY_BENCHMARK")
    if not executable:
        pytest.skip("Set ATLAS_RENDERER_POLICY_BENCHMARK to a compiled probe")
    lines = subprocess.run(
        [executable, "--policy-smoke", "--warp"],
        check=True,
        capture_output=True,
        text=True,
        timeout=60,
    ).stdout.splitlines()
    assert "schema=1" in lines[0]
    cases = [fields(line) for line in lines if line.startswith("case ")]
    assert {case["workers"] for case in cases} == {"1", "4"}
    policies = [fields(line) for line in lines if line.startswith("policy ")]
    assert len(policies) == 6
    assert {policy["name"] for policy in policies} == {"serial", "single_task", "chunks"}
    for policy in policies:
        assert float(policy["p50_us"]) > 0
        assert float(policy["p99_us"]) >= float(policy["p50_us"])
        assert int(policy["command_lists"]) > 0
    samples = [fields(line) for line in lines if line.startswith("sample ")]
    assert len(samples) == 2 * 3 * 2
