"""Content identities for prevalidated Atlas products and their transitive inputs."""

import hashlib
import json
import subprocess
from pathlib import Path

from scripts.ci.config import matches
from scripts.ci.vendor_products import fingerprint, toolchain_identity


def product_key(
    root, config, files, component, configure, configuration, version, toolchain, vendor_keys
):
    """Hash owned sources, generated-header inputs, validation policy and binary ABI inputs."""
    components = config["components"]
    closure = set()

    def visit(name):
        """Include declared behavioral and link dependencies exactly once."""
        if name in closure:
            return
        closure.add(name)
        item = components[name]
        for parent in set(item.get("build_requires", []) + item.get("depends_on", [])):
            visit(parent)

    visit(component)
    vendors = {group for name in closure for group in components[name].get("vendors", [])}
    identity = dict(
        schema=1,
        component=component,
        configure=configure,
        configuration=configuration,
        version=version,
        toolchain=toolchain,
        components={name: components[name] for name in sorted(closure)},
        vendors={group: vendor_keys[group] for group in sorted(vendors)},
    )
    patterns = list(config.get("global_paths", []))
    for name in closure:
        patterns.extend(components[name]["paths"])
    content = {}
    for name in sorted(set(files)):
        if matches(name, patterns):
            content[name] = hashlib.sha256((Path(root) / name).read_bytes()).hexdigest()
    identity["files"] = content
    return hashlib.sha256(json.dumps(identity, sort_keys=True).encode()).hexdigest()


def current_key(root, config, component, configure, configuration, version):
    """Identify the actual initialized runner toolchain and checked-out repository inputs."""
    return current_keys(root, config, [component], configure, configuration, version)[component]


def current_keys(root, config, components, configure, configuration, version):
    """Probe the toolchain and repository once for a batch of prerequisite keys."""
    toolchain = toolchain_identity()
    for command in ("cmake", "ninja", "clang-tidy"):
        result = subprocess.run([command, "--version"], check=True, capture_output=True, text=True)
        toolchain[command] = result.stdout.strip()
    files = subprocess.run(
        ["git", "ls-files", "-z"], cwd=root, check=True, capture_output=True, text=True
    ).stdout.split("\0")
    files = [name for name in files if name and (Path(root) / name).is_file()]
    groups = {group for item in config["components"].values() for group in item.get("vendors", [])}
    keys = {group: fingerprint(root, group, toolchain) for group in sorted(groups)}
    return {
        component: product_key(
            root, config, files, component, configure, configuration, version, toolchain, keys
        )
        for component in components
    }
