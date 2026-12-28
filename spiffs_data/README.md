# SPIFFS Vector Font Asset (`spiffs_data/`)

ESP32-P4 v2.0 uses **LVGL 9.6 TinyTTF** to render crisp vector Chinese typography from `/spiffs/zh.ttf` (flashed to the `storage` partition at `0x610000`).

To avoid redistributing proprietary system fonts, `.ttf` files are excluded from Git. Before packing `storage.bin`, place any open-source CJK TrueType font (for example **[Noto Sans SC](https://fonts.google.com/noto/specimen/Noto+Sans+SC)** or **Source Han Sans SC**) here as:

```text
spiffs_data/zh.ttf
```
