"""The validation-log conditional ratchet
(cmake/CheckValidationConditionals.cmake): the tree is within it, the
counter counts what its header says it counts, and one new conditional in
an engine source fails it."""
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
CHECK = ROOT / "cmake/CheckValidationConditionals.cmake"
SWITCH = "TILEFINCH_PSP_VALIDATION_LOG"

# Counted: #ifdef, #ifndef, #if, #elif naming the switch, indented or not,
# in .c, .h and .inc files under the four roots, and a continued directive
# once wherever the switch sits in it. Not counted: #else and #endif, other
# switches, a line that only mentions the switch, generated/ directories,
# other file types, other roots, and src/tf_probe.h.
FIXTURE = {
    # 4 conditionals
    "src/layout.c": f"""
#ifdef {SWITCH}
static int a;
#else
static int b;
#endif
    #  ifndef {SWITCH}
#endif
#if defined(OTHER) \\
    && defined({SWITCH})
#elif !defined({SWITCH}) || defined(OTHER)
#endif
#ifdef OTHER_{SWITCH[:9]}
#endif
/* #ifdef {SWITCH} inside a comment line that does not start with '#' */
static const char *text = "#ifdef {SWITCH}";
""",
    # 1 conditional; the semicolon and brackets must not split the count
    "src/fetch/scheduler.inc": f"""
static int table[2] = {{ 1, 2 }}; static int c;
#if {SWITCH}
#endif
""",
    # 1 conditional
    "internal/include/tilefinch/layout.h": f"""
#if !defined(__PSP__) || defined({SWITCH})
#endif
""",
    # 1 conditional
    "embed/view.c": f"#ifdef {SWITCH}\n#endif\n",
    # 1 conditional
    "include/tilefinch/api.h": f"#ifdef {SWITCH}\n#endif\n",
    # none of these count
    "src/tf_probe.h": f"#ifdef {SWITCH}\n#endif\n",
    "src/generated/js_bootstrap_bytecode.c": f"#ifdef {SWITCH}\n#endif\n",
    "src/notes.md": f"#ifdef {SWITCH}\n",
    "tests/test_layout.c": f"#ifdef {SWITCH}\n#endif\n",
    "src/image.c": f"static int d; /* {SWITCH} */\n#ifdef OTHER\n#endif\n",
}


class ValidationConditionalTests(unittest.TestCase):
    def run_check(self, root, *defines):
        cmake = shutil.which("cmake")
        self.assertIsNotNone(cmake)
        return subprocess.run(
            [cmake, f"-DTILEFINCH_SOURCE_DIR={root}", *defines, "-P",
             str(CHECK)],
            capture_output=True, text=True, timeout=60)

    def write_fixture(self, directory):
        root = pathlib.Path(directory)
        for name, text in FIXTURE.items():
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_text(text)
        return root

    def test_tree_is_within_the_ratchet(self):
        result = self.run_check(ROOT)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_counts_conditionals_and_files(self):
        with tempfile.TemporaryDirectory(prefix="tf-validation-cond-") as directory:
            root = self.write_fixture(directory)
            result = self.run_check(
                root, "-DTILEFINCH_VALIDATION_CONDITIONALS_EXPECT=8;5")
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_a_wrong_expectation_fails(self):
        with tempfile.TemporaryDirectory(prefix="tf-validation-cond-") as directory:
            root = self.write_fixture(directory)
            result = self.run_check(
                root, "-DTILEFINCH_VALIDATION_CONDITIONALS_EXPECT=7;5")
            self.assertNotEqual(result.returncode, 0, result.stdout)

    def copy_sources(self, directory):
        root = pathlib.Path(directory)
        for name in ("src", "embed", "internal", "include"):
            shutil.copytree(
                ROOT / name, root / name,
                ignore=shutil.ignore_patterns("*.js", "*.md", "*.sha256"))
        return root

    def limits(self):
        """(count, limit, files, file_limit) from the check's own report."""
        result = self.run_check(ROOT)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        report = result.stdout + result.stderr
        match = re.search(
            r"Validation-log conditionals: (\d+)/(\d+) in (\d+)/(\d+) files",
            report)
        self.assertIsNotNone(match, report)
        return tuple(int(group) for group in match.groups())

    def test_a_new_conditional_fails(self):
        # A tree below its limit has slack; add one conditional more than
        # the slack to an engine source.
        count, limit, _files, _file_limit = self.limits()
        with tempfile.TemporaryDirectory(prefix="tf-validation-cond-") as directory:
            root = self.copy_sources(directory)
            layout = root / "src/layout.c"
            addition = f"\n#ifdef {SWITCH}\nstatic int tf_new_report;\n#endif\n"
            layout.write_text(
                layout.read_text() + addition * (limit - count + 1))
            result = self.run_check(root)
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertIn("conditionals grew", result.stderr)

    def test_too_many_files_fail(self):
        # One conditional in each of one file more than the file limit: the
        # conditional limit is not reached, the file limit is.
        _count, limit, _files, file_limit = self.limits()
        if file_limit + 1 > limit:
            self.skipTest("the conditional limit trips before the file limit")
        with tempfile.TemporaryDirectory(prefix="tf-validation-cond-") as directory:
            root = pathlib.Path(directory)
            (root / "src").mkdir()
            for index in range(file_limit + 1):
                (root / f"src/unit_{index}.c").write_text(
                    f"#ifdef {SWITCH}\nstatic int report;\n#endif\n")
            result = self.run_check(root)
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertIn("Files with a validation-log conditional grew",
                          result.stderr)


if __name__ == "__main__":
    unittest.main()
