import importlib.util
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("picodeck_proxy", ROOT / "tools" / "picodeck_proxy.py")
proxy = importlib.util.module_from_spec(spec)
spec.loader.exec_module(proxy)

TOKEN = "0123456789abcdef"

class ProxyTests(unittest.TestCase):
    def test_config_parser(self):
        cfg = proxy.parse_simple_ini("# c\nport=9000\nallow_all=true\nallow=a.test, b.test\n")
        self.assertEqual(cfg["port"], "9000")
        self.assertTrue(proxy.as_bool(cfg["allow_all"]))
        self.assertIn("a.test", cfg["allow"])

    def test_auth_path(self):
        self.assertEqual(proxy.parse_auth_path(f"/T/{TOKEN}/ping", TOKEN), ("ping", "", ""))
        self.assertEqual(proxy.parse_auth_path(f"/T/{TOKEN}/status", TOKEN), ("status", "", ""))
        self.assertEqual(
            proxy.parse_auth_path(f"/T/{TOKEN}/https/pico.msuii.dev/assets/a.txt?x=1", TOKEN),
            ("fetch", "pico.msuii.dev", "/assets/a.txt?x=1"),
        )
        self.assertIsNone(proxy.parse_auth_path("/T/bad/ping", TOKEN))
        self.assertIsNone(proxy.parse_auth_path(f"/T/{TOKEN}/https/", TOKEN))
        self.assertIsNone(proxy.parse_auth_path(f"/T/{TOKEN}/https/host@evil/x", TOKEN))

    def test_allowlist(self):
        self.assertTrue(proxy.host_allowed("pico.msuii.dev", False, ["pico.msuii.dev"]))
        self.assertFalse(proxy.host_allowed("evil.test", False, ["pico.msuii.dev"]))
        self.assertTrue(proxy.host_allowed("evil.test", True, ["pico.msuii.dev"]))
        self.assertTrue(proxy.host_allowed("a.example.com", False, ["*.example.com"]))
        self.assertFalse(proxy.host_allowed("badexample.com", False, ["*.example.com"]))

    def test_private_address_detection(self):
        self.assertTrue(proxy.is_private_address("127.0.0.1"))
        self.assertTrue(proxy.is_private_address("192.168.1.1"))
        self.assertTrue(proxy.is_private_address("169.254.1.1"))
        self.assertFalse(proxy.is_private_address("93.184.216.34"))

    def test_auth_file_format(self):
        with tempfile.TemporaryDirectory() as d:
            f = proxy.write_auth_file(d, "192.168.1.50", 8788, TOKEN)
            self.assertEqual(f.name, "PROXY.PXY")
            self.assertEqual(f.read_text(), f"192.168.1.50|8788|{TOKEN}\n")

    def test_client_tracker(self):
        tr = proxy.ClientTracker()
        self.assertTrue(tr.start("192.168.1.10", "https://pico.msuii.dev/a"))
        tr.finish("192.168.1.10", 123)
        rows = tr.snapshot()
        self.assertEqual(len(rows), 1)
        self.assertEqual(rows[0]["ip"], "192.168.1.10")
        self.assertEqual(rows[0]["requests"], 1)
        self.assertEqual(rows[0]["bytes"], 123)
        self.assertIn("192.168.1.10", proxy.format_clients(rows))

if __name__ == "__main__":
    unittest.main()
