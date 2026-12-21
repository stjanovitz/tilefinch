#!/usr/bin/env python3
"""Report local disk use. Only explicitly named, managed experiments can be retired."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUNS = ROOT / ".private-investigations" / "experiments"
GIB = 1024 ** 3
RUN_ID = re.compile(r"[a-z0-9][a-z0-9-]{0,39}-[a-z0-9_]{8}")
VERSION = re.compile(r"tilefinch-v(\d+)\.(\d+)\.(\d+)")


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def usage(directory, seen):
    """Allocated bytes, counting a hard-linked file once and never following links."""
    info = directory.lstat()
    if info.st_nlink > 1 and not stat.S_ISDIR(info.st_mode):
        key = info.st_dev, info.st_ino
        if key in seen:
            return 0
        seen.add(key)
    size = info.st_blocks * 512 if hasattr(info, "st_blocks") else info.st_size
    if stat.S_ISDIR(info.st_mode):
        for path in directory.iterdir():
            try:
                size += usage(path, seen)
            except FileNotFoundError:
                pass  # A build retired a temporary file.
    return size


def distribution_review(dist):
    releases = []
    if dist.is_dir() and not dist.is_symlink():
        for path in dist.iterdir():
            match = VERSION.fullmatch(path.name)
            if (match and not path.is_symlink() and path.is_dir()
                    and any(p.suffix in (".tfup", ".zip") for p in path.iterdir())):
                releases.append((tuple(map(int, match.groups())), path.name))
    return [name for _, name in sorted(releases, reverse=True)]


def report(work):
    roots = [ROOT]
    if work:
        extra = Path(work).resolve(strict=True)
        require(extra.is_dir() and extra != ROOT and extra not in ROOT.parents
                and ROOT not in extra.parents, "work must be a separate directory")
        roots.append(extra)
    total = 0
    seen = set()
    for index, root in enumerate(roots):
        sizes = {}
        for p in root.iterdir():
            try:
                sizes[p.name] = usage(p, seen)
            except FileNotFoundError:
                pass
        subtotal = sum(sizes.values())
        total += subtotal
        print("%s: %.2f GiB" % ("work" if index else "checkout", subtotal / GIB))
        for name in sorted(sizes, key=sizes.get, reverse=True)[:12]:
            print("  %8.1f MiB  %s" % (sizes[name] / 2**20, name))
    level = ("cleanup review" if total >= 20 * GIB else "warning" if total >= 15 * GIB
             else "above target" if total >= 10 * GIB else "within target")
    print("Total: %.2f GiB (%s; resting target <10 GiB)" % (total / GIB, level))
    releases = distribution_review(ROOT / "dist")
    print("Distribution review only. Keep:", ", ".join(releases[:3]) or "none")
    for name in releases[3:]:
        print("  verify publication and fixture use manually:", name)
    if RUNS.is_dir() and RUNS.resolve() == RUNS:
        for run in sorted(RUNS.iterdir()):
            if RUN_ID.fullmatch(run.name) and not run.is_symlink() and run.is_dir():
                state = ("inspect interrupted cleanup" if (run / "retiring").exists() else
                         "retired" if not (run / "output").exists() else
                         "archived" if (run / "archive.sha256").exists() else
                         "finished" if (run / "finished").exists() else "active or interrupted")
                print("  %s  %s" % (run.name, state))


def runs_directory(create=False):
    for path in (RUNS.parent, RUNS):
        if create:
            path.mkdir(mode=0o700, exist_ok=True)
        require(path.is_dir() and not path.is_symlink(), "invalid experiment directory")
    return RUNS


def run_command(label, command):
    require(re.fullmatch(r"[a-z0-9][a-z0-9-]{0,39}", label) and command,
            "expected a short lowercase label and a command")
    run = Path(tempfile.mkdtemp(dir=runs_directory(True), prefix=label + "-"))
    output = run / "output"
    output.mkdir(mode=0o700)
    print("Experiment:", run.name, flush=True)
    result = subprocess.run(command, env=dict(os.environ, TILEFINCH_EXPERIMENT_DIR=str(output)))
    with (run / "finished").open("x") as marker:
        marker.write("%s %d\n" % (run.name, result.returncode))
    return result.returncode if result.returncode >= 0 else 128 - result.returncode


def digest(stream):
    h = hashlib.sha256()
    for block in iter(lambda: stream.read(1024 * 1024), b""):
        h.update(block)
    return h.hexdigest()


def inspect_output(directory):
    # Never traverse a symlink or retire another checkout, even if ignored.
    result = {}
    def visit(path):
        info = path.lstat()
        require(path.name != ".git" and info.st_dev == device and
                (stat.S_ISDIR(info.st_mode) or
                 (stat.S_ISREG(info.st_mode) and info.st_nlink == 1)),
                "nested repo, link, mount or special file: %s" % path.name)
        result[path.relative_to(directory.parent).as_posix()] = (
            info.st_ino, info.st_mode, info.st_size, info.st_mtime_ns, info.st_ctime_ns)
        if stat.S_ISDIR(info.st_mode):
            require(not ((path / "HEAD").exists() and (path / "objects").exists()),
                    "possible repository in output")
            for child in sorted(path.iterdir()):
                visit(child)
    device = directory.parent.stat().st_dev
    require(directory.is_dir(), "missing output")
    visit(directory)
    return result


def timestamp(ns):
    return "%d.%09d" % divmod(ns, 10**9)


def verify(path, parent, snapshot):
    seen = set()
    with tarfile.open(path, "r|gz") as archive:
        for member in archive:
            name = member.name
            require(name in snapshot and name not in seen, "unexpected archive entry")
            seen.add(name)
            _, mode, size, modified, _ = snapshot[name]
            require(member.mode == stat.S_IMODE(mode) and
                    member.pax_headers.get("mtime") == timestamp(modified),
                    "metadata changed: " + name)
            if stat.S_ISDIR(mode):
                require(member.isdir(), "directory changed")
            else:
                require(member.isfile() and member.size == size, "file changed: " + name)
                with (parent / name).open("rb") as source:
                    require(digest(archive.extractfile(member)) == digest(source),
                            "content changed: " + name)
    require(seen == snapshot.keys() and snapshot == inspect_output(parent / "output"),
            "output changed or archive incomplete")


def archive_run(run, snapshot):
    dest = run / "output.tar.gz"
    receipt = run / "archive.sha256"
    require(not dest.exists() and not receipt.exists(), "archive already exists")
    with tempfile.TemporaryDirectory(dir=run) as tmp:
        path = Path(tmp) / dest.name
        with tarfile.open(path, "x:gz", compresslevel=3, format=tarfile.PAX_FORMAT) as archive:
            for name, (_, mode, _, modified, _) in snapshot.items():
                info = archive.gettarinfo(str(run / name), arcname=name)
                info.pax_headers["mtime"] = timestamp(modified)
                if stat.S_ISDIR(mode):
                    archive.addfile(info)
                else:
                    with (run / name).open("rb") as source:
                        archive.addfile(info, source)
        verify(path, run, snapshot)
        with path.open("rb") as src:
            checksum = digest(src)
            os.fsync(src.fileno())
        os.link(path, dest)  # Never replace an existing archive.
        with receipt.open("x") as out:
            out.write(checksum + "\n")
    print("Verified local archive:", dest)


def require_idle(run):
    # The caller holds finished open. A scan which cannot even see that
    # descriptor is not evidence that the directory is idle.
    scan = subprocess.run(["lsof", "-nP", "-F0n", "+D", str(run)],
                          capture_output=True, timeout=60)
    names = [field for field in scan.stdout.split(b"\0") if field.startswith(b"n")]
    # macOS lsof +D returns 1 when some entries have no open descriptor.
    # Require an actual positive match for the lock, and nothing else.
    require(scan.returncode in (0, 1) and not scan.stderr and
            names == [b"n" + os.fsencode(run / "finished")],
            "busy experiment or incomplete open-file check")


def regular(path):
    info = path.lstat()
    require(stat.S_ISREG(info.st_mode) and info.st_nlink == 1, "invalid " + path.name)
    return path


def check_git(run):
    relative = str(run.relative_to(ROOT))
    tracked = subprocess.check_output(["git", "ls-files", "-z", "--", relative], cwd=ROOT)
    require(not tracked, "experiment contains tracked or staged files")
    subprocess.run(["git", "check-ignore", "-q", "--", relative], cwd=ROOT, check=True)


def clean_run(run, snapshot, apply):
    path = regular(run / "output.tar.gz")
    archived = path.stat()
    with path.open("rb") as src:
        require(regular(run / "archive.sha256").read_text() == digest(src) + "\n",
                "archive digest mismatch")
    verify(path, run, snapshot)
    if not apply:
        print("Dry run: would retire only", run / "output", "(requires --apply and idle check)")
        return
    check_git(run)
    require_idle(run)
    require(snapshot == inspect_output(run / "output"), "output changed during checks")
    # Withdraw the old path before a second scan. A process that raced the
    # first scan still holds its original descriptor; new writers can't open
    # the old names. Never recursively clean a staging directory on error.
    staging = run / "retiring"
    staging.mkdir(mode=0o700)
    original, moved = run / "output", staging / "output"
    original.rename(moved)
    try:
        require_idle(run)
        require(not os.path.lexists(original), "output recreated during cleanup")
        # Renaming a directory can change its ctime, but not its children.
        current = inspect_output(moved)
        require(current.pop("output")[:-1] == snapshot["output"][:-1] and
                current == {k: v for k, v in snapshot.items() if k != "output"},
                "output changed during cleanup")
        latest = regular(path).stat()
        require((latest.st_ino, latest.st_ctime_ns) == (archived.st_ino, archived.st_ctime_ns),
                "archive changed during cleanup")
        remove_verified(staging, snapshot)
    except BaseException:
        if moved.exists() and not os.path.lexists(original):
            moved.rename(original)
            staging.rmdir()
        raise
    staging.rmdir()
    print("Retired output; kept", path)


def remove_verified(staging, snapshot):
    # No recursive delete: only verified entries, never newly arrived files.
    for name, prior in reversed(list(snapshot.items())):
        item = staging / name
        info = item.lstat()
        require((info.st_ino, info.st_mode) == prior[:2], "entry replaced")
        if stat.S_ISDIR(info.st_mode):
            item.rmdir()
        else:
            require((info.st_size, info.st_mtime_ns, info.st_ctime_ns) == prior[2:],
                    "file changed")
            item.unlink()


def manage(action, name, apply=False):
    import fcntl
    require(RUN_ID.fullmatch(name), "expected a managed experiment ID, not a path")
    run = runs_directory() / name
    require(run.is_dir() and not run.is_symlink(), "invalid experiment")
    with regular(run / "finished").open() as marker:
        fcntl.flock(marker, fcntl.LOCK_EX | fcntl.LOCK_NB)
        require(re.fullmatch(re.escape(name) + r" -?\d+\n", marker.read()),
                "missing or invalid completion record")
        check_git(run)
        snapshot = inspect_output(run / "output")
        if action == "archive":
            archive_run(run, snapshot)
        else:
            clean_run(run, snapshot, apply)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action")
    commands.add_parser("report").add_argument("--work-dir", help="additional tree to measure only")
    launch = commands.add_parser("run", help="give a command a fresh TILEFINCH_EXPERIMENT_DIR")
    launch.add_argument("label")
    launch.add_argument("command", nargs=argparse.REMAINDER)
    commands.add_parser("archive", help="make a verified local copy").add_argument("id")
    clean = commands.add_parser("clean", help="retire archived output only (dry run by default)")
    clean.add_argument("id")
    clean.add_argument("--apply", action="store_true", help="confirm this run is no longer shared or needed")
    args = parser.parse_args()
    try:
        if args.action == "run":
            return run_command(args.label, args.command)
        if args.action in ("archive", "clean"):
            manage(args.action, args.id, getattr(args, "apply", False))
        else:
            report(getattr(args, "work_dir", None))
    except (OSError, ValueError, tarfile.TarError, EOFError, subprocess.SubprocessError) as error:
        parser.exit(1, "storage: %s\n" % error)
    return 0


if __name__ == "__main__":
    sys.exit(main())
