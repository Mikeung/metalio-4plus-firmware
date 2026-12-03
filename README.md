# Metalio E-Ink 4 Plus — Open-Source Firmware

Firmware mã nguồn mở cho máy đọc sách **Metalio E-Ink 4 Plus** (SoC **ESP32-S31**, 16 MB Flash, 16 MB PSRAM, màn hình e-ink 4.7" **E0470A14-AF** 1216×684), xây dựng trên **ESP-IDF v6.1** (`--preview`).

> **Giấy phép / License:** Mã ứng dụng do dự án viết theo giấy phép **MIT** ([LICENSE](LICENSE)). Các thành phần bên thứ ba giữ nguyên giấy phép gốc, bao gồm **EPDiy** (**LGPL-3.0-or-later**), **vtts** (**Apache-2.0**), **ESP-IDF / esp_tinyusb** (**Apache-2.0**), **cJSON / TinyUSB / miniz** (**MIT**) — xem chi tiết tại [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

---

## Tính năng chính (Features)

- **Giao diện tiếng Việt tối ưu cho E-Ink:** 4 tab theo tác vụ (*Đọc / Truyền sách / Thiết bị / Cài đặt*), điều hướng bằng cảm ứng (FT6336U) và phím vật lý / phím cảm ứng mặt trước (TCA9555 + BOOT), hỗ trợ bàn phím chạm EN / Telex / VNI.
- **12 kiểu màn chính + Ngẫu nhiên mỗi lần thức (0.9.0):** 7 kiểu tab+ô (Tenor, Kindle, CrossPoint, Phòng tranh, Tối, PalmOS, BlackBerry) và 5 kiểu bố cục riêng một trang (Danh sách, Máy nhạc, Đồng hồ, Nhật báo, Terminal); mỗi kiểu một bộ icon mã nguồn mở riêng (Phosphor, Lucide, Material Symbols, Heroicons, Carbon, Tabler, Iconoir, Bootstrap, pixelarticons). Màn hình ngủ kiểu bìa sách có giờ, pin và % đã đọc; kiểu Ảnh lấy ảnh riêng PNG/JPEG/BMP trong thư mục `/Screensavers` của thẻ, cũng hiện giờ và pin (0.9.1).
- **Đọc sách EPUB & TXT:** nạp theo chương tiết kiệm PSRAM, hỗ trợ ảnh bìa PNG/JPEG (kể cả JPEG progressive), tự chỉnh cỡ chữ, lề, giãn dòng, giãn chữ, nạp font `.ttf`/`.otf` từ `/sdcard/Fonts`.
- **Tối ưu hiển thị E-Ink:** làm mới nhanh (waveform cắt gọn GC16-36 / GL16-37, lọc pha GL16 chống nháy đen, DU-8 cho gõ phím/tô sáng câu).
- **Đọc to offline (TTS):** tích hợp engine `vtts` (tiếng Việt & tiếng Anh) qua loa ngoài (I2S + UART), tải gói giọng trực tiếp qua WiFi hoặc chép vào `/sdcard/tts/`.
- **Truyền sách & Đồng bộ:**
  - Chép qua cáp USB (**USB Mass Storage** qua `esp_tinyusb`).
  - Máy chủ web qua WiFi LAN hoặc SoftAP phát từ máy (`http://192.168.4.1:8080`) kèm đối chiếu đồng bộ thư mục.
  - Đẩy sách từ xa qua Web Portal (đăng ký theo mã máy `XXXX-XXXX`) và đồng bộ một chiều từ OneDrive (Device Code Flow).
- **Quản lý nguồn & Đèn trước:** PWM đèn lạnh/ấm 20 kHz, đồng hồ RTC PCF8563 (đồng bộ SNTP), gauge pin BQ27220, sạc CX25601N, màn hình chờ 3 chế độ (Bìa sách / Đồng hồ / Ảnh `/sdcard/Screensavers`) và ngủ sâu.
- **Cập nhật firmware OTA:** qua WiFi từ manifest JSON (Portal/HTTPS) hoặc nạp trực tiếp `.bin` qua giao diện web (`POST /ota`) có rollback bootloader.

---

## Yêu cầu môi trường & Build (Build Instructions)

- **ESP-IDF:** v6.1 (nhánh hỗ trợ target `esp32s31` ở chế độ `--preview`).
- Giữ nguyên cấu trúc thư mục tương đối `firmware/board/`, `work-gd1/panel/`, `work-gd2/tiles_skel/`.

```sh
. ~/esp-idf-metalio/export.sh
cd work-gd2/tiles_skel
idf.py --preview -B build build
```

Sản phẩm build nằm trong `work-gd2/tiles_skel/build/` (`tiles_skel.bin`, `bootloader/bootloader.bin`, `partition_table/partition-table.bin`).

---

## Nạp firmware bằng `esptool` (Flashing)

> **Cảnh báo:** Nên sao lưu toàn bộ flash 16 MB gốc của máy trước khi nạp firmware tùy biến.

### 1. Nạp lần đầu (hoặc chuyển từ firmware khác sang bố cục phân vùng OTA 2 slot)

**Không cần tự build:** tải sẵn 3 file của bản 0.9.1 từ portal rồi dùng thay cho các đường dẫn `build/...` trong lệnh bên dưới.

| File | Địa chỉ nạp | SHA-256 |
|---|---|---|
| [metalio-0.9.1-bootloader.bin](https://metalio.special-equip.com/fw/metalio-0.9.1-bootloader.bin) | `0x2000` | `bcfa598d9b5ec5372677018f3b93315e910c62e1e66e84c94cc3620d34db7981` |
| [metalio-0.9.1-partition-table.bin](https://metalio.special-equip.com/fw/metalio-0.9.1-partition-table.bin) | `0x8000` | `c8eda2ce6d1649ea39d6380f89870fe642ad4e69d390f6055d0fdfb2acbc9fa9` |
| [metalio-0.9.1.bin](https://metalio.special-equip.com/fw/metalio-0.9.1.bin) | `0x20000` | `cdf48895d433e79db957b2cc3d20c422343cf79bfd01f7538825e2c96b8867f6` |

*Prebuilt binaries (no toolchain needed): download the three files above and use them in place of the `build/...` paths below.*

Bảng phân vùng (`work-gd2/tiles_skel/partitions.csv`): `nvs` @ `0x9000` (24 KB), `otadata` @ `0xf000` (8 KB), `ota_0` @ `0x20000` (6 MB), `ota_1` @ `0x620000` (6 MB).

```sh
# Xoá vùng otadata cũ để bootloader luôn khởi động từ ota_0 (0x20000)
esptool --chip esp32s31 --port /dev/cu.usbmodemXXXX erase-region 0xf000 0x2000

# Nạp bootloader, bảng phân vùng và app vào ota_0
esptool --chip esp32s31 --port /dev/cu.usbmodemXXXX --after hard-reset write-flash \
  0x2000  build/bootloader/bootloader.bin \
  0x8000  build/partition_table/partition-table.bin \
  0x20000 build/tiles_skel.bin
```

### 2. Nạp cập nhật app qua USB sau này

Nếu máy đang chạy từ `ota_1` (sau một lần OTA qua mạng), nạp app mới qua USB vào `0x20000` **bắt buộc phải xoá `otadata`** trước:

```sh
esptool --chip esp32s31 --port /dev/cu.usbmodemXXXX erase-region 0xf000 0x2000
esptool --chip esp32s31 --port /dev/cu.usbmodemXXXX --after hard-reset write-flash 0x20000 build/tiles_skel.bin
```

*(Nếu máy bị kẹt download mode: giữ nút nguồn ~30 giây để tắt hẳn rồi bật lại.)*

---

## Cập nhật OTA qua Portal / WiFi (OTA Updates)

1. **Qua Portal / Manifest HTTPS (`otaupd`):**
   - Máy đọc URL manifest từ dòng 1 của `/sdcard/fwupdate.txt` (nếu không có file, dùng URL mặc định cấu hình trong `otaupd.c`).
   - Định dạng JSON của manifest:
     ```json
     {"version": "0.5.2", "url": "https://.../tiles_skel.bin", "sha256": "<64-hex>", "size": 2620000}
     ```
   - Trên máy vào **Cài đặt → Thông tin máy → Cập nhật firmware** để kiểm tra và cài đặt (tự kiểm tra SHA-256 trước khi đặt slot boot và hỗ trợ rollback).
2. **Qua Web nội bộ (`POST /ota`):**
   - Bật **Truyền qua WiFi** (hoặc **Kết nối với điện thoại**), mở `http://<IP-máy>:8080` trên trình duyệt và tải lên file `tiles_skel.bin`.

---

## Ghi công — các firmware đã tham khảo (Acknowledgements)

Firmware này được viết dựa trên công sức của nhiều dự án mã mở và cộng đồng Metalio. Chúng tôi
ghi rõ từng nguồn và cách đã dùng. Giấy phép đầy đủ: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

### Có dùng / port mã (giữ nguyên bản quyền và giấy phép gốc)

| Dự án | Repo | Giấy phép | Đã dùng |
|---|---|---|---|
| FreeInk SDK | https://github.com/Free-Ink/freeink-sdk | MIT, © 2026 FreeInk | Bảng waveform panel (GL16/GC16/DU), thuật toán cắt khung nhanh, giải mã JPEG progressive |
| CrossPoint Reader | https://github.com/crosspoint-reader/crosspoint-reader | MIT, © 2025 CrossPoint Reader organization | Chuẩn hoá Unicode (NFC, dấu kết hợp) |
| metalio-crosspoint-public (bartiprime) | https://github.com/bartiprime/metalio-crosspoint-public | MIT | Ý tưởng điều khiển waveform cho Metalio 4 Plus |
| eFlower (trungtypo-png) | https://github.com/trungtypo-png/eFlower | MIT | Âm thanh, khung TTS tiếng Việt offline |
| EchoPoint (hva-org) | https://github.com/hva-org/echopoint | MIT | Gói giọng đọc TTS |
| vtts | (nhúng qua EchoPoint/eFlower) | Apache-2.0 | Engine TTS tiếng Việt (`components/vtts`) |
| kiikoread-s31 (wegooo-cell / mindreset) | https://github.com/wegooo-cell/Metalio-S31-kiikoread | Apache-2.0 — CHỈ các file có SPDX Apache-2.0 | USB Mass Storage (chép sách qua cáp) |
| EPDiy | https://github.com/vroland/epdiy | LGPL-3.0-or-later | Driver màn e-ink (`components/epdiy`, có bản vá cho ESP32-S31) |
| CrossMux / MetalioPlus (Zenkjt, Hifooddev) | https://github.com/Zenkjt/crossmux-metalio · https://github.com/Hifooddev/MetalioPlus-V1.0 | MIT | Tham khảo phần cứng Metalio 4 Plus |
| CloudZao Metalio E-INK4 Plus / TingQuS1 (TaoRone) / inkdesk (thebitsworld) | https://github.com/CloudZao/Metalio-E-INK4-Plus · https://github.com/TaoRone/Metalio-E-Ink4-Plus-TingQuS1 · https://github.com/thebitsworld/inkdesk-metalio | MIT, © 2025 Shenzhen Xinzhi Future Technology | Thông số panel, chân GPIO, bảng mạch |
| ESP-IDF, esp_tinyusb, TinyUSB, cJSON, miniz | Espressif / các tác giả | Apache-2.0 / MIT | Nền tảng hệ thống |

### Chỉ tham khảo ý tưởng / thông tin phần cứng — KHÔNG chép mã

| Dự án | Đã tham khảo |
|---|---|
| tenor (Tuấn Q. Nguyễn) — tenor/reader https://reader.tenor.vn , tenor/cross https://cross.tenor.vn | Firmware tham khảo chính: góp ý trực tiếp của tác giả về dòng sạc, mạch đo pin BQ27220, giữ máy thức khi truyền file, WiFi; so hành vi máy chạy tenor khi gỡ lỗi màn hình; ý tưởng giao diện tab |
| dpReader | Thông tin phần cứng (chân, IC) |
| mogo-e4p (chopper1026) — https://github.com/chopper1026/mogo-e4p | Ý tưởng tính năng |
| kimiko-e4p (siliscar) — https://github.com/siliscar/kimiko-e4p | Ý tưởng tính năng |
| thingsos-vocab (SuSd-1) — https://github.com/SuSd-1/thingsos-vocab | Ý tưởng |
| DuoReader — https://duoreader.pages.dev | Giao diện và tính năng công khai |
| KOReader — https://github.com/koreader/koreader | Cách tính mã nhận dạng sách (partial MD5) |
| Firmware xuất xưởng Metalio | Quan sát hành vi để gỡ lỗi; không chứa mã hay dữ liệu trích từ firmware hãng |

Cảm ơn các tác giả và cộng đồng người dùng Metalio Việt Nam.

## English Summary

Open-source ESP-IDF v6.1 firmware for the **Metalio E-Ink 4 Plus** e-reader (ESP32-S31, 16 MB Flash, 16 MB PSRAM, 4.7" 1216×684 parallel E-Ink panel `E0470A14-AF`).

- **Features:** Touch + button tile UI, EPUB/TXT chapter-streaming reader with custom `/sdcard/Fonts` TTF/OTF support, offline Vietnamese/English neural TTS (`vtts`), USB Mass Storage, Wi-Fi/SoftAP web book manager & folder sync, Web Portal push client, OneDrive one-way mirror, and rollback-safe OTA.
- **Build:** `. <esp-idf>/export.sh && cd work-gd2/tiles_skel && idf.py --preview -B build build`
- **Flash:** Erase `otadata` (`0xf000`, `0x2000`) when flashing to `ota_0` (`0x20000`); see commands above.
- **Licenses:** Application code is **MIT**; bundled components retain their original licenses (**EPDiy** is **LGPL-3.0-or-later**, **vtts** is **Apache-2.0**, **cJSON** is **MIT**). See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- **Acknowledgements:** built on FreeInk SDK, CrossPoint Reader, eFlower, EchoPoint, vtts, kiikoread (Apache-2.0 parts), EPDiy, CrossMux, CloudZao/TaoRone/inkdesk; ideas only from tenor, dpReader, mogo-e4p, kimiko-e4p, DuoReader, KOReader. Full list above.
