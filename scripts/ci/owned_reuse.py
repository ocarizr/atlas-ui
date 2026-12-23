"""Recover prevalidated prerequisites while preserving same-run consumer provenance."""

import argparse
import hashlib
import os
import shutil
from pathlib import Path
from time import monotonic

import yaml

from scripts.ci.config import read_yaml, write_outputs
from scripts.ci.owned_artifacts import find_product
from scripts.ci.owned_identity import current_key
from scripts.ci.owned_products import validate_products, write_product
from scripts.ci.vendor_artifacts import github_fetch


def payload_files(root, component):
    """Hash every installed file, including generated headers, except the manifest itself."""
    root = Path(root)
    excluded = f"share/atlas/ci/{component}.reuse.yaml"
    result = {}
    for path in sorted(root.rglob("*")):
        if path.is_symlink():
            raise ValueError("Incompatible compiled product: symbolic link")
        name = path.relative_to(root).as_posix()
        if path.is_file() and name != excluded:
            result[name] = hashlib.sha256(path.read_bytes()).hexdigest()
    return result


def record_product(root, component, key):
    """Record the installed payload after successful build, testing and product export."""
    metadata = Path(root) / f"share/atlas/ci/{component}.reuse.yaml"
    metadata.write_text(
        yaml.safe_dump(dict(schema=1, key=key, files=payload_files(root, component))),
        encoding="utf-8",
    )


def adopt_product(
    source,
    destination,
    component,
    configure,
    configuration,
    key,
    source_revision,
    source_run,
    revision,
    run,
):
    """Verify a trusted download completely before making a current-run product available."""
    source, destination = Path(source), Path(destination)
    validate_products(source, [component], configure, configuration, source_revision, source_run)
    metadata = source / f"share/atlas/ci/{component}.reuse.yaml"
    expected = dict(schema=1, key=key, files=payload_files(source, component))
    if not metadata.is_file() or read_yaml(metadata) != expected:
        raise ValueError(f"Incompatible compiled product payload: {component}")
    # The destination is new on each runner. Never merge an incomplete download into link inputs.
    shutil.copytree(source, destination)
    write_product(destination, component, configure, configuration, revision, run)
    # The original manifest describes the original provenance, not this current-run copy.
    (destination / f"share/atlas/ci/{component}.reuse.yaml").unlink()


def prepare(args, environment):
    """Resolve the reuse key and optional trusted candidate without adopting files."""
    component = args.component
    started = monotonic()
    key = current_key(
        Path.cwd(),
        read_yaml(".ci/components.yaml"),
        component,
        args.configure,
        args.configuration,
        environment.get("ATLAS_BUILD_VERSION", "development"),
    )
    outputs = {
        "key": key,
        "artifact-id": "",
        "run-id": "",
        "revision": "",
        "started-at": started,
    }
    if args.lookup:
        outputs.update(
            find_product(
                github_fetch,
                environment["GITHUB_REPOSITORY"],
                component,
                args.configure,
                args.configuration,
                key,
                int(environment["GITHUB_RUN_ID"]),
            )
        )
    return outputs


def adopt_candidate(args, destination, environment):
    """Treat a rejected candidate as a miss only before any destination was created."""
    component = args.component
    try:
        adopt_product(
            Path("build/trusted") / component,
            destination,
            component,
            args.configure,
            args.configuration,
            environment["OWNED_KEY"],
            environment["SOURCE_REVISION"],
            environment["SOURCE_RUN"],
            environment["GITHUB_SHA"],
            environment["GITHUB_RUN_ID"],
        )
    except (ValueError, OSError, yaml.YAMLError) as error:
        # A stale/incompatible download is a cache miss. Infrastructure and build failures
        # remain failures; they are not disguised as missing prerequisite artifacts.
        if destination.exists():
            raise
        print(f"Owned product rejected; building {component}: {type(error).__name__}")
        return False
    return True


def write_summary(args, environment):
    """Record elapsed validation time and distinguish cache hits from fresh tests."""
    component = args.component
    elapsed = monotonic() - float(environment["OWNED_STARTED"])
    mode = "affected validation"
    if environment.get("VALIDATE") == "false":
        mode = (
            "trusted main reuse"
            if environment.get("OWNED_HIT") == "true"
            else "cold prerequisite validation"
        )
    with Path(environment["GITHUB_STEP_SUMMARY"]).open("a", encoding="utf-8") as summary:
        summary.write(
            f"{component} / {args.configure} / {args.configuration}: {mode}; "
            f"{elapsed:.2f} s after toolchain setup; "
            f"status: {environment['VALIDATION_STATUS']}.\n"
        )


def main():
    """Identify, discover, verify or record one reusable owned product for the workflow."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["prepare", "adopt", "record", "summary"])
    parser.add_argument("--component", required=True)
    parser.add_argument("--configure", required=True)
    parser.add_argument("--configuration", required=True)
    parser.add_argument("--lookup", action="store_true")
    args = parser.parse_args()
    environment = os.environ
    component = args.component
    destination = Path("build/products") / component
    outputs = {}
    if args.action == "prepare":
        outputs = prepare(args, environment)
    elif args.action == "adopt":
        outputs["hit"] = adopt_candidate(args, destination, environment)
    elif args.action == "record":
        record_product(destination, component, environment["OWNED_KEY"])
    else:
        write_summary(args, environment)
    write_outputs(outputs, environment.get("GITHUB_OUTPUT"))


if __name__ == "__main__":
    main()
