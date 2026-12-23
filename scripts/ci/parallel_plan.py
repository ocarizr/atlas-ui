"""Plan independently validated components and their real link prerequisites."""


def release_probes(profile):
    """Build benchmark products once, on the native MSVC Release profile."""
    return profile["configure"] == "windows-msvc" and profile["configuration"] == "Release"


def functional_targets(component, profile):
    """Build all subjects of registered CTest suites when benchmarks are enabled."""
    if release_probes(profile):
        return component["build_targets"]
    return [target for target in component["build_targets"] if not target.endswith("_benchmark")]


def plan_components(config, selected):
    """Resolve real link prerequisites and independently schedulable profile matrices."""
    components = config["components"]
    needed = set()

    def visit(name, active):
        """Traverse dependency edges while detecting cycles and retaining deterministic selection."""
        if name not in components:
            raise ValueError(f"Unknown component: {name}")
        if name in active:
            raise ValueError(f"Build prerequisite cycle: {name}")
        if not components[name].get("build_targets") or name in needed:
            return
        for parent in components[name].get("build_requires", []):
            visit(parent, active | {name})
        needed.add(name)

    for name in sorted(selected):
        visit(name, set())

    def ancestors(name):
        """Collect transitive prebuilt link prerequisites for one component."""
        result = set(components[name].get("build_requires", []))
        for parent in tuple(result):
            result.update(ancestors(parent))
        return sorted(result)

    matrices, vendors, prerequisites = {}, {}, {}
    for name in sorted(needed):
        matrices[name] = {
            "include": [
                {
                    "components": [name],
                    "configure": profile["configure"],
                    "configuration": profile["configuration"],
                    "validate": name in selected,
                    "timeout_minutes": components[name]
                    .get("profile_timeouts", {})
                    .get(profile["configure"], 45),
                }
                for profile in config["profiles"]
                if name not in profile.get("exclude_components", [])
            ]
        }
        prerequisites[name] = ancestors(name)
        vendors[name] = sorted(set(components[name].get("vendors", [])))
    return {
        "components": sorted(needed),
        "matrices": matrices,
        "vendors": vendors,
        "prerequisites": prerequisites,
        "groups": sorted({group for groups in vendors.values() for group in groups}),
    }
