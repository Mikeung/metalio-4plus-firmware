/*
 * panel_power.h — Dieu khien nguon panel Metalio E-Ink 4 Plus:
 * expander TCA9555 @0x20 + PMIC TPS65185 @0x68.
 *
 * Trinh tu power-on/off khoi phuc tu firmware stock (PANEL-DESIGN.md
 * muc 3 + muc 6). Ranh gioi an toan cung:
 *   - VCOM co dinh 1200 mV (gia tri stock) — moi yeu cau khac bi kep ve 1200.
 *   - Khong ghi bat ky thanh ghi OTP nao cua TPS65185.
 *   - Rail khong bat qua PANEL_RAIL_MAX_ON_MS; moi loi giua chung deu
 *     di qua panel_power_off() truoc khi tra loi.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* VCOM co dinh theo stock — khong thay doi o cac test dau. */
#define PANEL_VCOM_MV_FIXED 1200
/* Tong thoi gian rail bat toi da cho mot lan test. */
#define PANEL_RAIL_MAX_ON_MS 60000

/* Gan bus I2C da khoi tao (SDA=GPIO0, SCL=GPIO1, 100 kHz). Goi 1 lan. */
esp_err_t panel_power_bind(i2c_master_bus_handle_t bus);

/* Doc + log toan bo thanh ghi TCA9555 (chan doan, khong ghi). */
esp_err_t panel_expander_dump(const char *label);

/* Bat/tat khuech dai loa ngoai tren TCA9555 P0.4 (active-high, dung mutex
 * chung voi cac thao tac Port 0 khac de khong xung dot khi lat trang). */
esp_err_t panel_expander_set_amp(bool on);

/*
 * Chuan bi expander (giai doan A / buoc prepare cua stock):
 *   - chot OutputPort0: P0 (VCOM_CTRL) = 0, P1 (PWRUP) = 0, P2 (WAKEUP) = 1
 *     TRUOC khi doi config (tranh xung la tren cac duong dieu khien);
 *   - sau do moi cau hinh P0/P1/P2 thanh output (doc-sua-ghi, cac chan
 *     con lai giu nguyen).
 * Sau buoc nay TPS65185 thuc day va tra loi I2C tai 0x68 (cho 50 ms).
 */
esp_err_t panel_expander_prepare(void);

/*
 * Doc cac thanh ghi nhan dang/trang thai cua TPS (0x0E / 0x0F / 0x10) va
 * log doi chieu — CHI DOC. Gia dinh WAKEUP dang cao (sau prepare).
 * Tra ve ESP_OK neu doc duoc ca 3 thanh ghi.
 */
esp_err_t panel_tps_probe_id(void);

/*
 * Power-on panel theo dung trinh tu stock (PANEL-DESIGN muc 6):
 *   prepare (WAKEUP=1, PWRUP=0, VCOM_CTRL=0, cho 50 ms) -> doc REVID
 *   (P5, lan panel-fix: thu toi da 3 lan, cach 10 ms) ->
 *   UPSEQ0=0xE4, UPSEQ1=0x55 -> nang PWRUP + VCOM_CTRL cung luc ->
 *   cho PWR_GOOD (expander P7) -> ENABLE=0x3F ->
 *   ghi VCOM (VCOM2 truoc VCOM1) SAU ENABLE -> cho PG (0x0F & 0xFA)==0xFA.
 * Co trang thai: dang ON thi tra ESP_OK ngay. Loi o bat ky buoc nao ->
 * tu dong panel_power_off() roi tra ma loi.
 * P5: o lan power-on DAU TIEN sau khi thuc (ngu sau qua ext1, hoac
 * khoi phuc rail P1), doc them INT1/INT2 cua TPS (doc = xoa loi latch
 * trong TPS) + dump expander de phat hien POR som — chi chan doan.
 */
esp_err_t panel_power_on(void);

/*
 * Power-off theo trinh tu nguoc an toan: ep XOE/MODE xuong 0 bang GPIO
 * truc tiep + cho >= 12 us (P3, lan panel-fix — panel E0470A14-AF yeu
 * cau XOE thap truoc khi cat rail), ha VCOM_CTRL + PWRUP, sau do ha
 * WAKEUP (TPS ve sleep). Idempotent — goi khi dang OFF van an toan
 * (van co gang dua cac chan ve muc thap).
 */
esp_err_t panel_power_off(void);

/*
 * P1 (lan panel-fix, doi chieu dpReader muc #11): cat not hai rail
 * logic cua panel cho TOAN BO thoi gian tat man hinh/ngu:
 *   SCR_EN (expander P0.5) -> 0 TRUOC, VOUT (P1.4) -> 0 SAU.
 * Ban cu chi tat rail HV cua TPS (VCOM_CTRL/PWRUP/WAKEUP) nen panel
 * o trang thai nua cap dien (logic con, HV tat) suot thoi gian off —
 * khac biet duy nhat bao phu ca hai vu latch 28/11 + 30/11.
 * Goi sau present man hinh ngu (main) va trong duong vao ngu sau
 * (powerman). Idempotent: dang cat roi thi ghi lai cung gia tri.
 */
esp_err_t panel_power_sleep_cut_rails(void);

/*
 * P1 (khoi phuc): nang VOUT (P1.4) -> 1 TRUOC, SCR_EN (P0.5) -> 1
 * SAU — dung thu tu nguoc cua luc cat. Goi tu powerman khi may
 * chuyen ve AWAKE, TRUOC present ve lai trang. Khong lam gi neu
 * rail chua bi cat trong boot nay (sau ngu sau, boot moi tu khoi
 * phuc qua panel_expander_prepare: CFG1 ghi truoc CFG0 nen tren
 * chan that VOUT len truoc SCR_EN). Dong thoi dat co chan doan P5
 * cho lan power_on ke tiep.
 */
esp_err_t panel_power_sleep_restore_rails(void);

/*
 * P2 (lan panel-fix, doi chieu dpReader muc #12): dua expander ve
 * trang thai ngu XAC DINH truoc esp_deep_sleep_start():
 *   OUT0 = OUT0 & 0x38 (giu bits 3..5 — SCR_EN theo P1; zero cac bit
 *        dieu khien TPS), CFG0 = 0x00 (ca port 0 thanh output);
 *   OUT1 = (OUT1 & 0x14) | 0x83 (giu reset touch + VOUT theo P1,
 *        latch P1.0/P1.1/P1.7 = 1), CFG1 = 0x00;
 *   doc InputPort0/1 xa INT treo;
 *   CFG1 = 0x80 (chi P1.7 = phim POWER con la input — duong ext1
 *        GPIO2 van song; VOL+/- thanh output nen khong danh thuc
 *        tu ngu sau duoc nua, giong co che tham chieu).
 * Sau boot, panel_expander_prepare() khoi phuc cau hinh chuan.
 */
esp_err_t panel_expander_sleep_prepare(void);

/*
 * Chan doan 28/11 (panel dong bang sau ngu sau): doc THO cac thanh
 * ghi TPS65185 (0x01 ENABLE, 0x03 VCOM1, 0x04 VCOM2, 0x09 UPSEQ0,
 * 0x0A UPSEQ1, 0x0F PG, 0x10 REVID) + TCA9555 (IN0/OUT0/CFG0) va log
 * nguyen gia tri hex kem nhan. CHI DOC — khong ghi thanh ghi nao.
 * Gia dinh TPS dang thuc (rail ON / WAKEUP cao); neu TPS dang ngu
 * thi cac lan doc se loi va duoc log nhu loi.
 */
esp_err_t panel_power_diag_dump(const char *label);

/*
 * Hoi sinh TPS65185 (vong 2, 28/11): dump Q-A (doc INT1/INT2 = xoa
 * loi latch) -> cho xa dien 300 ms -> WAKEUP xuong 50 ms (SLEEP
 * reset) -> nang lai + dump Q-B. Khong bat rail; caller tu goi
 * panel_power_on() sau khi ham nay tra ESP_OK.
 */
esp_err_t panel_power_diag_recovery(void);

/* Trang thai rail hien tai. */
bool panel_power_is_on(void);

/* So ms rail da bat lien tuc (0 neu dang OFF) — phuc vu gioi han 60 s. */
uint32_t panel_power_rail_on_ms(void);

/*
 * Doc lai VCOM tu TPS (VCOM1/VCOM2, don vi 10 mV, 9 bit) -> mV.
 * Tra -1 neu doc loi. Chi co nghia khi TPS dang thuc.
 */
int panel_power_vcom_read_mv(void);

/*
 * Ghi VCOM vao TPS — chi khi dang ON. RANH GIOI AN TOAN: gia tri khac
 * 1200 mV bi kep ve 1200 kem log canh bao.
 */
esp_err_t panel_tps_set_vcom_mv(int mv);

#ifdef __cplusplus
}
#endif
