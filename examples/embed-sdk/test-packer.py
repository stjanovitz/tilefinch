"""Exercise the installed tool, not a source-tree import."""
from pathlib import Path
import hashlib
import subprocess
import sys
import tempfile


def pack(success=True):
    result = subprocess.run([sys.executable, sys.argv[1], manifest, "--output", out],
                            capture_output=True, text=True)
    if (result.returncode == 0) != success:
        raise AssertionError((result.returncode, result.stderr))
    return out.read_bytes()


with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    manifest, out = root / "app.files", root / "panel.c"
    (root / "index.html").write_text("<title>Hello</title>")
    (root / "data.bin").write_bytes(bytes([0, 255, 16]))
    (root / "unused.js").write_text("not packaged")
    manifest.write_text("index.html\ndata.bin\n")
    good = pack()
    if b"0,255,16," not in good or b"unused" in good:
        raise AssertionError("unexpected file selection")
    manifest.write_text("# Reversed\ndata.bin\nindex.html\n")
    if good != pack():
        raise AssertionError("build depends on manifest order")
    for invalid in ("index.html", "./index.html", "../index.html", "/index.html",
                    "missing.png", "data.bin?query", "foo//bar"):
        manifest.write_text(f"index.html\n{invalid}\n")
        if pack(False) != good:
            raise AssertionError("failed validation replaced working package")
    manifest.write_text("index.html\ndata.bin")
    with (root / "data.bin").open("wb") as f:
        f.truncate(16 * 1024 * 1024)
    if pack(False) != good:
        raise AssertionError("oversize bundle replaced working package")

    if len(sys.argv) > 2:
        store = root / "updates"
        store.mkdir()
        pending, active = store / "pending.tfb", store / "active.tfb"
        manifest.write_text("index.html\nboot.js")

        def stage(title, script="tilefinch.ready()"):
            (root / "index.html").write_text(f"<title>{title}</title><p>Panel</p><script src='/boot.js'></script>")
            (root / "boot.js").write_text(script)
            subprocess.run([sys.executable, sys.argv[1], manifest, "--stage", store], check=True)

        def boot(title, result, *state):
            subprocess.run([*sys.argv[2:], store, title, result, *state], check=True, timeout=20)

        boot("Factory", "none")
        stage("One")
        original = pending.read_bytes()
        exported = root / "export.tfb"
        subprocess.run([sys.executable, sys.argv[1], manifest, "--bundle", exported], check=True)
        if exported.read_bytes() != original:
            raise AssertionError("portable export and staged application differ")
        boot("One", "confirmed", "save")
        (store / "state.tmp").mkdir()
        boot("One", "none", "refuse")
        (store / "state.tmp").rmdir()
        (store / "state.tmp").write_bytes(b"incomplete")
        boot("One", "none", "read")
        stage("Stalled", "for (;;) {}")
        boot("One", "watchdog", "read")
        stage("Two")
        boot("One", "interrupt")
        boot("One", "interrupted")
        stage("Two", "throw Error('startup')")
        boot("One", "throw")
        stage("Two", "/* no ready */")
        boot("One", "timeout")
        pending.write_bytes(original[:-1])
        boot("One", "invalid")
        payload = original[:-32].replace(b"/boot.js\0", b"/../a.js\0")
        pending.write_bytes(payload + hashlib.sha256(payload).digest())
        boot("One", "invalid")
        with pending.open("wb") as f:
            f.truncate(16 << 20)
        boot("One", "memory")
        if active.read_bytes() != original:
            raise AssertionError("failed launch replaced the confirmed application")
        stage("Two")
        boot("Two", "confirmed", "read")
        checkpoint = store / "state.tfs"
        checkpoint.write_bytes(checkpoint.read_bytes()[:-1])
        boot("Two", "none", "broken")
        boot("Two", "none")
        manifest.write_text("index.html\n@keyboard")
        (root / "index.html").write_text("""
            <title>Controls</title>
            <main data-tf-group>
              <button aria-label="First">A</button><button disabled>Disabled</button>
              <button aria-label="Last">B</button>
            </main>
            <footer data-tf-group><button aria-label="Other">C</button></footer>
            <script src="/tilefinch-keyboard.js"></script>
            <script>if (typeof TilefinchKeyboard.open === 'function') tilefinch.ready()</script>
        """)
        subprocess.run([sys.executable, sys.argv[1], manifest, "--stage", store], check=True)
        boot("Controls", "confirmed")
        manifest.write_text("index.html\nboot.js")
        active.write_bytes(b"broken")
        boot("Factory", "invalid")
        active.unlink()
        active.mkdir()
        stage("Three")
        boot("Factory", "io")
