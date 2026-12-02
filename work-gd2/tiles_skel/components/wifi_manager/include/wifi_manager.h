/*
 * wifi_manager — quan ly WiFi cho Metalio E-Ink 4 Plus (GD5-A: radio THAT).
 *
 * Tinh nang:
 *  - Radio esp_wifi STA that (esp_netif + default event loop): ket noi
 *    WPA2, reconnect co gioi han, log RSSI/IP khi co mang.
 *  - Danh sach mang (GĐ5-C lam lai): DUONG CHINH la danh sach mang
 *    DA LUU trong NVS (namespace "wifi", blob "netlist", toi da
 *    WIFI_MANAGER_MAX_NETWORKS mang, uu tien = noi thanh cong gan
 *    nhat truoc) — nguoi dung them/quen ngay tren may o trang WiFi.
 *    Cap khoa ssid/pass cu (GD5-A) duoc migrate thanh mang da luu
 *    dau tien khi chua co blob. File /sdcard/wifi.txt tren the chi
 *    con la DUONG PHU dev: mang tu file duoc thu SAU cac mang da
 *    luu, khong ghi de danh sach da luu. Mang noi thanh cong (ke ca
 *    tu file/quet) tu dong len dau danh sach da luu.
 *  - May trang thai OFF -> CONNECTING -> CONNECTED (+ su kien qua
 *    callback, kem ly do tat: tay / tu dong do idle / that bai).
 *  - Tu tat sau idle: moi tuong tac cua nguoi dung (lat trang, cham,
 *    bam nut) deu phai goi wifi_manager_notify_interaction(); het
 *    WIFI_MANAGER_DEFAULT_IDLE_MS (mac dinh 3 phut, muc 6.2 cua ke
 *    hoach) ma khong co tuong tac thi tu ngat radio that. Moc idle
 *    doi duoc trong Cai dat (wifi_manager_set_idle_timeout_ms).
 *    NGOAI LE: khi mot dich vu mang dang chay (may chu webfile),
 *    wifi_manager_set_idle_hold(true) TREO timer nay vo thoi han —
 *    day la co che tu tat THAT SU ngat radio nen "giu radio" phai
 *    tac dong vao day, khong chi vao thang idle cua powerman (bai
 *    hoc 28/11: fix3 chi giu duoc moc cua powerman, timer ben trong
 *    wifi_manager van dem nguoc tren trang WiFi va van ngat radio
 *    giua phien truyen).
 *  - Che do ngu cua driver (power save): moi phien STA deu chay
 *    WIFI_PS_NONE (dat ngay sau esp_wifi_start trong radio_start).
 *    Mac dinh IDF la WIFI_PS_MIN_MODEM — tren may that 28/11 che do
 *    do lam chet duong du lieu sau khi noi mang (log ngap
 *    "wifi: m f null", ping mat 50-100%, HTTP khong vao duoc du van
 *    CONNECTED). May doc sach dung theo phien ngan + phan lon thoi
 *    gian radio tat han, loi tiet kiem pin cua modem-sleep khong
 *    dang ke so voi rui ro chet link; radio tat (disconnect/stop)
 *    thi khong con tieu thu nen khong can "tra lai" PS cu.
 *  - Quet mang (wifi_manager_scan): radio chua bat thi bat tam de
 *    quet roi tat lai; dang CONNECTED thi quet truc tiep.
 *  - Mat khau KHONG bao gio duoc log ra serial.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 3 phut — thang idle WiFi theo muc 6.2 cua KE-HOACH-DU-AN.md. */
#define WIFI_MANAGER_DEFAULT_IDLE_MS  (3 * 60 * 1000)
#define WIFI_MANAGER_IDLE_MIN_MS      5000
#define WIFI_MANAGER_IDLE_MAX_MS      (60 * 60 * 1000)

#define WIFI_MANAGER_SSID_MAX_LEN 32
#define WIFI_MANAGER_PASS_MAX_LEN 64
#define WIFI_MANAGER_MAX_NETWORKS 8
#define WIFI_MANAGER_MAX_SCAN     16

typedef enum {
    WIFI_MGR_STATE_OFF = 0,
    WIFI_MGR_STATE_CONNECTING,
    WIFI_MGR_STATE_CONNECTED,
    /* Radio dang bat nhung chua noi mang (bat bang power_on). Them
     * CUOI enum de khong doi gia tri cac trang thai cu. */
    WIFI_MGR_STATE_ON,
} wifi_mgr_state_t;

typedef enum {
    WIFI_MGR_OFF_MANUAL = 0,   /* nguoi dung tu tat */
    WIFI_MGR_OFF_AUTO_IDLE,    /* het thoi gian idle */
    WIFI_MGR_OFF_FAILED,       /* khong noi duoc mang nao */
} wifi_mgr_off_reason_t;

/* Goi moi khi trang thai doi; reason chi co nghia khi state == OFF. */
typedef void (*wifi_mgr_event_cb_t)(wifi_mgr_state_t state, wifi_mgr_off_reason_t reason);

typedef struct {
    uint32_t idle_timeout_ms;  /* 0 = dung mac dinh 3 phut */
    wifi_mgr_event_cb_t event_cb;
} wifi_manager_config_t;

/* Mot mang tim thay khi quet. */
typedef struct {
    char ssid[WIFI_MANAGER_SSID_MAX_LEN + 1];
    int rssi;        /* dBm (so am) */
    bool open;       /* true = mang khong dat mat khau */
} wifi_mgr_ap_t;

/* Khoi tao: doc cau hinh NVS, tao timer idle. nvs_flash_init() goi truoc.
 * Radio CHUA bat o buoc nay (chi bat khi nguoi dung yeu cau). */
esp_err_t wifi_manager_init(const wifi_manager_config_t *cfg);

/*
 * Nap mang PHU (dev) tu file cau hinh tren the (wifi.txt): cac cap
 * dong (SSID, mat khau) lien tiep; dong trong va dong bat dau bang
 * '#' bi bo qua. Mang file chi duoc thu sau mang da luu khi
 * wifi_manager_connect(); khong thay doi danh sach da luu. File
 * khong ton tai -> ESP_ERR_NOT_FOUND; 0 mang hop le -> giu nguyen.
 */
esp_err_t wifi_manager_load_networks_file(const char *path);
/* Danh sach THU KET NOI hieu luc (da luu + phu, hoac 1 mang khi
 * connect_saved/connect_new). */
int wifi_manager_network_count(void);
/* SSID cua mang thu idx trong danh sach thu (NULL neu ngoai khoang). */
const char *wifi_manager_network_ssid(int idx);

/* Luu thong tin mang vao NVS (ssid rong = xoa thong tin). Danh sach
 * da luu se chi con dung mang nay (duong tuong thich nguoc). */
esp_err_t wifi_manager_set_credentials(const char *ssid, const char *password);
bool wifi_manager_has_credentials(void);
void wifi_manager_get_ssid(char *out, size_t out_size);

/* --- Danh sach mang DA LUU (duong chinh, GĐ5-C) --- */
int wifi_manager_saved_count(void);
const char *wifi_manager_saved_ssid(int idx);
bool wifi_manager_saved_has_password(int idx);
/* Them/cap nhat mang da luu: trung SSID thi cap nhat mat khau va
 * dua len dau; chua co thi chen dau (day mang cuoi neu da du 8). */
esp_err_t wifi_manager_add_network(const char *ssid, const char *password);
/* Quen mot mang da luu (ESP_ERR_NOT_FOUND neu khong co). */
esp_err_t wifi_manager_remove_network(const char *ssid);
/* Noi ngay mot mang da luu (chi thu dung mang do). */
esp_err_t wifi_manager_connect_saved(int idx);
/* Noi thu mot mang MOI chua luu: thanh cong thi tu dong luu (qua
 * co che dua len dau danh sach khi GOT_IP); that bai thi khong luu. */
esp_err_t wifi_manager_connect_new(const char *ssid, const char *password);

/* Bat WiFi theo yeu cau (tile WiFi / dong bo / OTA): thu lan luot
 * cac mang theo thu tu uu tien (da luu truoc — mang noi thanh cong
 * gan nhat dung dau — roi den mang phu wifi.txt), moi mang retry
 * toi da 3 lan. */
/* Bat radio WiFi ma KHONG noi mang (trang thai ON) — cong tac nguon
 * that cho trang WiFi; noi mang la buoc rieng (connect/scan). */
esp_err_t wifi_manager_power_on(void);

esp_err_t wifi_manager_connect(void);

/* Tat WiFi ngay (tay): ngat + dung radio that. */
esp_err_t wifi_manager_disconnect(void);

/* Reset bo dem idle — goi tu MOI nguon tuong tac cua nguoi dung. */
void wifi_manager_notify_interaction(void);

/*
 * Giu timer idle o trang thai treo: hold=true thi timer tu tat bi
 * huy va wifi_mgr_idle_fired khong ngat radio du co chay toi (dich
 * vu mang dang chay — may chu webfile/portal). hold=false thi dem
 * lai TRON cua so idle tu thoi diem tha (nhu mot tuong tac moi),
 * tranh tha giu la ban ngay vi moc tuong tac cu da qua han.
 * Trong luc giu, wifi_manager_idle_remaining_ms() tra ve tron
 * idle_timeout (dem nguoc tren trang WiFi dung yen thay vi dem
 * toi mot cai chet khong bao gio xay ra). Idempotent: goi lap lai
 * cung gia tri khong lam gi them.
 */
void wifi_manager_set_idle_hold(bool hold);

/* Doi moc idle (Cai dat), tu luu NVS va ap dung ngay neu dang ket noi. */
esp_err_t wifi_manager_set_idle_timeout_ms(uint32_t ms);
uint32_t wifi_manager_get_idle_timeout_ms(void);

wifi_mgr_state_t wifi_manager_get_state(void);

/* Thoi gian idle con lai truoc khi tu tat (ms); 0 neu khong o CONNECTED. */
uint32_t wifi_manager_idle_remaining_ms(void);

/* Trang thai ket noi hien tai (chi co nghia khi CONNECTED). */
bool wifi_manager_get_ip(char *out, size_t out_size); /* false neu chua co IP */
int wifi_manager_get_rssi(void);                      /* dBm; 0 neu chua noi */
const char *wifi_manager_connected_ssid(void);        /* "" neu chua noi */

/*
 * Quet cac mang xung quanh (blocking, thuong 1-3 giay). out chua toi
 * da max ket qua, *found nhan so mang ghi duoc. Radio dang tat thi
 * ham tu bat tam (che do STA, khong ket noi) roi tat lai sau khi
 * quet; dang CONNECTING thi tra ESP_ERR_INVALID_STATE.
 */
esp_err_t wifi_manager_scan(wifi_mgr_ap_t *out, size_t max, size_t *found);

/* --- Che do SoftAP (GD 6.18: ket noi voi dien thoai) ---
 * May phat mang WiFi rieng de dien thoai bat vao va quan ly sach
 * qua webfile (mo hinh CrossPoint/Xteink). AP va STA KHONG chay
 * cung luc trong thiet ke nay: ap_start() se tat phien STA dang
 * chay (neu co) truoc khi len AP; ap_stop() tat AP va WiFi quay ve
 * trang thai TAT — khong tu noi lai STA (hanh vi co chu dich,
 * nguoi dung tu bat lai o tile WiFi).
 * Trang thai STA (wifi_manager_get_state) giu nguyen OFF trong
 * suot phien AP; trang thai AP theo doi rieng qua cac ham duoi. */
/* Bat SoftAP: ssid toi da 32 ky tu; password 8..63 ky tu = WPA2,
 * password rong/NULL = mang mo. Loi ESP_ERR_INVALID_STATE neu AP
 * dang chay. */
esp_err_t wifi_manager_ap_start(const char *ssid, const char *password);
/* Tat SoftAP (idempotent). */
esp_err_t wifi_manager_ap_stop(void);
bool wifi_manager_ap_is_on(void);
const char *wifi_manager_ap_ssid(void);            /* "" neu AP tat */
bool wifi_manager_ap_get_ip(char *out, size_t out_size); /* IP cua AP
    (mac dinh 192.168.4.1); false neu AP tat */
int wifi_manager_ap_station_count(void);           /* so thiet bi dang noi vao AP */

#ifdef __cplusplus
}
#endif
