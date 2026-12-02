// webfile.c — xem webfile.h.
#include "webfile.h"

#include <ctype.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_vfs_fat.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fw_version.h"
#include "library.h"
#include "otaupd.h"
#include "phonelink.h"
#include "psa/crypto.h"
#include "sync_html.h"
#include "syncplan.h"
#include "wifi_manager.h"

static const char *TAG = "webfile";

#define SD_ROOT "/sdcard"
#define BOOKS_DIR "/sdcard/Books"
#define PART_PATH BOOKS_DIR "/.recv.part"
#define MAX_BOOKS_LIST 256
#define NAME_MAX_LEN 152 /* <= LIB_PATH_MAX(192) - "/sdcard/Books/"(14) - 1 */

static httpd_handle_t s_server;
static volatile bool s_lib_dirty;
static char s_last_error[128];
static portMUX_TYPE s_act_mux = portMUX_INITIALIZER_UNLOCKED;
static int64_t s_last_activity_us;

/* Moi hoat dong HTTP: gia han thang idle WiFi (duong STA) + ghi
 * moc cho phien AP (phonelink tinh het han 30 phut tu moc nay). */
static void touch_activity(void) {
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_act_mux);
    s_last_activity_us = now;
    portEXIT_CRITICAL(&s_act_mux);
    wifi_manager_notify_interaction();
}

int64_t webfile_last_activity_us(void) {
    portENTER_CRITICAL(&s_act_mux);
    int64_t v = s_last_activity_us;
    portEXIT_CRITICAL(&s_act_mux);
    return v;
}

static void set_error(const char *msg) {
    snprintf(s_last_error, sizeof(s_last_error), "%s", msg ? msg : "");
    if (msg && msg[0]) {
        ESP_LOGW(TAG, "%s", msg);
    }
}

const char *webfile_last_error(void) { return s_last_error; }
bool webfile_active(void) { return s_server != NULL; }

bool webfile_take_library_dirty(void) {
    bool d = s_lib_dirty;
    s_lib_dirty = false;
    return d;
}

/* --- Tien ich ------------------------------------------------------ */
static bool has_book_ext(const char *name) {
    size_t n = strlen(name);
    if (n > 5 && strcasecmp(name + n - 5, ".epub") == 0) return true;
    if (n > 4 && strcasecmp(name + n - 4, ".txt") == 0) return true;
    return false;
}

/* Lam sach ten file tu ben ngoai: chi giu ten goc (bo thu muc),
 * bo ky tu dieu khien / dau nhay / gach cheo, xu ly ky tu cam cua
 * FAT (: * ? < > |), bo dau cham va khoang trang o cuoi, bat buoc
 * duoi .epub/.txt. Ky tu >= 0x80 (UTF-8 tieng Viet) giu nguyen.
 * normalize=true (dung cho upload): thay ky tu cam FAT bang '_' va
 * cat gon phan than o bien ky tu UTF-8 neu dai qua NAME_MAX_LEN.
 * normalize=false (delete / sync_plan): tu choi ten chua ky tu
 * cam hoac qua NAME_MAX_LEN de khong lech ten doi chieu phia JS. */
static bool sanitize_filename_ex(const char *raw, char *out, size_t out_sz,
                                 bool normalize) {
    if (!raw || out_sz == 0) return false;
    const char *base = raw;
    for (const char *p = raw; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    char tmp[512];
    size_t w = 0;
    for (const char *p = base; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == 0x7F || c == '"' || c == '/' || c == '\\') {
            continue;
        }
        if (c == ':' || c == '*' || c == '?' || c == '<' || c == '>' ||
            c == '|') {
            if (!normalize) return false;
            c = '_';
        }
        if (w + 1 >= sizeof(tmp)) {
            if (!normalize) return false;
            break;
        }
        tmp[w++] = (char)c;
    }
    tmp[w] = '\0';
    while (w > 0 && (tmp[w - 1] == '.' || tmp[w - 1] == ' ')) {
        tmp[--w] = '\0';
    }
    if (w == 0) return false;
    if (strcmp(tmp, ".") == 0 || strcmp(tmp, "..") == 0) return false;
    if (!has_book_ext(tmp)) return false;
    if (w > NAME_MAX_LEN) {
        if (!normalize) return false;
        const char *ext = strrchr(tmp, '.');
        size_t ext_len = strlen(ext);
        if (ext_len >= NAME_MAX_LEN) return false;
        size_t keep = NAME_MAX_LEN - ext_len;
        /* Lui ve bien ky tu UTF-8 (khong cat giua byte 10xxxxxx). */
        while (keep > 0 && ((unsigned char)tmp[keep] & 0xC0) == 0x80) {
            keep--;
        }
        while (keep > 0 && (tmp[keep - 1] == '.' || tmp[keep - 1] == ' ')) {
            keep--;
        }
        if (keep == 0) return false;
        memmove(tmp + keep, ext, ext_len + 1);
        w = keep + ext_len;
    }
    if (w + 1 > out_sz) return false;
    memcpy(out, tmp, w + 1);
    return true;
}

static bool sanitize_filename(const char *raw, char *out, size_t out_sz) {
    return sanitize_filename_ex(raw, out, out_sz, false);
}

static void html_escape(const char *in, char *out, size_t out_sz) {
    size_t w = 0;
    for (const char *p = in; *p; p++) {
        const char *rep = NULL;
        char one[2] = {*p, '\0'};
        switch (*p) {
            case '&': rep = "&amp;"; break;
            case '<': rep = "&lt;"; break;
            case '>': rep = "&gt;"; break;
            case '"': rep = "&quot;"; break;
            default: rep = one; break;
        }
        size_t rl = strlen(rep);
        if (w + rl + 1 > out_sz) break;
        memcpy(out + w, rep, rl);
        w += rl;
    }
    out[w] = '\0';
}

/* Chuoi HTML dung dan (PSRAM). */
typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} dyn_t;

static bool dyn_append(dyn_t *d, const char *s) {
    size_t sl = strlen(s);
    if (d->len + sl + 1 > d->cap) {
        size_t ncap = d->cap ? d->cap : 4096;
        while (ncap < d->len + sl + 1) ncap *= 2;
        if (ncap > 128 * 1024) return false;
        char *nb = heap_caps_realloc(d->buf, ncap, MALLOC_CAP_SPIRAM);
        if (!nb) return false;
        d->buf = nb;
        d->cap = ncap;
    }
    memcpy(d->buf + d->len, s, sl + 1);
    d->len += sl;
    return true;
}

static bool dyn_appendf(dyn_t *d, const char *fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    return dyn_append(d, tmp);
}

/* --- Danh sach sach (quet truc tiep thu muc, khong dung cache
 *     cua library de tranh phu thuoc trang thai UI) ---------------- */
typedef struct {
    char name[NAME_MAX_LEN + 32];
    uint32_t size;
    bool in_books;
} web_book_t;

static int scan_books(web_book_t *out, int max) {
    int count = 0;
    const char *dirs[2] = {SD_ROOT, BOOKS_DIR};
    for (int di = 0; di < 2 && count < max; di++) {
        DIR *dir = opendir(dirs[di]);
        if (!dir) continue;
        struct dirent *ent;
        while ((ent = readdir(dir)) != NULL && count < max) {
            if (!has_book_ext(ent->d_name)) continue;
            size_t nl = strlen(ent->d_name);
            if (nl >= sizeof(out[count].name)) continue;
            char path[384];
            snprintf(path, sizeof(path), "%s/%s", dirs[di], ent->d_name);
            struct stat st;
            if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            memcpy(out[count].name, ent->d_name, nl + 1);
            out[count].size = (uint32_t)st.st_size;
            out[count].in_books = di == 1;
            count++;
        }
        closedir(dir);
    }
    /* Sap xep theo ten (khong phan biet hoa thuong) — insertion sort,
     * so sach tren the nho. */
    for (int i = 1; i < count; i++) {
        web_book_t key = out[i];
        int j = i - 1;
        while (j >= 0 && strcasecmp(out[j].name, key.name) > 0) {
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = key;
    }
    return count;
}

static uint64_t free_bytes_sd(void) {
    /* Cung benh da thay o library (GD3-B2): tren the 15 GB nay ca
     * esp_vfs_fat_info lan statvfs deu co luc bao 0 byte trong trong
     * khi the doc du lieu binh thuong (f_getfree khong tin duoc).
     * Lay so DUONG tu bat ky duong nao doc duoc; ca hai deu 0/hong
     * -> tra 0 = "khong ro": cong kiem tra o handle_upload se bo qua,
     * ghi that bai that se bi bat o fopen/fwrite nhu thuong. */
    uint64_t total = 0, freeb = 0;
    if (esp_vfs_fat_info(SD_ROOT, &total, &freeb) == ESP_OK &&
        freeb > 0) {
        return freeb;
    }
    struct statvfs sv;
    if (statvfs(SD_ROOT, &sv) == 0) {
        uint64_t f = (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
        if (f > 0) {
            return f;
        }
    }
    return 0;
}

/* --- GET / ---------------------------------------------------------- */
static esp_err_t handle_root(httpd_req_t *req) {
    /* Moc do RAM noi (lan RAM 30/11): phien nang free chi ~35 KB,
     * largest ~21,5 KB — ghi lai de doi chieu sau khi don RAM. */
    ESP_LOGI(TAG, "heap noi dau handle_root GET /: free=%u largest=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(
                 MALLOC_CAP_INTERNAL));
    touch_activity();
    web_book_t *books = heap_caps_malloc(sizeof(web_book_t) * MAX_BOOKS_LIST,
                                         MALLOC_CAP_SPIRAM);
    if (!books) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Het bo nho");
        return ESP_ERR_NO_MEM;
    }
    int n = scan_books(books, MAX_BOOKS_LIST);
    uint64_t freeb = free_bytes_sd();

    dyn_t d = {0};
    bool ok = dyn_append(
        &d,
        "<!DOCTYPE html><html lang=\"vi\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,"
        "initial-scale=1\"><title>Metalio — chép sách</title>"
        "<style>"
        "body{font-family:sans-serif;margin:0 auto;padding:16px;"
        "max-width:720px;font-size:17px;line-height:1.4}"
        "button,input,select{font-size:16px;min-height:44px;"
        "padding:6px 10px}"
        "input[type=file]{max-width:100%}"
        "table{border-collapse:collapse;width:100%}"
        "td,th{border-bottom:1px solid #bbb;padding:8px 4px;"
        "text-align:left;vertical-align:top;word-break:break-all}"
        ".grp{margin:10px 0}"
        "</style></head><body>");
    ok = ok && dyn_appendf(&d, "<h2>Metalio E-Ink 4 Plus</h2>"
                               "<p>Firmware %s · Thẻ còn trống: %llu MB</p>",
                           FW_VERSION_STR,
                           (unsigned long long)(freeb / (1024 * 1024)));
    ok = ok && dyn_append(
        &d,
        "<h3>Tải sách lên (vào thư mục Books)</h3>"
        "<form method=\"post\" action=\"/upload\" "
        "enctype=\"multipart/form-data\">"
        /* Khong dat accept=".epub": iOS coi epub la goi (thu muc) va lam
         * mo file trong trinh chon — Mike 01/12 khong chon duoc file.
         * May chu van loc duoi file khi nhan. */
        "<input type=\"file\" name=\"file\" "
        "required> <button type=\"submit\">Tải lên</button></form>"
        "<h3>Sách trên máy</h3>");
    if (n == 0) {
        ok = ok && dyn_append(&d, "<p>(chưa có sách nào)</p>");
    }
    for (int i = 0; i < n && ok; i++) {
        char esc[NAME_MAX_LEN * 2 + 64];
        html_escape(books[i].name, esc, sizeof(esc));
        ok = dyn_appendf(
            &d,
            "<div style=\"margin:6px 0\">%s <small>(%lu KB%s)</small> "
            "<form method=\"post\" action=\"/delete\" "
            "style=\"display:inline\" "
            "onsubmit=\"return confirm('Xoá sách này?')\">"
            "<input type=\"hidden\" name=\"name\" value=\"%s\">"
            "<button type=\"submit\">Xoá</button></form></div>",
            esc, (unsigned long)(books[i].size / 1024),
            books[i].in_books ? ", Books" : ", gốc thẻ", esc);
    }
    ok = ok && dyn_append(&d, SYNC_SECTION_HTML);
    ok = ok && dyn_appendf(
        &d,
        "<h3>Cập nhật firmware (OTA)</h3>"
        "<p>Phiên bản đang chạy: <code>%s</code></p>"
        "<form method=\"post\" action=\"/ota\" "
        "enctype=\"multipart/form-data\" "
        "onsubmit=\"return confirm('Nạp firmware mới và khởi động lại?')\">"
        "<input type=\"file\" name=\"file\" required> "
        "<button type=\"submit\">Nạp firmware (.bin)</button></form>",
        FW_VERSION_STR);
    ok = ok && dyn_append(&d, "</body></html>");
    heap_caps_free(books);
    if (!ok) {
        heap_caps_free(d.buf);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Het bo nho");
        return ESP_ERR_NO_MEM;
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    /* Gui theo chunk nho (<=2048 B): mot lan httpd_resp_send ~13 KB lam
     * than trang khong ve duoc tren link WiFi cua may (da kiem chung
     * 30/11 ca STA lan SoftAP — headers ve, than treo 0 byte). */
    esp_err_t err = ESP_OK;
    size_t sent = 0;
    while (sent < d.len) {
        size_t piece = d.len - sent;
        if (piece > 2048) piece = 2048;
        err = httpd_resp_send_chunk(req, d.buf + sent, piece);
        if (err != ESP_OK) break;
        sent += piece;
    }
    if (err == ESP_OK) {
        err = httpd_resp_send_chunk(req, NULL, 0);
    }
    ESP_LOGI(TAG, "GET / -> %s (%u sach, trang %u byte, da gui %u)",
             esp_err_to_name(err), (unsigned)n, (unsigned)d.len,
             (unsigned)sent);
    heap_caps_free(d.buf);
    return err;
}

/* --- POST /upload (multipart, ghi theo luong) ---------------------- */
/* Luong doc than request: buf tru truoc, consume dan. */
typedef struct {
    httpd_req_t *req;
    int remaining; /* byte than chua recv */
    int received;  /* tong byte da recv */
    uint8_t buf[1024];
    int len;
} stream_t;

/* Nap them du lieu vao sau phan con lai trong buf (giu nguyen cac
 * byte chua xu ly — can cho cac dau hieu bi cat doi giua 2 chunk). */
static esp_err_t stream_topup(stream_t *s) {
    if (s->remaining <= 0) return ESP_ERR_NOT_FOUND;
    int want = (int)sizeof(s->buf) - s->len;
    if (want <= 0) return ESP_ERR_NO_MEM;
    if (want > s->remaining) want = s->remaining;
    int r = httpd_req_recv(s->req, (char *)s->buf + s->len, want);
    if (r <= 0) {
        ESP_LOGW(TAG, "upload: recv loi %d sau %d byte", r, s->received);
        return ESP_FAIL;
    }
    s->len += r;
    s->remaining -= r;
    s->received += r;
    touch_activity(); /* dang truyen: giu WiFi + phien AP song */
    return ESP_OK;
}

static esp_err_t stream_fill(stream_t *s) {
    if (s->len > 0) return ESP_OK;
    return stream_topup(s);
}

static void stream_consume(stream_t *s, int n) {
    memmove(s->buf, s->buf + n, s->len - n);
    s->len -= n;
}

/* Tim day byte trong buffer (khong vuot qua gioi han hien co). */
static int find_bytes(const uint8_t *buf, int len, const char *needle,
                      int nlen) {
    if (nlen <= 0 || len < nlen) return -1;
    for (int i = 0; i + nlen <= len; i++) {
        if (memcmp(buf + i, needle, nlen) == 0) return i;
    }
    return -1;
}

/* Ghi du lieu upload xuong the QUA STORAGE TASK (library.c):
 * task chuyen trach ghi tung doan <= 4096 byte + fflush, kem hoi
 * phuc cung khi chet timeout. Co che "cua so yen lang" truoc day
 * (ngung doc socket + fwrite truc tiep trong handler httpd) da
 * chet han sau request HTTP dau tien — chan doan sd-idf.md:
 * transfer da descriptor trong ngu canh httpd la tien de loi
 * IDFGH-12983 tren IDF 6.1. Handler chi day du lieu sang task,
 * khong bao gio cham vao duong ghi the nua. */
typedef bool (*mp_write_fn)(const uint8_t *data, int len, void *ctx,
                            int written, char *fail, size_t fail_sz);

static bool mp_parse_boundary(httpd_req_t *req, char *delim, size_t delim_sz,
                              char *needle, size_t needle_sz) {
    char ctype[160];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", ctype,
                                    sizeof(ctype)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Thieu Content-Type");
        return false;
    }
    const char *bp = strstr(ctype, "boundary=");
    if (!bp) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Khong phai multipart");
        return false;
    }
    char boundary[72];
    const char *bs = bp + 9;
    size_t bl = 0;
    if (*bs == '"') {
        bs++;
        const char *be = strchr(bs, '"');
        if (!be) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Boundary hong");
            return false;
        }
        bl = (size_t)(be - bs);
    } else {
        while (bs[bl] && bs[bl] != ';' && bs[bl] != ' ' &&
               bs[bl] != '\t' && bs[bl] != '\r' && bs[bl] != '\n') {
            bl++;
        }
    }
    if (bl == 0 || bl > 70) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Boundary hong");
        return false;
    }
    memcpy(boundary, bs, bl);
    boundary[bl] = '\0';
    snprintf(delim, delim_sz, "--%s", boundary);
    snprintf(needle, needle_sz, "\r\n--%s", boundary);
    return true;
}

static esp_err_t mp_read_part_header(stream_t *s, const char *delim, int dlen,
                                     char *raw_name, size_t raw_sz,
                                     char *fail, size_t fail_sz) {
    /* Pha A: bo qua preamble, tim "--boundary" dau tien kem 2 byte. */
    while (true) {
        int pos = find_bytes(s->buf, s->len, delim, dlen);
        if (pos >= 0 && s->len >= pos + dlen + 2) {
            if (memcmp(s->buf + pos + dlen, "--", 2) == 0) {
                return ESP_ERR_NOT_FOUND;
            }
            if (memcmp(s->buf + pos + dlen, "\r\n", 2) != 0) {
                return ESP_FAIL;
            }
            stream_consume(s, pos + dlen + 2);
            break;
        }
        if (pos > 0) {
            stream_consume(s, pos);
        } else if (pos < 0 && s->len > dlen + 1) {
            stream_consume(s, s->len - (dlen + 1));
            continue;
        }
        if (stream_topup(s) != ESP_OK) {
            snprintf(fail, fail_sz, "khong tim thay phan du lieu upload");
            return ESP_FAIL;
        }
    }

    /* Pha B: header cua part toi "\r\n\r\n" — trich filename. */
    char hdr[2048];
    int hlen = 0;
    while (true) {
        int pos = find_bytes(s->buf, s->len, "\r\n\r\n", 4);
        if (pos >= 0) {
            if (hlen + pos > (int)sizeof(hdr) - 1) {
                snprintf(fail, fail_sz, "header phan upload qua dai");
                return ESP_ERR_NO_MEM;
            }
            memcpy(hdr + hlen, s->buf, pos);
            hlen += pos;
            hdr[hlen] = '\0';
            stream_consume(s, pos + 4);
            break;
        }
        int keep = s->len > 3 ? 3 : s->len;
        int take = s->len - keep;
        if (take > 0) {
            if (hlen + take > (int)sizeof(hdr) - 1) {
                snprintf(fail, fail_sz, "header phan upload qua dai");
                return ESP_ERR_NO_MEM;
            }
            memcpy(hdr + hlen, s->buf, take);
            hlen += take;
            stream_consume(s, take);
        }
        if (stream_topup(s) != ESP_OK) {
            snprintf(fail, fail_sz, "mat ket noi khi doc header file");
            return ESP_FAIL;
        }
    }
    const char *fp = strstr(hdr, "filename=\"");
    if (!fp) {
        ESP_LOGW(TAG, "multipart: part khong co filename — header: %.120s",
                 hdr);
        snprintf(fail, fail_sz, "thieu ten file trong request");
        return ESP_ERR_NOT_FOUND;
    }
    fp += 10;
    const char *fq = strchr(fp, '"');
    if (!fq || fq - fp >= (int)raw_sz) {
        snprintf(fail, fail_sz, "ten file qua dai hoac sai cu phap");
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(raw_name, fp, fq - fp);
    raw_name[fq - fp] = '\0';
    return ESP_OK;
}

static esp_err_t mp_stream_body(stream_t *s, const char *needle, int nlen,
                                mp_write_fn write_fn, void *ctx,
                                int *written_out, char *fail, size_t fail_sz) {
    int written = 0;
    while (true) {
        int pos = find_bytes(s->buf, s->len, needle, nlen);
        if (pos >= 0) {
            if (pos > 0 &&
                !write_fn(s->buf, pos, ctx, written, fail, fail_sz)) {
                *written_out = written;
                return ESP_FAIL;
            }
            written += pos;
            stream_consume(s, pos + nlen);
            break;
        }
        if (s->len > nlen) {
            int safe = s->len - nlen;
            if (!write_fn(s->buf, safe, ctx, written, fail, fail_sz)) {
                *written_out = written;
                return ESP_FAIL;
            }
            written += safe;
            stream_consume(s, safe);
            continue;
        }
        if (stream_topup(s) != ESP_OK) {
            snprintf(fail, fail_sz, "mat ket noi khi dang tai file "
                     "(sau %d byte)", written);
            *written_out = written;
            return ESP_FAIL;
        }
    }
    while (s->remaining > 0) {
        s->len = 0;
        if (stream_fill(s) != ESP_OK) break;
        s->len = 0;
    }
    *written_out = written;
    return ESP_OK;
}

static void mp_drain_req(stream_t *s) {
    while (s->remaining > 0) {
        char junk[512];
        int want = (int)sizeof(junk);
        if (want > s->remaining) want = s->remaining;
        int r = httpd_req_recv(s->req, junk, want);
        if (r <= 0) break;
        s->remaining -= r;
    }
}

static bool upload_mp_write(const uint8_t *data, int len, void *ctx,
                            int written, char *fail, size_t fail_sz) {
    (void)ctx;
    if (!storage_write(data, len)) {
        int se = storage_last_errno();
        ESP_LOGE(TAG, "upload: ghi the loi sau %d byte (errno %d: %s)",
                 written, se, strerror(se));
        snprintf(fail, fail_sz, "ghi the loi sau %d byte (errno %d: %s)",
                 written, se, strerror(se));
        return false;
    }
    return true;
}

static esp_err_t handle_upload(httpd_req_t *req) {
    touch_activity();
    char delim[80], needle[84];
    if (!mp_parse_boundary(req, delim, sizeof(delim), needle, sizeof(needle))) {
        return ESP_FAIL;
    }
    int dlen = (int)strlen(delim);
    int nlen = (int)strlen(needle);

    int total = req->content_len;
    uint64_t freeb = free_bytes_sd();
    ESP_LOGI(TAG, "POST /upload: content-length %d, the con trong %llu "
                  "byte%s",
             total, (unsigned long long)freeb,
             freeb == 0 ? " (khong ro — bo qua cong kiem tra)" : "");
    if (total <= 0 || (freeb > 0 && (uint64_t)total + 65536 > freeb)) {
        httpd_resp_set_status(req, "507 Insufficient Storage");
        httpd_resp_send(req, "The khong du cho", HTTPD_RESP_USE_STRLEN);
        return ESP_FAIL;
    }
    mkdir(BOOKS_DIR, 0775);

    stream_t s = {.req = req, .remaining = total, .received = 0, .len = 0};
    char clean[NAME_MAX_LEN + 32] = "";
    char raw[512] = "";
    bool stor_open = false;
    int written = 0;
    char fail[160] = "";

    esp_err_t err = mp_read_part_header(&s, delim, dlen, raw, sizeof(raw),
                                        fail, sizeof(fail));
    if (err != ESP_OK) goto done;

    if (!sanitize_filename_ex(raw, clean, sizeof(clean), true)) {
        ESP_LOGW(TAG, "upload: ten file khong hop le: \"%s\"", raw);
        snprintf(fail, sizeof(fail), "ten file hoac duoi khong hop le "
                 "(chi nhan .epub/.txt)");
        err = ESP_ERR_INVALID_ARG;
        goto done;
    }
    ESP_LOGI(TAG, "upload: nhan file \"%s\"", clean);

    /* Pha C: ghi du lieu qua storage task (DMA noi, khong bounce). */
    if (!storage_begin(PART_PATH)) {
        int se = storage_last_errno();
        ESP_LOGE(TAG, "upload: storage khong mo duoc %s (errno %d: "
                      "%s)", PART_PATH, se, strerror(se));
        snprintf(fail, sizeof(fail), "khong mo duoc file tam tren the "
                 "(errno %d: %s)", se, strerror(se));
        err = ESP_FAIL;
        goto done;
    }
    stor_open = true;
    err = mp_stream_body(&s, needle, nlen, upload_mp_write, NULL,
                         &written, fail, sizeof(fail));

done:
    if (stor_open) {
        bool send_ok = storage_end(err == ESP_OK);
        stor_open = false;
        if (err == ESP_OK && !send_ok) {
            int se = storage_last_errno();
            ESP_LOGE(TAG, "upload: dong phien ghi the LOI (errno "
                          "%d: %s)", se, strerror(se));
            snprintf(fail, sizeof(fail), "dong file tren the loi "
                     "(errno %d: %s)", se, strerror(se));
            err = ESP_FAIL;
        }
    }
    if (err == ESP_OK) {
        char final_path[256];
        snprintf(final_path, sizeof(final_path), "%s/%s", BOOKS_DIR, clean);
        unlink(final_path);
        if (rename(PART_PATH, final_path) != 0) {
            ESP_LOGE(TAG, "upload: doi ten %s -> %s THAT BAI "
                          "(errno %d: %s)", PART_PATH, final_path,
                     errno, strerror(errno));
            snprintf(fail, sizeof(fail), "doi ten file tren the loi "
                     "(errno %d: %s)", errno, strerror(errno));
            unlink(PART_PATH);
            err = ESP_FAIL;
        }
    } else {
        unlink(PART_PATH);
        mp_drain_req(&s);
    }
    if (err == ESP_OK) {
        s_lib_dirty = true;
        library_mark_dirty();
        ESP_LOGI(TAG, "POST /upload -> OK: \"%s\" %d byte vao Books",
                 clean, written);
        httpd_resp_set_status(req, "303 See Other");
        httpd_resp_set_hdr(req, "Location", "/");
        httpd_resp_send(req, NULL, 0);
    } else {
        ESP_LOGW(TAG, "POST /upload -> LOI %s (da ghi %d byte)",
                 esp_err_to_name(err), written);
        if (fail[0]) {
            char msg[200];
            snprintf(msg, sizeof(msg), "Tai len that bai: %s", fail);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, msg);
        } else {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                "Tai len that bai");
        }
    }
    return err;
}

/* --- POST /ota (nap firmware .bin qua otaupd task RAM noi) ----------- */
static bool has_bin_ext(const char *raw) {
    const char *base = raw;
    for (const char *p = raw; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    size_t n = strlen(base);
    return n > 4 && strcasecmp(base + n - 4, ".bin") == 0;
}

static bool ota_mp_write(const uint8_t *data, int len, void *ctx,
                         int written, char *fail, size_t fail_sz) {
    (void)ctx;
    (void)written;
    return otaupd_local_write(data, (size_t)len, fail, fail_sz) == ESP_OK;
}

static esp_err_t handle_ota(httpd_req_t *req) {
    touch_activity();
    char delim[80], needle[84];
    if (!mp_parse_boundary(req, delim, sizeof(delim), needle, sizeof(needle))) {
        return ESP_FAIL;
    }
    int dlen = (int)strlen(delim);
    int nlen = (int)strlen(needle);
    int total = req->content_len;
    if (total <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Thieu du lieu");
        return ESP_FAIL;
    }

    stream_t s = {.req = req, .remaining = total, .received = 0, .len = 0};
    char raw[512] = "";
    char fail[160] = "";
    char new_ver[24] = "";
    bool ota_open = false;
    int written = 0;

    esp_err_t err = mp_read_part_header(&s, delim, dlen, raw, sizeof(raw),
                                        fail, sizeof(fail));
    if (err != ESP_OK) goto done;

    if (!has_bin_ext(raw)) {
        snprintf(fail, sizeof(fail), "chi nhan file firmware .bin");
        err = ESP_ERR_INVALID_ARG;
        goto done;
    }
    ESP_LOGI(TAG, "POST /ota: bat dau nap \"%s\" (content-length %d)",
             raw, total);
    err = otaupd_local_begin(fail, sizeof(fail));
    if (err != ESP_OK) goto done;
    ota_open = true;

    err = mp_stream_body(&s, needle, nlen, ota_mp_write, NULL,
                         &written, fail, sizeof(fail));

done:
    if (ota_open) {
        esp_err_t eerr = otaupd_local_end(err == ESP_OK, new_ver,
                                          sizeof(new_ver), fail, sizeof(fail));
        if (err == ESP_OK && eerr != ESP_OK) {
            err = eerr;
        }
    }
    if (err == ESP_OK) {
        char body[512];
        snprintf(body, sizeof(body),
                 "<!DOCTYPE html><html lang=\"vi\"><head><meta charset=\"utf-8\">"
                 "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
                 "<title>OTA thành công</title></head><body>"
                 "<h3>Đã nạp firmware thành công</h3>"
                 "<p>Phiên bản mới: <b>%s</b> (%d byte). Máy đang khởi động lại…</p>"
                 "<p><a href=\"/\">Quay lại trang chính</a></p>"
                 "</body></html>",
                 new_ver[0] ? new_ver : "?", written);
        httpd_resp_set_type(req, "text/html; charset=utf-8");
        httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
        ESP_LOGW(TAG, "POST /ota -> OK (%d byte, ver=%s) — kich khoi dong lai",
                 written, new_ver[0] ? new_ver : "?");
        otaupd_local_trigger_reboot();
    } else {
        mp_drain_req(&s);
        ESP_LOGW(TAG, "POST /ota -> LOI %s (%s)",
                 esp_err_to_name(err), fail[0] ? fail : "?");
        char msg[200];
        snprintf(msg, sizeof(msg), "Nap OTA that bai: %s",
                 fail[0] ? fail : esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, msg);
    }
    return err;
}

/* --- POST /delete ---------------------------------------------------- */
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(const char *in, char *out, size_t out_sz) {
    size_t w = 0;
    for (size_t i = 0; in[i] && w + 1 < out_sz; i++) {
        if (in[i] == '%' && hexval(in[i + 1]) >= 0 &&
            hexval(in[i + 2]) >= 0) {
            out[w++] = (char)(hexval(in[i + 1]) * 16 + hexval(in[i + 2]));
            i += 2;
        } else if (in[i] == '+') {
            out[w++] = ' ';
        } else {
            out[w++] = in[i];
        }
    }
    out[w] = '\0';
}

static esp_err_t handle_delete(httpd_req_t *req) {
    touch_activity();
    char body[512];
    int total = req->content_len;
    if (total <= 0 || total >= (int)sizeof(body)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Than hong");
        return ESP_FAIL;
    }
    int got = 0;
    while (got < total) {
        int r = httpd_req_recv(req, body + got, total - got);
        if (r <= 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Doc than loi");
            return ESP_FAIL;
        }
        got += r;
    }
    body[total] = '\0';
    const char *np = strstr(body, "name=");
    if (!np) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Thieu name");
        return ESP_FAIL;
    }
    np += 5;
    char enc[NAME_MAX_LEN * 3 + 32];
    strlcpy(enc, np, sizeof(enc));
    char *amp = strchr(enc, '&');
    if (amp) *amp = '\0';
    char dec[NAME_MAX_LEN + 32];
    url_decode(enc, dec, sizeof(dec));
    char clean[NAME_MAX_LEN + 32];
    if (!sanitize_filename(dec, clean, sizeof(clean))) {
        ESP_LOGW(TAG, "delete: ten khong hop le \"%s\"", dec);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Ten hong");
        return ESP_FAIL;
    }
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", BOOKS_DIR, clean);
    if (unlink(path) != 0) {
        snprintf(path, sizeof(path), "%s/%s", SD_ROOT, clean);
        if (unlink(path) != 0) {
            ESP_LOGW(TAG, "POST /delete -> khong thay \"%s\"", clean);
            httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Khong thay sach");
            return ESP_FAIL;
        }
    }
    s_lib_dirty = true;
    library_mark_dirty();
    ESP_LOGI(TAG, "POST /delete -> OK: da xoa \"%s\" (%s)", clean, path);
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

/* --- SHA-256 + cache hash tren the (cho /sync/plan, 6.19) ---------- */
#define HASHCACHE_PATH SD_ROOT "/.hashcache.bin"
#define HASHCACHE_MAGIC 0x4D484332u /* "MHC2" (doi kich thuoc hashrec_t) */
#define SYNC_MAX_PHONE 500
#define SYNC_MAX_BODY (256 * 1024)

typedef struct {
    char rel[NAME_MAX_LEN + 40]; /* "Books/ten.epub" hoac "ten.epub" */
    uint32_t size;
    int64_t mtime;
    uint8_t sha[32];
} hashrec_t;

static bool sha256_file(const char *path, uint8_t out[32]) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    bool ok = psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS;
    uint8_t buf[4096];
    size_t r;
    while (ok && (r = fread(buf, 1, sizeof(buf), f)) > 0) {
        ok = psa_hash_update(&op, buf, r) == PSA_SUCCESS;
        touch_activity();
    }
    size_t olen = 0;
    if (ok) {
        ok = psa_hash_finish(&op, out, 32, &olen) == PSA_SUCCESS &&
             olen == 32;
    } else {
        psa_hash_abort(&op);
    }
    fclose(f);
    return ok;
}

static void sha_hex(const uint8_t sha[32], char out[65]) {
    static const char hexd[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[2 * i] = hexd[sha[i] >> 4];
        out[2 * i + 1] = hexd[sha[i] & 0xF];
    }
    out[64] = '\0';
}

/* Nap cache hash; tra so ban ghi (mang cap phat PSRAM, phia goi
 * tu free). Cache hong/khong co -> 0 ban ghi (bam lai tu dau). */
static int hashcache_load(hashrec_t **out) {
    *out = NULL;
    FILE *f = fopen(HASHCACHE_PATH, "rb");
    if (!f) return 0;
    uint32_t hdr[2] = {0, 0};
    int n = 0;
    hashrec_t *arr = NULL;
    if (fread(hdr, 4, 2, f) == 2 && hdr[0] == HASHCACHE_MAGIC &&
        hdr[1] <= MAX_BOOKS_LIST) {
        arr = heap_caps_malloc(sizeof(hashrec_t) * (hdr[1] ? hdr[1] : 1),
                               MALLOC_CAP_SPIRAM);
        if (arr) {
            n = (int)fread(arr, sizeof(hashrec_t), hdr[1], f);
        }
    }
    fclose(f);
    if (!arr) return 0;
    *out = arr;
    return n;
}

static void hashcache_save(const hashrec_t *arr, int n) {
    /* Cung ghi qua storage task nhu upload: ham nay chay trong
     * handler /sync/plan — ngu canh httpd khong duoc ghi the
     * truc tiep (sd-idf.md). */
    if (!storage_begin(HASHCACHE_PATH)) {
        ESP_LOGW(TAG, "sync: khong ghi duoc cache hash len the");
        return;
    }
    uint32_t hdr[2] = {HASHCACHE_MAGIC, (uint32_t)n};
    bool ok = storage_write((const uint8_t *)hdr, sizeof(hdr));
    if (ok && n > 0) {
        ok = storage_write((const uint8_t *)arr,
                           (int)(sizeof(hashrec_t) * (size_t)n));
    }
    if (!storage_end(ok) && ok) {
        ESP_LOGW(TAG, "sync: dong file cache hash loi");
    }
}

/* --- POST /sync/plan (6.19): doi chieu, CHI DOC --------------------- */
typedef struct {
    char name[NAME_MAX_LEN + 32];
    uint32_t size;
    char sha[65];
    bool valid;
} phone_entry_t;

static esp_err_t handle_sync_plan(httpd_req_t *req) {
    touch_activity();
    int total = req->content_len;
    if (total <= 0 || total > SYNC_MAX_BODY) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Than hong");
        return ESP_FAIL;
    }
    char *body = heap_caps_malloc(total + 1, MALLOC_CAP_SPIRAM);
    phone_entry_t *phone =
        heap_caps_malloc(sizeof(phone_entry_t) * SYNC_MAX_PHONE,
                         MALLOC_CAP_SPIRAM);
    web_book_t *books = heap_caps_malloc(sizeof(web_book_t) * MAX_BOOKS_LIST,
                                         MALLOC_CAP_SPIRAM);
    if (!body || !phone || !books) {
        heap_caps_free(body);
        heap_caps_free(phone);
        heap_caps_free(books);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Het bo nho");
        return ESP_ERR_NO_MEM;
    }
    int got = 0;
    while (got < total) {
        int r = httpd_req_recv(req, body + got, total - got);
        if (r <= 0) {
            heap_caps_free(body);
            heap_caps_free(phone);
            heap_caps_free(books);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Doc than loi");
            return ESP_FAIL;
        }
        got += r;
    }
    body[total] = '\0';

    esp_err_t result = ESP_FAIL;
    dyn_t resp = {0};
    cJSON *root = cJSON_Parse(body);
    const cJSON *arr = NULL;
    if (root) {
        arr = cJSON_IsArray(root) ? root
                                  : cJSON_GetObjectItem(root, "files");
    }
    if (!arr || !cJSON_IsArray(arr)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "JSON hong");
        goto done;
    }
    int n_phone = 0;
    const cJSON *item;
    cJSON_ArrayForEach(item, arr) {
        if (n_phone >= SYNC_MAX_PHONE) break;
        const cJSON *jn = cJSON_GetObjectItem(item, "name");
        const cJSON *js = cJSON_GetObjectItem(item, "size");
        const cJSON *jh = cJSON_GetObjectItem(item, "sha256");
        phone_entry_t *e = &phone[n_phone];
        memset(e, 0, sizeof(*e));
        e->valid = false;
        if (cJSON_IsString(jn) && jn->valuestring) {
            e->valid = sanitize_filename(jn->valuestring, e->name,
                                          sizeof(e->name));
        }
        if (e->valid) {
            e->size = cJSON_IsNumber(js) ? (uint32_t)js->valuedouble : 0;
            if (cJSON_IsString(jh) && jh->valuestring &&
                strlen(jh->valuestring) == 64) {
                strlcpy(e->sha, jh->valuestring, sizeof(e->sha));
            }
            n_phone++;
        } else {
            /* Ten khong hop le: van ghi mot muc de bao "invalid"
             * dung vi tri; ten hien thi = ten tho da bo ky tu
             * dieu khien / nhay / gach cheo (an toan cho JSON). */
            e->name[0] = '\0';
            if (cJSON_IsString(jn) && jn->valuestring) {
                size_t w = 0;
                for (const char *p = jn->valuestring; *p; p++) {
                    unsigned char c = (unsigned char)*p;
                    if (c < 0x20 || c == '"' || c == '\\' || c == '/') {
                        continue;
                    }
                    if (w + 1 >= sizeof(e->name)) break;
                    e->name[w++] = (char)c;
                }
                e->name[w] = '\0';
            }
            n_phone++;
        }
    }

    /* Danh sach may: quet + dedupe theo ten (ban trong Books thang
     * — upload/delete deu uu tien Books). */
    int n_books = scan_books(books, MAX_BOOKS_LIST);
    typedef struct {
        web_book_t b;
        int64_t mtime;
    } dev_entry_t;
    dev_entry_t *devs = heap_caps_malloc(sizeof(dev_entry_t) * MAX_BOOKS_LIST,
                                   MALLOC_CAP_SPIRAM);
    char (*dev_sha)[65] = heap_caps_malloc(65 * MAX_BOOKS_LIST,
                                           MALLOC_CAP_SPIRAM);
    syncplan_entry_t *cmp_phone =
        heap_caps_malloc(sizeof(syncplan_entry_t) * SYNC_MAX_PHONE,
                         MALLOC_CAP_SPIRAM);
    syncplan_entry_t *cmp_dev =
        heap_caps_malloc(sizeof(syncplan_entry_t) * MAX_BOOKS_LIST,
                         MALLOC_CAP_SPIRAM);
    syncplan_status_t *statuses =
        heap_caps_malloc(sizeof(syncplan_status_t) * SYNC_MAX_PHONE,
                         MALLOC_CAP_SPIRAM);
    int *only_idx = heap_caps_malloc(sizeof(int) * MAX_BOOKS_LIST,
                                     MALLOC_CAP_SPIRAM);
    if (!devs || !dev_sha || !cmp_phone || !cmp_dev || !statuses ||
        !only_idx) {
        heap_caps_free(devs);
        heap_caps_free(dev_sha);
        heap_caps_free(cmp_phone);
        heap_caps_free(cmp_dev);
        heap_caps_free(statuses);
        heap_caps_free(only_idx);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Het bo nho");
        goto done;
    }
    int n_dev = 0;
    for (int i = 0; i < n_books; i++) {
        int dup = -1;
        for (int j = 0; j < n_dev; j++) {
            if (strcasecmp(devs[j].b.name, books[i].name) == 0) {
                dup = j;
                break;
            }
        }
        if (dup >= 0) {
            if (books[i].in_books && !devs[dup].b.in_books) {
                devs[dup].b = books[i];
                char bpath[384];
                snprintf(bpath, sizeof(bpath), "%s/%s", BOOKS_DIR,
                         books[i].name);
                struct stat bst;
                devs[dup].mtime = (stat(bpath, &bst) == 0)
                                      ? (int64_t)bst.st_mtime
                                      : 0;
            }
            continue;
        }
        char path[384];
        snprintf(path, sizeof(path), "%s/%s", SD_ROOT, books[i].name);
        if (books[i].in_books) {
            snprintf(path, sizeof(path), "%s/%s", BOOKS_DIR,
                     books[i].name);
        }
        struct stat st;
        devs[n_dev].b = books[i];
        devs[n_dev].mtime = (stat(path, &st) == 0) ? (int64_t)st.st_mtime
                                                   : 0;
        n_dev++;
    }

    /* Hash phia may qua cache (rel + size + mtime khop -> dung lai). */
    hashrec_t *cache = NULL;
    int n_cache = hashcache_load(&cache);
    hashrec_t *newcache =
        heap_caps_malloc(sizeof(hashrec_t) * MAX_BOOKS_LIST,
                         MALLOC_CAP_SPIRAM);
    int n_newcache = 0;
    bool cache_dirty = false;
    for (int i = 0; i < n_dev; i++) {
        char rel[NAME_MAX_LEN + 40];
        snprintf(rel, sizeof(rel), "%s%s",
                 devs[i].b.in_books ? "Books/" : "", devs[i].b.name);
        const hashrec_t *hit = NULL;
        for (int j = 0; j < n_cache; j++) {
            if (strcmp(cache[j].rel, rel) == 0 &&
                cache[j].size == devs[i].b.size &&
                cache[j].mtime == devs[i].mtime) {
                hit = &cache[j];
                break;
            }
        }
        uint8_t sha[32];
        if (hit) {
            memcpy(sha, hit->sha, 32);
        } else {
            char path[384];
            snprintf(path, sizeof(path), "%s/%s", SD_ROOT, rel);
            if (!sha256_file(path, sha)) {
                memset(sha, 0, sizeof(sha));
                ESP_LOGW(TAG, "sync: bam file \"%s\" that bai — coi "
                              "nhu khong co hash", rel);
            }
            cache_dirty = true;
        }
        sha_hex(sha, dev_sha[i]);
        /* Hash bang 0 (bam loi) -> truyen chuoi rong: syncplan lui
         * ve so size, khong khop gia tao voi hash that. */
        bool all_zero = true;
        for (int k = 0; k < 32; k++) {
            if (sha[k]) { all_zero = false; break; }
        }
        if (newcache && n_newcache < MAX_BOOKS_LIST) {
            hashrec_t *rec = &newcache[n_newcache++];
            memset(rec, 0, sizeof(*rec));
            strlcpy(rec->rel, rel, sizeof(rec->rel));
            rec->size = devs[i].b.size;
            rec->mtime = devs[i].mtime;
            memcpy(rec->sha, sha, 32);
        }
        cmp_dev[i].name = devs[i].b.name;
        cmp_dev[i].size = devs[i].b.size;
        cmp_dev[i].sha256 = all_zero ? "" : dev_sha[i];
    }
    if (cache_dirty && newcache) {
        hashcache_save(newcache, n_newcache);
    }
    heap_caps_free(cache);
    heap_caps_free(newcache);

    /* Chi dua muc hop le vao doi chieu; muc invalid bao rieng. */
    int *phone_map = heap_caps_malloc(sizeof(int) * SYNC_MAX_PHONE,
                                      MALLOC_CAP_SPIRAM);
    if (!phone_map) {
        heap_caps_free(devs);
        heap_caps_free(dev_sha);
        heap_caps_free(cmp_phone);
        heap_caps_free(cmp_dev);
        heap_caps_free(statuses);
        heap_caps_free(only_idx);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Het bo nho");
        goto done;
    }
    int n_cmp_phone = 0;
    for (int i = 0; i < n_phone; i++) {
        if (!phone[i].valid) {
            phone_map[i] = -1;
            continue;
        }
        phone_map[i] = n_cmp_phone;
        cmp_phone[n_cmp_phone].name = phone[i].name;
        cmp_phone[n_cmp_phone].size = phone[i].size;
        cmp_phone[n_cmp_phone].sha256 = phone[i].sha;
        n_cmp_phone++;
    }
    int n_only = 0;
    int crc = syncplan_compare(cmp_phone, n_cmp_phone, cmp_dev, n_dev,
                               statuses, only_idx, MAX_BOOKS_LIST,
                               &n_only);
    if (crc != 0) {
        heap_caps_free(phone_map);
        heap_caps_free(devs);
        heap_caps_free(dev_sha);
        heap_caps_free(cmp_phone);
        heap_caps_free(cmp_dev);
        heap_caps_free(statuses);
        heap_caps_free(only_idx);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Doi chieu loi");
        goto done;
    }

    bool ok = dyn_append(&resp, "{\"files\":[");
    for (int i = 0; i < n_phone && ok; i++) {
        const char *st = "invalid";
        if (phone_map[i] >= 0) {
            st = syncplan_status_str(statuses[phone_map[i]]);
        }
        ok = dyn_appendf(&resp, "%s{\"name\":\"%s\",\"status\":\"%s\"}",
                         i ? "," : "", phone[i].name, st);
    }
    ok = ok && dyn_append(&resp, "],\"device_only\":[");
    for (int i = 0; i < n_only && ok; i++) {
        ok = dyn_appendf(&resp,
                         "%s{\"name\":\"%s\",\"size\":%lu}",
                         i ? "," : "", devs[only_idx[i]].b.name,
                         (unsigned long)devs[only_idx[i]].b.size);
    }
    ok = ok && dyn_append(&resp, "]}");
    int cnt_new = 0, cnt_same = 0, cnt_diff = 0;
    for (int i = 0; i < n_cmp_phone; i++) {
        if (statuses[i] == SYNCPLAN_NEW) cnt_new++;
        else if (statuses[i] == SYNCPLAN_SAME) cnt_same++;
        else cnt_diff++;
    }
    heap_caps_free(phone_map);
    heap_caps_free(devs);
    heap_caps_free(dev_sha);
    heap_caps_free(cmp_phone);
    heap_caps_free(cmp_dev);
    heap_caps_free(statuses);
    heap_caps_free(only_idx);
    if (!ok) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Het bo nho");
        goto done;
    }
    httpd_resp_set_type(req, "application/json");
    result = httpd_resp_send(req, resp.buf, resp.len);
    ESP_LOGI(TAG, "POST /sync/plan -> %s: %d file dien thoai "
                  "(moi %d, giong %d, khac %d), %d sach chi co "
                  "tren may",
             esp_err_to_name(result), n_cmp_phone, cnt_new, cnt_same,
             cnt_diff, n_only);

done:
    if (root) cJSON_Delete(root);
    heap_caps_free(resp.buf);
    heap_caps_free(body);
    heap_caps_free(phone);
    heap_caps_free(books);
    return result;
}

/* --- Vong doi may chu ------------------------------------------------ */
esp_err_t webfile_start(void) {
    if (s_server) return ESP_OK;
    s_last_error[0] = '\0';
    bool ap_mode = wifi_manager_ap_is_on();
    if (!ap_mode && wifi_manager_get_state() != WIFI_MGR_STATE_CONNECTED) {
        set_error("Chưa có WiFi — bật WiFi ở tile WiFi trước");
        return ESP_ERR_INVALID_STATE;
    }
    if (!library_is_mounted() && library_ensure_mounted() != ESP_OK) {
        set_error("Thẻ SD chưa sẵn sàng");
        return ESP_ERR_INVALID_STATE;
    }
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = WEBFILE_PORT;
    cfg.stack_size = 8192;
    /* Lan RAM 30/11: stack task httpd 8192 B de o PSRAM (task_caps) —
     * httpd chi xu ly socket/file, khong dung stack lam DMA, khong
     * chay trong ngu canh ngat; giong tien le task "storage" cua
     * library.c. Giai phong 8 KB RAM noi cho driver WiFi/lwIP trong
     * dung phien nang gay loi send EAGAIN cua GET /. */
    cfg.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    cfg.max_uri_handlers = 6;
    cfg.recv_wait_timeout = 30;
    cfg.send_wait_timeout = 30;
    cfg.lru_purge_enable = true;
    esp_err_t err = httpd_start(&s_server, &cfg);
    if (err != ESP_OK) {
        set_error("Không khởi động được máy chủ web");
        ESP_LOGE(TAG, "httpd_start loi %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "heap noi sau httpd_start: free=%u largest=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(
                 MALLOC_CAP_INTERNAL));
    static const httpd_uri_t uri_root = {
        .uri = "/", .method = HTTP_GET, .handler = handle_root};
    static const httpd_uri_t uri_upload = {
        .uri = "/upload", .method = HTTP_POST, .handler = handle_upload};
    static const httpd_uri_t uri_delete = {
        .uri = "/delete", .method = HTTP_POST, .handler = handle_delete};
    static const httpd_uri_t uri_sync_plan = {
        .uri = "/sync/plan", .method = HTTP_POST,
        .handler = handle_sync_plan};
    static const httpd_uri_t uri_ota = {
        .uri = "/ota", .method = HTTP_POST, .handler = handle_ota};
    httpd_register_uri_handler(s_server, &uri_root);
    httpd_register_uri_handler(s_server, &uri_upload);
    httpd_register_uri_handler(s_server, &uri_delete);
    httpd_register_uri_handler(s_server, &uri_sync_plan);
    httpd_register_uri_handler(s_server, &uri_ota);
    portENTER_CRITICAL(&s_act_mux);
    s_last_activity_us = esp_timer_get_time(); /* phien tinh tu luc mo */
    portEXIT_CRITICAL(&s_act_mux);
    /* Tin hieu dich vu dang chay: treo timer tu tat WiFi cua
     * wifi_manager trong suot phien may chu (ke ca cac khoang
     * cho dai giua hai request ma nguoi dung khong cham may).
     * powerman cung chuyen tiep cung tin hieu nay moi vong lap
     * chinh; goi truc tiep o day de co hieu luc ngay khi may chu
     * len, khong cho nhip poll. */
    wifi_manager_set_idle_hold(true);
    char ip[16] = "?";
    if (ap_mode) {
        wifi_manager_ap_get_ip(ip, sizeof(ip));
        ESP_LOGI(TAG, "may chu chep sach DANG CHAY tren SoftAP: "
                      "http://%s:%d (SSID \"%s\")",
                 ip, WEBFILE_PORT, wifi_manager_ap_ssid());
    } else {
        wifi_manager_get_ip(ip, sizeof(ip));
        ESP_LOGI(TAG, "may chu chep sach DANG CHAY: http://%s:%d "
                      "(mang \"%s\")",
                 ip, WEBFILE_PORT, wifi_manager_connected_ssid());
    }
    return ESP_OK;
}

esp_err_t webfile_stop(void) {
    if (!s_server) return ESP_OK;
    esp_err_t err = httpd_stop(s_server);
    s_server = NULL;
    /* Tha giu timer idle WiFi (wifi_manager dem lai tu dau). */
    wifi_manager_set_idle_hold(false);
    unlink(PART_PATH); /* don file do dang neu con sot */
    ESP_LOGI(TAG, "may chu chep sach da dung (%s)", esp_err_to_name(err));
    return err;
}

/* --- Tu kiem tra duong ghi the (lenh serial 'W') ------------------- */
/* Mau du lieu tat dinh theo offset: byte(i) = i*7+3 (mod 256).
 * Buoc nhay 7 khong bao gio tao day 0x0D 0x0A lien tiep (hieu
 * 0x0A-0x0D = -3 != 7 mod 256) nen needle multipart khong the
 * xuat hien gia trong than file. */
#define SDTEST_BYTES 300000
#define SDTEST_NAME "sdtest-upload.txt"
#define SDTEST_PATH BOOKS_DIR "/" SDTEST_NAME

static uint8_t sdtest_byte(int i) { return (uint8_t)(i * 7 + 3); }

/* GET url, nuot het than. Tra status HTTP (hoac -1 neu loi
 * transport) va so byte than da doc qua out_read. */
static int sdtest_http_get(const char *url, int *out_read) {
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = 30000,
    };
    esp_http_client_handle_t cl = esp_http_client_init(&cfg);
    if (!cl) return -1;
    int status = -1;
    int rd = 0;
    if (esp_http_client_open(cl, 0) == ESP_OK) {
        esp_http_client_fetch_headers(cl);
        status = esp_http_client_get_status_code(cl);
        char buf[1024];
        int r;
        while ((r = esp_http_client_read(cl, buf, sizeof(buf))) > 0) {
            rd += r;
        }
    }
    esp_http_client_close(cl);
    esp_http_client_cleanup(cl);
    if (out_read) *out_read = rd;
    return status;
}

/* POST multipart 1 file SDTEST_BYTES byte mau tat dinh. Tra
 * status HTTP (ky vong 303) hoac -1. */
static int sdtest_http_upload(const char *base_url) {
    static const char *head =
        "------sdtest\r\n"
        "Content-Disposition: form-data; name=\"file\"; "
        "filename=\"" SDTEST_NAME "\"\r\n"
        "Content-Type: application/octet-stream\r\n\r\n";
    static const char *tail = "\r\n------sdtest--\r\n";
    size_t hlen = strlen(head), tlen = strlen(tail);
    size_t total = hlen + SDTEST_BYTES + tlen;
    uint8_t *body = heap_caps_malloc(total, MALLOC_CAP_SPIRAM);
    if (!body) return -1;
    memcpy(body, head, hlen);
    for (int i = 0; i < SDTEST_BYTES; i++) {
        body[hlen + (size_t)i] = sdtest_byte(i);
    }
    memcpy(body + hlen + SDTEST_BYTES, tail, tlen);

    char url[96];
    snprintf(url, sizeof(url), "%s/upload", base_url);
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 60000,
        /* Lay dung 303 tho cua handler — khong de client tu
         * follow redirect (mac dinh esp_http_client co follow). */
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t cl = esp_http_client_init(&cfg);
    int status = -1;
    if (cl) {
        esp_http_client_set_header(cl, "Content-Type",
                                   "multipart/form-data; "
                                   "boundary=----sdtest");
        esp_http_client_set_post_field(cl, (const char *)body,
                                       (int)total);
        esp_err_t perr = esp_http_client_perform(cl);
        if (perr == ESP_OK) {
            status = esp_http_client_get_status_code(cl);
        } else {
            ESP_LOGE("SDTEST", "upload client: perform loi %s",
                     esp_err_to_name(perr));
        }
        esp_http_client_cleanup(cl);
    }
    heap_caps_free(body);
    return status;
}

/* Doi chieu file vua upload: size dung + tung byte khop mau. */
static bool sdtest_verify_upload(void) {
    struct stat st;
    if (stat(SDTEST_PATH, &st) != 0) {
        ESP_LOGE("SDTEST", "verify: stat %s loi (errno %d: %s)",
                 SDTEST_PATH, errno, strerror(errno));
        return false;
    }
    if (st.st_size != SDTEST_BYTES) {
        ESP_LOGE("SDTEST", "verify: size %lld != %d",
                 (long long)st.st_size, SDTEST_BYTES);
        return false;
    }
    FILE *f = fopen(SDTEST_PATH, "rb");
    if (!f) {
        ESP_LOGE("SDTEST", "verify: fopen loi (errno %d: %s)",
                 errno, strerror(errno));
        return false;
    }
    uint8_t buf[4096];
    int idx = 0;
    bool ok = true;
    size_t r;
    while ((r = fread(buf, 1, sizeof(buf), f)) > 0) {
        for (size_t k = 0; k < r; k++) {
            if (buf[k] != sdtest_byte(idx + (int)k)) {
                ESP_LOGE("SDTEST", "verify: byte %d sai (doc %02x, "
                                   "dung %02x)",
                         idx + (int)k, buf[k],
                         sdtest_byte(idx + (int)k));
                ok = false;
                break;
            }
        }
        if (!ok) break;
        idx += (int)r;
    }
    fclose(f);
    if (idx != SDTEST_BYTES) {
        ESP_LOGE("SDTEST", "verify: chi doc duoc %d/%d byte",
                 idx, SDTEST_BYTES);
    }
    return ok && idx == SDTEST_BYTES;
}

/* Log RAM noi tai (chan doan crash alloc khi bat WiFi/AP). */
static void sdtest_heap_log(const char *when) {
    ESP_LOGI("SDTEST", "heap %s: internal free=%u largest=%u, "
                       "PSRAM free=%u",
             when,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(
                 MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

void webfile_sd_selftest(void) {
    const char *T = "SDTEST";
    ESP_LOGI(T, "=== BAT DAU ma tran: WTEST -> HTTP -> WTEST -> "
                "UPLOAD that -> doi chieu -> WTEST ===");
    sdtest_heap_log("luc bat dau");
    bool pre = library_write_test_run();
    ESP_LOGI(T, "1/6 WTEST truoc HTTP: %s", pre ? "OK" : "LOI");

    /* Bat radio che do STA + webfile, request qua loopback.
     * (Ban dau harness dung phonelink_start/SoftAP, nhung tren may
     * dev hien tai — sach 5,5 MB auto-mo luc boot — esp_wifi_start
     * che do AP crash trong driver: "alloc eb len=752 type=4 fail"
     * -> Guru Load access fault, du heap internal free=92215 /
     * largest=31744. Su co rieng cua duong AP khi heap phan manh,
     * khong lien quan loi ghi SD; STA khong cap beacon nen tranh
     * duoc, con request loopback van qua esp_http_server + httpd
     * task + duong ghi the y het request tu ngoai.) */
    sdtest_heap_log("truoc khi bat STA + webfile");
    esp_err_t serr = wifi_manager_power_on();
    if (serr != ESP_OK) {
        ESP_LOGE(T, "wifi_manager_power_on loi %s — DUNG",
                 esp_err_to_name(serr));
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(1500)); /* radio on dinh */
    /* webfile_start() doi hoi STA CONNECTED hoac AP on (canh cong
     * chinh sach giao dien) — harness khong co mang de noi, nen tu
     * dung httpd voi DUNG cac handler cua webfile (duong xu ly
     * upload khong khac gi san pham); chi bo qua cong kiem tra
     * trang thai WiFi. */
    httpd_handle_t hsrv = NULL;
    httpd_config_t hcfg = HTTPD_DEFAULT_CONFIG();
    hcfg.server_port = WEBFILE_PORT;
    hcfg.stack_size = 8192;
    hcfg.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    hcfg.max_uri_handlers = 6;
    hcfg.recv_wait_timeout = 30;
    hcfg.send_wait_timeout = 30;
    hcfg.lru_purge_enable = true;
    esp_err_t herr = httpd_start(&hsrv, &hcfg);
    if (herr != ESP_OK) {
        ESP_LOGE(T, "httpd_start (harness) loi %s — DUNG",
                 esp_err_to_name(herr));
        wifi_manager_disconnect();
        return;
    }
    static const httpd_uri_t u_root = {
        .uri = "/", .method = HTTP_GET, .handler = handle_root};
    static const httpd_uri_t u_up = {
        .uri = "/upload", .method = HTTP_POST,
        .handler = handle_upload};
    static const httpd_uri_t u_del = {
        .uri = "/delete", .method = HTTP_POST,
        .handler = handle_delete};
    static const httpd_uri_t u_sync = {
        .uri = "/sync/plan", .method = HTTP_POST,
        .handler = handle_sync_plan};
    static const httpd_uri_t u_ota = {
        .uri = "/ota", .method = HTTP_POST, .handler = handle_ota};
    httpd_register_uri_handler(hsrv, &u_root);
    httpd_register_uri_handler(hsrv, &u_up);
    httpd_register_uri_handler(hsrv, &u_del);
    httpd_register_uri_handler(hsrv, &u_sync);
    httpd_register_uri_handler(hsrv, &u_ota);
    sdtest_heap_log("sau khi bat STA + httpd harness");
    const char *base = "http://127.0.0.1:8080";
    int rd = 0;
    int status = sdtest_http_get("http://127.0.0.1:8080/", &rd);
    ESP_LOGI(T, "2/6 GET / qua %s: HTTP %d, doc %d byte", base,
             status, rd);

    bool mid = library_write_test_run();
    ESP_LOGI(T, "3/6 WTEST sau request HTTP dau tien: %s",
             mid ? "OK" : "LOI");

    int ustatus = sdtest_http_upload(base);
    ESP_LOGI(T, "4/6 POST /upload %d byte qua %s: HTTP %d (ky vong "
                "303)", SDTEST_BYTES, base, ustatus);

    /* Cho thu vien quet lai sau upload dinh (main loop mo tung
     * sach de lay metadata; mount max_files=5 — verify ngay co
     * the khong mo duoc file vi het slot). */
    vTaskDelay(pdMS_TO_TICKS(6000));
    bool vok = (ustatus == 303) && sdtest_verify_upload();
    ESP_LOGI(T, "5/6 doi chieu file tren the (size + tung byte): %s",
             vok ? "OK" : "LOI");

    bool post = library_write_test_run();
    ESP_LOGI(T, "6/6 WTEST sau upload: %s", post ? "OK" : "LOI");

    unlink(SDTEST_PATH);
    httpd_stop(hsrv);
    wifi_manager_disconnect();
    ESP_LOGI(T, "=== KET THUC: WTEST-truoc=%s GET=%d WTEST-giua=%s "
                "UPLOAD=%d doi-chieu=%s WTEST-sau=%s ===",
             pre ? "OK" : "LOI", status, mid ? "OK" : "LOI", ustatus,
             vok ? "OK" : "LOI", post ? "OK" : "LOI");
}
