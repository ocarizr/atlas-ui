"""Merge per-run LLVM profiles and report all selected test executables."""

import json
import os
import re
import subprocess
import tempfile
from pathlib import Path

GROUPS = {
    "libs": "library",
    "apps": "application",
    "tools": "tool",
    "tests": "harness",
    "benchmarks": "benchmark",
}


def added_lines(diff):
    """Map zero-context Git hunks to line numbers in the version under test."""
    changes = {}
    current = None
    for line in diff.splitlines():
        if line.startswith("+++ b/"):
            name = line[6:]
            current = changes.setdefault(name, set()) if name.split("/")[0] in GROUPS else None
        elif current is not None and (match := re.match(r"@@ .*? \+(\d+)(?:,(\d+))? @@", line)):
            start, count = match.groups(default="1")
            current.update(range(int(start), int(start) + int(count)))
    return changes


def changed_coverage(root, diff, lines):
    """Count changed executable lines and branch outcomes without mixing in harness coverage."""
    changes = added_lines(diff)
    report = {}
    entry = None
    for raw in lines:
        line = raw.strip()
        if line.startswith("SF:"):
            path = Path(line[3:])
            name = (
                path.relative_to(root).as_posix() if path.is_relative_to(root) else path.as_posix()
            )
            entry = None
            if changes.get(name):
                entry = report.setdefault(
                    name,
                    {
                        "group": GROUPS[name.split("/")[0]],
                        "lines": [0, 0],
                        "branches": [0, 0],
                    },
                )
        elif entry is not None and line.startswith(("DA:", "BRDA:")):
            key, data = line.split(":", 1)
            fields = data.split(",")
            if int(fields[0]) in changes[name]:
                counts = entry["lines" if key == "DA" else "branches"]
                value = fields[1] if key == "DA" else fields[3]
                counts[0] += int(value != "-" and int(value) > 0)
                counts[1] += 1
    return report


def change_report(command, base):
    """Stream the potentially large LCOV export from temporary storage on the PR runner."""
    diff = subprocess.run(
        ["git", "diff", "--no-renames", "--unified=0", base, "HEAD", "--", *GROUPS],
        capture_output=True,
        text=True,
        encoding="utf-8",
        check=True,
        timeout=120,
    )
    with tempfile.TemporaryFile(mode="w+", encoding="utf-8") as output:
        subprocess.run(
            ["llvm-cov", "export", *command[2:], "-format=lcov", "-skip-functions"],
            stdout=output,
            check=True,
            timeout=300,
        )
        output.seek(0)
        return changed_coverage(Path.cwd(), diff.stdout, output)


def coverage_executables(inventory, build):
    """Select owned native products, including children invoked through a protocol harness."""
    root = build.resolve()
    executables = set()
    for test in inventory["tests"]:
        owned = set()
        command = test.get("command", [])
        cmake = bool(command) and Path(command[0]).stem.lower() == "cmake"
        for argument in command:
            if cmake and argument.startswith("-D"):
                # A CMake script receives its native child paths as variable values.
                _, _, argument = argument.partition("=")
            if not argument.lower().endswith(".exe"):
                continue
            path = Path(argument)
            path = path.resolve() if path.is_absolute() else (root / path).resolve()
            if path.is_relative_to(root):
                owned.add(str(path))
        if not owned:
            raise ValueError("Coverage requires registered owned native test executables")
        executables.update(owned)
    if not executables:
        raise ValueError("Coverage requires registered owned native test executables")
    return sorted(executables)


def collect_coverage(build, configuration, labels, profiles):
    """Merge raw LLVM profiles and write coverage for owned sources in the selected components."""
    files = sorted(profiles.glob("run-*.profraw"))
    if not files:
        raise ValueError("Tests produced no LLVM coverage profiles")
    merged = profiles / "merged.profdata"
    # Basenames plus cwd avoid Windows argument limits and weighted-list parsing of parent commas.
    (profiles / "inputs.txt").write_text(
        "\n".join(path.name for path in files) + "\n", encoding="utf-8"
    )
    subprocess.run(
        ["llvm-profdata", "merge", "-sparse", "--input-files=inputs.txt", "-o", "merged.profdata"],
        cwd=profiles,
        timeout=300,
        check=True,
    )
    inventory = subprocess.run(
        [
            "ctest",
            "--test-dir",
            str(build),
            "-C",
            configuration,
            "-L",
            labels,
            "--show-only=json-v1",
        ],
        check=True,
        capture_output=True,
        timeout=120,
        text=True,
    )
    executables = coverage_executables(json.loads(inventory.stdout), build)
    command = ["llvm-cov", "report", executables[0], f"-instr-profile={merged}"]
    command.extend(f"-object={path}" for path in executables[1:])
    result = subprocess.run(command, check=True, capture_output=True, text=True, timeout=300)
    text = result.stdout
    if base := os.environ.get("ATLAS_COVERAGE_BASE"):
        changes = change_report(command, base)
        text += "\nChanged coverage [covered, total] by source group\n"
        text += json.dumps(changes, indent=2, sort_keys=True) + "\n"
    (profiles / "report.txt").write_text(text, encoding="utf-8")
    print(text)
