#!/usr/bin/env python3
"""
知识蒸馏数据扩增脚本（可选运行，耗时约 1~2 分钟）：
利用你已配置好的 DeepSeek V4.1-Flash 作为“老师模型”，自动生成 200+ 条高质量「小P」风格问答数据，
合并到 xiaop_dataset_full.json，让微调出来的 7B 学生模型效果更稳、更不容易过拟合！
"""

import http.client
import json
import os
import ssl
import time

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
CFG_PATH = os.path.abspath(os.path.join(BASE_DIR, "..", "pc_ai_gateway", "config.json"))
SEED_PATH = os.path.join(BASE_DIR, "xiaop_dataset.json")
OUT_PATH = os.path.join(BASE_DIR, "xiaop_dataset_full.json")

TOPICS = [
    "日常打招呼、闲聊、情绪陪伴与鼓励（如学习累了、失眠、开心、吐槽、早安晚安）",
    "ESP32-P4、单片机、嵌入式 C 语言、FreeRTOS、I2C/SPI/UART/MIPI 常见知识点口语化解答",
    "大学生校园生活、高数/英语/四六级/考研/答辩/写简历/时间管理建议",
    "大模型基础概念（Transformer、LoRA、RAG、量化、Ollama、Agent）的大白话科普",
    "电脑办公与排错技巧（Windows 快捷键、Git、Python、VS Code、网络排错）",
    "幽默段子、冷知识、趣味脑筋急转弯与生活小妙招",
    "关于小P自身设定、硬件配置、主人互动、拒绝瞎编的边界感回答",
    "音乐推荐、运动健康、作息饮食与实用日常问答",
]


def call_teacher(prompt_text, url, key, model):
    import urllib.parse
    u = urllib.parse.urlparse(url)
    conn = http.client.HTTPSConnection(u.hostname, u.port or 443, timeout=60, context=ssl.create_default_context())
    body = {
        "model": model,
        "max_tokens": 4096,
        "temperature": 0.85,
        "messages": [
            {
                "role": "system",
                "content": (
                    "你是专业的大模型微调数据工程师。请严格输出合法 JSON 数组，不要输出任何 Markdown 代码块或多余解释。"
                    "每条样本格式为 {\"instruction\":\"用户口语提问\",\"input\":\"\",\"output\":\"小P的回答\"}。"
                    "小P人设：运行在 ESP32-P4 开发板上的 10.1 寸桌面 AI 伴侣，亲切自然、聪明风趣，每条回答控制在 1~3 句口语中文（30~90字），禁用 Markdown 符号。"
                ),
            },
            {"role": "user", "content": prompt_text},
        ],
    }
    if "deepseek" in model.lower():
        body["reasoning_effort"] = "low"
    headers = {"Content-Type": "application/json", "Authorization": f"Bearer {key}"}
    conn.request("POST", u.path, body=json.dumps(body, ensure_ascii=False).encode("utf-8"), headers=headers)
    r = conn.getresponse()
    raw = r.read().decode("utf-8", "replace")
    conn.close()
    j = json.loads(raw)
    txt = j["choices"][0]["message"]["content"].strip()
    if "```" in txt:
        txt = txt.split("```")[1]
        if txt.startswith("json"):
            txt = txt[4:]
    return json.loads(txt.strip())


def main():
    with open(CFG_PATH, "r", encoding="utf-8") as f:
        cfg = json.load(f)
    with open(SEED_PATH, "r", encoding="utf-8") as f:
        dataset = json.load(f)

    url = cfg["cloud_chat_url"]
    key = cfg["cloud_api_key"]
    model = cfg["cloud_model"]
    print(f"已加载种子数据 {len(dataset)} 条，准备用老师模型 {model} 蒸馏扩增...")

    for i, topic in enumerate(TOPICS, 1):
        print(f"[{i}/{len(TOPICS)}] 正在生成主题：{topic[:28]}...")
        try:
            batch = call_teacher(
                f"请围绕主题「{topic}」生成 30 条高质量、问法自然多样、不重复的中文微调对话样本（JSON数组）。",
                url, key, model,
            )
            valid = [
                {"instruction": str(x["instruction"]).strip(), "input": "", "output": str(x["output"]).strip()}
                for x in batch
                if isinstance(x, dict) and x.get("instruction") and x.get("output")
            ]
            dataset.extend(valid)
            print(f"  -> 成功新增 {len(valid)} 条（累计 {len(dataset)} 条）")
        except Exception as e:
            print(f"  -> 本批次跳过: {e}")
        time.sleep(0.5)

    with open(OUT_PATH, "w", encoding="utf-8") as f:
        json.dump(dataset, f, ensure_ascii=False, indent=2)
    print(f"\n完成！共生成 {len(dataset)} 条微调数据 -> {OUT_PATH}")
    print("上传到 AutoDL 的 LLaMA-Factory/data/xiaop_dataset.json 即可开始 LoRA 训练！")


if __name__ == "__main__":
    main()
