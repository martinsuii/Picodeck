"""Tests for apps_sdk/pack.py."""

import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PACK = ROOT / "apps_sdk" / "pack.py"
TOC_SIZE = 40


def run_pack(appdir, out=None):
    cmd = [sys.executable, str(PACK), str(appdir)]
    if out is not None:
        cmd.append(str(out))
    return subprocess.run(cmd, capture_output=True, text=True)


def parse_pap(data):
    magic = data[:4]
    version, count, _r0, _r1 = struct.unpack("<HHHH", data[4:12])
    files = []
    for i in range(count):
        off = 12 + i * TOC_SIZE
        name = data[off : off + 32].split(b"\0", 1)[0].decode("ascii")
        start, size = struct.unpack("<II", data[off + 32 : off + 40])
        files.append((name, start, size))
    return magic, version, files


class PackTest(unittest.TestCase):
    def make_app(self, tmp, folder="hello"):
        app = Path(tmp) / folder
        app.mkdir()
        (app / "app.ini").write_text("name=Hello\nversion=1.0\n")
        (app / "app.bin").write_bytes(b"\x00\x01\x02\x03" * 32)
        (app / "main.c").write_text("// not packaged\n")
        (app / "notes.md").write_text("not packaged\n")
        (app / "config.ini").write_text("state=runtime\n")
        (app / "data").mkdir()
        (app / "data" / "save.bin").write_bytes(b"nope")
        return app

    def test_packs_ini_and_bin_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            app = self.make_app(tmp)
            out = Path(tmp) / "hello.pap"
            proc = run_pack(app, out)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            data = out.read_bytes()

            magic, version, files = parse_pap(data)
            self.assertEqual(magic, b"PAPP")
            self.assertEqual(version, 1)
            self.assertEqual([f[0] for f in files], ["APP.BIN", "APP.INI"])

            by_name = {name: (start, size) for name, start, size in files}
            self.assertEqual(by_name["APP.BIN"][1], (app / "app.bin").stat().st_size)
            self.assertEqual(by_name["APP.INI"][1], (app / "app.ini").stat().st_size)
            # The payload sits after the header and the table of contents.
            self.assertEqual(by_name["APP.BIN"][0], 12 + 2 * TOC_SIZE)
            for name, start, size in files:
                self.assertLessEqual(start + size, len(data), name)

    def test_missing_app_bin_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            app = self.make_app(tmp)
            (app / "app.bin").unlink()
            proc = run_pack(app)
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("app.bin is missing", proc.stderr)

    def test_missing_app_ini_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            app = self.make_app(tmp)
            (app / "app.ini").unlink()
            proc = run_pack(app)
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("app.ini is missing", proc.stderr)

    def test_long_folder_name_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            app = self.make_app(tmp, folder="longname9")
            proc = run_pack(app)
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("longer than 8 chars", proc.stderr)

    def test_long_file_name_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            app = self.make_app(tmp)
            (app / "toolongbase.txt").write_text("x")
            proc = run_pack(app)
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("is not an 8.3 name", proc.stderr)

    def test_default_output_inside_app_folder(self):
        with tempfile.TemporaryDirectory() as tmp:
            app = self.make_app(tmp)
            proc = run_pack(app)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertTrue((app / "hello.pap").is_file())

    def test_packed_example_passes_storefront_validation(self):
        """Cross-check the packer against the storefront parser, if node exists."""
        import shutil

        if not shutil.which("node"):
            self.skipTest("node not available")
        with tempfile.TemporaryDirectory() as tmp:
            app = self.make_app(tmp)
            out = Path(tmp) / "hello.pap"
            proc = run_pack(app, out)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            script = (
                "const fs=require('fs');"
                "const v=require(process.argv[1]);"
                "const r=v.parsePap(fs.readFileSync(process.argv[2]));"
                "console.log(JSON.stringify(r));"
            )
            node = subprocess.run(
                [
                    "node", "-e", script,
                    str(ROOT / "storefront" / "lib" / "validate.js"),
                    str(out),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(node.returncode, 0, node.stderr)
            self.assertIn('"kind":"app"', node.stdout)


if __name__ == "__main__":
    unittest.main()
