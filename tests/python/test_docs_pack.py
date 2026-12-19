import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


class DocsPackTest(unittest.TestCase):
    def test_pack_chunks_manifest_and_developer_codes(self):
        with tempfile.TemporaryDirectory() as td:
            out = Path(td)
            subprocess.check_call(
                [sys.executable, str(ROOT / "docs_src" / "pack_docs.py"),
                 "--out", str(out)],
                stdout=subprocess.DEVNULL,
            )
            pack = (out / "docs.pak").read_bytes()
            manifest = (out / "index.txt").read_text().strip().split("|")
            self.assertEqual(manifest[0], "docs")
            self.assertEqual(int(manifest[2]), len(pack))
            self.assertEqual(manifest[3], "docs.pak")

            chunks = sorted(out.glob("docs.pak.*"))
            self.assertEqual(len(chunks), (len(pack) + 3071) // 3072)
            self.assertEqual(b"".join(c.read_bytes() for c in chunks), pack)

            magic, version, count = struct.unpack_from("<4sHH", pack, 0)
            self.assertEqual(magic, b"PDOC")
            self.assertEqual(version, 1)
            self.assertGreater(count, 5)

            toc = []
            pos = 8
            for _ in range(count):
                name, size = struct.unpack_from("<12sI", pack, pos)
                pos += 16
                toc.append((name.rstrip(b"\0").decode("ascii"), size))
            for name, _ in toc:
                base, *ext = name.split(".")
                self.assertLessEqual(len(base), 8)
                if ext:
                    self.assertLessEqual(len(ext[0]), 3)
            body = pos
            entries = {}
            for name, size in toc:
                entries[name] = pack[body:body + size]
                body += size
            self.assertEqual(body, len(pack))

            index = entries["INDEX.TXT"].decode("utf-8").splitlines()
            self.assertEqual(index[-1].split("|")[0], "Developer codes")
            # Find the Developer codes page named by the last index entry.
            last_file = index[-1].split("|")[1]
            dev = entries[last_file].decode("utf-8")
            for code in ("789789", "471471", "108108", "888222", "888999"):
                self.assertIn(f"(35){code}", dev)

    def test_readme_lists_hidden_calculator_codes(self):
        text = (ROOT / "README.md").read_text(encoding="utf-8")
        self.assertIn("Hidden calculator codes", text)
        for code in ("789789", "471471", "108108", "888222", "888999"):
            self.assertIn(f"(35){code}", text)


if __name__ == "__main__":
    unittest.main()
