// btnmap.c — xem btnmap.h.
#include "btnmap.h"

#include <string.h>

#include "esp_log.h"

static const char *TAG = "btnmap";

/* Bảng combo theo thứ tự ô: [VOL+ ngắn, VOL+ đúp, VOL+ giữ,
 * VOL− ngắn, VOL− đúp, VOL− giữ]. */
static const uint8_t COMBO_MAPS[3][BTNMAP_SLOT_COUNT] = {
    /* Combo 1 — Tiêu chuẩn */
    {BACT_PAGE_NEXT, BACT_PANEL, BACT_CHAPTER_NEXT,
     BACT_PAGE_PREV, BACT_HOME, BACT_CHAPTER_PREV},
    /* Combo 2 — Đọc một tay */
    {BACT_PAGE_NEXT, BACT_BOOKMARK, BACT_CHAPTER_NEXT,
     BACT_PAGE_NEXT, BACT_BOOKMARK, BACT_PAGE_PREV},
    /* Combo 3 — Đèn & màn hình */
    {BACT_PAGE_NEXT, BACT_LIGHT_TOGGLE, BACT_BRIGHT_UP,
     BACT_PAGE_PREV, BACT_FULL_REFRESH, BACT_BRIGHT_DOWN},
};

/* Bang mac dinh cho phim cam ung mat truoc trong ngu canh doc sach
 * — thu tu [nut][kieu nhan]: nut 0 = FRONT-L, 1 = FRONT-M, 2 =
 * FRONT-R; kieu nhan NGAN = 0, DUP = 1, GIU = 2 (khop gia tri
 * input_event_type_t). La gia tri khoi tao khi chua co blob bt_fmap
 * trong NVS + dich cua "khoi phuc mac dinh" — xem btnmap.h. */
static const uint8_t FRONT_DEFAULT_MAP[3][3] = {
    /* FRONT-L */ {BACT_PAGE_PREV, BACT_NONE, BACT_CHAPTER_PREV},
    /* FRONT-M */ {BACT_PANEL, BACT_HOME, BACT_NONE},
    /* FRONT-R */ {BACT_PAGE_NEXT, BACT_NONE, BACT_CHAPTER_NEXT},
};

/* Mac dinh phim truoc NGOAI ngu canh doc — dung hanh vi cung cu:
 * ngan L/R = Back, ngan M = Home, dup/giu khong gan. */
static const uint8_t FRONT_OUT_DEFAULT_MAP[3][3] = {
    /* FRONT-L */ {FOUT_BACK, FOUT_NONE, FOUT_NONE},
    /* FRONT-M */ {FOUT_HOME, FOUT_NONE, FOUT_NONE},
    /* FRONT-R */ {FOUT_BACK, FOUT_NONE, FOUT_NONE},
};

static uint8_t s_profile = BTN_PROFILE_COMBO1;
static uint8_t s_custom[BTNMAP_SLOT_COUNT];
static uint8_t s_front[BTNMAP_FRONT_SLOT_COUNT];
static uint8_t s_front_out[BTNMAP_FRONT_SLOT_COUNT];

static void front_load_defaults(uint8_t *front, uint8_t *front_out) {
    memcpy(front, FRONT_DEFAULT_MAP, BTNMAP_FRONT_SLOT_COUNT);
    memcpy(front_out, FRONT_OUT_DEFAULT_MAP, BTNMAP_FRONT_SLOT_COUNT);
}

static bool action_valid(uint8_t v) {
    return v < BACT_COUNT;
}

void btnmap_init(uint8_t profile, const uint8_t *custom_map) {
    s_profile = profile < BTN_PROFILE_COUNT ? profile
                                             : BTN_PROFILE_COMBO1;
    bool ok = custom_map != NULL;
    if (ok) {
        for (int i = 0; i < BTNMAP_SLOT_COUNT; i++) {
            if (!action_valid(custom_map[i])) {
                ok = false;
                break;
            }
        }
    }
    if (ok) {
        memcpy(s_custom, custom_map, BTNMAP_SLOT_COUNT);
    } else {
        /* Hạt giống mặc định cho chế độ Tuỳ chỉnh = Combo 1. */
        memcpy(s_custom, COMBO_MAPS[BTN_PROFILE_COMBO1],
               BTNMAP_SLOT_COUNT);
        if (custom_map != NULL) {
            ESP_LOGW(TAG, "ban do tuy chinh hong/khong hop le — dung "
                          "hat giong Combo 1");
        }
    }
    ESP_LOGI(TAG, "khoi tao: profile dang dung = %s",
             btn_profile_name(s_profile));
    /* Ban do phim truoc tam ve mac dinh; main goi btnmap_front_init
     * ngay sau voi du lieu store (neu co). */
    front_load_defaults(s_front, s_front_out);
}

void btnmap_front_init(const uint8_t *front_map,
                       const uint8_t *front_out_map) {
    bool ok_f = front_map != NULL;
    if (ok_f) {
        for (int i = 0; i < BTNMAP_FRONT_SLOT_COUNT; i++) {
            if (!action_valid(front_map[i])) {
                ok_f = false;
                break;
            }
        }
    }
    bool ok_o = front_out_map != NULL;
    if (ok_o) {
        for (int i = 0; i < BTNMAP_FRONT_SLOT_COUNT; i++) {
            if (front_out_map[i] >= FOUT_COUNT) {
                ok_o = false;
                break;
            }
        }
    }
    if (ok_f) {
        memcpy(s_front, front_map, BTNMAP_FRONT_SLOT_COUNT);
    } else if (front_map != NULL) {
        ESP_LOGW(TAG, "bt_fmap hong/khong hop le — dung mac dinh");
    }
    if (ok_o) {
        memcpy(s_front_out, front_out_map, BTNMAP_FRONT_SLOT_COUNT);
    } else if (front_out_map != NULL) {
        ESP_LOGW(TAG, "bt_fout hong/khong hop le — dung mac dinh");
    }
    ESP_LOGI(TAG, "phim truoc: trong-doc %s, ngoai-doc %s",
             ok_f ? "theo NVS" : "mac dinh",
             ok_o ? "theo NVS" : "mac dinh");
}

uint8_t btnmap_profile(void) {
    return s_profile;
}

uint8_t btnmap_set_profile(uint8_t profile) {
    if (profile >= BTN_PROFILE_COUNT) {
        profile = BTN_PROFILE_COMBO1;
    }
    s_profile = profile;
    ESP_LOGI(TAG, "doi profile -> %s", btn_profile_name(s_profile));
    return s_profile;
}

btn_action_t btnmap_effective_slot(int slot) {
    if (slot < 0 || slot >= BTNMAP_SLOT_COUNT) {
        return BACT_NONE;
    }
    if (s_profile == BTN_PROFILE_CUSTOM) {
        return (btn_action_t)s_custom[slot];
    }
    return (btn_action_t)COMBO_MAPS[s_profile][slot];
}

btn_action_t btnmap_action_for(input_button_t btn,
                               input_event_type_t type) {
    int btn_idx;
    if (btn == INPUT_BTN_VOL_UP) {
        btn_idx = BTNMAP_BTN_VOL_UP;
    } else if (btn == INPUT_BTN_VOL_DN) {
        btn_idx = BTNMAP_BTN_VOL_DN;
    } else if (btn >= INPUT_BTN_FRONT_L && btn <= INPUT_BTN_FRONT_R) {
        /* Phim mat truoc: ban do rieng 9 o (mac dinh hoac NVS),
         * khong qua o VOL. (type chi co 3 gia tri NGAN/DUP/GIU do
         * classifier phat — cung gia dinh nhu duong VOL o duoi.) */
        return (btn_action_t)
            s_front[BTNMAP_FRONT_SLOT(btn - INPUT_BTN_FRONT_L, type)];
    } else {
        return BACT_NONE;  // POWER/AI không gán lại
    }
    return btnmap_effective_slot(BTNMAP_SLOT(btn_idx, type));
}

btn_action_t btnmap_custom_get(int slot) {
    if (slot < 0 || slot >= BTNMAP_SLOT_COUNT) {
        return BACT_NONE;
    }
    return (btn_action_t)s_custom[slot];
}

void btnmap_custom_set(int slot, btn_action_t act) {
    if (slot < 0 || slot >= BTNMAP_SLOT_COUNT ||
        act < 0 || act >= BACT_COUNT) {
        return;
    }
    s_custom[slot] = (uint8_t)act;
}

void btnmap_custom_begin_from_current(void) {
    if (s_profile == BTN_PROFILE_CUSTOM) {
        return;
    }
    for (int i = 0; i < BTNMAP_SLOT_COUNT; i++) {
        s_custom[i] = (uint8_t)btnmap_effective_slot(i);
    }
    s_profile = BTN_PROFILE_CUSTOM;
    ESP_LOGI(TAG, "sua o trong combo -> chuyen sang Tuy chinh (hat "
                  "giong = ban do combo vua roi)");
}

void btnmap_custom_export(uint8_t out[BTNMAP_SLOT_COUNT]) {
    memcpy(out, s_custom, BTNMAP_SLOT_COUNT);
}

front_out_action_t btnmap_front_out_action_for(input_button_t btn,
                                               input_event_type_t type) {
    if (btn < INPUT_BTN_FRONT_L || btn > INPUT_BTN_FRONT_R) {
        return FOUT_NONE;
    }
    return (front_out_action_t)
        s_front_out[BTNMAP_FRONT_SLOT(btn - INPUT_BTN_FRONT_L, type)];
}

btn_action_t btnmap_front_get(int slot) {
    if (slot < 0 || slot >= BTNMAP_FRONT_SLOT_COUNT) {
        return BACT_NONE;
    }
    return (btn_action_t)s_front[slot];
}

void btnmap_front_set(int slot, btn_action_t act) {
    if (slot < 0 || slot >= BTNMAP_FRONT_SLOT_COUNT ||
        act < 0 || act >= BACT_COUNT) {
        return;
    }
    s_front[slot] = (uint8_t)act;
}

void btnmap_front_reset(void) {
    memcpy(s_front, FRONT_DEFAULT_MAP, BTNMAP_FRONT_SLOT_COUNT);
    ESP_LOGI(TAG, "phim truoc trong-doc: khoi phuc mac dinh");
}

void btnmap_front_export(uint8_t out[BTNMAP_FRONT_SLOT_COUNT]) {
    memcpy(out, s_front, BTNMAP_FRONT_SLOT_COUNT);
}

front_out_action_t btnmap_front_out_get(int slot) {
    if (slot < 0 || slot >= BTNMAP_FRONT_SLOT_COUNT) {
        return FOUT_NONE;
    }
    return (front_out_action_t)s_front_out[slot];
}

void btnmap_front_out_set(int slot, front_out_action_t act) {
    if (slot < 0 || slot >= BTNMAP_FRONT_SLOT_COUNT ||
        act < 0 || act >= FOUT_COUNT) {
        return;
    }
    s_front_out[slot] = (uint8_t)act;
}

void btnmap_front_out_reset(void) {
    memcpy(s_front_out, FRONT_OUT_DEFAULT_MAP, BTNMAP_FRONT_SLOT_COUNT);
    ESP_LOGI(TAG, "phim truoc ngoai-doc: khoi phuc mac dinh");
}

void btnmap_front_out_export(uint8_t out[BTNMAP_FRONT_SLOT_COUNT]) {
    memcpy(out, s_front_out, BTNMAP_FRONT_SLOT_COUNT);
}

const char *btn_front_slot_name(int slot) {
    static const char *const NAMES[BTNMAP_FRONT_SLOT_COUNT] = {
        "Cảm ứng Trái · Ngắn",  "Cảm ứng Trái · Đúp",
        "Cảm ứng Trái · Giữ",   "Cảm ứng Giữa · Ngắn",
        "Cảm ứng Giữa · Đúp",   "Cảm ứng Giữa · Giữ",
        "Cảm ứng Phải · Ngắn",  "Cảm ứng Phải · Đúp",
        "Cảm ứng Phải · Giữ",
    };
    if (slot < 0 || slot >= BTNMAP_FRONT_SLOT_COUNT) {
        return "?";
    }
    return NAMES[slot];
}

const char *btn_front_out_action_name(front_out_action_t act) {
    switch (act) {
        case FOUT_BACK: return "Back";
        case FOUT_HOME: return "Về màn hình chính";
        case FOUT_NONE: return "Không gán";
        default: return "?";
    }
}

const char *btn_action_name(btn_action_t act) {
    switch (act) {
        case BACT_PAGE_NEXT: return "Trang sau";
        case BACT_PAGE_PREV: return "Trang trước";
        case BACT_CHAPTER_NEXT: return "Chương sau";
        case BACT_CHAPTER_PREV: return "Chương trước";
        case BACT_PANEL: return "Mở panel đọc";
        case BACT_BOOKMARK: return "Đánh dấu trang";
        case BACT_FULL_REFRESH: return "Làm mới toàn phần";
        case BACT_HOME: return "Về màn hình chính";
        case BACT_LIGHT_PAGE: return "Mở panel Đèn";
        case BACT_BRIGHT_UP: return "Tăng sáng";
        case BACT_BRIGHT_DOWN: return "Giảm sáng";
        case BACT_LIGHT_TOGGLE: return "Bật / tắt đèn";
        case BACT_NONE: return "Không gán";
        default: return "?";
    }
}

const char *btn_profile_name(uint8_t profile) {
    switch (profile) {
        case BTN_PROFILE_COMBO1: return "Combo 1 — Tiêu chuẩn";
        case BTN_PROFILE_COMBO2: return "Combo 2 — Đọc một tay";
        case BTN_PROFILE_COMBO3: return "Combo 3 — Đèn & màn hình";
        case BTN_PROFILE_CUSTOM: return "Tuỳ chỉnh";
        default: return "?";
    }
}

const char *btn_slot_name(int slot) {
    static const char *const NAMES[BTNMAP_SLOT_COUNT] = {
        "VOL+ · Ngắn", "VOL+ · Đúp", "VOL+ · Giữ",
        "VOL− · Ngắn", "VOL− · Đúp", "VOL− · Giữ",
    };
    if (slot < 0 || slot >= BTNMAP_SLOT_COUNT) {
        return "?";
    }
    return NAMES[slot];
}

void btnmap_log_effective(const char *why) {
    ESP_LOGI(TAG, "anh xa nut hieu luc [%s] — profile %s (chi ap dung "
                  "trong man hinh doc):",
             why, btn_profile_name(s_profile));
    for (int i = 0; i < BTNMAP_SLOT_COUNT; i++) {
        ESP_LOGI(TAG, "  %s -> %s", btn_slot_name(i),
                 btn_action_name(btnmap_effective_slot(i)));
    }
    ESP_LOGI(TAG, "  phim mat truoc (ngu canh doc — ban do rieng):");
    for (int s = 0; s < BTNMAP_FRONT_SLOT_COUNT; s++) {
        ESP_LOGI(TAG, "  %s -> %s", btn_front_slot_name(s),
                 btn_action_name(btnmap_front_get(s)));
    }
    ESP_LOGI(TAG, "  phim mat truoc (ngoai ngu canh doc):");
    for (int s = 0; s < BTNMAP_FRONT_SLOT_COUNT; s++) {
        ESP_LOGI(TAG, "  %s -> %s", btn_front_slot_name(s),
                 btn_front_out_action_name(btnmap_front_out_get(s)));
    }
}
