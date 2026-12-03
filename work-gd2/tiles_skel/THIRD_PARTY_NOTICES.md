# Third-Party Notices — tiles_skel (firmware Metalio 4 Plus)

Code của dự án tự viết (main/*.c, *.h của dự án). Các thành phần bên
thứ ba dưới đây được DÙNG LẠI qua thư viện/ROM của ESP-IDF hoặc được
tham chiếu; mã nguồn bên thứ ba chép vào cây này là stb_truetype và các bộ icon (ghi riêng
ngay dưới đây).

## stb_truetype v1.26 (vendor vào main/stb_truetype.h)

- Dùng qua: `main/stb_truetype.h` + TU hiện thực `main/stb_impl.c` —
  rasterize glyph cho font TTF/OTF tự do từ thư mục Fonts trên thẻ SD
  (module `ttf_font.c` của dự án).
- Bản quyền: Sean Barrett / RAD Game Tools (2009–2021). Giấy phép:
  **public domain** (hoặc MIT theo lựa chọn của người dùng — khối
  license ở cuối file header). File được lấy nguyên văn (md5
  ce249f3568483dc93a2ea05acc06ac5f) từ bản vendor trong dự án
  CrossPoint Reader (MIT) tại
  `freeink-sdk/libs/font/FreeInkFont/third_party/stb/`.
- Lưu ý bảo mật (theo chính header gốc): stb_truetype không kiểm tra
  biên offset trong file font. Dự án bọc thêm lớp kiểm chứng riêng
  trong `ttf_font.c` (trần kích thước file 4 MB, InitFont, rasterize
  thử glyph tiếng Việt nền tảng) và font ở đây là file người dùng tự
  chép vào thẻ của chính họ.

## Phosphor Icons — @phosphor-icons/core 2.1.1 (MIT)

- https://github.com/phosphor-icons/core — MIT, (c) 2023 Phosphor Icons.
  Toàn văn giấy phép: `tools/icons/phosphor/LICENSE`.
- SVG gốc (kiểu Bold và Fill) ở `tools/icons/phosphor/`;
  `tools/icons/gen_icons.py` dựng thành ảnh 4 bit trong
  `main/icons_gen.c` (thanh đáy + icon sách thay bìa).

## Bộ icon theo kiểu giao diện (03/12/2026)

Mỗi kiểu màn chính dùng một bộ; SVG gốc + LICENSE nguyên văn ở
`tools/icons/<bộ>/`, danh sách và nguồn ở `tools/icons/packs.py`,
dựng thành ảnh 4 bit trong `main/icons_gen.c`.

- Lucide 1.86.0 — ISC, (c) Lucide Icons and Contributors. `tools/icons/lucide/`
- Material Symbols (Rounded, Sharp) 0.49.0 — Apache-2.0, Google.
  `tools/icons/matround/`, `tools/icons/matsharp/`
- pixelarticons 2.4.2 — MIT, (c) 2019 Gerrit Halfmann. `tools/icons/pixel/`
- Iconoir 7.12.2 — MIT, (c) 2021 Luca Burgio. `tools/icons/iconoir/`
- Bootstrap Icons 1.13.2 — MIT, (c) The Bootstrap Authors. `tools/icons/bootstrap/`
- Carbon Icons 11.93.0 — Apache-2.0, (c) IBM. `tools/icons/carbon/`
- Tabler Icons 3.55.0 — MIT, (c) Paweł Kuna. `tools/icons/tabler/`
- Heroicons 2.2.0 — MIT, (c) Tailwind Labs, Inc. `tools/icons/hero/`
- Remix Icon KHÔNG dùng: từ 01/2026 đổi sang giấy phép riêng cấm phát
  lại thành bộ icon.

## Phông chữ màn chính kiểu hub (03/12/2026)

Dựng thành bitmap 4 bit trong `main/fonts/vi_*.h` bằng
`main/fonts/gen_more.sh`; file gốc + giấy phép nguyên văn ở `main/fonts/src/`.

- DejaVu Sans Bold, DejaVu Serif, DejaVu Serif Bold — giấy phép DejaVu
  (Bitstream Vera + public domain). `main/fonts/src/LICENSE-DejaVu.txt`
- IBM Plex Mono (Regular, Bold) — SIL Open Font License 1.1, (c) 2017 IBM
  Corp. `main/fonts/src/LICENSE-IBMPlex.txt`

## miniz / tinfl (trong ROM ESP32-S31)

- Dùng qua: `components/esp_rom/include/miniz.h` của ESP-IDF —
  `tinfl_decompress()` / `tinfl_decompress_mem_to_mem` để giải nén
  DEFLATE (member ZIP của EPUB) và zlib (IDAT của PNG).
- Bản quyền: miniz — Copyright (c) 2013-2014 RAD Game Tools và
  Valve Software; Copyright (c) 2010-2014 Rich Geldreich. Giấy phép
  MIT (xem khối license ở đầu `miniz.h` trong ESP-IDF). Header đóng
  gói của Espressif mang SPDX-License-Identifier: Apache-2.0.
- Symbol ROM ESP32-S31: `components/esp_rom/esp32s31/ld/esp32s31.rom.ld`
  (tinfl_decompress = 0x2f800100, ...).

## TJpgDec (trong ROM ESP32-S31)

- Dùng qua: `components/esp_rom/esp32s31/include/esp32s31/rom/tjpgd.h`
  — `jd_prepare` / `jd_decomp` để giải mã ảnh bìa JPEG.
  `ESP_ROM_HAS_JPEG_DECODE (1)` trong `esp_rom_caps.h` của S31.
- Bản quyền: ChaN, 2012 (Elm-Chan). Điều khoản tự do kiểu BSD:
  được dùng/sửa/phân phối lại kèm giữ thông báo bản quyền; phần mềm
  cung cấp "AS IS" (xem đầu file `rom/tjpgd.h`).

## ESP-IDF (v6.1)

- Khung + driver + component epdiy đã vá của dự án. Giấy phép
  Apache-2.0 (Espressif Systems).

## CrossPoint Reader (tham khảo cấu trúc — KHÔNG chép code)

- https://github.com/crosspoint-reader/crosspoint-reader — MIT.
- Vòng GĐ3-B1 chỉ tham khảo cấu trúc tổ chức EPUB (OPF/spine/NCX)
  và ý tưởng dither Bayer; toàn bộ code EPUB của dự án được viết
  mới trên API ROM của ESP-IDF như ghi ở trên.

## KHÔNG sử dụng

- dpReader / kiikoread (giấy phép Personal-Study) — không dùng,
  không tham chiếu code.
