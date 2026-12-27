import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import focus
import focus_build


def case(name, **props):
    return {"name": name, "properties": [{"name": k, "value": v} for k, v in props.items()]}


def fixture(root, name, content, suffix=".c"):
    path = (root / "tests" / name).with_suffix(suffix)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content)
    return path.relative_to(root).as_posix()


class SelectionTests(unittest.TestCase):
    def test_direct_source_owners_and_driver_objects(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            build = root / "build"
            source = "src/psp_media_retry.c"
            tests = [case("tilefinch-" + name) for name in focus.CORE]
            for test in tests:
                test["command"] = ["true"]
            tests.append(dict(case("direct"), command=[str(build / "retry")]))
            tests.append(dict(case("driver"), command=["python", "run.py",
                str(build / "retry"), str(build / "unmapped.o")]))
            model = [{"name": "retry", "sources": [{"path": source}],
                      "artifacts": [{"path": "retry"}]}]
            with patch.object(focus_build, "_model", return_value=model):
                graph = focus_build.Graph(root, build, tests)
            self.assertIn("direct", focus.select([source], tests, graph))
            self.assertIsNone(graph.required({"driver"}))

    def test_dev_concurrency_preserves_reservations_and_explicit_settings(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "cmake").symlink_to("/usr/bin/true")
            runner = root / "ctest"
            runner.write_text('#!/bin/sh\necho "level=$CTEST_PARALLEL_LEVEL"\n')
            runner.chmod(0o700)
            env = dict(os.environ, PATH=tmp + os.pathsep + os.environ["PATH"],
                       PSP_BROWSER_BUILD_DIR=tmp, PSP_BROWSER_JOBS="12")
            for key in ("CTEST_PARALLEL_LEVEL", "CMAKE_BUILD_PARALLEL_LEVEL",
                        "TILEFINCH_COMPUTE_ACTIVE"):
                env.pop(key, None)
            for settings, level in [({}, 4), ({"PSP_BROWSER_JOBS": "2"}, 2),
                                    ({"CMAKE_BUILD_PARALLEL_LEVEL": "1"}, 1),
                                    ({"CTEST_PARALLEL_LEVEL": "1"}, 1),
                                    ({"TILEFINCH_COMPUTE_ACTIVE": "1",
                                      "CTEST_PARALLEL_LEVEL": "6"}, 6)]:
                run = subprocess.run(["sh", str(focus.ROOT / "scripts/dev.sh"), "test"],
                                     env={**env, **settings}, text=True,
                                     capture_output=True, check=True)
                self.assertEqual(run.stdout.strip(), f"level={level}")

    def setUp(self):
        self.tests = [case("tilefinch-ui-toast-catalog-tests"),
                      case("tilefinch-embed-sdk-tests"),
                      case("local", LABELS=["ui"], DEPENDS=["setup"]),
                      case("setup", DEPENDS=["before"]),
                      case("before"), case("other")]

    def test_union_and_transitive_prerequisites(self):
        paths = ["tests/test_ui_toast_catalog.py", "examples/embed-sdk/test-display.c"]
        self.assertEqual(focus.select(paths, self.tests),
                         {t["name"] for t in self.tests[:-1]})

    def test_fallback_for_unknown_or_incomplete_inventory(self):
        path = "tests/test_ui_toast_catalog.py"
        for paths in ([], [path, "CMakeLists.txt"], [path, "src/layout_internal.h"],
                      ["src/layout_inline.c"], ["tests/test_ui_toast_catalog.py.bak"]):
            self.assertIsNone(focus.select(paths, self.tests))
        self.assertIsNone(focus.select([path], self.tests[:4]))
        self.tests[0] = case(self.tests[0]["name"], DISABLED=True)
        self.assertIsNone(focus.select([path], self.tests))

    def test_rendering_anchors_and_labels(self):
        core = [case("tilefinch-" + suffix) for suffix in focus.CORE]
        tests = core + [case("tilefinch-invalidation-verify-tests"),
                        case("tilefinch-img-relayout-tests"), case("pixels", LABELS=["visual"]),
                        case("other")]
        for path in ["src/layout_inline.c", "src/image_decode/jpeg_gray_rows.inc", "src/style.c"]:
            self.assertEqual(focus.select([path], tests), {t["name"] for t in tests[:-1]})

    def test_engine_only_skips_the_external_driver_not_pixel_checks(self):
        anchors, labels = focus.RULES[0][1:]
        tests = [case("tilefinch-" + suffix) for suffix in anchors]
        tests += [case("tilefinch-fidelity-floor-tests", LABELS=["fidelity"]),
                  case("tilefinch-reference-query-browser-tests", LABELS=["visual"])]
        self.assertIn("visual", labels)
        self.assertEqual(focus.select(["src/layout_paint.c"], tests),
                         {t["name"] for t in tests[:-1]})
        self.assertIsNone(focus.select(["src/layout.c", "benchmarks/reference_frame.py"], tests))

    def test_private_headers_and_bootstrap_retain_engine_and_direct_tool_checks(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            build = root / "build"
            src = root / "src"
            (src / "bootstrap").mkdir(parents=True)
            header = src / "layout_internal.h"
            header.touch()
            unit = src / "layout.c"
            unit.touch()
            authored = src / "bootstrap/dom.js"
            authored.touch()
            (src / "bootstrap/sources.def").write_text('BOOTSTRAP_SOURCE(x, "dom.js", "x", y)\n')
            analyzer = "tilefinch-game-video-analyzer-tests"
            reference = "tilefinch-reference-worker-browser-tests"
            standalone = {analyzer, reference}
            names = {"tilefinch-" + name for name in focus.ENGINE}
            names.update({"tilefinch-img-relayout-tests", "tilefinch-invalidation-verify-tests",
                          "tilefinch-native-capture-tests", "tilefinch-bootstrap-generated-check",
                          "tilefinch-fidelity-floor-tests", "unlabelled"})
            tests = [case(name, LABELS=[] if name == "unlabelled" else ["visual"])
                     for name in sorted(names | standalone)]
            tool = root / fixture(root, "test_tool", "", ".py")
            for test in tests:
                test["command"] = ["python", str(tool)] if test["name"] == analyzer else ["true"]
            with patch.object(focus_build, "_model", return_value=[]):
                graph = focus_build.Graph(root, build, tests)
            def choose(*files):
                return focus.select([str(p.relative_to(root)) for p in files], tests, graph)
            self.assertIsNone(choose(header))
            dep = build / "CMakeFiles/tilefinch_core.dir/src" / (unit.name + ".o.d")
            dep.parent.mkdir(parents=True)
            dep.write_text(f"layout.o: {unit} {header}.extra\n")
            self.assertIsNone(choose(header))
            dep.write_text(f"layout.o: {unit} {header}\n")
            self.assertEqual(choose(header), names)
            self.assertEqual(choose(header, tool), names | {analyzer})
            self.assertEqual(choose(unit), names - {"unlabelled"})
            self.assertEqual(choose(unit, tool), names - {"unlabelled"} | {analyzer})
            self.assertEqual(choose(authored, src / "generated/js_bootstrap.c",
                                    src / "bootstrap/generated.sha256"), names)
            self.assertIsNone(choose(src / "generated/js_bootstrap.c"))
            self.assertIsNone(choose(header, src / "generated/js_bootstrap.c"))
            self.assertIsNone(choose(src / "bootstrap/intl.js"))
            self.assertIsNone(choose(header, root / "CMakeLists.txt"))
            self.assertIsNone(choose(header, src / "bootstrap/sources.def"))
            self.assertIsNone(choose(src / "bootstrap/unknown.js"))

    def test_shared_aggregate_and_nested_fragment_select_all_modes_even_cold(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            build = root / "build"
            build.mkdir()
            nested = fixture(root, "suites/nested", "", ".inc")
            page = fixture(root, "suites/page", f'#include "{Path(nested).name}"\n', ".inc")
            browser = fixture(root, "test_browser",
                              f'#include "{Path(page).relative_to("tests").as_posix()}"\n')
            exe = str(build / "engine")
            tests = [case("main"), case("page"), case("driver"), case("other")]
            tests[2]["command"] = ["cmake", "-DLAB=" + exe]
            tests[3]["command"] = ["true"]
            (build / "CTestTestfile.cmake").write_text(
                f'add_test("main" "{exe}")\nadd_test("page" "{exe}" "--page")\n')
            model = [{"name": "browser", "sources": [{"path": browser}],
                      "artifacts": [{"path": "engine"}]}]
            with patch.object(focus_build, "_model", return_value=model):
                graph = focus_build.Graph(root, build, tests)
                self.assertEqual(graph.siblings({"main"}), {"main", "page", "driver"})
                for source in (browser, nested):
                    chosen = focus.select([source], tests, graph)
                    self.assertEqual(chosen, {"main", "page", "driver"})
                    self.assertEqual(graph.required(chosen), {"browser"})
                (build / "CTestTestfile.cmake").write_text("")
                with self.assertRaises(ValueError):
                    focus_build.Graph(root, build, tests)

    def test_python_driver_and_fallbacks(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            (root / "tests").mkdir()
            script = root / fixture(root, "test_driver", "", ".py")
            tests = [case("tilefinch-reference-" + x + "-browser-tests")
                     for x in ("capture", "query", "scroll", "long-document", "worker")]
            for test in tests:
                test["command"] = [sys.executable, str(script), test["name"]]
            with patch.object(focus_build, "_model", return_value=[]):
                graph = focus_build.Graph(root, root, tests)
            chosen = focus.select(["tests/" + script.name], tests, graph)
            self.assertEqual(chosen, {t["name"] for t in tests})
            self.assertEqual(graph.required(chosen), set())
            fixture(root, "test_shared", "import " + script.stem, ".py")
            self.assertIsNone(focus.select(["tests/" + script.name], tests, graph))
            orphan = fixture(root, "test_unregistered", "")
            self.assertIsNone(focus.select([orphan], tests, graph))

    def test_cold_tree_builds_only_owners_and_never_borrows_another_tree(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            build = root / "build"
            query = build / ".cmake/api/v1/query"
            query.mkdir(parents=True)
            (query / "codemodel-v2").touch()
            selected = fixture(root, "test_selected", "int main(void){return 0;}\n")
            unrelated = fixture(root, "test_unrelated", "#error unexpected build\n")
            (root / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.20)\nproject(focus C)\nenable_testing()\n"
                f"add_executable(selected {selected})\n"
                f"add_executable(unrelated {unrelated})\n"
                "add_custom_target(tilefinch-test-binaries)\n"
                "add_dependencies(tilefinch-test-binaries selected unrelated)\n"
                "add_test(NAME primary COMMAND selected)\n"
                "add_test(NAME alias COMMAND selected --other)\n"
                "add_test(NAME unrelated_test COMMAND unrelated)\n")
            subprocess.run(["cmake", "-S", str(root), "-B", str(build), "-G", "Unix Makefiles"],
                           check=True)
            with self.assertRaises(ValueError):
                focus_build.Graph(root.parent, build, [])
            with patch.object(focus, "ROOT", root), \
                    patch.object(focus, "changes", return_value={selected}), \
                    patch.object(sys, "argv", ["focus.py", str(build), "HEAD", "--build-jobs", "2"]):
                with patch.object(sys, "argv", sys.argv + ["--list"]):
                    self.assertEqual(focus.main(), 0)
                    self.assertFalse((build / "selected").exists())
                self.assertEqual(focus.main(), 0)
                self.assertTrue((build / "selected").is_file())

    def test_failure_first_keeps_going_and_stays_inside_the_build_tree(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp).resolve()
            log = build / "Testing/Temporary/LastTestsFailed.log"
            log.parent.mkdir(parents=True)
            log.write_text("4:failed\n9:unrelated\n2:stale\n")
            direct = "tilefinch-ui-toast-catalog-tests"
            runner = build / "record.py"
            runner.write_text("import sys\nwith open('order', 'a') as f: f.write(sys.argv[1] + '\\n')\n"
                              "sys.exit(int(sys.argv[1] == 'failed'))\n")
            (build / "CTestTestfile.cmake").write_text("".join(
                f'add_test("{name}" "{sys.executable}" "{runner}" "{name}")\n'
                f'set_tests_properties("{name}" PROPERTIES LABELS "{label}")\n'
                for name, label in [("remaining", "ui"), ("unrelated", "network"),
                                    (direct, "ui"), ("failed", "ui")]))
            with patch.object(focus, "changes", return_value={"tests/test_ui_toast_catalog.py"}), \
                    patch.object(sys, "argv", ["focus.py", tmp]):
                self.assertNotEqual(focus.main(), 0)
            self.assertEqual((build / "order").read_text().splitlines(), ["failed", direct, "remaining"])

    def test_dependencies_and_fixtures_never_split(self):
        names = {t["name"] for t in self.tests}
        self.assertEqual(focus.phases(Path("."), self.tests, names, {"local"}), [names])
        self.tests[2] = case("local", LABELS=["ui"], FIXTURES_REQUIRED=["data"])
        self.assertIsNone(focus.select(["tests/test_ui_toast_catalog.py"], self.tests))

    def test_ctest_runs_prerequisites_and_propagates_failures(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            runner = root / "run.py"
            runner.write_text("import pathlib, sys\n"
                              "pathlib.Path(sys.argv[1]).touch()\n"
                              "sys.exit(int(sys.argv[2]))\n")
            (root / "CTestTestfile.cmake").write_text(
                "".join(f'add_test("{name}" "{Path(sys.executable).as_posix()}" '
                        f'"{runner.as_posix()}" "{marker}" "{code}")\n'
                        for name, marker, code in [("setup", "ran-setup", 0),
                                                  ("other", "unrelated", 0),
                                                  ("tilefinch-compute-tests", "selected", 1)])
                + 'set_tests_properties(tilefinch-compute-tests PROPERTIES DEPENDS "setup")\n')
            with patch.object(focus, "changes", return_value={"scripts/compute.py"}), \
                    patch.object(sys, "argv", ["focus.py", tmp]):
                self.assertNotEqual(focus.main(), 0)
            self.assertTrue((root / "ran-setup").exists())
            self.assertTrue((root / "selected").exists())
            self.assertFalse((root / "unrelated").exists())


if __name__ == "__main__":
    unittest.main()
