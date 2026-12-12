"""Batch trusted main imports for one PR profile without publishing intermediate products."""

import argparse
import json
import os
import shutil
from collections import defaultdict
from functools import cache
from pathlib import Path

import yaml

from scripts.ci.config import read_yaml, write_outputs
from scripts.ci.owned_artifacts import find_product
from scripts.ci.owned_identity import current_keys
from scripts.ci.owned_reuse import adopt_product
from scripts.ci.vendor_artifacts import github_fetch


def lookup(prerequisites, configure, configuration):
    """Select exact artifact IDs from the main run with the most compatible prerequisites."""
    if not prerequisites:
        return {}
    keys = current_keys(
        Path.cwd(),
        read_yaml(".ci/components.yaml"),
        prerequisites,
        configure,
        configuration,
        "development",
    )
    # All components usually share the same producer run and paginated job catalog.
    fetch = cache(github_fetch)
    runs = defaultdict(dict)
    for name, key in keys.items():
        product = find_product(
            fetch,
            os.environ["GITHUB_REPOSITORY"],
            name,
            configure,
            configuration,
            key,
            int(os.environ["GITHUB_RUN_ID"]),
        )
        if product:
            runs[product["run-id"]][name] = {**product, "key": key}
    return max(runs.values(), key=len, default={})


def restore(root, candidates, configure, configuration):
    """Verify each isolated download before exposing it to the shared CMake build."""
    hits = set()
    for name, candidate in candidates.items():
        source = root / f"owned-trusted-{name}-{configure}-{configuration}-{candidate['key']}"
        # A single artifact ID can be extracted directly into the requested directory.
        if len(candidates) == 1 and not source.is_dir():
            source = root
        destination = Path("build/products") / name
        try:
            adopt_product(
                source,
                destination,
                name,
                configure,
                configuration,
                candidate["key"],
                candidate["revision"],
                candidate["run-id"],
                os.environ["GITHUB_SHA"],
                os.environ["GITHUB_RUN_ID"],
            )
        except (ValueError, OSError, yaml.YAMLError) as error:
            if destination.exists():
                raise
            print(f"Rejected {name}, rebuilding locally ({type(error).__name__})")
            continue
        shutil.copytree(destination, "build/owned", dirs_exist_ok=True)
        hits.add(name)
    return hits


def main():
    """Plan one download, then schedule missing prerequisites alongside affected components."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["lookup", "restore"])
    action = parser.parse_args().action
    profile = json.loads(os.environ["PROFILE"])
    configure, configuration = profile["configure"], profile["configuration"]
    prerequisites = profile["prerequisites"]
    manifest = Path("build/candidates.json")
    if action == "lookup":
        candidates = lookup(prerequisites, configure, configuration)
        manifest.parent.mkdir(parents=True, exist_ok=True)
        manifest.write_text(json.dumps(candidates), encoding="utf-8")
        outputs = {
            "artifact-ids": ",".join(item["artifact-id"] for item in candidates.values()),
            "run-id": next((item["run-id"] for item in candidates.values()), ""),
        }
    else:
        candidates = json.loads(manifest.read_text(encoding="utf-8"))
        hits = restore(Path("build/trusted"), candidates, configure, configuration)
        missing = set(prerequisites) - hits
        components = sorted(set(profile["components"]) | missing)
        print(f"Reused {len(hits)} prerequisites. Building and testing: {', '.join(components)}")
        outputs = {"components": json.dumps(components)}
    write_outputs(outputs, os.environ["GITHUB_OUTPUT"])


if __name__ == "__main__":
    main()
