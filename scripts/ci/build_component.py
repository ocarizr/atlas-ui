"""Build selected named targets once per profile and run their CTest labels."""

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path, PureWindowsPath

from scripts.ci.benchmark_checks import PROBES
from scripts.ci.config import read_yaml
from scripts.ci.configure import configure_command
from scripts.ci.coverage import collect_coverage
from scripts.ci.owned_products import validate_products, write_product
from scripts.ci.parallel_plan import functional_targets, plan_components, release_probes
from scripts.ci.prepared_dependencies import prepared_environment
from scripts.ci.processes import stream
from scripts.ci.suite_evidence import require_cases, required_cases

SHARING_ERROR = "The process cannot access the file because it is being used by another process."


def main():
    """Validate CLI inputs and execute one component build without recompiling its imported inputs."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--component", required=True, nargs="+")
    parser.add_argument(
        "--build-only", nargs="*", default=[], help="PR parents analyzed separately"
    )
    parser.add_argument("--configure", required=True)
    parser.add_argument("--configuration", required=True)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--export-products", action="store_true")
    mode.add_argument("--pr", action="store_true", help="Batch functional validation by profile")
    args = parser.parse_args()
    if args.export_products and len(args.component) != 1:
        raise ValueError("A compiled product must represent exactly one component")
    config = read_yaml(".ci/components.yaml")
    targets, labels = selected_inputs(args, config)
    environment = os.environ.copy()
    environment["ATLAS_BUILD_CONFIGURATION"] = args.configuration
    with prepared_environment(environment, config, args.component + args.build_only) as environment:
        execute_build(args, config, targets, labels, environment)


def selected_inputs(args, config):
    """Resolve target and label sets and reject malformed requests before any build."""
    profiles = config["profiles"]
    if args.pr:
        profiles = profiles + [
            item
            for item in config.get("pr_targeted_profiles", [])
            if args.component == [item["component"]]
        ]
    profile = next(
        (
            item
            for item in profiles
            if item["configure"] == args.configure and item["configuration"] == args.configuration
        ),
        None,
    )
    if profile is None:
        raise ValueError("Unknown validation profile")
    if args.build_only:
        owners = set(args.component)
        parents = set(plan_components(config, owners)["components"]) - owners
        if not args.pr or not set(args.build_only) <= parents:
            raise ValueError("Build-only components must be PR prerequisites")
    if set(args.component).intersection(profile.get("exclude_components", [])):
        raise ValueError("Selected component is excluded by this profile")
    selected = [config["components"][name] for name in args.component]
    if any(not item["build_targets"] or not item["test_labels"] for item in selected):
        raise ValueError("Every selected component needs build targets and test labels")
    target_lists = [
        functional_targets(item, profile) if args.pr else item["build_targets"] for item in selected
    ]
    targets = sorted({target for items in target_lists for target in items})
    labels = sorted({label for item in selected for label in item["test_labels"]})
    if not targets or not labels:
        raise ValueError("Real build_targets and test_labels are required")
    return targets, labels


def deployment_denied(diagnostics):
    """Recognize one MSBuild post-build denial, excluding other commands and projects."""
    if not diagnostics or diagnostics[0] != "Access is denied.":
        return False
    commands = []
    projects = set()
    for line in diagnostics[1:]:
        match = re.search(r": error MSB3075: (.*) \[(.+\.vcxproj)\]$", line)
        if not match:
            return False
        commands.append(match[1])
        projects.add(match[2])
    if len(projects) != 1 or len(commands) < 3:
        return False
    if commands[0] != 'The command "setlocal' or not commands[-1].startswith(
        ':VCEnd" exited with code 5.'
    ):
        return False
    # MSBuild repeats the error prefix for every line of CMake's batch wrapper.
    if not re.fullmatch(
        r'(?i)"?(?:[^&|]*[\\/])?vcpkg\.exe"? z-applocal '
        r'--target-binary="?[^&|]+\.exe"? --installed-bin-dir=[^&|]+',
        commands[1],
    ):
        return False
    return all(
        line.startswith(("if %errorlevel%", ":cm", "endlocal & call :cm", "exit /b "))
        for line in commands[2:-1]
    )


def portable_denied(diagnostics):
    """Match a single Ninja executable link ending in deployment of that same output."""
    if len(diagnostics) != 3 or diagnostics[-1] != "Access is denied.":
        return False
    failure, command, _ = diagnostics
    if not failure.startswith("FAILED: "):
        return False
    steps = command.split(" && ")
    if (
        len(steps) != 4
        or not steps[0].endswith('cmd.exe /C "cd .')
        or " -E vs_link_exe " not in steps[1]
        or 'cmd.exe /C "cd /D ' not in steps[2]
        or any("&" in step or "|" in step for step in steps)
    ):
        return False
    match = re.fullmatch(
        r"(?i)(?:[^&|]*[\\/])?vcpkg\.exe z-applocal "
        r'--target-binary=([^&|]+\.exe) --installed-bin-dir=[^&|]+""',
        steps[-1],
    )
    output = PureWindowsPath(failure.removeprefix("FAILED: "))
    return bool(match and output.suffix == ".exe" and PureWindowsPath(match[1]).match(str(output)))


def coverage_locked(diagnostics):
    """Require exactly one Ninja failure and a sharing violation after the executable."""
    failures = [line for line in diagnostics if line.startswith("FAILED:")]
    if len(failures) != 1 or not failures[0].lower().endswith(".exe"):
        return False
    return SHARING_ERROR in diagnostics[diagnostics.index(failures[0]) + 1 :]


def build_with_retry(command, environment, *, retryable):
    """Stream the build and retry only one recognized Windows output failure."""
    for attempt in range(2):
        diagnostics = []

        def consume(line):
            """Retain only the diagnostic lines needed for retry classification."""
            print(line, end="", flush=True)
            message = line.strip()
            if (
                message in {SHARING_ERROR, "Access is denied."}
                or line.startswith("FAILED:")
                or (
                    retryable is portable_denied
                    and diagnostics
                    and diagnostics[-1].startswith("FAILED:")
                )
                or re.search(r"\berror\b", line, re.I)
            ):
                diagnostics.append(message)

        status = stream(command, consume, env=environment, timeout=100 * 60)
        if status == 0:
            return
        if attempt or not retryable(diagnostics):
            raise subprocess.CalledProcessError(status, command)
        cause = (
            "Windows locked a coverage build output"
            if retryable is coverage_locked
            else "Windows denied access during a build with vcpkg DLL deployment"
        )
        print(f"{cause}. Retrying once serially.", flush=True)
        environment = dict(environment, CMAKE_BUILD_PARALLEL_LEVEL="1")


def execute_build(args, config, targets, labels, environment):
    """Configure one component, build its required targets, test its labels and export provenance."""
    build = Path("build") / args.configure
    if environment.get("ATLAS_CI_ARTIFACTS") == "1":
        plan = plan_components(config, set(args.component))
        parents = sorted(set(plan["components"]) - set(args.component) - set(args.build_only))
        validate_products(
            environment.get("ATLAS_OWNED_ROOT", "build/owned"),
            parents,
            args.configure,
            args.configuration,
            environment["GITHUB_SHA"],
            environment["GITHUB_RUN_ID"],
        )
    configure, targets = build_commands(args, config, environment, targets)
    run_build(args, build, configure, targets, environment)
    test_products(args, build, labels, environment)
    if args.export_products:
        export_product(args, build, environment)


def build_commands(args, config, environment, targets):
    """Keep PR aggregate targets aligned with all registered CTest executables."""
    configure = configure_command(
        args.configure,
        version=environment.get("ATLAS_BUILD_VERSION"),
        components=args.component,
        environment=environment,
        pr=args.pr,
    )
    if args.pr:
        configure.append("-DATLAS_BUILD_ONLY=" + ";".join(args.build_only))
        benchmarks = "ON" if release_probes(vars(args)) else "OFF"
        configure.extend(
            [
                f"-DATLAS_BUILD_BENCHMARKS={benchmarks}",
                "-DATLAS_VALIDATION_TARGETS=" + ";".join(targets),
            ]
        )
        targets = [config["pr_build_target"]]
    return configure, targets


def run_build(args, build, configure, targets, environment):
    """Configure, check the effective C++ inventory and build selected products."""
    subprocess.run(configure, check=True, env=environment, timeout=600)
    subprocess.run(
        [sys.executable, "-m", "scripts.ci.cpp_inventory", str(build), args.configuration],
        check=True,
        env=environment,
        timeout=180,
    )
    command = ["cmake", "--build", str(build), "--config", args.configuration, "--target", *targets]
    if args.configure == "windows-coverage":
        build_with_retry(command, environment, retryable=coverage_locked)
    elif args.pr and args.configure == "windows-portable":
        build_with_retry(command, environment, retryable=portable_denied)
    elif args.pr and args.configure in {"windows-msvc", "windows-asan", "windows-analysis"}:
        build_with_retry(command, environment, retryable=deployment_denied)
    else:
        subprocess.run(command, check=True, env=environment, timeout=100 * 60)


def test_products(args, build, labels, environment):
    """Exercise compiled contracts only after functional validation succeeds."""
    coverage = args.configure == "windows-coverage"
    profiles = build / "coverage"
    compatibility = profiles / "compatibility"
    if coverage:
        for directory in (profiles, compatibility):
            (directory / "report.txt").unlink(missing_ok=True)
    smoke = [label for label in labels if label.startswith("compatibility-")]
    behavior = [label for label in labels if label not in smoke]
    run_suites(args, build, smoke, compatibility, environment, separate=True)
    run_suites(args, build, behavior, profiles, environment, separate=args.pr or bool(smoke))
    owners = sorted(PROBES.keys() & set(args.component))
    if owners and release_probes(vars(args)):
        subprocess.run(
            [sys.executable, "-m", "scripts.ci.benchmark_checks", str(build), *owners],
            check=True,
            env=environment,
            timeout=660,
        )


def export_product(args, build, environment):
    """Export a validated component with current-run provenance."""
    component = args.component[0]
    destination = Path(environment.get("ATLAS_PRODUCTS_ROOT", "build/products")) / component
    subprocess.run(
        [
            "cmake",
            "--install",
            str(build),
            "--config",
            args.configuration,
            "--prefix",
            str(destination.resolve()),
        ],
        check=True,
        env=environment,
        timeout=300,
    )
    write_product(
        destination,
        component,
        args.configure,
        args.configuration,
        environment["GITHUB_SHA"],
        environment["GITHUB_RUN_ID"],
    )


def run_suites(args, build, labels, profiles, environment, *, separate):
    """Keep discovery, profiles and reports independent even for shared executables."""
    if not labels:
        return
    if args.configure == "windows-coverage":
        profiles.mkdir(parents=True, exist_ok=True)
        for previous in profiles.glob("run-*.profraw"):
            previous.unlink()
        environment = dict(
            environment, LLVM_PROFILE_FILE=str(profiles.resolve() / "run-%m-%p.profraw")
        )

    def expression(names):
        """Anchor labels so overlapping names never execute another component's suite."""
        return "^(" + "|".join(re.escape(label) for label in names) + ")$"

    suites = [[label] for label in labels] if separate else [labels]
    for suite in suites:
        required = required_cases(suite, args.configure)
        report = build.resolve() / f"required-{suite[0]}.xml"
        if required:
            report.unlink(missing_ok=True)
        subprocess.run(
            [
                "ctest",
                "--test-dir",
                str(build),
                "-C",
                args.configuration,
                "--output-on-failure",
                "--no-tests=error",
                *(["--output-junit", str(report)] if required else []),
                *(["--stop-on-failure"] if args.pr else []),
                "-L",
                expression(suite),
            ],
            check=True,
            env=environment,
            timeout=20 * 60,
        )
        if required:
            require_cases(report, required)
    if args.configure == "windows-coverage":
        collect_coverage(build, args.configuration, expression(labels), profiles)


if __name__ == "__main__":
    main()
