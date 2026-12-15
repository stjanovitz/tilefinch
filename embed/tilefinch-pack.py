"""Check an asset list, compile a C bundle or stage a managed app update."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import struct
import tempfile
import time
import sys

TYPES = {
    ".html": "text/html", ".css": "text/css", ".js": "text/javascript",
    ".mjs": "text/javascript", ".json": "application/json", ".txt": "text/plain",
    ".svg": "image/svg+xml", ".png": "image/png", ".jpg": "image/jpeg",
    ".jpeg": "image/jpeg", ".gif": "image/gif", ".webp": "image/webp",
    ".woff": "font/woff", ".woff2": "font/woff2", ".ttf": "font/ttf",
    ".otf": "font/otf", ".wasm": "application/wasm", ".bin": "application/octet-stream",
}
MAX_BYTES = 16 * 1024 * 1024


def entries(manifest):
    if not manifest.is_file() or manifest.stat().st_size > 65536:
        raise ValueError(f"{manifest}: expected a file of at most 64 KiB")
    assets = {}
    for line, raw in enumerate(manifest.read_text(encoding="utf-8").splitlines(), 1):
        name = raw.strip()
        if not name or name.startswith("#"):
            continue
        where = f"{manifest}:{line}: {name}"
        if name == "@keyboard":
            name = "tilefinch-keyboard.js"
            if name in assets or len(assets) >= 256:
                raise ValueError(f"{where}: duplicate or more than 256 assets")
            assets[name] = Path(__file__).resolve().with_name(name)
            continue
        if len(name) > 254 or not re.fullmatch(r"[a-zA-Z0-9_.~/-]+", name):
            raise ValueError(f"{where}: invalid path")
        if name in assets or len(assets) >= 256:
            raise ValueError(f"{where}: duplicate or more than 256 assets")
        path = manifest.parent
        for part in name.split("/"):
            if part in ("", ".", ".."):
                raise ValueError(f"{where}: expected a relative file name")
            path = path / part
            if path.is_symlink():
                raise ValueError(f"{where}: symlinks are not packaged")
        if not path.is_file() or path.suffix.lower() not in TYPES:
            raise ValueError(f"{where}: missing file or unsupported extension")
        assets[name] = path
    if "index.html" not in assets:
        raise ValueError(f"{manifest}: list index.html as the entry point")
    return sorted(assets.items())


def generate(assets, symbol, out=None, binary=None, contract=0):
    total = 0
    if binary:
        digest = hashlib.sha256()
        def emit(data):
            digest.update(data)
            binary.write(data)
        emit((b"TFB2" if contract else b"TFB1") + struct.pack(">I", len(assets)))
        if contract:
            emit(struct.pack(">I", contract))
    if out:
        out.write('#include <tilefinch/application.h>\n')
    for i, (name, path) in enumerate(assets):
        with path.open("rb") as f:
            data = f.read(MAX_BYTES - total + 1)
        total += len(data)
        if total > MAX_BYTES:
            raise ValueError(f"{name}: bundle exceeds 16 MiB")
        if name == "index.html" and (not data or b"\0" in data):
            raise ValueError(f"{name}: expected nonempty HTML without NUL")
        if binary:
            emit(b"/" + name.encode("ascii") + b"\0")
            emit(TYPES[path.suffix.lower()].encode("ascii") + b"\0")
            emit(struct.pack(">I", len(data)))
            emit(data)
        if out:
            out.write(f"static const unsigned char asset_{i}[] = {{\n")
            for start in range(0, len(data), 24):
                out.write(",".join(map(str, data[start:start + 24])) + ",\n")
            out.write("0};\n")
    if out:
        out.write("static const TilefinchAppAsset files[] = {\n")
        for i, (name, path) in enumerate(assets):
            mime = TYPES[path.suffix.lower()]
            out.write(f'{{"/{name}", "{mime}", asset_{i}, sizeof(asset_{i})-1}},\n')
        out.write("};\n")
        out.write(f"const TilefinchAppConfig {symbol} = "
                  "{sizeof(TilefinchAppConfig), files, sizeof(files)/sizeof(files[0]), NULL, NULL};\n")
    if binary:
        binary.write(digest.digest())
    print(f"{len(assets)} assets, {total} bytes")


def stage_binary(assets, target, contract):
    with tempfile.TemporaryDirectory(dir=target.parent) as temp:
        stage = Path(temp) / "bundle.tfb"
        with stage.open("wb") as out:
            generate(assets, None, binary=out, contract=contract)
            out.flush()
            os.fsync(out.fileno())
        os.replace(stage, target)
        directory = os.open(target.parent, os.O_RDONLY)
        try:
            os.fsync(directory)
        finally:
            os.close(directory)


def watch(manifest, store, contract):
    previous = published = error = None
    target = store / "pending.tfb"
    if target.resolve() == manifest.resolve():
        raise ValueError("keep the manifest outside the update store")
    while True:
        try:
            assets = entries(manifest)
            stamp = [(name, st.st_mtime_ns, st.st_size, st.st_ino)
                     for name, path in assets for st in (path.stat(),)]
            if stamp == previous and stamp != published:
                stage_binary(assets, target, contract)
                print("Staged", target, flush=True)
                published = stamp
            previous, error = stamp, None
        except (OSError, ValueError) as exc:
            previous = None
            if str(exc) != error:
                print(exc, file=sys.stderr, flush=True)
                error = str(exc)
        time.sleep(0.25)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path, help="UTF-8 list of relative file names")
    parser.add_argument("--symbol", default="tilefinch_bundle")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--list", action="store_true", help="print build dependencies")
    mode.add_argument("--dependencies", action="store_true", help="absolute CMake dependencies")
    mode.add_argument("--output", type=Path, help="write C source (default: validate only)")
    mode.add_argument("--bundle", type=Path, help="write a portable .tfb file")
    mode.add_argument("--stage", type=Path, help="stage an update in an existing app directory")
    mode.add_argument("--watch", type=Path, help="watch source files and stage changes for development")
    parser.add_argument("--contract", type=int, default=0, help="host contract ID for binary bundles")
    args = parser.parse_args()
    if not 0 <= args.contract <= 0xffffffff or (args.contract and not (args.watch or args.stage or args.bundle)):
        parser.error("use --contract with --stage, --bundle or --watch and a 32-bit unsigned ID")
    if args.watch:
        if not args.watch.is_dir():
            parser.error("expected an existing private store")
        try:
            watch(args.manifest, args.watch, args.contract)
        except KeyboardInterrupt:
            return
        return
    if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]{0,62}", args.symbol):
        parser.error("expected a short C identifier")
    try:
        assets = entries(args.manifest)
        if args.dependencies:
            print(";".join(str(path.resolve()) for _, path in assets))
        elif args.list:
            print(";".join(name for name, _ in assets))
        elif args.bundle or args.stage:
            target = args.bundle or args.stage / "pending.tfb"
            if target.suffix != ".tfb" or target.resolve() == args.manifest.resolve():
                raise ValueError("choose a separate .tfb output")
            stage_binary(assets, target, args.contract)
        elif args.output:
            if args.output.suffix != ".c" or args.output.resolve() == args.manifest.resolve():
                raise ValueError("choose a separate .c output file")
            with tempfile.TemporaryDirectory(dir=args.output.parent) as temp:
                stage = Path(temp) / "bundle.c"
                with stage.open("w", encoding="ascii", newline="\n") as out:
                    generate(assets, args.symbol, out)
                os.replace(stage, args.output)
        else:
            generate(assets, args.symbol, None)
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
