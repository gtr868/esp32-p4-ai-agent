#include "web_portal.h"
#include "net_manager.h"
#include "audio_engine.h"
#include "offline_sr.h"
#include "camera_engine.h"
#include "face_who.h"
#include "mcp_server.h"
#include "proactive_os.h"
#include "esp_hosted.h"
#include "screen_mirror.h"
#include "muse_ble_relay.h"
#include "ai_brain.h"
#include "usb_hid_input.h"
#include "usb_msc_storage.h"
#include "sd_storage.h"
#include "rf_radar.h"
#include "sys_profiler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include <errno.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "cJSON.h"

static const char *TAG = "WEB_PORTAL";

static httpd_handle_t s_server = NULL;
static httpd_handle_t s_stream_server = NULL;
static web_portal_callbacks_t s_cbs = {0};

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(char *dst, size_t dst_len, const char *src)
{
    size_t i = 0;
    while (*src && i + 1 < dst_len) {
        if (*src == '%' && isxdigit((unsigned char)src[1]) && isxdigit((unsigned char)src[2])) {
            int hi = hex_val(src[1]);
            int lo = hex_val(src[2]);
            dst[i++] = (char)((hi << 4) | lo);
            src += 3;
        } else if (*src == '+') {
            dst[i++] = ' ';
            src++;
        } else {
            dst[i++] = *src++;
        }
    }
    dst[i] = '\0';
}

static const char *INDEX_HTML =
"<!DOCTYPE html><html lang=\"zh-CN\"><head><meta charset=\"UTF-8\">"
"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
"<title>P4-Jarvis 多模态控制台</title><style>"
"*{box-sizing:border-box;margin:0;padding:0;font-family:-apple-system,\"Microsoft YaHei\",Segoe UI,Roboto,sans-serif}"
"body{background:#090e1c;color:#e6f1ff;padding:18px;max-width:860px;margin:0 auto}"
"h1{color:#00e5ff;font-size:24px;margin-bottom:4px;letter-spacing:1px}"
".sub{color:#8899b4;font-size:13px;margin-bottom:16px}"
".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(260px,1fr));gap:14px;margin-bottom:14px}"
".card{background:#111a2e;border:1px solid #1f355e;border-radius:14px;padding:16px}"
".card h2{font-size:15px;color:#00e5ff;letter-spacing:.5px;margin-bottom:10px}"
".kv{display:flex;justify-content:space-between;padding:5px 0;border-bottom:1px solid #1a2744;font-size:13px;gap:10px}"
".kv:last-child{border:none}.k{color:#8899b4;white-space:nowrap}.v{color:#eef6ff;font-weight:600;text-align:right;word-break:break-all}"
".ok{color:#00e676}.warn{color:#ffb300}.off{color:#90a4ae}"
".btns{display:grid;grid-template-columns:repeat(4,1fr);gap:8px;margin-bottom:14px}"
"button{background:#16223a;color:#e6f1ff;border:1px solid #2b477a;border-radius:10px;padding:11px 8px;font-size:14px;font-weight:600;cursor:pointer;transition:.15s}"
"button:hover{filter:brightness(1.2)}button:active{transform:scale(.97)}"
".b0{border-color:#00e5ff;color:#00e5ff}.b1{border-color:#00e676;color:#00e676}"
".b2{border-color:#9c6bff;color:#b58eff}.b3{border-color:#ffb300;color:#ffb300}"
".act{background:#1e355e;box-shadow:0 0 12px rgba(0,229,255,.35)}"
"input[type=range]{width:100%;accent-color:#00e5ff;margin:8px 0 4px}"
"input[type=text],input[type=password],textarea{width:100%;background:#0a1122;color:#fff;border:1px solid #27406d;border-radius:8px;padding:10px;font-size:14px;margin-bottom:8px}"
".row{display:flex;gap:8px}.row input{margin:0}.primary{background:#0097a7;border-color:#00e5ff;color:#fff;white-space:nowrap;padding:10px 18px}"
".ai-box{background:#0a1224;border:1px solid #4a3080;border-radius:10px;padding:12px;margin:10px 0;min-height:74px;white-space:pre-wrap;line-height:1.6;font-size:14px;color:#eef6ff}"
".presets{display:flex;flex-wrap:wrap;gap:6px;margin-bottom:10px}.presets button{padding:7px 10px;font-size:12px}"
"details{margin-top:10px;border-top:1px solid #1e2f54;padding-top:10px}summary{cursor:pointer;color:#b58eff;font-weight:700;font-size:13px;margin-bottom:8px}"
"label.chk{display:inline-flex;align-items:center;gap:6px;font-size:13px;color:#b0bec5;margin:6px 14px 8px 0;cursor:pointer}"
"#toast{position:fixed;bottom:18px;right:18px;background:#00b0ff;color:#04101f;padding:10px 16px;border-radius:10px;font-weight:700;display:none;z-index:99}"
"</style></head><body>"
"<h1>P4-Jarvis v0.5 多模态 AI 控制台</h1>"
"<div class=\"sub\">ESP32-P4 双核 + 多模态 AI 大脑 + OV5647 视觉 + ES8311 语音 + Wi-Fi 6 与 RJ45 有线网口</div>"
"<div class=\"card\" style=\"margin-bottom:14px;border-color:#7c4dff\"><h2 style=\"color:#b58eff\">AI 多模态大脑工作台（视觉识图 + 语音对话）</h2>"
"<div class=\"kv\"><span class=\"k\">AI 状态 / 模型</span><span class=\"v\" id=\"ainote\">--</span></div>"
"<div class=\"kv\"><span class=\"k\">最近提问 / 语音转写</span><span class=\"v\" id=\"aiprompt\">--</span></div>"
"<div class=\"ai-box\" id=\"aireply\">正在读取 AI 状态...</div>"
"<div class=\"row\" style=\"margin-bottom:8px\">"
"<input type=\"text\" id=\"aibox\" maxlength=\"220\" placeholder=\"输入中文/英文问题，或点右侧语音输入 / 拍照问 AI...\">"
"<button class=\"b1\" style=\"white-space:nowrap;padding:10px 14px\" onclick=\"webMic()\" title=\"浏览器麦克风语音输入\">语音输入</button>"
"</div>"
"<div class=\"btns\" style=\"grid-template-columns:repeat(4,1fr);margin-bottom:6px\">"
"<button class=\"b3\" onclick=\"askAI(true)\">拍照问 AI（识图）</button>"
"<button class=\"b2\" onclick=\"askAI(false)\">纯文字提问</button>"
"<button class=\"b1\" id=\"aivbtn\" onclick=\"boardVoice(true)\">板载麦语音+拍照</button>"
"<button class=\"b0\" id=\"aihfbtn\" onclick=\"toggleHF()\">声控唤醒: 关</button>"
"</div>"
"<label class=\"chk\"><input type=\"checkbox\" id=\"webSpeak\"> 浏览器自动朗读 AI 回复</label>"
"<details id=\"aidet\"><summary>AI 模型与 API Key 设置（一键预设 / 保存到板子 NVS Flash）</summary>"
"<div class=\"presets\">"
"<button class=\"b1\" onclick=\"preset('pc_gw')\">电脑AI中转网关 (高速+记忆+免费语音)</button>"
"<button class=\"b1\" onclick=\"preset('qianwen')\">千问全模态直连 (qwen3-omni-flash)</button>"
"<button class=\"b0\" onclick=\"preset('qianwen_fast')\">千问秒回识图 (qwen3.5-flash)</button>"
"<button class=\"b2\" onclick=\"preset('silicon')\">硅基流动（识图+免费语音+TTS）</button>"
"<button class=\"b3\" onclick=\"preset('ollama')\">本地电脑 Ollama（免 Key）</button>"
"</div>"
"<input type=\"text\" id=\"ai_url\" placeholder=\"对话接口地址 Chat Completions URL（https://.../chat/completions）\">"
"<input type=\"text\" id=\"ai_model\" placeholder=\"模型名称（如 glm-4v-flash / Qwen/Qwen2.5-VL-72B-Instruct）\">"
"<input type=\"password\" id=\"ai_key\" placeholder=\"API Key（留空表示保留已存密钥；本地 Ollama 可留空）\">"
"<input type=\"text\" id=\"stt_url\" placeholder=\"【可选】语音识别 STT 地址（如 https://api.siliconflow.cn/v1/audio/transcriptions）\">"
"<input type=\"text\" id=\"stt_model\" placeholder=\"【可选】语音识别模型（如 FunAudioLLM/SenseVoiceSmall）\">"
"<input type=\"text\" id=\"tts_url\" placeholder=\"【可选】语音合成 TTS 地址，播到 8 欧喇叭（如 /v1/audio/speech）\">"
"<div class=\"row\" style=\"margin-bottom:8px\">"
"<input type=\"text\" id=\"tts_model\" placeholder=\"TTS 模型（CosyVoice2-0.5B）\">"
"<input type=\"text\" id=\"tts_voice\" placeholder=\"TTS 音色（alex / alloy）\">"
"</div>"
"<label class=\"chk\"><input type=\"checkbox\" id=\"ai_nat\"> 原生全模态语音模型（Qwen3.5-Omni / GPT-4o-Audio）</label>"
"<label class=\"chk\"><input type=\"checkbox\" id=\"ai_tts\" checked> 回复自动播报到板载 8 欧喇叭（支持 Omni 原生语音或 TTS）</label>"
"<div class=\"row\" style=\"margin-top:6px\">"
"<button class=\"primary\" style=\"flex:1\" onclick=\"saveAICfg()\">保存 AI 配置到板子 Flash</button>"
"<button class=\"b0\" onclick=\"testAI()\">测试 AI 连接</button>"
"</div></details></div>"
"<div class=\"grid\">"
"<div class=\"card\"><h2>系统状态与时钟</h2>"
"<div class=\"kv\"><span class=\"k\">北京时间</span><span class=\"v\" id=\"tm\">--</span></div>"
"<div class=\"kv\"><span class=\"k\">已运行时长</span><span class=\"v\" id=\"up\">--</span></div>"
"<div class=\"kv\"><span class=\"k\">可用 PSRAM</span><span class=\"v\" id=\"psram\">--</span></div>"
"<div class=\"kv\"><span class=\"k\">可用内部 RAM</span><span class=\"v\" id=\"iram\">--</span></div>"
"</div>"
"<div class=\"card\"><h2>双链路网络状态</h2>"
"<div class=\"kv\"><span class=\"k\">Wi-Fi 6（C6）</span><span class=\"v\" id=\"wstat\">--</span></div>"
"<div class=\"kv\"><span class=\"k\">Wi-Fi IP / 名称</span><span class=\"v\" id=\"wip\">--</span></div>"
"<div class=\"kv\"><span class=\"k\">有线网口（RJ45）</span><span class=\"v\" id=\"estat\">--</span></div>"
"<div class=\"kv\"><span class=\"k\">有线网口 IP</span><span class=\"v\" id=\"eip\">--</span></div>"
"</div></div>"
"<div class=\"card\" style=\"margin-bottom:14px\"><h2>视觉拍照工作台（OV5647 摄像头 + 硬件 JPEG）</h2>"
"<div class=\"kv\"><span class=\"k\">摄像头状态</span><span class=\"v\" id=\"cnote\">--</span></div>"
"<div class=\"kv\"><span class=\"k\">硬件 JPEG 统计</span><span class=\"v\" id=\"cstat\">--</span></div>"
"<div style=\"margin:10px 0;text-align:center\">"
"<img id=\"cimg\" src=\"/api/snapshot.jpg\" alt=\"摄像头拍照预览\" style=\"width:100%;max-width:640px;border-radius:10px;border:1px solid #2b477a;background:#060b16;min-height:180px\">"
"</div>"
"<div class=\"btns\" style=\"grid-template-columns:repeat(3,1fr);margin-bottom:0\">"
"<button class=\"b3\" onclick=\"snapLive()\">实时拍一张</button>"
"<button class=\"b0\" onclick=\"refreshSnap()\">查看最新照片</button>"
"<button class=\"b1\" onclick=\"dlSnap()\">下载 JPG 原图</button>"
"<button id=\"cawb\" onclick=\"camToggle('awb')\">自动白平衡</button>"
"<button id=\"cccm\" onclick=\"camToggle('ccm')\">鲜艳色彩</button>"
"<button id=\"cflip\" onclick=\"camToggle('flip')\">画面翻转 180°</button>"
"</div></div>"
"<div class=\"card\" style=\"margin-bottom:14px\"><h2>音频工作台（ES8311 麦克风与 8 欧 2W 喇叭）</h2>"
"<div class=\"kv\"><span class=\"k\">音频状态</span><span class=\"v\" id=\"anote\">--</span></div>"
"<div class=\"kv\"><span class=\"k\">麦克风电平 / 录音</span><span class=\"v\" id=\"amic\">--</span></div>"
"<div class=\"btns\" style=\"grid-template-columns:repeat(3,1fr);margin-top:10px\">"
"<button class=\"b0\" onclick=\"audAct('chime')\">科幻提示音</button>"
"<button class=\"b2\" onclick=\"audAct('melody')\">8 音阶测试</button>"
"<button class=\"b3\" id=\"aecho\" onclick=\"audAct('echo')\">0.35s 回声</button>"
"<button style=\"border-color:#ff5252;color:#ff8a80\" id=\"arec\" onclick=\"audAct('rec')\">开始录音</button>"
"<button class=\"b1\" onclick=\"audAct('play')\">回放录音</button>"
"<button onclick=\"audAct('stop')\">全部停止</button>"
"</div>"
"<div class=\"kv\"><span class=\"k\">硬件喇叭音量</span><span class=\"v\" id=\"vval\">72%</span></div>"
"<input type=\"range\" id=\"vol\" min=\"0\" max=\"100\" value=\"72\" oninput=\"setVol(this.value)\">"
"<div class=\"btns\" style=\"grid-template-columns:repeat(3,1fr);margin-top:8px;margin-bottom:0\">"
"<button id=\"g24\" onclick=\"setGain(24)\">24 dB 近距</button>"
"<button id=\"g30\" onclick=\"setGain(30)\">30 dB 桌面</button>"
"<button id=\"g36\" onclick=\"setGain(36)\">36 dB 远距</button>"
"</div></div>"
"<div class=\"card\" style=\"margin-bottom:14px\"><h2>远程大屏与表情控制</h2>"
"<div class=\"btns\">"
"<button class=\"b0\" id=\"m0\" onclick=\"setMode(0)\">待机</button>"
"<button class=\"b1\" id=\"m1\" onclick=\"setMode(1)\">聆听</button>"
"<button class=\"b2\" id=\"m2\" onclick=\"setMode(2)\">AI 思考</button>"
"<button class=\"b3\" id=\"m3\" onclick=\"setMode(3)\">视觉</button>"
"</div>"
"<div class=\"kv\"><span class=\"k\">10.1 寸屏幕背光亮度</span><span class=\"v\" id=\"bval\">60%</span></div>"
"<input type=\"range\" id=\"br\" min=\"15\" max=\"100\" value=\"60\" oninput=\"setBr(this.value)\">"
"<div style=\"margin-top:12px\" class=\"row\">"
"<input type=\"text\" id=\"msg\" maxlength=\"60\" placeholder=\"输入中英文消息，一键推送到 10.1 寸大屏显示...\">"
"<button class=\"primary\" onclick=\"sendMsg()\">推送到大屏</button>"
"</div></div>"
"<div class=\"card\"><h2>远程 Wi-Fi 6 配网（自动保存到板子 NVS）</h2>"
"<input type=\"text\" id=\"ssid\" placeholder=\"2.4GHz Wi-Fi 名称（SSID）\">"
"<input type=\"password\" id=\"pass\" placeholder=\"Wi-Fi 密码（开放网络可留空）\">"
"<button class=\"primary\" style=\"width:100%\" onclick=\"saveWifi()\">连接并保存 Wi-Fi</button>"
"</div><div id=\"toast\"></div><script>"
"function toast(t){const e=document.getElementById('toast');e.textContent=t;e.style.display='block';setTimeout(()=>e.style.display='none',2200);}"
"async function poll(){try{const r=await fetch('/api/status');const d=await r.json();"
"document.getElementById('tm').textContent=d.time;"
"document.getElementById('up').textContent=d.uptime;"
"document.getElementById('psram').textContent=d.psram_mb.toFixed(1)+' MB';"
"document.getElementById('iram').textContent=d.iram_kb+' KB';"
"document.getElementById('wstat').textContent=d.wifi_note;"
"document.getElementById('wip').textContent=(d.wifi_ip||'--')+(d.wifi_ssid?' ('+d.wifi_ssid+')':'');"
"document.getElementById('estat').textContent=d.eth_note;"
"document.getElementById('eip').textContent=d.eth_ip||'--';"
"document.getElementById('bval').textContent=d.brightness+'%';"
"if(document.activeElement.id!=='br')document.getElementById('br').value=d.brightness;"
"for(let i=0;i<4;i++)document.getElementById('m'+i).classList.toggle('act',i===d.mode);"
"document.getElementById('anote').textContent=d.audio_note||'--';"
"document.getElementById('amic').textContent=d.mic_level+'%'+(d.voice_active?' [检测到人声]':'')+'  |  录音: '+d.rec_sec.toFixed(1)+'秒';"
"document.getElementById('vval').textContent=d.volume+'%';"
"if(document.activeElement.id!=='vol')document.getElementById('vol').value=d.volume;"
"document.getElementById('arec').classList.toggle('act',d.audio_mode===1);"
"document.getElementById('arec').textContent=d.audio_mode===1?'停止录音':'开始录音';"
"document.getElementById('aecho').classList.toggle('act',d.audio_mode===4);"
"for(const g of [24,30,36])document.getElementById('g'+g).classList.toggle('act',d.mic_gain===g);"
"document.getElementById('cnote').textContent=d.cam_note||'--';"
"document.getElementById('cstat').textContent='已拍 '+d.cam_photos+' 张 | '+d.cam_kb.toFixed(1)+' KB（'+d.cam_enc_ms+'ms）| '+d.cam_fps.toFixed(1)+' fps';"
"window._cam=d;"
"document.getElementById('cawb').classList.toggle('act',!!d.cam_awb);"
"document.getElementById('cccm').classList.toggle('act',!!d.cam_ccm);"
"document.getElementById('cflip').classList.toggle('act',!!d.cam_flip);"
"document.getElementById('ainote').textContent=(d.ai_note||'--')+(d.ai_ms?'（耗时 '+(d.ai_ms/1000).toFixed(1)+'s）':'');"
"document.getElementById('aiprompt').textContent=d.ai_prompt||'--';"
"document.getElementById('aireply').textContent=d.ai_reply||'--';"
"document.getElementById('aivbtn').classList.toggle('act',!!d.ai_vrec);"
"document.getElementById('aivbtn').textContent=d.ai_vrec?'停止录音并发送':'板载麦语音+拍照';"
"window._ai_hf=!!d.ai_hf;"
"document.getElementById('aihfbtn').classList.toggle('act',window._ai_hf);"
"document.getElementById('aihfbtn').textContent=window._ai_hf?'声控唤醒: 开':'声控唤醒: 关';"
"if(window._lastSeq!==undefined && !d.ai_busy && d.ai_seq!==window._lastSeq){"
"if(d.cam_photos!==window._lastPhoto){refreshSnap();}"
"if(document.getElementById('webSpeak').checked && d.ai_reply && !d.ai_reply.startsWith('[错误]') && !d.ai_reply.startsWith('[Error]') && window.speechSynthesis){"
"speechSynthesis.cancel();const u=new SpeechSynthesisUtterance(d.ai_reply);u.lang=/[\\u4e00-\\u9fa5]/.test(d.ai_reply)?'zh-CN':'en-US';speechSynthesis.speak(u);}}"
"if(!d.ai_busy){window._lastSeq=d.ai_seq;window._lastPhoto=d.cam_photos;}"
"}catch(e){}}"
"async function loadAICfg(){try{const r=await fetch('/api/ai/config');const c=await r.json();"
"document.getElementById('ai_url').value=c.chat_url||'';"
"document.getElementById('ai_model').value=c.model||'';"
"document.getElementById('ai_key').placeholder=c.has_key?'已保存 API Key（留空保持不变，或输入新密钥覆盖）':'请在此粘贴 API Key...';"
"document.getElementById('stt_url').value=c.stt_url||'';"
"document.getElementById('stt_model').value=c.stt_model||'';"
"document.getElementById('tts_url').value=c.tts_url||'';"
"document.getElementById('tts_model').value=c.tts_model||'';"
"document.getElementById('tts_voice').value=c.tts_voice||'';"
"document.getElementById('ai_nat').checked=!!c.native_audio;"
"document.getElementById('ai_tts').checked=!!c.auto_speak;"
"if(!c.configured)document.getElementById('aidet').open=true;"
"}catch(e){}}"
"function preset(p){"
"if(p==='pc_gw'){ai_url.value='http://172.20.10.5:8765/v1/chat/completions';ai_model.value='qwen3-omni-flash';stt_url.value='http://172.20.10.5:8765/v1/audio/transcriptions';stt_model.value='pc-gateway-stt';tts_url.value='http://172.20.10.5:8765/v1/audio/speech';tts_model.value='win-zh-tts';tts_voice.value='Huihui';ai_nat.checked=false;ai_tts.checked=true;toast('已填入预设：电脑 AI 中转网关（按需修改电脑 IP，支持多轮记忆+免费喇叭播报）');}"
"if(p==='qianwen'){ai_url.value='https://cn-beijing.maas.qianwenaiapi.com/compatible-mode/v1/chat/completions';ai_model.value='qwen3-omni-flash';stt_url.value='';tts_url.value='';tts_voice.value='Ethan';ai_nat.checked=true;ai_tts.checked=true;toast('已填入预设：千问 qwen3-omni-flash（识图+语音+喇叭播报）');}"
"if(p==='qianwen_fast'){ai_url.value='https://cn-beijing.maas.qianwenaiapi.com/compatible-mode/v1/chat/completions';ai_model.value='qwen3.5-flash';stt_url.value='';tts_url.value='';ai_nat.checked=false;ai_tts.checked=false;toast('已填入预设：千问 qwen3.5-flash（纯文字/识图极速秒回）');}"
"if(p==='zhipu'){ai_url.value='https://open.bigmodel.cn/api/paas/v4/chat/completions';ai_model.value='glm-4v-flash';stt_url.value='';tts_url.value='';ai_nat.checked=false;toast('已填入预设：智谱免费 GLM-4V-Flash');}"
"if(p==='silicon'){ai_url.value='https://api.siliconflow.cn/v1/chat/completions';ai_model.value='Qwen/Qwen2.5-VL-72B-Instruct';stt_url.value='https://api.siliconflow.cn/v1/audio/transcriptions';stt_model.value='FunAudioLLM/SenseVoiceSmall';tts_url.value='https://api.siliconflow.cn/v1/audio/speech';tts_model.value='FunAudioLLM/CosyVoice2-0.5B';tts_voice.value='FunAudioLLM/CosyVoice2-0.5B:alex';ai_nat.checked=false;toast('已填入预设：硅基流动全功能（识图+语音+TTS）');}"
"if(p==='qwen'){ai_url.value='https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions';ai_model.value='qwen-vl-max';stt_url.value='';tts_url.value='';ai_nat.checked=false;toast('已填入预设：阿里云百炼 Qwen-VL-Max');}"
"if(p==='ollama'){ai_url.value='http://172.20.10.1:11434/v1/chat/completions';ai_model.value='qwen2.5vl';ai_key.value='';stt_url.value='';tts_url.value='';ai_nat.checked=false;toast('已填入预设：本地 Ollama（请按需修改电脑 IP）');}"
"}"
"async function saveAICfg(){const body={chat_url:ai_url.value.trim(),model:ai_model.value.trim(),api_key:ai_key.value.trim()||'__KEEP__',stt_url:stt_url.value.trim(),stt_model:stt_model.value.trim(),tts_url:tts_url.value.trim(),tts_model:tts_model.value.trim(),tts_voice:tts_voice.value.trim(),native_audio:ai_nat.checked,auto_speak:ai_tts.checked};"
"await fetch('/api/ai/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});ai_key.value='';loadAICfg();poll();toast('AI 配置已保存到板子 Flash！');}"
"async function askAI(vis){const p=document.getElementById('aibox').value.trim();await fetch('/api/ai/ask',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({prompt:p,vision:vis})});toast(vis?'正在拍照并发送给 AI...':'正在发送问题给 AI...');setTimeout(poll,350);}"
"async function boardVoice(vis){await fetch('/api/ai/voice?vision='+(vis?1:0),{method:'POST'});setTimeout(poll,150);}"
"async function toggleHF(){const en=window._ai_hf?0:1;await fetch('/api/ai/handsfree?enable='+en,{method:'POST'});toast(en?'已开启免按键声控唤醒（直接喊小P）':'已关闭声控唤醒');setTimeout(poll,150);}"
"async function testAI(){await fetch('/api/ai/test',{method:'POST'});toast('正在测试 AI 接口连接...');setTimeout(poll,400);}"
"function webMic(){const SR=window.SpeechRecognition||window.webkitSpeechRecognition;if(!SR){toast('当前浏览器不支持语音输入（需 Chrome/Edge 或 HTTPS）');return;}"
"const rec=new SR();rec.lang='zh-CN';rec.onresult=e=>{document.getElementById('aibox').value=e.results[0][0].transcript;toast('已识别语音：'+document.getElementById('aibox').value);};rec.start();toast('正在聆听浏览器麦克风...');}"
"loadAICfg();"
"function snapLive(){toast('正在硬件拍照 800x640 JPEG...');document.getElementById('cimg').src='/api/live.jpg?sfx=1&t='+Date.now();setTimeout(poll,600);}"
"function refreshSnap(){document.getElementById('cimg').src='/api/snapshot.jpg?t='+Date.now();}"
"function dlSnap(){const a=document.createElement('a');a.href='/api/snapshot.jpg?t='+Date.now();a.download='p4_jarvis_'+Date.now()+'.jpg';a.click();}"
"async function camToggle(k){const cur=window._cam?window._cam['cam_'+k]:false;await fetch('/api/camera?'+k+'='+(cur?0:1),{method:'POST'});setTimeout(poll,150);const m={awb:'自动白平衡',ccm:'鲜艳色彩',flip:'画面翻转'};toast('已切换'+(m[k]||k));}"
"async function audAct(a){await fetch('/api/audio?action='+a,{method:'POST'});setTimeout(poll,120);const m={chime:'科幻提示音',melody:'8音阶测试',echo:'回声模式',rec:'录音状态',play:'回放录音',stop:'已停止音频'};toast(m[a]||a);}"
"let vt=null;function setVol(v){document.getElementById('vval').textContent=v+'%';clearTimeout(vt);vt=setTimeout(()=>fetch('/api/audio?vol='+v,{method:'POST'}),80);}"
"async function setGain(g){await fetch('/api/audio?gain='+g,{method:'POST'});setTimeout(poll,120);toast('麦克风增益已设为 '+g+' dB');}"
"async function setMode(m){await fetch('/api/control?mode='+m,{method:'POST'});poll();toast('已切换表情模式');}"
"let bt=null;function setBr(v){document.getElementById('bval').textContent=v+'%';clearTimeout(bt);bt=setTimeout(()=>fetch('/api/control?brightness='+v,{method:'POST'}),80);}"
"async function sendMsg(){const m=document.getElementById('msg').value.trim();if(!m)return;await fetch('/api/control?msg='+encodeURIComponent(m),{method:'POST'});toast('已推送到 10.1 寸大屏！');}"
"async function saveWifi(){const s=document.getElementById('ssid').value.trim(),p=document.getElementById('pass').value;if(!s){toast('请输入 Wi-Fi 名称');return;}"
"await fetch('/api/wifi?ssid='+encodeURIComponent(s)+'&pass='+encodeURIComponent(p),{method:'POST'});toast('正在连接 Wi-Fi：'+s);}"
"poll();setInterval(poll,2000);"
"</script></body></html>";

static esp_err_t index_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, INDEX_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t read_req_body(httpd_req_t *req, char *buf, size_t max_len)
{
    int total = req->content_len;
    if (total <= 0 || (size_t)total >= max_len) {
        return ESP_ERR_INVALID_SIZE;
    }
    int received = 0;
    while (received < total) {
        int r = httpd_req_recv(req, buf + received, total - received);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            return ESP_FAIL;
        }
        received += r;
    }
    buf[received] = '\0';
    return ESP_OK;
}

static esp_err_t profiler_get_handler(httpd_req_t *req)
{
    sys_profiler_snapshot_t p;
    sys_profiler_get_snapshot(&p);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "uptime_sec", (double)p.uptime_sec);
    cJSON_AddNumberToObject(root, "core0_cpu_pct", p.core0_cpu_pct);
    cJSON_AddNumberToObject(root, "core1_cpu_pct", p.core1_cpu_pct);
    cJSON_AddNumberToObject(root, "task_count", p.task_count);
    cJSON_AddNumberToObject(root, "iram_free_kb", (double)p.iram_free_kb);
    cJSON_AddNumberToObject(root, "iram_largest_kb", (double)p.iram_largest_kb);
    cJSON_AddNumberToObject(root, "iram_min_kb", (double)p.iram_min_kb);
    cJSON_AddNumberToObject(root, "iram_frag_pct", p.iram_frag_pct);
    cJSON_AddNumberToObject(root, "psram_free_kb", (double)p.psram_free_kb);
    cJSON_AddNumberToObject(root, "psram_largest_kb", (double)p.psram_largest_kb);
    cJSON_AddNumberToObject(root, "psram_total_kb", (double)p.psram_total_kb);
    cJSON_AddNumberToObject(root, "e2e_samples", (double)p.e2e_samples);
    cJSON_AddNumberToObject(root, "avg_ttfa_ms", (double)p.avg_ttfa_ms);
    cJSON_AddNumberToObject(root, "avg_stt_ms", (double)p.avg_stt_ms);
    cJSON_AddNumberToObject(root, "streaming_turns", (double)p.streaming_turns);

    cJSON *e2e = cJSON_AddObjectToObject(root, "last_e2e");
    cJSON_AddNumberToObject(e2e, "seq", (double)p.last_e2e.seq);
    cJSON_AddNumberToObject(e2e, "stt_ms", (double)p.last_e2e.stt_ms);
    cJSON_AddNumberToObject(e2e, "ttft_ms", (double)p.last_e2e.ttft_ms);
    cJSON_AddNumberToObject(e2e, "llm_ms", (double)p.last_e2e.llm_ms);
    cJSON_AddNumberToObject(e2e, "tts_first_ms", (double)p.last_e2e.tts_first_ms);
    cJSON_AddNumberToObject(e2e, "ttfa_ms", (double)p.last_e2e.ttfa_ms);
    cJSON_AddNumberToObject(e2e, "total_ms", (double)p.last_e2e.total_ms);
    cJSON_AddBoolToObject(e2e, "streaming", p.last_e2e.streaming);
    cJSON_AddBoolToObject(e2e, "barge_in", p.last_e2e.barge_in);
    cJSON_AddStringToObject(e2e, "model", p.last_e2e.model);

    cJSON *bb = cJSON_AddObjectToObject(root, "blackbox");
    cJSON_AddNumberToObject(bb, "boot_count", (double)p.blackbox.boot_count);
    cJSON_AddNumberToObject(bb, "panic_count", (double)p.blackbox.panic_count);
    cJSON_AddNumberToObject(bb, "wdt_count", (double)p.blackbox.wdt_count);
    cJSON_AddNumberToObject(bb, "brownout_count", (double)p.blackbox.brownout_count);
    cJSON_AddNumberToObject(bb, "prev_uptime_sec", (double)p.blackbox.prev_uptime_sec);
    cJSON_AddStringToObject(bb, "reset_reason", p.blackbox.reset_reason_zh);

    cJSON *tasks = cJSON_AddArrayToObject(root, "tasks");
    for (int i = 0; i < (int)p.top_task_count; i++) {
        cJSON *t = cJSON_CreateObject();
        cJSON_AddStringToObject(t, "name", p.top_tasks[i].name);
        cJSON_AddNumberToObject(t, "core", p.top_tasks[i].core_id);
        cJSON_AddNumberToObject(t, "prio", p.top_tasks[i].priority);
        cJSON_AddNumberToObject(t, "cpu_pct", p.top_tasks[i].cpu_pct);
        cJSON_AddNumberToObject(t, "stack_hwm_bytes", (double)p.top_tasks[i].stack_hwm_bytes);
        cJSON_AddItemToArray(tasks, t);
    }

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!out) return httpd_resp_send_500(req);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    esp_err_t res = httpd_resp_send(req, out, HTTPD_RESP_USE_STRLEN);
    free(out);
    return res;
}

static esp_err_t status_get_handler(httpd_req_t *req)
{
    net_status_t st;
    net_manager_get_status(&st);

    audio_status_t ast;
    audio_engine_get_status(&ast);

    camera_status_t cst;
    camera_engine_get_status(&cst);

    ai_status_t aist;
    ai_brain_get_status(&aist);

    uint32_t sec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    char up_str[24];
    snprintf(up_str, sizeof(up_str), "%02lu:%02lu:%02lu",
             (unsigned long)(sec / 3600),
             (unsigned long)((sec % 3600) / 60),
             (unsigned long)(sec % 60));

    char time_str[40] = "正在同步北京时间...";
    if (st.time_synced) {
        time_t now = 0;
        struct tm ti = {0};
        time(&now);
        localtime_r(&now, &ti);
        strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &ti);
    }

    float psram_mb = (float)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / (1024.0f * 1024.0f);
    unsigned iram_kb = (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
    int mode = s_cbs.get_mode ? s_cbs.get_mode() : 0;
    int bright = s_cbs.get_brightness ? s_cbs.get_brightness() : 60;

    cJSON *root = cJSON_CreateObject();
    if (!root) return httpd_resp_send_500(req);

    cJSON_AddStringToObject(root, "time", time_str);
    cJSON_AddStringToObject(root, "uptime", up_str);
    cJSON_AddNumberToObject(root, "player_seq", ast.player_seq);
    cJSON *actions = cJSON_AddArrayToObject(root, "player_actions");
    for (unsigned i = 0; i < PLAYER_HISTORY; i++)
        cJSON_AddItemToArray(actions, cJSON_CreateNumber(ast.player_actions[i]));
    cJSON_AddNumberToObject(root, "psram_mb", (double)psram_mb);
    cJSON_AddNumberToObject(root, "iram_kb", iram_kb);
    cJSON_AddNumberToObject(root, "chip_temp_c", (double)p4_sys_get_temp_c());
    cJSON_AddNumberToObject(root, "ui_fps", (double)p4_sys_get_ui_fps());
    cJSON_AddNumberToObject(root, "mode", mode);
    cJSON_AddNumberToObject(root, "brightness", bright);

    cJSON_AddStringToObject(root, "wifi_ssid", st.wifi_ssid);
    cJSON_AddStringToObject(root, "wifi_ip", st.wifi_ip);
    cJSON_AddNumberToObject(root, "wifi_rssi", (int)st.wifi_rssi);
    cJSON_AddStringToObject(root, "wifi_note", st.wifi_note);
    cJSON_AddStringToObject(root, "c6_fw_ver", st.c6_fw_ver);
    cJSON_AddBoolToObject(root, "c6_link_up", st.c6_link_up);
    cJSON_AddNumberToObject(root, "c6_recoveries", st.c6_recoveries);
    cJSON_AddStringToObject(root, "eth_ip", st.eth_ip);
    cJSON_AddStringToObject(root, "eth_note", st.eth_note);

    cJSON_AddBoolToObject(root, "audio_ready", ast.ready);
    cJSON_AddBoolToObject(root, "sr_ns", ast.sr_ns_ready);
    cJSON_AddBoolToObject(root, "sr_vad", ast.sr_vad_ready);
    cJSON_AddBoolToObject(root, "sr_agc", ast.sr_agc_ready);
    cJSON_AddBoolToObject(root, "sr_aec", ast.sr_aec_ready);

    offline_sr_status_t osr;
    offline_sr_get_status(&osr);
    cJSON_AddBoolToObject(root, "sr_models", osr.models_mounted);
    cJSON_AddBoolToObject(root, "sr_wn", osr.wn_ready);
    cJSON_AddBoolToObject(root, "sr_mn", osr.mn_ready);
    cJSON_AddStringToObject(root, "sr_wake_word", osr.active_wake_word);
    cJSON_AddStringToObject(root, "sr_wake_label", osr.wake_label);
    cJSON_AddNumberToObject(root, "sr_wake_count", (double)osr.wake_count);
    cJSON_AddNumberToObject(root, "sr_cmd_count", (double)osr.cmd_count);
    cJSON_AddStringToObject(root, "sr_last_cmd", osr.last_cmd_text);
    cJSON_AddStringToObject(root, "sr_note", osr.note);

    cJSON_AddBoolToObject(root, "dpp_active", st.dpp_active);
    cJSON_AddStringToObject(root, "dpp_uri", st.dpp_uri);
    cJSON_AddStringToObject(root, "dpp_note", st.dpp_note);
    cJSON_AddNumberToObject(root, "audio_mode", (int)ast.mode);
    cJSON_AddNumberToObject(root, "volume", ast.volume);
    cJSON_AddNumberToObject(root, "mic_gain", ast.mic_gain_db);
    cJSON_AddNumberToObject(root, "mic_level", (unsigned)ast.mic_level);
    cJSON_AddBoolToObject(root, "voice_active", ast.voice_active);
    cJSON_AddNumberToObject(root, "rec_sec", (double)ast.rec_ms / 1000.0);
    cJSON_AddStringToObject(root, "audio_note", ast.note);

    usb_hid_state_t usb_st;
    usb_hid_get_mouse_state(&usb_st);
    cJSON_AddNumberToObject(root, "usb_dev_count", usb_st.usb_dev_count);
    cJSON_AddBoolToObject(root, "usb_mouse_connected", usb_st.mouse_connected);
    cJSON_AddBoolToObject(root, "usb_keyboard_connected", usb_st.kbd_connected);

    usb_msc_status_t msc_st;
    usb_msc_storage_get_status(&msc_st);
    cJSON_AddBoolToObject(root, "usb_msc_connected", msc_st.connected);

    rf_lte_status_t lte_st;
    rf_radar_lte_get_status(&lte_st);
    cJSON_AddBoolToObject(root, "lte_connected", lte_st.usb_connected);
    cJSON_AddBoolToObject(root, "lte_wrong_port", lte_st.wrong_port_warn);
    cJSON_AddBoolToObject(root, "lte_scanning", lte_st.scanning);
    cJSON_AddNumberToObject(root, "lte_vid", lte_st.usb_vid);
    cJSON_AddNumberToObject(root, "lte_pid", lte_st.usb_pid);
    cJSON_AddNumberToObject(root, "lte_rx_bytes", (double)lte_st.rx_bytes);
    cJSON_AddNumberToObject(root, "lte_tx_bytes", (double)lte_st.tx_bytes);
    cJSON_AddNumberToObject(root, "lte_cells", lte_st.cell_count);
    cJSON_AddStringToObject(root, "lte_note", lte_st.status_note);
    cJSON_AddBoolToObject(root, "usb_msc_mounted", msc_st.mounted);
    cJSON_AddStringToObject(root, "usb_msc_vendor", msc_st.vendor);
    cJSON_AddStringToObject(root, "usb_msc_product", msc_st.product);
    cJSON_AddNumberToObject(root, "usb_msc_capacity_mb", (double)msc_st.capacity_mb);
    cJSON_AddNumberToObject(root, "usb_msc_free_mb", (double)msc_st.free_mb);
    cJSON_AddNumberToObject(root, "usb_msc_root_entries", msc_st.root_entries);
    cJSON_AddStringToObject(root, "usb_msc_fs_type", msc_st.fs_type);
    cJSON_AddStringToObject(root, "usb_msc_note", msc_st.note);

    sd_storage_status_t sd_st;
    sd_storage_get_status(&sd_st);
    cJSON_AddBoolToObject(root, "sd_mounted", sd_st.mounted);
    cJSON_AddStringToObject(root, "sd_card_name", sd_st.card_name);
    cJSON_AddNumberToObject(root, "sd_capacity_mb", (double)sd_st.capacity_mb);
    cJSON_AddNumberToObject(root, "sd_free_mb", (double)sd_st.free_mb);
    cJSON_AddNumberToObject(root, "sd_root_entries", sd_st.root_entries);
    cJSON_AddStringToObject(root, "sd_note", sd_st.note);

    cJSON_AddBoolToObject(root, "cam_ready", cst.ready);
    cJSON_AddBoolToObject(root, "cam_stream", cst.streaming);
    cJSON_AddNumberToObject(root, "cam_fps", (double)cst.fps_x10 / 10.0);
    cJSON_AddNumberToObject(root, "cam_photos", (double)cst.photo_count);
    cJSON_AddNumberToObject(root, "cam_kb", (double)cst.last_jpg_bytes / 1024.0);
    cJSON_AddNumberToObject(root, "cam_enc_ms", (double)cst.last_enc_ms);
    cJSON_AddBoolToObject(root, "cam_awb", cst.awb_enabled);
    cJSON_AddBoolToObject(root, "cam_ccm", cst.ccm_enabled);
    cJSON_AddBoolToObject(root, "cam_flip", cst.flip_180);
    cJSON_AddNumberToObject(root, "cam_exp", cst.exposure_level);
    cJSON_AddStringToObject(root, "cam_note", cst.note);

    face_who_status_t fst;
    face_who_get_status(&fst);
    cJSON_AddBoolToObject(root, "face_enabled", fst.enabled);
    cJSON_AddNumberToObject(root, "face_count", fst.face_count);
    cJSON_AddNumberToObject(root, "face_id", fst.last_recognized_id);
    cJSON_AddNumberToObject(root, "face_sim", (double)fst.last_similarity);
    cJSON_AddNumberToObject(root, "face_enrolled", fst.enrolled_count);
    cJSON_AddNumberToObject(root, "face_ms", (double)fst.infer_ms);
    cJSON_AddStringToObject(root, "face_note", fst.note);
    cJSON_AddNumberToObject(root, "mcp_tools", mcp_server_get_tool_count());

    cJSON_AddBoolToObject(root, "ai_cfg", aist.configured);
    cJSON_AddBoolToObject(root, "ai_busy", aist.busy);
    cJSON_AddBoolToObject(root, "ai_vrec", aist.voice_recording);
    cJSON_AddBoolToObject(root, "ai_hf", aist.handsfree_enabled);
    cJSON_AddNumberToObject(root, "ai_state", (int)aist.state);
    cJSON_AddNumberToObject(root, "ai_seq", (double)aist.reply_seq);
    cJSON_AddNumberToObject(root, "ai_ms", (double)aist.last_latency_ms);
    cJSON_AddStringToObject(root, "ai_note", aist.status_note);
    cJSON_AddStringToObject(root, "ai_prompt", aist.last_prompt);
    cJSON_AddStringToObject(root, "ai_reply", aist.last_reply);

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!out) return httpd_resp_send_500(req);

    httpd_resp_set_type(req, "application/json; charset=utf-8");
    esp_err_t res = httpd_resp_send(req, out, HTTPD_RESP_USE_STRLEN);
    free(out);
    return res;
}

static esp_err_t control_post_handler(httpd_req_t *req)
{
    char query[512] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char val[384] = {0};
        if (httpd_query_key_value(query, "mode", val, sizeof(val)) == ESP_OK) {
            int m = atoi(val);
            if (m >= 0 && m <= 3 && s_cbs.on_set_mode) {
                s_cbs.on_set_mode(m);
            }
        }
        if (httpd_query_key_value(query, "brightness", val, sizeof(val)) == ESP_OK) {
            int b = atoi(val);
            if (b < 15) b = 15;
            if (b > 100) b = 100;
            if (s_cbs.on_set_brightness) {
                s_cbs.on_set_brightness(b);
            }
        }
        if (httpd_query_key_value(query, "msg", val, sizeof(val)) == ESP_OK) {
            char decoded[192] = {0};
            url_decode(decoded, sizeof(decoded), val);
            if (decoded[0] != '\0' && s_cbs.on_set_message) {
                s_cbs.on_set_message(decoded);
            }
        }
    }

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}


static esp_err_t audio_post_handler(httpd_req_t *req)
{
    char query[192] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char val[48] = {0};
        if (httpd_query_key_value(query, "vol", val, sizeof(val)) == ESP_OK) {
            audio_engine_set_volume(atoi(val));
        }
        if (httpd_query_key_value(query, "gain", val, sizeof(val)) == ESP_OK) {
            audio_engine_set_mic_gain(atoi(val));
        }
        if (httpd_query_key_value(query, "action", val, sizeof(val)) == ESP_OK) {
            if (strcmp(val, "chime") == 0)       audio_engine_play_chime();
            else if (strcmp(val, "melody") == 0) audio_engine_play_melody();
            else if (strcmp(val, "rec") == 0)    audio_engine_toggle_record();
            else if (strcmp(val, "play") == 0)   audio_engine_play_recording();
            else if (strcmp(val, "echo") == 0)   audio_engine_toggle_echo();
            else if (strcmp(val, "stop") == 0)   audio_engine_stop();
            else if (strcmp(val, "player_pc") == 0) audio_player_command(PLAYER_PC);
            else if (strcmp(val, "player_board") == 0) audio_player_command(PLAYER_BOARD);
            else if (strcmp(val, "player_random") == 0) audio_player_command(PLAYER_RANDOM);
            else if (strcmp(val, "player_prev") == 0) audio_player_command(PLAYER_PREV);
            else if (strcmp(val, "player_toggle") == 0) audio_player_command(PLAYER_TOGGLE);
            else if (strcmp(val, "player_next") == 0) audio_player_command(PLAYER_NEXT);
            else if (strcmp(val, "player_pause") == 0) audio_player_command(PLAYER_PAUSE);
            else if (strcmp(val, "player_resume") == 0) audio_player_command(PLAYER_RESUME);
            else if (strcmp(val, "player_stop") == 0) audio_player_command(PLAYER_STOP);
        }
    }

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}


static esp_err_t send_last_jpeg_response(httpd_req_t *req)
{
    uint8_t *jpg = NULL;
    size_t len = 0;
    esp_err_t err = camera_engine_copy_last_jpeg(&jpg, &len);
    if (err != ESP_OK || !jpg || len == 0) {
        httpd_resp_set_status(req, "404 Not Found");
        return httpd_resp_sendstr(req, "No JPEG snapshot yet");
    }

    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store, no-cache, must-revalidate");
    esp_err_t res = httpd_resp_send(req, (const char *)jpg, (ssize_t)len);
    free(jpg);
    return res;
}

static esp_err_t snapshot_get_handler(httpd_req_t *req)
{
    return send_last_jpeg_response(req);
}

static esp_err_t live_jpg_get_handler(httpd_req_t *req)
{
    bool sfx = false;
    char query[64] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char val[16] = {0};
        if (httpd_query_key_value(query, "sfx", val, sizeof(val)) == ESP_OK) {
            sfx = (atoi(val) != 0);
        }
    }
    camera_engine_capture_sync(sfx, 2500);
    return send_last_jpeg_response(req);
}

static esp_err_t camera_post_handler(httpd_req_t *req)
{
    char query[160] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char val[32] = {0};
        if (httpd_query_key_value(query, "action", val, sizeof(val)) == ESP_OK) {
            if (strcmp(val, "snap") == 0) camera_engine_request_capture(true);
        }
        if (httpd_query_key_value(query, "awb", val, sizeof(val)) == ESP_OK) {
            camera_engine_set_awb(atoi(val) != 0);
        }
        if (httpd_query_key_value(query, "ccm", val, sizeof(val)) == ESP_OK) {
            camera_engine_set_ccm(atoi(val) != 0);
        }
        if (httpd_query_key_value(query, "flip", val, sizeof(val)) == ESP_OK) {
            camera_engine_set_flip180(atoi(val) != 0);
        }
        if (httpd_query_key_value(query, "exp", val, sizeof(val)) == ESP_OK) {
            camera_engine_set_exposure(atoi(val));
        }
        if (httpd_query_key_value(query, "isp", val, sizeof(val)) == ESP_OK) {
            camera_engine_set_isp_preset(atoi(val));
        }
    }

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

/* Dedicated Port 81 Hardware MJPEG Live Video Stream (inspired by espressif/esp-video-components)
 * Runs on its own lightweight httpd instance so port 80 API/MCP/AI requests stay 100% non-blocking! */
static esp_err_t mjpeg_stream_get_handler(httpd_req_t *req)
{
    static const char *CTYPE = "multipart/x-mixed-replace;boundary=p4jarvisframe";
    static const char *PART_HDR = "\r\n--p4jarvisframe\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n";

    camera_status_t st0;
    camera_engine_get_status(&st0);
    if (!st0.ready) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_sendstr(req, "OV5647 camera not ready");
    }

    bool was_streaming = st0.streaming;
    if (!was_streaming) {
        camera_engine_set_streaming(true);
        vTaskDelay(pdMS_TO_TICKS(180));
    }

    httpd_resp_set_type(req, CTYPE);
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache, no-store, must-revalidate");

    esp_err_t res = ESP_OK;
    char hdr[96];
    ESP_LOGI(TAG, "MJPEG Live Video Stream client connected (port 81)");

    while (res == ESP_OK) {
        uint8_t *jpg = NULL;
        size_t len = 0;
        if (camera_engine_grab_stream_jpeg(&jpg, &len, 52) == ESP_OK && jpg && len > 0) {
            int hlen = snprintf(hdr, sizeof(hdr), PART_HDR, (unsigned)len);
            res = httpd_resp_send_chunk(req, hdr, hlen);
            if (res == ESP_OK) {
                res = httpd_resp_send_chunk(req, (const char *)jpg, (ssize_t)len);
            }
            free(jpg);
        }
        vTaskDelay(pdMS_TO_TICKS(55)); /* ~15-18 FPS silky LAN stream with low Wi-Fi jitter */
    }

    if (!was_streaming) {
        camera_engine_set_streaming(false);
    }
    ESP_LOGI(TAG, "MJPEG Live Video Stream client disconnected");
    return res;
}

static esp_err_t cam_stream_redirect_handler(httpd_req_t *req)
{
    char ip[24] = {0};
    if (!net_manager_get_active_ip(ip, sizeof(ip))) {
        strcpy(ip, "127.0.0.1");
    }
    char loc[64];
    snprintf(loc, sizeof(loc), "http://%s:81/stream", ip);
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", loc);
    return httpd_resp_send(req, NULL, 0);
}

/* Receive real-time Windows PC hardware telemetry (1-2Hz) for 10.1" AIDA64 Esports Dashboard */
static esp_err_t pc_telemetry_post_handler(httpd_req_t *req)
{
    int len = req->content_len;
    if (len <= 0 || len > 1024) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "{\"ok\":false}");
    }
    char buf[1025] = {0};
    int rd = 0;
    while (rd < len) {
        int r = httpd_req_recv(req, buf + rd, len - rd);
        if (r <= 0) break;
        rd += r;
    }
    buf[rd] = '\0';

    cJSON *j = cJSON_Parse(buf);
    if (j) {
        pc_telemetry_t t;
        memset(&t, 0, sizeof(t));
        cJSON *it = NULL;
        if ((it = cJSON_GetObjectItem(j, "cpu_pct")) && cJSON_IsNumber(it)) t.cpu_pct = it->valueint;
        if ((it = cJSON_GetObjectItem(j, "cpu_temp_c")) && cJSON_IsNumber(it)) t.cpu_temp_c = it->valueint;
        if ((it = cJSON_GetObjectItem(j, "gpu_pct")) && cJSON_IsNumber(it)) t.gpu_pct = it->valueint;
        if ((it = cJSON_GetObjectItem(j, "gpu_temp_c")) && cJSON_IsNumber(it)) t.gpu_temp_c = it->valueint;
        if ((it = cJSON_GetObjectItem(j, "gpu_vram_used_mb")) && cJSON_IsNumber(it)) t.gpu_vram_used_mb = it->valueint;
        if ((it = cJSON_GetObjectItem(j, "gpu_vram_total_mb")) && cJSON_IsNumber(it)) t.gpu_vram_total_mb = it->valueint;
        if ((it = cJSON_GetObjectItem(j, "ram_pct")) && cJSON_IsNumber(it)) t.ram_pct = it->valueint;
        if ((it = cJSON_GetObjectItem(j, "ram_used_gb")) && cJSON_IsNumber(it)) t.ram_used_gb = (float)it->valuedouble;
        if ((it = cJSON_GetObjectItem(j, "ram_total_gb")) && cJSON_IsNumber(it)) t.ram_total_gb = (float)it->valuedouble;
        if ((it = cJSON_GetObjectItem(j, "net_down_kbps")) && cJSON_IsNumber(it)) t.net_down_kbps = (float)it->valuedouble;
        if ((it = cJSON_GetObjectItem(j, "net_up_kbps")) && cJSON_IsNumber(it)) t.net_up_kbps = (float)it->valuedouble;
        if ((it = cJSON_GetObjectItem(j, "mem_count")) && cJSON_IsNumber(it)) t.mem_count = it->valueint;
        if ((it = cJSON_GetObjectItem(j, "watcher_count")) && cJSON_IsNumber(it)) t.watcher_count = it->valueint;
        if ((it = cJSON_GetObjectItem(j, "gpu_name")) && cJSON_IsString(it) && it->valuestring) {
            snprintf(t.gpu_name, sizeof(t.gpu_name), "%s", it->valuestring);
        }
        if ((it = cJSON_GetObjectItem(j, "active_app")) && cJSON_IsString(it) && it->valuestring) {
            snprintf(t.active_app, sizeof(t.active_app), "%s", it->valuestring);
        }
        proactive_os_update_pc_telemetry(&t);
        cJSON_Delete(j);
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

/* Receive Proactive Watchdog alert or Confirm-to-Send WeChat card from PC AI Gateway */
static esp_err_t proactive_notify_post_handler(httpd_req_t *req)
{
    int len = req->content_len;
    if (len <= 0 || len > 1024) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "{\"ok\":false}");
    }
    char buf[1025] = {0};
    int rd = 0;
    while (rd < len) {
        int r = httpd_req_recv(req, buf + rd, len - rd);
        if (r <= 0) break;
        rd += r;
    }
    buf[rd] = '\0';

    cJSON *j = cJSON_Parse(buf);
    if (j) {
        const char *title = "";
        const char *msg   = "";
        const char *cid   = "";
        const char *ts    = "info";
        cJSON *it = NULL;
        if ((it = cJSON_GetObjectItem(j, "title")) && cJSON_IsString(it)) title = it->valuestring;
        if ((it = cJSON_GetObjectItem(j, "message")) && cJSON_IsString(it)) msg = it->valuestring;
        if ((it = cJSON_GetObjectItem(j, "confirm_id")) && cJSON_IsString(it)) cid = it->valuestring;
        if ((it = cJSON_GetObjectItem(j, "type")) && cJSON_IsString(it)) ts = it->valuestring;
        proactive_alert_type_t tp = PROACTIVE_ALERT_INFO;
        if (strcmp(ts, "confirm") == 0 || (cid && cid[0])) tp = PROACTIVE_ALERT_CONFIRM;
        else if (strcmp(ts, "security") == 0) tp = PROACTIVE_ALERT_SECURITY;
        proactive_os_push_alert(tp, title, msg, cid);
        cJSON_Delete(j);
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}


static esp_err_t recording_wav_get_handler(httpd_req_t *req)
{
    uint8_t *wav = NULL;
    size_t len = 0;
    if (audio_engine_export_wav(&wav, &len, NULL) != ESP_OK || !wav) {
        httpd_resp_set_status(req, "404 Not Found");
        return httpd_resp_sendstr(req, "No voice recording yet");
    }
    httpd_resp_set_type(req, "audio/wav");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t res = httpd_resp_send(req, (const char *)wav, (ssize_t)len);
    free(wav);
    return res;
}

static esp_err_t ai_config_get_handler(httpd_req_t *req)
{
    ai_config_t cfg;
    ai_status_t st;
    ai_brain_get_config(&cfg);
    ai_brain_get_status(&st);

    cJSON *root = cJSON_CreateObject();
    if (!root) return httpd_resp_send_500(req);
    cJSON_AddStringToObject(root, "chat_url", cfg.chat_url);
    cJSON_AddStringToObject(root, "model", cfg.model);
    cJSON_AddBoolToObject(root, "has_key", cfg.api_key[0] != '\0');
    cJSON_AddBoolToObject(root, "configured", st.configured);
    cJSON_AddStringToObject(root, "stt_url", cfg.stt_url);
    cJSON_AddStringToObject(root, "stt_model", cfg.stt_model);
    cJSON_AddStringToObject(root, "tts_url", cfg.tts_url);
    cJSON_AddStringToObject(root, "tts_model", cfg.tts_model);
    cJSON_AddStringToObject(root, "tts_voice", cfg.tts_voice);
    cJSON_AddBoolToObject(root, "native_audio", cfg.native_audio_llm);
    cJSON_AddBoolToObject(root, "auto_speak", cfg.auto_speak_tts);

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!out) return httpd_resp_send_500(req);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    esp_err_t res = httpd_resp_send(req, out, HTTPD_RESP_USE_STRLEN);
    free(out);
    return res;
}

static void copy_json_str(cJSON *root, const char *key, char *dst, size_t dst_len)
{
    cJSON *it = cJSON_GetObjectItem(root, key);
    if (cJSON_IsString(it) && it->valuestring) {
        snprintf(dst, dst_len, "%s", it->valuestring);
    }
}

static esp_err_t ai_config_post_handler(httpd_req_t *req)
{
    char *body = (char *)heap_caps_malloc(2048, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body) return httpd_resp_send_500(req);

    if (read_req_body(req, body, 2048) != ESP_OK) {
        free(body);
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "{\"ok\":false}");
    }

    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "{\"ok\":false}");
    }

    ai_config_t cfg;
    ai_brain_get_config(&cfg);
    copy_json_str(root, "chat_url",  cfg.chat_url,  sizeof(cfg.chat_url));
    copy_json_str(root, "model",     cfg.model,     sizeof(cfg.model));
    copy_json_str(root, "api_key",   cfg.api_key,   sizeof(cfg.api_key));
    copy_json_str(root, "stt_url",   cfg.stt_url,   sizeof(cfg.stt_url));
    copy_json_str(root, "stt_model", cfg.stt_model, sizeof(cfg.stt_model));
    copy_json_str(root, "tts_url",   cfg.tts_url,   sizeof(cfg.tts_url));
    copy_json_str(root, "tts_model", cfg.tts_model, sizeof(cfg.tts_model));
    copy_json_str(root, "tts_voice", cfg.tts_voice, sizeof(cfg.tts_voice));

    cJSON *nat = cJSON_GetObjectItem(root, "native_audio");
    if (cJSON_IsBool(nat)) cfg.native_audio_llm = cJSON_IsTrue(nat);
    cJSON *tts = cJSON_GetObjectItem(root, "auto_speak");
    if (cJSON_IsBool(tts)) cfg.auto_speak_tts = cJSON_IsTrue(tts);
    cJSON_Delete(root);

    ai_brain_save_config(&cfg);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}


static esp_err_t ai_ask_post_handler(httpd_req_t *req)
{
    char body[512] = {0};
    if (read_req_body(req, body, sizeof(body)) != ESP_OK) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "{\"ok\":false}");
    }
    cJSON *root = cJSON_Parse(body);
    if (!root) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "{\"ok\":false}");
    }
    const char *prompt = "";
    cJSON *p = cJSON_GetObjectItem(root, "prompt");
    if (cJSON_IsString(p) && p->valuestring) prompt = p->valuestring;
    bool vision = true;
    cJSON *v = cJSON_GetObjectItem(root, "vision");
    if (cJSON_IsBool(v)) vision = cJSON_IsTrue(v);

    ai_brain_ask_text(prompt, vision);
    cJSON_Delete(root);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}


static esp_err_t ai_voice_post_handler(httpd_req_t *req)
{
    bool vis = true;
    char query[64] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char val[16] = {0};
        if (httpd_query_key_value(query, "vision", val, sizeof(val)) == ESP_OK) {
            vis = (atoi(val) != 0);
        }
    }
    ai_brain_toggle_voice_ask(vis);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}


static esp_err_t ai_test_post_handler(httpd_req_t *req)
{
    ai_brain_test_connection();
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}


static esp_err_t ai_handsfree_post_handler(httpd_req_t *req)
{
    bool en = !ai_brain_get_handsfree();
    char query[64] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char val[16] = {0};
        if (httpd_query_key_value(query, "enable", val, sizeof(val)) == ESP_OK) {
            en = (atoi(val) != 0);
        }
    }
    ai_brain_set_handsfree(en);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, en ? "{\"ok\":true,\"handsfree\":true}" : "{\"ok\":true,\"handsfree\":false}");
}

static esp_err_t ai_stage_post_handler(httpd_req_t *req)
{
    char body[256] = {0};
    int len = req->content_len;
    if (len > 0 && len < (int)sizeof(body)) {
        int r = httpd_req_recv(req, body, len);
        if (r > 0) {
            body[r] = '\0';
            cJSON *root = cJSON_Parse(body);
            if (root) {
                const char *stage = "";
                int st_hint = -1;
                cJSON *sj = cJSON_GetObjectItem(root, "stage");
                if (cJSON_IsString(sj) && sj->valuestring) stage = sj->valuestring;
                cJSON *hj = cJSON_GetObjectItem(root, "state");
                if (cJSON_IsNumber(hj)) st_hint = hj->valueint;
                ai_brain_set_live_stage(stage, st_hint);
                cJSON_Delete(root);
            }
        }
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

/* ==================== Xiaozhi JSON-RPC 2.0 MCP Server & ESP-WHO Face Vision API ==================== */

static esp_err_t mcp_rpc_post_handler(httpd_req_t *req)
{
    int len = req->content_len;
    if (len <= 0 || len > 8192) {
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32600,\"message\":\"Invalid length\"}}");
    }
    char *body = (char *)heap_caps_malloc((size_t)len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body) body = (char *)malloc((size_t)len + 1);
    if (!body) return httpd_resp_send_500(req);

    int received = 0;
    while (received < len) {
        int r = httpd_req_recv(req, body + received, len - received);
        if (r <= 0) {
            free(body);
            return ESP_FAIL;
        }
        received += r;
    }
    body[received] = '\0';

    char *resp = mcp_server_handle_json(body);
    free(body);
    if (!resp) return httpd_resp_send_500(req);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    esp_err_t err = httpd_resp_sendstr(req, resp);
    free(resp);
    return err;
}

static esp_err_t mcp_tools_get_handler(httpd_req_t *req)
{
    char *json = mcp_server_get_tools_json();
    if (!json) return httpd_resp_send_500(req);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    esp_err_t err = httpd_resp_sendstr(req, json);
    free(json);
    return err;
}

static esp_err_t vision_face_get_handler(httpd_req_t *req)
{
    face_who_status_t fst;
    face_who_get_status(&fst);

    cJSON *root = cJSON_CreateObject();
    if (!root) return httpd_resp_send_500(req);
    cJSON_AddBoolToObject(root, "initialized", fst.initialized);
    cJSON_AddBoolToObject(root, "enabled", fst.enabled);
    cJSON_AddBoolToObject(root, "recognize_enabled", fst.recognize_enabled);
    cJSON_AddBoolToObject(root, "enroll_pending", fst.enroll_pending);
    cJSON_AddNumberToObject(root, "face_count", fst.face_count);
    cJSON_AddNumberToObject(root, "enrolled_count", fst.enrolled_count);
    cJSON_AddNumberToObject(root, "recognized_id", fst.last_recognized_id);
    cJSON_AddNumberToObject(root, "similarity", (double)fst.last_similarity);
    cJSON_AddNumberToObject(root, "infer_ms", (double)fst.infer_ms);
    cJSON_AddStringToObject(root, "note", fst.note);

    cJSON *arr = cJSON_AddArrayToObject(root, "faces");
    for (int i = 0; i < fst.face_count && i < FACE_WHO_MAX_FACES; i++) {
        cJSON *f = cJSON_CreateObject();
        cJSON_AddNumberToObject(f, "x1", fst.faces[i].x1);
        cJSON_AddNumberToObject(f, "y1", fst.faces[i].y1);
        cJSON_AddNumberToObject(f, "x2", fst.faces[i].x2);
        cJSON_AddNumberToObject(f, "y2", fst.faces[i].y2);
        cJSON_AddNumberToObject(f, "score", (double)fst.faces[i].score);
        cJSON_AddNumberToObject(f, "id", fst.faces[i].recognized_id);
        cJSON_AddNumberToObject(f, "sim", (double)fst.faces[i].similarity);
        cJSON_AddItemToArray(arr, f);
    }

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!out) return httpd_resp_send_500(req);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    esp_err_t err = httpd_resp_sendstr(req, out);
    free(out);
    return err;
}

static esp_err_t vision_face_post_handler(httpd_req_t *req)
{
    char query[96] = {0};
    char act[24] = {0};
    char en_s[12] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        httpd_query_key_value(query, "action", act, sizeof(act));
        httpd_query_key_value(query, "enable", en_s, sizeof(en_s));
    }
    if (strcmp(act, "enroll") == 0) {
        camera_engine_set_streaming(true);
        face_who_request_enroll();
    } else if (strcmp(act, "delete_last") == 0) {
        face_who_delete_last();
    } else if (strcmp(act, "clear") == 0) {
        face_who_clear_all();
    } else {
        face_who_status_t cur;
        face_who_get_status(&cur);
        bool en = (en_s[0] != '\0') ? (atoi(en_s) != 0) : !cur.enabled;
        if (en) camera_engine_set_streaming(true);
        face_who_set_enabled(en, true);
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}


static esp_err_t audio_stream_post_handler(httpd_req_t *req)
{
    char query[64], action[8], sid[12];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "action", action, sizeof(action)) != ESP_OK ||
        httpd_query_key_value(query, "sid", sid, sizeof(sid)) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing stream parameters");
    }
    bool pcm = strcmp(action, "pcm") == 0;
    size_t bytes = req->content_len;
    if ((pcm && (bytes == 0 || bytes > 32768 || bytes % 4096 != 0)) || (!pcm && bytes != 0) ||
        (!pcm && strcmp(action, "start") && strcmp(action, "stop"))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid audio packet");
    }
    int16_t *data = pcm ? malloc(bytes) : NULL;
    if (pcm && !data) return httpd_resp_send_500(req);
    for (size_t offset = 0; offset < bytes;) {
        int got = httpd_req_recv(req, (char *)data + offset, bytes - offset);
        if (got <= 0) { free(data); return ESP_FAIL; }
        offset += got;
    }
    esp_err_t err = audio_stream_update(strtoul(sid, NULL, 16), action, data, bytes / 2);
    free(data);
    if (err != ESP_OK) httpd_resp_set_status(req, "409 Conflict");
    return httpd_resp_sendstr(req, err == ESP_OK ? "ok" : "Speaker unavailable or session expired");
}

static esp_err_t audio_play_wav_post_handler(httpd_req_t *req)
{
    int total = req->content_len;
    if (total < 64 || total > (960 * 1024)) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"err\":\"invalid wav size\"}");
    }
    uint8_t *buf = (uint8_t *)heap_caps_malloc((size_t)total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        return httpd_resp_send_500(req);
    }
    int got = 0;
    while (got < total) {
        int n = httpd_req_recv(req, (char *)(buf + got), total - got);
        if (n <= 0) {
            if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
            free(buf);
            return ESP_FAIL;
        }
        got += n;
    }
    esp_err_t err = audio_engine_play_tts_buffer(buf, (size_t)got, 16000);
    free(buf);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, err == ESP_OK ? "{\"ok\":true}" : "{\"ok\":false}");
}

static bool is_safe_storage_path(const char *p)
{
    if (!p || strstr(p, "..") != NULL) return false;
    return (strncmp(p, USB_MSC_MOUNT_POINT, strlen(USB_MSC_MOUNT_POINT)) == 0) ||
           (strncmp(p, SD_STORAGE_MOUNT_POINT, strlen(SD_STORAGE_MOUNT_POINT)) == 0);
}

static bool storage_path_is_mounted(const char *p)
{
    if (strncmp(p, SD_STORAGE_MOUNT_POINT, strlen(SD_STORAGE_MOUNT_POINT)) == 0) {
        sd_storage_status_t sst;
        sd_storage_get_status(&sst);
        return sst.mounted;
    }
    usb_msc_status_t mst;
    usb_msc_storage_get_status(&mst);
    return mst.mounted;
}

static esp_err_t usb_files_get_handler(httpd_req_t *req)
{
    char path[256] = SD_STORAGE_MOUNT_POINT;
    char query[320] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char raw_p[256] = {0};
        if (httpd_query_key_value(query, "path", raw_p, sizeof(raw_p)) == ESP_OK) {
            url_decode(path, sizeof(path), raw_p);
        }
    } else if (strncmp(req->uri, "/api/usb/", 9) == 0) {
        snprintf(path, sizeof(path), "%s", USB_MSC_MOUNT_POINT);
    }
    if (!is_safe_storage_path(path)) {
        snprintf(path, sizeof(path), "%s", SD_STORAGE_MOUNT_POINT);
    }
    if (!storage_path_is_mounted(path)) {
        httpd_resp_set_type(req, "application/json; charset=utf-8");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"err\":\"storage not mounted\"}");
    }

    DIR *d = opendir(path);
    if (!d) {
        httpd_resp_set_status(req, "404 Not Found");
        httpd_resp_set_type(req, "application/json; charset=utf-8");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"err\":\"cannot open dir\"}");
    }

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "path", path);
    cJSON *arr = cJSON_AddArrayToObject(root, "entries");

    struct dirent *de;
    int count = 0;
    while ((de = readdir(d)) != NULL && count < 120) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", path, de->d_name);
        struct stat st = {0};
        bool is_dir = (de->d_type == DT_DIR);
        uint64_t fsz = 0;
        if (stat(full, &st) == 0) {
            is_dir = S_ISDIR(st.st_mode);
            fsz = (uint64_t)st.st_size;
        }
        cJSON *it = cJSON_CreateObject();
        cJSON_AddStringToObject(it, "name", de->d_name);
        cJSON_AddBoolToObject(it, "is_dir", is_dir);
        cJSON_AddNumberToObject(it, "size", (double)fsz);
        cJSON_AddItemToArray(arr, it);
        count++;
    }
    closedir(d);

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    esp_err_t res = httpd_resp_sendstr(req, out ? out : "{\"ok\":false}");
    free(out);
    return res;
}

static esp_err_t usb_mkdir_post_handler(httpd_req_t *req)
{
    char path[256] = {0};
    char query[320] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char raw_p[256] = {0};
        if (httpd_query_key_value(query, "path", raw_p, sizeof(raw_p)) == ESP_OK) {
            url_decode(path, sizeof(path), raw_p);
        }
    }
    if (!is_safe_storage_path(path) ||
        strcmp(path, USB_MSC_MOUNT_POINT) == 0 || strcmp(path, SD_STORAGE_MOUNT_POINT) == 0) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"err\":\"invalid path\"}");
    }
    if (!storage_path_is_mounted(path)) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"err\":\"storage not mounted\"}");
    }
    int rc = mkdir(path, 0775);
    int saved_err = errno;
    bool ok = (rc == 0 || saved_err == EEXIST);
    if (!ok) {
        ESP_LOGE(TAG, "mkdir failed: %s (errno=%d)", path, saved_err);
    } else {
        if (strncmp(path, SD_STORAGE_MOUNT_POINT, strlen(SD_STORAGE_MOUNT_POINT)) == 0) sd_storage_refresh_stats();
        else usb_msc_storage_refresh_stats();
    }
    char mresp[96];
    snprintf(mresp, sizeof(mresp), ok ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"mkdir failed\",\"errno\":%d}", saved_err);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    return httpd_resp_sendstr(req, mresp);
}

static esp_err_t usb_upload_post_handler(httpd_req_t *req)
{
    char path[256] = {0};
    char query[320] = {0};
    bool append_mode = false;
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char raw_p[256] = {0};
        if (httpd_query_key_value(query, "path", raw_p, sizeof(raw_p)) == ESP_OK) {
            url_decode(path, sizeof(path), raw_p);
        }
        char app_v[8] = {0};
        if (httpd_query_key_value(query, "append", app_v, sizeof(app_v)) == ESP_OK && app_v[0] == '1') {
            append_mode = true;
        }
    }
    if (!is_safe_storage_path(path) ||
        strcmp(path, USB_MSC_MOUNT_POINT) == 0 || strcmp(path, SD_STORAGE_MOUNT_POINT) == 0) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"err\":\"invalid path\"}");
    }
    if (!storage_path_is_mounted(path)) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"err\":\"storage not mounted\"}");
    }

    FILE *fp = fopen(path, append_mode ? "ab" : "wb");
    if (!fp) {
        int saved_err = errno;
        ESP_LOGE(TAG, "Storage upload fopen failed: %s (errno=%d)", path, saved_err);
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_hdr(req, "Connection", "close");
        char eresp[96];
        snprintf(eresp, sizeof(eresp), "{\"ok\":false,\"err\":\"fopen failed\",\"errno\":%d}", saved_err);
        httpd_resp_sendstr(req, eresp);
        return ESP_FAIL; /* Close socket cleanly so httpd does not parse undrained body as headers! */
    }

    const size_t chunk_sz = 4096;
    uint8_t *buf = heap_caps_malloc(chunk_sz, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!buf) buf = malloc(chunk_sz);
    if (!buf) {
        fclose(fp);
        return httpd_resp_send_500(req);
    }

    int remaining = req->content_len;
    size_t written_total = 0;
    bool write_ok = true;
    while (remaining > 0) {
        int to_read = (remaining > (int)chunk_sz) ? (int)chunk_sz : remaining;
        int n = httpd_req_recv(req, (char *)buf, to_read);
        if (n <= 0) {
            if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
            write_ok = false;
            break;
        }
        if (fwrite(buf, 1, (size_t)n, fp) != (size_t)n) {
            write_ok = false;
            break;
        }
        written_total += (size_t)n;
        remaining -= n;
    }
    free(buf);
    fflush(fp);
    fclose(fp);
    if (write_ok) {
        if (strncmp(path, SD_STORAGE_MOUNT_POINT, strlen(SD_STORAGE_MOUNT_POINT)) == 0) sd_storage_refresh_stats();
        else usb_msc_storage_refresh_stats();
    }

    char resp[128];
    snprintf(resp, sizeof(resp), "{\"ok\":%s,\"bytes\":%u}",
             write_ok ? "true" : "false", (unsigned)written_total);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    return httpd_resp_sendstr(req, resp);
}

static esp_err_t audio_play_file_post_handler(httpd_req_t *req)
{
    char path[256] = {0};
    char query[320] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char raw_p[256] = {0};
        if (httpd_query_key_value(query, "path", raw_p, sizeof(raw_p)) == ESP_OK) {
            url_decode(path, sizeof(path), raw_p);
        }
    }
    if (!is_safe_storage_path(path)) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"err\":\"invalid path\"}");
    }
    esp_err_t err = audio_engine_play_file(path);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    return httpd_resp_sendstr(req, err == ESP_OK ? "{\"ok\":true}" : "{\"ok\":false}");
}

static esp_err_t sd_mount_post_handler(httpd_req_t *req)
{
    esp_err_t err = sd_storage_start();
    sd_storage_status_t st = {0};
    sd_storage_get_status(&st);
    char resp[256];
    snprintf(resp, sizeof(resp),
             "{\"ok\":%s,\"mounted\":%s,\"capacity_mb\":%llu,\"free_mb\":%llu,\"note\":\"%s\"}",
             err == ESP_OK ? "true" : "false",
             st.mounted ? "true" : "false",
             (unsigned long long)st.capacity_mb,
             (unsigned long long)st.free_mb,
             st.note);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, resp);
}

static esp_err_t wifi_post_handler(httpd_req_t *req)
{
    char query[256] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char raw_s[96] = {0}, raw_p[128] = {0};
        char ssid[33] = {0}, pass[65] = {0};
        if (httpd_query_key_value(query, "ssid", raw_s, sizeof(raw_s)) == ESP_OK) {
            url_decode(ssid, sizeof(ssid), raw_s);
            if (httpd_query_key_value(query, "pass", raw_p, sizeof(raw_p)) == ESP_OK) {
                url_decode(pass, sizeof(pass), raw_p);
            }
            if (ssid[0] != '\0') {
                ESP_LOGI(TAG, "Web Portal requested Wi-Fi switch -> SSID: %s", ssid);
                net_manager_connect_wifi(ssid, pass, true);
                httpd_resp_set_type(req, "application/json");
                return httpd_resp_sendstr(req, "{\"ok\":true}");
            }
        }
    }

    httpd_resp_set_status(req, "400 Bad Request");
    return httpd_resp_sendstr(req, "{\"ok\":false,\"err\":\"missing ssid\"}");
}

static esp_err_t screen_jpg_get_handler(httpd_req_t *req)
{
    uint8_t *jpg = NULL;
    size_t len = 0;
    esp_err_t err = screen_mirror_capture_jpeg(&jpg, &len);
    if (err != ESP_OK || !jpg || len == 0) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"err\":\"mirror unavailable\"}");
    }
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store, no-cache, must-revalidate");
    esp_err_t ret = httpd_resp_send(req, (const char *)jpg, (ssize_t)len);
    free(jpg);
    return ret;
}

static esp_err_t touch_post_handler(httpd_req_t *req)
{
    char query[128] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char vx[16] = {0}, vy[16] = {0}, va[16] = {0};
        if (httpd_query_key_value(query, "x", vx, sizeof(vx)) == ESP_OK &&
            httpd_query_key_value(query, "y", vy, sizeof(vy)) == ESP_OK) {
            int act = 2; /* default tap */
            if (httpd_query_key_value(query, "act", va, sizeof(va)) == ESP_OK) {
                if (strcmp(va, "down") == 0 || strcmp(va, "move") == 0 || strcmp(va, "1") == 0) act = 1;
                else if (strcmp(va, "up") == 0 || strcmp(va, "0") == 0) act = 0;
            }
            screen_mirror_inject_touch(atoi(vx), atoi(vy), act);
            httpd_resp_set_type(req, "application/json");
            return httpd_resp_sendstr(req, "{\"ok\":true}");
        }
    }
    httpd_resp_set_status(req, "400 Bad Request");
    return httpd_resp_sendstr(req, "{\"ok\":false}");
}

static esp_err_t key_post_handler(httpd_req_t *req)
{
    char query[64] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char vc[16] = {0};
        if (httpd_query_key_value(query, "code", vc, sizeof(vc)) == ESP_OK) {
            int code = atoi(vc);
            if (code > 0 && code < 128) {
                screen_mirror_inject_key((char)code);
                httpd_resp_set_type(req, "application/json");
                return httpd_resp_sendstr(req, "{\"ok\":true}");
            }
        }
    }
    httpd_resp_set_status(req, "400 Bad Request");
    return httpd_resp_sendstr(req, "{\"ok\":false}");
}

static esp_err_t muse_ble_start_post_handler(httpd_req_t *req)
{
    char query[256] = {0};
    char raw_name[64] = {0}, raw_gw[160] = {0};
    char name[40] = "MuseGadget-P40001", gw[128] = "http://172.20.10.5:8765";
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        if (httpd_query_key_value(query, "name", raw_name, sizeof(raw_name)) == ESP_OK) {
            url_decode(name, sizeof(name), raw_name);
        }
        if (httpd_query_key_value(query, "gw", raw_gw, sizeof(raw_gw)) == ESP_OK) {
            url_decode(gw, sizeof(gw), raw_gw);
        }
    }
    esp_err_t err = muse_ble_relay_start(name, gw);
    muse_ble_status_t st;
    muse_ble_relay_get_status(&st);
    char resp[320];
    snprintf(resp, sizeof(resp),
             "{\"ok\":%s,\"advertising\":%s,\"ble_name\":\"%s\",\"err\":\"%s\",\"code\":\"%s\"}",
             err == ESP_OK ? "true" : "false",
             st.advertising ? "true" : "false",
             st.ble_name,
             st.last_error,
             esp_err_to_name(err));
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, resp);
}

static esp_err_t muse_ble_stop_post_handler(httpd_req_t *req)
{
    muse_ble_relay_stop();
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}


static esp_err_t muse_ble_status_get_handler(httpd_req_t *req)
{
    muse_ble_status_t st;
    muse_ble_relay_get_status(&st);
    char resp[512];
    snprintf(resp, sizeof(resp),
             "{\"initialized\":%s,\"advertising\":%s,\"connected\":%s,\"subscribed\":%s,\"task_ok\":%s,\"mtu\":%d,\"rx\":%d,\"tx\":%d,\"http_ok\":%d,\"http_fail\":%d,\"ble_name\":\"%s\",\"gw\":\"%s\",\"err\":\"%s\"}",
             st.initialized ? "true" : "false",
             st.advertising ? "true" : "false",
             st.connected ? "true" : "false",
             st.subscribed ? "true" : "false",
             st.task_running ? "true" : "false",
             st.mtu, st.rx_count, st.tx_count, st.http_ok, st.http_fail,
             st.ble_name, st.gw_url, st.last_error);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, resp);
}

static volatile int s_c6_ota_state = 0; /* 0=idle, 1=running, 2=ok, -1=err */
static volatile int s_c6_ota_pct = 0;
static char s_c6_ota_note[128] = "就绪（可直接上传 ESP32-C6 固件 .bin 经 SDIO 在线升级）";

static esp_err_t c6_ota_status_get_handler(httpd_req_t *req)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "state", s_c6_ota_state);
    cJSON_AddNumberToObject(root, "pct", s_c6_ota_pct);
    cJSON_AddStringToObject(root, "note", s_c6_ota_note);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!out) return httpd_resp_send_500(req);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    esp_err_t res = httpd_resp_send(req, out, HTTPD_RESP_USE_STRLEN);
    free(out);
    return res;
}

static esp_err_t c6_ota_post_handler(httpd_req_t *req)
{
    int total = (int)req->content_len;
    if (total < 65536 || total > 3 * 1024 * 1024) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"ESP32-C6 firmware size must be 64KB..3MB\"}");
    }

    uint8_t *chunk = (uint8_t *)heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!chunk) return httpd_resp_send_500(req);

    s_c6_ota_state = 1;
    s_c6_ota_pct = 0;
    snprintf(s_c6_ota_note, sizeof(s_c6_ota_note), "正在初始化 ESP32-C6 SDIO OTA (%d KB)...", total / 1024);

    int received = 0;
    bool began = false;
    esp_err_t err = ESP_OK;

    while (received < total) {
        int want = total - received;
        if (want > 4096) want = 4096;
        int r = httpd_req_recv(req, (char *)chunk, want);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            err = ESP_FAIL;
            snprintf(s_c6_ota_note, sizeof(s_c6_ota_note), "上传中断 (%d/%d)", received, total);
            break;
        }
        if (!began) {
            /* Validate ESP32 app image magic byte 0xE9 before touching C6 Flash! */
            if (chunk[0] != 0xE9) {
                err = ESP_ERR_INVALID_ARG;
                snprintf(s_c6_ota_note, sizeof(s_c6_ota_note), "文件格式无效（非 ESP32-C6 固件 .bin）");
                break;
            }
            err = esp_hosted_slave_ota_begin();
            if (err != ESP_OK) {
                snprintf(s_c6_ota_note, sizeof(s_c6_ota_note), "C6 OTA 启动失败 (%s)", esp_err_to_name(err));
                break;
            }
            began = true;
        }
        err = esp_hosted_slave_ota_write(chunk, (uint32_t)r);
        if (err != ESP_OK) {
            snprintf(s_c6_ota_note, sizeof(s_c6_ota_note), "C6 SDIO 写入失败 (%s)", esp_err_to_name(err));
            break;
        }
        received += r;
        s_c6_ota_pct = (int)((int64_t)received * 100LL / total);
        snprintf(s_c6_ota_note, sizeof(s_c6_ota_note), "正在经 SDIO 写入 ESP32-C6: %d%% (%d/%d KB)",
                 s_c6_ota_pct, received / 1024, total / 1024);
    }

    free(chunk);

    if (err == ESP_OK && began) {
        err = esp_hosted_slave_ota_end();
        if (err != ESP_OK) {
            snprintf(s_c6_ota_note, sizeof(s_c6_ota_note), "C6 固件校验失败 (%s)", esp_err_to_name(err));
        }
    }

    if (err == ESP_OK && began) {
        s_c6_ota_state = 2;
        s_c6_ota_pct = 100;
        snprintf(s_c6_ota_note, sizeof(s_c6_ota_note), "ESP32-C6 OTA 写入校验完成！正在激活重启 C6...");
        httpd_resp_set_type(req, "application/json; charset=utf-8");
        httpd_resp_sendstr(req, "{\"ok\":true,\"pct\":100,\"note\":\"ESP32-C6 SDIO OTA 完成，正在激活新固件！\"}");
        vTaskDelay(pdMS_TO_TICKS(150));
        esp_hosted_slave_ota_activate();
        return ESP_OK;
    }

    s_c6_ota_state = -1;
    char eresp[220];
    snprintf(eresp, sizeof(eresp), "{\"ok\":false,\"error\":\"%s\"}", s_c6_ota_note);
    httpd_resp_set_status(req, "500 Internal Server Error");
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    return httpd_resp_sendstr(req, eresp);
}

static esp_err_t net_dpp_start_post_handler(httpd_req_t *req)
{
    net_manager_dpp_start();
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t net_dpp_stop_post_handler(httpd_req_t *req)
{
    net_manager_dpp_stop();
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t sr_wakeword_post_handler(httpd_req_t *req)
{
    char q[64] = {0}, val[32] = {0};
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "word", val, sizeof(val)) == ESP_OK) {
        offline_sr_set_wake_word(val);
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

esp_err_t web_portal_start(const web_portal_callbacks_t *cbs)
{
    if (s_server != NULL) {
        return ESP_OK;
    }
    if (cbs) {
        s_cbs = *cbs;
    }

    mcp_hw_callbacks_t mcp_cbs = {
        .set_brightness = s_cbs.on_set_brightness,
        .set_mode       = s_cbs.on_set_mode,
        .get_brightness = s_cbs.get_brightness,
        .get_mode       = s_cbs.get_mode,
        .set_standby    = s_cbs.on_set_standby,
        .set_dark_mode  = s_cbs.on_set_dark_mode,
    };
    mcp_server_init(&mcp_cbs);

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.stack_size = 8192;
    config.max_uri_handlers = 52;
    config.max_open_sockets = 8;   /* With LWIP_MAX_SOCKETS=16 in PSRAM, plenty of room for AI, Muse & OTA! */
    config.lru_purge_enable = true;

    esp_err_t err = httpd_start(&s_server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start HTTP server: %s", esp_err_to_name(err));
        return err;
    }

    const httpd_uri_t uris[] = {
        { .uri = "/",                  .method = HTTP_GET,  .handler = index_get_handler,         .user_ctx = NULL },
        { .uri = "/api/status",        .method = HTTP_GET,  .handler = status_get_handler,        .user_ctx = NULL },
        { .uri = "/api/profiler",      .method = HTTP_GET,  .handler = profiler_get_handler,      .user_ctx = NULL },
        { .uri = "/api/snapshot.jpg",  .method = HTTP_GET,  .handler = snapshot_get_handler,      .user_ctx = NULL },
        { .uri = "/api/live.jpg",      .method = HTTP_GET,  .handler = live_jpg_get_handler,      .user_ctx = NULL },
        { .uri = "/api/cam/stream",    .method = HTTP_GET,  .handler = cam_stream_redirect_handler,.user_ctx = NULL },
        { .uri = "/api/screen.jpg",    .method = HTTP_GET,  .handler = screen_jpg_get_handler,    .user_ctx = NULL },
        { .uri = "/api/touch",         .method = HTTP_POST, .handler = touch_post_handler,        .user_ctx = NULL },
        { .uri = "/api/key",           .method = HTTP_POST, .handler = key_post_handler,          .user_ctx = NULL },
        { .uri = "/api/muse/ble/start",.method = HTTP_POST, .handler = muse_ble_start_post_handler,.user_ctx = NULL },
        { .uri = "/api/muse/ble/stop", .method = HTTP_POST, .handler = muse_ble_stop_post_handler, .user_ctx = NULL },
        { .uri = "/api/muse/ble/status",.method = HTTP_GET, .handler = muse_ble_status_get_handler,.user_ctx = NULL },
        { .uri = "/api/recording.wav", .method = HTTP_GET,  .handler = recording_wav_get_handler, .user_ctx = NULL },
        { .uri = "/api/usb/files",     .method = HTTP_GET,  .handler = usb_files_get_handler,     .user_ctx = NULL },
        { .uri = "/api/usb/mkdir",     .method = HTTP_POST, .handler = usb_mkdir_post_handler,    .user_ctx = NULL },
        { .uri = "/api/usb/upload",    .method = HTTP_POST, .handler = usb_upload_post_handler,   .user_ctx = NULL },
        { .uri = "/api/sd/files",      .method = HTTP_GET,  .handler = usb_files_get_handler,     .user_ctx = NULL },
        { .uri = "/api/sd/mount",      .method = HTTP_POST, .handler = sd_mount_post_handler,     .user_ctx = NULL },
        { .uri = "/api/sd/mkdir",      .method = HTTP_POST, .handler = usb_mkdir_post_handler,    .user_ctx = NULL },
        { .uri = "/api/sd/upload",     .method = HTTP_POST, .handler = usb_upload_post_handler,   .user_ctx = NULL },
        { .uri = "/api/audio/play_file",.method = HTTP_POST,.handler = audio_play_file_post_handler,.user_ctx = NULL },
        { .uri = "/api/ai/config",     .method = HTTP_GET,  .handler = ai_config_get_handler,     .user_ctx = NULL },
        { .uri = "/api/ai/config",     .method = HTTP_POST, .handler = ai_config_post_handler,    .user_ctx = NULL },
        { .uri = "/api/ai/ask",        .method = HTTP_POST, .handler = ai_ask_post_handler,       .user_ctx = NULL },
        { .uri = "/api/ai/voice",      .method = HTTP_POST, .handler = ai_voice_post_handler,     .user_ctx = NULL },
        { .uri = "/api/ai/test",       .method = HTTP_POST, .handler = ai_test_post_handler,      .user_ctx = NULL },
        { .uri = "/api/ai/handsfree",  .method = HTTP_POST, .handler = ai_handsfree_post_handler, .user_ctx = NULL },
        { .uri = "/api/ai/stage",      .method = HTTP_POST, .handler = ai_stage_post_handler,     .user_ctx = NULL },
        { .uri = "/api/control",       .method = HTTP_POST, .handler = control_post_handler,      .user_ctx = NULL },
        { .uri = "/api/audio",         .method = HTTP_POST, .handler = audio_post_handler,        .user_ctx = NULL },
        { .uri = "/api/audio/play_wav",.method = HTTP_POST, .handler = audio_play_wav_post_handler,.user_ctx = NULL },
        { .uri = "/api/audio/stream", .method = HTTP_POST, .handler = audio_stream_post_handler, .user_ctx = NULL },
        { .uri = "/api/camera",        .method = HTTP_POST, .handler = camera_post_handler,       .user_ctx = NULL },
        { .uri = "/api/wifi",          .method = HTTP_POST, .handler = wifi_post_handler,         .user_ctx = NULL },
        { .uri = "/mcp",               .method = HTTP_POST, .handler = mcp_rpc_post_handler,      .user_ctx = NULL },
        { .uri = "/api/mcp/tools",     .method = HTTP_GET,  .handler = mcp_tools_get_handler,     .user_ctx = NULL },
        { .uri = "/api/vision/face",   .method = HTTP_GET,  .handler = vision_face_get_handler,   .user_ctx = NULL },
        { .uri = "/api/vision/face",   .method = HTTP_POST, .handler = vision_face_post_handler,  .user_ctx = NULL },
        { .uri = "/api/c6/ota",        .method = HTTP_POST, .handler = c6_ota_post_handler,       .user_ctx = NULL },
        { .uri = "/api/c6/ota/status", .method = HTTP_GET,  .handler = c6_ota_status_get_handler, .user_ctx = NULL },
        { .uri = "/api/net/dpp/start", .method = HTTP_POST, .handler = net_dpp_start_post_handler,.user_ctx = NULL },
        { .uri = "/api/net/dpp/stop",  .method = HTTP_POST, .handler = net_dpp_stop_post_handler, .user_ctx = NULL },
        { .uri = "/api/sr/wakeword",   .method = HTTP_POST, .handler = sr_wakeword_post_handler,  .user_ctx = NULL },
        { .uri = "/api/pc/telemetry",  .method = HTTP_POST, .handler = pc_telemetry_post_handler, .user_ctx = NULL },
        { .uri = "/api/proactive/notify", .method = HTTP_POST, .handler = proactive_notify_post_handler, .user_ctx = NULL },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(s_server, &uris[i]);
    }

    net_manager_set_web_running(true);
    ESP_LOGI(TAG, "P4-Jarvis Web Console started on port 80");

    /* Start dedicated lightweight MJPEG Live Video Stream server on port 81 */
    httpd_config_t scfg = HTTPD_DEFAULT_CONFIG();
    scfg.server_port = 81;
    scfg.ctrl_port = 32769;
    scfg.stack_size = 4096;
    scfg.max_uri_handlers = 4;
    scfg.max_open_sockets = 2;
    scfg.lru_purge_enable = true;
    if (httpd_start(&s_stream_server, &scfg) == ESP_OK) {
        const httpd_uri_t s_uri = {
            .uri = "/stream",
            .method = HTTP_GET,
            .handler = mjpeg_stream_get_handler,
            .user_ctx = NULL,
        };
        httpd_register_uri_handler(s_stream_server, &s_uri);
        ESP_LOGI(TAG, "Hardware MJPEG Live Video Stream started on port 81 (/stream)");
    }
    return ESP_OK;
}

void web_portal_stop(void)
{
    if (s_stream_server) {
        httpd_stop(s_stream_server);
        s_stream_server = NULL;
    }
    if (s_server) {
        httpd_stop(s_server);
        s_server = NULL;
        net_manager_set_web_running(false);
    }
}
