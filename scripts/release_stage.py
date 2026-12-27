"""Admit one foreground release gate and report costs without logging its arguments."""
import json
import os
from pathlib import Path
import re
import resource
import subprocess
import sys
import time

import compute


def main():
    if len(sys.argv) < 3 or not re.fullmatch("[a-z][a-z0-9-]{0,47}", sys.argv[1]):
        sys.exit("expected a short stage label and a command")
    if os.environ.get("TILEFINCH_COMPUTE_ACTIVE"):
        sys.exit("do not nest release stages inside a compute reservation")
    stage = sys.argv[1]
    pool = Path(os.environ.get("TILEFINCH_RELEASE_POOL", Path.home() / ".tilefinch-compute"))
    cores = int(os.environ.get("TILEFINCH_RELEASE_CPUS", "8"))
    memory = int(os.environ.get("TILEFINCH_RELEASE_MIB", "8192"))
    jobs = int(os.environ.get("PSP_BROWSER_JOBS", cores))
    if not pool.is_absolute() or not 0 < jobs <= cores:
        sys.exit("use an absolute release pool path and a job count within its capacity")
    # RUN_SERIAL cannot see other CTest processes, make jobs or the emulator.
    # Reserve the entire pool for runs whose assertions use the host clock.
    exclusive = stage in ("host-tests", "fidelity", "update-journey", "profile-training")
    request = (cores, memory) if exclusive else (jobs, (memory * jobs + cores - 1) // cores)
    start = time.monotonic()
    with compute.acquire(pool, (cores, memory), request, 1800) as slot:
        admitted = time.monotonic()
        env = dict(os.environ, TILEFINCH_COMPUTE_ACTIVE="1", PSP_BROWSER_JOBS=str(jobs),
                   CMAKE_BUILD_PARALLEL_LEVEL=str(jobs), CTEST_PARALLEL_LEVEL=str(jobs))
        env.setdefault("TILEFINCH_ARCHIVE_CACHE",
                       str(Path(__file__).resolve().parents[1] / "third_party/cache/archives"))
        # A killed supervisor must not release a still-running child's slot.
        rc = subprocess.run(sys.argv[2:], env=env, pass_fds=(slot.fileno(),)).returncode
        usage = resource.getrusage(resource.RUSAGE_CHILDREN)
        print("release-stage " + json.dumps(dict(
            stage=stage, status=rc, wait_s=round(admitted - start, 3),
            wall_s=round(time.monotonic() - admitted, 3),
            cpu_s=round(usage.ru_utime + usage.ru_stime, 3),
            max_child_rss_kib=usage.ru_maxrss // (1024 if sys.platform == "darwin" else 1)
        ), separators=(",", ":")), file=sys.stderr)
        return rc if rc >= 0 else 128 - rc


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError) as error:
        sys.exit(str(error))
