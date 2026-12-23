"""Summarize the recorded local consumer policy goals; never certify scheduler acceptance."""

import argparse
import json
import math
import statistics
from pathlib import Path

UI_CASES = {
    "idle_menu",
    "idle_preview",
    "resize_preview",
    "shape_glow",
    "clipped_drawer",
    "layout_reflow",
}
NATIVE_CASES = {f"w{w}/d{d}/p{p}" for w in (1, 4) for d, p in ((64, 1), (4096, 1), (16384, 8))}
NATIVE_HEADER_FIELDS = {"schema", "samples", "stream_load", "adapter", "compiler"}


def fields(line, number=1, *, native_header=False):
    """Keep the original line for provenance and reject ambiguous field values."""
    data = {}
    for word in line.split():
        key, separator, value = word.partition("=")
        # Adapter names are unquoted until the next schema field, and may contain '='.
        if (
            native_header
            and "adapter" in data
            and "compiler" not in data
            and key not in NATIVE_HEADER_FIELDS
        ):
            continue
        if separator:
            if key in data:
                raise ValueError(f"Duplicate field {key} on line {number}")
            data[key] = value
    return data


def percentiles(samples):
    """Compute nearest-rank tails from retained samples rather than rounded summaries."""
    ordered = sorted(samples)
    return {f"p{q}": ordered[math.ceil(len(ordered) * q / 100) - 1] for q in (50, 95, 99)}


def validate_header(header, native):
    """Require primary timing provenance from the matching producer."""
    if header.get("schema") != ("1" if native else "2"):
        raise ValueError("Unsupported consumer schema")
    if header.get("samples") != "100":
        raise ValueError("Primary comparisons require 100 retained samples")
    if header.get("stream_load") not in {"0", "1"}:
        raise ValueError("Expected stream_load=0 or stream_load=1 on line 1")
    if not native and any(
        header.get(key) != "0" for key in ("profiling_compiled", "capture_enabled", "jobs_checker")
    ):
        raise ValueError("Primary UI timing requires disabled instrumentation")
    if not native and (
        header.get("config") != "Release" or header.get("workers") not in {"1", "4"}
    ):
        raise ValueError("Unsupported primary UI configuration")


def parse_cases(lines, native, policies):
    """Accumulate per-case observations, checking each record at its source."""
    cases = {}
    case = None
    for number, line in enumerate(lines, start=2):
        data = fields(line, number)
        if "stream_load" in data:
            raise ValueError(f"Unexpected stream_load outside header on line {number}")
        if (native and line.startswith("case ")) or (not native and " nodes=" in line):
            if native and not {"workers", "draws", "passes"} <= data.keys():
                raise ValueError("Missing native case dimensions")
            name = (
                f"w{data['workers']}/d{data['draws']}/p{data['passes']}"
                if native
                else line.split()[0]
            )
            if not native and data["nodes"] != ("27" if name == "idle_menu" else "2329"):
                raise ValueError("UI workload dimensions differ")
            if name in cases:
                raise ValueError("Duplicate consumer case")
            case = {"samples": {}, "memory": {}, "lists": {}}
            cases[name] = case
        elif line.startswith("sample "):
            if (
                case is None
                or data.get("policy") not in policies
                or not {"index", "us"} <= data.keys()
            ):
                raise ValueError("Sample has no valid case/policy")
            samples = case["samples"].setdefault(data["policy"], {})
            index, elapsed = int(data["index"]), float(data["us"])
            if index in samples:
                raise ValueError("Duplicate sample indices")
            if not math.isfinite(elapsed) or elapsed <= 0:
                raise ValueError("Sample must be finite and positive")
            samples[index] = elapsed
        elif native and line.startswith("policy "):
            if case is None or data.get("name") not in policies or "command_lists" not in data:
                raise ValueError("Invalid native policy")
            if data["name"] in case["lists"]:
                raise ValueError("Duplicate native policy")
            case["lists"][data["name"]] = int(data["command_lists"])
        elif not native and " pmr_peak=" in line:
            if case is None or line.split()[0] not in policies:
                raise ValueError("Invalid memory census policy")
            peak = int(data["pmr_peak"])
            if peak < 0 or line.split()[0] in case["memory"]:
                raise ValueError("Invalid memory census")
            case["memory"][line.split()[0]] = peak
    return cases


def validate_cases(cases, native, policies):
    """Require a complete case matrix before computing any percentiles."""
    if cases.keys() != (NATIVE_CASES if native else UI_CASES):
        raise ValueError("Incomplete consumer case matrix")
    for case in cases.values():
        if case["samples"].keys() != policies or any(
            sample.keys() != set(range(100)) for sample in case["samples"].values()
        ):
            raise ValueError("Incomplete sample indices")
        if native:
            if (
                case["lists"].keys() != policies
                or min(case["lists"].values()) <= 0
                or case["lists"]["single_task"] != case["lists"]["chunks"]
            ):
                raise ValueError("Worker command-list plans differ")
        elif case["memory"].keys() != policies:
            raise ValueError("Incomplete memory census")


def read_consumer(text, native=False):
    """Reject smoke, incomplete and malformed reports before interpreting timing goals."""
    lines = text.splitlines()
    if not lines:
        raise ValueError("Missing report header")
    validate_header(fields(lines[0], native_header=native), native)
    policies = {"serial", "single_task", "chunks" if native else "candidate"}
    cases = parse_cases(lines[1:], native, policies)
    validate_cases(cases, native, policies)
    for case in cases.values():
        case["tails"] = {
            policy: percentiles(samples.values()) for policy, samples in case["samples"].items()
        }
    return {"configuration": lines[0], "native": native, "cases": cases}


def summarize(reports):
    """Keep paired run-level ratios and every absolute limit violation visible."""
    if len(reports) < 3:
        raise ValueError("At least three repeated processes are required")
    if any(
        (report["configuration"], report["native"])
        != (reports[0]["configuration"], reports[0]["native"])
        for report in reports
    ):
        raise ValueError("Consumer configuration differs")
    native = reports[0]["native"]
    if not native and fields(reports[0]["configuration"])["workers"] != "4":
        raise ValueError("The recorded relative goals require four workers")
    baseline, candidate = ("single_task", "chunks") if native else ("candidate", "single_task")
    selected = ("w4/d16384/p8",) if native else ("resize_preview", "layout_reflow")
    result = {
        "scope": "consumer_policy_timing_only",
        "runs": len(reports),
        "configuration": reports[0]["configuration"],
        "cases": {},
        "absolute_failures": [],
    }
    for name in selected:
        ratios = {}
        for percentile in ("p50", "p95", "p99"):
            values = [
                report["cases"][name]["tails"][candidate][percentile]
                / report["cases"][name]["tails"][baseline][percentile]
                for report in reports
            ]
            ratios[percentile] = {
                "median": statistics.median(values),
                "minimum": min(values),
                "maximum": max(values),
            }
        passed = all(ratios[q]["median"] <= 0.9 for q in ("p50", "p95"))
        if not native:
            passed = passed and ratios["p99"]["median"] <= 1.1
        result["cases"][name] = {"ratios": ratios, "relative_goals_met": passed}
    if not native:
        for run, report in enumerate(reports):
            for name in ("idle_menu", "resize_preview", "layout_reflow"):
                case = report["cases"][name]
                for policy, tails in case["tails"].items():
                    if tails["p95"] > (25 if name == "idle_menu" else 2500):
                        result["absolute_failures"].append(f"run {run} {name}/{policy}: P95")
                    if name != "idle_menu" and case["memory"][policy] > 5 * 1024 * 1024:
                        result["absolute_failures"].append(f"run {run} {name}/{policy}: PMR")
    result["goals_met"] = (
        all(case["relative_goals_met"] for case in result["cases"].values())
        and not result["absolute_failures"]
    )
    return result


def main():
    """Print a local arithmetic report; ordinary CI tests schema/correctness with fixed data."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--native", action="store_true", help="Read renderer policy schema 1")
    parser.add_argument(
        "reports", nargs="+", type=Path, help="Same-load reports from repeated runs"
    )
    args = parser.parse_args()
    reports = [
        read_consumer(path.read_text(encoding="utf-8"), args.native) for path in args.reports
    ]
    print(json.dumps(summarize(reports), indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
