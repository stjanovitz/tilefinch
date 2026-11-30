#!/usr/bin/env python3
"""Every input the bootstrap generator refuses, it refuses.

The generator blanks each //#if TEST_PROBES ... //#endif region out of the
shipping copy of the bootstrap (src/bootstrap/README.md). A region it
misreads, or one whose removal leaves the shipping copy broken, breaks
only the binary people install, so it refuses such input instead. Each
case below edits one module of a copy of src/bootstrap, runs the
generator into a scratch directory, and expects exit 1 and the refusal's
message; the unedited copy must generate.

Usage: test_bootstrap_generator_refusals.py GENERATOR SOURCE_DIR
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

GENERATOR, SOURCE = sys.argv.pop(1), pathlib.Path(sys.argv.pop(1))

# opfs.js has one region: the buffer census.
REGION_BEGIN = "  //#if TEST_PROBES\n"
REGION_END = "  //#endif\n"
REGION_BODY = "  let bufferGrowths = 0, bufferCopiedBytes = 0;\n"


def replace_once(text, old, new):
    assert text.count(old) >= 1, old
    return text.replace(old, new, 1)


class GeneratorRefusals(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.temp.name)
        self.source = self.root / "bootstrap"
        shutil.copytree(SOURCE, self.source)

    def tearDown(self):
        self.temp.cleanup()

    def generate(self):
        return subprocess.run(
            [GENERATOR, str(self.source), str(self.root / "js_bootstrap.c"),
             str(self.root / "js_bootstrap_bytecode.c")],
            capture_output=True, text=True, timeout=60)

    def edit(self, module, change):
        path = self.source / module
        path.write_text(change(path.read_text()))

    def refuses(self, module, change, message):
        self.edit(module, change)
        result = self.generate()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn(message, result.stderr)
        self.assertFalse((self.root / "js_bootstrap.c").exists()
                         and (self.root / "js_bootstrap_bytecode.c").exists())

    def test_unedited_sources_generate(self):
        result = self.generate()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("modules differ in the shipping copy", result.stdout)

    def test_unknown_directive(self):
        self.refuses("opfs.js", lambda t: replace_once(
            t, REGION_END, REGION_END + "  //#else\n"),
            "unknown directive (only //#if TEST_PROBES and //#endif)")

    def test_nested_region(self):
        self.refuses("opfs.js", lambda t: replace_once(
            t, REGION_BEGIN, REGION_BEGIN + REGION_BEGIN),
            "test-probe regions do not nest")

    def test_unclosed_region(self):
        def drop_last_endif(text):
            at = text.rindex("//#endif\n")
            return text[:at] + text[at + len("//#endif"):]
        self.refuses("opfs.js", drop_last_endif,
                     "//#if TEST_PROBES is never closed")

    def test_endif_without_if(self):
        self.refuses("opfs.js", lambda t: replace_once(t, REGION_BEGIN, "\n"),
                     "//#endif without //#if TEST_PROBES")

    def test_residual_probe_flag(self):
        self.refuses("opfs.js", lambda t: t + (
            "\n(() => { if (globalThis.__tilefinchTestProbes) "
            "globalThis.x = 1; })();\n"),
            "the shipping copy still names testProbes")

    def test_residual_test_hook_names(self):
        for module, name in (("compat.js", "profileDrawPhases"),
                             ("compat.js", "xhrDiagnosticAdd"),
                             ("dom.js", "wrapperTrace"),
                             ("motion.js", "motionScanCount")):
            with self.subTest(name=name):
                self.setUp()
                self.refuses(module, lambda t: t + (
                    "\n(() => { globalThis.y = '%s'; })();\n" % name),
                    "the shipping copy still names %s" % name)
                self.tearDown()

    def test_spaced_directive(self):
        # `// #if TEST_PROBES` is refused, not read as a directive: a
        # region the generator would leave in shipping must not look like
        # one it removes.
        self.refuses("opfs.js", lambda t: replace_once(replace_once(
            t, REGION_BEGIN, "  // #if TEST_PROBES\n"),
            REGION_END, "  // #endif\n"),
            "with no blank after //")

    def test_directive_after_code(self):
        self.refuses("opfs.js", lambda t: t + (
            "\nglobalThis.q = 1; //#if TEST_PROBES\n"),
            "a test-probe directive must be a line of its own")

    def test_directive_in_template_literal(self):
        self.refuses("opfs.js", lambda t: t + (
            "\n(() => { const t = `a\n//#if TEST_PROBES\nsecret\n//#endif\n"
            "b`; globalThis.__t = t; })();\n"),
            "test-probe directive inside a template literal")

    def test_directive_in_block_comment(self):
        self.refuses("opfs.js", lambda t: t + (
            "\n/* a comment\n//#if TEST_PROBES\n*/\n"),
            "test-probe directive inside a block comment")

    def test_region_binding_used_outside(self):
        # The review's input: a region declares the name, code after it
        # still uses it, and only the shipping copy fails (ReferenceError).
        self.refuses("opfs.js", lambda t: replace_once(replace_once(
            t, REGION_BODY, REGION_BODY + "  const onlyInRegion = 1;\n"),
            REGION_END, REGION_END + "  globalThis.__d = () => onlyInRegion;\n"),
            "'onlyInRegion' is declared only inside a test-probe region")

    def test_region_declarator_in_a_list(self):
        self.refuses("opfs.js", lambda t: t + (
            "\n(() => {\n  const kept = 1,\n  //#if TEST_PROBES\n"
            "    regionOnly = 2,\n  //#endif\n    alsoKept = 3;\n"
            "  globalThis.__d = () => kept + regionOnly + alsoKept;\n})();\n"),
            "'regionOnly' is declared only inside a test-probe region")

    def test_region_function_used_outside(self):
        self.refuses("scheduler.js", lambda t: t + (
            "\n(() => {\n  //#if TEST_PROBES\n  function regionHelper() {}\n"
            "  //#endif\n  globalThis.__d = regionHelper;\n})();\n"),
            "'regionHelper' is declared only inside a test-probe region")

    def test_contextual_words_can_be_region_bindings(self):
        # These are ordinary variable names in a strict, synchronous IIFE.
        # The generator must not mistake their contextual use for a keyword.
        names = "get", "set", "async", "of", "await", "undefined"
        for name in names:
            with self.subTest(name=name):
                # Isolate the lexical binding from any ordinary use of the
                # same global elsewhere in the original module.
                self.refuses("opfs.js", lambda _: (
                    "(() => {\n  'use strict';\n  //#if TEST_PROBES\n"
                    f"  const {name} = () => 42;\n  //#endif\n"
                    f"  globalThis.__d = {name}();\n}})();\n"),
                    f"'{name}' is declared only inside a test-probe region")

    def test_region_declarator_named_of_without_initializer(self):
        self.refuses("opfs.js", lambda _: (
            "(() => {\n  //#if TEST_PROBES\n  let of;\n  //#endif\n"
            "  globalThis.__d = of;\n})();\n"),
            "'of' is declared only inside a test-probe region")

    def test_region_names_that_stay_bound_are_accepted(self):
        # Shadowing names a region declares as the code outside does, and
        # a region using bindings from outside it, are fine.
        self.edit("opfs.js", lambda t: t + (
            "\n(() => {\n  const outer = 1;\n  //#if TEST_PROBES\n"
            "  for (const key of [outer]) globalThis.__k = key;\n"
            "  //#endif\n  for (const key of [2]) globalThis.__k = key;\n"
            "})();\n"))
        result = self.generate()
        self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == "__main__":
    unittest.main()
