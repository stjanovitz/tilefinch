"""Select an edit-loop subset from the configured CTest inventory, never a release gate."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys

from focus_build import Graph

ROOT = Path(__file__).resolve().parents[1]
CORE = {"foundation-tests", "web-runtime-tests", "browser-engine-tests",
        "layout-tests", "scroller-focus-tests"}
RENDER = {"layout", "visual", "style", "image", "fidelity", "navigation",
          "reader", "javascript", "journey", "web-platform", "font", "dom", "lab"}
REFERENCE = re.compile(r"tilefinch-reference-(capture|scroll|query|worker|long-document)-browser-tests")
VIDEO_ANALYZER = "tilefinch-game-video-analyzer-tests"
BOOTSTRAP_OUTPUTS = {"src/generated/js_bootstrap.c", "src/generated/js_bootstrap_bytecode.c",
                     "src/bootstrap/generated.sha256"}
ENGINE = CORE | {"navigation-load-tests", "js-responsiveness-tests"}
RULES = [
    (r"src/(?:layout|style|image)\w*(?:/[\w/]+)?\.(?:c|inc)",
     CORE | {"invalidation-verify-tests", "img-relayout-tests"}, RENDER),
    (r"src/(?:psp_)?youtube\w*(?:/[\w/]+)?\.(?:c|inc)",
     CORE | {"youtube-navigation-journey", "youtube-login-journey"},
     {"youtube", "media", "ui", "navigation", "journey", "profile", "provider"}),
    (r"src/(?:navigation/[\w/]+|browser_engine/[\w/]+|controller|document\w*)\.(?:c|inc)",
     ENGINE, RENDER | {"resources", "input", "forms", "streaming", "memory", "session"}),
    (r"src/js_(?:dom|runtime|fetch|event|script|web)\w*(?:/[\w/]+)?\.(?:c|inc)",
     ENGINE, RENDER | {"script", "network", "async", "fetch", "memory", "bootstrap"}),
    (r"src/(?:psp_)?(?:media|video|audio)\w*(?:/[\w/]+)?\.(?:c|inc)",
     CORE, {"media", "audio", "youtube", "swdec", "journey", "streaming"}),
    (r"examples/embed-sdk/test-display\.c", {"embed-sdk-tests"}, {"embedder"}),
    (r"tests/test_ui_toast_catalog\.py", {"ui-toast-catalog-tests"}, {"ui"}),
    (r"(?:scripts/compute|tests/test_compute)\.py", {"compute-tests"}, set()),
]


def changes(base):
    def git(*args):
        return subprocess.check_output(["git", *args], cwd=ROOT)

    revision = git("rev-parse", "--verify", "--end-of-options",
                   base + "^{commit}").decode().strip()
    # Include both ends of renames, staged and unstaged edits, and new files.
    raw = git("diff", "--no-renames", "--name-only", "-z", revision, "--")
    raw += git("ls-files", "--others", "--exclude-standard", "-z")
    return {path.decode(errors="surrogateescape") for path in raw.split(b"\0") if path}


def select(paths, tests, graph=None, direct=None):
    """Return None for full-suite fallback, including missing anchors."""
    by_name = {test["name"]: {p["name"]: p["value"] for p in test["properties"]}
               for test in tests}
    if not paths or len(by_name) != len(tests):
        return None
    wanted, labels = set(), set()
    paths = set(paths)
    scripts = {p for p in paths if re.fullmatch(r"src/bootstrap/[\w-]+\.js", p)}
    headers = {p for p in paths if re.fullmatch(
        r"(?:src/[\w/]+_internal|internal/include/tilefinch/\w+)\.h", p)}
    if paths & BOOTSTRAP_OUTPUTS and not scripts:
        return None
    broad = bool(headers or scripts)
    if broad:
        # The reference environment mirrors the locale bootstrap. A manifest
        # edit or a generated-only change also needs the complete gate.
        if (not graph or "src/bootstrap/intl.js" in scripts
                or (headers and not graph.engine_headers(headers))
                or not all(graph.authored_bootstrap(p) for p in scripts)):
            return None
        if scripts:
            paths -= BOOTSTRAP_OUTPUTS
            wanted.add("tilefinch-bootstrap-generated-check")
            if direct is not None:
                direct.add("tilefinch-bootstrap-generated-check")
        paths -= headers | scripts
    for path in paths:
        if graph and path.startswith("src/") and path.endswith(".c"):
            owners = graph.owners(path)
            wanted.update(owners)
            if direct is not None:
                direct.update(owners)
        for pattern, anchors, groups in RULES:
            if re.fullmatch(pattern, path):
                wanted.update("tilefinch-" + name for name in anchors)
                if direct is not None:
                    direct.update("tilefinch-" + name for name in anchors - CORE)
                labels.update(groups)
                break
        else:
            if broad and path.endswith(".c") and path in graph.engine_sources:
                continue
            if not graph or not re.fullmatch(r"tests/(?:test_\w+\.(?:py|c)|suites/[\w/]+\.inc)", path):
                return None
            owners = graph.owners(path)
            if not owners:
                return None
            wanted.update(owners)
            if direct is not None:
                direct.update(owners)
    if any(name not in by_name or by_name[name].get("DISABLED") for name in wanted):
        return None
    if graph:
        # The main engine executables run different cases under flags and
        # through drivers (including the invalidation and page-data checks).
        wanted.update(graph.siblings(wanted))
    # Broad edits keep all engine consumers, including unlabelled tests.
    # The synthetic video analyzer and Chromium driver do not exercise the
    # engine. Never drop a direct owner, prerequisite or pixel comparison.
    wanted.update(name for name, props in by_name.items()
                  if (broad or labels.intersection(props.get("LABELS", [])))
                  and name != VIDEO_ANALYZER and not REFERENCE.fullmatch(name))
    # CTest adds fixture setup/cleanup automatically, but not DEPENDS.
    pending = list(wanted)
    while pending:
        props = by_name[pending.pop()]
        if any(k.startswith("FIXTURES_") for k in props):
            return None
        for dep in props.get("DEPENDS", []):
            if dep not in by_name or by_name[dep].get("DISABLED"):
                return None
            if dep not in wanted:
                pending.append(dep)
                wanted.add(dep)
    return wanted


def phases(build, tests, wanted, direct):
    # Never partition a full gate or let a priority hint split a dependency.
    if wanted is None or any(p["name"] == "DEPENDS" or p["name"].startswith("FIXTURES_")
                             for t in tests if t["name"] in wanted for p in t["properties"]):
        return [wanted]
    try:
        lines = (build / "Testing/Temporary/LastTestsFailed.log").read_text().splitlines()
    except (OSError, UnicodeError):
        lines = []
    failed = {line.partition(":")[2] for line in lines} & wanted
    return [group for group in (failed, direct - failed, wanted - direct - failed) if group]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build")
    parser.add_argument("base", nargs="?", default="HEAD")
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--build-jobs", type=int)
    args = parser.parse_args()
    build = Path(args.build).resolve()
    cmd = ["ctest", "--test-dir", str(build)]
    def inventory():
        return json.loads(subprocess.check_output(cmd + ["--show-only=json-v1"]))["tests"]

    tests = inventory()
    if not tests:
        sys.exit("No tests registered; configure a host build first")
    paths = changes(args.base)
    graph = None
    if args.build_jobs is not None:
        if args.build_jobs < 1:
            parser.error("positive job count required")
        try:
            graph = Graph(ROOT, build, tests)
        except (ValueError, KeyError, OSError, TypeError):
            print("No usable CMake model; building the complete test target.", flush=True)
    direct = set()
    wanted = None if args.build_jobs and not graph else select(paths, tests, graph, direct)
    if args.list:
        for test in tests:
            if wanted is None or test["name"] in wanted:
                print(test["name"])
        return 0
    if args.build_jobs:
        targets = graph.required(wanted) if graph and wanted else None
        if targets is None:
            targets = {"tilefinch-test-binaries"}
        if targets:
            status = subprocess.call(["cmake", "--build", str(build), "-j", str(args.build_jobs),
                                      "--target", *sorted(targets)])
            if status:
                return status
            current = inventory()
            if (len(current) != len(tests)
                    or {t["name"] for t in current} != {t["name"] for t in tests}
                    or any(not t.get("command") for t in current
                           if wanted is None or t["name"] in wanted)):
                sys.exit("Test inventory changed or missing commands; rerun after configuration")
            if wanted and any(not t.get("command") for t in tests):
                rebuilt = Graph(ROOT, build, current)
                if (select(paths, current, rebuilt) != wanted
                        or ("tilefinch-test-binaries" not in targets
                            and rebuilt.required(wanted) != targets)):
                    sys.exit("Test ownership changed during the build; rerun focus")
    if wanted is None:
        print("No narrow selection for these changes; running the full suite.", flush=True)
    else:
        print(f"Edit loop only: {len(wanted)}/{len(tests)} tests selected. "
              "Run the full gate before integration.", flush=True)
    status = 0
    for group in phases(build, tests, wanted, direct):
        pattern = [] if group is None else ["-R", "^(" + "|".join(map(re.escape, sorted(group))) + ")$"]
        result = subprocess.call(cmd + pattern + ["--output-on-failure", "--no-tests=error"])
        status = status or result  # finish all selected groups even after a failure
    return status


if __name__ == "__main__":
    sys.exit(main())
