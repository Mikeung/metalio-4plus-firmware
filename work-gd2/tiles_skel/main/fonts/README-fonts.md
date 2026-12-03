# Font tiếng Việt nhúng — nguồn gốc và cách sinh lại

- **Font gốc:** DejaVu Sans và DejaVu Sans Bold (hệ font DejaVu, giấy phép tự
  do kiểu public-domain/BSD — được phép nhúng và phân phối lại kèm ghi nguồn).
  Lấy từ bản cài hệ thống: `/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf`,
  `DejaVuSans-Bold.ttf`.
- **Công cụ chuyển đổi:** `scripts/fontconvert.py` của chính epdiy (component
  `components/epdiy/`), chạy bằng Python trong venv của dự án
  (`~/workspace/metalio-fw/venv`, cần gói `freetype-py`).
- **Tập ký tự (tham số `--string`):** ASCII 0x20–0x7E, Latin-1 0xA0–0xFF,
  Ăă Đđ Ĩĩ Ũũ Ơơ Ưư, khối Latin Extended Additional U+1EA0–U+1EF9 (đủ tổ
  hợp dấu tiếng Việt), và – — ' ' " " … ← → −. Tổng 303 ký tự/font.
  (Ĩĩ U+0128/U+0129 và Ũũ U+0168/U+0169 bổ sung ở đợt 30/11 — trước đó
  sót nên các ký tự này hiện '?' cả ở UI lẫn khi dựng font TTF.)
- **Cỡ (tham số size):** fontconvert đặt 150 DPI nên cỡ thực ≈ size × 2,08:
  `vi_bold_21` (ascender 41 px), `vi_bold_17` (33 px), `vi_regular_14` (28 px).
  Dữ liệu bitmap 4-bit, `compressed = 0`, đúng định dạng `EpdFont` của epdiy.
- **Ghi chú về font của CrossPoint:** cây `crosspoint-reader/` có sẵn font
  Noto Sans/Ubuntu đóng gói trong định dạng `EpdFontData` RIÊNG của
  CrossPoint (2-bit, nén, có kerning/ligature, cần renderer C++ của họ) —
  không tương thích trực tiếp với định dạng epdiy nên vòng này không dùng;
  phương án DejaVu + fontconvert của epdiy cho cùng một kết quả hiển thị
  tiếng Việt mà giữ đúng một định dạng font duy nhất của dự án.

## Font thêm 03/12/2026 (kiểu màn chính mới)

Sinh bằng `gen_more.sh` (cùng fontconvert, cùng tập ký tự `src/charset.txt`):

| Biến | Font gốc | Giấy phép |
|---|---|---|
| `vi_serif_bold_21`, `vi_serif_14` | DejaVu Serif Bold / Serif 2.37 | DejaVu (`src/LICENSE-DejaVu.txt`) |
| `vi_mono_14`, `vi_mono_bold_17` | IBM Plex Mono Regular / Bold 1.1.0 (woff) | SIL OFL 1.1 (`src/LICENSE-IBMPlex.txt`) |
| `vi_digits_80` | DejaVu Sans Bold, chỉ ` 0123456789:` | DejaVu |
| `vi_mast_34` | DejaVu Serif Bold, chỉ chữ của "Nhật Báo Sách" | DejaVu |

DejaVu Sans Mono không dùng: thiếu 46 chữ có dấu (ả, ấ, ể, ỏ…).
