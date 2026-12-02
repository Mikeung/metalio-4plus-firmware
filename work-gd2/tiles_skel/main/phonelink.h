// phonelink.h — Che do "Ket noi voi dien thoai" (quyet dinh 6.18,
// mo hinh CrossPoint/Xteink): may phat SoftAP rieng, dien thoai
// bat vao va quan ly sach qua may chu webfile chay tren AP do
// (http://192.168.4.1:8080). Khong can internet, khong can VPS,
// khong can cung mang WiFi nha.
//
// Thong tin phat:
//   - SSID "Metalio-XXXX": XXXX = 4 ky tu cuoi cua ma may
//     (device_code(), vd MTL-542D-7HPC -> "Metalio-7HPC").
//   - Mat khau WPA2 8 ky tu: sinh TAT DINH tu MAC cua may (hash
//     FNV-1a 64-bit cua 6 byte MAC -> 8 ky tu Crockford) — moi may
//     mot mat khau rieng, khong doan duoc neu khong biet MAC, va
//     HIEN tren man hinh trang Ket noi de nguoi dung go tren dien
//     thoai. Mat khau khong ghi log (chi SSID + IP duoc log).
//
// Chinh sach phien (da chot trong bao cao vong nay):
//   - Khi AP bat: radio song doc lap voi thang idle WiFi STA
//     (wifi_manager khong tu tat AP). Man hinh van tat/khoa theo
//     thang powerman nhu binh thuong, nhung main KHONG vao ngu
//     sau khi phien AP dang chay (powerman khong biet AP).
//   - Moi request HTTP (webfile ghi moc hoat dong) gia han phien;
//     qua PHONELINK_SESSION_IDLE_MS (30 phut) khong co request nao
//     thi phonelink_poll() tu tat phien (dung webfile + tat AP).
//   - Tat tay o trang Ket noi: dung webfile, tat AP, WiFi ve
//     trang thai TAT (khong tu noi lai STA).
#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 30 phut khong request HTTP -> tu dong tat phien AP. */
#define PHONELINK_SESSION_IDLE_MS (30 * 60 * 1000)

/* Bat phien: dung webfile dang chay tren STA (neu co) -> phat AP
 * -> khoi dong webfile tren AP. Loi thi rollback ve tat han va
 * ly do doc duoc qua phonelink_last_error(). */
esp_err_t phonelink_start(void);

/* Tat phien (idempotent): dung webfile + tat AP. */
esp_err_t phonelink_stop(void);

bool phonelink_is_active(void);

/* Goi moi vong lap chinh: kiem tra het han phien + so thiet bi
 * noi vao AP thay doi. Tra true khi trang Ket noi (neu dang mo)
 * can ve lai. */
bool phonelink_poll(void);

const char *phonelink_ssid(void);     /* "" neu phien tat */
const char *phonelink_password(void); /* "" neu phien tat */
const char *phonelink_url(void);      /* "http://192.168.4.1:8080" */
int phonelink_station_count(void);
/* So giay con lai truoc khi phien tu tat vi khong co request;
 * -1 neu phien tat. */
int phonelink_session_remaining_s(void);
const char *phonelink_last_error(void);

#ifdef __cplusplus
}
#endif
