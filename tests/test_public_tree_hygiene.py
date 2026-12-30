#!/usr/bin/env python3
"""Keep private investigations and development journals out of public sources,
keep docs/ARCHITECTURE.md a page of rules rather than mechanism, keep it
and the engineering pages that hold its mechanism in the present tense, keep
change notes out of every page but the changelog, and keep the source files that comments, docs and owner maps name in step with
the tree."""

from pathlib import Path
import re
import subprocess
import sys


PRIVATE_EXACT_PATHS = {
    "docs/STATE_MACHINES.md",
    "docs/engineering/BROWSING_JOURNEYS.md",
    "docs/engineering/PERFORMANCE_LEDGER.md",
    "docs/engineering/MEMORY_EXPERIMENTS.md",
}
IGNORE_RULES = {
    "/docs/STATE_MACHINES.md",
    "/.private-investigations/",
    "/docs/engineering/BROWSING_JOURNEYS.md",
    "/docs/engineering/PERFORMANCE_LEDGER.md",
    "/docs/engineering/MEMORY_EXPERIMENTS.md",
    "/docs/engineering/RELEASE_*_CHECKS.md",
}
# Public prose and replay scripts must not point into a maintainer's machine
# or development workflow: every tracked Markdown file (docs, READMEs, the
# changelog) and every keyed input script under tests/input-scripts/.
PUBLIC_REFERENCE_SUFFIX = ".md"
PUBLIC_REFERENCE_SCRIPT_DIR = "tests/input-scripts/"
# The private ledgers live only in maintainers' ignored
# .private-investigations/ directory. Public files may name them only by that
# path, so no comment or link points at a document a clone cannot contain.
PRIVATE_LEDGER_NAME = re.compile(
    r"(?<!\.private-investigations/)"
    r"\b(?:BROWSING_JOURNEYS|PERFORMANCE_LEDGER|MEMORY_EXPERIMENTS|STATE_MACHINES)\b"
)
# Files that must spell the old public names: the ignore rules, the release
# rule that forbids them, and this test.
LEDGER_NAME_ALLOWED = {
    ".gitignore",
    "docs/RELEASE_PROCESS.md",
    "tests/test_public_tree_hygiene.py",
}
# Local user paths, scratch paths, the private work area and its merge tools,
# agent branch names, and "main checkout" (the maintainers' name for their
# development clone).
PRIVATE_REFERENCE = re.compile(
    r"(?:/Users/[^/\s]+/|/home/[^/\s]+/|/private/tmp/|i/work/|merge-tools/|"
    r"\b(?:claude|codex)/[\w-]+|(?i:\bmain checkout\b))"
)

# docs/ARCHITECTURE.md gives each rule, its reason and a link; mechanism
# (thresholds, helper functions, diagnostics, site examples, history) lives
# in docs/engineering/ or in code comments. These ceilings hold it there:
# the page and its largest section measured about 8,000 and 480 words when
# they were set, so they leave room for a new rule but not for a mechanism.
ARCHITECTURE_PAGE = "docs/ARCHITECTURE.md"
ARCHITECTURE_PAGE_WORD_CEILING = 8500
ARCHITECTURE_SECTION_WORD_CEILING = 550
ARCHITECTURE_HEADING = re.compile(r"^#{1,6}\s")
# The engineering pages that hold the mechanism ARCHITECTURE.md summarizes.
# They get the domain and history checks below, not the word ceilings.
ENGINEERING_RULE_PAGES = (
    "docs/engineering/JS_RUNTIME.md",
    "docs/engineering/SCRIPT_MEMORY.md",
    "docs/engineering/STYLE_INVALIDATION.md",
    "docs/engineering/PAGE_NAVIGATIONS.md",
    "docs/engineering/UI_DURING_PAGE_WORK.md",
)
# A site's domain name. Standards bodies and the upstream source hosts of
# vendored code may be linked as references, and a library whose name looks
# like a domain (Socket.io, ASP.NET) may be named.
ARCHITECTURE_DOMAIN = re.compile(
    r"\b(?:[a-z0-9](?:[a-z0-9-]*[a-z0-9])?\.)+"
    r"(?:com|org|net|io|gov|edu|co|uk|de|jp|tv|me|app|dev|ai|info|news)\b",
    re.IGNORECASE)
ARCHITECTURE_DOMAIN_ALLOWED = re.compile(
    r"(?:^|\.)(?:whatwg\.org|w3\.org|ietf\.org|rfc-editor\.org|"
    r"tc39\.es|unicode\.org|"
    r"github\.com|githubusercontent\.com|gitlab\.com|codeberg\.org|"
    r"sourceforge\.net|bellard\.org)$|"
    r"^(?:socket\.io|asp\.net)$", re.IGNORECASE)
# Words that narrate change instead of describing the present system.
# "Previously", "no longer", "any more" and "used to" are left out: each has
# an ordinary present-tense use ("the previously healthy slot", "a permission
# that is no longer granted", "the table is used to pick a slot").
ARCHITECTURE_HISTORY = re.compile(
    r"\b(?:now|nowadays|formerly|originally|as before|until recently)\b",
    re.IGNORECASE)
ARCHITECTURE_HINT = (
    "docs/ARCHITECTURE.md states each rule, the reason for it and a link; "
    "put mechanism detail (thresholds, helper functions, diagnostics, "
    "examples, measurements) in an engineering page under docs/engineering/ "
    "or in a code comment, and link to it from the rule.")
ENGINEERING_RULE_HINT = (
    "engineering pages describe the present system: name no site unless it "
    "is needed, and put history (what changed, and when) in the commit "
    "message rather than in the page.")

# A page is a baseline of how things work today, so no page but the changelog
# keeps a log: an entry for a date ("Runs from 2026-01-31 on ..."), for a
# catalog or format version ("v7 added ...", "until v7"), or for a release
# ("since 0.1.7"). An expiry date is a present fact, and a release number is
# one in the pages listed here: the license that applied to a release, the
# frozen list of releases an update check accepts, and example versions.
CHANGE_NOTE = re.compile(
    r"\b(?:since|until|as of)\s+(?-i:v)\d+\b(?!\.\d)|"
    r"(?<!valid )\b(?:since|from|as of)\s+20\d\d-\d\d-\d\d\b|"
    r"\b(?-i:v)\d+\s+(?:adds|added|introduced|changed|removed|renamed)\b|"
    r"\b(?:joined|added|introduced|removed)\s+in\s+(?-i:v)\d+\b(?!\.\d)",
    re.IGNORECASE)
RELEASE_NUMBER = re.compile(r"(?<![\w.])v?0\.[1-9]\d*\.\d+(?![\w.]*\d)")
CHANGE_NOTE_SKIP = ("third_party/", "tests/fixtures/")
CHANGE_NOTE_SKIP_FILES = {"CHANGELOG.md", "THIRD_PARTY_NOTICES.md"}
RELEASE_NUMBER_ALLOWED = {
    "docs/LICENSING.md",
    "docs/RELEASE_PROCESS.md",
    "docs/SECURE_UPDATES.md",
}
CHANGE_NOTE_HINT = (
    "say how it works today; what changed, and when, belongs in the commit "
    "message or CHANGELOG.md.")

# Source files named in comments and prose must exist, so a file that is
# renamed, promoted to a unit or removed cannot leave pointers to its old
# name behind. The scan covers the maintained text of these trees: sources,
# scripts, build files, tables and Markdown, not captured data or fixtures.
SOURCE_MENTION_ROOTS = ("src/", "internal/", "include/", "embed/", "tests/",
                        "docs/", "cmake/", "tools/", "scripts/",
                        "benchmarks/")
SOURCE_MENTION_FILES = {"AGENTS.md", "README.md"}
SOURCE_MENTION_SKIP = ("third_party/", "src/generated/")
SOURCE_MENTION_SKIP_FILES = {"CHANGELOG.md"}
SOURCE_MENTION_SUFFIXES = (".c", ".h", ".inc", ".js", ".mjs", ".ts", ".py",
                           ".sh", ".S", ".ld", ".awk", ".in", ".cmake",
                           ".tsv", ".md")
SOURCE_MENTION_NAMES = {"CMakeLists.txt", "Makefile"}
# A mention is the whole run of path characters that ends in .c, .h or .inc
# (a trailing ".obj" or ".in" makes it another file). It is checked when it
# is a path under src/, internal/, embed/ or tests/ (after any ./ or ../), or
# a name or relative path ending in .inc. Not checked: a run preceded by "$"
# or "}", which continues a CMake or shell variable (a build or third-party
# tree); a path that starts in another tree, such as an upstream "src/"
# under _deps/; a run that starts in a build tree; and #include lines, which
# the compiler checks.
SOURCE_MENTION_EXTENSION = re.compile(r"\.(?:c|h|inc)(?!\w|\.\w)")
SOURCE_MENTION_CHARS = frozenset(
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./+-")
SOURCE_MENTION = re.compile(
    r"(?:\.\.?/)*(?:(?:src|internal|embed|tests)/[\w./+-]*\.(?:c|h|inc)"
    r"|\w[\w./+-]*\.inc)")
SOURCE_MENTION_BUILD_TREE = re.compile(r"(?:build[\w.-]*|_deps)/")
SOURCE_INCLUDE_LINE = re.compile(r"[ \t]*#[ \t]*include\b")
# Names that are correct without a tracked file of that name.
SOURCE_MENTION_ALLOWED = {
    # Written into the build tree by tools/compact_lexbor_tables.py.
    "tilefinch_lexbor_entities.inc",
    "tilefinch_lexbor_interfaces.inc",
    # Files that tests create in a temporary tree as fixtures:
    # test_budget_callsite_report.py and test_psp_hot_symbol_sizes.py.
    "src/example.c",
    "src/psp_app/psp_app_validation_new.c",
}
SOURCE_MENTION_HINT = (
    "name the file that holds the code now (or drop the name), so the "
    "comment still leads somewhere.")

# docs/DEVELOPMENT.md names each split owner's private header in this
# section, and the comment at the top of that header is the owner's map. The
# owner's units are the .c files that include the header (nothing outside
# the owner may), and the map must name every one.
OWNER_MAP_PAGE = "docs/DEVELOPMENT.md"
OWNER_MAP_SECTION = re.compile(
    r"^## Source and target boundaries$(.*?)(?=^## |\Z)",
    re.MULTILINE | re.DOTALL)
OWNER_MAP_HEADER = re.compile(r"`(src/[\w/.-]+\.h)`")
OWNER_MAP_INCLUDE = re.compile(
    r'^[ \t]*#[ \t]*include[ \t]*["<]([^">]+)[">]', re.MULTILINE)
OWNER_MAP_HINT = (
    "the comment above a private header's first #include is the owner's "
    "map: give each unit that includes the header a line saying what it "
    "holds (nothing outside the owner includes the header).")


def architecture_page_violations(text: str) -> list[str]:
    """Word ceilings, site domains and history words in ARCHITECTURE.md."""
    return page_rule_violations(text, word_ceilings=True)


def engineering_page_violations(text: str) -> list[str]:
    """Site domains and history words in an engineering rule page."""
    return page_rule_violations(text, word_ceilings=False)


def page_rule_violations(text: str, word_ceilings: bool) -> list[str]:
    found = []
    total = 0
    sections = [["(opening)", 1, 0]]
    fence = False
    for number, line in enumerate(text.splitlines(), 1):
        words = len(line.split())
        total += words
        if line.lstrip().startswith(("```", "~~~")):
            fence = not fence
        elif not fence and ARCHITECTURE_HEADING.match(line):
            sections.append([line.lstrip("#").strip(), number, 0])
            continue
        sections[-1][2] += words
        if fence:
            continue
        prose = re.sub(r"`[^`]*`", "", line)
        for match in ARCHITECTURE_DOMAIN.finditer(prose):
            if not ARCHITECTURE_DOMAIN_ALLOWED.search(match[0]):
                found.append(f"line {number}: site domain name "
                             f"'{match[0]}'")
        for match in ARCHITECTURE_HISTORY.finditer(prose):
            found.append(f"line {number}: history word '{match[0]}'")
    if not word_ceilings:
        return found
    if total > ARCHITECTURE_PAGE_WORD_CEILING:
        found.append(f"page has {total} words, ceiling "
                     f"{ARCHITECTURE_PAGE_WORD_CEILING}")
    for title, number, words in sections:
        if words > ARCHITECTURE_SECTION_WORD_CEILING:
            found.append(f"line {number}: section '{title}' has {words} "
                         f"words, ceiling {ARCHITECTURE_SECTION_WORD_CEILING}")
    return found



def tracked_paths(root: Path) -> list[str]:
    result = subprocess.run(
        ["git", "-C", str(root), "ls-files", "-z", "--", "docs/engineering",
         ".private-investigations", *sorted(PRIVATE_EXACT_PATHS)],
        check=True,
        capture_output=True,
    )
    return [path for path in result.stdout.decode().split("\0") if path]


def all_tracked_files(root: Path) -> list[str]:
    try:
        result = subprocess.run(
            ["git", "-C", str(root), "ls-files", "-z"],
            check=True,
            capture_output=True,
        )
        return [path for path in result.stdout.decode().split("\0") if path]
    except (OSError, subprocess.CalledProcessError):
        # A source archive: every file present is published.
        return [
            str(path.relative_to(root))
            for path in root.rglob("*")
            if path.is_file()
            and not any(part.startswith((".git", "build", "_deps"))
                        for part in path.relative_to(root).parts)
        ]


def private_ledger_references(root: Path) -> list[str]:
    found = []
    for name in all_tracked_files(root):
        if name in LEDGER_NAME_ALLOWED:
            continue
        path = root / name
        try:
            text = path.read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError):
            continue
        if "PERFORMANCE_LEDGER" not in text \
                and "MEMORY_EXPERIMENTS" not in text \
                and "BROWSING_JOURNEYS" not in text \
                and "STATE_MACHINES" not in text:
            continue
        for number, line in enumerate(text.splitlines(), 1):
            if PRIVATE_LEDGER_NAME.search(line):
                found.append(f"{name}:{number}")
    return found


def is_public_reference_file(name: str) -> bool:
    if name.endswith(PUBLIC_REFERENCE_SUFFIX):
        return True
    return (name.startswith(PUBLIC_REFERENCE_SCRIPT_DIR)
            and name.endswith(".txt")
            and "/" not in name[len(PUBLIC_REFERENCE_SCRIPT_DIR):])


def private_references(root: Path) -> list[str]:
    found = []
    for name in all_tracked_files(root):
        if not is_public_reference_file(name):
            continue
        try:
            text = (root / name).read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError):
            continue
        for number, line in enumerate(text.splitlines(), 1):
            if PRIVATE_REFERENCE.search(line):
                found.append(f"{name}:{number}")
    return found


def change_notes(root: Path) -> list[str]:
    """Log entries in Markdown pages other than the changelog."""
    found = []
    for name in all_tracked_files(root):
        if not name.endswith(".md") or name.startswith(CHANGE_NOTE_SKIP) \
                or name in CHANGE_NOTE_SKIP_FILES:
            continue
        try:
            text = (root / name).read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError):
            continue
        # Blank out code, keeping the lines, so a note that wraps is found.
        prose = re.sub(r"^[ \t]*(```|~~~).*?^[ \t]*\1|`[^`\n]*`",
                       lambda code: re.sub(r"[^\n]", " ", code[0]), text,
                       flags=re.MULTILINE | re.DOTALL)
        matches = list(CHANGE_NOTE.finditer(prose))
        if name not in RELEASE_NUMBER_ALLOWED:
            matches += RELEASE_NUMBER.finditer(prose)
        for match in sorted(matches, key=lambda item: item.start()):
            number = prose.count("\n", 0, match.start()) + 1
            found.append(f"{name}:{number}: {' '.join(match[0].split())}")
    return found


def is_source_mention_file(name: str) -> bool:
    if name.startswith(SOURCE_MENTION_SKIP) \
            or name in SOURCE_MENTION_SKIP_FILES:
        return False
    if not (name.startswith(SOURCE_MENTION_ROOTS)
            or name in SOURCE_MENTION_FILES):
        return False
    base = name.rsplit("/", 1)[-1]
    return base in SOURCE_MENTION_NAMES \
        or base.endswith(SOURCE_MENTION_SUFFIXES)


def stale_source_mentions(root: Path) -> list[str]:
    """Source files named in comments and prose that no tracked file is.

    A mention with directories must be the tail of a tracked path; a bare
    name must be a tracked file's name."""
    tracked = all_tracked_files(root)
    known = set()
    for name in tracked:
        parts = name.split("/")
        for start in range(len(parts)):
            known.add("/".join(parts[start:]))
    found = []
    for name in tracked:
        if not is_source_mention_file(name):
            continue
        try:
            text = (root / name).read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError):
            continue
        for match in SOURCE_MENTION_EXTENSION.finditer(text):
            begin = match.start()
            while begin > 0 and text[begin - 1] in SOURCE_MENTION_CHARS:
                begin -= 1
            if begin > 0 and text[begin - 1] in "$}":
                continue
            mention = text[begin:match.end()]
            if not SOURCE_MENTION.fullmatch(mention):
                continue
            path = mention
            while path.startswith(("./", "../")):
                path = path.split("/", 1)[1]
            if path in known or path in SOURCE_MENTION_ALLOWED \
                    or SOURCE_MENTION_BUILD_TREE.match(path):
                continue
            line_start = text.rfind("\n", 0, begin) + 1
            if SOURCE_INCLUDE_LINE.match(text, line_start):
                continue
            number = text.count("\n", 0, begin) + 1
            found.append(f"{name}:{number}: {mention}")
    return found


def owner_map_violations(root: Path) -> list[str]:
    """Owner maps that leave out a unit including the private header."""
    page = root / OWNER_MAP_PAGE
    if not page.is_file():
        return []
    text = page.read_text(encoding="utf-8")
    section = OWNER_MAP_SECTION.search(text)
    if not section:
        return [f"{OWNER_MAP_PAGE}: no 'Source and target boundaries' "
                "section"]
    headers = sorted(set(OWNER_MAP_HEADER.findall(section[1])))
    units = {header: [] for header in headers}
    by_base = {}
    for header in headers:
        by_base.setdefault(header.rsplit("/", 1)[-1], []).append(header)
    for name in all_tracked_files(root):
        if not name.endswith(".c") or name.startswith("third_party/"):
            continue
        try:
            source = (root / name).read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError):
            continue
        for match in OWNER_MAP_INCLUDE.finditer(source):
            for header in by_base.get(match[1].rsplit("/", 1)[-1], ()):
                units[header].append(name)
    found = []
    for header in headers:
        try:
            source = (root / header).read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError):
            found.append(f"{header}: named in {OWNER_MAP_PAGE} but missing")
            continue
        first_include = OWNER_MAP_INCLUDE.search(source)
        top = source[:first_include.start() if first_include else len(source)]
        if not units[header]:
            found.append(f"{header}: no unit includes it")
        for unit in sorted(units[header]):
            base = unit.rsplit("/", 1)[-1]
            if not re.search(rf"(?<![\w.-]){re.escape(base)}(?!\w)", top):
                found.append(f"{header}: map does not name {unit}")
    return found


def main() -> int:
    root = Path(sys.argv[1] if len(sys.argv) > 1 else ".").resolve()
    ignore_lines = {
        line.strip()
        for line in (root / ".gitignore").read_text(encoding="utf-8").splitlines()
        if line.strip() and not line.lstrip().startswith("#")
    }
    missing_rules = sorted(IGNORE_RULES - ignore_lines)
    if missing_rules:
        print("public-tree hygiene: missing ignore rules:", file=sys.stderr)
        for rule in missing_rules:
            print(f"  {rule}", file=sys.stderr)
        return 1

    try:
        tracked = tracked_paths(root)
    except (OSError, subprocess.CalledProcessError):
        # A source archive has no index to inspect. Reject private log names
        # physically present in that archive instead.
        tracked = [
            str(path.relative_to(root))
            for path in (root / "docs" / "engineering").glob("*.md")
        ]
        tracked.extend(
            str(path.relative_to(root))
            for path in (root / ".private-investigations").rglob("*")
            if path.is_file()
        )
        tracked.extend(path for path in PRIVATE_EXACT_PATHS
                       if (root / path).is_file())
    rejected = []
    for path in tracked:
        private = (
            path.startswith(".private-investigations/")
            or path in PRIVATE_EXACT_PATHS
            or (path.startswith("docs/engineering/RELEASE_")
                and path.endswith("_CHECKS.md"))
        )
        # A deletion in the working tree describes the prospective commit,
        # even before it is staged. Do not mistake its old index entry for a
        # public file that will survive the change.
        if private and (root / path).exists():
            rejected.append(path)
    if rejected:
        print("public-tree hygiene: private files are tracked:",
              file=sys.stderr)
        for path in sorted(rejected):
            print(f"  {path}", file=sys.stderr)
        return 1
    references = private_references(root)
    if references:
        print("public-tree hygiene: private references in public docs or "
              "input scripts:", file=sys.stderr)
        for reference in references:
            print(f"  {reference}", file=sys.stderr)
        return 1
    ledger_references = private_ledger_references(root)
    if ledger_references:
        print("public-tree hygiene: private ledgers named outside "
              ".private-investigations/:", file=sys.stderr)
        for reference in ledger_references:
            print(f"  {reference}", file=sys.stderr)
        return 1
    architecture = root / ARCHITECTURE_PAGE
    if architecture.is_file():
        violations = architecture_page_violations(
            architecture.read_text(encoding="utf-8"))
        if violations:
            print(f"public-tree hygiene: {ARCHITECTURE_PAGE}:", file=sys.stderr)
            for violation in violations:
                print(f"  {violation}", file=sys.stderr)
            print(ARCHITECTURE_HINT, file=sys.stderr)
            return 1
    engineering_failed = False
    for name in ENGINEERING_RULE_PAGES:
        page = root / name
        if not page.is_file():
            continue
        violations = engineering_page_violations(
            page.read_text(encoding="utf-8"))
        if violations:
            print(f"public-tree hygiene: {name}:", file=sys.stderr)
            for violation in violations:
                print(f"  {violation}", file=sys.stderr)
            engineering_failed = True
    if engineering_failed:
        print(ENGINEERING_RULE_HINT, file=sys.stderr)
        return 1
    notes = change_notes(root)
    if notes:
        print("public-tree hygiene: change notes in a page (file:line: note):",
              file=sys.stderr)
        for note in notes:
            print(f"  {note}", file=sys.stderr)
        print(CHANGE_NOTE_HINT, file=sys.stderr)
        return 1
    stale = stale_source_mentions(root)
    if stale:
        print("public-tree hygiene: source files named but not in the tree "
              "(file:line: name):", file=sys.stderr)
        for mention in stale:
            print(f"  {mention}", file=sys.stderr)
        print(SOURCE_MENTION_HINT, file=sys.stderr)
        return 1
    owner_maps = owner_map_violations(root)
    if owner_maps:
        print("public-tree hygiene: owner maps out of step with their units:",
              file=sys.stderr)
        for violation in owner_maps:
            print(f"  {violation}", file=sys.stderr)
        print(OWNER_MAP_HINT, file=sys.stderr)
        return 1
    print("PASS: public tree contains no private investigation files or logs, "
          "ARCHITECTURE.md and its engineering pages stay within their "
          "rules, no page keeps a change log, and named source files and owner maps match the tree")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
