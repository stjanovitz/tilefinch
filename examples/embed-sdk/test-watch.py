"""Exercise the installed watch command, then reload its bundles in one host."""
import subprocess
import sys
import tempfile
import time
from pathlib import Path

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    entry, manifest = root / "index.html", root / "app.files"
    pending = root / "pending.tfb"
    manifest.write_text("index.html\n")
    cmd = [sys.executable, sys.argv[1], manifest]

    def write(name, extra=""):
        entry.write_text(f"<title>{name}</title>{name}<script>tilefinch.ready();{extra}</script>")

    def wait_for(path):
        for _ in range(100):
            if path.exists():
                return
            time.sleep(0.05)
        raise RuntimeError("watcher or host missed " + path.name)

    write("One")
    with subprocess.Popen([*cmd, "--watch", root]) as watcher:
        try:
            wait_for(pending)
            good = root / "one.tfb"
            # Exercise the opt-in matching contract separately from default reload.
            subprocess.run([*cmd, "--bundle", good, "--contract", "3"], check=True)
            with subprocess.Popen([*sys.argv[2:], root], stdin=subprocess.PIPE) as host:
                try:
                    wait_for(root / "active.tfb")
                    write("Updated")
                    wait_for(pending)
                    host.communicate(b"R", timeout=10)
                    if host.returncode:
                        raise RuntimeError("live reload failed")
                finally:
                    if host.poll() is None:
                        host.kill()
            entry.write_text("")
            time.sleep(0.8)
            if pending.exists():
                raise RuntimeError("staged an empty entry")
            write("Broken", "setTimeout(()=>tilefinch.fail(),80)")
            wait_for(pending)
            late = pending.rename(root / "late.tfb")
        finally:
            watcher.terminate()
    wrong = root / "wrong.tfb"
    subprocess.run([*cmd, "--bundle", wrong, "--contract", "4"], check=True)
    subprocess.run([*sys.argv[2:], good, wrong, late], check=True, timeout=20)
