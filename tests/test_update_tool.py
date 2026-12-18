#!/usr/bin/env python3

import hashlib
import importlib.util
import io
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tarfile
import tempfile
import unittest

TOOL = Path(__file__).resolve().parents[1] / "tools" / "tilefinch_update_tool.py"
P256_ORDER = int(
    "FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551", 16
)


class UpdateToolTests(unittest.TestCase):
    def test_relink_archive_scope(self):
        # The CFW upstream archive includes unrelated prebuilt libraries.
        spec = importlib.util.spec_from_file_location("relink", TOOL.with_name("psp_relink.py"))
        relink = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(relink)
        files = {name: name.encode() for name in relink.CFW_FILES}
        files["src/pre-built/other.a"] = b"not part of this release"
        raw = io.BytesIO()
        with tarfile.open(fileobj=raw, mode="w:gz") as archive:
            for name, data in files.items():
                info = tarfile.TarInfo("psp-cfw-sdk-commit/" + name)
                info.size = len(data)
                archive.addfile(info, io.BytesIO(data))
        data = raw.getvalue()
        digest = hashlib.sha256(data).hexdigest()
        sources = relink.sources(data, "psp-cfw-sdk", "commit", digest)
        self.assertEqual(set(sources), set(relink.CFW_FILES))
        with self.assertRaises(ValueError):
            relink.sources(data + b"changed", "psp-cfw-sdk", "commit", digest)
        with self.assertRaises(ValueError):
            relink.sources(data, "psp-cfw-sdk", "wrong", digest)

    def command(self, *arguments):
        subprocess.run(
            [sys.executable, str(TOOL), *map(str, arguments)], check=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )

    def key(self, directory, name):
        private = directory / f"{name}.pem"
        public = directory / f"{name}.pub.pem"
        subprocess.run(
            ["openssl", "genpkey", "-algorithm", "EC", "-pkeyopt",
             "ec_paramgen_curve:P-256", "-out", private],
            check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        subprocess.run(
            ["openssl", "pkey", "-in", private, "-pubout", "-out", public],
            check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        return private, public

    def test_update_carries_current_notices(self):
        # The root NOTICES belongs to the original launcher install. A TFUP
        # replaces only one browser slot, including its version of the terms.
        root = TOOL.parents[1]
        with tempfile.TemporaryDirectory() as temporary:
            work = Path(temporary)
            tree = work / "install"
            (work / "fonts").mkdir()
            (work / "roots.pem").write_bytes(b"roots")
            (work / "boot-defaults.cfg").write_bytes(b"config")
            module = bytes.fromhex("7f454c46010101") + bytes(9) + bytes.fromhex("a0ff0800")
            (work / "app.prx").write_bytes(module)
            header = b"\0PBP\0\0\1\0" + bytes(24) + (40).to_bytes(4, "little")
            header += (40 + len(module)).to_bytes(4, "little")
            (work / "app.pbp").write_bytes(
                header + module + b"TFBOOT01" + hashlib.sha256(module).digest())
            subprocess.run([
                "cmake", f"-DOUTPUT={tree}", f"-DSOURCE_DIR={root}", f"-DASSET_DIR={work}",
                f"-DLAUNCHER_EBOOT={work}/app.pbp", f"-DBROWSER_EBOOT={work}/app.pbp",
                f"-DBROWSER_MODULE={work}/app.prx", f"-DWASM_COMPONENT_PRX={work}/app.prx",
                f"-DXMB_REDIRECT_PRX={work}/app.prx", "-P", str(root / "cmake/StagePspInstall.cmake")
            ], check=True)
            package = work / "app.tfup"
            self.command("pack", "--directory", tree / "slot-a", "--output", package)
            data = package.read_bytes()
            for name in ("LICENSE", "THIRD_PARTY_NOTICES.md", "pspdev/pthread-embedded/COPYING.LIB",
                         "whatwg/LICENSE", "unicode/LICENSE", "simde/LICENSE"):
                notice = tree / "NOTICES" / name
                self.assertTrue(notice.read_text().encode() in data, name)

    def test_emulator_rehearsal_browser_manifest(self):
        root = TOOL.parents[1]
        script = (root / "scripts/run-ppsspp-update-e2e.sh").read_text()
        command = re.search(
            r'python3 "\$root/tools/tilefinch_update_tool.py" manifest \\\n'
            r'(?:.*\\\n)*.*--output "\$work/manifest.bin"', script)
        self.assertIsNotNone(command)
        header = (root / "internal/include/tilefinch/swdec_component.h").read_text()
        abi = re.search(r"TILEFINCH_SWDEC_COMPONENT_ABI_VERSION (\d+)u", header)
        self.assertIsNotNone(abi)
        with tempfile.TemporaryDirectory() as temporary:
            work = Path(temporary)
            slot = work / "slot"
            slot.mkdir()
            (slot / "EBOOT.PBP").write_bytes(b"rehearsal-browser")
            (work / "origin").mkdir()
            self.command("pack", "--directory", slot,
                         "--output", work / "origin/tilefinch-update-v1.tfup")
            (work / "notes.txt").write_text("Rehearsal.")
            expanded = command.group().replace("$root", str(root)).replace(
                "$work", str(work)).replace("$decoder_abi", abi.group(1))
            arguments = shlex.split(expanded.replace("\\\n", ""))
            subprocess.run([sys.executable, *arguments[1:]], check=True,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            self.assertIn(("Decoder ABI " + abi.group(1)).encode(),
                          (work / "manifest.bin").read_bytes())

    def test_offline_package_and_low_s_envelope(self):
        with tempfile.TemporaryDirectory() as temporary:
            work = Path(temporary)
            root_private, root_public = self.key(work, "root")
            release_private, release_public = self.key(work, "release")
            root = work / "root.tfur"
            self.command(
                "root", "--version", 1, "--expires", 2_000_000_000,
                "--root-threshold", 1, "--release-threshold", 1,
                "--root-key", root_public, "--release-key", release_public,
                "--output", root,
            )
            self.assertEqual(root.read_bytes()[:2], b"\0\1")

            slot = work / "slot"
            (slot / "fonts").mkdir(parents=True)
            (slot / "EBOOT.PBP").write_bytes(b"test-eboot")
            (slot / "tilefinch-wasm.prx").write_bytes(b"test-wamr")
            (slot / "tilefinch-voice.prx").write_bytes(b"test-stt")
            (slot / "fonts" / "ui.ttf").write_bytes(b"test-font")
            package = work / "tilefinch.tfup"
            self.command("pack", "--directory", slot, "--output", package)
            self.assertEqual(package.read_bytes()[:8], b"TFUPv1\0\0")

            notes = work / "notes.txt"
            notes.write_text("Security and stability update.", encoding="utf-8")
            manifest = work / "manifest.bin"
            with self.assertRaises(subprocess.CalledProcessError):
                self.command(
                    "manifest", "--package", package, "--root-version", 1,
                    "--sequence", 2, "--expires", 2_000_000_000,
                    "--version", "0.1.1", "--tag", "v0.1.1",
                    "--asset", "tilefinch.tfup", "--notes", notes,
                    "--decoder-abi", 3, "--output", manifest,
                )
            self.command(
                "manifest", "--package", package, "--root-version", 1,
                "--sequence", 2, "--expires", 2_000_000_000,
                "--version", "0.1.1", "--tag", "v0.1.1",
                "--asset", "tilefinch.tfup", "--notes", notes,
                "--decoder-abi", 3, "--target", "stable",
                "--output", manifest,
            )
            self.assertIn(
                b"Decoder ABI 3; rebuild if different. ",
                manifest.read_bytes(),
            )
            self.assertIn(b"Update target stable; ", manifest.read_bytes())
            envelope = work / "tilefinch-update-v1.tfum"
            self.command(
                "envelope", "--manifest", manifest,
                "--release-key", release_private, "--output", envelope,
            )
            encoded = envelope.read_bytes()
            self.assertEqual(encoded[:8], b"TFUMv1\0\0")
            signature = encoded[-64:]
            self.assertGreater(int.from_bytes(signature[:32], "big"), 0)
            self.assertLessEqual(
                int.from_bytes(signature[32:], "big"), P256_ORDER // 2
            )
            self.assertLessEqual(len(encoded), 16 * 1024)
            self.assertLessEqual(len(package.read_bytes()), 32 * 1024 * 1024)

            forbidden = work / "browser-with-model" / "voice-model"
            forbidden.mkdir(parents=True)
            (forbidden / "mdef").write_bytes(b"model")
            with self.assertRaises(subprocess.CalledProcessError):
                self.command(
                    "pack", "--directory", forbidden.parent,
                    "--output", work / "forbidden.tfup",
                )

            component = work / "component"
            (component / "model" / "en-us").mkdir(parents=True)
            (component / "LICENSES").mkdir()
            (component / "model-info.tfv").write_bytes(b"TFVINFO1")
            (component / "model" / "en-us" / "mdef").write_bytes(b"model")
            (component / "LICENSES" / "MODEL.txt").write_bytes(b"notice")
            voice_package = work / "voice.tfvp"
            self.command(
                "pack", "--component", "--directory", component,
                "--output", voice_package,
            )
            self.assertEqual(voice_package.read_bytes()[:8], b"TFVPv1\0\0")
            voice_manifest = work / "voice-manifest.bin"
            self.command(
                "manifest", "--component", "--package", voice_package,
                "--root-version", 1, "--sequence", 1,
                "--expires", 2_000_000_000, "--version", "en-US-1",
                "--tag", "voice-en-us-v1",
                "--asset", "tilefinch-voice-en-us-v1.tfvp",
                "--output", voice_manifest,
            )
            voice_envelope = work / "tilefinch-voice-en-us-v1.tfvm"
            self.command(
                "envelope", "--component", "--manifest", voice_manifest,
                "--release-key", release_private, "--output", voice_envelope,
            )
            self.assertEqual(voice_envelope.read_bytes()[:8], b"TFVMv1\0\0")
            with self.assertRaises(subprocess.CalledProcessError):
                self.command(
                    "envelope", "--component", "--manifest", manifest,
                    "--release-key", release_private,
                    "--output", work / "wrong-kind.tfvm",
                )
            with self.assertRaises(subprocess.CalledProcessError):
                self.command(
                    "envelope", "--manifest", voice_manifest,
                    "--release-key", release_private,
                    "--output", work / "wrong-kind.tfum",
                )

            glyph_package = work / "tilefinch-glyph-ja-v1.tfgf"
            glyph_package.write_bytes(b"TFGFv1\0\0test-glyph-pack")
            glyph_manifest = work / "glyph-manifest.bin"
            self.command(
                "manifest", "--glyph-component",
                "--package", glyph_package, "--root-version", 1,
                "--sequence", 1, "--expires", 2_000_000_000,
                "--version", "ja-1", "--tag", "glyph-ja-v1",
                "--asset", "tilefinch-glyph-ja-v1.tfgf",
                "--output", glyph_manifest,
            )
            self.assertEqual(
                int.from_bytes(glyph_manifest.read_bytes()[26:28], "big"), 3
            )
            glyph_envelope = work / "tilefinch-glyph-ja-v1.tfgm"
            self.command(
                "envelope", "--glyph-component",
                "--manifest", glyph_manifest,
                "--release-key", release_private,
                "--output", glyph_envelope,
            )
            self.assertEqual(glyph_envelope.read_bytes()[:8], b"TFGMv1\0\0")
            with self.assertRaises(subprocess.CalledProcessError):
                self.command(
                    "envelope", "--component", "--manifest", glyph_manifest,
                    "--release-key", release_private,
                    "--output", work / "wrong-kind.tfvm",
                )

            developer_manifest = work / "developer-manifest.bin"
            self.command(
                "manifest", "--package", package, "--root-version", 1,
                "--sequence", 2, "--expires", 2_000_000_000,
                "--version", "0.1.1-dev", "--tag", "developer",
                "--asset", "tilefinch.tfup", "--notes", notes,
                "--decoder-abi", 3, "--target", "developer",
                "--output", developer_manifest,
            )
            developer_envelope = work / "developer-update.tfum"
            self.command(
                "developer-envelope", "--manifest", developer_manifest,
                "--output", developer_envelope,
            )
            developer = developer_envelope.read_bytes()
            self.assertEqual(developer[:8], b"TFUMv1\0\0")
            self.assertEqual(developer[10], 0)  # no root rotations
            self.assertEqual(developer[-1], 0)  # no signatures
            self.assertEqual(
                len(developer), 14 + len(developer_manifest.read_bytes())
            )


if __name__ == "__main__":
    unittest.main()
