"""Validate job instrumentation reports and collect alternating local before/after evidence."""

import argparse
import csv
import hashlib
import io
import json
import statistics
import subprocess
from datetime import datetime, timezone
from pathlib import Path
from tempfile import TemporaryDirectory

from scripts.dev.job_profile_schema import read_study, validate_scopes, validate_trace


def invoke(executable, *arguments):
    """Run a bounded local probe without a shell and preserve its failure diagnostics."""
    try:
        return subprocess.run(
            [str(executable), *arguments],
            check=True,
            capture_output=True,
            text=True,
            encoding="utf-8",
            timeout=60,
        ).stdout
    except subprocess.CalledProcessError as error:
        raise RuntimeError(
            f"{Path(executable).name} failed ({error.returncode}): {error.stderr.strip()}"
        ) from error


def validate_perfetto(text, executable):
    """Verify actual flow import with a caller-supplied Perfetto CLI; never download tools in CI."""
    trace = validate_trace(text)
    expected = sum(event["ph"] == "s" for event in trace["traceEvents"])
    query = "SELECT (SELECT count(*) FROM flow) AS edges, (SELECT coalesce(sum(value), 0) FROM stats WHERE severity = 'error') AS errors"
    with TemporaryDirectory(prefix="atlas-causal-") as directory:
        path = Path(directory) / "trace.json"
        path.write_text(text, encoding="utf-8")
        rows = list(csv.DictReader(io.StringIO(invoke(executable, "-Q", query, str(path)))))
    if len(rows) != 1 or int(rows[0]["edges"]) != expected or int(rows[0]["errors"]):
        raise ValueError("Perfetto lost causal flows or reported import errors")


def check_configuration(before, after, policy=None):
    """Permit one explicitly selected instrumentation axis while retaining other build provenance."""
    if policy not in (None, "jobs_checker", "profiling_compiled"):
        raise ValueError("Unknown instrumentation policy comparison")
    if {k: v for k, v in before.items() if k != policy} != {
        k: v for k, v in after.items() if k != policy
    }:
        raise ValueError("Before/after build provenance differs")


def compare(before, after, runs, destination, machine, policy=None):
    """Alternate executable order and retain raw reports, binary hashes and per-run distributions."""
    destination.mkdir(parents=True, exist_ok=False)
    output = {
        "schema_version": 1,
        "machine": machine,
        "collected_utc": datetime.now(timezone.utc).isoformat(),
        "policy_comparison": policy,
        "runs": [],
        "binaries": {
            name: hashlib.sha256(path.read_bytes()).hexdigest()
            for name, path in (("before", before), ("after", after))
        },
    }
    for index in range(runs):
        measurements = {}
        for name, executable in (
            (("before", before), ("after", after))
            if index % 2 == 0
            else (("after", after), ("before", before))
        ):
            text = invoke(executable)
            if hashlib.sha256(executable.read_bytes()).hexdigest() != output["binaries"][name]:
                raise ValueError("Benchmark executable changed during collection")
            (destination / f"{name}-{index}.xml").write_text(text, encoding="utf-8")
            measurements[name] = read_study(text)
        check_configuration(
            measurements["before"]["configuration"], measurements["after"]["configuration"], policy
        )
        output["runs"].append(measurements)
    output["ratios"] = {}
    for key in output["runs"][0]["before"]["cases"]:
        output["ratios"][key] = {}
        for percentile in (50, 95, 99):
            field = f"p{percentile}_ns"
            ratios = [
                run["after"]["cases"][key]["elapsed"][field]
                / run["before"]["cases"][key]["elapsed"][field]
                for run in output["runs"]
            ]
            output["ratios"][key][field] = {
                "median_after_over_before": statistics.median(ratios),
                "min": min(ratios),
                "max": max(ratios),
            }
    (destination / "comparison.json").write_text(json.dumps(output, indent=2), encoding="utf-8")


def main():
    """Validate smoke schemas in CI or collect manual comparisons without universal thresholds."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--validate", type=Path)
    parser.add_argument("--before", type=Path)
    parser.add_argument("--after", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--machine")
    parser.add_argument("--runs", type=int, default=7)
    parser.add_argument("--policy-comparison", choices=("jobs_checker", "profiling_compiled"))
    parser.add_argument(
        "--trace-processor",
        type=Path,
        help="optional Perfetto CLI for actual flow import during --validate",
    )
    args = parser.parse_args()
    if args.validate:
        read_study(invoke(args.validate.resolve(), "--smoke"))
        validate_scopes(invoke(args.validate.resolve(), "--scopes-smoke"))
        allocation = invoke(args.validate.resolve(), "--allocation-paths")
        if '<job_allocation_paths schema_version="1" operations="64">' not in allocation:
            raise ValueError("Missing allocation path evidence")
        trace_text = invoke(args.validate.resolve(), "--trace")
        trace = validate_trace(trace_text)
        categories = {event["cat"] for event in trace["traceEvents"]}
        if not {"jobs.dependency", "jobs.spawn", "jobs.join"} <= categories:
            raise ValueError("Known causal workload omitted dependency/spawn/join evidence")
        if args.trace_processor:
            validate_perfetto(trace_text, args.trace_processor.resolve())
        validate_trace(invoke(args.validate.resolve(), "--workload-trace"))
        print("Validated overhead matrix and causal trace schema; no wall-time thresholds applied.")
    elif args.before and args.after and args.output and args.machine and 3 <= args.runs <= 100:
        compare(
            args.before.resolve(),
            args.after.resolve(),
            args.runs,
            args.output,
            args.machine,
            args.policy_comparison,
        )
    else:
        parser.error(
            "use --validate EXE or --before EXE --after EXE --output DIR --machine LABEL [--runs 3..100]"
        )


if __name__ == "__main__":
    main()
