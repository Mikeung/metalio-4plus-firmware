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
