"""The simulator can save in an empty store, never edit an existing one."""
from pathlib import Path
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as store:
    cmd = [sys.argv[1], "--test", "--updates", store]
    subprocess.run(cmd, check=True, timeout=30)
    state = Path(store, "state.tfs")
    record = state.read_bytes()
    if b"Cabin monitorQ" not in record:
        raise SystemExit("missing saved panel name")
    if not subprocess.run(cmd, timeout=30).returncode or state.read_bytes() != record:
        raise SystemExit("simulator reused an existing store")
