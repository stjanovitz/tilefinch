"""Resolve CTest commands against the local CMake target graph for dev.sh focus."""
from collections import defaultdict
import json
from pathlib import Path
import re


def _model(root, build):
    reply = build / ".cmake/api/v1/reply"
    index = json.loads(max(reply.glob("index-*.json")).read_text())
    model = json.loads((reply / index["reply"]["codemodel-v2"]["jsonFile"]).read_text())
    for key, folder in (("source", root), ("build", build)):
        if Path(model["paths"][key]).resolve() != folder:
            raise ValueError("foreign build tree")
    config, = model["configurations"]
    targets = {t["id"]: t for t in config["targets"]}

    def read(target):
        return json.loads((reply / target["jsonFile"]).read_text())

    aggregate, = (t for t in targets.values() if t["name"] == "tilefinch-test-binaries")
    for dependency in read(aggregate)["dependencies"]:
        yield read(targets[dependency["id"]])


def _cold_commands(build):
    # CTest omits command entirely for missing executables. Accept only a
    # literal name/path from the generated files, never evaluate CMake here.
    pattern = re.compile(r'^add_test\("([^"\\]+)" "([^"\\]+)"', re.M)
    for folder in (build, build / "frontends", build / "embed", build / "private-tests",
                   build / "examples/core-embedder"):
        path = folder / "CTestTestfile.cmake"
        if path.is_file():
            yield from pattern.findall(path.read_text())


class Graph:
    def __init__(self, root, build, tests):
        self.root = root
        self.build = build
        self.sources = defaultdict(set)
        self.commands = {}
        self.executables = {}
        self.programs = defaultdict(set)
        self.users = defaultdict(set)
        self.targets = set()
        self.indexed = False
        self.engine_sources = set()
        for target in _model(root, build):
            name = target["name"]
            self.targets.add(name)
            for artifact in target.get("artifacts", []):
                self.executables[str(build / artifact["path"])] = name
            for source in target.get("sources", []):
                if name == "tilefinch_core":
                    self.engine_sources.add(source["path"])
                elif source["path"].startswith(("tests/", "src/")):
                    self.sources[source["path"]].add(name)

        missing = dict(_cold_commands(build)) if any(not t.get("command") for t in tests) else {}
        for test in tests:
            name = test["name"]
            cmd = test.get("command") or [missing.get(name, "")]
            if not test.get("command") and cmd[0] not in self.executables:
                raise ValueError("unresolved CTest command")
            self.commands[name] = cmd
            for arg in cmd:
                if arg.startswith("-D") and "=" in arg:
                    arg = arg.split("=", 1)[1]
                if arg in self.executables:
                    program = self.executables[arg]
                    self.programs[name].add(program)
                    self.users[program].add(name)
                if arg.startswith(str(root / "tests") + "/"):
                    self.users[str(Path(arg).relative_to(root))].add(name)

    def siblings(self, names):
        return {other for name in names for program in self.programs[name]
                for other in self.users[program]}

    def engine_headers(self, headers):
        # Positive evidence only: a missing depfile must never prove that
        # a header is unused. A hit keeps *all* engine consumers in scope.
        if not all((self.root / path).is_file() for path in headers):
            return False
        # Match whole dependency tokens, including escaped spaces. In
        # particular, a similarly named file with an extra suffix is not proof.
        pending = {str(self.root / path).replace(" ", "\0").encode() for path in headers}
        try:
            for dep in (self.build / "CMakeFiles/tilefinch_core.dir").rglob("*.o.d"):
                pending.difference_update(dep.read_bytes().replace(b"\\ ", b"\0").split())
                if not pending:
                    return True
        except OSError:
            pass
        return False

    def authored_bootstrap(self, path):
        source = self.root / path
        try:
            manifest = (source.parent / "sources.def").read_text()
        except OSError:
            return False
        return source.is_file() and bool(re.search(
            r'^\s*BOOTSTRAP_(?:SOURCE|DIAGNOSTIC)\(\w+,\s*"' + re.escape(source.name) + '"',
            manifest, re.M))

    def owners(self, path):
        if path.endswith(".py"):
            # Some registered test scripts also supply shared test classes.
            module = Path(path).stem
            if any(module in p.read_text() for p in (self.root / "tests").glob("*.py")
                   if p.stem != module):
                return set()
            return self.users[path]
        if path.endswith(".inc") and not self.indexed:
            self._index_includes()
            self.indexed = True
        return {name for program in self.sources[path] for name in self.users[program]}

    def _index_includes(self):
        # Test suites are often fragments included by several different
        # aggregate executables. Walk from actual targets, not filename stems.
        pending = [(source, target) for source, targets in self.sources.items()
                   for target in targets if source.endswith(".c")]
        while pending:
            source, target = pending.pop()
            path = self.root / source
            if not path.is_file():
                continue
            for include in re.findall(rb'^\s*#\s*include\s*"([^"]+\.inc)"', path.read_bytes(), re.M):
                child = (path.parent / include.decode()).resolve()
                if not child.is_relative_to(self.root / "tests"):
                    continue
                key = str(child.relative_to(self.root))
                if target not in self.sources[key]:
                    self.sources[key].add(target)
                    pending.append((key, target))

    def required(self, names):
        targets = set()
        for name in names:
            cmd = self.commands[name]
            if not cmd[0] or (cmd[0].startswith(str(self.build) + "/")
                              and cmd[0] not in self.executables):
                return None
            targets.update(self.programs[name])
            # Object-library inputs may appear only as a driver argument.
            # Never test an old object just because the driver is up to date.
            for arg in cmd[1:]:
                if arg.startswith("-D") and "=" in arg:
                    arg = arg.split("=", 1)[1]
                if any(p.startswith(str(self.build) + "/") and p.endswith((".o", ".obj"))
                       and p not in self.executables for p in arg.split(";")):
                    return None
            # Drivers taking the tree rather than an executable path launch
            # labs or install the SDK by name.
            if str(self.build) in cmd and not self.programs[name]:
                if Path(cmd[0]).name not in {"run-actionable-page-qualification.sh",
                                             "run-interactive-acceptance.sh",
                                             "run-web-platform-correctness.sh",
                                             "run-pressure-qualification.sh"}:
                    return None
                targets.update(("psp-browser-lab", "psp-browser-interactive-lab"))
            if "-DBUILD_DIR=" + str(self.build) in cmd:
                targets.add("tilefinch_embed")
        # Unix Makefiles traverse the same common build graph separately
        # for every target. A single aggregate is faster for broad edits.
        if len(targets) > 2 and not (self.build / "build.ninja").is_file():
            return None
        return targets if targets <= self.targets else None
