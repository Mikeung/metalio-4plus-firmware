// webfile.h — May chu web chep sach qua WiFi (GĐ5-B).
//
// Nguoi dung bat TAY o trang Truyen file -> "Truyen qua WiFi" khi
// WiFi dang CONNECTED: esp_http_server chay tren may o cong 8080,
// trinh duyet trong mang LAN mo http://<IP-may>:8080 de:
//   GET  /        trang chinh: ten may + phien ban firmware, form
//                 tai len 1 file .epub/.txt, danh sach sach + nut xoa;
//   POST /upload  multipart/form-data, ghi theo luong vao
//                 /sdcard/Books/<ten>.part, xong moi doi ten that —
//                 upload do dang ma mat mang thi file .part bi xoa,
//                 khong de sach hong trong thu vien;
//   POST /delete  xoa 1 cuon (ten file trong than urlencoded).
// Bao ve toi thieu: chi chay khi nguoi dung bat tay; tu dung khi
// WiFi mat (main goi webfile_stop trong su kien WiFi OFF — thang
// idle WiFi GĐ4 se dan toi viec nay) hoac nguoi dung tat tay.
// Moi request deu log method/path/kich thuoc/ket qua (KHONG log
// noi dung file). Upload/delete xong dat co "library dirty" — main
// loop poll webfile_take_library_dirty() de quet lai thu vien.
//
// GĐ 6.18/6.19: may chu con chay tren SoftAP cua chinh may
// (phonelink.c — che do "Ket noi voi dien thoai", khong can LAN)
// va co them dong bo thu muc:
//   POST /sync/plan  than JSON {"files":[{name,size,sha256}]} cua
//                    phia dien thoai -> ke hoach doi chieu
//                    {files:[{name,status}], device_only:[...]}
//                    (chi doc, khong sua sach; hash phia may co
//                    cache tren the de khong bam lai toan bo).
// Trang chinh co muc "Dong bo thu muc" chay bang JS tren trinh
// duyet dien thoai: chon nhieu file -> tinh SHA-256 -> doi chieu
// -> nguoi dung chon tung file/nhom -> bam Thuc hien moi day/xoa.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WEBFILE_PORT 8080

/* Bat may chu. Loi: ESP_ERR_INVALID_STATE neu WiFi chua CONNECTED,
 * the SD chua mount, hoac may chu dang chay. Ly do loi doc duoc
 * qua webfile_last_error(). */
esp_err_t webfile_start(void);

/* Dung may chu (idempotent, goi duoc tu su kien mat WiFi). */
esp_err_t webfile_stop(void);

bool webfile_active(void);

/* Co quet lai thu vien: true mot lan sau moi upload/delete thanh
 * cong ke tu lan poll truoc. */
bool webfile_take_library_dirty(void);

/* Chuoi ly do loi gan nhat ("" neu chua co loi). */
const char *webfile_last_error(void);

/* Moc hoat dong HTTP gan nhat (esp_timer_get_time, us): khoi dong
 * may chu va moi request deu cap nhat. 0 = chua co hoat dong nao.
 * phonelink dung de tinh het han phien AP (30 phut khong request). */
int64_t webfile_last_activity_us(void);

/* Tu kiem tra duong ghi the sau HTTP (lenh serial 'W', chan doan
 * loi ghi SD — sd-idf.md): WTEST -> bat SoftAP + webfile -> tu
 * GET / -> WTEST -> tu POST /upload ~300 KB -> doi chieu file
 * tren the (size + tung byte) -> WTEST -> tat phien. Log tung
 * buoc voi tag "SDTEST". CHI chay trong task rieng (lau), khong
 * goi tu handler/main loop. */
void webfile_sd_selftest(void);

#ifdef __cplusplus
}
#endif
