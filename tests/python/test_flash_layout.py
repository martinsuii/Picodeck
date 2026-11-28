"""Parse the flash layout constants from the firmware, SDK and linker scripts
and assert they agree. This mirrors the "invariants - do not break these"
section of docs_src/contributing.md.

The files are plain text with a handful of literals, so regex parsing is
enough and avoids depending on an ARM cross-compiler.
"""

import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def defines(text):
    """Map of #define NAME -> int for hex/decimal literals, last one wins."""
    out = {}
    for name, value in re.findall(
        r"^[ \t]*#define[ \t]+([A-Z0-9_]+)[ \t]+(0x[0-9A-Fa-f]+|\d+)[uUlL]*[ \t]*(?://.*)?$",
        text,
        re.M,
    ):
        out[name] = int(value, 0)
    return out


def memory_region(text, region):
    m = re.search(
        rf"{region}\([^)]*\)\s*:\s*ORIGIN\s*=\s*(0x[0-9A-Fa-f]+)\s*,"
        rf"\s*LENGTH\s*=\s*(0x[0-9A-Fa-f]+)",
        text,
    )
    if not m:
        raise AssertionError(f"region {region} not found")
    return int(m.group(1), 16), int(m.group(2), 16)


class FlashLayoutTest(unittest.TestCase):
    def setUp(self):
        self.shared = defines(read("app_shared.h"))
        self.config = defines(read("launcher/config.h"))
        self.launcher_ld = read("launcher/launcher_m1.ld")
        self.recovery_ld = read("launcher/recovery/recovery_m1.ld")
        self.app_ld = read("apps_sdk/app.ld")

    def test_app_slot_matches_linker_script(self):
        base, size = memory_region(self.app_ld, "FLASH")
        self.assertEqual(base, self.shared["APP_SLOT_BASE"])
        self.assertEqual(size, self.shared["APP_SLOT_SIZE"])
        self.assertEqual(base + size, self.shared["APP_RECORD_ADDR"])

    def test_launcher_and_recovery_regions_match(self):
        launcher_base, launcher_len = memory_region(self.launcher_ld, "LAUNCHER")
        recovery_base, recovery_len = memory_region(self.recovery_ld, "RECOVERY")

        self.assertEqual(launcher_base, self.config["LAUNCHER_FLASH_BASE"])
        self.assertEqual(recovery_base, self.config["LAUNCHER_RECOVERY_BASE"])
        self.assertEqual(launcher_len, 0x1B000)  # 108 KB
        self.assertEqual(recovery_len, 0x3000)   # 12 KB

        # The 1 MB layout is contiguous: launcher -> recovery -> state -> CF2.
        self.assertEqual(launcher_base + launcher_len, recovery_base)
        self.assertEqual(recovery_base + recovery_len, self.config["LAUNCHER_STATE_ADDR"])
        self.assertEqual(
            self.config["LAUNCHER_STATE_ADDR"] + 0x1000,
            self.config["LAUNCHER_CF2_ADDR"],
        )
        self.assertEqual(
            self.config["LAUNCHER_CF2_ADDR"] + 0x1000,
            self.config["LAUNCHER_FLASH_END"],
        )

    def test_no_flash_region_overlap(self):
        regions = [
            ("app slot", self.shared["APP_SLOT_BASE"], self.shared["APP_SLOT_SIZE"]),
            ("app record", self.shared["APP_RECORD_ADDR"], 0x1000),
            ("launcher", *memory_region(self.launcher_ld, "LAUNCHER")),
            ("recovery", *memory_region(self.recovery_ld, "RECOVERY")),
            ("settings", self.config["LAUNCHER_STATE_ADDR"], 0x1000),
            ("CF2", self.config["LAUNCHER_CF2_ADDR"], 0x1000),
        ]
        regions.sort(key=lambda r: r[1])
        for (name_a, start_a, size_a), (name_b, start_b, _size_b) in zip(
            regions, regions[1:]
        ):
            self.assertLessEqual(
                start_a + size_a,
                start_b,
                f"{name_a} overlaps {name_b}",
            )

    def test_everything_is_inside_the_first_megabyte(self):
        limit = 0x10100000
        for name in (
            "APP_SLOT_BASE",
            "APP_SLOT_SIZE",
            "APP_RECORD_ADDR",
            "LAUNCHER_SNAPSHOT_ADDR",
            "LAUNCHER_SNAPSHOT_SIZE",
        ):
            self.assertIn(name, self.shared)
        self.assertLess(
            self.shared["APP_SLOT_BASE"] + self.shared["APP_SLOT_SIZE"], limit
        )
        self.assertLess(
            self.shared["LAUNCHER_SNAPSHOT_ADDR"]
            + self.shared["LAUNCHER_SNAPSHOT_SIZE"],
            limit,
        )

    def test_snapshot_does_not_overlap_app_slot(self):
        start = self.shared["LAUNCHER_SNAPSHOT_ADDR"]
        end = start + self.shared["LAUNCHER_SNAPSHOT_SIZE"]
        self.assertLessEqual(end, self.shared["APP_SLOT_BASE"])

    def test_ram_handoff_does_not_overlap_app_ram(self):
        ram_base, ram_len = memory_region(self.app_ld, "RAM")
        ram_end = ram_base + ram_len
        self.assertEqual(ram_end, 0x20037800)

        info = self.shared["APP_INFO_ADDR"]
        net = self.shared["APP_NET_BUF_ADDR"]
        net_end = net + self.shared["APP_NET_BUF_SIZE"]
        module_ram_base = 0x2003A000  # wifi_module/CMakeLists.txt

        self.assertGreaterEqual(info, ram_end)
        self.assertGreaterEqual(net, ram_end)
        self.assertLessEqual(net_end, module_ram_base)
        self.assertLess(info, net)

    def test_app_slot_sits_below_the_launcher(self):
        self.assertLessEqual(
            self.shared["APP_RECORD_ADDR"] + 0x1000,
            self.config["LAUNCHER_FLASH_BASE"],
        )


if __name__ == "__main__":
    unittest.main()
