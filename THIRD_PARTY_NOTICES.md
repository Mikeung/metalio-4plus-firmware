# Third-Party Notices

Phần mã ứng dụng do dự án tự viết trong `work-gd2/tiles_skel/main/` và
`work-gd2/tiles_skel/components/wifi_manager/` được phát hành theo giấy phép
**MIT** (xem [LICENSE](LICENSE)), ngoại trừ các tệp/thành phần bên thứ ba
hoặc dẫn xuất dưới đây vẫn giữ nguyên bản quyền và điều khoản giấy phép gốc.

> **Lưu ý quan trọng về tệp nhị phân gộp (Combined Work):**
> Firmware dùng thư viện `components/epdiy` (**LGPL-3.0-or-later**). Mã ứng
> dụng có thể phát hành dưới giấy phép MIT, nhưng khi phân phối tệp nhị phân
> `.bin` đã liên kết tĩnh với `epdiy`, cần tuân thủ Điều 4 của LGPL-3.0
> (kèm thông báo dùng epdiy, văn bản LGPL-3.0/GPL-3.0 và mã nguồn/object để
> người dùng có thể liên kết lại với bản `epdiy` đã sửa).

---

## 1. Các thành phần và thư viện trong cây nguồn

### 1.1. EPDiy (`work-gd2/tiles_skel/components/epdiy/`)
- **Giấy phép:** GNU Lesser General Public License v3.0 or later (**LGPL-3.0-or-later**) — xem `work-gd2/tiles_skel/components/epdiy/LICENSE`.
- **Nguồn gốc:** https://github.com/vroland/epdiy (commit `42c1612`, v2.1.3), kèm các bản vá port sang ESP32-S31 / ESP-IDF v6.1 ghi chi tiết tại `work-gd2/tiles_skel/components/epdiy/PATCHES.md` và `src/output_common/ve_c_fallback.c`.
- **Tác giả / Bản quyền:** Valentin Roland và các cộng tác viên EPDiy (`github@vroland.de`).

### 1.2. vtts (`work-gd2/tiles_skel/components/vtts/`)
- **Giấy phép:** **Apache License 2.0** — xem `work-gd2/tiles_skel/components/vtts/LICENSE` và `work-gd2/tiles_skel/components/vtts/NOTICE`.
- **Nguồn gốc:** https://github.com/tuanpmt/vtts (v0.13.0, commit `794e36c52b3b1e73da56e4c7bbb0f4dbf5ad8289`), lấy qua bản port EchoPoint (`README.EchoPoint.md`) và bổ sung hạt nhân PIE cho ESP32-S31 (`src/port/vtts_port_s31.c`, cũng theo Apache-2.0).
- **Ghi chú:** File `README.EchoPoint.md` của thượng nguồn có nhắc "The firmware is GPLv3" cho firmware EchoPoint (do EchoPoint dùng wolfSSL); firmware này không dùng wolfSSL mà dùng mbedtls (Apache-2.0) của ESP-IDF.

### 1.3. cJSON (`work-gd2/tiles_skel/components/cjson/`)
- **Giấy phép:** **MIT License** — xem `work-gd2/tiles_skel/components/cjson/LICENSE` và `VENDOR.md`.
- **Bản quyền:** `Copyright (c) 2009-2017 Dave Gamble and cJSON contributors`.
- **Nguồn gốc:** https://github.com/DaveGamble/cJSON/releases/tag/v1.7.18.

### 1.4. stb_truetype v1.26 (`work-gd2/tiles_skel/main/stb_truetype.h`, `stb_impl.c`)
- **Giấy phép:** **Public Domain** hoặc **MIT License** (tùy chọn ở cuối file `stb_truetype.h`, `Copyright (c) 2017 Sean Barrett`).
- **Tác giả:** Sean Barrett / RAD Game Tools (2009–2021).
- **Nguồn gốc:** Chép nguyên văn từ bản vendor trong FreeInk / CrossPoint (`freeink-sdk/libs/font/FreeInkFont/third_party/stb/`).

### 1.5. Phosphor Icons — @phosphor-icons/core 2.1.1 (`work-gd2/tiles_skel/tools/icons/phosphor/`)
- **Giấy phép:** **MIT License**, `Copyright (c) 2023 Phosphor Icons` — toàn văn ở `tools/icons/phosphor/LICENSE`.
- **Nguồn gốc:** https://github.com/phosphor-icons/core — SVG kiểu Bold và Fill; `tools/icons/gen_icons.py` dựng thành ảnh 4 bit trong `main/icons_gen.c` (thanh đáy + icon sách).

### 1.6. Bộ icon theo kiểu giao diện (`work-gd2/tiles_skel/tools/icons/<bộ>/`)
Mỗi kiểu màn chính dùng một bộ; SVG gốc và LICENSE nguyên văn nằm trong thư mục của bộ, danh sách và nguồn ở `tools/icons/packs.py`, dựng thành ảnh 4 bit trong `main/icons_gen.c`.
- Lucide 1.86.0 — ISC, (c) Lucide Icons and Contributors.
- Material Symbols Rounded / Sharp 0.49.0 — Apache-2.0, Google.
- pixelarticons 2.4.2 — MIT, (c) 2019 Gerrit Halfmann.
- Iconoir 7.12.2 — MIT, (c) 2021 Luca Burgio.
- Bootstrap Icons 1.13.2 — MIT, (c) The Bootstrap Authors.
- Carbon Icons 11.93.0 — Apache-2.0, (c) IBM.
- Tabler Icons 3.55.0 — MIT, (c) Paweł Kuna.
- Heroicons 2.2.0 — MIT, (c) Tailwind Labs, Inc.

---

## 2. Mã và dữ liệu port từ các dự án cộng đồng

### 2.1. FreeInk SDK & FreeInkBook (`BoardMetalioEInk4Plus`, `ProgressiveJpeg`, `AudioManager`, `BatteryMonitor`, `InputManager`)
- **Giấy phép:** **MIT License**.
- **Bản quyền:** `Copyright (c) 2026 FreeInk` (`FreeInk SDK Contributors`).
- **Phần sử dụng / port:**
  - `main/prog_jpeg.c`, `main/prog_jpeg.h`, `main/img_gray.c`: port C từ `ProgressiveJpeg.cpp` và ý tưởng fallback từ `FreeInkBook` (`ImageRenderer.cpp`).
  - `main/metalio_waveform.c`, `main/metalio_waveform.h`: port thuật toán rút gọn/tạo waveform (`my_waveform_trim`, `complete_du_build`, `short_du_build`, `gl16_white_tick`) từ `BoardMetalioEInk4Plus/src/waveform/my_waveform.c`.
  - `main/audio_out.c`, `main/audio_out.h`: port C từ `MetalioAudio.h`, `MetalioPcm.h`, `AudioManager.cpp`, `BoardConfig.h`.
  - `main/bq27220.c`, `main/ft6336u.c`, `main/tiles_skel_main.c`: tham khảo quy trình/ngưỡng từ `BatteryMonitor.cpp` (`bq27220LoadStep`) và `InputManager`.

### 2.2. CloudZao / Metalio-E-INK4-Plus
- **Giấy phép:** **MIT License**.
- **Nguồn gốc:** https://github.com/CloudZao/Metalio-E-INK4-Plus (tham chiếu qua FreeInk SDK: `docs/metalio-eink4-plus-support.md` và `BoardMetalioEInk4Plus/src/waveform/README.md`).
- **Phần sử dụng:**
  - `work-gd1/panel/waveform_stock.h` (cần thay header/nguồn rõ ràng trước khi đẩy công khai — xem `BAO-CAO.md`): bảng LUT `GL16` (48 phase), `GC16` (48 phase) và `DU` (20 phase) khớp từng byte với `my_waveform_gl.h`, `my_waveform_gc.h`, `my_waveform_du.h`.
  - `components/wifi_manager/wifi_manager.c`: thông số cấu hình radio AP S31 theo `docs/ap-file-transfer.md`.

### 2.3. EchoPoint & eFlower (`hva-org/echopoint`, `trungtypo-png/eFlower`)
- **Giấy phép:** **MIT License**.
- **Bản quyền:** `Copyright (c) 2025 CrossPoint Reader organization` / `trungtypo-png / EchoPoint Contributors`.
- **Nguồn gốc:** https://github.com/hva-org/echopoint (và nguồn nhánh `trungtypo-png/eFlower` ghi trong mã).
- **Phần sử dụng / port:**
  - `main/tts_runner.c`, `main/tts_runner.h`: port C từ `OfflineVttsRunner.cpp` / `TtsEngine.cpp`.
  - `main/tts_dl.c`, `main/tts_dl.h`: port C từ `OfflineVoiceDownloader.cpp` (gồm URL gói giọng tại `https://github.com/hva-org/echopoint/releases/download/2.1.0-echo.1/` và `https://trungtypo.com/releases/echopoint-voices-2.1.0-echo.1.zip`).
  - `main/tts_voices.h`: port C từ `TtsVoices.h` (model `.vtts` theo Apache-2.0 của `tuanpmt/vtts`).
  - `main/audio_out.c`, `main/audio_out.h`: phối hợp cấu hình chân audio từ `eFlower` và `FreeInk`.

### 2.4. CrossPoint Reader
- **Giấy phép:** **MIT License**.
- **Bản quyền:** `Copyright (c) 2025 CrossPoint Reader organization`.
- **Nguồn gốc:** https://github.com/crosspoint-reader/crosspoint-reader.
- **Phần sử dụng / port:**
  - `main/text.c`, `main/text.h`: port `utf8ComposeNfcInPlace`, `utf8IsCombiningMark` từ `lib/Utf8/Utf8.cpp` và `lib/Utf8/Utf8ComposeTable.h`.
  - `main/epub.c`, `main/reader.h`, `main/sleepui.c`, `main/phonelink.h`, `components/wifi_manager/include/wifi_manager.h`: tham khảo mô hình `InflateStream` 32 KB, phân trang offset, thang giãn dòng, chọn ảnh ngủ và mô hình SoftAP quản lý file.

### 2.5. bartiprime/metalio-crosspoint-public
- **Giấy phép:** **MIT License** (theo ghi chú tại `main/metalio_waveform.c:168`).
- **Phần sử dụng:** ý tưởng lọc pha GL16 chống nháy đen (`gl16_changed_phase`) trong `wf_gl16_clean_diff()` (`main/metalio_waveform.c`).

### 2.6. kiikoread-s31
- **Giấy phép:** **Apache License 2.0** (`SPDX-FileCopyrightText: 2026 mindreset`).
- **Phần sử dụng / port:** `main/usb_msc.c`, `main/usb_msc.h` (port từ `boards/metalio47/src/main/apps/usb_storage.c`, `components/metalio_hw/metalio_usb.c`, `metalio_hw.c` — **cần xác nhận bản nguồn `<= rc93`**).

---

## 3. Font và dữ liệu chuẩn

### 3.1. Font UI nhúng: DejaVu Sans & DejaVu Sans Bold (`work-gd2/tiles_skel/main/fonts/`)
- **Giấy phép:** **DejaVu Fonts License** (dựa trên Bitstream Vera Fonts License và Arev Fonts License; cho phép nhúng và phân phối lại kèm thông báo bản quyền/giấy phép).
- **Tệp:** `main/fonts/vi_bold_21.h`, `vi_bold_17.h`, `vi_regular_14.h` (303 ký tự/font, chuyển đổi bằng `components/epdiy/scripts/fontconvert.py`).

### 3.1b. Font màn chính kiểu hub: DejaVu Sans Bold, DejaVu Serif, DejaVu Serif Bold, IBM Plex Mono
- **Giấy phép:** DejaVu Fonts License (như trên); IBM Plex Mono theo **SIL Open Font License 1.1**, `Copyright (c) 2017 IBM Corp.`.
- **Tệp:** `main/fonts/vi_digits_80.h`, `vi_mast_34.h`, `vi_serif_14.h`, `vi_serif_bold_21.h`, `vi_mono_14.h`, `vi_mono_bold_17.h` (dựng bằng `main/fonts/gen_more.sh`); file font gốc + toàn văn giấy phép ở `main/fonts/src/`.

### 3.2. Bảng ghép dấu Unicode (`main/text.c`)
- **Giấy phép:** **Unicode License V3**.
- **Bản quyền:** `Copyright (c) 1991-2026 Unicode, Inc.`.
- **Phần sử dụng:** `VN_COMPOSE_TABLE` lọc các cặp ghép NFC cho nguyên âm tiếng Việt.

---

## 4. Thư viện ROM & Thành phần ESP-IDF / Managed Components (tải khi build)

### 4.1. ESP-IDF v6.1 (`idf`)
- **Giấy phép:** **Apache License 2.0** (Espressif Systems, kèm các phần của bên thứ ba theo thông báo của ESP-IDF).

### 4.2. `espressif/esp_tinyusb` (v2.3.0) & `espressif/tinyusb` (v0.21.0~6)
- **Nguồn:** ESP Component Registry (`https://components.espressif.com/`, khai báo trong `main/idf_component.yml` và `dependencies.lock`).
- **Giấy phép:** `esp_tinyusb` theo **Apache-2.0** (Espressif Systems); `tinyusb` theo **MIT License**.

### 4.3. miniz / tinfl (trong ROM ESP32-S31, `esp_rom/include/miniz.h`)
- **Giấy phép:** **MIT License** (header đóng gói của Espressif theo **Apache-2.0**).
- **Bản quyền:** `Copyright (c) 2013-2014 RAD Game Tools and Valve Software`; `Copyright (c) 2010-2014 Rich Geldreich`.

### 4.4. TJpgDec (trong ROM ESP32-S31, `esp32s31/rom/tjpgd.h`)
- **Giấy phép:** Điều khoản tự do kiểu BSD của ChaN (giữ thông báo bản quyền, cung cấp "AS IS").
- **Bản quyền:** `Copyright (C) 2012, ChaN`.
