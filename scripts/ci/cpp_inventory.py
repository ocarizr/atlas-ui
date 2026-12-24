"""Report configured C++ inputs without charging generated or installed code to consumers."""

import argparse
import json
import os
import re
from collections import Counter
from functools import cache
from pathlib import Path

from scripts.ci.config import matches, read_yaml
from scripts.ci.cpp_migration import owned, scan
from scripts.ci.impact import repository_files
from scripts.ci.parallel_plan import plan_components

INCLUDE = re.compile(r'^\s*#\s*include\s*([<"])([^>"\n]+)[>"]', re.M)


def inventory(root, build, configuration, files):
    """Resolve literal includes per target. Keep inactive and unreferenced files visible."""
    root, build = root.absolute(), build.absolute()
    inputs = (build / f"cpp_inputs_{configuration}.txt").read_text(encoding="utf-8").splitlines()
    prefix = inputs[0].split("|")[1]
    installed = Path(prefix) / "include" if prefix else None
    imports = {}
    targets = {}
    paths = {root / file: file for file in files}
    remaining = set(files)

    @cache
    def read(file):
        """Scan each shared input only once."""
        source = (root / file).read_text(encoding="utf-8")
        lines, sites = scan(source)
        return INCLUDE.findall("\n".join(lines)), [site for line in sites.values() for site in line]

    for row in inputs[1:]:
        kind, name, *fields = row.split("|")
        if kind == "import":
            imports[name] = "installed" if name.startswith("atlas::") else "vendor"
            continue
        directory, sources, includes, links, disabled = fields
        search = [Path(p) for p in includes.split(";") if p]
        pending = []
        generated = set()
        external = set()
        for source in sources.split(";"):
            if source.startswith("third_party/"):
                external.add(source)
                continue
            if not owned(source):
                continue
            path = Path(os.path.normpath(Path(directory) / source))
            if path in paths:
                pending.append(path)
            elif path.is_relative_to(build):
                generated.add(path.relative_to(build).as_posix())
            elif path.is_relative_to(root / "third_party"):
                external.add(path.relative_to(root).as_posix())
            else:
                raise ValueError(f"{name}: unclassified C++ input {source}")
        direct = [paths[path] for path in pending]
        folder = Path(directory).relative_to(root).as_posix()
        origin = folder if folder != "." else next(iter(direct), "")
        role = {
            "tests": "test",
            "benchmarks": "benchmark",
            "tools": "tool",
            "apps": "application",
        }.get(origin.split("/")[0], "library")
        seen = set()
        debt = Counter()
        consumed = set()
        while pending:
            path = pending.pop()
            file = paths[path]
            if file in seen:
                continue
            seen.add(file)
            headers, uses = read(file)
            if disabled == "1" and uses:
                number, word = uses[0]
                raise ValueError(f"{name}: {file}:{number}: {word} in exception-free target")
            debt.update(word for _, word in uses)
            for delimiter, header in headers:
                for include_dir in [path.parent, *search] if delimiter == '"' else search:
                    candidate = Path(os.path.normpath(include_dir / header))
                    if candidate in paths:
                        pending.append(candidate)
                        break
                    if installed and candidate.is_relative_to(installed) and candidate.is_file():
                        consumed.add(candidate.relative_to(installed).as_posix())
                        break
        remaining -= seen
        targets[name] = {
            "directory": folder,
            "links": sorted(
                {link for link in links.split(";") if link.startswith(("atlas_", "atlas::"))}
            ),
            "category": role,
            "exceptions": "disabled"
            if disabled == "1"
            else ("generated" if name == "atlas_protocol" else "pending"),
            "sources": sorted(direct),
            "generated": sorted(generated),
            "vendor": sorted(external),
            "installed": sorted(consumed),
            "public": sorted(p for p in seen if "include" in Path(p).parts),
            "owned": sorted(seen),
            "debt": dict(debt),
        }
    if not targets:
        raise ValueError("No C++ targets configured")
    return {
        "imports": imports,
        "targets": targets,
        "file_debt": {
            file: Counter(word for _, word in uses) for file in files if (uses := read(file)[1])
        },
        "outside_configuration": sorted(remaining),
    }


def validate_links(targets, config):
    """Every cross-component Atlas link needs both build and change propagation paths."""
    components = config["components"]
    prerequisites = plan_components(config, set(components))["prerequisites"]
    owners = {target: name for name, item in components.items() for target in item["build_targets"]}
    # This interface-only library has no native build target of its own.
    owners["atlas_result"] = "result"

    def impacts(name):
        """Collect the behavioral inputs that trigger validation of this owner."""
        reached, pending = set(), [name]
        while pending:
            current = pending.pop()
            if current not in reached:
                reached.add(current)
                pending.extend(components[current].get("depends_on", []))
        return reached

    for target, info in targets.items():
        for link in info["links"]:
            dependency = owners.get(link.replace("atlas::", "atlas_"))
            if not dependency or dependency in info["components"]:
                continue
            for owner in info["components"]:
                if dependency not in prerequisites[owner]:
                    raise ValueError(f"{target} links {link} without a build_requires path")
                if dependency not in impacts(owner):
                    raise ValueError(f"{target} links {link} without a depends_on path")


def main():
    """Write a reproducible report in the build tree."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("configuration")
    args = parser.parse_args()
    root = Path.cwd()
    files = {file for file in repository_files(root) if owned(file)}
    report = inventory(root, args.build, args.configuration, files)
    config = read_yaml(root / ".ci/components.yaml")
    components = config["components"]
    report["owners"] = {
        file: sorted(name for name, item in components.items() if matches(file, item["paths"]))
        for file in files
    }
    unowned = sorted(file for file, owners in report["owners"].items() if not owners)
    if unowned:
        raise ValueError(f"Missing component owners: {unowned}")
    for name, target in report["targets"].items():
        target["components"] = sorted(
            key for key, item in components.items() if name in item["build_targets"]
        )
        if not target["components"]:
            # Helper libraries and studies build through a parent, outside the CI entry points.
            target["components"] = sorted(
                key
                for key, item in components.items()
                if matches(target["directory"] + "/CMakeLists.txt", item["paths"])
            )
        if not target["components"]:
            raise ValueError(f"Missing component owner for {name}")
    validate_links(report["targets"], config)
    output = args.build / f"cpp_inventory_{args.configuration}.json"
    output.write_text(json.dumps(report, sort_keys=True, indent=2) + "\n", encoding="utf-8")
    modes = Counter(target["exceptions"] for target in report["targets"].values())
    print(
        f"C++ inventory: {len(report['targets'])} targets, {len(report['outside_configuration'])} other inputs in {output}"
    )
    print(
        f"Exception handling: {modes['disabled']} disabled, {modes['pending']} pending, "
        f"{modes['generated']} generated targets"
    )


if __name__ == "__main__":
    main()
