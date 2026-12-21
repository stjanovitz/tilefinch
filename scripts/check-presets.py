#!/usr/bin/env python3
"""Compile-only gate: every configure preset configures and builds.

The host test suite builds one preset (`release`) and the PSP gate another
(`psp`). The others are built only when someone needs them, so a change can
break one unseen. This script configures and builds each configure preset
in CMakePresets.json, and the PSP validation tree, and reports which ones
fail. It runs no tests and no emulator.

    scripts/check-presets.py                 every preset
    scripts/check-presets.py --host-only     presets that need no PSP SDK
    scripts/check-presets.py --preset psp-replay --preset sanitize
    scripts/check-presets.py --list

A preset with a build preset of the same name builds that build preset's
targets. A PSP preset without one builds `psp-browser-script`, because the
bare cross-build `all` target is not the PSP gate. Every other preset
builds its default target. The validation tree is the `psp` preset
configured into `build-preset-psp-validation` with
TILEFINCH_PSP_VALIDATION_LOG=ON; it is listed as `psp-validation`.

PSP presets need PSPDEV in the environment. Without it they are reported as
not checked and the exit status is 2: a preset that was not built has not
passed. `--define NAME=VALUE` is passed to every configure step (for an
offline tree: FETCHCONTENT_FULLY_DISCONNECTED=ON and the
FETCHCONTENT_SOURCE_DIR_* paths); `--host-define` and `--psp-define` go to
one kind only.

Exit status: 0 when every selected preset configured and built, 1 when one
failed, 2 when none failed but one was not checked.
"""
import argparse
import json
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VALIDATION = "psp-validation"
PSP_TARGET = "psp-browser-script"


def load_presets():
    with open(os.path.join(ROOT, "CMakePresets.json"), encoding="utf-8") as handle:
        data = json.load(handle)
    configure = {preset["name"]: preset for preset in data["configurePresets"]}
    build = {preset["name"]: preset for preset in data.get("buildPresets", [])}
    return configure, build


def inherits(configure, name, ancestor):
    seen = set()
    todo = [name]
    while todo:
        current = todo.pop()
        if current == ancestor:
            return True
        if current in seen or current not in configure:
            continue
        seen.add(current)
        parents = configure[current].get("inherits", [])
        todo.extend([parents] if isinstance(parents, str) else parents)
    return False


def binary_dir(configure, name):
    todo = [name]
    while todo:
        current = todo.pop(0)
        preset = configure.get(current, {})
        if "binaryDir" in preset:
            return preset["binaryDir"].replace("${sourceDir}", ROOT)
        parents = preset.get("inherits", [])
        todo.extend([parents] if isinstance(parents, str) else parents)
    raise SystemExit("preset %s has no binaryDir" % name)


def run(command, log):
    log.write("$ " + " ".join(command) + "\n")
    log.flush()
    return subprocess.run(command, cwd=ROOT, stdout=log,
                          stderr=subprocess.STDOUT).returncode


def main():
    parser = argparse.ArgumentParser(
        description="Configure and build every CMake preset.")
    parser.add_argument("--preset", action="append", default=[],
                        help="check only this preset (repeatable)")
    parser.add_argument("--host-only", action="store_true",
                        help="leave out the presets that need the PSP SDK")
    parser.add_argument("--list", action="store_true",
                        help="print the presets this would check and stop")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument("--define", action="append", default=[],
                        metavar="NAME=VALUE")
    parser.add_argument("--host-define", action="append", default=[],
                        metavar="NAME=VALUE")
    parser.add_argument("--psp-define", action="append", default=[],
                        metavar="NAME=VALUE")
    parser.add_argument("--log-dir", default=None,
                        help="where each preset's log goes "
                             "(default: its build directory)")
    arguments = parser.parse_args()

    configure, build = load_presets()
    names = [name for name, preset in configure.items()
             if not preset.get("hidden")]
    names.append(VALIDATION)
    psp = {name for name in names
           if name == VALIDATION or inherits(configure, name, "psp")}
    if arguments.preset:
        unknown = [name for name in arguments.preset if name not in names]
        if unknown:
            raise SystemExit("unknown preset: " + ", ".join(unknown))
        names = [name for name in names if name in arguments.preset]
    if arguments.host_only:
        names = [name for name in names if name not in psp]
    if arguments.list:
        for name in names:
            print("%-18s %s" % (name, "psp" if name in psp else "host"))
        return 0

    results = []
    for name in names:
        is_psp = name in psp
        if is_psp and not os.environ.get("PSPDEV"):
            results.append((name, "not checked", "PSPDEV is not set", 0.0))
            print("%-18s not checked (PSPDEV is not set)" % name, flush=True)
            continue
        if name == VALIDATION:
            directory = os.path.join(ROOT, "build-preset-psp-validation")
            configure_command = [
                "cmake", "--preset", "psp", "-B", directory,
                "-DTILEFINCH_PSP_VALIDATION_LOG=ON"]
            build_command = ["cmake", "--build", directory,
                             "--target", PSP_TARGET]
        else:
            directory = binary_dir(configure, name)
            configure_command = ["cmake", "--preset", name]
            if name in build:
                build_command = ["cmake", "--build", "--preset", name]
            elif is_psp:
                build_command = ["cmake", "--build", directory,
                                 "--target", PSP_TARGET]
            else:
                build_command = ["cmake", "--build", directory]
        for define in arguments.define + (
                arguments.psp_define if is_psp else arguments.host_define):
            configure_command.append("-D" + define)
        build_command += ["-j", str(arguments.jobs)]

        log_dir = arguments.log_dir or directory
        os.makedirs(log_dir, exist_ok=True)
        log_path = os.path.join(log_dir, "check-presets-%s.log" % name)
        started = time.time()
        with open(log_path, "w", encoding="utf-8") as log:
            status, stage = "ok", ""
            if run(configure_command, log) != 0:
                status, stage = "FAILED", "configure"
            elif run(build_command, log) != 0:
                status, stage = "FAILED", "build"
        elapsed = time.time() - started
        results.append((name, status, stage or log_path, elapsed))
        print("%-18s %-7s %-9s %6.0f s  %s"
              % (name, status, stage, elapsed, log_path), flush=True)

    failed = [row for row in results if row[1] == "FAILED"]
    unchecked = [row for row in results if row[1] == "not checked"]
    print("%d presets: %d ok, %d failed, %d not checked"
          % (len(results), len(results) - len(failed) - len(unchecked),
             len(failed), len(unchecked)))
    if failed:
        return 1
    return 2 if unchecked else 0


if __name__ == "__main__":
    sys.exit(main())
