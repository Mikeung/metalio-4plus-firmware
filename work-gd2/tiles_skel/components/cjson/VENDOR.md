# cJSON — vendored

- **Phiên bản:** cJSON v1.7.18 (DaveGamble/cJSON, giấy phép MIT — xem `LICENSE`).
- **Nguồn:** https://github.com/DaveGamble/cJSON/releases/tag/v1.7.18 (`cJSON.c`, `cJSON.h`, `LICENSE` lấy nguyên văn từ tag).
- **sha256 khi vendor (26/11/2026):**
  - `cJSON.c`: `75c51de8fa40ac9d7a99319c6330719bd692eb81c0a869265f3d4c682533f9b9`
  - `cJSON.h`: `0578cc29132912edbc88f83207a8fc76e5db3db0605497e909a9384ef3cc474b`
- **Vì sao vendor:** ESP-IDF 6.1 đã bỏ component `json` khỏi cây nguồn (cJSON chuyển thành managed component trên registry). Vendor tại chỗ giữ build tái lập được offline, cùng phong cách với epdiy ở các project GĐ1. Không sửa một dòng nào của upstream.
