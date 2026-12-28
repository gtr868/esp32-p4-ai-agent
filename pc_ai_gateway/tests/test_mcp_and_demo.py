import base64
import json
import pathlib
import sys
import unittest
import xml.etree.ElementTree as ET

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
GW_DIR = REPO_ROOT / "pc_ai_gateway"
if str(GW_DIR) not in sys.path:
    sys.path.insert(0, str(GW_DIR))

import demo_board
import mcp_server


class TestDemoBoardAndMCPServer(unittest.TestCase):
    def setUp(self):
        self.board = demo_board.VirtualESP32P4Board()
        self.mcp = mcp_server.P4HardwareMCPServer(demo_mode=True)

    def test_demo_board_status_control_and_media(self):
        st, _, raw = self.board.handle_request("/api/status", method="GET")
        self.assertEqual(st, 200)
        data = json.loads(raw.decode("utf-8"))
        self.assertTrue(data["demo_mode"])
        self.assertGreater(data["psram_mb"], 0)

        st, _, _ = self.board.handle_request(
            "/api/control?brightness=85&mode=2&msg=Hello+P4", method="POST"
        )
        self.assertEqual(st, 200)
        _, _, raw2 = self.board.handle_request("/api/status", method="GET")
        data2 = json.loads(raw2.decode("utf-8"))
        self.assertEqual(data2["brightness"], 85)
        self.assertEqual(data2["mode"], 2)
        self.assertEqual(data2["last_screen_msg"], "Hello P4")

        st, _, jpg = self.board.handle_request("/api/live.jpg?sfx=1", method="GET")
        self.assertEqual(st, 200)
        self.assertTrue(jpg.startswith(b"\xff\xd8"), "Camera snapshot must be valid JPEG")

        st, _, scr = self.board.handle_request("/api/screen.jpg", method="GET")
        self.assertEqual(st, 200)
        self.assertTrue(scr.startswith(b"\xff\xd8"), "Screen mirror must be valid JPEG")

    def test_mcp_initialize_list_and_all_hardware_tools(self):
        # 1. initialize
        init_resp = self.mcp.handle_jsonrpc({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
        self.assertEqual(init_resp["id"], 1)
        self.assertEqual(init_resp["result"]["serverInfo"]["name"], "esp32-p4-ai-agent-mcp")

        # 2. tools/list
        list_resp = self.mcp.handle_jsonrpc({"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}})
        tool_names = {t["name"] for t in list_resp["result"]["tools"]}
        self.assertEqual(
            tool_names,
            {
                "p4_get_status",
                "p4_capture_photo",
                "p4_capture_screen",
                "p4_show_message",
                "p4_play_audio",
                "p4_speak_tts",
            },
        )

        # 3. tools/call -> p4_get_status
        st_resp = self.mcp.handle_jsonrpc(
            {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "p4_get_status", "arguments": {}}}
        )
        self.assertFalse(st_resp["result"]["isError"])
        payload = json.loads(st_resp["result"]["content"][0]["text"])
        self.assertTrue(payload["demo_mode"])

        # 4. tools/call -> p4_capture_photo returns native MCP image/jpeg
        cam_resp = self.mcp.handle_jsonrpc(
            {
                "jsonrpc": "2.0",
                "id": 4,
                "method": "tools/call",
                "params": {"name": "p4_capture_photo", "arguments": {"shutter_sound": True}},
            }
        )
        self.assertFalse(cam_resp["result"]["isError"])
        img_blocks = [b for b in cam_resp["result"]["content"] if b.get("type") == "image"]
        self.assertEqual(len(img_blocks), 1)
        self.assertEqual(img_blocks[0]["mimeType"], "image/jpeg")
        decoded = base64.b64decode(img_blocks[0]["data"])
        self.assertTrue(decoded.startswith(b"\xff\xd8"))

        # 5. tools/call -> p4_show_message & p4_play_audio & p4_speak_tts
        for cid, name, args in [
            (5, "p4_show_message", {"message": "MCP Connected", "mode": 1, "brightness": 80}),
            (6, "p4_play_audio", {"action": "chime", "volume": 65, "mic_gain_db": 30}),
            (7, "p4_speak_tts", {"text": "Hello from MCP"}),
            (8, "p4_capture_screen", {}),
        ]:
            r = self.mcp.handle_jsonrpc(
                {"jsonrpc": "2.0", "id": cid, "method": "tools/call", "params": {"name": name, "arguments": args}}
            )
            self.assertFalse(r["result"]["isError"], f"MCP tool {name} failed: {r}")

    def test_web_flasher_manifest_and_svg_architecture_valid(self):
        manifest = json.loads((REPO_ROOT / "docs" / "flash" / "manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(manifest["builds"][0]["chipFamily"], "ESP32-P4")
        self.assertEqual(manifest["builds"][0]["parts"][0]["offset"], 0)

        svg_path = REPO_ROOT / "docs" / "images" / "architecture.svg"
        tree = ET.parse(svg_path)
        self.assertTrue(tree.getroot().tag.endswith("svg"))

    def test_proactive_os_module_imports_cross_platform(self):
        import proactive_os

        self.assertTrue(hasattr(proactive_os, "get_proactive_os"))


if __name__ == "__main__":
    unittest.main()
