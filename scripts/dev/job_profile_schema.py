"""Strict parsing of scheduler overhead and causal-trace evidence."""

import itertools
import json
import math
import xml.etree.ElementTree as ET

MODES = (
    "log-async",
    "none",
    "observer",
    "capture-disabled",
    "log-filtered",
    "log-enabled",
    "capture-complete",
    "capture-saturated",
    "native",
    "scheduler",
)


def distribution(values, *, allow_zero=False):
    """Retain all samples and use nearest-rank percentiles without a wall-time pass threshold."""
    values = sorted(values)
    if not values or any(
        not math.isfinite(value) or value < 0 or (value == 0 and not allow_zero) for value in values
    ):
        raise ValueError("Measurements need positive finite wall samples")
    return {
        **{f"p{p}_ns": values[math.ceil(len(values) * p / 100) - 1] for p in (50, 95, 99)},
        "batches_per_second": len(values) * 1e9 / sum(values) if sum(values) else None,
        "samples": len(values),
    }


def integer(node, name):
    """Require present nonnegative integer observations rather than silently inventing zeroes."""
    value = node.attrib.get(name, "")
    if not value.isascii() or not value.isdecimal():
        raise ValueError(f"Invalid or missing {node.tag}.{name}")
    return int(value)


def sample_timings(case, sample_count):
    """Check retained intervals before reducing a case to distributions."""
    samples = case.findall("sample")
    if len(samples) != sample_count:
        raise ValueError("Raw sample count differs from report provenance")
    elapsed = [integer(sample, "elapsed_ns") for sample in samples]
    submission = [integer(sample, "submission_ns") for sample in samples]
    if any(submit > end for submit, end in zip(submission, elapsed, strict=True)):
        raise ValueError("Submission exceeds end-to-end interval")
    return distribution(elapsed), distribution(submission)


def allocation_census(case, mode, compiled, tasks):
    """Validate untimed producer accounting against the selected instrumentation mode."""
    census = case.find("census")
    if census is None:
        raise ValueError("Missing untimed allocation census")
    required = (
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
    counts = {name: integer(census, name) for name in dict.fromkeys((*required, *census.attrib))}
    if counts["capture_errors"]:
        raise ValueError("Capture errors invalidate overhead evidence")
    if any(
        counts[name] for name in ("log_dropped", "log_errors", "native_dropped", "native_pending")
    ):
        raise ValueError("Logging or native capture lost workload evidence")
    active_capture = compiled and mode in ("capture-complete", "capture-saturated")
    if not active_capture and (counts["capture_events"] or counts["capture_dropped"]):
        raise ValueError("Disabled capture retained events or loss")
    if (
        active_capture
        and mode == "capture-complete"
        and (counts["capture_events"] != 2 * tasks or counts["capture_dropped"])
    ):
        raise ValueError("Complete capture lost events")
    if (
        active_capture
        and mode == "capture-saturated"
        and (counts["capture_events"] != 8 or counts["capture_dropped"] != 2 * tasks - 8)
    ):
        raise ValueError("Saturated capture did not expose exact loss")
    return counts


def stage_histograms(case):
    """Preserve every stage and check the corresponding bucket totals."""
    metrics = case.findall("metric")
    if len(metrics) != 10 or {integer(metric, "index") for metric in metrics} != set(range(10)):
        raise ValueError("Missing scheduler stage histogram")
    histograms = []
    for metric in metrics:
        buckets = metric.findall("bucket")
        counts = [integer(bucket, "count") for bucket in buckets]
        if (
            len(buckets) != 64
            or {integer(bucket, "index") for bucket in buckets} != set(range(64))
            or sum(counts) != integer(metric, "count")
        ):
            raise ValueError("Invalid histogram accounting")
        if integer(metric, "max_ns") > integer(metric, "total_ns"):
            raise ValueError("Histogram maximum exceeds its total")
        histograms.append({**metric.attrib, "buckets": counts})
    return histograms


def read_study(text):
    """Check matrix completeness, raw measurements, histogram accounting and instrumentation loss."""
    root = ET.fromstring(text)
    if root.tag != "job_overhead_study" or root.get("schema_version") != "1":
        raise ValueError("Expected overhead study schema version 1")
    expected = set(itertools.product(MODES, (1, 4), (1, 4), (0, 128)))
    cases = {}
    compiled = integer(root, "profiling_compiled")
    if compiled not in (0, 1) or integer(root, "jobs_checker") not in (0, 1):
        raise ValueError("Invalid instrumentation build policy")
    for case in root.findall("case"):
        mode = case.get("mode")
        workers, producers, rounds = (
            integer(case, name) for name in ("workers", "producers", "rounds")
        )
        identity = (mode, workers, producers, rounds)
        if identity not in expected:
            raise ValueError("Unexpected or duplicate matrix case")
        expected.remove(identity)
        tasks = integer(case, "tasks")
        if tasks != 64 * producers:
            raise ValueError("Matrix case changed useful task count")
        elapsed, submission = sample_timings(case, integer(root, "samples"))
        key = f"{mode}/w{workers}/p{producers}/r{rounds}"
        cases[key] = {
            "elapsed": elapsed,
            "submission": submission,
            "census": allocation_census(case, mode, compiled, tasks),
            "histograms": stage_histograms(case),
        }
    if expected:
        raise ValueError("Incomplete overhead matrix")
    return {"configuration": root.attrib, "cases": cases}


def validate_scopes(text):
    """Check disabled producer allocation invariants without imposing a timing threshold."""
    root = ET.fromstring(text)
    if root.tag != "job_scope_study" or root.get("schema_version") != "1":
        raise ValueError("Expected scope study schema version 1")
    groups = {}
    for sample in root.findall("sample"):
        key = (integer(sample, "borrowed"), integer(sample, "enabled"))
        if key not in {(0, 0), (0, 1), (1, 0), (1, 1)}:
            raise ValueError("Unexpected scope study policy")
        groups.setdefault(key, []).append(integer(sample, "elapsed_ns"))
        if key[1] == 0 and (integer(sample, "calls") or integer(sample, "requested_bytes")):
            raise ValueError("Disabled scope allocated label/capture storage")
    if set(groups) != {(0, 0), (0, 1), (1, 0), (1, 1)} or any(
        len(values) != 21 for values in groups.values()
    ):
        raise ValueError("Incomplete scope study")
    return {str(key): distribution(values, allow_zero=True) for key, values in groups.items()}


def validate_trace(text):
    """Demand paired chronological causal edges and explicit per-runtime capture-loss metadata."""
    trace = json.loads(text)
    metadata = trace["metadata"]
    if metadata["missing_edges"] != 0 or not metadata["captures"]:
        raise ValueError("Incomplete causal graph")
    identities = set()
    for capture in metadata["captures"]:
        if (
            not capture["runtime_id"]
            or capture["runtime_id"] in identities
            or capture["pending"]
            or capture["dropped"]
        ):
            raise ValueError("Incomplete or duplicated causal capture")
        identities.add(capture["runtime_id"])
    flows = {}
    anchors = set()

    def endpoint_key(event):
        """Identify an exact logical endpoint without confusing equal timestamps across tasks."""
        args = event.get("args", {})
        return (
            event.get("pid"),
            event.get("tid"),
            event["ts"],
            args.get("runtime_id"),
            args.get("task_id"),
        )

    for event in trace["traceEvents"]:
        if not math.isfinite(event["ts"]) or event["ts"] < 0:
            raise ValueError("Invalid causal timestamp")
        if event.get("cat") == "jobs.causal.endpoint" and event["ph"] == "i":
            anchors.add(endpoint_key(event))
        if event["ph"] in ("s", "f"):
            if type(event["id"]) is not int or event["id"] <= 0:
                raise ValueError("Invalid causal flow identity")
            pair = flows.setdefault(event["id"], {})
            if event["ph"] in pair:
                raise ValueError("Duplicated causal flow endpoint")
            pair[event["ph"]] = event
    for pair in flows.values():
        if set(pair) != {"s", "f"}:
            raise ValueError("Unpaired causal flow")
        if pair["s"]["ts"] > pair["f"]["ts"]:
            raise ValueError("Causal flow runs backward")
        if pair["f"].get("bp") != "e" or any(
            endpoint_key(event) not in anchors for event in pair.values()
        ):
            raise ValueError("Missing causal endpoint binding")
    return trace
