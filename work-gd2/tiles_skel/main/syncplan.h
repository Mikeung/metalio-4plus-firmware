// syncplan.h — Logic doi chieu ke hoach dong bo thu muc (GD 6.19).
//
// Ham THUAN C, khong phu thuoc ESP-IDF / he dieu hanh: nhan danh
// sach file phia dien thoai (ten + dung luong + SHA-256 hex) va
// danh sach sach tren may (cung dang), tra trang thai cho tung
// file phia dien thoai + danh sach file chi co tren may.
//
// Quy tac khop:
//   - Khop theo TEN, khong phan biet hoa thuong (he file FAT tren
//     the khong phan biet hoa thuong; hai ten chi khac hoa thuong
//     khong the cung ton tai tren the).
//   - Ca hai co hash: hash bang nhau (hex, khong phan biet hoa
//     thuong) -> SAME — ke ca dung luong ghi khac nhau (hash la
//     trong tai cuoi; day la ca "size khac, hash giong" trong bo
//     host test); hash khac -> DIFFERENT.
//   - Thieu hash o mot trong hai phia (chuoi rong / NULL): lui ve
//     so dung luong — bang nhau -> SAME, khac -> DIFFERENT.
//   - File dien thoai khong co ten trung tren may -> NEW.
//   - File tren may khong duoc file dien thoai nao khop ->
//     device_only (tra qua chi so trong danh sach may).
// Ten trung lap trong danh sach dien thoai: moi muc deu doi chieu
// doc lap voi cung mot ban ghi tren may (khong "tieu thu" ban ghi).
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;    /* ten file (da lam sach o phia goi) */
    uint32_t size;       /* dung luong byte */
    const char *sha256;  /* hex 64 ky tu; NULL/chuoi rong = khong co */
} syncplan_entry_t;

typedef enum {
    SYNCPLAN_NEW = 0,   /* chi co o dien thoai */
    SYNCPLAN_SAME,      /* ca hai, noi dung giong nhau */
    SYNCPLAN_DIFFERENT, /* ca hai, noi dung khac nhau */
} syncplan_status_t;

/*
 * Doi chieu hai danh sach.
 *   phone / n_phone: danh sach phia dien thoai.
 *   device / n_device: danh sach tren may (ten phai la duy nhat
 *     theo nghia khong phan biet hoa thuong — phia goi tu dedupe).
 *   out_status: mang n_phone trang thai (bo nho cua phia goi).
 *   out_device_only / out_device_only_cap: mang chi so (vao danh
 *     sach device) cac file chi co tren may; neu tran mang thi
 *     *out_device_only_count van bao TONG so that (lon hon cap) de
 *     phia goi biet bi cat.
 *   out_device_only_count: nhan tong so file device_only.
 * Tra 0 khi thanh cong, -1 khi tham so sai (NULL bat buoc, so am).
 */
int syncplan_compare(const syncplan_entry_t *phone, int n_phone,
                     const syncplan_entry_t *device, int n_device,
                     syncplan_status_t *out_status,
                     int *out_device_only, int out_device_only_cap,
                     int *out_device_only_count);

/* Chuoi ngan cho trang thai (log/UI): "new" / "same" / "different". */
const char *syncplan_status_str(syncplan_status_t st);

#ifdef __cplusplus
}
#endif
