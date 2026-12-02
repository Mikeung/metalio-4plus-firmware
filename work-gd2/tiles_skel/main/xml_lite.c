// xml_lite.c — xem xml_lite.h. Viết mới cho dự án (không chép code ngoài).
#include "xml_lite.h"

#include <string.h>

size_t xml_utf8_encode(uint32_t cp, char out[4]) {
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        cp = 0xFFFD;
    }
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* Parse 1 entity tai vi tri s (s[0] == '&'). Thanh cong: dien *cp,
 * tra so byte tieu thu (tinh ca '&' va ';'). That bai: tra 0. */
static size_t entity_at(const char *s, size_t remain, uint32_t *cp) {
    if (remain < 3 || s[0] != '&') {
        return 0;
    }
    if (s[1] == '#') {
        size_t i = 2;
        int base = 10;
        if (i < remain && (s[i] == 'x' || s[i] == 'X')) {
            base = 16;
            i++;
        }
        uint32_t v = 0;
        size_t digits = 0;
        while (i < remain && s[i] != ';') {
            char c = s[i];
            int d;
            if (c >= '0' && c <= '9') {
                d = c - '0';
            } else if (base == 16 && c >= 'a' && c <= 'f') {
                d = c - 'a' + 10;
            } else if (base == 16 && c >= 'A' && c <= 'F') {
                d = c - 'A' + 10;
            } else {
                return 0;
            }
            v = v * (uint32_t)base + (uint32_t)d;
            if (v > 0x110000) {
                v = 0x110000; /* tran: se thanh U+FFFD khi encode */
            }
            i++;
            digits++;
        }
        if (digits == 0 || i >= remain || s[i] != ';') {
            return 0;
        }
        *cp = v;
        return i + 1;
    }
    static const struct {
        const char *name;
        uint32_t cp;
    } NAMED[] = {
        {"amp", 38}, {"lt", 60}, {"gt", 62}, {"quot", 34},
        {"apos", 39}, {"nbsp", 0xA0},
    };
    for (size_t k = 0; k < sizeof(NAMED) / sizeof(NAMED[0]); k++) {
        size_t nl = strlen(NAMED[k].name);
        if (remain >= nl + 2 && memcmp(s + 1, NAMED[k].name, nl) == 0 &&
            s[1 + nl] == ';') {
            *cp = NAMED[k].cp;
            return nl + 2;
        }
    }
    return 0;
}

size_t xml_decode_entities(const char *src, size_t len, char *out,
                           size_t out_cap) {
    if (!out || out_cap == 0) {
        return 0;
    }
    size_t o = 0;
    size_t i = 0;
    while (i < len) {
        if (src[i] == '&') {
            uint32_t cp;
            size_t used = entity_at(src + i, len - i, &cp);
            if (used > 0) {
                char tmp[4];
                size_t n = xml_utf8_encode(cp, tmp);
                if (o + n > out_cap - 1) {
                    break;
                }
                memcpy(out + o, tmp, n);
                o += n;
                i += used;
                continue;
            }
        }
        if (o + 1 > out_cap - 1) {
            break;
        }
        out[o++] = src[i++];
    }
    out[o] = '\0';
    return o;
}

/* ------------------------------------------------------------------ */
/* Quet the                                                            */
/* ------------------------------------------------------------------ */
static bool is_name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == ':' || c == '.' || c == '-' ||
           c == '_';
}

// Tim '>' ket thuc the bat dau sau vi tri p (p dang o trong the),
// ton trong dau nhay don/kep. Tra con tro toi '>' hoac end.
static const char *find_tag_end(const char *p, const char *end) {
    char quote = 0;
    while (p < end) {
        char c = *p;
        if (quote) {
            if (c == quote) {
                quote = 0;
            }
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '>') {
            return p;
        }
        p++;
    }
    return end;
}

bool xml_next_tag(const char **cursor, const char *end, xml_tag_t *out) {
    const char *p = *cursor;
    while (p < end) {
        const char *lt = memchr(p, '<', (size_t)(end - p));
        if (!lt || lt + 1 >= end) {
            *cursor = end;
            return false;
        }
        char c1 = lt[1];
        if (c1 == '!') {
            /* comment hoac khai bao */
            if (lt + 3 < end && lt[2] == '-' && lt[3] == '-') {
                const char *close = lt + 4;
                p = end;
                while (close + 2 < end) {
                    if (close[0] == '-' && close[1] == '-' &&
                        close[2] == '>') {
                        p = close + 3;
                        break;
                    }
                    close++;
                }
            } else {
                const char *gt = find_tag_end(lt + 2, end);
                p = (gt < end) ? gt + 1 : end;
            }
            continue;
        }
        if (c1 == '?') {
            const char *gt = find_tag_end(lt + 2, end);
            p = (gt < end) ? gt + 1 : end;
            continue;
        }
        bool closing = false;
        const char *np = lt + 1;
        if (c1 == '/') {
            closing = true;
            np = lt + 2;
        }
        if (np >= end || !is_name_char(*np)) {
            /* '<' khong mo the hop le (vd text tho) — bo qua ky tu nay */
            p = lt + 1;
            continue;
        }
        const char *name_start = np;
        while (np < end && is_name_char(*np)) {
            np++;
        }
        const char *gt = find_tag_end(np, end);
        /* self-closing: ky tu khong-trang cuoi cung truoc '>' la '/' */
        bool self_closing = false;
        if (gt > np) {
            const char *q = gt - 1;
            while (q > np && (*q == ' ' || *q == '\t' || *q == '\r' ||
                              *q == '\n')) {
                q--;
            }
            self_closing = (*q == '/');
        }
        const char *attrs_end = gt;
        if (self_closing) {
            const char *q = gt - 1;
            while (q > np && *q != '/') {
                q--;
            }
            attrs_end = q;
        }
        out->name = name_start;
        out->name_len = (size_t)(np - name_start);
        out->attrs = np;
        out->attrs_len = (size_t)(attrs_end - np);
        out->after = (gt < end) ? gt + 1 : end;
        out->closing = closing;
        out->self_closing = self_closing;
        *cursor = out->after;
        return true;
    }
    *cursor = end;
    return false;
}

bool xml_tag_attr(const xml_tag_t *tag, const char *attr_name, char *out,
                  size_t out_cap) {
    if (!out || out_cap == 0) {
        return false;
    }
    out[0] = '\0';
    size_t want = strlen(attr_name);
    const char *p = tag->attrs;
    const char *end = tag->attrs + tag->attrs_len;
    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' ||
                           *p == '\n' || *p == '/')) {
            p++;
        }
        if (p >= end) {
            break;
        }
        const char *ns = p;
        while (p < end && *p != '=' && *p != ' ' && *p != '\t' &&
               *p != '\r' && *p != '\n' && *p != '/' && *p != '>') {
            p++;
        }
        size_t nl = (size_t)(p - ns);
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' ||
                            *p == '\n')) {
            p++;
        }
        if (p >= end || *p != '=') {
            /* thuoc tinh khong co gia tri — bo qua */
            continue;
        }
        p++;
        while (p < end && (*p == ' ' || *p == '\t')) {
            p++;
        }
        if (p >= end || (*p != '"' && *p != '\'')) {
            continue;
        }
        char quote = *p++;
        const char *vs = p;
        while (p < end && *p != quote) {
            p++;
        }
        if (nl == want && memcmp(ns, attr_name, nl) == 0) {
            xml_decode_entities(vs, (size_t)(p - vs), out, out_cap);
            return true;
        }
        if (p < end) {
            p++; /* qua dau nhay dong */
        }
    }
    return false;
}

size_t xml_element_text(const char *content_start, const char *end,
                        const char *name, char *out, size_t out_cap) {
    if (!out || out_cap == 0) {
        return 0;
    }
    out[0] = '\0';
    size_t name_len = strlen(name);
    /* Tim the dong </name ...> dau tien. */
    const char *close_at = NULL;
    const char *scan = content_start;
    while (scan + 2 + name_len <= end) {
        const char *lt = memchr(scan, '<', (size_t)(end - scan));
        if (!lt || lt + 2 + name_len > end) {
            break;
        }
        if (lt[1] == '/' && memcmp(lt + 2, name, name_len) == 0) {
            char after = (lt + 2 + name_len < end) ? lt[2 + name_len] : '>';
            if (after == '>' || after == ' ' || after == '\t' ||
                after == '\r' || after == '\n') {
                close_at = lt;
                break;
            }
        }
        scan = lt + 1;
    }
    const char *limit = close_at ? close_at : end;
    size_t o = 0;
    bool pending_space = false;
    const char *p = content_start;
    while (p < limit) {
        char c = *p;
        if (c == '<') {
            const char *gt = find_tag_end(p + 1, limit);
            p = (gt < limit) ? gt + 1 : limit;
            continue;
        }
        uint32_t cp;
        size_t used = 0;
        if (c == '&') {
            used = entity_at(p, (size_t)(limit - p), &cp);
        }
        if (used > 0) {
            if (cp == 0xA0) {
                cp = ' ';
            }
            if (cp == ' ' || cp == '\t' || cp == '\r' || cp == '\n') {
                pending_space = o > 0;
                p += used;
                continue;
            }
            if (pending_space && o > 0 && o + 1 < out_cap) {
                out[o++] = ' ';
            }
            pending_space = false;
            char tmp[4];
            size_t n = xml_utf8_encode(cp, tmp);
            if (o + n > out_cap - 1) {
                break;
            }
            memcpy(out + o, tmp, n);
            o += n;
            p += used;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            pending_space = o > 0;
            p++;
            continue;
        }
        if (pending_space && o > 0 && o + 1 < out_cap) {
            out[o++] = ' ';
        }
        pending_space = false;
        if (o + 1 > out_cap - 1) {
            break;
        }
        out[o++] = c;
        p++;
    }
    out[o] = '\0';
    return o;
}
