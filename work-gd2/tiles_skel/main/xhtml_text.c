// xhtml_text.c — xem xhtml_text.h. Viết mới cho dự án.
#include "xhtml_text.h"

#include <string.h>

#include "xml_lite.h"

static bool name_eq(const xml_tag_t *t, const char *s) {
    size_t n = strlen(s);
    return t->name_len == n && memcmp(t->name, s, n) == 0;
}

static bool is_block_tag(const xml_tag_t *t) {
    /* Loc nhanh theo do dai ten the de tranh quet 31 chuoi cho moi the inline. */
    const char *n = t->name;
    switch (t->name_len) {
        case 1:
            return n[0] == 'p';
        case 2:
            if (n[0] == 'h') {
                return (n[1] >= '1' && n[1] <= '6') || n[1] == 'r';
            }
            if (n[0] == 'd') {
                return n[1] == 'l' || n[1] == 't' || n[1] == 'd';
            }
            if (n[0] == 't') {
                return n[1] == 'r' || n[1] == 'd' || n[1] == 'h';
            }
            return (n[0] == 'l' && n[1] == 'i') ||
                   (n[0] == 'u' && n[1] == 'l') ||
                   (n[0] == 'o' && n[1] == 'l');
        case 3:
            return memcmp(n, "div", 3) == 0 || memcmp(n, "pre", 3) == 0 ||
                   memcmp(n, "nav", 3) == 0;
        case 4:
            return memcmp(n, "main", 4) == 0;
        case 5:
            return memcmp(n, "table", 5) == 0 || memcmp(n, "aside", 5) == 0;
        case 6:
            return memcmp(n, "header", 6) == 0 || memcmp(n, "footer", 6) == 0 ||
                   memcmp(n, "figure", 6) == 0;
        case 7:
            return memcmp(n, "section", 7) == 0 ||
                   memcmp(n, "article", 7) == 0 ||
                   memcmp(n, "address", 7) == 0;
        case 10:
            return memcmp(n, "blockquote", 10) == 0 ||
                   memcmp(n, "figcaption", 10) == 0;
        default:
            return false;
    }
}

static bool is_skip_tag(const xml_tag_t *t) {
    switch (t->name_len) {
        case 3: return memcmp(t->name, "svg", 3) == 0;
        case 4: return memcmp(t->name, "head", 4) == 0;
        case 5: return memcmp(t->name, "style", 5) == 0;
        case 6: return memcmp(t->name, "script", 6) == 0;
        default: return false;
    }
}

static bool emit_newline(const xhtml_sink_t *sink, int *last) {
    if (*last == '\n' || *last < 0) {
        return true;
    }
    if (!sink->append(sink->ctx, "\n", 1)) {
        return false;
    }
    *last = '\n';
    return true;
}

static bool emit_space(const xhtml_sink_t *sink, int *last) {
    if (*last == ' ' || *last == '\n' || *last < 0) {
        return true;
    }
    if (!sink->append(sink->ctx, " ", 1)) {
        return false;
    }
    *last = ' ';
    return true;
}

/* Giai ma 1 entity bat dau tai `p` (do dai toi `;` la `rl`), tra true neu
 * thanh cong (da ghi vao sink), false neu entity la/khong hop le. */
static bool decode_and_emit_entity(const xhtml_sink_t *sink, int *last,
                                   const char *p, size_t rl, bool *sink_ok) {
    *sink_ok = true;
    if (rl >= 40) {
        return false;
    }
    char dec[8];
    size_t dn = xml_decode_entities(p, rl, dec, sizeof(dec));
    if (dn == 0) {
        return false;
    }
    /* nbsp (U+00A0 = 0xC2 0xA0) -> dau cach thuong */
    if (dn == 2 && (uint8_t)dec[0] == 0xC2 && (uint8_t)dec[1] == 0xA0) {
        if (!emit_space(sink, last)) {
            *sink_ok = false;
        }
    } else {
        if (!sink->append(sink->ctx, dec, dn)) {
            *sink_ok = false;
        } else {
            *last = (uint8_t)dec[dn - 1];
        }
    }
    return true;
}

/* Sau mot the bo-qua (head/script/style/svg): nhay toi sau the dong
 * tuong ung dau tien (khong dem long nhau — du cho sach thong
 * thuong). Tra con tro moi. */
static const char *skip_element_content(const char *p, const char *end,
                                        const xml_tag_t *open_tag) {
    const char *scan = p;
    xml_tag_t t;
    while (xml_next_tag(&scan, end, &t)) {
        if (t.closing && t.name_len == open_tag->name_len &&
            memcmp(t.name, open_tag->name, t.name_len) == 0) {
            return scan;
        }
    }
    return end;
}

bool xhtml_extract_text(const char *data, size_t len,
                        const xhtml_sink_t *sink) {
    const char *end = data + len;
    const char *p = data;
    int last = sink->last_byte(sink->ctx);
    /* Bo BOM UTF-8 o dau tai lieu neu co. */
    if (len >= 3 && (uint8_t)data[0] == 0xEF && (uint8_t)data[1] == 0xBB &&
        (uint8_t)data[2] == 0xBF) {
        p = data + 3;
    }
    while (p < end) {
        char c = *p;
        if (c == '<') {
            xml_tag_t t;
            const char *cur = p;
            if (!xml_next_tag(&cur, end, &t)) {
                break;
            }
            if (!t.closing && !t.self_closing && is_skip_tag(&t)) {
                p = skip_element_content(cur, end, &t);
                continue;
            }
            if (name_eq(&t, "br") || is_block_tag(&t)) {
                if (!emit_newline(sink, &last)) {
                    return false;
                }
            }
            p = cur;
            continue;
        }
        /* Van ban giua hai the: gom chuoi lien tiep thanh 1 lan append
         * thay vi goi callback tung byte. */
        if (c == '&') {
            /* Dung lai xml_decode_entities tren doan ngan toi ';' */
            const char *semi = memchr(p, ';', len - (size_t)(p - data) > 32
                                                 ? 32
                                                 : len - (size_t)(p - data));
            bool done = false;
            if (semi && semi > p + 1) {
                size_t rl = (size_t)(semi - p) + 1;
                bool sok = true;
                done = decode_and_emit_entity(sink, &last, p, rl, &sok);
                if (!sok) {
                    return false;
                }
            }
            if (!done) {
                /* Entity la/khong parse duoc: giu nguyen ky tu '&'. */
                if (!sink->append(sink->ctx, "&", 1)) {
                    return false;
                }
                last = '&';
            }
            p = done ? semi + 1 : p + 1;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!emit_space(sink, &last)) {
                return false;
            }
            p++;
            while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' ||
                               *p == '\n')) {
                p++;
            }
            continue;
        }
        const char *run = p + 1;
        while (run < end) {
            char ch = *run;
            if (ch == '<' || ch == '&' || ch == ' ' || ch == '\t' ||
                ch == '\r' || ch == '\n') {
                break;
            }
            run++;
        }
        size_t n = (size_t)(run - p);
        if (!sink->append(sink->ctx, p, n)) {
            return false;
        }
        last = (uint8_t)run[-1];
        p = run;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Trich xuat theo luong (streaming)                                   */
/* ------------------------------------------------------------------ */
static bool is_tag_name_ch(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == ':' || c == '.' || c == '-' ||
           c == '_';
}

/* Kiem tra the bat dau tai `s` (<...) da ket thuc trong [s, end) chua.
 * Tra > 0 = do dai tron ven (toi sau '>' hoac '-->'); 0 = chua du
 * byte (can cho chunk sau). */
static size_t scan_complete_tag(const char *s, const char *end) {
    size_t avail = (size_t)(end - s);
    if (avail < 2) {
        return 0;
    }
    if (s[1] == '!') {
        if (avail < 4) {
            /* Chua du de phan biet <!-- voi <!DOCTYPE>: cho neu van dang
             * co kha nang khop <!--. */
            if (avail == 2 || (avail == 3 && s[2] == '-')) {
                return 0;
            }
        } else if (s[2] == '-' && s[3] == '-') {
            const char *p = s + 4;
            while (p + 2 < end) {
                if (p[0] == '-' && p[1] == '-' && p[2] == '>') {
                    return (size_t)(p + 3 - s);
                }
                p++;
            }
            return 0;
        }
        /* <!DOCTYPE ...> / <![CDATA[...]>: tim '>' ton trong nhay */
        char q = 0;
        for (const char *p = s + 2; p < end; p++) {
            char c = *p;
            if (q) {
                if (c == q) q = 0;
            } else if (c == '"' || c == '\'') {
                q = c;
            } else if (c == '>') {
                return (size_t)(p + 1 - s);
            }
        }
        return 0;
    }
    if (s[1] == '?') {
        char q = 0;
        for (const char *p = s + 2; p < end; p++) {
            char c = *p;
            if (q) {
                if (c == q) q = 0;
            } else if (c == '"' || c == '\'') {
                q = c;
            } else if (c == '>') {
                return (size_t)(p + 1 - s);
            }
        }
        return 0;
    }
    const char *np = (s[1] == '/') ? (s + 2) : (s + 1);
    if (np >= end) {
        return 0;
    }
    if (!is_tag_name_ch(*np)) {
        /* '<' khong phai the hop le (vd "a < b"): xml_next_tag bo qua 1 byte */
        return 1;
    }
    char q = 0;
    for (const char *p = np; p < end; p++) {
        char c = *p;
        if (q) {
            if (c == q) q = 0;
        } else if (c == '"' || c == '\'') {
            q = c;
        } else if (c == '>') {
            return (size_t)(p + 1 - s);
        }
    }
    return 0;
}

static bool stream_apply_tag(xhtml_stream_t *xs, const char *s, size_t n) {
    if (n <= 1) {
        return true;
    }
    const char *cur = s;
    xml_tag_t t;
    if (!xml_next_tag(&cur, s + n, &t)) {
        return true;
    }
    if (xs->in_skip) {
        if (t.closing && t.name_len == xs->skip_tag_len &&
            memcmp(t.name, xs->skip_tag, xs->skip_tag_len) == 0) {
            xs->in_skip = false;
        }
        return true;
    }
    if (!t.closing && !t.self_closing && is_skip_tag(&t)) {
        if (t.name_len < sizeof(xs->skip_tag)) {
            memcpy(xs->skip_tag, t.name, t.name_len);
            xs->skip_tag_len = t.name_len;
            xs->in_skip = true;
        }
        return true;
    }
    if (name_eq(&t, "br") || is_block_tag(&t)) {
        if (!emit_newline(xs->sink, &xs->last)) {
            xs->stopped = true;
            return false;
        }
    }
    return true;
}

static bool stream_process_bytes(xhtml_stream_t *xs, const char *data,
                                 size_t len);

/* Giai quyet phan `pend` dang do khi chunk moi toi. Tra so byte da tieu
 * thu tu dau `data[0..len)`. */
static size_t stream_resolve_pend(xhtml_stream_t *xs, const char *data,
                                  size_t len) {
    size_t used = 0;
    if (xs->pend[0] == '<') {
        while (used < len) {
            if (xs->pend_len < sizeof(xs->pend)) {
                xs->pend[xs->pend_len++] = data[used++];
            } else {
                /* The/comment dai hon buffer: chuyen sang bo qua cho toi
                 * '>' hoac '-->'. Neu la the thuong mo block thi da du
                 * ten the o dau pend -> giu nguyen newline truoc khi bo. */
                if (xs->pend_len >= 4 && xs->pend[1] == '!' &&
                    xs->pend[2] == '-' && xs->pend[3] == '-') {
                    xs->in_long_comment = true;
                    xs->comment_dashes = 0;
                } else {
                    const char *cur = xs->pend;
                    xml_tag_t t;
                    if (!xs->in_skip && xs->pend[1] != '!' &&
                        xs->pend[1] != '?') {
                        /* Thu cat ten the neu da qua ten */
                        const char *np = xs->pend[1] == '/' ? xs->pend + 2
                                                            : xs->pend + 1;
                        const char *e = np;
                        while (e < xs->pend + xs->pend_len &&
                               is_tag_name_ch(*e)) {
                            e++;
                        }
                        if (e < xs->pend + xs->pend_len && e > np) {
                            t.name = np;
                            t.name_len = (size_t)(e - np);
                            t.closing = (xs->pend[1] == '/');
                            t.self_closing = false;
                            if (!t.closing && is_skip_tag(&t) &&
                                t.name_len < sizeof(xs->skip_tag)) {
                                memcpy(xs->skip_tag, t.name, t.name_len);
                                xs->skip_tag_len = t.name_len;
                                xs->in_skip = true;
                            } else if (name_eq(&t, "br") || is_block_tag(&t)) {
                                if (!emit_newline(xs->sink, &xs->last)) {
                                    xs->stopped = true;
                                    return used;
                                }
                            }
                        }
                    }
                    (void)cur;
                    xs->in_long_tag = true;
                    xs->long_quote = 0;
                }
                xs->pend_len = 0;
                return used;
            }
            size_t comp = scan_complete_tag(xs->pend, xs->pend + xs->pend_len);
            if (comp > 0) {
                bool ok = stream_apply_tag(xs, xs->pend, comp);
                size_t extra = xs->pend_len - comp;
                if (extra > 0 && extra <= used) {
                    used -= extra;
                }
                xs->pend_len = 0;
                (void)ok;
                return used;
            }
        }
        return used;
    }

    /* xs->pend[0] == '&' */
    while (used < len && xs->pend_len < 33) {
        char ch = data[used];
        xs->pend[xs->pend_len++] = ch;
        used++;
        if (ch == ';') {
            bool sok = true;
            if (decode_and_emit_entity(xs->sink, &xs->last, xs->pend,
                                       xs->pend_len, &sok)) {
                xs->pend_len = 0;
                return used;
            }
            if (!sok) {
                xs->stopped = true;
                return used;
            }
            break;
        }
    }
    if (xs->pend_len < 33 && used == len &&
        xs->pend[xs->pend_len - 1] != ';') {
        /* Van chua du byte toi ';' trong chunk nay — cho chunk tiep. */
        return used;
    }
    /* Khong phai entity hop le hoac qua 32 byte: phat '&' va xu ly lai
     * phan du sau '&'. */
    if (!xs->sink->append(xs->sink->ctx, "&", 1)) {
        xs->stopped = true;
        return used;
    }
    xs->last = '&';
    char tmp[40];
    size_t rem = xs->pend_len - 1;
    memcpy(tmp, xs->pend + 1, rem);
    xs->pend_len = 0;
    if (rem > 0) {
        stream_process_bytes(xs, tmp, rem);
    }
    return used;
}

static bool stream_process_bytes(xhtml_stream_t *xs, const char *data,
                                 size_t len) {
    const char *p = data;
    const char *end = data + len;

    while (p < end && !xs->stopped) {
        if (xs->in_long_comment) {
            while (p < end) {
                char c = *p++;
                if (c == '>' && xs->comment_dashes >= 2) {
                    xs->in_long_comment = false;
                    xs->comment_dashes = 0;
                    break;
                }
                if (c == '-') {
                    if (xs->comment_dashes < 2) xs->comment_dashes++;
                } else {
                    xs->comment_dashes = 0;
                }
            }
            continue;
        }
        if (xs->in_long_tag) {
            while (p < end) {
                char c = *p++;
                if (xs->long_quote) {
                    if (c == xs->long_quote) xs->long_quote = 0;
                } else if (c == '"' || c == '\'') {
                    xs->long_quote = c;
                } else if (c == '>') {
                    xs->in_long_tag = false;
                    break;
                }
            }
            continue;
        }
        if (xs->pend_len > 0) {
            size_t used = stream_resolve_pend(xs, p, (size_t)(end - p));
            p += used;
            continue;
        }
        if (xs->in_skip) {
            const char *lt = memchr(p, '<', (size_t)(end - p));
            if (!lt) {
                break;
            }
            p = lt;
            size_t comp = scan_complete_tag(p, end);
            if (comp > 0) {
                stream_apply_tag(xs, p, comp);
                p += comp;
            } else {
                size_t tail = (size_t)(end - p);
                if (tail < sizeof(xs->pend)) {
                    memcpy(xs->pend, p, tail);
                    xs->pend_len = tail;
                    p = end;
                } else {
                    /* The trong vung skip > 1 KB: cho qua resolve_pend */
                    memcpy(xs->pend, p, sizeof(xs->pend));
                    xs->pend_len = sizeof(xs->pend);
                    p += sizeof(xs->pend);
                }
            }
            continue;
        }

        char c = *p;
        if (c == '<') {
            size_t comp = scan_complete_tag(p, end);
            if (comp > 0) {
                if (!stream_apply_tag(xs, p, comp)) {
                    return false;
                }
                p += comp;
            } else {
                size_t tail = (size_t)(end - p);
                if (tail < sizeof(xs->pend)) {
                    memcpy(xs->pend, p, tail);
                    xs->pend_len = tail;
                    p = end;
                } else {
                    memcpy(xs->pend, p, sizeof(xs->pend));
                    xs->pend_len = sizeof(xs->pend);
                    p += sizeof(xs->pend);
                }
            }
            continue;
        }
        if (c == '&') {
            size_t avail = (size_t)(end - p);
            const char *semi = memchr(p, ';', avail > 32 ? 32 : avail);
            if (semi) {
                if (semi > p + 1) {
                    size_t rl = (size_t)(semi - p) + 1;
                    bool sok = true;
                    bool done =
                        decode_and_emit_entity(xs->sink, &xs->last, p, rl, &sok);
                    if (!sok) {
                        xs->stopped = true;
                        return false;
                    }
                    if (done) {
                        p = semi + 1;
                        continue;
                    }
                }
                if (!xs->sink->append(xs->sink->ctx, "&", 1)) {
                    xs->stopped = true;
                    return false;
                }
                xs->last = '&';
                p++;
                continue;
            }
            if (avail <= 32) {
                memcpy(xs->pend, p, avail);
                xs->pend_len = avail;
                p = end;
                continue;
            }
            if (!xs->sink->append(xs->sink->ctx, "&", 1)) {
                xs->stopped = true;
                return false;
            }
            xs->last = '&';
            p++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!emit_space(xs->sink, &xs->last)) {
                xs->stopped = true;
                return false;
            }
            p++;
            while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' ||
                               *p == '\n')) {
                p++;
            }
            continue;
        }
        const char *run = p + 1;
        while (run < end) {
            char ch = *run;
            if (ch == '<' || ch == '&' || ch == ' ' || ch == '\t' ||
                ch == '\r' || ch == '\n') {
                break;
            }
            run++;
        }
        size_t n = (size_t)(run - p);
        if (!xs->sink->append(xs->sink->ctx, p, n)) {
            xs->stopped = true;
            return false;
        }
        xs->last = (uint8_t)run[-1];
        p = run;
    }
    return !xs->stopped;
}

void xhtml_stream_init(xhtml_stream_t *xs, const xhtml_sink_t *sink) {
    memset(xs, 0, sizeof(*xs));
    xs->sink = sink;
    xs->last = sink ? sink->last_byte(sink->ctx) : -1;
}

bool xhtml_stream_feed(xhtml_stream_t *xs, const char *data, size_t len) {
    if (!xs || xs->stopped) {
        return false;
    }
    if (!data || len == 0) {
        return true;
    }
    const char *p = data;
    size_t rem = len;
    if (xs->bom_pos < 3) {
        static const uint8_t BOM[3] = {0xEF, 0xBB, 0xBF};
        while (rem > 0 && xs->bom_pos < 3) {
            if ((uint8_t)*p == BOM[xs->bom_pos]) {
                xs->bom_buf[xs->bom_pos++] = (uint8_t)*p++;
                rem--;
            } else {
                uint8_t old = xs->bom_pos;
                xs->bom_pos = 3;
                if (old > 0 && !stream_process_bytes(xs, (const char *)xs->bom_buf,
                                                     old)) {
                    return false;
                }
                break;
            }
        }
        if (rem == 0) {
            return true;
        }
    }
    return stream_process_bytes(xs, p, rem);
}

bool xhtml_stream_finish(xhtml_stream_t *xs) {
    if (!xs || xs->stopped) {
        return false;
    }
    if (xs->bom_pos > 0 && xs->bom_pos < 3) {
        uint8_t old = xs->bom_pos;
        xs->bom_pos = 3;
        if (!stream_process_bytes(xs, (const char *)xs->bom_buf, old)) {
            return false;
        }
    }
    if (xs->pend_len > 0 && !xs->in_skip) {
        if (xs->pend[0] == '&') {
            if (!xs->sink->append(xs->sink->ctx, "&", 1)) {
                xs->stopped = true;
                return false;
            }
            xs->last = '&';
            char tmp[40];
            size_t rem = xs->pend_len - 1;
            memcpy(tmp, xs->pend + 1, rem);
            xs->pend_len = 0;
            if (rem > 0 && !stream_process_bytes(xs, tmp, rem)) {
                return false;
            }
        } else if (xs->pend[0] == '<') {
            /* The chua dong o EOF: xml_next_tag cung dung tai end. */
            stream_apply_tag(xs, xs->pend, xs->pend_len);
            xs->pend_len = 0;
        }
    }
    xs->pend_len = 0;
    return !xs->stopped;
}
