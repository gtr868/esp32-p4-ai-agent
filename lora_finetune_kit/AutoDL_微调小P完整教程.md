# 从 0 到 1：用 AutoDL (RTX 4090) 低成本 LoRA 微调你的专属「小P 7B」并部署到本机 RTX 4060 + ESP32-P4

> **你的硬件神仙组合**：
> - **训练端**：AutoDL 租 1 张 RTX 4090 (24GB) 约 **2 元/小时**，全程跑完仅需 **30~45 分钟（总花费不到 ¥3~5 元！）**
> - **长期运行端**：你的笔记本自带 **RTX 4060 Laptop (8GB 显存) + Ollama 0.20.5**！把微调好并量化的 4.7GB `xiaop-7b-q4_k_m.gguf` 下载回来放进本机 Ollama，**以后永久 0 元离线运行，速度飙到 50 字/秒**，直接接上你的 ESP32-P4 开发板！

---

## 第 1 步（在自己电脑上，2 分钟）：扩增专属数据集（知识蒸馏）

本文件夹已经自带了 40 条精选种子数据 `xiaop_dataset.json`。
想让小P微调后效果更强，直接在自己电脑上运行知识蒸馏脚本（用你现有的 DeepSeek API 2 分钟自动扩增到 **280 条**小P专属问答）：

```powershell
cd <path-to-repo>\lora_finetune_kit
python expand_dataset.py
```

运行完会生成 `xiaop_dataset_full.json`（你也可以打开它随便加你自己想让小P记住的口头禅、专业课知识、个人信息！）。

---

## 第 2 步：去 AutoDL 租一张 RTX 4090（按量计费，用完即关！）

1. 打开 **AutoDL 算力云**（`https://www.autodl.com`），注册并充 **¥10 元**就绰绰有余。
2. 点 **「算力市场」**：
   - **计费方式**：选 **按量计费**（约 ¥1.8~2.2 / 小时，切记不要选包日/包月）
   - **GPU 型号**：选 **RTX 4090 (24GB)**（随便选一个有空余卡的区域）
   - **基础镜像**：选 **PyTorch → 2.3.0 / 2.5.1 → Python 3.10 / 3.12 → CUDA 12.1+**（或者在 **社区镜像** 里直接搜 `LLaMA-Factory`，连环境都不用装！）
3. 点击 **「立即创建」**，等 30 秒开机后，点右侧 **「JupyterLab」** 打开网页终端（Terminal）。

---

## 第 3 步：在 AutoDL 终端里一键安装 LLaMA-Factory 并放进数据（5 分钟）

在 JupyterLab 里打开 **Terminal**，逐段复制运行：

```bash
# 1. 开启 AutoDL 学术加速（下载 GitHub / 模型飞快！）
source /etc/network_turbo

# 2. 进入数据盘（空间大，不占系统盘）
cd /root/autodl-tmp

# 3. 克隆并安装 LLaMA-Factory（如果选了社区镜像已装好，可跳过这步）
git clone --depth 1 https://github.com/hiyouga/LLaMA-Factory.git
cd LLaMA-Factory
pip install -e ".[torch,metrics]" -i https://pypi.tuna.tsinghua.edu.cn/simple
pip install modelscope -i https://pypi.tuna.tsinghua.edu.cn/simple
```

**上传我们的微调文件**：
在 JupyterLab 左侧文件栏进入 `/root/autodl-tmp/LLaMA-Factory/`：
1. 把你电脑上的 `xiaop_dataset_full.json`（或 `xiaop_dataset.json`）拖进 `LLaMA-Factory/data/` 并改名为 **`xiaop_dataset.json`**；
2. 把 `train_xiaop_lora.yaml` 和 `merge_xiaop_lora.yaml` 拖进 `LLaMA-Factory/` 根目录；
3. 注册数据集（在终端执行下面这句 Python 一键写入 `data/dataset_info.json`）：

```bash
cd /root/autodl-tmp/LLaMA-Factory
python -c '
import json
p = "data/dataset_info.json"
d = json.load(open(p, encoding="utf-8"))
d["xiaop_dataset"] = {"file_name": "xiaop_dataset.json", "columns": {"prompt": "instruction", "query": "input", "response": "output"}}
json.dump(d, open(p, "w", encoding="utf-8"), ensure_ascii=False, indent=2)
print("xiaop_dataset 注册成功！")
'
```

---

## 第 4 步：启动 LoRA 微调！（约 8~12 分钟，支持可视化 Loss 曲线）

开启 ModelScope 国内高速源（下 Qwen2.5-7B-Instruct 只要 2 分钟！），一行命令开训：

```bash
cd /root/autodl-tmp/LLaMA-Factory
export USE_MODELSCOPE_HUB=1
llamafactory-cli train train_xiaop_lora.yaml
```

> **提示**：你也可以用可视化网页版点鼠标微调：`USE_MODELSCOPE_HUB=1 llamafactory-cli webui`，按 AutoDL 的「自定义服务」映射 7860 端口即可在浏览器看实时界面！
> 训练完后在 `saves/xiaop-7b/lora/sft/training_loss.png` 会自动保存漂亮的 **Loss 下降曲线图**，记得下载留着写简历和答辩 PPT！

---

## 第 5 步：合并 LoRA 权重并转成 Q4_K_M GGUF（约 5 分钟）

### 5.1 把 LoRA 权重合并回 Qwen2.5-7B
```bash
cd /root/autodl-tmp/LLaMA-Factory
export USE_MODELSCOPE_HUB=1
llamafactory-cli export merge_xiaop_lora.yaml
```

### 5.2 用 `llama.cpp` 转成 4.7GB 的 `xiaop-7b-q4_k_m.gguf`（完美适配你的 RTX 4060 8GB）
```bash
cd /root/autodl-tmp
git clone --depth 1 https://github.com/ggml-org/llama.cpp.git
cd llama.cpp
pip install -r requirements/requirements-convert_hf_to_gguf.txt -i https://pypi.tuna.tsinghua.edu.cn/simple

# 先转 F16 GGUF
python convert_hf_to_gguf.py /root/autodl-tmp/LLaMA-Factory/models/xiaop-7b-merged \
  --outfile /root/autodl-tmp/xiaop-7b-f16.gguf --outtype f16

# 编译量化工具并量化为 Q4_K_M (~4.7GB)
cmake -B build && cmake --build build --target llama-quantize -j
./build/bin/llama-quantize /root/autodl-tmp/xiaop-7b-f16.gguf /root/autodl-tmp/xiaop-7b-q4_k_m.gguf Q4_K_M
ls -lh /root/autodl-tmp/xiaop-7b-q4_k_m.gguf
```

### 5.3 下载回自己电脑 & 立刻关机释放算力！
1. 在 JupyterLab 左侧找到 `/root/autodl-tmp/xiaop-7b-q4_k_m.gguf`（以及 `saves/xiaop-7b/lora/sft/training_loss.png`），右键 **Download** 下载到你电脑的 `<path-to-repo>\lora_finetune_kit\`；
2. **非常重要！下载完成后回到 AutoDL 控制台点击「关机 / 销毁实例」停止计费！**

---

## 第 6 步：导入本机 RTX 4060 Ollama，连上 ESP32-P4！（2 分钟）

回到你自己的 Windows 电脑 PowerShell：

```powershell
# 1. 启动本机 Ollama（如果右下角托盘已运行可跳过）
Start-Process ollama -ArgumentList "serve"
Start-Sleep -Seconds 2

# 2. 用我们准备好的 Modelfile 创建你的专属模型 xiaop-7b
cd <path-to-repo>\lora_finetune_kit
ollama create xiaop-7b -f Modelfile

# 3. 命令行先试聊一句看看效果！
ollama run xiaop-7b "你好小P，介绍一下你自己和你的硬件吧！"
```

### 最后一步：一键接到你的 ESP32-P4 10.1 寸开发板！
打开电脑浏览器 **`http://127.0.0.1:8765`** → 右下角设置栏：
- **主大脑 URL**：填 `http://127.0.0.1:11434/v1/chat/completions`
- **主大脑模型名**：填 `xiaop-7b`
- **API Key**：填 `ollama`
- 点 **【保存全部配置】** → 点 **【① 接入电脑 AI 网关】**

搞定！现在对着 ESP32-P4 喊 **「你好，小P，介绍一下你自己！」**，回复你的就是**你亲手微调、跑在你自己 RTX 4060 显卡上、0 成本离线运行的专属「小P 7B」大模型**！
