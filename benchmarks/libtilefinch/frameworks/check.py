"""Check complete frames; report host costs only after verifying visible feedback."""
from pathlib import Path
from statistics import median
import subprocess
import sys

client, count = sys.argv[1], int(sys.argv[2])
reference = None
failed = False
for name in ("vanilla", "react", "preact", "vue", "svelte"):
    js = Path("out") / (name + ".js")
    run = subprocess.run([client, js, str(count)], capture_output=True, text=True, timeout=180)
    Path("out", name + ".log").write_text(run.stdout + run.stderr)
    rows = [line.split() for line in run.stdout.splitlines()]
    if run.returncode or len(rows) != count+1:
        print(name, "FAILED", run.stderr[-400:])
        failed = True
        continue
    hashes = [r[2] for r in rows]
    if name == "vanilla":
        reference = hashes
    if not reference or hashes != reference:
        mismatch = next((i for i in range(len(hashes)) if not reference or hashes[i]!=reference[i]), -1)
        print(name, "first frame mismatch", mismatch)
        failed = True
    def timing(action):
        us = sorted(int(r[3]) for r in rows if r[0] == action)
        return f"{median(us):.0f}/{us[(len(us)*95-1)//100]}" if us else "-"
    print(f"{name:8} start={rows[0][3]} us sample={timing('sample')} tap={timing('tap')} "
          f"us (median/p95) peak={rows[-1][6]} live={rows[-1][5]} bytes")
sys.exit(int(failed))
