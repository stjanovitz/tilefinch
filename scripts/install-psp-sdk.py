"""Stage a local, toolchain-matched PSP SDK and a source-only browser client.

Use the configured target's link line from CMake's file API. An independent
client must not silently acquire an include or archive from the checkout.
"""
import json
from pathlib import Path
import shlex
import shutil
import sys

ROOT = Path(__file__).resolve().parents[1]
TARGET = "psp-browser-script"


def read(path):
    return json.loads(path.read_text())


def model(build):
    reply = build / ".cmake/api/v1/reply"
    index = read(max(reply.glob("index-*.json")))
    graph = next(item for item in index["objects"] if item["kind"] == "codemodel")
    config, = read(reply / graph["jsonFile"])["configurations"]
    target = next(t for t in config["targets"] if t["name"] == TARGET)
    return read(reply / target["jsonFile"])


def notices(dest, copy):
    """Stage the PSP package's NOTICES tree beside the redistributed archives."""
    for name in ["LICENSE", "THIRD_PARTY_NOTICES.md"]:
        copy(ROOT / name, dest / name)
    for base, into in [(ROOT / "third_party/notices", dest),
                       (ROOT / "third_party/public_suffix", dest / "public_suffix")]:
        for path in sorted(base.rglob("*")):
            if path.is_file():
                copy(path, into / path.relative_to(base))
    copy(ROOT / "third_party/POCKETSPHINX_LICENSE.txt",
         dest / "pocketsphinx/POCKETSPHINX_LICENSE.txt")
    copy(ROOT / "psp-assets/voice-model/en-us/README",
         dest / "voice-model/ALPHA_CEPHEI_LICENSE.txt")
    for name in ["LICENSE-DejaVu.txt", "LICENSE-TilefinchSans.txt", "LICENSE-Unifont.txt"]:
        copy(ROOT / "fonts" / name, dest / "fonts" / name)
    # The PSP install manifest is the checklist for this link; fail on drift.
    manifest = (ROOT / "cmake/PspNoticesManifest.cmake").read_text().split()
    missing = [entry for entry in manifest if entry.startswith("NOTICES/")
               and not (dest / entry.removeprefix("NOTICES/")).is_file()]
    if missing:
        raise ValueError(f"SDK notices are missing: {missing}")


def install(build, prefix, limit):
    target = model(build)
    if prefix.exists() and any(prefix.iterdir()):
        raise SystemExit("Use a fresh SDK prefix to exclude stale headers or archives")
    sample = prefix / "share/tilefinch/psp"
    package = prefix / "lib/cmake/Tilefinch"
    package.mkdir(parents=True, exist_ok=True)
    copied = {}

    def copy(path, dest):
        if dest in copied and copied[dest] != path:
            raise ValueError(f"Conflicting SDK inputs: {path} and {copied[dest]}")
        copied[dest] = path
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, dest)

    notices(prefix / "share/licenses/tilefinch", copy)
    copy(ROOT / "frontends/psp/CMakeLists.txt", sample / "CMakeLists.txt")
    copy(ROOT / "cmake/CheckPspTextSize.cmake", sample / "CheckPspTextSize.cmake")
    copy(ROOT / "psp-assets/tilefinch-icon0-144x82.png", sample / "icon.png")
    copy(ROOT / "cmake/PspGcKeep.ld", package / "PspGcKeep.ld")

    # Only dependencies of the application translation units, never a copy
    # of the source/include trees or the engine's private headers.
    groups = target["compileGroups"]
    cache = (build / "CMakeCache.txt").read_text().splitlines()
    compiler = next(line.split("=", 1)[1] for line in cache
                    if line.startswith("CMAKE_C_COMPILER_AR:"))
    sdk = Path(compiler).resolve().parents[1]
    sources, deps, plain = [], set(), []
    for unit in target["sources"]:
        if "compileGroupIndex" not in unit:
            continue
        path = unit["path"]
        if not path.startswith("src/") or ".." in Path(path).parts:
            raise ValueError(f"Unexpected frontend source: {path}")
        sources.append(path)
        group = groups[unit["compileGroupIndex"]]
        if any(x["fragment"] == "-fno-lto" for x in group["compileCommandFragments"]):
            plain.append(path)
        d = build / "CMakeFiles" / (TARGET + ".dir") / (path + ".obj.d")
        inputs = shlex.split(d.read_text().replace("\\\n", " "))
        deps.update((build / item).resolve() for item in inputs[1:])

    roots = [Path(i["path"]).resolve() for i in groups[0]["includes"]]
    for path in sorted(deps):
        if path.is_relative_to(sdk):
            continue
        if path.is_relative_to(ROOT / "src"):
            relative = path.relative_to(ROOT)
            if path.suffix == ".c" and str(relative) not in sources:
                raise ValueError(f"Embedded implementation: {path}")
            copy(path, sample / relative)
        else:
            root = next((r for r in roots if path.is_relative_to(r)), None)
            if root is None or path.suffix not in (".h", ".def", ".inc"):
                raise ValueError(f"Unexpected SDK dependency: {path}")
            copy(path, prefix / "include" / path.relative_to(root))
    for header in ("device.h", "embed.h", "view_tabs.h"):
        if not (prefix / "include/tilefinch" / header).is_file():
            raise ValueError(f"Missing device API: {header}")
    (sample / "Sources.cmake").write_text(
        "set(frontend_sources " + " ".join(sources) + ")\n"
        "set(no_lto " + " ".join(plain) + ")\n"
        "set(text_limit " + str(limit) + ")\n")
    libraries, options = [], ["-G0"]
    for part in target["link"]["commandFragments"]:
        if part["role"] == "libraries":
            for token in shlex.split(part["fragment"]):
                if token.endswith(".a"):
                    path = (build / token).resolve()
                    copy(path, prefix / "lib" / path.name)
                    token = "${_tf}/lib/" + path.name
                elif not token.startswith(("-l", "-Wl,")) or "/" in token:
                    raise ValueError(f"Unpackaged link dependency: {token}")
                libraries.append(token)
        elif part["fragment"].startswith("-Wl,-T,"):
            options.append("-Wl,-T,${CMAKE_CURRENT_LIST_DIR}/PspGcKeep.ld")
        elif part["fragment"].startswith("-Wl,"):
            options.append(part["fragment"])

    definitions = ["_DEFAULT_SOURCE"]
    for item in groups[0]["defines"]:
        value = item["define"]
        if value.startswith("MBEDTLS_USER_CONFIG_FILE="):
            continue  # Private to the compiled transport, never a frontend input.
        if "/" in value:
            raise ValueError(f"Non-relocatable definition: {value}")
        definitions.append(value.replace('"', '\\"'))
    flags = ["-G0"] + [x["fragment"] for x in groups[0]["compileCommandFragments"]
             if x["fragment"] in ("-ffunction-sections", "-fdata-sections",
                                  "-mno-check-zero-division", "-flto", "-fno-fat-lto-objects")]
    (package / "TilefinchConfig.cmake").write_text(
        'include_guard(GLOBAL)\n'
        'get_filename_component(_tf "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)\n'
        'add_library(Tilefinch::Tilefinch INTERFACE IMPORTED GLOBAL)\n'
        'set_target_properties(Tilefinch::Tilefinch PROPERTIES\n'
        '  INTERFACE_INCLUDE_DIRECTORIES "${_tf}/include"\n'
        f'  INTERFACE_COMPILE_DEFINITIONS "{";".join(definitions)}"\n'
        f'  INTERFACE_COMPILE_OPTIONS "{";".join(flags)}"\n'
        f'  INTERFACE_LINK_OPTIONS "{";".join(options)}"\n'
        f'  INTERFACE_LINK_LIBRARIES "{";".join(libraries)}")\n'
        'unset(_tf)\n')


if __name__ == "__main__":
    install(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), int(sys.argv[3]))
