"""Verify the version and ABI of every dependency product consumed by a component."""

import argparse
import json
import os
from pathlib import Path

from scripts.ci.config import read_yaml, write_outputs
from scripts.ci.parallel_plan import plan_components
from scripts.ci.vendor_products import fingerprint, toolchain_identity, verify_installed_toolchain


def main():
    """Validate restored vendor-product fingerprints before allowing CMake consumption."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--plan", action="store_true")
    args = parser.parse_args()
    components = os.environ["COMPONENT"].split()
    config = read_yaml(".ci/components.yaml")
    groups = list(
        dict.fromkeys(
            group for name in components for group in config["components"][name]["vendors"]
        )
    )
    if args.plan:
        plan = plan_components(config, set(components))
        parents = sorted(set(plan["components"]) - set(components))
        write_outputs(
            {
                "groups": json.dumps(groups),
                "has-owned": bool(parents),
                "owned-pattern": "@(" + "|".join(parents) + ")",
            },
            os.environ["GITHUB_OUTPUT"],
        )
        return
    keys = json.loads(os.environ["KEYS"])
    toolchain = toolchain_identity()
    abi = f"{toolchain['msvc']}/{toolchain['sdk']}"
    for group in groups:
        root = Path("build/vendor") / group
        actual = read_yaml(root / "product.yaml")
        expected = {"group": group, "key": fingerprint(Path.cwd(), group, toolchain)}
        if actual != expected or keys[group] != expected["key"]:
            raise ValueError(f"Incompatible dependency product: {group}")
        if not (root / "installed/x64-windows").is_dir():
            raise ValueError(f"Missing installed dependency product: {group}")
        verify_installed_toolchain(root / "installed", abi)


if __name__ == "__main__":
    main()
