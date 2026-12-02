// portal_client.c — xem portal_client.h.
//
// Tai khoan theo ma may: sinh 8 ky tu Crockford + khoa 32 byte trong
// store.c, dang ky len POST /api/v1/device/register, xac thuc moi API
// bang Authorization: Bearer <id>:<key>. KHONG bao gio log khoa may.
#include "portal_client.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cJSON.h"
#include "devcode.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "fw_version.h"
#include "library.h" /* LIB_MOUNT_POINT + storage_* */
#include "psa/crypto.h"
#include "store.h"
#include "text.h"
#include "trash.h" /* thung rac dung chung /.synctrash */
#include "ui.h"
#include "wifi_manager.h"

static const char *TAG = "portal";

#define PORTAL_DEFAULT_BASE "https://metalio.special-equip.com/push"
#define PORTAL_TXT_PATH LIB_MOUNT_POINT "/portal.txt"
#define BOOKS_DIR LIB_MOUNT_POINT "/Books"
#define PART_PATH BOOKS_DIR "/.portal.part"
#define PORTAL_HTTP_TIMEOUT_MS 15000
#define PORTAL_RESP_MAX 8192
#define PORTAL_PENDING_MAX 32768
#define PORTAL_MAX_BOOKS 24
#define PORTAL_MAX_COMMANDS 32
#define PORTAL_UPLOAD_MAX (64u * 1024u * 1024u) /* khop tran server */
#define PORTAL_IO_BUF 4096

/* ---------------- Trang thai ---------------- */

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
    bool inited;
    portal_phase_t phase;
    portal_result_t result;
    char status[160];
    char id[STORE_PORTAL_ID_LEN + 1];
    char id_fmt[DEVCODE_STR_LEN];
    char key_hex[STORE_PORTAL_KEY_BYTES * 2 + 1]; /* KHONG log */
    bool registered;
    bool key_mismatch;
    char reg_fw[STORE_PORTAL_FW_MAX];
    char base_url[192];
} s_pt = {
    .phase = PORTAL_PHASE_IDLE,
    .status = "Chờ WiFi để đăng ký và kéo sách",
    .base_url = PORTAL_DEFAULT_BASE,
};
static TaskHandle_t s_task;

static void format_id_dash(const char *id, char out[DEVCODE_STR_LEN]) {
    if (!id || strlen(id) != STORE_PORTAL_ID_LEN) {
        snprintf(out, DEVCODE_STR_LEN, "----");
        return;
    }
    memcpy(out, id, 4);
    out[4] = '-';
    memcpy(out + 5, id + 4, 4);
    out[9] = '\0';
}

static void key_to_hex(const uint8_t key[STORE_PORTAL_KEY_BYTES],
                       char out[STORE_PORTAL_KEY_BYTES * 2 + 1]) {
    static const char HEX[] = "0123456789abcdef";
    for (int i = 0; i < STORE_PORTAL_KEY_BYTES; i++) {
        out[i * 2] = HEX[(key[i] >> 4) & 0x0F];
        out[i * 2 + 1] = HEX[key[i] & 0x0F];
    }
    out[STORE_PORTAL_KEY_BYTES * 2] = '\0';
}

static void apply_portal_record(const store_portal_t *p) {
    char id_fmt[DEVCODE_STR_LEN];
    char key_hex[STORE_PORTAL_KEY_BYTES * 2 + 1];
    format_id_dash(p->id, id_fmt);
    key_to_hex(p->key, key_hex);

    portENTER_CRITICAL(&s_mux);
    snprintf(s_pt.id, sizeof(s_pt.id), "%s", p->id);
    snprintf(s_pt.id_fmt, sizeof(s_pt.id_fmt), "%s", id_fmt);
    memcpy(s_pt.key_hex, key_hex, sizeof(s_pt.key_hex));
    s_pt.registered = p->registered;
    s_pt.key_mismatch = false;
    snprintf(s_pt.reg_fw, sizeof(s_pt.reg_fw), "%s", p->fw);
    s_pt.inited = true;
    portEXIT_CRITICAL(&s_mux);

    memset(key_hex, 0, sizeof(key_hex));
}

static void set_status(const char *fmt, ...) {
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    portENTER_CRITICAL(&s_mux);
    snprintf(s_pt.status, sizeof(s_pt.status), "%s", buf);
    portEXIT_CRITICAL(&s_mux);
}

static void finish(portal_phase_t phase, const char *msg, int new_books,
                   int failed) {
    portENTER_CRITICAL(&s_mux);
    s_pt.result.phase = phase;
    snprintf(s_pt.result.message, sizeof(s_pt.result.message), "%s",
             msg);
    s_pt.result.new_books = new_books;
    s_pt.result.failed = failed;
    snprintf(s_pt.status, sizeof(s_pt.status), "%s", msg);
    s_pt.phase = phase;
    portEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "KET QUA [%s]: %s (moi=%d loi=%d)",
             phase == PORTAL_PHASE_DONE ? "DONE" : "ERROR",
             msg, new_books, failed);
}

void portal_client_init(void) {
    bool already = false;
    portENTER_CRITICAL(&s_mux);
    already = s_pt.inited;
    portEXIT_CRITICAL(&s_mux);
    if (already) {
        return;
    }
    store_portal_t p;
    (void)store_load_or_init_portal(&p);
    apply_portal_record(&p);
    memset(&p, 0, sizeof(p));

    if (s_pt.registered) {
        set_status("Mã %s — chờ WiFi kéo sách", s_pt.id_fmt);
        ESP_LOGI(TAG, "portal: ma may %s (da dang ky)", s_pt.id_fmt);
    } else {
        set_status("Mã %s — bật WiFi để đăng ký", s_pt.id_fmt);
        ESP_LOGI(TAG, "portal: ma may %s (chua dang ky)", s_pt.id_fmt);
    }
}

const char *portal_device_code(void) {
    if (!s_pt.inited) {
        portal_client_init();
    }
    return s_pt.id_fmt;
}

bool portal_is_registered(void) {
    bool v;
    portENTER_CRITICAL(&s_mux);
    v = s_pt.registered;
    portEXIT_CRITICAL(&s_mux);
    return v;
}

bool portal_key_mismatch(void) {
    bool v;
    portENTER_CRITICAL(&s_mux);
    v = s_pt.key_mismatch;
    portEXIT_CRITICAL(&s_mux);
    return v;
}

portal_phase_t portal_phase(void) {
    portal_phase_t ph;
    portENTER_CRITICAL(&s_mux);
    ph = s_pt.phase;
    portEXIT_CRITICAL(&s_mux);
    return ph;
}

bool portal_busy(void) {
    return portal_phase() == PORTAL_PHASE_RUNNING;
}

const char *portal_status_text(void) {
    return s_pt.status;
}

static char s_note[160]; /* phan hoi rieng cua trang */
static bool s_unlink_armed;

portal_phase_t portal_poll(portal_result_t *out) {
    portal_phase_t ph;
    portENTER_CRITICAL(&s_mux);
    ph = s_pt.phase;
    if ((ph == PORTAL_PHASE_DONE || ph == PORTAL_PHASE_ERROR) &&
        out != NULL) {
        *out = s_pt.result;
        s_pt.phase = PORTAL_PHASE_IDLE;
    }
    portEXIT_CRITICAL(&s_mux);
    if (ph == PORTAL_PHASE_DONE || ph == PORTAL_PHASE_ERROR) {
        s_note[0] = '\0';
    }
    return ph;
}

/* ---------------- URL portal ---------------- */

/* Doc lai URL goc: dong 1 cua /sdcard/portal.txt neu the dang
 * mount va file co noi dung (duong dev/test); khong thi mac dinh
 * production. Bo dau '/' o cuoi de noi duong API khong trung. */
static void resolve_base_url(void) {
    char url[sizeof(s_pt.base_url)] = "";
    if (library_is_mounted()) {
        FILE *f = fopen(PORTAL_TXT_PATH, "r");
        if (f) {
            if (fgets(url, sizeof(url), f)) {
                url[strcspn(url, "\r\n")] = '\0';
            }
            fclose(f);
        }
    }
    portENTER_CRITICAL(&s_mux);
    if (url[0]) {
        snprintf(s_pt.base_url, sizeof(s_pt.base_url), "%s", url);
    } else {
        snprintf(s_pt.base_url, sizeof(s_pt.base_url), "%s",
                 PORTAL_DEFAULT_BASE);
    }
    size_t n = strlen(s_pt.base_url);
    while (n > 1 && s_pt.base_url[n - 1] == '/') {
        s_pt.base_url[--n] = '\0';
    }
    portEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "URL portal: %s%s", s_pt.base_url,
             url[0] ? " (tu /sdcard/portal.txt)" : " (mac dinh)");
}

static bool build_url(char *out, size_t out_sz, const char *api_path) {
    char base[sizeof(s_pt.base_url)];
    portENTER_CRITICAL(&s_mux);
    snprintf(base, sizeof(base), "%s", s_pt.base_url);
    portEXIT_CRITICAL(&s_mux);
    int w = snprintf(out, out_sz, "%s%s", base, api_path);
    return w > 0 && (size_t)w < out_sz;
}

/* ---------------- JSON escape + HTTP ---------------- */

/* Escape 1 chuoi thanh noi dung JSON string (khong kem dau ngoac
 * kep bao). Tra so byte da ghi (khong tinh NUL) hoac -1 khi tran.
 * Byte UTF-8 giu nguyen (JSON hop le). */
static int json_escape(char *dst, size_t dst_sz, const char *src) {
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p;
         p++) {
        char tmp[8];
        const char *esc = NULL;
        if (*p == '"') {
            esc = "\\\"";
        } else if (*p == '\\') {
            esc = "\\\\";
        } else if (*p < 0x20) {
            snprintf(tmp, sizeof(tmp), "\\u%04x", *p);
            esc = tmp;
        }
        if (esc) {
            size_t el = strlen(esc);
            if (w + el >= dst_sz) {
                return -1;
            }
            memcpy(dst + w, esc, el);
            w += el;
        } else {
            if (w + 1 >= dst_sz) {
                return -1;
            }
            dst[w++] = (char)*p;
        }
    }
    if (w < dst_sz) {
        dst[w] = '\0';
    }
    return (int)w;
}

/* Gan header Authorization: Bearer <id>:<key> (dung chung moi API). */
static void set_auth_header(esp_http_client_handle_t cl) {
    char auth[96];
    portENTER_CRITICAL(&s_mux);
    snprintf(auth, sizeof(auth), "Bearer %s:%s", s_pt.id, s_pt.key_hex);
    portEXIT_CRITICAL(&s_mux);
    esp_http_client_set_header(cl, "Authorization", auth);
    memset(auth, 0, sizeof(auth));
}

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
    bool overflow;
} resp_acc_t;

static esp_err_t resp_event_handler(esp_http_client_event_t *evt) {
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data_len > 0) {
        resp_acc_t *acc = (resp_acc_t *)evt->user_data;
        if (!acc->buf || acc->cap == 0) {
            return ESP_OK; /* caller khong can than phan hoi */
        }
        size_t room = acc->cap - 1 - acc->len;
        size_t take = (size_t)evt->data_len < room
                          ? (size_t)evt->data_len
                          : room;
        if (take > 0) {
            memcpy(acc->buf + acc->len, evt->data, take);
            acc->len += take;
            acc->buf[acc->len] = '\0';
        }
        if (take < (size_t)evt->data_len) {
            acc->overflow = true;
        }
    }
    return ESP_OK;
}

/* Mot request JSON nho. with_auth = kem Authorization: Bearer <id>:<key>.
 * Tra HTTP status (>0) hoac -1 khi loi van chuyen (xem *err).
 * resp (neu co) nen la buffer PSRAM, nhan than phan hoi cat o resp_sz-1. */
static int http_json(esp_http_client_method_t method,
                     const char *api_path, const char *body,
                     bool with_auth, char *resp, size_t resp_sz,
                     esp_err_t *err_out) {
    char url[320];
    if (!build_url(url, sizeof(url), api_path)) {
        if (err_out) *err_out = ESP_ERR_INVALID_SIZE;
        return -1;
    }
    char *rbuf = resp;
    resp_acc_t acc = {.buf = rbuf, .len = 0, .cap = resp_sz};
    if (rbuf && resp_sz > 0) {
        rbuf[0] = '\0';
    } else {
        acc.cap = 0;
    }
    esp_http_client_config_t cfg = {
        .url = url,
        .method = method,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = PORTAL_HTTP_TIMEOUT_MS,
        .event_handler = resp_event_handler,
        .user_data = &acc,
        .buffer_size = 1024,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t cl = esp_http_client_init(&cfg);
    if (!cl) {
        if (err_out) *err_out = ESP_ERR_NO_MEM;
        return -1;
    }
    if (with_auth) {
        set_auth_header(cl);
    }
    if (body) {
        esp_http_client_set_header(cl, "Content-Type",
                                   "application/json");
        esp_http_client_set_post_field(cl, body, (int)strlen(body));
    }
    esp_err_t err = esp_http_client_perform(cl);
    int status = -1;
    if (err == ESP_OK) {
        status = (int)esp_http_client_get_status_code(cl);
    } else {
        ESP_LOGW(TAG, "HTTP %s %s loi %s", method == HTTP_METHOD_GET
                                               ? "GET"
                                               : "POST",
                 api_path, esp_err_to_name(err));
    }
    if (acc.overflow) {
        ESP_LOGW(TAG, "HTTP %s: phan hoi bi cat (tran %u byte)",
                 api_path, (unsigned)resp_sz);
    }
    esp_http_client_cleanup(cl);
    wifi_manager_notify_interaction();
    if (err_out) *err_out = err;
    return status;
}

/* Trich truong "error" hoac "err" cua phan hoi JSON loi (neu co). */
static void json_error_code(const char *resp, char *out, size_t out_sz) {
    out[0] = '\0';
    if (!resp || !resp[0]) {
        return;
    }
    cJSON *root = cJSON_Parse(resp);
    if (!root) {
        return;
    }
    const cJSON *e = cJSON_GetObjectItem(root, "error");
    if (!cJSON_IsString(e)) {
        e = cJSON_GetObjectItem(root, "err");
    }
    if (cJSON_IsString(e)) {
        snprintf(out, out_sz, "%s", e->valuestring);
    }
    cJSON_Delete(root);
}

/* ---------------- Dang ky may (device/register) ---------------- */

/* Dam bao may da dang ky len server voi FW_VERSION_STR hien tai.
 * Tra 0 = da san sang; -1 = loi mang/server tam thoi; -2 = 409 key_mismatch
 * (KHONG tu sinh ma moi). */
static int ensure_registered(char *err_msg, size_t err_sz) {
    bool need_reg = false;
    char id[STORE_PORTAL_ID_LEN + 1];
    char id_fmt[DEVCODE_STR_LEN];
    char key_hex[STORE_PORTAL_KEY_BYTES * 2 + 1];

    portENTER_CRITICAL(&s_mux);
    need_reg = !s_pt.registered ||
               strcmp(s_pt.reg_fw, FW_VERSION_STR) != 0;
    snprintf(id, sizeof(id), "%s", s_pt.id);
    snprintf(id_fmt, sizeof(id_fmt), "%s", s_pt.id_fmt);
    memcpy(key_hex, s_pt.key_hex, sizeof(key_hex));
    portEXIT_CRITICAL(&s_mux);

    if (!need_reg) {
        memset(key_hex, 0, sizeof(key_hex));
        return 0;
    }

    set_status("Đang đăng ký mã %s với portal...", id_fmt);
    char fw_esc[STORE_PORTAL_FW_MAX * 2];
    if (json_escape(fw_esc, sizeof(fw_esc), FW_VERSION_STR) < 0) {
        snprintf(fw_esc, sizeof(fw_esc), "unknown");
    }
    char *body = heap_caps_malloc(256, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    char *resp = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body || !resp) {
        memset(key_hex, 0, sizeof(key_hex));
        if (body) heap_caps_free(body);
        if (resp) heap_caps_free(resp);
        snprintf(err_msg, err_sz, "Hết PSRAM khi đăng ký máy");
        return -1;
    }
    snprintf(body, 256, "{\"id\":\"%s\",\"key\":\"%s\",\"fw\":\"%s\"}",
             id, key_hex, fw_esc);
    memset(key_hex, 0, sizeof(key_hex));

    esp_err_t err = ESP_OK;
    int status = http_json(HTTP_METHOD_POST, "/api/v1/device/register",
                           body, false, resp, 1024, &err);
    memset(body, 0, 256);
    heap_caps_free(body);

    if (status == 200) {
        bool is_new = false;
        cJSON *root = cJSON_Parse(resp);
        const cJSON *jnew =
            root ? cJSON_GetObjectItem(root, "new") : NULL;
        if (cJSON_IsBool(jnew)) {
            is_new = cJSON_IsTrue(jnew);
        }
        if (root) cJSON_Delete(root);
        heap_caps_free(resp);

        portENTER_CRITICAL(&s_mux);
        s_pt.registered = true;
        s_pt.key_mismatch = false;
        snprintf(s_pt.reg_fw, sizeof(s_pt.reg_fw), "%s", FW_VERSION_STR);
        portEXIT_CRITICAL(&s_mux);
        (void)store_save_portal_reg(true, FW_VERSION_STR);

        ESP_LOGI(TAG, "register 200 OK (id=%s, new=%s, fw=%s)",
                 id_fmt, is_new ? "true" : "false", FW_VERSION_STR);
        return 0;
    }

    char ecode[48];
    json_error_code(resp, ecode, sizeof(ecode));
    heap_caps_free(resp);

    if (status == 409 || strcmp(ecode, "key_mismatch") == 0) {
        portENTER_CRITICAL(&s_mux);
        s_pt.registered = false;
        s_pt.key_mismatch = true;
        s_pt.reg_fw[0] = '\0';
        portEXIT_CRITICAL(&s_mux);
        (void)store_save_portal_reg(false, "");
        ESP_LOGW(TAG, "register 409 (%s) cho ma %s — giu nguyen ma, "
                      "khong tu sinh moi",
                 ecode[0] ? ecode : "key_mismatch", id_fmt);
        snprintf(err_msg, err_sz,
                 "Lỗi 409 (key_mismatch): mã %s trùng khoá khác — bấm "
                 "Gỡ liên kết để đổi mã",
                 id_fmt);
        return -2;
    }

    if (status < 0) {
        snprintf(err_msg, err_sz,
                 "Không nối được portal khi đăng ký — kiểm tra mạng");
    } else {
        snprintf(err_msg, err_sz, "Đăng ký máy lỗi: HTTP %d (%s)",
                 status, ecode[0] ? ecode : "error");
    }
    return -1;
}

/* Khi API tra 401: giu nguyen id/key, xoa co da dang ky va thu register
 * lai dung 1 lan trong phien (phong truong hop DB server duoc tao lai). */
static bool handle_401_reregister(bool *retried, char *err_msg,
                                  size_t err_sz) {
    if (*retried) {
        snprintf(err_msg, err_sz, "Xác thực portal thất bại (HTTP 401)");
        return false;
    }
    *retried = true;
    portENTER_CRITICAL(&s_mux);
    s_pt.registered = false;
    s_pt.reg_fw[0] = '\0';
    portEXIT_CRITICAL(&s_mux);
    (void)store_save_portal_reg(false, "");
    ESP_LOGW(TAG, "HTTP 401 — thu dang ky lai voi cung ma may %s",
             s_pt.id_fmt);
    return ensure_registered(err_msg, err_sz) == 0;
}

/* Khai bao truoc: do_pull (JOB_PULL) goi hai ham nay, dinh nghia
 * o phan quan ly tu xa ben duoi. */
static int report_inventory(void);
static int run_commands(int *done_out, int *failed_out,
                        int *deleted_out);

/* ---------------- Cac viec nen ---------------- */

typedef enum {
    JOB_PULL = 0,
    JOB_UNLINK,
    JOB_REPORT, /* chi bao cao danh muc (nut rieng o trang Portal) */
} job_kind_t;
static job_kind_t s_job;

/* --- JOB_PULL --- */
typedef struct {
    char id[24];
    char filename[176];
    uint32_t size;
    char sha256[65];
} portal_book_t;

/* Lam sach ten file tu portal truoc khi ghi xuong the: chi lay
 * ten goc (bo moi duong dan), tu choi ky tu dieu khien/dau nhay,
 * doi ky tu cam FAT (: * ? < > |) thanh '_', bat buoc duoi
 * .epub/.txt; neu dai qua out_sz-1 thi cat gon phan than o bien
 * ky tu UTF-8 (tranh ket sach tieng Viet dai o pending). */
static bool sanitize_book_name(const char *in, char *out,
                               size_t out_sz) {
    if (!in || out_sz == 0) {
        return false;
    }
    const char *base = in;
    for (const char *p = in; *p; p++) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
    }
    char tmp[512];
    size_t n = 0;
    for (size_t i = 0; base[i]; i++) {
        unsigned char c = (unsigned char)base[i];
        if (c < 0x20 || c == 0x7F || c == '"') {
            return false;
        }
        if (c == ':' || c == '<' || c == '>' || c == '|' ||
            c == '?' || c == '*') {
            c = '_';
        }
        if (n + 1 >= sizeof(tmp)) {
            break;
        }
        tmp[n++] = (char)c;
    }
    tmp[n] = '\0';
    while (n > 0 && (tmp[n - 1] == '.' || tmp[n - 1] == ' ')) {
        tmp[--n] = '\0';
    }
    if (n == 0 || strcmp(tmp, ".") == 0 || strcmp(tmp, "..") == 0) {
        return false;
    }
    const char *dot = strrchr(tmp, '.');
    if (!dot || (strcasecmp(dot, ".epub") != 0 &&
                 strcasecmp(dot, ".txt") != 0)) {
        return false;
    }
    if (n < out_sz) {
        memcpy(out, tmp, n + 1);
        return true;
    }
    size_t ext_len = strlen(dot);
    if (ext_len + 1 >= out_sz) {
        return false;
    }
    size_t keep = out_sz - 1 - ext_len;
    while (keep > 0 && ((unsigned char)tmp[keep] & 0xC0) == 0x80) {
        keep--;
    }
    while (keep > 0 && (tmp[keep - 1] == '.' || tmp[keep - 1] == ' ')) {
        keep--;
    }
    if (keep == 0) {
        return false;
    }
    memcpy(out, tmp, keep);
    memcpy(out + keep, dot, ext_len + 1);
    return true;
}

/* Tai 1 sach ve .part, doi chieu SHA-256, doi ten vao Books.
 * Tra: 1 = xong (da doi ten), 0 = loi thuong (bo qua sach nay),
 * -1 = 401 (xac thuc loi). */
static int download_book(const portal_book_t *b) {
    char api[96];
    snprintf(api, sizeof(api), "/api/v1/books/%s/download", b->id);
    char url[320];
    if (!build_url(url, sizeof(url), api)) {
        return 0;
    }
    esp_http_client_config_t cfg = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = PORTAL_HTTP_TIMEOUT_MS,
        .buffer_size = PORTAL_IO_BUF,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t cl = esp_http_client_init(&cfg);
    if (!cl) {
        return 0;
    }
    set_auth_header(cl);
    esp_err_t err = esp_http_client_open(cl, 0);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "tai sach %s: mo HTTP loi %s", b->id,
                 esp_err_to_name(err));
        esp_http_client_cleanup(cl);
        return 0;
    }
    esp_http_client_fetch_headers(cl);
    int status = (int)esp_http_client_get_status_code(cl);
    if (status == 401) {
        esp_http_client_close(cl);
        esp_http_client_cleanup(cl);
        return -1;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "tai sach %s: HTTP %d", b->id, status);
        esp_http_client_close(cl);
        esp_http_client_cleanup(cl);
        return 0;
    }
    char header_sha[65] = "";
    char *hv = NULL;
    if (esp_http_client_get_header(cl, "X-Book-Sha256", &hv) ==
            ESP_OK &&
        hv) {
        snprintf(header_sha, sizeof(header_sha), "%s", hv);
    }
    int64_t clen = esp_http_client_get_content_length(cl);

    /* Buffer doc mang o PSRAM: storage_write() sao chep vao staging
     * DMA noi 4096 B cua storage task (tranh chiem RAM noi khi TLS
     * va WiFi dang chay). */
    uint8_t *buf = heap_caps_malloc(PORTAL_IO_BUF,
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        ESP_LOGW(TAG, "tai sach %s: het PSRAM cho buffer", b->id);
        esp_http_client_close(cl);
        esp_http_client_cleanup(cl);
        return 0;
    }
    /* Ghi qua storage task (staging DMA noi, khong bounce buffer). */
    if (!storage_begin(PART_PATH)) {
        ESP_LOGW(TAG, "tai sach %s: khong mo duoc %s (errno %d)", b->id,
                 PART_PATH, storage_last_errno());
        heap_caps_free(buf);
        esp_http_client_close(cl);
        esp_http_client_cleanup(cl);
        return 0;
    }
    psa_hash_operation_t sha = PSA_HASH_OPERATION_INIT;
    bool sha_ok = psa_hash_setup(&sha, PSA_ALG_SHA_256) == PSA_SUCCESS;
    uint32_t written = 0;
    err = sha_ok ? ESP_OK : ESP_FAIL;
    while (err == ESP_OK) {
        int r = esp_http_client_read(cl, (char *)buf, PORTAL_IO_BUF);
        if (r < 0) {
            err = ESP_FAIL;
            break;
        }
        if (r == 0) {
            break;
        }
        if (psa_hash_update(&sha, buf, (size_t)r) != PSA_SUCCESS) {
            err = ESP_FAIL;
            break;
        }
        if (!storage_write(buf, r)) {
            ESP_LOGW(TAG, "tai sach %s: storage_write loi sau %lu byte "
                          "(errno %d)",
                     b->id, (unsigned long)written, storage_last_errno());
            err = ESP_FAIL;
            break;
        }
        written += (uint32_t)r;
        wifi_manager_notify_interaction(); /* giu WiFi song khi tai */
    }
    heap_caps_free(buf);
    esp_http_client_close(cl);
    esp_http_client_cleanup(cl);
    bool commit = (err == ESP_OK && sha_ok);
    if (!storage_end(commit) && commit) {
        ESP_LOGW(TAG, "tai sach %s: storage_end loi (errno %d)",
                 b->id, storage_last_errno());
        err = ESP_FAIL;
    }
    if (err != ESP_OK || !sha_ok) {
        ESP_LOGW(TAG, "tai sach %s: loi giua chung sau %lu byte",
                 b->id, (unsigned long)written);
        unlink(PART_PATH);
        if (sha_ok) psa_hash_abort(&sha);
        return 0;
    }
    uint8_t digest[32];
    size_t digest_len = 0;
    if (psa_hash_finish(&sha, digest, sizeof(digest), &digest_len) !=
            PSA_SUCCESS ||
        digest_len != sizeof(digest)) {
        unlink(PART_PATH);
        return 0;
    }
    char hex[65];
    for (int i = 0; i < 32; i++) {
        snprintf(hex + i * 2, 3, "%02x", digest[i]);
    }
    bool size_ok = (b->size == 0 || written == b->size) &&
                   (clen <= 0 || written == (uint32_t)clen);
    bool sha_ok_cmp = strcasecmp(hex, b->sha256) == 0 &&
                      (header_sha[0] == '\0' ||
                       strcasecmp(hex, header_sha) == 0);
    if (!size_ok || !sha_ok_cmp) {
        ESP_LOGW(TAG, "tai sach \"%s\": DOI CHIEU THAT BAI — %lu "
                      "byte (pending %lu, HTTP %lld), SHA tinh duoc "
                      "khong khop pending/header — xoa .part, khong "
                      "ack",
                 b->filename, (unsigned long)written,
                 (unsigned long)b->size, (long long)clen);
        unlink(PART_PATH);
        return 0;
    }
    char final_path[256];
    snprintf(final_path, sizeof(final_path), "%s/%s", BOOKS_DIR,
             b->filename);
    unlink(final_path); /* trung ten: ban moi thay ban cu */
    if (rename(PART_PATH, final_path) != 0) {
        ESP_LOGE(TAG, "tai sach \"%s\": doi ten .part -> Books THAT "
                      "BAI",
                 b->filename);
        unlink(PART_PATH);
        return 0;
    }
    library_mark_dirty();
    ESP_LOGI(TAG, "tai sach \"%s\" OK: %lu byte, SHA-256 khop",
             b->filename, (unsigned long)written);
    /* Ack voi dung SHA may tu tinh (server doi chieu lai). */
    char api2[96];
    snprintf(api2, sizeof(api2), "/api/v1/books/%s/ack", b->id);
    char abody[96];
    snprintf(abody, sizeof(abody), "{\"sha256\":\"%s\"}", hex);
    esp_err_t aerr = ESP_OK;
    int ast = http_json(HTTP_METHOD_POST, api2, abody, true, NULL, 0,
                        &aerr);
    if (ast == 401) {
        return -1;
    }
    if (ast != 200) {
        ESP_LOGW(TAG, "ack sach %s: HTTP %d (%s) — sach da ve may "
                      "nhung portal chua ghi nhan",
                 b->id, ast, esp_err_to_name(aerr));
        return 0;
    }
    ESP_LOGI(TAG, "ack sach %s OK — portal da ghi 'da tai'", b->id);
    return 1;
}

static void do_pull(void) {
    if (wifi_manager_get_state() != WIFI_MGR_STATE_CONNECTED) {
        finish(PORTAL_PHASE_ERROR,
               "Chưa có WiFi — bật WiFi trước khi kéo sách", 0, 0);
        return;
    }
    if (library_ensure_mounted() != ESP_OK) {
        finish(PORTAL_PHASE_ERROR,
               "Chưa mount được thẻ SD — không có chỗ chứa sách", 0,
               0);
        return;
    }

    bool retried_401 = false;
    char reg_err[160] = "";

    for (;;) {
        if (ensure_registered(reg_err, sizeof(reg_err)) != 0) {
            finish(PORTAL_PHASE_ERROR, reg_err, 0, 0);
            return;
        }
        set_status("Đang kiểm tra sách mới trên portal...");
        /* Cap PSRAM de giu RAM noi cho TLS va nhan du danh sach >24 sach. */
        char *resp = heap_caps_malloc(PORTAL_PENDING_MAX,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!resp) {
            finish(PORTAL_PHASE_ERROR, "Hết bộ nhớ khi kéo sách", 0, 0);
            return;
        }
        /* 1) Status: xac thuc + so sach cho. */
        esp_err_t err = ESP_OK;
        int status = http_json(HTTP_METHOD_GET, "/api/v1/status", NULL,
                               true, resp, PORTAL_PENDING_MAX, &err);
        if (status == 401) {
            heap_caps_free(resp);
            if (handle_401_reregister(&retried_401, reg_err,
                                      sizeof(reg_err))) {
                continue;
            }
            finish(PORTAL_PHASE_ERROR, reg_err, 0, 0);
            return;
        }
        if (status != 200) {
            heap_caps_free(resp);
            char msg[160];
            if (status < 0) {
                snprintf(msg, sizeof(msg),
                         "Không nối được portal — kiểm tra mạng");
            } else {
                snprintf(msg, sizeof(msg),
                         "Kiểm tra portal lỗi: HTTP %d", status);
            }
            finish(PORTAL_PHASE_ERROR, msg, 0, 0);
            return;
        }
        /* 2) Pending: danh sach sach san sang tai. */
        status = http_json(HTTP_METHOD_GET, "/api/v1/pending", NULL,
                           true, resp, PORTAL_PENDING_MAX, &err);
        if (status == 401) {
            heap_caps_free(resp);
            if (handle_401_reregister(&retried_401, reg_err,
                                      sizeof(reg_err))) {
                continue;
            }
            finish(PORTAL_PHASE_ERROR, reg_err, 0, 0);
            return;
        }
        if (status != 200) {
            heap_caps_free(resp);
            char msg[160];
            snprintf(msg, sizeof(msg), "Lấy danh sách sách lỗi: HTTP %d",
                     status);
            finish(PORTAL_PHASE_ERROR, msg, 0, 0);
            return;
        }
        portal_book_t *books = heap_caps_calloc(
            PORTAL_MAX_BOOKS, sizeof(*books),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!books) {
            heap_caps_free(resp);
            finish(PORTAL_PHASE_ERROR, "Hết bộ nhớ khi kéo sách", 0, 0);
            return;
        }
        int nbooks = 0;
        cJSON *root = cJSON_Parse(resp);
        const cJSON *arr =
            root ? cJSON_GetObjectItem(root, "books") : NULL;
        if (cJSON_IsArray(arr)) {
            cJSON *it = NULL;
            cJSON_ArrayForEach(it, arr) {
                if (nbooks >= PORTAL_MAX_BOOKS) {
                    ESP_LOGW(TAG, "pending vuot %d sach — phan con lai "
                                  "de phien sau",
                             PORTAL_MAX_BOOKS);
                    break;
                }
                const cJSON *jid = cJSON_GetObjectItem(it, "id");
                const cJSON *jfn = cJSON_GetObjectItem(it, "filename");
                const cJSON *jsz = cJSON_GetObjectItem(it, "size");
                const cJSON *jsha = cJSON_GetObjectItem(it, "sha256");
                if (!cJSON_IsString(jid) || !cJSON_IsString(jfn) ||
                    !cJSON_IsString(jsha)) {
                    continue;
                }
                portal_book_t *b = &books[nbooks];
                /* id di thang vao URL — chi nhan hex an toan. */
                bool id_ok = strlen(jid->valuestring) > 0 &&
                             strlen(jid->valuestring) < sizeof(b->id) &&
                             strspn(jid->valuestring,
                                    "0123456789abcdef") ==
                                 strlen(jid->valuestring);
                if (!id_ok) {
                    continue;
                }
                char clean[176];
                if (!sanitize_book_name(jfn->valuestring, clean,
                                        sizeof(clean))) {
                    ESP_LOGW(TAG, "pending: ten sach khong hop le cho "
                                  "may — bo qua 1 muc");
                    continue;
                }
                snprintf(b->id, sizeof(b->id), "%s", jid->valuestring);
                snprintf(b->filename, sizeof(b->filename), "%s", clean);
                b->size = cJSON_IsNumber(jsz)
                              ? (uint32_t)jsz->valuedouble
                              : 0;
                snprintf(b->sha256, sizeof(b->sha256), "%s",
                         jsha->valuestring);
                nbooks++;
            }
        }
        if (root) cJSON_Delete(root);
        heap_caps_free(resp);

        int got = 0, failed = 0;
        if (nbooks > 0) {
            ESP_LOGI(TAG, "portal: %d sach dang cho — bat dau keo",
                     nbooks);
            mkdir(BOOKS_DIR, 0775);
            for (int i = 0; i < nbooks; i++) {
                char st[224];
                snprintf(st, sizeof(st), "Đang kéo \"%.100s\" (%d/%d)...",
                         books[i].filename, i + 1, nbooks);
                set_status("%s", st);
                int r = download_book(&books[i]);
                if (r < 0) {
                    heap_caps_free(books);
                    if (handle_401_reregister(&retried_401, reg_err,
                                              sizeof(reg_err))) {
                        goto next_attempt;
                    }
                    finish(PORTAL_PHASE_ERROR, reg_err, 0, 0);
                    return;
                }
                if (r == 1) {
                    got++;
                } else {
                    failed++;
                }
            }
        } else {
            ESP_LOGI(TAG, "portal: khong co sach moi dang cho");
        }
        heap_caps_free(books);

        /* 3) Lenh quan ly tu xa (xoa/pull) nguoi dung xep tu web. */
        set_status("Đang kiểm tra lệnh quản lý từ xa...");
        int cmd_done = 0, cmd_failed = 0, cmd_deleted = 0;
        if (run_commands(&cmd_done, &cmd_failed, &cmd_deleted) < 0) {
            if (handle_401_reregister(&retried_401, reg_err,
                                      sizeof(reg_err))) {
                continue;
            }
            finish(PORTAL_PHASE_ERROR, reg_err, 0, 0);
            return;
        }
        failed += cmd_failed;

        /* 4) Bao cao danh muc hien tai (sau khi da keo + thuc thi lenh). */
        int ir = report_inventory();
        if (ir < 0) {
            if (handle_401_reregister(&retried_401, reg_err,
                                      sizeof(reg_err))) {
                continue;
            }
            finish(PORTAL_PHASE_ERROR, reg_err, 0, 0);
            return;
        }
        if (ir == 0) {
            ESP_LOGW(TAG, "phien keo: bao cao danh muc that bai — bo "
                          "qua, ket qua keo/lenh van giu");
        }
        char msg[160];
        if (failed > 0) {
            snprintf(msg, sizeof(msg),
                     "Đã kéo %d sách (%d lỗi); lệnh từ xa xong %d",
                     got, failed, cmd_done);
        } else if (got > 0 || cmd_done > 0) {
            snprintf(msg, sizeof(msg),
                     "Đã kéo %d sách mới; đã thực thi %d lệnh từ xa",
                     got, cmd_done);
        } else {
            snprintf(msg, sizeof(msg),
                     "Không có sách mới; danh mục đã báo cáo lên portal");
        }
        finish(PORTAL_PHASE_DONE, msg, got + cmd_deleted, failed);
        return;

    next_attempt:
        continue;
    }
}

/* ---------------- Bao cao danh muc (inventory) ---------------- */

/* Gui toan bo danh muc sach len POST /api/v1/inventory (server
 * thay toan bo ban ghi cu). Danh muc lay tu library (quet lai tu
 * dau: goc the + /Books + cay Synced), ten gui la duong dan
 * TUONG DOI tu goc the — vd "Books/Synced/a.epub", "goc.txt".
 * Tra: 1 = xong, 0 = loi thuong, -1 = 401. */
static int report_inventory(void) {
    if (library_ensure_mounted() != ESP_OK) {
        return 0;
    }
    library_enter(); /* quet lai: goc + Books + Synced */
    int n = library_count();
    size_t cap = 64 + (size_t)(n > 0 ? n : 1) * 320;
    char *buf = heap_caps_malloc(cap,
                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        ESP_LOGW(TAG, "inventory: het PSRAM cho buffer JSON");
        return 0;
    }
    size_t w = 0;
    w += (size_t)snprintf(buf + w, cap - w, "{\"books\":[");
    int sent = 0;
    const char *prefix = LIB_MOUNT_POINT "/";
    size_t plen = strlen(prefix);
    for (int i = 0; i < n; i++) {
        const book_entry_t *b = library_book(i);
        if (!b) {
            continue;
        }
        const char *rel = b->path;
        if (strncmp(rel, prefix, plen) == 0) {
            rel += plen;
        }
        char esc[LIB_PATH_MAX * 2];
        if (json_escape(esc, sizeof(esc), rel) < 0) {
            continue;
        }
        int k = snprintf(buf + w, cap - w,
                         "%s{\"name\":\"%s\",\"size\":%lu}",
                         sent ? "," : "", esc,
                         (unsigned long)b->size);
        if (k < 0 || (size_t)k >= cap - w) {
            ESP_LOGW(TAG, "inventory: tran buffer o muc %d — gui "
                          "phan da co",
                     i);
            break;
        }
        w += (size_t)k;
        sent++;
    }
    snprintf(buf + w, cap - w, "]}");
    char *resp = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    esp_err_t err = ESP_OK;
    int status = http_json(HTTP_METHOD_POST, "/api/v1/inventory", buf,
                           true, resp, resp ? 1024 : 0, &err);
    heap_caps_free(buf);
    heap_caps_free(resp);
    if (status == 401) {
        return -1;
    }
    if (status == 200) {
        ESP_LOGI(TAG, "inventory: da bao cao %d sach len portal",
                 sent);
        return 1;
    }
    ESP_LOGW(TAG, "inventory: portal tra HTTP %d (%s)", status,
             esp_err_to_name(err));
    return 0;
}

/* ---------------- Lenh quan ly tu xa (commands) ---------------- */

/* Lam sach duong dan tuong doi den tu lenh server: bo thanh phan
 * rong va ".", CAM "..", ky tu dieu khien, backslash va ky tu
 * nguy hiem cho FAT; bat buoc duoi .epub/.txt. Xuat clean (duong
 * dan tuong doi da sach) + abs_path (tuyet doi duoi /sdcard). */
static bool resolve_cmd_path(const char *name, char *clean,
                             size_t clean_sz, char *abs_path,
                             size_t abs_sz) {
    if (!name || !name[0] || name[0] == '/') {
        return false;
    }
    char tmp[256];
    size_t w = 0;
    int ncomp = 0;
    const char *p = name;
    while (*p) {
        while (*p == '/') {
            p++;
        }
        if (!*p) {
            break;
        }
        const char *s = p;
        while (*p && *p != '/') {
            p++;
        }
        size_t len = (size_t)(p - s);
        if (len == 1 && s[0] == '.') {
            continue; /* thanh phan "." */
        }
        if (len == 2 && s[0] == '.' && s[1] == '.') {
            return false; /* ".." — cam tuyet doi */
        }
        for (size_t i = 0; i < len; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c < 0x20 || c == 0x7F || c == '\\' || c == '"' ||
                c == '<' || c == '>' || c == '|' || c == '?' ||
                c == '*') {
                return false;
            }
        }
        if (w + (ncomp ? 1 : 0) + len >= sizeof(tmp)) {
            return false;
        }
        if (ncomp) {
            tmp[w++] = '/';
        }
        memcpy(tmp + w, s, len);
        w += len;
        ncomp++;
    }
    tmp[w] = '\0';
    if (ncomp == 0) {
        return false;
    }
    const char *dot = strrchr(tmp, '.');
    if (!dot || (strcasecmp(dot, ".epub") != 0 &&
                 strcasecmp(dot, ".txt") != 0)) {
        return false;
    }
    if (strlen(tmp) >= clean_sz) {
        return false;
    }
    strcpy(clean, tmp);
    int k = snprintf(abs_path, abs_sz, "%s/%s", LIB_MOUNT_POINT, tmp);
    return k > 0 && (size_t)k < abs_sz;
}

/* Percent-encode cho header X-Book-Filename: giu [A-Za-z0-9._/-],
 * con lai %XX (byte UTF-8 cua ten tieng Viet cung encode tung
 * byte — server unquote dung lai). */
static void url_encode(const char *in, char *out, size_t out_sz) {
    static const char HEX[] = "0123456789ABCDEF";
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p;
         p++) {
        unsigned char c = *p;
        bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '.' ||
                    c == '_' || c == '/';
        if (keep) {
            if (w + 1 >= out_sz) {
                break;
            }
            out[w++] = (char)c;
        } else {
            if (w + 3 >= out_sz) {
                break;
            }
            out[w++] = '%';
            out[w++] = HEX[c >> 4];
            out[w++] = HEX[c & 15];
        }
    }
    if (out_sz) {
        out[w] = '\0';
    }
}

/* Tai 1 file tu the len portal: POST /api/v1/upload, body THO la
 * dung byte file, ten o header X-Book-Filename (da encode).
 * Tra HTTP status hoac -1 khi loi van chuyen/ghi. */
static int upload_book(const char *abs_path, const char *rel_name,
                       uint32_t size) {
    char url[320];
    if (!build_url(url, sizeof(url), "/api/v1/upload")) {
        return -1;
    }
    FILE *f = fopen(abs_path, "rb");
    if (!f) {
        return -1;
    }
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = PORTAL_HTTP_TIMEOUT_MS,
        .buffer_size = PORTAL_IO_BUF,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t cl = esp_http_client_init(&cfg);
    if (!cl) {
        fclose(f);
        return -1;
    }
    set_auth_header(cl);
    esp_http_client_set_header(cl, "Content-Type",
                               "application/octet-stream");
    char enc[512];
    url_encode(rel_name, enc, sizeof(enc));
    esp_http_client_set_header(cl, "X-Book-Filename", enc);
    int status = -1;
    esp_err_t err = esp_http_client_open(cl, (int)size);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "upload \"%s\": mo HTTP loi %s", rel_name,
                 esp_err_to_name(err));
    } else {
        uint8_t *buf = heap_caps_malloc(PORTAL_IO_BUF,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        bool wok = buf != NULL;
        size_t left = size;
        while (wok && left > 0) {
            size_t want = left < (size_t)PORTAL_IO_BUF
                              ? left
                              : (size_t)PORTAL_IO_BUF;
            size_t r = fread(buf, 1, want, f);
            if (r == 0 ||
                esp_http_client_write(cl, (const char *)buf,
                                      (int)r) < 0) {
                wok = false;
                break;
            }
            left -= r;
            wifi_manager_notify_interaction();
        }
        if (buf) heap_caps_free(buf);
        if (wok) {
            esp_http_client_fetch_headers(cl);
            status = (int)esp_http_client_get_status_code(cl);
        }
    }
    esp_http_client_close(cl);
    esp_http_client_cleanup(cl);
    fclose(f);
    wifi_manager_notify_interaction();
    return status;
}

/* Bao ket qua 1 lenh: POST /api/v1/commands/<id>/ack. */
static int ack_command(int id, bool ok, const char *note) {
    char api[64];
    snprintf(api, sizeof(api), "/api/v1/commands/%d/ack", id);
    char esc[160];
    json_escape(esc, sizeof(esc), note ? note : "");
    char body[224];
    snprintf(body, sizeof(body), "{\"ok\":%s,\"note\":\"%s\"}",
             ok ? "true" : "false", esc);
    esp_err_t err = ESP_OK;
    return http_json(HTTP_METHOD_POST, api, body, true, NULL, 0, &err);
}

typedef struct {
    int id;
    char type[12];
    char name[224];
} portal_cmd_t;

/* Lay + thuc thi cac lenh quan ly tu xa dang cho:
 *   delete: chuyen file vao thung rac dung chung /.synctrash;
 *   pull:   POST file len portal (bo qua file .part/do, tran 64 MB).
 * Tra: 0 = da chay het danh sach, -1 = gap 401. */
static int run_commands(int *done_out, int *failed_out,
                        int *deleted_out) {
    *done_out = *failed_out = *deleted_out = 0;
    char *resp = heap_caps_malloc(PORTAL_RESP_MAX,
                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!resp) {
        return 0;
    }
    esp_err_t err = ESP_OK;
    int status = http_json(HTTP_METHOD_GET, "/api/v1/commands", NULL,
                           true, resp, PORTAL_RESP_MAX, &err);
    if (status == 401) {
        heap_caps_free(resp);
        return -1;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "commands: portal tra HTTP %d (%s)", status,
                 esp_err_to_name(err));
        heap_caps_free(resp);
        return 0;
    }
    portal_cmd_t *cmds = heap_caps_calloc(PORTAL_MAX_COMMANDS, sizeof(*cmds),
                                          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!cmds) {
        heap_caps_free(resp);
        return 0;
    }
    int n = 0;
    cJSON *root = cJSON_Parse(resp);
    const cJSON *arr =
        root ? cJSON_GetObjectItem(root, "commands") : NULL;
    if (cJSON_IsArray(arr)) {
        cJSON *it = NULL;
        cJSON_ArrayForEach(it, arr) {
            if (n >= PORTAL_MAX_COMMANDS) {
                break;
            }
            const cJSON *jid = cJSON_GetObjectItem(it, "id");
            const cJSON *jty = cJSON_GetObjectItem(it, "type");
            const cJSON *jnm = cJSON_GetObjectItem(it, "name");
            if (!cJSON_IsNumber(jid) || !cJSON_IsString(jty) ||
                !cJSON_IsString(jnm)) {
                continue;
            }
            cmds[n].id = (int)jid->valuedouble;
            snprintf(cmds[n].type, sizeof(cmds[n].type), "%s",
                     jty->valuestring);
            snprintf(cmds[n].name, sizeof(cmds[n].name), "%s",
                     jnm->valuestring);
            n++;
        }
    }
    if (root) {
        cJSON_Delete(root);
    }
    heap_caps_free(resp);
    if (n == 0) {
        heap_caps_free(cmds);
        return 0;
    }
    ESP_LOGI(TAG, "portal: %d lenh quan ly tu xa dang cho", n);
    for (int i = 0; i < n; i++) {
        portal_cmd_t *cm = &cmds[i];
        char clean[224], abs_path[288];
        char note_buf[64];
        bool ok = false;
        const char *note = "loi khong ro";
        if (!resolve_cmd_path(cm->name, clean, sizeof(clean),
                              abs_path, sizeof(abs_path))) {
            note = "ten file khong hop le cho may";
            ESP_LOGW(TAG, "lenh %d (%s): ten khong hop le — ack "
                          "failed",
                     cm->id, cm->type);
        } else if (strcmp(cm->type, "delete") == 0) {
            struct stat st;
            if (stat(abs_path, &st) != 0) {
                ok = true;
                note = "da khong con";
                ESP_LOGI(TAG, "lenh xoa %d: \"%s\" da khong con "
                              "tren may",
                         cm->id, clean);
            } else if (trash_move_abs(abs_path, clean) == ESP_OK) {
                ok = true;
                note = "da chuyen vao thung rac";
                (*deleted_out)++;
                library_mark_dirty();
                ESP_LOGI(TAG, "lenh xoa %d: \"%s\" -> thung rac "
                              "/.synctrash",
                         cm->id, clean);
            } else {
                note = "loi chuyen vao thung rac";
                ESP_LOGW(TAG, "lenh xoa %d: \"%s\" THAT BAI", cm->id,
                         clean);
            }
        } else if (strcmp(cm->type, "pull") == 0) {
            struct stat st;
            if (strstr(clean, ".part") != NULL) {
                note = "file dang do (.part) — bo qua";
                ESP_LOGW(TAG, "lenh pull %d: \"%s\" la file do — "
                              "ack failed",
                         cm->id, clean);
            } else if (stat(abs_path, &st) != 0 ||
                       !S_ISREG(st.st_mode)) {
                note = "khong tim thay file";
                ESP_LOGW(TAG, "lenh pull %d: \"%s\" khong con tren "
                              "the",
                         cm->id, clean);
            } else if ((uint64_t)st.st_size >
                       (uint64_t)PORTAL_UPLOAD_MAX) {
                note = "file qua lon (>64MB)";
                ESP_LOGW(TAG, "lenh pull %d: \"%s\" qua lon %lld "
                              "byte",
                         cm->id, clean, (long long)st.st_size);
            } else {
                int ust = upload_book(abs_path, clean,
                                      (uint32_t)st.st_size);
                if (ust == 401) {
                    heap_caps_free(cmds);
                    return -1;
                }
                if (ust == 200) {
                    ok = true;
                    note = "da tai len portal";
                    ESP_LOGI(TAG, "lenh pull %d: \"%s\" da tai len "
                                  "portal",
                             cm->id, clean);
                } else {
                    snprintf(note_buf, sizeof(note_buf),
                             "portal tra HTTP %d", ust);
                    note = note_buf;
                    ESP_LOGW(TAG, "lenh pull %d: \"%s\" upload HTTP "
                                  "%d",
                             cm->id, clean, ust);
                }
            }
        } else {
            note = "lenh khong ho tro";
            ESP_LOGW(TAG, "lenh %d: loai \"%s\" khong ho tro", cm->id,
                     cm->type);
        }
        int ast = ack_command(cm->id, ok, note);
        if (ast == 401) {
            heap_caps_free(cmds);
            return -1;
        }
        if (ast != 200) {
            ESP_LOGW(TAG, "ack lenh %d: HTTP %d", cm->id, ast);
            (*failed_out)++;
        } else if (ok) {
            (*done_out)++;
        } else {
            (*failed_out)++;
        }
    }
    heap_caps_free(cmds);
    return 0;
}

/* --- JOB_REPORT: chi bao cao danh muc --- */
static void do_report(void) {
    if (wifi_manager_get_state() != WIFI_MGR_STATE_CONNECTED) {
        finish(PORTAL_PHASE_ERROR,
               "Chưa có WiFi — bật WiFi trước khi báo cáo", 0, 0);
        return;
    }
    bool retried_401 = false;
    char reg_err[160] = "";
    for (;;) {
        if (ensure_registered(reg_err, sizeof(reg_err)) != 0) {
            finish(PORTAL_PHASE_ERROR, reg_err, 0, 0);
            return;
        }
        set_status("Đang báo cáo danh mục sách lên portal...");
        int r = report_inventory();
        if (r < 0) {
            if (handle_401_reregister(&retried_401, reg_err,
                                      sizeof(reg_err))) {
                continue;
            }
            finish(PORTAL_PHASE_ERROR, reg_err, 0, 0);
            return;
        }
        if (r == 1) {
            finish(PORTAL_PHASE_DONE,
                   "Đã báo cáo danh mục sách lên portal", 0, 0);
        } else {
            finish(PORTAL_PHASE_ERROR,
                   "Báo cáo danh mục lỗi — kiểm tra mạng và thẻ SD", 0,
                   0);
        }
        return;
    }
}

/* --- JOB_UNLINK: Go lien ket + sinh ma may/khoa moi --- */
static void do_unlink(void) {
    bool called = false;
    int status = -1;
    if (portal_is_registered() &&
        wifi_manager_get_state() == WIFI_MGR_STATE_CONNECTED) {
        esp_err_t err = ESP_OK;
        status = http_json(HTTP_METHOD_POST, "/api/v1/unlink", NULL,
                           true, NULL, 0, &err);
        called = true;
    }
    store_portal_t p;
    (void)store_reset_portal(&p);
    apply_portal_record(&p);
    memset(&p, 0, sizeof(p));

    char msg[160];
    if (called && status == 200) {
        snprintf(msg, sizeof(msg), "Đã gỡ liên kết — mã máy mới: %s",
                 s_pt.id_fmt);
    } else if (called) {
        ESP_LOGW(TAG, "unlink: server tra HTTP %d — van doi ma may moi",
                 status);
        snprintf(msg, sizeof(msg),
                 "Đã đổi mã máy mới %s (server chưa xác nhận)",
                 s_pt.id_fmt);
    } else {
        snprintf(msg, sizeof(msg), "Đã đổi mã máy mới: %s",
                 s_pt.id_fmt);
    }
    finish(PORTAL_PHASE_DONE, msg, 0, 0);
}

/* ---------------- Khoi dong job ---------------- */

static void portal_task(void *arg) {
    (void)arg;
    resolve_base_url();
    switch (s_job) {
        case JOB_PULL:
            do_pull();
            break;
        case JOB_UNLINK:
            do_unlink();
            break;
        case JOB_REPORT:
            do_report();
            break;
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

static esp_err_t start_job(job_kind_t job) {
    if (s_task) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_pt.inited) {
        portal_client_init();
    }
    s_job = job;
    portENTER_CRITICAL(&s_mux);
    s_pt.phase = PORTAL_PHASE_RUNNING;
    portEXIT_CRITICAL(&s_mux);
    if (xTaskCreate(portal_task, "portal", 8192, NULL,
                    tskIDLE_PRIORITY + 2, &s_task) != pdPASS) {
        portENTER_CRITICAL(&s_mux);
        s_pt.phase = PORTAL_PHASE_IDLE;
        portEXIT_CRITICAL(&s_mux);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t portal_start_pull(void) {
    set_status("Đang kiểm tra sách mới trên portal...");
    return start_job(JOB_PULL);
}

esp_err_t portal_start_report(void) {
    set_status("Đang báo cáo danh mục sách lên portal...");
    return start_job(JOB_REPORT);
}

esp_err_t portal_start_unlink(void) {
    set_status("Đang gỡ liên kết...");
    return start_job(JOB_UNLINK);
}

void portal_on_wifi_connected(void) {
    if (!s_pt.inited) {
        portal_client_init();
    }
    if (portal_busy()) {
        return;
    }
    ESP_LOGI(TAG, "WiFi vua noi — tu dong dang ky / keo sach portal "
                  "(ma %s)",
             s_pt.id_fmt);
    esp_err_t err = portal_start_pull();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "tu dong dang ky/keo sach: khong bat dau duoc (%s)",
                 esp_err_to_name(err));
    }
}

/* ---------------- Trang PAGE_PORTAL ---------------- */

#define P_MARGIN UI_MARGIN
#define P_BTN_H 96
#define P_BTN1_Y 720
#define P_BTN2_Y 836
#define P_BTN3_Y 952

void portal_enter(void) {
    if (!s_pt.inited) {
        portal_client_init();
    }
    s_unlink_armed = false;
    s_note[0] = '\0';
    resolve_base_url();
    ESP_LOGI(TAG, "vao trang Portal: ma=%s, registered=%d",
             s_pt.id_fmt, portal_is_registered() ? 1 : 0);
}

static ui_rect_t btn1_rect(void) {
    ui_rect_t r = {P_MARGIN, P_BTN1_Y, FB_W - 2 * P_MARGIN, P_BTN_H};
    return r;
}

static ui_rect_t btn2_rect(void) {
    ui_rect_t r = {P_MARGIN, P_BTN2_Y, FB_W - 2 * P_MARGIN, P_BTN_H};
    return r;
}

static ui_rect_t btn3_rect(void) {
    ui_rect_t r = {P_MARGIN, P_BTN3_Y, FB_W - 2 * P_MARGIN, P_BTN_H};
    return r;
}

void portal_render(fb_t *fb) {
    ui_draw_header(fb, "Nhận sách qua Portal",
                   portal_is_registered() ? "Đã liên kết" : "Chưa liên kết");
    const int content_w = UI_CONTENT_W;

    ui_draw_section(fb, P_MARGIN, 128, content_w, "MÃ MÁY CỦA BẠN", NULL);
    ui_rect_t code_card = {P_MARGIN, 162, content_w, 152};
    ui_draw_card_box(fb, code_card, false, false);
    text_draw_centered(fb, &vi_bold_21, FB_W / 2, code_card.y + 22,
                       portal_device_code(), FB_GRAY_BLACK,
                       FB_GRAY_WHITE, 0);

    char base[sizeof(s_pt.base_url)];
    portENTER_CRITICAL(&s_mux);
    snprintf(base, sizeof(base), "%s", s_pt.base_url);
    portEXIT_CRITICAL(&s_mux);
    const char *host_disp = base;
    if (strncmp(host_disp, "https://", 8) == 0) {
        host_disp += 8;
    } else if (strncmp(host_disp, "http://", 7) == 0) {
        host_disp += 7;
    }

    char line[288]; /* base toi 256 B + cau chu: du cho -Wformat-truncation */
    snprintf(line, sizeof(line), "Vào %s, nhập mã này để gửi sách",
             host_disp);
    text_draw_wrapped(fb, &vi_regular_14, code_card.x + 20, code_card.y + 84,
                      code_card.w - 40, vi_regular_14.advance_y, 2, line,
                      FB_GRAY_BLACK, FB_GRAY_WHITE);

    ui_draw_section(fb, P_MARGIN, 334, content_w, "TRẠNG THÁI ĐỒNG BỘ", NULL);
    ui_rect_t st_card = {P_MARGIN, 368, content_w, 316};
    ui_draw_card_box(fb, st_card, false, false);
    const int cx = st_card.x + 20;
    const int cw = st_card.w - 40;
    int y = st_card.y + 18;

    if (portal_key_mismatch()) {
        snprintf(line, sizeof(line),
                 "Lỗi 409 (key_mismatch): mã trùng khoá khác trên server");
    } else if (portal_is_registered()) {
        snprintf(line, sizeof(line), "Đã đăng ký với portal");
    } else {
        snprintf(line, sizeof(line),
                 "Chưa đăng ký (tự đăng ký khi có WiFi)");
    }
    y = text_draw_wrapped(fb, &vi_bold_17, cx, y, cw, vi_bold_17.advance_y,
                          2, line, FB_GRAY_BLACK, FB_GRAY_WHITE);
    y += 8;

    y = text_draw_wrapped(
        fb, &vi_regular_14, cx, y, cw, vi_regular_14.advance_y, 2,
        "Khi có WiFi, máy tự kéo sách vào Books, chạy lệnh từ xa và báo "
        "cáo danh mục.",
        FB_GRAY_BLACK, FB_GRAY_WHITE);
    y += 10;

    char st_copy[sizeof(s_pt.status)];
    portENTER_CRITICAL(&s_mux);
    snprintf(st_copy, sizeof(st_copy), "%s", s_pt.status);
    portEXIT_CRITICAL(&s_mux);
    y = text_draw_wrapped(fb, &vi_regular_14, cx, y, cw,
                          vi_regular_14.advance_y, 2, st_copy,
                          FB_GRAY_BLACK, FB_GRAY_WHITE);
    if (s_note[0]) {
        y += 6;
        text_draw_wrapped(fb, &vi_regular_14, cx, y, cw,
                          vi_regular_14.advance_y, 2, s_note,
                          FB_GRAY_BLACK, FB_GRAY_WHITE);
    }

    bool busy = portal_busy();
    ui_draw_pill(fb, btn1_rect(),
                 busy ? "Đang xử lý..."
                      : (portal_is_registered()
                             ? "Kiểm tra sách mới"
                             : "Đăng ký & kiểm tra sách"),
                 true, busy);
    ui_draw_pill(fb, btn2_rect(),
                 busy ? "Đang báo cáo..." : "Báo cáo danh mục", false, busy);
    ui_draw_pill(fb, btn3_rect(),
                 s_unlink_armed ? "Chạm lại để XÁC NHẬN gỡ liên kết"
                                : "Gỡ liên kết",
                 s_unlink_armed, busy);
}

portal_action_t portal_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return PORTAL_ACT_BACK;
    }
    if (ui_rect_contains(btn1_rect(), x, y)) {
        if (portal_busy()) {
            return PORTAL_ACT_NONE;
        }
        s_unlink_armed = false;
        esp_err_t err = portal_start_pull();
        if (err == ESP_OK) {
            snprintf(s_note, sizeof(s_note), "Đang kiểm tra...");
        } else {
            snprintf(s_note, sizeof(s_note),
                     "Không bắt đầu kiểm tra được: %s",
                     esp_err_to_name(err));
        }
        return PORTAL_ACT_CHANGED;
    }
    if (ui_rect_contains(btn2_rect(), x, y)) {
        if (portal_busy()) {
            return PORTAL_ACT_NONE;
        }
        s_unlink_armed = false;
        esp_err_t err = portal_start_report();
        if (err == ESP_OK) {
            snprintf(s_note, sizeof(s_note), "Đang báo cáo danh mục...");
        } else {
            snprintf(s_note, sizeof(s_note),
                     "Không bắt đầu báo cáo được: %s",
                     esp_err_to_name(err));
        }
        return PORTAL_ACT_CHANGED;
    }
    if (ui_rect_contains(btn3_rect(), x, y)) {
        if (portal_busy()) {
            return PORTAL_ACT_NONE;
        }
        if (!s_unlink_armed) {
            s_unlink_armed = true;
            snprintf(s_note, sizeof(s_note),
                     "Gỡ liên kết sẽ thu hồi máy trên portal và tạo mã "
                     "máy mới");
            return PORTAL_ACT_CHANGED;
        }
        s_unlink_armed = false;
        esp_err_t err = portal_start_unlink();
        snprintf(s_note, sizeof(s_note),
                 err == ESP_OK ? "Đang gỡ liên kết..."
                               : "Không bắt đầu gỡ được");
        return PORTAL_ACT_CHANGED;
    }
    return PORTAL_ACT_NONE;
}
