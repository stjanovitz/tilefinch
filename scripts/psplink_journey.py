"""Isolated offline release journeys over a single tracked PSPLink bridge."""

import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import time


ROOT = Path(__file__).resolve().parents[1]
ASSETS = ("psp-browser-script-dev.prx", "tilefinch-wasm.prx",
          "boot-defaults.cfg", "roots.pem")


class JourneyError(Exception):
    pass


def require(condition, message):
    if not condition:
        raise JourneyError(message)


def digest(path):
    sha = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(128 * 1024), b""):
            sha.update(block)
    return sha.hexdigest()


def retired(modules):
    if re.search(r"(?:^|\s)Name: Tilefinch\s*$", modules, re.M):
        return False
    require(re.search(r"\bName: PSPLINK\s*$", modules, re.M | re.I), "No PSPLink module list")
    return True


def require_retired(modules):
    require(retired(modules),
            "Tilefinch is still running; exit it normally before retrying")


def write_boot(stage, name, start, scenario, *, javascript=False):
    profile = f"TILEFINCH_PROFILE\t1\nPOLICY\t{int(javascript)}\t0\n".encode()
    checksum = 2166136261
    for value in profile:
        checksum = ((checksum ^ value) * 16777619) & 0xFFFFFFFF
    (stage / "profile.cfg").write_bytes(
        profile + f"END\t{len(profile)}\t{checksum:08X}\n".encode())
    (stage / "boot.cfg").write_text(
        f"url={start}\ntrace={name}\ntrace_keyed=1\nprofile=realistic\n"
        f"ticks=0\ndump_frame=0\nexit_after_report=0\ninput_script={scenario}\n"
        "exit_to=ms0:/PSP/GAME/PSPLINK/EBOOT.PBP\nvalidation_js_profile=0\n")


def run_cases(args, names, prepare, report_case, timeout=110, *, collect_stalls=False):
    """Stage once; never advance to another case without a fresh clean exit."""
    require(os.environ.get("PSPDEV"), "Set PSPDEV to the PSP SDK directory")
    for filename in (*ASSETS, "fonts/TilefinchSans-Regular.ttf"):
        require((args.build_dir / filename).is_file(), f"Missing validation build asset: {filename}")

    # Check any existing tracked bridge before creating args.out so a failed
    # preflight does not leave behind an output directory that blocks retries.
    state = Path(os.environ.get("PSPLINK_STATE_DIR")
                 or Path(os.environ.get("TMPDIR") or "/tmp") / "tilefinch-psplink")
    registered_pid = state / ".tilefinch-usbhostfs.pid"
    registered_root = state / ".tilefinch-usbhostfs.root"
    bridge_live = False
    if registered_pid.is_file():
        pid_lines = registered_pid.read_text().splitlines()
        if pid_lines and pid_lines[0].isdigit():
            pid = int(pid_lines[0])
            if pid > 0:
                try:
                    os.kill(pid, 0)
                    bridge_live = True
                except PermissionError:
                    bridge_live = True
                except ProcessLookupError:
                    bridge_live = False
    old_root = None
    if bridge_live and registered_root.is_file():
        old = registered_root.read_text().splitlines()
        require(old and old[0], "The existing PSPLink root record is empty")
        old_root = Path(old[0])
        require(old_root.is_dir(), "The existing PSPLink root is gone; check that bridge first")

    args.out.mkdir(mode=0o700, parents=True)
    stage = args.out / "host0"
    stage.mkdir()
    for filename in ASSETS:
        shutil.copyfile(args.build_dir / filename, stage / filename)
    shutil.copytree(args.build_dir / "fonts", stage / "fonts")
    prx = stage / ASSETS[0]
    prx_hash = digest(prx)
    require(prx_hash == digest(args.build_dir / ASSETS[0]),
            "The validation binary changed during staging")
    (args.out / "prx.sha256").write_text(f"{prx_hash}  {ASSETS[0]}\n")
    env = dict(os.environ, HOST_ROOT=str(stage))
    link = ROOT / "scripts/psplink-shell.sh"

    def command(argv, output, timeout, command_env=env):
        with output.open("wb") as stream:
            result = subprocess.run(argv, env=command_env, stdout=stream,
                                    stderr=subprocess.STDOUT, timeout=timeout)
        require(result.returncode == 0, f"Device command failed; see {output}")
        return output.read_text(errors="replace")

    # Probe any existing live tracked bridge at its original root before the
    # hold command can replace it. A live browser still needs its host0 files.
    if old_root is not None:
        require_retired(command([link, "exec", "modlist"], args.out / "device-before.txt",
                                30, dict(env, HOST_ROOT=str(old_root))))

    bridge_log = args.out / "bridge.log"
    with bridge_log.open("wb") as stream:
        hold = subprocess.Popen([link, "hold"], env=env, stdout=stream, stderr=subprocess.STDOUT)
        try:
            for _ in range(160):
                if "PSPLink hold ready;" in bridge_log.read_text(errors="replace"):
                    break
                require(hold.poll() is None, f"USB bridge failed; see {bridge_log}")
                time.sleep(0.25)
            else:
                raise JourneyError(f"USB bridge did not become ready; see {bridge_log}")

            for name in names:
                result = args.out / name
                result.mkdir()
                modules = command([link, "exec", "modlist"], result / "modules-before.txt", 30)
                require_retired(modules)
                scenario = prepare(stage, name)
                for filename in ("boot.cfg", scenario):
                    shutil.copyfile(stage / filename, result / filename)
                report = stage / "tilefinch-validation.txt"
                previous_inode = report.stat().st_ino if report.exists() else 0
                require(hold.poll() is None and digest(prx) == prx_hash,
                        "The USB bridge or binary changed before launch")
                launched = command([link, "exec", f"ld host0:/{ASSETS[0]}"],
                                   result / "launch.txt", 30)
                require("Failed to Load/Start module" not in launched,
                        f"PSPLink rejected the module; see {result}")
                # A census can retain a stalled script as a failed case, but
                # still needs the same healthy exit and module retirement.
                command([ROOT / "scripts/psplink-await-report.sh", report,
                         str(previous_inode), str(timeout), "0" if collect_stalls else "1"],
                        result / "wait.txt", timeout + 10)
                shutil.copyfile(report, result / report.name)
                # The clean report is flushed before the PSP unloads the PRX.
                # Poll only after that receipt, never force an unload.
                for _ in range(12):
                    time.sleep(0.5)
                    modules = command([link, "exec", "modlist"], result / "modules-after.txt", 30)
                    if retired(modules):
                        break
                require_retired(modules)
                require(hold.poll() is None and digest(prx) == prx_hash,
                        "USB continuity or binary integrity could not be verified")
                report_case(name, report.read_text(errors="replace"))
        finally:
            # Stop only the host-side lifetime monitor. Do not unload a PSP
            # module or remove its files after an incomplete run.
            if hold.poll() is None:
                hold.terminate()
                hold.wait(timeout=5)
