"""Check local consumer goals from raw samples without CI wall-time assertions."""

import json
import subprocess
import sys

import pytest

from scripts.dev.job_consumer_budget import read_consumer, summarize


@pytest.fixture
def ui_text():
    """Build deterministic schema-2 data with all retained samples and allocation censuses."""
    lines = [
        "compiler=test config=Release samples=100 workers=4 schema=2 stream_load=0 "
        "profiling_compiled=0 capture_enabled=0 jobs_checker=0"
    ]
    for name in (
        "idle_menu",
        "idle_preview",
        "resize_preview",
        "shape_glow",
        "clipped_drawer",
        "layout_reflow",
    ):
        lines.append(f"{name} nodes={27 if name == 'idle_menu' else 2329}")
        for policy, scale in (("serial", 1), ("candidate", 2), ("single_task", 1.5)):
            for index in range(100):
                lines.append(f"sample policy={policy} index={index} us={scale * (1 + index / 100)}")
            lines.append(f"{policy} pmr_peak=1024 cpp_requests=1 cpp_bytes=32")
    return "\n".join(lines)


def test_goals_use_paired_raw_percentiles_and_keep_each_run(ui_text):
    """A verified 25% policy improvement meets the timing goals, without certifying issue closure."""
    report = read_consumer(ui_text)
    result = summarize([report, report, report])
    assert result["scope"] == "consumer_policy_timing_only"
    assert result["goals_met"]
    assert result["runs"] == 3
    assert result["cases"]["resize_preview"]["ratios"]["p95"] == pytest.approx(
        {"median": 0.75, "minimum": 0.75, "maximum": 0.75}
    )


@pytest.mark.parametrize(
    ("before", "after", "diagnostic"),
    [
        ("schema=2", "schema=3", "schema"),
        ("samples=100", "samples=3", "100"),
        ("profiling_compiled=0", "profiling_compiled=1", "instrumentation"),
        ("jobs_checker=0", "jobs_checker=1", "instrumentation"),
        ("index=99", "index=98", "indices"),
        ("us=1.0", "us=nan", "finite"),
        ("pmr_peak=1024", "pmr_peak=-1", "memory"),
        ("sample policy=serial index=99 us=1.99", "", "indices"),
    ],
    ids=["schema", "smoke", "profile", "checker", "duplicate", "nan", "memory", "truncated"],
)
def test_invalid_primary_reports_are_rejected(ui_text, before, after, diagnostic):
    """Incomplete, instrumented or malformed inputs cannot produce an acceptance result."""
    with pytest.raises(ValueError, match=diagnostic):
        read_consumer(ui_text.replace(before, after))


@pytest.mark.parametrize(
    ("field", "prefix", "line"),
    [
        ("schema=2", "schema=3", 1),
        ("nodes=27", "nodes=1", 2),
        ("us=1.0", "us=nan", 3),
        ("policy=serial", "policy=serial", 3),
        ("pmr_peak=1024", "pmr_peak=-2", 103),
    ],
    ids=["schema", "dimensions", "elapsed", "identical-policy", "memory"],
)
def test_duplicate_fields_identify_the_key_and_line(ui_text, field, prefix, line):
    """A later value must never mask contradictory evidence on the same line."""
    key = field.partition("=")[0]
    with pytest.raises(ValueError, match=rf"Duplicate field {key} on line {line}\b"):
        read_consumer(ui_text.replace(field, f"{prefix} {field}", 1))


@pytest.mark.parametrize("native", [False, True], ids=["ui", "renderer"])
@pytest.mark.parametrize(
    "load", ["", "stream_load=2", "stream_load=true"], ids=["absent", "two", "word"]
)
def test_load_must_be_explicit_and_binary(ui_text, native_text, native, load):
    """Both producers emit either quiet (0) or loaded (1) runs."""
    text = native_text if native else ui_text
    with pytest.raises(ValueError, match="stream_load"):
        read_consumer(text.replace("stream_load=0", load), native)


def test_incomplete_repetitions_do_not_establish_goals(ui_text):
    """One process cannot stand in for the planned repeated comparison."""
    with pytest.raises(ValueError, match="three"):
        summarize([read_consumer(ui_text)])


def test_mixed_load_provenance_is_rejected(ui_text):
    """Quiet and loaded processes must retain independent ratios."""
    quiet = read_consumer(ui_text)
    loaded = read_consumer(ui_text.replace("stream_load=0", "stream_load=1"))
    with pytest.raises(ValueError, match="configuration"):
        summarize([quiet, quiet, loaded])


@pytest.mark.parametrize("native", [False, True], ids=["ui", "renderer"])
def test_spliced_reports_cannot_change_load_mid_matrix(ui_text, native_text, native):
    """A header between cases must not be silently skipped as a status line."""
    text = native_text if native else ui_text
    header = text.splitlines()[0].replace("stream_load=0", "stream_load=1")
    marker = "case draws=4096" if native else "idle_preview nodes="
    with pytest.raises(ValueError, match="stream_load.*line"):
        read_consumer(text.replace(marker, f"{header}\n{marker}", 1), native)


def test_one_absolute_limit_failure_is_not_erased_by_a_median(ui_text):
    """The dense PMR limit applies to every process, independently of ratio improvement."""
    normal = read_consumer(ui_text)
    excessive = read_consumer(ui_text.replace("pmr_peak=1024", "pmr_peak=5242881"))
    result = summarize([normal, normal, excessive])
    assert not result["goals_met"]
    assert result["absolute_failures"]


def test_unmet_relative_goal_is_reported_without_a_wall_time_test(ui_text):
    """The checker reports a failed local goal; pytest only checks deterministic arithmetic."""
    report = read_consumer(
        ui_text.replace("policy=single_task", "policy=temporary")
        .replace("policy=candidate", "policy=single_task")
        .replace("policy=temporary", "policy=candidate")
    )
    assert not summarize([report, report, report])["goals_met"]


@pytest.fixture
def native_text():
    """Native policy reports preserve identical command-list plans for the two worker paths."""
    lines = ["renderer_range_policy schema=1 samples=100 stream_load=0 adapter=test compiler=test"]
    for workers in (1, 4):
        for draws, passes in ((64, 1), (4096, 1), (16384, 8)):
            lines.append(f"case draws={draws} passes={passes} workers={workers}")
            for policy, scale in (("serial", 1), ("single_task", 2), ("chunks", 1.5)):
                lists = 1 if policy == "serial" else 4
                lines.append(f"policy name={policy} command_lists={lists}")
                for index in range(100):
                    lines.append(
                        f"sample policy={policy} index={index} us={scale * (1 + index / 100)}"
                    )
    return "\n".join(lines)


def test_native_large_case_policy_goals_use_equal_worker_plans(native_text):
    """The serial plan remains a control and cannot supply a worker-policy speedup."""
    report = read_consumer(native_text, native=True)
    assert summarize([report, report, report])["goals_met"]
    with pytest.raises(ValueError, match="command-list"):
        read_consumer(
            native_text.replace("name=chunks command_lists=4", "name=chunks command_lists=5"),
            native=True,
        )


def test_native_adapter_identity_remains_free_text(native_text):
    """Keep the producer's full adapter identity in provenance, including spaces and equals."""
    text = native_text.replace("adapter=test", "adapter=Test GPU tier=1 rev=2 / rev=3")
    report = read_consumer(text, native=True)
    assert report["configuration"] == text.splitlines()[0]
    with pytest.raises(ValueError, match="configuration"):
        summarize([report, report, read_consumer(text.replace("tier=1", "tier=2"), native=True)])


def test_native_duplicate_list_count_is_rejected(native_text):
    """A command-list mismatch cannot be hidden by an appended count."""
    with pytest.raises(ValueError, match="Duplicate field command_lists on line 3"):
        read_consumer(
            native_text.replace("command_lists=1", "command_lists=0 command_lists=1", 1), True
        )


def test_single_worker_control_cannot_claim_the_four_worker_goal(ui_text):
    """The measured improvement target is scoped to four workers."""
    report = read_consumer(ui_text.replace("workers=4", "workers=1"))
    with pytest.raises(ValueError, match="four workers"):
        summarize([report, report, report])


def test_cli_reads_explicit_paths_and_emits_finite_json(ui_text, tmp_path):
    """The documented command evaluates three isolated files without changing them."""
    paths = [tmp_path / f"run_{index}.txt" for index in range(3)]
    for path in paths:
        path.write_text(ui_text, encoding="utf-8")
    result = subprocess.run(
        [sys.executable, "-m", "scripts.dev.job_consumer_budget", *map(str, paths)],
        check=True,
        capture_output=True,
        text=True,
        timeout=10,
    )
    assert json.loads(result.stdout)["goals_met"]
    assert all(path.read_text(encoding="utf-8") == ui_text for path in paths)
