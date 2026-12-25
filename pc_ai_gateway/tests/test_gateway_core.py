import json
import pathlib
import sys
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
GW_DIR = REPO_ROOT / "pc_ai_gateway"
if str(GW_DIR) not in sys.path:
    sys.path.insert(0, str(GW_DIR))


class TestGatewayAndRepoIntegrity(unittest.TestCase):
    def test_config_example_schema_and_no_live_secrets(self):
        cfg_path = GW_DIR / "config.example.json"
        self.assertTrue(cfg_path.exists(), "config.example.json must exist")
        cfg = json.loads(cfg_path.read_text(encoding="utf-8"))
        required_keys = {
            "cloud_chat_url",
            "cloud_model",
            "cloud_api_key",
            "board_ip",
            "system_prompt",
            "memory_turns",
            "tts_enabled",
            "wake_words",
            "engine_mode",
        }
        self.assertTrue(required_keys.issubset(cfg.keys()))
        # Ensure template never ships with real API keys
        self.assertFalse(str(cfg["cloud_api_key"]).startswith("sk-"))
        self.assertFalse(str(cfg.get("stt_api_key", "")).startswith("sk-"))
        self.assertFalse(str(cfg.get("muse_sdk_token", "")).startswith("mgst_"))

    def test_lan_ip_filter_rejects_vpn_and_loopback(self):
        # Load helper logic safely without starting HTTP server
        import server

        self.assertFalse(server._is_good_lan_ip(""))
        self.assertFalse(server._is_good_lan_ip("127.0.0.1"))
        self.assertFalse(server._is_good_lan_ip("169.254.12.34"))
        # Must ignore Clash / VPN TUN virtual ranges
        self.assertFalse(server._is_good_lan_ip("198.18.0.1"))
        self.assertFalse(server._is_good_lan_ip("198.19.255.2"))
        # Must accept real private LAN / hotspot IPs
        self.assertTrue(server._is_good_lan_ip("192.168.1.42"))
        self.assertTrue(server._is_good_lan_ip("172.20.10.2"))
        self.assertTrue(server._is_good_lan_ip("10.0.0.15"))

    def test_lora_datasets_structure(self):
        lora_dir = REPO_ROOT / "lora_finetune_kit"
        sft = json.loads((lora_dir / "xiaop_dataset.json").read_text(encoding="utf-8"))
        self.assertIsInstance(sft, list)
        self.assertGreaterEqual(len(sft), 20)
        for sample in sft:
            self.assertIn("instruction", sample)
            self.assertIn("output", sample)
            self.assertTrue(sample["instruction"].strip())
            self.assertTrue(sample["output"].strip())

        dpo = json.loads((lora_dir / "xiaop_dpo.json").read_text(encoding="utf-8"))
        self.assertIsInstance(dpo, list)
        self.assertGreaterEqual(len(dpo), 10)

    def test_esp32p4_partition_table_factory_size(self):
        pt_path = REPO_ROOT / "partitions.csv"
        lines = [
            ln.strip()
            for ln in pt_path.read_text(encoding="utf-8").splitlines()
            if ln.strip() and not ln.strip().startswith("#")
        ]
        found_factory = False
        for ln in lines:
            parts = [p.strip() for p in ln.split(",")]
            if parts[0] == "factory":
                found_factory = True
                size_bytes = int(parts[4], 0)
                # Must be >= 4MB to fit LVGL + CJK fonts + mascot assets
                self.assertGreaterEqual(size_bytes, 4 * 1024 * 1024)
        self.assertTrue(found_factory, "partitions.csv must define a factory app partition")


if __name__ == "__main__":
    unittest.main()
