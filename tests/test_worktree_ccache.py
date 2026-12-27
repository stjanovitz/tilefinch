"""Opt-in host compiler-cache smoke test, using only disposable trees."""
from pathlib import Path
import subprocess
import tempfile
import time
import unittest


class WorktreeCache(unittest.TestCase):
    def test_reuse_and_dependency_tracking(self):
        module = Path(__file__).resolve().parents[1] / "cmake/TilefinchCompilerCache.cmake"
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp).resolve()
            cache = base / "shared cache"
            for name in ("first", "second"):
                tree = base / name
                build = tree / "build"
                tree.mkdir()
                (tree / "CMakeLists.txt").write_text(f"""
cmake_minimum_required(VERSION 3.21)
project(probe C)
set(PSP_BROWSER_USE_COMPILER_CACHE ON)
add_library(freetype STATIC font.c)
set(EXTRA 0 CACHE STRING "Probe variant")
target_compile_definitions(freetype PRIVATE EXTRA=${{EXTRA}})
add_library(tilefinch_brotli_decode STATIC EXCLUDE_FROM_ALL font.c)
set_property(TARGET tilefinch_brotli_decode PROPERTY C_COMPILER_LAUNCHER "custom")
include("{module.as_posix()}")
get_target_property(launcher tilefinch_brotli_decode C_COMPILER_LAUNCHER)
if(NOT launcher STREQUAL "custom")
    message(FATAL_ERROR "explicit launcher replaced")
endif()
add_executable(probe probe.c)
target_link_libraries(probe PRIVATE freetype)
""")
                (tree / "probe.c").write_text(
                    'int font(void);\nint main(void) { return font(); }\n')
                (tree / "font.c").write_text(
                    '#include "value.h"\nint font(void) { return VALUE + EXTRA; }\n')
                header = tree / "value.h"
                header.write_text("#define VALUE 0\n")
                subprocess.run(["cmake", "-S", tree, "-B", build,
                                f"-DTILEFINCH_WORKTREE_CCACHE={cache}"], check=True)
                subprocess.run(["cmake", "--build", build], check=True)
                subprocess.run([build / "probe"], check=True)
            stats = subprocess.check_output(
                ["ccache", "-d", cache, "--print-stats"], text=True)
            counts = dict(line.split() for line in stats.splitlines())
            self.assertEqual(int(counts["preprocessed_cache_hit"]), 2)
            # A hit must leave dependencies pointing into the second checkout.
            time.sleep(1.05)  # Some Make versions compare whole seconds only.
            header.write_text("#define VALUE 17\n")
            subprocess.run(["cmake", "--build", build], check=True)
            self.assertEqual(subprocess.call([build / "probe"]), 17)
            subprocess.run(["cmake", "-S", tree, "-B", build, "-DEXTRA=2"], check=True)
            # Force a lookup for the changed flags even on coarse-mtime Make.
            subprocess.run(["cmake", "--build", build, "--clean-first"], check=True)
            self.assertEqual(subprocess.call([build / "probe"]), 19)
            subprocess.run([base / "first/build/probe"], check=True)


if __name__ == "__main__":
    unittest.main()
