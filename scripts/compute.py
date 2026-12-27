"""Run one foreground build or test job under a shared POSIX admission limit."""
import argparse
import fcntl
import os
from pathlib import Path
import sys
import tempfile
import time


def reserve(pool, capacity, request):
    # Serialize admission only. One file per simultaneous job, not per MiB.
    # The command inherits its lock across exec; even SIGKILL releases it.
    with (pool / "admission").open("a") as gate:
        try:
            fcntl.flock(gate, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return None
        cpu, memory = request
        free = None
        for path in pool.glob("job-*.lock"):
            with path.open("r+") as slot:
                try:
                    fcntl.flock(slot, fcntl.LOCK_EX | fcntl.LOCK_NB)
                except BlockingIOError:
                    cores, ram, used, reserved = map(int, slot.readline().split())
                    if (cores, ram) != capacity:
                        raise ValueError("pool capacity differs from a running job")
                    cpu += used
                    memory += reserved
                else:
                    free = path
        if cpu > capacity[0] or memory > capacity[1]:
            return None
        # A child can retain the lock after its parent's PID is recycled.
        slot = free.open("a+") if free else tempfile.NamedTemporaryFile(
            mode="a+", dir=pool, prefix="job-", suffix=".lock", delete=False)
        fcntl.flock(slot, fcntl.LOCK_EX | fcntl.LOCK_NB)
        slot.truncate(0)
        print(*capacity, *request, file=slot, flush=True)
        return slot


def acquire(pool, capacity, request, timeout):
    if any(not 0 < n <= limit for n, limit in zip(request, capacity)):
        raise ValueError("reservations must be positive and fit within capacity")
    pool.mkdir(mode=0o700, exist_ok=True)
    info = pool.stat()
    if pool.is_symlink() or info.st_uid != os.getuid() or info.st_mode & 0o077:
        raise ValueError("choose a private directory owned by this user")
    deadline = time.monotonic() + timeout
    while True:
        slot = reserve(pool, capacity, request)
        if slot is not None:
            return slot
        if time.monotonic() >= deadline:
            raise TimeoutError("compute pool busy: command not run")
        time.sleep(0.1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pool", type=Path, required=True, help="private shared directory")
    parser.add_argument("--capacity", nargs=2, type=int, metavar=("JOBS", "MIB"), required=True)
    parser.add_argument("--reserve", nargs=2, type=int, metavar=("JOBS", "MIB"), required=True)
    parser.add_argument("--timeout", type=int, default=1800, help="seconds to wait for admission")
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    if args.command[:1] == ["--"]:
        args.command.pop(0)
    if not args.command or args.timeout < 0:
        parser.error("supply a command and a nonnegative timeout")
    try:
        slot = acquire(args.pool, tuple(args.capacity), tuple(args.reserve), args.timeout)
    except ValueError as error:
        parser.error(str(error))
    except TimeoutError as error:
        sys.exit(str(error))
    os.environ["TILEFINCH_COMPUTE_ACTIVE"] = "1"
    for key in ("PSP_BROWSER_JOBS", "CMAKE_BUILD_PARALLEL_LEVEL", "CTEST_PARALLEL_LEVEL"):
        os.environ[key] = str(args.reserve[0])
    os.set_inheritable(slot.fileno(), True)
    os.execvp(args.command[0], args.command)


if __name__ == "__main__":
    main()
