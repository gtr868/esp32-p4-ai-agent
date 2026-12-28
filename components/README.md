# Official Espressif AI Components (`components/`)

The v2.0 firmware integrates Espressif's official on-device AI engines (**ESP-WHO Face Detection & Recognition** and **ESP-SR WakeNet9 + MultiNet7**).

To keep this repository lightweight and free of ~63 MB of precompiled third-party `.a` / `.espdl` binaries across all ESP32 families, those vendor packages are excluded from Git. Install them via ESP-IDF Component Manager before building full v2.0 Edge AI features:

* `espressif/esp-dl` (PIE SIMD inference engine)
* `espressif/human_face_detect` (MSR + MNP 5-point landmarks)
* `espressif/human_face_recognition` (MobileFaceNet + local Flash DB)
* `espressif/esp-sr` (WakeNet9 + MultiNet7 offline Chinese commands, flashed to the `model` partition at `0xA10000`)
