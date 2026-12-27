#!/usr/bin/env python3
"""Rebuild and package the PSPDEV sources needed alongside a public Tilefinch tag."""

import argparse
import hashlib
import io
import os
from pathlib import Path
import re
import subprocess
import tarfile
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
PINS = {
    "pthread-embedded": ("97fe4ce006b420894f2bcaeb530d1f1f53111fc2",
                         "09d99c99388d3f5afc5120dbdc5e4d519f070a50cebf7f0eada9033de4099708"),
    # psp-packages/psp-cfw-sdk 20260614-2. The rest of the SDK includes
    # unrelated prebuilt binaries; do not copy the entire upstream tarball.
    "psp-cfw-sdk": ("07bc03ad4ab5583196b31b1042f0b539c2ad11d1",
                    "dbc6be0e55adc6b31c7f8d43fd8321db356f28ed2c7d5ad5c3d87ab8c31df136"),
}
CFW_FILES = {"include/systemctrl.h", "include/rebootexconfig.h",
             "src/SystemCtrlForKernel/Makefile", "src/SystemCtrlForKernel/SystemCtrlForKernel.S",
             "build-tools/beauty_stub.mak"}


def sources(data, name, commit, digest):
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"{name}: unexpected upstream archive hash")
    files = {}
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as archive:
        for item in archive:
            if item.isdir():
                continue
            path = Path(item.name).relative_to(f"{name}-{commit}").as_posix()
            if not item.isfile() or ".." in Path(path).parts or path in files:
                raise ValueError(f"{name}: unexpected archive entry")
            if name == "pthread-embedded" or path in CFW_FILES:
                files[path] = archive.extractfile(item).read()
    if name == "psp-cfw-sdk" and set(files) != CFW_FILES:
        raise ValueError("missing kernel stub sources")
    return files


def verify(sdk, files):
    # Build copies of the exact bytes we will ship; never package the build
    # directories or install into the maintainer's SDK. Ignore LTO's random
    # section IDs and the package manager's stripping of unused symbols.
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        for name, data in files.items():
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        pthread = root / "pthread-embedded/platform/psp"
        kernel = root / "psp-cfw-sdk/src/SystemCtrlForKernel"
        jobs = min(4, int(os.environ.get("PSP_BROWSER_JOBS", "4")))
        if jobs < 1:
            raise ValueError("expected a positive job count")
        subprocess.run(["make", "-s", f"-j{jobs}", "install", f"DESTDIR={root}/local"], cwd=pthread, check=True)
        subprocess.run(["make", "-s", f"-j{jobs}", "quiet=quiet_"], cwd=kernel,
                       stdout=subprocess.DEVNULL, check=True)
        for base, dest in [(root / "local/include", sdk / "psp/include"),
                           (root / "psp-cfw-sdk/include", sdk / "psp/sdk/include")]:
            for header in base.rglob("*.h"):
                if header.read_bytes() != (dest / header.relative_to(base)).read_bytes():
                    raise ValueError(f"PSPDEV header mismatch: {header.name}")
        def native(path, options):
            normalized = root / "normalized.a"
            # Otherwise two consecutive objcopy invocations can stamp the
            # same archive index with different seconds. Compare every byte.
            subprocess.run(["psp-objcopy", "-D", *options, path, normalized], check=True)
            return normalized.read_bytes()

        archives = [(pthread / "libpthread.a", "psp/lib", ["-R", ".gnu.lto_*", "-R", ".comment"]),
                    (kernel / "libpspsystemctrl_kernel.a", "psp/sdk/lib", ["--strip-unneeded"])]
        for src, dest, options in archives:
            if native(src, options) != native(sdk / dest / src.name, options):
                raise ValueError(f"PSPDEV native archive mismatch: {src.name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cache", type=Path, default=ROOT / "third_party/cache")
    parser.add_argument("--version", required=True)
    parser.add_argument("--sequence", required=True, type=int)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--output", type=Path)
    action.add_argument("--check-inputs", action="store_true",
                        help="check revisions and source pins only; not a substitute for building")
    args = parser.parse_args()
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", args.version) or args.sequence < 1:
        parser.error("expected VERSION and a positive release sequence")
    if not os.environ.get("PSPDEV"):
        parser.error("export PSPDEV=/path/to/pspdev first")
    sdk = Path(os.environ["PSPDEV"]).resolve()
    os.environ["PSPDEV"] = str(sdk)
    os.environ["PATH"] = str(sdk / "bin") + os.pathsep + os.environ["PATH"]
    versions = {}
    for line in (sdk / "build.txt").read_text().splitlines():
        parts = line.split()
        if len(parts) >= 2 and re.fullmatch("[a-f0-9]{40}", parts[1]):
            versions[parts[0]] = parts[1]
    if versions.get("pthread-embedded") != PINS["pthread-embedded"][0]:
        parser.error("unreviewed PSPDEV pthread revision; review source pins first")
    info = [f"Tilefinch v{args.version}, release sequence {args.sequence}",
            "Matching application and build scripts: Source code on the same release (tag below)",
            f"https://github.com/stjanovitz/tilefinch/tree/v{args.version}"]
    for key in ("pspdev", "pspsdk", "gcc", "binutils", "newlib"):
        if key not in versions:
            parser.error(f"missing {key} revision from PSPDEV/build.txt")
        info.append(f"{key} {versions[key]}")
    files = {}
    for name, (commit, digest) in PINS.items():
        path = args.cache / f"{name}.tar.gz"
        url = f"https://codeload.github.com/pspdev/{name}/tar.gz/{commit}"
        if not path.is_file():
            parser.error(f"missing {path}; fetch {url} as documented in docs/RELEASE_PROCESS.md")
        if path.stat().st_size > 1024 * 1024:
            parser.error(f"unexpected archive size: {name}")
        for relative, contents in sources(path.read_bytes(), name, commit, digest).items():
            files[f"{name}/{relative}"] = contents
        info.append(f"Upstream {url} SHA-256 {digest}")
    files["psp-cfw-sdk/COPYING"] = (ROOT / "third_party/notices/pspdev/psp-cfw-sdk/gpl-3.0.txt").read_bytes()
    files["README.md"] = (ROOT / "docs/PSP_RELINK.md").read_bytes()
    files["BUILD.txt"] = ("\n".join(info) + "\n").encode()
    if args.check_inputs:
        return
    verify(sdk, files)
    with zipfile.ZipFile(args.output, "x") as archive:
        for name in sorted(files):
            # Never include host paths, current time, or generated object files.
            archive.writestr(zipfile.ZipInfo("tilefinch-relink/" + name), files[name],
                             compress_type=zipfile.ZIP_DEFLATED)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        raise SystemExit(f"PSP relink materials: {exc}") from exc
