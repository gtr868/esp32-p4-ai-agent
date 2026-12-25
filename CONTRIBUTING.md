# 参与贡献 / Contributing to ESP32-P4 AI Agent

感谢你关注并愿意参与 **ESP32-P4 AI Agent (P4-Jarvis)** 的开源建设！无论是修复 Bug、适配新屏幕/新传感器、优化 LVGL 界面、扩展 AI Agent 工具，还是完善英文/中文文档，都非常欢迎。

## 贡献流程 / How to Contribute

1. **Fork** 本仓库并克隆到本地：
   ```bash
   git clone https://github.com/<your-username>/esp32-p4-ai-agent.git
   cd esp32-p4-ai-agent
   ```
2. 新建特性或修复分支：
   ```bash
   git checkout -b feat/your-feature-name
   ```
3. 本地验证：
   * 修改 Python 网关后，确认 `python -m py_compile pc_ai_gateway/*.py` 无报错；
   * 修改 ESP32-P4 固件后，确认 `idf.py build` 编译通过；
   * **严禁提交** `pc_ai_gateway/config.json`、`muse_pairing.json`、个人 API Key、摄像头抓拍图或超大模型文件（CI 会自动拦截）。
4. 使用规范的提交信息（Conventional Commits，例如 `feat: ...`、`fix: ...`、`docs: ...`）提交并推送分支，发起 **Pull Request**。

## 安全提醒 / Security Reminder

提交 Issue 或日志截图前，请务必移除或打码任何个人 API Key、Wi-Fi 密码或设备配对 Token。
