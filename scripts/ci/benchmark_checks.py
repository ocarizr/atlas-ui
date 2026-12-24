"""Run compiled benchmark contracts after the selected Release targets exist."""

import argparse
import os
import subprocess
import sys
from pathlib import Path

from scripts.ci.suite_evidence import require_cases

# Each required contract has its own marker, executable and minimum set of behaviors.
PROBES = {
    "jobs-benchmark": (
        "jobs_probe",
        "ATLAS_JOBS_BENCHMARK",
        "jobs/Release/atlas_jobs_benchmark.exe",
        {
            "test_range_matrix_checks_outputs_and_releases_records",
            "test_storage_probe_reports_all_topologies_and_dimensions",
            "test_storage_censuses_do_not_depend_on_worker_count",
            *(
                f"test_runner_count_is_bounded_without_losing_work[{policy}]"
                for policy in ("partitions", "cyclic", "claim_1", "claim_8")
            ),
        },
    ),
    "ui-content": (
        "ui_probe",
        "ATLAS_UI_READINESS_BENCHMARK",
        "ui_content/Release/atlas_ui_readiness_benchmark.exe",
        {
            "test_ui_policies_keep_exact_frames_and_record_each_sample",
            "test_streamer_load_is_bounded_verified_and_drained",
            "test_ui_probe_supports_one_worker_without_blocking_cpu_jobs",
        },
    ),
    "renderer-jobs": (
        "renderer_probe",
        "ATLAS_RENDERER_POLICY_BENCHMARK",
        "renderer/Release/atlas_renderer_benchmark.exe",
        {"test_renderer_policy_probe_preserves_equal_worker_plans"},
    ),
}


def main():
    """Bind each selected owner to its own build tree, ignoring ambient executable paths."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("owners", nargs="+", choices=PROBES)
    args = parser.parse_args()
    markers, environment, required = [], os.environ.copy(), set()
    for owner in args.owners:
        marker, variable, relative, tests = PROBES[owner]
        executable = args.build.resolve() / "benchmarks" / relative
        if not executable.is_file():
            raise FileNotFoundError(f"Missing {owner} benchmark: {executable}")
        markers.append(marker)
        environment[variable] = str(executable)
        required.update(tests)
    report = args.build / "benchmark_checks.xml"
    report.unlink(missing_ok=True)
    subprocess.run(
        [sys.executable, "-m", "pytest", "-m", " or ".join(markers), f"--junitxml={report}"],
        check=True,
        env=environment,
        timeout=600,
    )
    require_cases(report, required, strict=True)


if __name__ == "__main__":
    main()
