"""Opt-in, same-checkout checkpoints for the release host suite only."""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build-preset-release"
LIFETIME = 4 * 60 * 60
BROWSER = re.compile(r"tilefinch-reference-(capture|query|scroll|worker|long-document)-browser-tests")


def inventory(build):
    data = subprocess.check_output(["ctest", "--test-dir", build, "--show-only=json-v1"])
    tests = json.loads(data)["tests"]
    if not tests or len({t["name"] for t in tests}) != len(tests):
        raise ValueError("expected a nonempty inventory with unique test names")
    return tests


def groups(tests):
    # Split only standalone serial fixtures. Keep every dependency, fixture,
    # resource lock and parallel worker in the same CTest invocation otherwise.
    host, browsers = {}, {}
    for test in tests:
        name = test["name"]
        props = {p["name"]: p["value"] for p in test["properties"]}
        if any(p.startswith("FIXTURES_") or p == "DEPENDS" for p in props):
            raise ValueError("inter-test dependencies require an unsplit run (omit --resume)")
        if BROWSER.fullmatch(name) and props.get("RUN_SERIAL") and not props.get("DISABLED"):
            browsers[name] = False
        else:
            host[name] = bool(props.get("DISABLED"))
    if not host or all(host.values()):
        raise ValueError("no active host tests")
    yield "host", host, (["-E", "^(" + "|".join(browsers) + ")$"] if browsers else [])
    for name in sorted(browsers):
        yield name, {name: False}, ["-R", f"^{name}$"]


def verify_report(path, expected):
    suite = ET.parse(path).getroot()
    cases = suite.findall("testcase")
    if suite.tag != "testsuite" or len(cases) != len(expected):
        raise ValueError("incomplete CTest report")
    pending = expected.copy()
    for case in cases:
        name = case.get("name")
        if name not in pending:
            raise ValueError("unknown or repeated test")
        status = "disabled" if pending.pop(name) else "run"
        if case.get("status") != status or any(case.find(k) is not None
                                               for k in ("skipped", "failure", "error")):
            raise ValueError(f"not verified: {name}")


def digest_files(paths, settings):
    digest = hashlib.sha256(json.dumps(settings, sort_keys=True).encode())
    seen = set()

    def add(path):
        if path in seen or path.name == "__pycache__":
            return
        seen.add(path)
        digest.update(os.fsencode(path) + b"\0")
        if path.is_symlink():
            add(path.resolve(strict=True))
        elif path.is_dir():
            for child in sorted(path.iterdir()):
                add(child)
        elif path.is_file():
            digest.update(str(path.stat().st_mode).encode() + b"\0")
            content = hashlib.sha256()
            with path.open("rb") as stream:
                for chunk in iter(lambda: stream.read(256 * 1024), b""):
                    content.update(chunk)
            digest.update(content.digest())
        else:
            raise ValueError(f"missing or unsupported checkpoint input: {path.name}")

    for path in sorted(paths):
        add(path)
    return digest.hexdigest()


def browser_inputs():
    # The regular fixtures launch headless shell; the worker launches full
    # Chromium. Resolve packages as both the Python probes and JS driver do.
    for directory in (BUILD, ROOT / "benchmarks"):
        output = subprocess.check_output(["node", "-e", """
            console.log(JSON.stringify([require.resolve('playwright/package.json'),
                require.resolve('playwright-core/package.json'),
                require('playwright').chromium.executablePath()]))"""], cwd=directory)
        package, core, executable = map(Path, json.loads(output))
        yield package.parent
        yield core.parent
        override = os.environ.get("PLAYWRIGHT_CHROMIUM_EXECUTABLE_PATH")
        if override:
            yield Path(override)
        revision = next((p for p in executable.parents if p.name.startswith("chromium-")), None)
        if revision is None:
            raise ValueError("unrecognized browser location; omit --resume")
        yield revision
        shell = revision.with_name(revision.name.replace("chromium-", "chromium_headless_shell-"))
        if shell.exists() or not override:
            yield shell


def fingerprint(tests, commit, jobs):
    git = ["git", "-C", ROOT]
    if (subprocess.check_output([*git, "rev-parse", "HEAD"], text=True).strip() != commit
            or subprocess.check_output([*git, "status", "--porcelain"])):
        raise ValueError("release checkout changed")
    paths = {BUILD / "CMakeCache.txt", ROOT / "fidelity/captures", ROOT / "fidelity/references"}
    tracked = subprocess.check_output([*git, "ls-files", "-z"])
    paths.update(ROOT / os.fsdecode(p) for p in tracked.split(b"\0") if p)
    for key in ("TILEFINCH_PROOF_ENVELOPE", "TILEFINCH_PROOF_WRONG_ENVELOPE", "TILEFINCH_PROOF_PACKAGE"):
        if os.environ.get(key):
            paths.add(Path(os.environ[key]))
    cache = (BUILD / "CMakeCache.txt").read_text()
    if "TILEFINCH_ENABLE_PRIVATE_TESTS:BOOL=ON" in cache:
        paths.add(Path(re.search(r"^TILEFINCH_PRIVATE_TESTS_DIR:PATH=(.+)$", cache, re.M)[1]))
        paths.update((ROOT / ".private-investigations/performance").glob("*/*/suite"))
    if any(BROWSER.fullmatch(test["name"]) for test in tests):
        paths.update(browser_inputs())
    for tool in ("cmake", "ctest", "node", "openssl", "cc", "c++", "make"):
        if shutil.which(tool):
            paths.add(Path(shutil.which(tool)))
    for test in tests:
        if not test.get("command"):
            raise ValueError(f"test command missing: {test['name']}")
        paths.add(Path(test["command"][0]))
        for arg in test["command"][1:]:
            if arg.startswith("-D") and "=" in arg:
                arg = arg.split("=", 1)[1]
            for value in re.split("[;|]", arg):
                path = Path(value)
                # Lab frame dumps and SDL smoke logs are outputs, not inputs.
                if not path.is_absolute() or path.suffix in (".txt", ".ppm") and BUILD in path.parents:
                    continue
                if path.is_file() or path.is_relative_to(BUILD / "_deps"):
                    paths.add(path)
    for name in ("*.dylib", "*.so*", "*.a", "generated", "frontends/*.app/Contents/Resources"):
        paths.update(BUILD.glob(name))
    return digest_files(paths, [str(ROOT), str(BUILD), commit, jobs, tests,
                                platform.platform(), sys.version, dict(os.environ)])


def checkpoint(key, group, timestamp):
    return hashlib.sha256(f"{key}:{group}:{timestamp}".encode()).hexdigest()


def run(build, jobs, identify, plan):
    folder = build / "Testing" / "release-checkpoints"
    folder.mkdir(mode=0o700, parents=True, exist_ok=True)
    if folder.is_symlink() or folder.stat().st_uid != os.getuid() or folder.stat().st_mode & 0o077:
        raise ValueError("checkpoint directory must be private")
    with (folder / "lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        key = identify()
        start = int(time.time())
        for group, expected, selection in plan:
            receipt = folder / group
            if receipt.is_file() and not receipt.is_symlink() and receipt.stat().st_size < 100:
                stamp, _, token = receipt.read_bytes().partition(b":")
                if stamp.isdigit() and 0 <= start - int(stamp) < LIFETIME and (
                        token == checkpoint(key, group, int(stamp)).encode()):
                    print(f"Resuming {group}: {len(expected)} registrations verified earlier", flush=True)
                    continue
            receipt.unlink(missing_ok=True)
            with tempfile.TemporaryDirectory(dir=folder) as temp:
                report = Path(temp) / "tests.xml"
                result = subprocess.run(["ctest", "--test-dir", build, "-j", str(jobs),
                                         "--output-on-failure", "--output-junit", report, *selection])
                if result.returncode:
                    return result.returncode
                verify_report(report, expected)
                if key != identify():
                    raise ValueError("host inputs changed during verification")
                pending = Path(temp) / "receipt"
                pending.write_text(f"{start}:{checkpoint(key, group, start)}")
                pending.replace(receipt)
        return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--jobs", required=True, type=int)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    # Do not pass a different invocation ID on each retry to any test/tool.
    os.environ.pop("CODEX_TOOL_CALL_ID", None)
    tests = inventory(BUILD)
    plan = list(groups(tests))

    def identify():
        current = inventory(BUILD)
        if tests != current:
            raise ValueError("test inventory changed")
        return fingerprint(current, args.commit, args.jobs)

    return run(BUILD, args.jobs, identify, plan)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, ET.ParseError, subprocess.CalledProcessError) as error:
        sys.exit(f"release verification: {error}")
