# Security Policy / 安全策略

## Reporting a Vulnerability / 报告安全漏洞

如果你在使用 **ESP32-P4 AI Agent (P4-Jarvis)** 时发现任何安全问题（例如局域网接口鉴权风险、命令注入隐患或敏感信息泄露），**请勿在公开 Issue 中直接贴出可利用细节或个人密钥**。

请通过 GitHub Security Advisories（仓库顶栏 **Security → Advisories → Report a vulnerability**）私密提交报告，说明复现步骤与影响范围，我们会第一时间核查修复。

## Deployment Best Practices / 部署安全建议

* **严禁将 `pc_ai_gateway/config.json`、`muse_pairing.json` 或任何 API Key 提交至公开仓库**（项目 `.gitignore` 与 GitHub Actions CI 均已设置拦截门禁）。
* PC AI 网关（默认监听 `:8765`）具备桌面 GUI 操控与工具调用能力，**仅建议在受信任的个人局域网 / 手机热点内运行**，切勿直接将 `:8765` 端口映射到公网。
* 若使用可选的 ESP32-S3 射频雷达模块，请遵守当地无线电法规，仅运行只收不发的被动扫描（`cell_scan`）模式。
