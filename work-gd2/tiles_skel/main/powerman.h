// powerman.h — Thang idle / điện năng GĐ4 (quyết định 6.2 đã chốt).
//
// Tính từ lần TƯƠNG TÁC cuối (chạm, nút, lật trang — main gọi
// powerman_notify_activity() cho mọi tương tác, kể cả tương tác bị
// khoá bỏ qua):
//   - screen_off_min (mặc định 3'): hiện màn hình ngủ rồi tắt điện
//     panel (backend display_epd tự tắt rail sau mỗi present — hình
//     ngủ ở lại trên e-ink);
//   - lock_min (mặc định 5'): KHOÁ — đang ở màn hình ngủ thì chạm/VOL
//     không đánh thức nữa, chỉ nút POWER (expander P17) hoặc nút
//     BOOT (GPIO61) mới đánh thức về đúng trang đang mở dở;
//   - deep_sleep_min (mặc định 10'): esp_deep_sleep. Nguồn wake:
//     ext1 trên GPIO2 (chân INT của expander TCA9555, active-low) —
//     GPIO61 KHÔNG dùng được vì ESP32-S31 chỉ có RTC IO ở GPIO0..7
//     (SOC_RTCIO_PIN_COUNT=8, soc_caps.h của IDF v6.1) nên ext0/ext1
//     không nhận GPIO61. Trước khi ngủ panel_expander_sleep_prepare
//     đặt Config1=0x80: chỉ P1.7 (POWER) là input, VOL± thành output
//     nên KHÔNG kéo INT — chỉ POWER đánh thức; boot-thẳng-sách
//     (GĐ3-B2) đưa về đúng trang. (02/12: ghi chú cũ nói VOL cũng
//     đánh thức là sai, làm tôi báo nhầm Mike.)
//   - wifi_off_min / bt_off_min (3' / 5'): mốc tự tắt radio — radio
//     thật ở GĐ5; vòng này powerman gọi wifi_manager (khung đã tích
//     hợp) + log "would-off" đúng mốc cho cả hai radio.
// 0 phút ở bất kỳ mốc nào = TẮT mốc đó (kể cả ngủ sâu — đã chốt cho
// phép ở vòng GĐ4). Mọi chuyển trạng thái đều log kèm số giây idle;
// khi đang idle, log mốc đếm ngược mỗi 30 s để phân xử từ xa bằng log.
//
// powerman chỉ làm LOGIC thời gian/trạng thái. Việc vẽ màn hình ngủ,
// lưu vị trí, tắt đèn/rail trước ngủ sâu do main thực thi khi poll()
// trả hành động — powerman_enter_deep_sleep() là bước cuối không quay
// lại (main gọi sau khi đã chuẩn bị xong).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "store.h"  // store_settings_t

typedef enum {
    PM_STATE_AWAKE = 0,   // đang dùng bình thường
    PM_STATE_SCREEN_OFF,  // đã hiện màn hình ngủ, chưa khoá
    PM_STATE_LOCKED,      // màn hình ngủ + khoá (chỉ POWER/BOOT mở)
} pm_state_t;

typedef enum {
    PM_ACT_NONE = 0,
    PM_ACT_SHOW_SLEEP,     // main: vẽ + present màn hình ngủ
    PM_ACT_DEEP_SLEEP,     // main: lưu vị trí, vẽ màn ngủ (nếu chưa),
                           // rồi gọi powerman_enter_deep_sleep()
} pm_action_t;

// Nạp settings + mốc thời gian bắt đầu tính idle = lúc gọi.
void powerman_init(const store_settings_t *settings);
// Áp settings mới (trang Cài đặt vừa đổi) — tính lại từ mốc tương
// tác cuối, không reset bộ đếm.
void powerman_set_settings(const store_settings_t *settings);

// Mọi tương tác của người dùng đều gọi hàm này. power_key = true khi
// tương tác là nút POWER (expander). Phím AI (GPIO61) KHÔNG mở khoá
// từ 02/12 — Mike: chỉ POWER mới mở máy.
// Trả true nếu tương tác này ĐÁNH THỨC máy (đang SCREEN_OFF/LOCKED
// -> về AWAKE): main phải vẽ lại trang hiện tại và KHÔNG xử lý tiếp
// tương tác đó như lệnh UI. Trả false: máy đang thức (tương tác xử
// lý bình thường) hoặc đang LOCKED mà không phải nút nguồn (bỏ qua).
bool powerman_notify_activity(bool power_key);

// Gọi mỗi vòng lặp sự kiện. Trả hành động main cần thực thi.
pm_action_t powerman_poll(void);

// Người dùng NHẤN NGẮN nút POWER khi đang thức: vào ngay trạng thái
// LOCKED (02/12: trước là SCREEN_OFF, chạm/nút nào cũng mở lại) (main
// sau đó gọi show_sleep_screen() như khi poll trả PM_ACT_SHOW_SLEEP;
// thang vẫn leo tiếp khoá/ngủ sâu từ mốc tương tác này, guard nguồn
// ngoài vẫn chặn ngủ sâu như thường). Chỉ có tác dụng khi đang
// AWAKE; trả true nếu đã chuyển trạng thái.
bool powerman_request_screen_off(void);

// Giữ radio (WiFi/BT) khỏi các mốc tự tắt của thang idle khi một
// phiên truyền file đang mở (main đặt theo webfile_active() || sync_busy
// mỗi vòng lặp). Người dùng đã chủ động bật máy chủ truyền file thì
// thang idle vật lý không được cắt WiFi giữa phiên. Hàm này còn
// CHUYỂN TIẾP tín hiệu giữ xuống wifi_manager_set_idle_hold() —
// timer idle bên trong wifi_manager mới là cơ chế thật sự ngắt
// radio, fix3 thiếu chuyển tiếp này nên giữ không ăn (28/11).
void powerman_set_radio_hold(bool hold);

// Giu dong ho idle (tat man / khoa / ngu sau / radio) trong luc tac
// vu dong bo hoac OTA nen dang chay (portal_busy / otaupd_busy /
// mirror_busy): moi vong lap giu moc hoat dong = now
// ma KHONG doi trang thai man hinh (man dang tat/khoa khong tu sang).
void powerman_set_transfer_hold(bool hold);

pm_state_t powerman_state(void);
bool powerman_asleep(void);  // state != AWAKE
uint32_t powerman_idle_seconds(void);

// Trạng thái BT (khung) để log would-off đúng thực tế: main đồng bộ
// từ ui_state mỗi lần vẽ trang chính. Mặc định tắt.
void powerman_set_bt_on(bool on);

// Nguon ngoai (cam USB/sac): main danh gia lai dinh ky (moi ~5 s
// trong vong chinh + moi lan ve trang thai) va dong bo vao day kem
// TOAN BO dau vao tho de log lam chung. Co nguon ngoai thi powerman
// KHONG vao ngu sau o bat ky moc nao (may cam may tinh phai luon
// voi toi duoc tu xa — bai hoc 27/11 may ngu sau giua phien lam
// viec); tat man + khoa van theo thang binh thuong.
//
// Lich su tieu chi: fix7.1 dua vao USJ + dong gauge >= -20 mA —
// truot luc ~18:18 28/11 (host tha cong serial la USJ mat, mot
// minh gauge khong giu noi). fix7.2 doi tieu chi chinh sang truong
// LOAI VBUS (reg 0x1E bit 2..0) cua IC sac CX25601N — SAI: tren
// may that truong nay bao 0 ngay khi dang cam USB (pin 100%,
// gauge 0 mA), va tai lieu dpReader (BOARDS.md) ghi ro "khong
// duoc suy hien dien nguon tu loai VBUS" — phan loai nguon di
// cung duong DPDM dang tat tren bo nay. fix7.3 (lan VBUS) dung
// tieu chi TO HOP theo dung mo hinh dpReader da kiem chung:
// giai doan sac that (0x1E bit 4..3, kem co disabled tu 0x16/0x18)
// + pin khong xa (dong gauge trong deadband +-5 mA cua hang va co
// DSG cua gauge tat) + USJ + loai VBUS chi lam chan duong tinh +
// loi doc IC sac thi fail-safe coi nhu CO nguon (dung posture cua
// dpReader). Xem LANE-REPORT cua lan lane-vbus-guard de thay bang
// bang chung day du.

/* Chan (leg) cua tieu chi nguon ngoai da kich — de log neu dau
 * hieu nao quyet dinh ket luan, phan xu khi doi chieu may that. */
#define PM_GUARD_LEG_USJ        0x01u  // host dang noi logic (USJ)
#define PM_GUARD_LEG_CHG_STAGE  0x02u  // IC sac bao giai doan sac
#define PM_GUARD_LEG_VBUS_TYPE  0x04u  // loai VBUS 1..6 (duong tinh)
#define PM_GUARD_LEG_BATT_QUIET 0x08u  // pin khong xa (gauge)
#define PM_GUARD_LEG_FAILSAFE   0x10u  // doc IC sac LOI -> coi nhu
                               // CO nguon (posture fail-safe cua
                               // dpReader: trang thai sac khong ro
                               // thi chan ngu; cai gia la neu bus sac
                               // hong han thi may khong ngu sau —
                               // chieu hong do re hon ngu sau khi
                               // dang cam dien, bai hoc 18:18)

/* Dau vao tho cua guard tai mot lan danh gia (main dien). Quy uoc
 * "khong biet": cac truong int mang -1, gauge_ok=false. */
typedef struct {
    bool usj;          // usb_serial_jtag_is_connected()
    bool chg_ok;       // da doc duoc IC sac (it nhat reg 0x1E)
    int vbus_raw;      // byte tho reg 0x1E, -1 = chua doc duoc
    int vbus_src;      // 0x1E bit 2..0 — LOAI VBUS (chi tin +)
    int chg_stage;     // 0x1E bit 4..3 — giai doan sac (0..3)
    int chg_enabled;   // 0x16 bit 5: 1/0, -1 = chua doc duoc
    int hiz_otg;       // 0x18 bit 6: 1/0, -1 = chua doc duoc
    bool gauge_ok;     // lan danh gia nay doc duoc dong gauge
    int gauge_ma;      // dong pin mA (duong = dang sac)
    int batt_status;   // BatteryStatus tho 0x0A, -1 = chua doc duoc
    int dsg;           // bit 0 BatteryStatus: 1/0, -1 = chua biet
    uint32_t legs;     // PM_GUARD_LEG_* — chan nao da kich
} pm_guard_inputs_t;

void powerman_set_external_power(bool present,
                                 const pm_guard_inputs_t *inputs);

// Bước cuối vào ngủ sâu — KHÔNG quay lại: tắt đèn trước + rail panel,
// cấu hình ext1 wake trên GPIO2 (INT expander, ANY_LOW, RTC pullup
// giữ bằng HOLD), log nguyên nhân, esp_deep_sleep_start().
void powerman_enter_deep_sleep(void);
/* Lenh serial 'Z': lan ngu sau ke tiep bo qua chan nguon ngoai (de thu
 * duong thuc day khi dang cam USB). */
void powerman_force_next_sleep(void);

// Log nguyên nhân boot/wake (gọi sớm ở app_main): phân biệt boot
// lạnh, wake từ deep sleep ext1 (kèm chân đã kéo), các reset khác.
void powerman_log_wakeup_cause(void);
