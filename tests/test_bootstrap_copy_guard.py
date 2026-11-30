#!/usr/bin/env python3
"""A PSP build cannot pick the shipping copy of the bootstrap by hand.

TILEFINCH_BOOTSTRAP_SHIPPING_COPY selects the generated files' shipping copy
for host tests (src/bootstrap/README.md). In a PSP build it would let a
validation EBOOT run the shipping copy under natives that still publish the
test probes, so src/js_runtime_internal.h stops that build; host builds and
PSP builds without the define are unaffected. Each case preprocesses one
include of the header.

Usage: test_bootstrap_copy_guard.py C_COMPILER 'INCLUDE_DIR|INCLUDE_DIR|...'
"""
import subprocess
import sys
import unittest

COMPILER = sys.argv.pop(1)
INCLUDES = [path for path in sys.argv.pop(1).split("|") if path]
MESSAGE = "TILEFINCH_BOOTSTRAP_SHIPPING_COPY is for host tests"


def preprocess(*defines):
    return subprocess.run(
        [COMPILER, "-E", "-x", "c", "-", *defines,
         *("-I" + path for path in INCLUDES)],
        input='#include "js_runtime_internal.h"\n',
        capture_output=True, text=True, timeout=60)


class ShippingCopyGuard(unittest.TestCase):
    def test_psp_build_with_shipping_copy_stops(self):
        result = preprocess("-D__PSP__", "-DTILEFINCH_BOOTSTRAP_SHIPPING_COPY=1")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(MESSAGE, result.stderr)

    def test_psp_build_alone_preprocesses(self):
        result = preprocess("-D__PSP__")
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_host_shipping_copy_preprocesses(self):
        result = preprocess("-DTILEFINCH_BOOTSTRAP_SHIPPING_COPY=1")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn(MESSAGE, result.stderr)


if __name__ == "__main__":
    unittest.main()
