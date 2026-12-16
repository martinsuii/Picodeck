"""Tests for the UF2 tooling (launcher/bin_to_uf2.py, merge_install_bin.py)."""

import importlib.util
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LAUNCHER = ROOT / "launcher"
PAGE = 256
SECTOR = 4096
RP2040_FAMILY = 0xE48BFF56


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


btu = load_module("bin_to_uf2", LAUNCHER / "bin_to_uf2.py")


def make_image(pages, fill=b"\xff"):
    return b"".join(fill * PAGE if p is None else p for p in pages)


def read_blocks(blob):
    blocks = []
    for off in range(0, len(blob), 512):
        chunk = blob[off : off + 512]
        m0, m1, flags, addr, size, no, total, family = struct.unpack(
            "<IIIIIIII", chunk[:32]
        )
        blocks.append(
            {
                "magic0": m0,
                "magic1": m1,
                "flags": flags,
                "addr": addr,
                "size": size,
                "no": no,
                "total": total,
                "family": family,
                "payload": chunk[32:32 + size],
                "magic_end": struct.unpack("<I", chunk[508:512])[0],
            }
        )
    return blocks


class IsEmptyPageTest(unittest.TestCase):
    def test_empty_pages(self):
        self.assertTrue(btu.is_empty_page(b"\xff" * PAGE))
        self.assertTrue(btu.is_empty_page(b"\x00" * PAGE))

    def test_data_page(self):
        page = bytearray(b"\xff" * PAGE)
        page[123] = 0x42
        self.assertFalse(btu.is_empty_page(bytes(page)))


class BinToUf2Test(unittest.TestCase):
    def convert(self, data, **kwargs):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "in.bin"
            dst = Path(tmp) / "out.uf2"
            src.write_bytes(data)
            btu.bin_to_uf2(src, dst, kwargs.pop("base", 0x10000000), RP2040_FAMILY, **kwargs)
            return read_blocks(dst.read_bytes())

    def test_sector_alignment_includes_empty_pages(self):
        # Data in page 0 and page 17 => sectors 0 and 1 are used, so all 32
        # pages are emitted (RP2040-E14 mitigation).
        pages = [None] * 32
        pages[0] = b"\xaa" * PAGE
        pages[17] = b"\xbb" * PAGE
        blocks = self.convert(make_image(pages))

        self.assertEqual(len(blocks), 32)
        self.assertEqual([b["total"] for b in blocks], [32] * 32)
        self.assertEqual(blocks[0]["addr"], 0x10000000)
        self.assertEqual(blocks[0]["payload"], b"\xaa" * PAGE)
        self.assertEqual(blocks[17]["addr"], 0x10000000 + 17 * PAGE)
        self.assertEqual(blocks[17]["payload"], b"\xbb" * PAGE)
        # Empty pages inside a used sector become 0xFF, not 0x00.
        self.assertEqual(blocks[1]["payload"], b"\xff" * PAGE)

        self.assertEqual(blocks[0]["flags"] & 0x2000, 0x2000)
        self.assertEqual(blocks[0]["family"], RP2040_FAMILY)
        self.assertEqual(blocks[0]["size"], PAGE)
        for i, b in enumerate(blocks):
            self.assertEqual(b["magic0"], 0x0A324655)
            self.assertEqual(b["magic1"], 0x9E5D5157)
            self.assertEqual(b["magic_end"], 0x0AB16F30)
            self.assertEqual(b["no"], i)

    def test_partial_final_sector_is_padded_to_full_sector(self):
        # A binary that ends in the middle of a sector must still emit all
        # 16 pages of that sector for the RP2040-E14 workaround.
        pages = [None] * 16
        pages[0] = b"\xaa" * PAGE
        blocks = self.convert(make_image(pages[:3]))
        self.assertEqual(len(blocks), 16)
        self.assertEqual(blocks[0]["payload"], b"\xaa" * PAGE)
        self.assertTrue(all(b["payload"] == b"\xff" * PAGE for b in blocks[1:]))
        self.assertEqual([b["total"] for b in blocks], [16] * 16)
        self.assertEqual(blocks[-1]["addr"], 0x10000000 + 15 * PAGE)

    def test_skip_below_drops_earlier_sectors(self):
        pages = [None] * 32
        pages[0] = b"\xaa" * PAGE
        pages[17] = b"\xbb" * PAGE
        base = 0x100E0000
        blocks = self.convert(
            make_image(pages),
            base=base,
            skip_below=base + SECTOR,
        )
        self.assertEqual(len(blocks), 16)
        self.assertEqual(blocks[0]["addr"], base + SECTOR)
        self.assertTrue(all(b["addr"] >= base + SECTOR for b in blocks))

    def test_all_empty_image_produces_no_blocks(self):
        blocks = self.convert(make_image([None] * 32))
        self.assertEqual(blocks, [])

    def test_custom_family_id(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "in.bin"
            dst = Path(tmp) / "out.uf2"
            src.write_bytes(b"\x01" * PAGE)
            btu.bin_to_uf2(src, dst, 0x10000000, 0xE48BFF59)
            blocks = read_blocks(dst.read_bytes())
        self.assertEqual(blocks[0]["family"], 0xE48BFF59)


class MergeInstallBinTest(unittest.TestCase):
    def run_merge(self, launcher, recovery, recovery_base="0x10010000"):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            (tmp / "launcher.bin").write_bytes(launcher)
            (tmp / "recovery.bin").write_bytes(recovery)
            out = tmp / "install.bin"
            proc = subprocess.run(
                [
                    sys.executable,
                    str(LAUNCHER / "merge_install_bin.py"),
                    str(tmp / "launcher.bin"),
                    str(tmp / "recovery.bin"),
                    str(out),
                    "--base", "0x10000000",
                    "--recovery-base", recovery_base,
                ],
                capture_output=True,
                text=True,
            )
            merged = out.read_bytes() if out.exists() else b""
            return proc, merged

    def test_merges_with_gap(self):
        launcher = b"\x11" * 0x100
        recovery = b"\x22" * 0x40
        proc, merged = self.run_merge(launcher, recovery)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(len(merged), 0x10000 + 0x40)
        self.assertEqual(merged[:0x100], launcher)
        self.assertEqual(merged[0x100:0x10000], b"\xff" * (0x10000 - 0x100))
        self.assertEqual(merged[0x10000:], recovery)

    def test_overlap_is_rejected(self):
        proc, merged = self.run_merge(b"\x11" * 0x2000, b"\x22" * 0x40,
                                      recovery_base="0x10001000")
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("overlaps recovery base", proc.stderr)
        self.assertEqual(merged, b"")


if __name__ == "__main__":
    unittest.main()
