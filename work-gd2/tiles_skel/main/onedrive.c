// onedrive.c — xem onedrive.h.
#include "onedrive.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "library.h" /* LIB_MOUNT_POINT */
#include "nvs.h"
#include "wifi_manager.h"

static const char *TAG = "onedrive";

#define OD_NVS_NS "cloud"
#define OD_CONFIG_PATH LIB_MOUNT_POINT "/onedrive.txt"
#define OD_AUTH_BASE \
    "https://login.microsoftonline.com/consumers/oauth2/v2.0"
#define OD_GRAPH_BASE "https://graph.microsoft.com/v1.0"
/* Scope xin o devicecode: "Files.ReadWrite offline_access" */
#define OD_HTTP_TIMEOUT_MS 20000
#define OD_RESP_MAX (512 * 1024)
#define OD_ACCESS_MAX 4096
#define OD_REFRESH_MAX 1024
#define OD_FOLDER_ENC "Metalio%20Books"
#define OD_ROOT_PREFIX "/drive/root:/" OD_FOLDER_NAME

/* ---------------- Trang thai ---------------- */

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
/* Trang thai (5584 B, rieng access[] da 4096 B): cap phat PSRAM trong
 * onedrive_init() (lan RAM 30/11 — truoc day la .data tinh an RAM
 * noi). onedrive_init chay tu mirror_init o app_main, truoc moi
 * duong dung khac; gia tri mac dinh (auth=UNLINKED, verify_url) duoc
 * dat lai trong init thay cho khoi tao tinh truoc day. */
static struct {
    od_auth_state_t auth;
    char message[160];
    char user_code[24];
    char verify_url[96];
    int seconds_left;
    char account[96];
    char refresh[OD_REFRESH_MAX]; /* KHONG log */
    char access[OD_ACCESS_MAX];   /* KHONG log */
    int64_t access_exp_s;         /* esp_timer, giay */
    char client_id[64];
    bool client_id_tried;
    bool auth_cancel;
} *s_od;
static TaskHandle_t s_auth_task;

static void set_message(const char *fmt, ...) {
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    portENTER_CRITICAL(&s_mux);
    snprintf(s_od->message, sizeof(s_od->message), "%s", buf);
    portEXIT_CRITICAL(&s_mux);
}

static void set_auth(od_auth_state_t st) {
    portENTER_CRITICAL(&s_mux);
    s_od->auth = st;
    portEXIT_CRITICAL(&s_mux);
}

/* ---------------- Cau hinh client_id ---------------- */

/* Doc client_id tu dong 1 cua /sdcard/onedrive.txt (chi doc lai
 * khi chua tim thay — the co the cam sau luc boot). */
static void resolve_client_id(void) {
    portENTER_CRITICAL(&s_mux);
    bool have = s_od->client_id[0] != '\0';
    portEXIT_CRITICAL(&s_mux);
    if (have || !library_is_mounted()) {
        return;
    }
    FILE *f = fopen(OD_CONFIG_PATH, "r");
    if (!f) {
        return;
    }
    char line[sizeof(s_od->client_id)] = "";
    if (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        /* Cat khoang trang hai dau. */
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        size_t n = strlen(s);
        while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) {
            s[--n] = '\0';
        }
        if (n > 0) {
            portENTER_CRITICAL(&s_mux);
            snprintf(s_od->client_id, sizeof(s_od->client_id), "%s", s);
            portEXIT_CRITICAL(&s_mux);
            ESP_LOGI(TAG, "da nap client_id tu /sdcard/onedrive.txt "
                          "(%u ky tu)",
                     (unsigned)n);
        }
    }
    fclose(f);
}

bool onedrive_configured(void) {
    resolve_client_id();
    portENTER_CRITICAL(&s_mux);
    bool ok = s_od->client_id[0] != '\0';
    portEXIT_CRITICAL(&s_mux);
    return ok;
}

/* ---------------- NVS token ---------------- */

static void nvs_save_token(void) {
    nvs_handle_t h;
    if (nvs_open(OD_NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "khong mo duoc NVS de luu token");
        return;
    }
    portENTER_CRITICAL(&s_mux);
    char refresh[OD_REFRESH_MAX];
    char account[sizeof(s_od->account)];
    snprintf(refresh, sizeof(refresh), "%s", s_od->refresh);
    snprintf(account, sizeof(account), "%s", s_od->account);
    portEXIT_CRITICAL(&s_mux);
    (void)nvs_set_str(h, "od_refresh", refresh);
    (void)nvs_set_str(h, "od_account", account);
    (void)nvs_commit(h);
    nvs_close(h);
    memset(refresh, 0, sizeof(refresh));
}

static void nvs_clear_token(void) {
    nvs_handle_t h;
    if (nvs_open(OD_NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    (void)nvs_erase_key(h, "od_refresh");
    (void)nvs_erase_key(h, "od_account");
    (void)nvs_commit(h);
    nvs_close(h);
}

void onedrive_init(void) {
    if (!s_od) {
        s_od = heap_caps_calloc(1, sizeof(*s_od),
                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_od) {
            s_od->auth = OD_AUTH_UNLINKED;
            snprintf(s_od->verify_url, sizeof(s_od->verify_url),
                     "https://microsoft.com/link");
        }
    }
    if (!s_od) {
        ESP_LOGE(TAG, "khoi tao: khong cap phat duoc trang thai "
                      "(PSRAM)");
        return;
    }
    nvs_handle_t h;
    if (nvs_open(OD_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(s_od->refresh);
        if (nvs_get_str(h, "od_refresh", s_od->refresh, &n) == ESP_OK &&
            s_od->refresh[0]) {
            s_od->auth = OD_AUTH_LINKED;
        }
        n = sizeof(s_od->account);
        (void)nvs_get_str(h, "od_account", s_od->account, &n);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "khoi tao: %s%s", onedrive_is_linked()
                                        ? "da lien ket OneDrive "
                                        : "chua lien ket OneDrive",
             onedrive_is_linked() ? s_od->account : "");
    resolve_client_id();
}

bool onedrive_is_linked(void) {
    portENTER_CRITICAL(&s_mux);
    bool ok = s_od->refresh[0] != '\0';
    portEXIT_CRITICAL(&s_mux);
    return ok;
}

const char *onedrive_account(void) {
    return s_od->account;
}

od_auth_state_t onedrive_auth_state(void) {
    portENTER_CRITICAL(&s_mux);
    od_auth_state_t st = s_od->auth;
    portEXIT_CRITICAL(&s_mux);
    return st;
}

const char *onedrive_auth_user_code(void) {
    return s_od->user_code;
}

const char *onedrive_auth_verify_url(void) {
    return s_od->verify_url;
}

int onedrive_auth_seconds_left(void) {
    portENTER_CRITICAL(&s_mux);
    int s = s_od->seconds_left;
    portEXIT_CRITICAL(&s_mux);
    return s;
}

const char *onedrive_auth_message(void) {
    return s_od->message;
}

/* ---------------- HTTP helpers ---------------- */

typedef struct {
    char *buf; /* heap PSRAM, tu phong */
    size_t len;
    size_t cap;
    bool overflow;
} resp_dyn_t;

static esp_err_t resp_dyn_handler(esp_http_client_event_t *evt) {
    if (evt->event_id != HTTP_EVENT_ON_DATA || evt->data_len <= 0) {
        return ESP_OK;
    }
    resp_dyn_t *acc = (resp_dyn_t *)evt->user_data;
    size_t need = acc->len + (size_t)evt->data_len + 1;
    if (need > acc->cap) {
        size_t ncap = acc->cap ? acc->cap : 8192;
        while (ncap < need) {
            ncap *= 2;
        }
        if (ncap > OD_RESP_MAX + 1) {
            acc->overflow = true;
            return ESP_OK;
        }
        char *nb = (char *)heap_caps_realloc(acc->buf, ncap,
                                             MALLOC_CAP_SPIRAM |
                                                 MALLOC_CAP_8BIT);
        if (!nb) {
            nb = (char *)realloc(acc->buf, ncap);
        }
        if (!nb) {
            acc->overflow = true;
            return ESP_OK;
        }
        acc->buf = nb;
        acc->cap = ncap;
    }
    memcpy(acc->buf + acc->len, evt->data, (size_t)evt->data_len);
    acc->len += (size_t)evt->data_len;
    acc->buf[acc->len] = '\0';
    return ESP_OK;
}

/* Mot request HTTP(S) tra than phan hoi vao resp (caller free).
 * auth=true: kem "Authorization: Bearer <access>". form=true:
 * Content-Type x-www-form-urlencoded (body da ma hoa san).
 * Tra HTTP status (>0) hoac -1 khi loi van chuyen (*err_out). */
static int http_req(const char *url, esp_http_client_method_t method,
                    const char *body, bool form, bool auth,
                    char **resp_out, esp_err_t *err_out) {
    if (resp_out) *resp_out = NULL;
    resp_dyn_t acc = {0};
    esp_http_client_config_t cfg = {
        .url = url,
        .method = method,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = OD_HTTP_TIMEOUT_MS,
        .event_handler = resp_dyn_handler,
        .user_data = &acc,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t cl = esp_http_client_init(&cfg);
    if (!cl) {
        if (err_out) *err_out = ESP_ERR_NO_MEM;
        return -1;
    }
    if (auth) {
        char hdr[OD_ACCESS_MAX + 32];
        portENTER_CRITICAL(&s_mux);
        snprintf(hdr, sizeof(hdr), "Bearer %s", s_od->access);
        portEXIT_CRITICAL(&s_mux);
        esp_http_client_set_header(cl, "Authorization", hdr);
        memset(hdr, 0, sizeof(hdr));
    }
    if (body) {
        esp_http_client_set_header(
            cl, "Content-Type",
            form ? "application/x-www-form-urlencoded"
                 : "application/json");
        esp_http_client_set_post_field(cl, body, (int)strlen(body));
    }
    esp_err_t err = esp_http_client_perform(cl);
    int status = -1;
    if (err == ESP_OK) {
        status = (int)esp_http_client_get_status_code(cl);
    } else {
        ESP_LOGW(TAG, "HTTP %s loi %s (url %.60s...)",
                 method == HTTP_METHOD_GET ? "GET" : "POST",
                 esp_err_to_name(err), url);
    }
    esp_http_client_cleanup(cl);
    wifi_manager_notify_interaction();
    if (acc.overflow) {
        ESP_LOGW(TAG, "HTTP: phan hoi vuot tran %d byte", OD_RESP_MAX);
        free(acc.buf);
        if (err_out) *err_out = ESP_ERR_INVALID_SIZE;
        return -1;
    }
    if (resp_out) {
        *resp_out = acc.buf;
    } else {
        free(acc.buf);
    }
    if (err_out) *err_out = err;
    return status;
}

/* Trich chuoi loi "error" trong JSON loi cua Microsoft. */
static void json_error_code(const char *resp, char *out, size_t sz) {
    out[0] = '\0';
    if (!resp) {
        return;
    }
    cJSON *root = cJSON_Parse(resp);
    if (!root) {
        return;
    }
    const cJSON *e = cJSON_GetObjectItemCaseSensitive(root, "error");
    if (cJSON_IsString(e) && e->valuestring) {
        snprintf(out, sz, "%s", e->valuestring);
    } else if (cJSON_IsObject(e)) {
        const cJSON *code =
            cJSON_GetObjectItemCaseSensitive(e, "code");
        if (cJSON_IsString(code) && code->valuestring) {
            snprintf(out, sz, "%s", code->valuestring);
        }
    }
    cJSON_Delete(root);
}

/* ---------------- Token ---------------- */

static int64_t now_s(void) {
    return esp_timer_get_time() / 1000000;
}

/* Luu cap token tu JSON phan hoi token endpoint. Tra true khi co
 * access_token hop le. Refresh token chi thay khi server cap moi. */
static bool store_tokens(const char *resp) {
    cJSON *root = cJSON_Parse(resp ? resp : "");
    if (!root) {
        return false;
    }
    const cJSON *at =
        cJSON_GetObjectItemCaseSensitive(root, "access_token");
    const cJSON *rt =
        cJSON_GetObjectItemCaseSensitive(root, "refresh_token");
    const cJSON *ex =
        cJSON_GetObjectItemCaseSensitive(root, "expires_in");
    bool ok = cJSON_IsString(at) && at->valuestring;
    if (ok) {
        int expires = cJSON_IsNumber(ex) ? ex->valueint : 3600;
        portENTER_CRITICAL(&s_mux);
        snprintf(s_od->access, sizeof(s_od->access), "%s",
                 at->valuestring);
        if (cJSON_IsString(rt) && rt->valuestring) {
            snprintf(s_od->refresh, sizeof(s_od->refresh), "%s",
                     rt->valuestring);
        }
        s_od->access_exp_s = now_s() + expires;
        portEXIT_CRITICAL(&s_mux);
        if (cJSON_IsString(rt) && rt->valuestring) {
            nvs_save_token();
        }
    }
    cJSON_Delete(root);
    return ok;
}

/* POST token endpoint voi body form cho san; thanh cong thi
 * store_tokens da chay. Tra HTTP status hoac -1. */
static int token_post(const char *body, char **resp_out) {
    char url[192];
    snprintf(url, sizeof(url), "%s/token", OD_AUTH_BASE);
    return http_req(url, HTTP_METHOD_POST, body, true, false, resp_out,
                    NULL);
}

/* Dam bao access token con dung duoc (refresh neu sap het han).
 * Goi tu task nen (engine / auth). */
static esp_err_t ensure_access_token(void) {
    portENTER_CRITICAL(&s_mux);
    bool have = s_od->access[0] != '\0';
    int64_t exp = s_od->access_exp_s;
    char refresh[OD_REFRESH_MAX];
    char cid[sizeof(s_od->client_id)];
    snprintf(refresh, sizeof(refresh), "%s", s_od->refresh);
    snprintf(cid, sizeof(cid), "%s", s_od->client_id);
    portEXIT_CRITICAL(&s_mux);
    if (have && exp - now_s() > 60) {
        memset(refresh, 0, sizeof(refresh));
        return ESP_OK;
    }
    if (!refresh[0]) {
        memset(refresh, 0, sizeof(refresh));
        return ESP_ERR_INVALID_STATE; /* chua lien ket */
    }
    if (!cid[0]) {
        memset(refresh, 0, sizeof(refresh));
        return ESP_ERR_NOT_FOUND; /* thieu client_id */
    }
    char body[OD_REFRESH_MAX + 256];
    snprintf(body, sizeof(body),
             "client_id=%s&grant_type=refresh_token&refresh_token=%s",
             cid, refresh);
    memset(refresh, 0, sizeof(refresh));
    char *resp = NULL;
    int status = token_post(body, &resp);
    bool ok = status == 200 && resp && store_tokens(resp);
    if (!ok) {
        char code[64];
        json_error_code(resp, code, sizeof(code));
        ESP_LOGW(TAG, "refresh token loi: HTTP %d (%s)", status, code);
        if (strcmp(code, "invalid_grant") == 0) {
            /* Refresh token da chet: phai lien ket lai tu dau. */
            portENTER_CRITICAL(&s_mux);
            s_od->refresh[0] = '\0';
            s_od->access[0] = '\0';
            s_od->auth = OD_AUTH_UNLINKED;
            portEXIT_CRITICAL(&s_mux);
            nvs_clear_token();
            set_message("Phiên OneDrive đã hết hạn — hãy liên kết lại");
        }
    }
    free(resp);
    return ok ? ESP_OK : ESP_FAIL;
}

/* GET /me -> email/UPN de hien tren trang. */
static void fetch_account(void) {
    char url[128];
    snprintf(url, sizeof(url), "%s/me?$select=mail,userPrincipalName",
             OD_GRAPH_BASE);
    char *resp = NULL;
    int status = http_req(url, HTTP_METHOD_GET, NULL, false, true,
                          &resp, NULL);
    if (status == 200 && resp) {
        cJSON *root = cJSON_Parse(resp);
        if (root) {
            const cJSON *mail =
                cJSON_GetObjectItemCaseSensitive(root, "mail");
            const cJSON *upn = cJSON_GetObjectItemCaseSensitive(
                root, "userPrincipalName");
            const cJSON *use =
                (cJSON_IsString(mail) && mail->valuestring &&
                 mail->valuestring[0])
                    ? mail
                    : upn;
            if (cJSON_IsString(use) && use->valuestring) {
                portENTER_CRITICAL(&s_mux);
                snprintf(s_od->account, sizeof(s_od->account), "%s",
                         use->valuestring);
                portEXIT_CRITICAL(&s_mux);
                nvs_save_token();
                ESP_LOGI(TAG, "tai khoan OneDrive: %s", s_od->account);
            }
            cJSON_Delete(root);
        }
    } else {
        ESP_LOGW(TAG, "GET /me loi: HTTP %d", status);
    }
    free(resp);
}

/* ---------------- Luong device code ---------------- */

static void auth_fail(const char *fmt, ...) {
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    portENTER_CRITICAL(&s_mux);
    snprintf(s_od->message, sizeof(s_od->message), "%s", buf);
    s_od->auth = OD_AUTH_ERROR;
    portEXIT_CRITICAL(&s_mux);
    ESP_LOGW(TAG, "lien ket OneDrive loi: %s", buf);
}

static void auth_task(void *arg) {
    (void)arg;
    char cid[sizeof(s_od->client_id)];
    portENTER_CRITICAL(&s_mux);
    snprintf(cid, sizeof(cid), "%s", s_od->client_id);
    s_od->auth_cancel = false;
    portEXIT_CRITICAL(&s_mux);

    char body[512];
    snprintf(body, sizeof(body), "client_id=%s&scope=%s", cid,
             "Files.ReadWrite%20offline_access");
    char url[192];
    snprintf(url, sizeof(url), "%s/devicecode", OD_AUTH_BASE);
    char *resp = NULL;
    int status = http_req(url, HTTP_METHOD_POST, body, true, false,
                          &resp, NULL);
    if (status != 200 || !resp) {
        char code[64];
        json_error_code(resp, code, sizeof(code));
        auth_fail("Xin mã đăng nhập lỗi (HTTP %d, %s)", status, code);
        free(resp);
        s_auth_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    char device_code[512] = "";
    int expires_in = 900, interval = 5;
    cJSON *root = cJSON_Parse(resp);
    free(resp);
    if (!root) {
        auth_fail("Phản hồi devicecode không đọc được");
        s_auth_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    const cJSON *uc =
        cJSON_GetObjectItemCaseSensitive(root, "user_code");
    const cJSON *dc =
        cJSON_GetObjectItemCaseSensitive(root, "device_code");
    const cJSON *vu =
        cJSON_GetObjectItemCaseSensitive(root, "verification_url");
    const cJSON *ei =
        cJSON_GetObjectItemCaseSensitive(root, "expires_in");
    const cJSON *iv =
        cJSON_GetObjectItemCaseSensitive(root, "interval");
    if (cJSON_IsString(uc) && uc->valuestring) {
        portENTER_CRITICAL(&s_mux);
        snprintf(s_od->user_code, sizeof(s_od->user_code), "%s",
                 uc->valuestring);
        portEXIT_CRITICAL(&s_mux);
    }
    if (cJSON_IsString(dc) && dc->valuestring) {
        snprintf(device_code, sizeof(device_code), "%s",
                 dc->valuestring);
    }
    if (cJSON_IsString(vu) && vu->valuestring) {
        portENTER_CRITICAL(&s_mux);
        snprintf(s_od->verify_url, sizeof(s_od->verify_url), "%s",
                 vu->valuestring);
        portEXIT_CRITICAL(&s_mux);
    }
    if (cJSON_IsNumber(ei)) expires_in = ei->valueint;
    if (cJSON_IsNumber(iv)) interval = iv->valueint;
    cJSON_Delete(root);
    if (!device_code[0] || !s_od->user_code[0]) {
        auth_fail("Devicecode thiếu user_code/device_code");
        s_auth_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    portENTER_CRITICAL(&s_mux);
    s_od->seconds_left = expires_in;
    portEXIT_CRITICAL(&s_mux);
    set_auth(OD_AUTH_WAITING);
    set_message("Nhập mã trên điện thoại để liên kết OneDrive");
    ESP_LOGI(TAG, "device code: cho nguoi dung nhap ma (het han %d s)",
             expires_in);

    int waited = 0;
    esp_err_t outcome = ESP_FAIL;
    while (waited < expires_in) {
        /* Ngu theo interval, chia nho de huy duoc + cap nhat dem
         * nguoc cho trang. */
        int slice_total = interval * 2; /* nua giay moi slice */
        for (int s = 0; s < slice_total; s++) {
            vTaskDelay(pdMS_TO_TICKS(500));
            portENTER_CRITICAL(&s_mux);
            bool cancel = s_od->auth_cancel;
            if (s_od->seconds_left > 0) s_od->seconds_left--;
            portEXIT_CRITICAL(&s_mux);
            if (cancel) {
                ESP_LOGI(TAG, "nguoi dung huy cho lien ket");
                set_auth(onedrive_is_linked() ? OD_AUTH_LINKED
                                              : OD_AUTH_UNLINKED);
                set_message("Đã hủy chờ liên kết");
                s_auth_task = NULL;
                vTaskDelete(NULL);
                return;
            }
        }
        waited += interval;
        char tbody[1024];
        snprintf(tbody, sizeof(tbody),
                 "client_id=%s&grant_type=urn:ietf:params:oauth:"
                 "grant-type:device_code&device_code=%s",
                 cid, device_code);
        char *tresp = NULL;
        int tstatus = token_post(tbody, &tresp);
        if (tstatus == 200 && tresp && store_tokens(tresp)) {
            outcome = ESP_OK;
            free(tresp);
            break;
        }
        char code[64];
        json_error_code(tresp, code, sizeof(code));
        free(tresp);
        if (strcmp(code, "authorization_pending") == 0) {
            continue;
        }
        if (strcmp(code, "slow_down") == 0) {
            interval += 5;
            continue;
        }
        if (strcmp(code, "expired_token") == 0) {
            auth_fail("Mã đăng nhập đã hết hạn — hãy thử lại");
        } else if (strcmp(code, "authorization_declined") == 0 ||
                   strcmp(code, "access_denied") == 0) {
            auth_fail("Người dùng đã từ chối liên kết trên Microsoft");
        } else {
            auth_fail("Liên kết lỗi (%s, HTTP %d)", code, tstatus);
        }
        s_auth_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    memset(device_code, 0, sizeof(device_code));
    if (outcome != ESP_OK) {
        auth_fail("Mã đăng nhập đã hết hạn — hãy thử lại");
        s_auth_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    set_auth(OD_AUTH_LINKED);
    set_message("Đã liên kết OneDrive");
    ESP_LOGI(TAG, "lien ket OneDrive THANH CONG");
    fetch_account();
    s_auth_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t onedrive_start_link(void) {
    if (!onedrive_configured()) {
        set_message("Chưa cấu hình client_id (file onedrive.txt)");
        return ESP_ERR_NOT_FOUND;
    }
    if (wifi_manager_get_state() != WIFI_MGR_STATE_CONNECTED) {
        set_message("Cần WiFi đang kết nối để liên kết");
        return ESP_ERR_INVALID_STATE;
    }
    portENTER_CRITICAL(&s_mux);
    od_auth_state_t st = s_od->auth;
    portEXIT_CRITICAL(&s_mux);
    if (st == OD_AUTH_STARTING || st == OD_AUTH_WAITING) {
        return ESP_ERR_INVALID_STATE;
    }
    set_auth(OD_AUTH_STARTING);
    set_message("Đang xin mã đăng nhập...");
    BaseType_t ok = xTaskCreate(auth_task, "od_auth", 8192, NULL, 5,
                                &s_auth_task);
    if (ok != pdPASS) {
        set_auth(OD_AUTH_ERROR);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void onedrive_cancel_link(void) {
    portENTER_CRITICAL(&s_mux);
    s_od->auth_cancel = true;
    portEXIT_CRITICAL(&s_mux);
}

esp_err_t onedrive_unlink(void) {
    portENTER_CRITICAL(&s_mux);
    s_od->refresh[0] = '\0';
    s_od->access[0] = '\0';
    s_od->account[0] = '\0';
    s_od->auth = OD_AUTH_UNLINKED;
    portEXIT_CRITICAL(&s_mux);
    nvs_clear_token();
    set_message("Đã hủy liên kết OneDrive");
    ESP_LOGI(TAG, "da huy lien ket OneDrive (xoa token NVS)");
    return ESP_OK;
}

/* ---------------- Delta + tai file ---------------- */

static bool has_book_ext(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    return strcasecmp(dot, ".epub") == 0 ||
           strcasecmp(dot, ".txt") == 0;
}

static int count_slashes(const char *s) {
    int n = 0;
    for (; *s; s++) {
        if (*s == '/') n++;
    }
    return n;
}

/* Xu ly 1 item cua trang delta. Tra 1 neu da them vao out, 0 neu
 * bo qua (folder / khong phai sach / qua sau / ngoai pham vi). */
static int delta_handle_item(const cJSON *item, od_change_t *out,
                             int cap, int n, bool *anchor_deleted,
                             bool *anchor_seen) {
    const cJSON *j_id = cJSON_GetObjectItemCaseSensitive(item, "id");
    const cJSON *j_name = cJSON_GetObjectItemCaseSensitive(item, "name");
    const cJSON *j_folder =
        cJSON_GetObjectItemCaseSensitive(item, "folder");
    const cJSON *j_deleted =
        cJSON_GetObjectItemCaseSensitive(item, "deleted");
    const cJSON *j_size = cJSON_GetObjectItemCaseSensitive(item, "size");
    const cJSON *j_parent =
        cJSON_GetObjectItemCaseSensitive(item, "parentReference");
    if (cJSON_IsObject(j_folder)) {
        return 0; /* thu muc — con cua no den kem parentReference */
    }
    const char *id =
        (cJSON_IsString(j_id) && j_id->valuestring) ? j_id->valuestring
                                                    : "";
    const char *name = (cJSON_IsString(j_name) && j_name->valuestring)
                           ? j_name->valuestring
                           : "";
    bool deleted = cJSON_IsObject(j_deleted);

    /* Duong dan tuong doi: parentReference.path =
     * "/drive/root:/Metalio Books[/<sub>...]" */
    char rel[OD_PATH_MAX] = "";
    bool have_path = false;
    if (cJSON_IsObject(j_parent)) {
        const cJSON *j_pp =
            cJSON_GetObjectItemCaseSensitive(j_parent, "path");
        if (cJSON_IsString(j_pp) && j_pp->valuestring &&
            strncmp(j_pp->valuestring, OD_ROOT_PREFIX,
                    strlen(OD_ROOT_PREFIX)) == 0) {
            const char *rest = j_pp->valuestring + strlen(OD_ROOT_PREFIX);
            if (name[0]) {
                if (rest[0] == '/') {
                    snprintf(rel, sizeof(rel), "%s/%s", rest + 1, name);
                } else if (rest[0] == '\0') {
                    snprintf(rel, sizeof(rel), "%s", name);
                }
                have_path = rest[0] == '/' || rest[0] == '\0';
            }
        }
    }

    /* File anchor o goc thu muc mirror: chi bao co, khong vao
     * danh sach sach. */
    if (name[0] && strcmp(name, OD_ANCHOR_NAME) == 0 &&
        (!have_path || !strchr(rel, '/'))) {
        if (deleted) {
            *anchor_deleted = true;
        } else {
            *anchor_seen = true;
        }
        return 0;
    }
    if (!deleted && !has_book_ext(name)) {
        return 0;
    }
    if (have_path && count_slashes(rel) > 2) {
        ESP_LOGW(TAG, "delta: bo qua file qua sau (>2 cap): %s", rel);
        return 0;
    }
    if (n >= cap) {
        return -1;
    }
    od_change_t *c = &out[n];
    memset(c, 0, sizeof(*c));
    snprintf(c->path, sizeof(c->path), "%s", have_path ? rel : "");
    snprintf(c->id, sizeof(c->id), "%s", id);
    c->size = cJSON_IsNumber(j_size) ? (uint32_t)j_size->valuedouble
                                     : 0;
    c->deleted = deleted;
    return 1;
}

esp_err_t onedrive_delta(const char *cursor_in, od_change_t *out,
                         int cap, int *n_out, char *cursor_out,
                         size_t cursor_out_sz, bool *resync,
                         bool *anchor_deleted, bool *anchor_seen) {
    *n_out = 0;
    *resync = false;
    *anchor_deleted = false;
    *anchor_seen = false;
    cursor_out[0] = '\0';
    esp_err_t err = ensure_access_token();
    if (err != ESP_OK) {
        return err;
    }
    char url[OD_CURSOR_MAX + 128];
    if (cursor_in && cursor_in[0]) {
        snprintf(url, sizeof(url), "%s", cursor_in);
    } else {
        snprintf(url, sizeof(url), "%s/me/drive/root:/%s:/delta",
                 OD_GRAPH_BASE, OD_FOLDER_ENC);
    }
    int n = 0;
    while (1) {
        char *resp = NULL;
        int status = http_req(url, HTTP_METHOD_GET, NULL, false, true,
                              &resp, NULL);
        if (status == 410) {
            free(resp);
            *resync = true;
            ESP_LOGW(TAG, "delta: cursor hong (410 Gone) — can resync");
            return ESP_OK;
        }
        if (status == 404) {
            free(resp);
            ESP_LOGW(TAG, "delta: khong thay thu muc '%s' tren OneDrive",
                     OD_FOLDER_NAME);
            return ESP_ERR_NOT_FOUND;
        }
        if (status != 200 || !resp) {
            char code[64];
            json_error_code(resp, code, sizeof(code));
            ESP_LOGW(TAG, "delta loi: HTTP %d (%s)", status, code);
            free(resp);
            return ESP_FAIL;
        }
        cJSON *root = cJSON_Parse(resp);
        free(resp);
        if (!root) {
            return ESP_ERR_INVALID_RESPONSE;
        }
        const cJSON *value =
            cJSON_GetObjectItemCaseSensitive(root, "value");
        if (cJSON_IsArray(value)) {
            const cJSON *item;
            cJSON_ArrayForEach(item, value) {
                int r = delta_handle_item(item, out, cap, n,
                                          anchor_deleted, anchor_seen);
                if (r < 0) {
                    cJSON_Delete(root);
                    ESP_LOGW(TAG, "delta: vuot tran %d thay doi", cap);
                    return ESP_ERR_INVALID_SIZE;
                }
                n += r;
            }
        }
        const cJSON *next =
            cJSON_GetObjectItemCaseSensitive(root, "@odata.nextLink");
        const cJSON *dlink =
            cJSON_GetObjectItemCaseSensitive(root, "@odata.deltaLink");
        if (cJSON_IsString(dlink) && dlink->valuestring) {
            snprintf(cursor_out, cursor_out_sz, "%s",
                     dlink->valuestring);
            cJSON_Delete(root);
            break;
        }
        if (cJSON_IsString(next) && next->valuestring) {
            snprintf(url, sizeof(url), "%s", next->valuestring);
            cJSON_Delete(root);
            continue;
        }
        cJSON_Delete(root);
        ESP_LOGW(TAG, "delta: phan hoi thieu nextLink/deltaLink");
        return ESP_ERR_INVALID_RESPONSE;
    }
    *n_out = n;
    ESP_LOGI(TAG, "delta: %d thay doi (anchor seen=%d deleted=%d)", n,
             (int)*anchor_seen, (int)*anchor_deleted);
    return ESP_OK;
}

esp_err_t onedrive_download(const char *remote_id,
                            const char *part_path,
                            uint32_t *out_bytes) {
    *out_bytes = 0;
    esp_err_t err = ensure_access_token();
    if (err != ESP_OK) {
        return err;
    }
    char url[256];
    snprintf(url, sizeof(url), "%s/me/drive/items/%s/content",
             OD_GRAPH_BASE, remote_id);
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 30000,
        .buffer_size = 2048,
        .max_redirection_count = 5,
    };
    esp_http_client_handle_t cl = esp_http_client_init(&cfg);
    if (!cl) {
        return ESP_ERR_NO_MEM;
    }
    char hdr[OD_ACCESS_MAX + 32];
    portENTER_CRITICAL(&s_mux);
    snprintf(hdr, sizeof(hdr), "Bearer %s", s_od->access);
    portEXIT_CRITICAL(&s_mux);
    esp_http_client_set_header(cl, "Authorization", hdr);
    memset(hdr, 0, sizeof(hdr));
    err = esp_http_client_open(cl, 0);
    if (err != ESP_OK) {
        esp_http_client_cleanup(cl);
        return err;
    }
    esp_http_client_fetch_headers(cl);
    int status = (int)esp_http_client_get_status_code(cl);
    if (status != 200) {
        ESP_LOGW(TAG, "download id %.16s...: HTTP %d", remote_id,
                 status);
        esp_http_client_close(cl);
        esp_http_client_cleanup(cl);
        return ESP_FAIL;
    }
    FILE *f = fopen(part_path, "wb");
    if (!f) {
        esp_http_client_close(cl);
        esp_http_client_cleanup(cl);
        return ESP_FAIL;
    }
    /* Buffer doc theo luong 4096 B o PSRAM (lan RAM 30/11 — truoc
     * day la static .bss noi). esp_http_client_read ghi bang CPU,
     * khong DMA, PSRAM an toan. */
    static uint8_t *buf;
    if (!buf) {
        buf = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!buf) {
            esp_http_client_close(cl);
            esp_http_client_cleanup(cl);
            return ESP_ERR_NO_MEM;
        }
    }
    uint32_t total = 0;
    bool io_err = false;
    while (1) {
        int r = esp_http_client_read(cl, (char *)buf, 4096);
        if (r < 0) {
            io_err = true;
            break;
        }
        if (r == 0) {
            break;
        }
        if (fwrite(buf, 1, (size_t)r, f) != (size_t)r) {
            io_err = true;
            break;
        }
        total += (uint32_t)r;
        wifi_manager_notify_interaction();
    }
    fclose(f);
    esp_http_client_close(cl);
    esp_http_client_cleanup(cl);
    if (io_err) {
        return ESP_FAIL;
    }
    *out_bytes = total;
    return ESP_OK;
}
