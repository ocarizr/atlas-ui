"""Select changed components and transitive consumers for Windows validation."""

import argparse
import json
import re
import subprocess
from pathlib import Path

from scripts.ci.config import matches, read_yaml, write_outputs
from scripts.ci.format_selection import formatting_plan
from scripts.ci.parallel_plan import functional_targets, plan_components
from scripts.ci.vendor_products import fingerprint, toolchain_identity

CPP_SUFFIXES = {".cpp", ".cc", ".cxx", ".c", ".h", ".hpp", ".hxx", ".inl", ".ixx"}
SOURCE_SUFFIXES = CPP_SUFFIXES | {".proto", ".lua", ".hlsl"}


def validate_components(config):
    """Reject unknown dependencies, invalid component names and dependency cycles."""
    components = config["components"]
    visited, active = set(), set()

    def visit(name):
        """Traverse dependency edges while detecting cycles and retaining deterministic selection."""
        if name not in components:
            raise ValueError(f"Unknown component dependency: {name}")
        if name in active:
            raise ValueError(f"Component dependency cycle: {name}")
        if name in visited:
            return
        if not re.fullmatch(r"[a-z][a-z0-9-]*", name):
            raise ValueError(f"Invalid component name: {name}")
        active.add(name)
        for dependency in components[name].get("depends_on", []):
            visit(dependency)
        active.remove(name)
        visited.add(name)

    for name in components:
        visit(name)


def select_components(config, paths, full=False):
    """Select direct owners and transitive consumers; reject unmapped sources, including executable assets."""
    validate_components(config)
    components = config["components"]
    selected = set(components) if full else set()
    for path in paths:
        owners = {name for name, item in components.items() if matches(path, item["paths"])}
        if (
            Path(path).suffix.lower() in SOURCE_SUFFIXES
            and not owners
            and not path.startswith(("third_party/", "tests/support/"))
        ):
            raise ValueError(f"Unmapped source file: {path}")
        if matches(path, config.get("global_paths", [])):
            selected.update(components)
            continue
        selected.update(owners)
        known_content = matches(path, config.get("asset_paths", []))
        known_docs = matches(path, config.get("documentation_paths", []))
        if not owners and not known_content and not known_docs:
            if Path(path).suffix.lower() in SOURCE_SUFFIXES:
                raise ValueError(f"Unmapped source file: {path}")
            selected.update(components)  # Unknown infrastructure is conservatively global.
    while True:
        consumers = {
            name
            for name, item in components.items()
            if selected.intersection(item.get("depends_on", []))
        }
        if consumers <= selected:
            return selected
        selected.update(consumers)


def build_matrix(config, selected, source_files):
    """Expand selected buildable components into supported profiles, targets and test labels."""
    components_to_build = []
    for name in sorted(selected):
        item = config["components"][name]
        targets, labels = item.get("build_targets", []), item.get("test_labels", [])
        has_source = any(
            Path(path).suffix.lower() in SOURCE_SUFFIXES and matches(path, item["paths"])
            for path in source_files
        )
        if not targets:
            if has_source:
                raise ValueError(f"Component {name} has source but no build_targets")
            continue
        if not labels:
            raise ValueError(f"Component {name} needs test_labels")
        if any(not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_.:+-]*", target) for target in targets):
            raise ValueError(f"Invalid build target for {name}")
        components_to_build.append(name)
    entries = []
    for profile in config["profiles"]:
        excluded = set(profile.get("exclude_components", []))
        if excluded - config["components"].keys():
            raise ValueError("Profile excludes an unknown component")
        names = [name for name in components_to_build if name not in excluded]
        for name in names:
            entries.append(
                {
                    "components": [name],
                    "configure": profile["configure"],
                    "configuration": profile["configuration"],
                }
            )
    return {"include": entries}


def pr_profiles(config, selected):
    """Split static analysis by owner and batch the other functional profiles."""
    rows = []
    for profile in config["profiles"]:
        excluded = set(profile.get("exclude_components", []))
        affected = {
            name
            for name in selected - excluded
            if functional_targets(config["components"][name], profile)
        }
        if not affected:
            continue
        plan = plan_components(config, affected)
        needed = set(plan["components"])
        if needed & excluded:
            raise ValueError(f"Excluded build prerequisites: {sorted(needed & excluded)}")
        split = profile["configure"] in {"windows-tidy", "windows-analysis"}
        for owner in sorted(affected) if split else [None]:
            parents = set(plan["prerequisites"][owner]) if owner else needed - affected
            rows.append(
                {
                    "configure": profile["configure"],
                    "configuration": profile["configuration"],
                    "suffix": f"-{owner}" if owner else "",
                    "components": [owner] if owner else sorted(affected),
                    "build_only": sorted(parents & affected),
                    "prerequisites": sorted(parents - affected),
                }
            )
    for profile in config.get("pr_targeted_profiles", []):
        owner = profile["component"]
        if owner not in selected:
            continue
        parents = plan_components(config, {owner})["prerequisites"][owner]
        rows.append(
            {
                "configure": profile["configure"],
                "configuration": profile["configuration"],
                "suffix": "",
                "components": [owner],
                "build_only": parents,
                "prerequisites": [],
            }
        )
    return {"include": rows}


def repository_files(root):
    """List existing tracked and unignored sources without including generated/local-only files."""
    result = subprocess.run(
        ["git", "ls-files", "--cached", "--others", "--exclude-standard"],
        cwd=root,
        check=True,
        capture_output=True,
        text=True,
    )
    return [path for path in result.stdout.splitlines() if (root / path).is_file()]


def needs_tooling(config, selected, paths):
    """Run compiler, installed-client and API checks when the relevant owners change."""
    contracts = {"jobs-diagnostics", "localization", "result", "scripting", "windows"}
    return bool(contracts & selected) or any(
        matches(path, config["global_paths"]) for path in paths
    )


def main():
    """Compute affected build and formatting plans and emit workflow matrices and product keys."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base")
    parser.add_argument("--head", default="HEAD")
    parser.add_argument("--all", action="store_true")
    parser.add_argument("--github-output")
    args = parser.parse_args()
    root = Path.cwd()
    config = read_yaml(root / ".ci/components.yaml")
    if args.all:
        paths = []
    elif args.base:
        paths = subprocess.run(
            ["git", "diff", "--name-only", "--no-renames", f"{args.base}...{args.head}", "--"],
            check=True,
            capture_output=True,
            text=True,
        ).stdout.splitlines()
    else:
        parser.error("Provide --base for a PR or --all for full validation")
    selected = select_components(config, paths, args.all)
    files = repository_files(root)
    # Detect newly introduced source outside every registered context as well.
    select_components(
        config, [path for path in files if Path(path).suffix.lower() in SOURCE_SUFFIXES]
    )
    matrix = build_matrix(config, selected, files)
    profiles = pr_profiles(config, selected) if not args.all else {"include": []}
    required = {name for row in profiles["include"] for name in row["components"]}
    plan = plan_components(config, selected if args.all else required)
    formatting = formatting_plan(config, paths, files, args.all)
    toolchain = toolchain_identity() if plan["groups"] else None
    keys = {group: fingerprint(root, group, toolchain) for group in plan["groups"]}
    outputs = {
        "has-build": bool(matrix["include"] if args.all else profiles["include"]),
        "profiles": json.dumps(profiles, separators=(",", ":")),
        "configure": bool(selected) or args.all,
        "tooling": args.all or needs_tooling(config, selected, paths),
        "components": json.dumps(plan["components"]),
        "matrices": json.dumps(plan["matrices"] if args.all else {}),
        "groups": json.dumps(plan["groups"]),
        "keys": json.dumps(keys),
        "has-formatting": bool(formatting),
        "formatting": json.dumps({"include": [{"component": name} for name in formatting]}),
    }
    write_outputs(outputs, args.github_output)
    print(json.dumps({"selected": sorted(selected), **outputs}, indent=2))


if __name__ == "__main__":
    main()
