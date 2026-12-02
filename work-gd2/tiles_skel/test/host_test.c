// host_test.c — kiem chung tren host cac module thuan C cua GĐ3-B1
// (xml_lite, xhtml_text, png_gray) bang DUNG code that cua firmware,
// chay tren fixtures do gen_sample_epub.py sinh (EPUB mau tieng Viet
// 2 chuong + bia PNG).
//
// Gioi han: tang ZIP/inflate cua thiet bi dung tinfl trong ROM nen
// khong chay tren host; o day lop zip duoc thay bang file da trich
// san trong fixtures/. Duong phan tich container -> OPF -> NCX ->
// XHTML -> text duoc tai lap dung thu tu nhu epub.c.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "../main/png_gray.h"
#include "../main/xhtml_text.h"
#include "../main/xml_lite.h"

static int s_fail;

#define CHECK(cond, ...)                                   \
    do {                                                   \
        if (!(cond)) {                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);    \
            printf(__VA_ARGS__);                           \
            printf("\n");                                  \
            s_fail++;                                      \
        } else {                                           \
            printf("ok: ");                                \
            printf(__VA_ARGS__);                           \
            printf("\n");                                  \
        }                                                  \
    } while (0)

static char *read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        free(buf);
        return NULL;
    }
    fclose(f);
    buf[n] = '\0';
    if (out_len) {
        *out_len = (size_t)n;
    }
    return buf;
}

/* Sink giong stream_ctx_t cua epub.c (khong gioi han tran). */
typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} sink_t;

static bool sink_append(void *ctx, const char *data, size_t n) {
    sink_t *s = (sink_t *)ctx;
    if (s->len + n + 1 > s->cap) {
        size_t nc = s->cap ? s->cap : 4096;
        while (nc < s->len + n + 1) {
            nc *= 2;
        }
        s->buf = realloc(s->buf, nc);
        if (!s->buf) {
            return false;
        }
        s->cap = nc;
    }
    memcpy(s->buf + s->len, data, n);
    s->len += n;
    s->buf[s->len] = '\0';
    return true;
}

static int sink_last(void *ctx) {
    sink_t *s = (sink_t *)ctx;
    return s->len ? (unsigned char)s->buf[s->len - 1] : -1;
}

static int host_inflate(void *ctx, const uint8_t *in, size_t in_len,
                        uint8_t *out, size_t out_len) {
    (void)ctx;
    uLongf dst = out_len;
    int r = uncompress(out, &dst, in, (uLong)in_len);
    return (r == Z_OK && dst == out_len) ? 0 : -1;
}

static void *host_alloc(void *ctx, size_t n) {
    (void)ctx;
    return malloc(n);
}

static void host_free(void *ctx, void *p) {
    (void)ctx;
    free(p);
}

int main(int argc, char **argv) {
    const char *fix = argc > 1 ? argv[1] : "fixtures";
    char path[512];

    /* --- 1. container.xml -> rootfile --- */
    snprintf(path, sizeof(path), "%s/container.xml", fix);
    size_t len = 0;
    char *xml = read_file(path, &len);
    CHECK(xml != NULL, "doc duoc fixtures/container.xml");
    if (!xml) {
        return 1;
    }
    char rootfile[256] = "";
    {
        const char *cur = xml, *end = xml + len;
        xml_tag_t t;
        while (xml_next_tag(&cur, end, &t)) {
            if (!t.closing && t.name_len == 8 &&
                memcmp(t.name, "rootfile", 8) == 0) {
                xml_tag_attr(&t, "full-path", rootfile,
                             sizeof(rootfile));
                break;
            }
        }
    }
    CHECK(strcmp(rootfile, "OEBPS/content.opf") == 0,
          "container rootfile = %s", rootfile);
    free(xml);

    /* --- 2. OPF: metadata + manifest + spine --- */
    snprintf(path, sizeof(path), "%s/content.opf", fix);
    xml = read_file(path, &len);
    CHECK(xml != NULL, "doc duoc fixtures/content.opf");
    char title[128] = "", creator[128] = "", cover_id[64] = "";
    char item_href[8][128];
    char item_id[8][64];
    int n_items = 0;
    char spine[8][64];
    int n_spine = 0;
    {
        const char *cur = xml, *end = xml + len;
        xml_tag_t t;
        while (xml_next_tag(&cur, end, &t)) {
            if (t.closing) {
                continue;
            }
            if (t.name_len == 8 && memcmp(t.name, "dc:title", 8) == 0) {
                xml_element_text(t.after, end, "dc:title", title,
                                 sizeof(title));
            } else if (t.name_len == 10 &&
                       memcmp(t.name, "dc:creator", 10) == 0) {
                xml_element_text(t.after, end, "dc:creator", creator,
                                 sizeof(creator));
            } else if (t.name_len == 4 &&
                       memcmp(t.name, "meta", 4) == 0) {
                char nm[32], ct[64];
                if (xml_tag_attr(&t, "name", nm, sizeof(nm)) &&
                    strcmp(nm, "cover") == 0 &&
                    xml_tag_attr(&t, "content", ct, sizeof(ct))) {
                    snprintf(cover_id, sizeof(cover_id), "%s", ct);
                }
            } else if (t.name_len == 4 &&
                       memcmp(t.name, "item", 4) == 0 && n_items < 8) {
                xml_tag_attr(&t, "id", item_id[n_items],
                             sizeof(item_id[0]));
                xml_tag_attr(&t, "href", item_href[n_items],
                             sizeof(item_href[0]));
                n_items++;
            } else if (t.name_len == 7 &&
                       memcmp(t.name, "itemref", 7) == 0 && n_spine < 8) {
                xml_tag_attr(&t, "idref", spine[n_spine],
                             sizeof(spine[0]));
                n_spine++;
            }
        }
    }
    CHECK(strcmp(title, "Truyện Mẫu Tiếng Việt") == 0,
          "OPF dc:title dung (%s)", title);
    CHECK(strcmp(creator, "Tác Giả Mẫu") == 0,
          "OPF dc:creator dung (%s)", creator);
    CHECK(strcmp(cover_id, "cover-img") == 0,
          "OPF meta cover = %s", cover_id);
    CHECK(n_items == 5, "OPF manifest co 5 item (thay %d)", n_items);
    CHECK(n_spine == 2 && strcmp(spine[0], "chap1") == 0 &&
              strcmp(spine[1], "chap2") == 0,
          "OPF spine = [chap1, chap2]");
    free(xml);

    /* --- 3. NCX: nhan + src theo thu tu --- */
    snprintf(path, sizeof(path), "%s/toc.ncx", fix);
    xml = read_file(path, &len);
    CHECK(xml != NULL, "doc duoc fixtures/toc.ncx");
    char toc_label[4][128];
    char toc_src[4][128];
    int n_toc = 0;
    {
        const char *cur = xml, *end = xml + len;
        xml_tag_t t;
        char pending[128] = "";
        while (xml_next_tag(&cur, end, &t)) {
            if (t.closing) {
                continue;
            }
            if (t.name_len == 4 && memcmp(t.name, "text", 4) == 0) {
                xml_element_text(t.after, end, "text", pending,
                                 sizeof(pending));
            } else if (t.name_len == 7 &&
                       memcmp(t.name, "content", 7) == 0) {
                if (pending[0] && n_toc < 4) {
                    snprintf(toc_label[n_toc], sizeof(toc_label[0]),
                             "%s", pending);
                    xml_tag_attr(&t, "src", toc_src[n_toc],
                                 sizeof(toc_src[0]));
                    n_toc++;
                }
                pending[0] = '\0';
            }
        }
    }
    CHECK(n_toc == 2, "NCX co 2 muc (thay %d)", n_toc);
    CHECK(n_toc >= 1 &&
              strcmp(toc_label[0], "Chương Một: Mở Đầu") == 0 &&
              strcmp(toc_src[0], "chap1.xhtml") == 0,
          "NCX[0] = '%s' -> %s", toc_label[0], toc_src[0]);
    CHECK(n_toc >= 2 &&
              strcmp(toc_label[1], "Chương Hai: Kết Thúc") == 0 &&
              strcmp(toc_src[1], "chap2.xhtml") == 0,
          "NCX[1] = '%s' -> %s", toc_label[1], toc_src[1]);
    free(xml);

    /* --- 4. XHTML -> text (ca 2 chuong, noi luong nhu epub.c) --- */
    sink_t sink = {0};
    xhtml_sink_t xs = {.ctx = &sink,
                       .append = sink_append,
                       .last_byte = sink_last};
    size_t chap_off[2] = {0, 0};
    for (int i = 0; i < 2; i++) {
        if (sink.len > 0 && sink.buf[sink.len - 1] != '\n') {
            sink_append(&sink, "\n", 1);
        }
        chap_off[i] = sink.len;
        snprintf(path, sizeof(path), "%s/chap%d.xhtml", fix, i + 1);
        char *doc = read_file(path, &len);
        CHECK(doc != NULL, "doc duoc %s", path);
        bool full = doc && xhtml_extract_text(doc, len, &xs);
        CHECK(full, "trich text chap%d day du", i + 1);
        free(doc);
    }
    printf("--- luong van ban (%zu byte) ---\n%s\n--- het ---\n",
           sink.len, sink.buf ? sink.buf : "(rong)");
    CHECK(sink.buf && strstr(sink.buf, "Đây là chương một") != NULL,
          "luong chua text chuong 1");
    CHECK(sink.buf && strstr(sink.buf, "Đạt, sống ở Hà Nội & làm nghề") !=
                          NULL,
          "entity &#272; -> Đ va &amp; -> & dung");
    CHECK(sink.buf &&
              strstr(sink.buf, "\"Hãy đến ga Hàng Cỏ lúc 5 giờ.\"") !=
                  NULL &&
              strstr(sink.buf, "&quot;") == NULL,
          "entity &quot; da giai ma thanh dau ngoac kep that");
    CHECK(sink.buf && strstr(sink.buf, "Mọi chuyện kết thúc êm đẹp <hết>.") != NULL,
          "entity &lt;&gt; dung o chuong 2");
    CHECK(sink.buf &&
              strstr(sink.buf, "Dòng trong div cũng phải thành một đoạn riêng.") != NULL,
          "div thanh doan rieng");
    CHECK(sink.buf && strstr(sink.buf, "<p>") == NULL &&
              strstr(sink.buf, "</") == NULL &&
              strstr(sink.buf, "<div") == NULL &&
              strstr(sink.buf, "<h1") == NULL,
          "luong khong con the XHTML tho (chi con '<' tu entity)");
    CHECK(chap_off[1] > chap_off[0],
          "offset chuong 2 (%zu) > chuong 1 (%zu)", chap_off[1],
          chap_off[0]);
    free(sink.buf);

    /* --- 5. PNG cover --- */
    snprintf(path, sizeof(path), "%s/cover.png", fix);
    size_t png_len = 0;
    char *png = read_file(path, &png_len);
    CHECK(png != NULL, "doc duoc fixtures/cover.png");
    png_gray_t img;
    png_err_t perr = png_decode_gray((const uint8_t *)png, png_len,
                                     host_inflate, NULL, host_alloc,
                                     host_free, NULL, &img);
    CHECK(perr == PNG_OK, "png_decode_gray OK (%s)", png_err_name(perr));
    if (perr == PNG_OK) {
        CHECK(img.w == 200 && img.h == 300,
              "bia PNG 200x300 (thay %ux%u)", (unsigned)img.w,
              (unsigned)img.h);
        CHECK(img.gray[0] == 0, "pixel goc tren-trai = 0 (tham den)");
        CHECK(img.gray[(size_t)299 * 200 + 199] == 255,
              "pixel goc duoi-phai = 255 (tham trang)");
        int mid = img.gray[(size_t)150 * 200 + 100];
        CHECK(mid > 100 && mid < 160,
              "pixel giua la gradient (~127, thay %d)", mid);
        free(img.gray);
    }
    free(png);

    printf(s_fail ? "\nHOST TEST: %d THAT BAI\n" : "\nHOST TEST: DAT "
                     "TAT CA\n",
           s_fail);
    return s_fail ? 1 : 0;
}
