"""Build selected named targets once per profile and run their CTest labels."""

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

from scripts.ci.config import read_yaml
from scripts.ci.configure import configure_command
from scripts.ci.coverage import collect_coverage
from scripts.ci.owned_products import validate_products, write_product
from scripts.ci.parallel_plan import functional_targets, plan_components
from scripts.ci.prepared_dependencies import prepared_environment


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
        functional_targets(item) if args.pr else item["build_targets"] for item in selected
    ]
    targets = sorted({target for items in target_lists for target in items})
    labels = sorted({label for item in selected for label in item["test_labels"]})
    if not targets or not labels:
        raise ValueError("Real build_targets and test_labels are required")
    environment = os.environ.copy()
    environment["ATLAS_BUILD_CONFIGURATION"] = args.configuration
    with prepared_environment(environment, config, args.component + args.build_only) as environment:
        execute_build(args, config, targets, labels, environment)


def build_coverage(command, environment):
    """Retry one Windows sharing violation during an executable link or its DLL deployment."""
    sharing_error = (
        "The process cannot access the file because it is being used by another process."
    )
    for attempt in range(2):
        failures = 0
        executable = locked = False
        with subprocess.Popen(
            command,
            env=environment,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
        ) as process:
            for line in process.stdout:
                print(line, end="", flush=True)
                if line.startswith("FAILED:"):
                    failures += 1
                    executable = line.rstrip().lower().endswith(".exe")
                elif executable and line.strip() == sharing_error:
                    locked = True
            status = process.wait()
        if status == 0:
            return
        if attempt or failures != 1 or not locked:
            raise subprocess.CalledProcessError(status, command)
        print("Windows locked a coverage build output. Retrying once serially.", flush=True)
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
    configure = configure_command(
        args.configure,
        version=environment.get("ATLAS_BUILD_VERSION"),
        components=args.component,
        environment=environment,
        pr=args.pr,
    )
    if args.pr:
        configure.append("-DATLAS_BUILD_ONLY=" + ";".join(args.build_only))
        configure.extend(
            ["-DATLAS_BUILD_BENCHMARKS=OFF", "-DATLAS_VALIDATION_TARGETS=" + ";".join(targets)]
        )
        targets = [config["pr_build_target"]]
    subprocess.run(configure, check=True, env=environment)
    subprocess.run(
        [sys.executable, "-m", "scripts.ci.cpp_inventory", str(build), args.configuration],
        check=True,
        env=environment,
    )
    command = ["cmake", "--build", str(build), "--config", args.configuration, "--target", *targets]
    if args.configure == "windows-coverage":
        build_coverage(command, environment)
    else:
        subprocess.run(command, check=True, env=environment)
    profiles = build / "coverage"
    compatibility = profiles / "compatibility"
    if args.configure == "windows-coverage":
        for directory in (profiles, compatibility):
            (directory / "report.txt").unlink(missing_ok=True)
    smoke = [label for label in labels if label.startswith("compatibility-")]
    behavior = [label for label in labels if label not in smoke]
    run_suites(args, build, smoke, compatibility, environment, separate=True)
    run_suites(args, build, behavior, profiles, environment, separate=args.pr or bool(smoke))
    if args.export_products:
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
        subprocess.run(
            [
                "ctest",
                "--test-dir",
                str(build),
                "-C",
                args.configuration,
                "--output-on-failure",
                "--no-tests=error",
                *(["--stop-on-failure"] if args.pr else []),
                "-L",
                expression(suite),
            ],
            check=True,
            env=environment,
        )
    if args.configure == "windows-coverage":
        collect_coverage(build, args.configuration, expression(labels), profiles)


if __name__ == "__main__":
    main()
