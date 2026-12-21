"""Compare owned C++ sites and component totals with the integration base."""

import difflib
import io
import re
import subprocess
import tarfile
from collections import Counter, defaultdict
from pathlib import Path

import yaml

from scripts.ci.config import ConfigLoader, matches, read_yaml
from scripts.ci.impact import SOURCE_SUFFIXES, repository_files

SUFFIXES = (SOURCE_SUFFIXES - {".proto"}) | {
    ".inc",
    ".ipp",
    ".tpp",
    ".hh",
    ".cppm",
    ".cxxm",
    ".inl",
    ".ccm",
    ".hxx",
    ".mpp",
}
# Match literals before looking for identifiers. A digit separator is not a character quote.
TOKEN = re.compile(
    r"(?P<comment>//[^\n]*|/\*.*?(?:\*/|\Z))"
    r'|(?:u8|[uUL])?R"(?P<tag>[^\s()\\]{0,16})\(.*?\)(?P=tag)"'
    r'|"(?:\\.|[^"\\\n])*"'
    r"|\b\d[\w']*"
    r"|'(?:\\.|[^'\\\n])*'"
    r"|(?P<word>\w+)",
    re.S,
)
DEBT = re.compile(
    r"dynamic_cast|dynamic_pointer_cast|typeid|throw|try|catch|exception_ptr|current_exception|"
    r"make_exception_ptr|rethrow_exception|throw_with_nested|rethrow_if_nested|"
    r"nested_exception|rethrow_nested|uncaught_exceptions?|set_exception(?:_at_thread_exit)?|"
    r"(?:ASSERT|EXPECT)_(?:ANY_|NO_)?THROW"
)


def owned(path):
    """Include source templates and new files even before CMake registration."""
    return (
        not path.startswith("third_party/")
        and Path(path.removesuffix(".in")).suffix.lower() in SUFFIXES
    )


def scan(source):
    """Return normalized logical lines and debt tokens with physical line numbers."""
    continued = False
    physical = []
    for number, line in enumerate(source.splitlines(), 1):
        if number == 1 or not continued:
            physical.append(number)
        continued = line.endswith("\\")
    source = source.replace("\\\n", "")
    sites = defaultdict(list)
    index = previous = 0
    clean = []
    for match in TOKEN.finditer(source):
        index += source.count("\n", previous, match.start())
        clean.append(source[previous : match.start()])
        token = match[0]
        if match["word"] and DEBT.fullmatch(token):
            sites[index].append((physical[index], token))
        lines = token.count("\n")
        clean.append(" " + "\n" * lines if match["comment"] else token)
        index += lines
        previous = match.end()
    clean.append(source[previous:])
    return [line.strip() for line in "".join(clean).split("\n")], sites


def totals(sites, path, components):
    """Count a shared source once for every declared owner."""
    uses = Counter(word for line in sites.values() for _, word in line)
    return Counter(
        {
            (name, word): count
            for name, item in components.items()
            if matches(path, item["paths"])
            for word, count in uses.items()
        }
    )


def compare(before, after, old_components, components):
    """Reject newly added sites independently of any removed sites or owner changes."""
    errors = []
    delta = Counter()
    for path in sorted(after.keys() | before.keys()):
        old = before.get(path, "")
        new = after.get(path, "")
        if old == new and old_components == components:
            continue
        lines, sites = scan(new)
        original, previous = scan(old) if old != new else (lines, sites)
        delta.update(totals(sites, path, components))
        delta.subtract(totals(previous, path, old_components))
        if not sites or old == new:
            continue
        # A line emerging from a block comment or raw literal is new code too.
        left = [(line, tuple(w for _, w in previous.get(i, ()))) for i, line in enumerate(original)]
        right = [(line, tuple(w for _, w in sites.get(i, ()))) for i, line in enumerate(lines)]
        for op, first, last, start, end in difflib.SequenceMatcher(None, left, right).get_opcodes():
            if op != "equal":
                for index in range(start, end):
                    if op == "replace" and last - first == end - start:
                        # Allow deleting a neighboring statement on the same physical line.
                        prior, words = left[first + index - start]
                        current, remaining = right[index]
                        if (
                            len(remaining) < len(words)
                            and current in prior
                            and not (Counter(remaining) - Counter(words))
                        ):
                            continue
                    errors.extend(
                        f"{path}:{number}: {word} introduced"
                        for number, word in sites.get(index, ())
                    )
    errors.extend(
        f"{name}: {word} grew by {count}"
        for (name, word), count in sorted(delta.items())
        if count > 0
    )
    if errors:
        raise ValueError("\n".join(errors))


def validate_migration(root, base):
    """Use a Git snapshot so removing debt automatically ratchets the next merge."""

    def git(*args):
        """Read the comparison tree without modifying the checkout."""
        return subprocess.check_output(["git", *args], cwd=root)

    if not base:
        base = git("merge-base", "HEAD", "origin/main").decode().strip()
    config = ".ci/components.yaml"
    original = yaml.load(git("show", f"{base}:{config}"), Loader=ConfigLoader)["components"]
    components = read_yaml(root / config)["components"]
    files = {p for p in repository_files(root) if owned(p)}
    tracked = {
        p for p in git("ls-tree", "-rz", "--name-only", base).decode().split("\0") if owned(p)
    }
    changed = set(git("diff", "--no-renames", "--name-only", "-z", base, "--").decode().split("\0"))
    if {k: v["paths"] for k, v in original.items()} != {
        k: v["paths"] for k, v in components.items()
    }:
        changed |= tracked
    changed |= files ^ tracked
    before = {}
    previous_files = changed & tracked
    if previous_files:
        archive = git(
            "archive",
            "--format=tar",
            base,
            *[f"*.{ext}" for ext in sorted({p.rsplit(".", 1)[1] for p in previous_files})],
        )
        with tarfile.open(fileobj=io.BytesIO(archive)) as tree:
            for entry in tree:
                if entry.name in previous_files:
                    before[entry.name] = (
                        tree.extractfile(entry).read().decode().replace("\r\n", "\n")
                    )
        if before.keys() != previous_files:
            raise ValueError("Incomplete C++ comparison tree")
    compare(
        before,
        {p: (root / p).read_text(encoding="utf-8") for p in changed & files},
        original,
        components,
    )
    print(f"C++ migration checked {len(files)} owned files against {base}.")
