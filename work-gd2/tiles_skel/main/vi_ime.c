// vi_ime.c — xem vi_ime.h. Thuần C, không phụ thuộc ESP-IDF:
// biên dịch được trên host để chạy host test (test/host_test_ime.c).
#include "vi_ime.h"

#include <stdint.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Bảng chữ ghép sẵn (precomposed)                                     */
/* ------------------------------------------------------------------ */
/* tone: 0=không, 1=sắc, 2=huyền, 3=hỏi, 4=ngã, 5=nặng — thứ tự cột
 * trong các bảng dưới đây đúng theo thứ tự này. */
enum { MOD_NONE = 0, MOD_CIRC = 1, MOD_BREVE = 2, MOD_HORN = 3, MOD_DBAR = 4 };

typedef struct {
    char base; /* 'a'..'z' thường */
    int mod;
    bool upper;
} vc_t;

/* Trả bảng 6 codepoint của (nguyên âm, dấu phụ); NULL nếu không có. */
static const uint32_t *vowel_table(char base, int mod) {
    static const uint32_t T_A[6] = {0x61, 0xE1, 0xE0, 0x1EA3, 0xE3, 0x1EA1};
    static const uint32_t T_A_BREVE[6] = {0x103, 0x1EAF, 0x1EB1, 0x1EB3, 0x1EB5, 0x1EB7};
    static const uint32_t T_A_CIRC[6] = {0xE2, 0x1EA5, 0x1EA7, 0x1EA9, 0x1EAB, 0x1EAD};
    static const uint32_t T_E[6] = {0x65, 0xE9, 0xE8, 0x1EBB, 0x1EBD, 0x1EB9};
    static const uint32_t T_E_CIRC[6] = {0xEA, 0x1EBF, 0x1EC1, 0x1EC3, 0x1EC5, 0x1EC7};
    static const uint32_t T_I[6] = {0x69, 0xED, 0xEC, 0x1EC9, 0x129, 0x1ECB};
    static const uint32_t T_O[6] = {0x6F, 0xF3, 0xF2, 0x1ECF, 0xF5, 0x1ECD};
    static const uint32_t T_O_CIRC[6] = {0xF4, 0x1ED1, 0x1ED3, 0x1ED5, 0x1ED7, 0x1ED9};
    static const uint32_t T_O_HORN[6] = {0x1A1, 0x1EDB, 0x1EDD, 0x1EDF, 0x1EE1, 0x1EE3};
    static const uint32_t T_U[6] = {0x75, 0xFA, 0xF9, 0x1EE7, 0x169, 0x1EE5};
    static const uint32_t T_U_HORN[6] = {0x1B0, 0x1EE9, 0x1EEB, 0x1EED, 0x1EEF, 0x1EF1};
    static const uint32_t T_Y[6] = {0x79, 0xFD, 0x1EF3, 0x1EF7, 0x1EF9, 0x1EF5};
    switch (base) {
        case 'a':
            if (mod == MOD_BREVE) return T_A_BREVE;
            if (mod == MOD_CIRC) return T_A_CIRC;
            return mod == MOD_NONE ? T_A : NULL;
        case 'e':
            if (mod == MOD_CIRC) return T_E_CIRC;
            return mod == MOD_NONE ? T_E : NULL;
        case 'i':
            return mod == MOD_NONE ? T_I : NULL;
        case 'o':
            if (mod == MOD_CIRC) return T_O_CIRC;
            if (mod == MOD_HORN) return T_O_HORN;
            return mod == MOD_NONE ? T_O : NULL;
        case 'u':
            if (mod == MOD_HORN) return T_U_HORN;
            return mod == MOD_NONE ? T_U : NULL;
        case 'y':
            return mod == MOD_NONE ? T_Y : NULL;
        default:
            return NULL;
    }
}

static bool is_vowel_base(char b) {
    return b == 'a' || b == 'e' || b == 'i' || b == 'o' || b == 'u' ||
           b == 'y';
}

/* Codepoint thường -> hoa (chỉ cho các chữ cái dùng trong engine). */
static uint32_t cp_to_upper(uint32_t cp) {
    if (cp >= 'a' && cp <= 'z') return cp - 0x20;
    if (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7) return cp - 0x20;
    if (cp == 0x103) return 0x102;  /* ă -> Ă */
    if (cp == 0x1A1) return 0x1A0;  /* ơ -> Ơ */
    if (cp == 0x1B0) return 0x1AF;  /* ư -> Ư */
    if (cp == 0x111) return 0x110;  /* đ -> Đ */
    if (cp >= 0x1EA0 && cp <= 0x1EF9 && (cp & 1)) return cp - 1;
    return cp;
}

static int utf8_encode(uint32_t cp, char *out) {
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    out[0] = (char)(0xE0 | (cp >> 12));
    out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
}

/* ------------------------------------------------------------------ */
/* Vị trí đặt dấu thanh (quy tắc hiện hành — xem vi_ime.h)             */
/* ------------------------------------------------------------------ */
/* Trả chỉ số trong vc[] nhận dấu thanh; -1 nếu không có nguyên âm. */
static int tone_target(const vc_t *vc, int n) {
    /* "qu"/"gi" ở đầu + còn nguyên âm sau: u/i là phụ âm trượt. */
    int excl = -1;
    if (n >= 3 && vc[0].base == 'q' && vc[1].base == 'u') {
        for (int i = 2; i < n; i++) {
            if (is_vowel_base(vc[i].base)) { excl = 1; break; }
        }
    } else if (n >= 3 && vc[0].base == 'g' && vc[1].base == 'i') {
        for (int i = 2; i < n; i++) {
            if (is_vowel_base(vc[i].base)) { excl = 1; break; }
        }
    }
    int vowels[VI_RAW_MAX];
    int nv = 0;
    for (int i = 0; i < n; i++) {
        if (is_vowel_base(vc[i].base) && i != excl) {
            vowels[nv++] = i;
        }
    }
    if (nv == 0) return -1;
    /* 1) nguyên âm có dấu phụ — lấy cái cuối cùng. */
    int target = -1;
    for (int k = 0; k < nv; k++) {
        if (vc[vowels[k]].mod != MOD_NONE) target = vowels[k];
    }
    if (target >= 0) return target;
    /* 2) có phụ âm cuối -> nguyên âm cuối. */
    int last_v = vowels[nv - 1];
    for (int i = last_v + 1; i < n; i++) {
        if (!is_vowel_base(vc[i].base) || i == excl) {
            return last_v;
        }
    }
    /* 3) âm tiết mở: 1 -> chính nó; >=3 -> giữa; 2 -> đầu, NGOẠI
     * TRỪ cặp "oa": dấu trên a (thứ hai) — theo đúng từ mẫu "xoá"
     * trong yêu cầu GĐ5-C (cùng họ quy ước với "hoà"; cặp ia/ua/uy/
     * oe vẫn theo quy tắc hiện hành trên nguyên âm đầu: mía, mùa,
     * túy, khỏe). Đảo lựa chọn này chỉ cần sửa đúng dòng dưới đây. */
    if (nv == 1) return vowels[0];
    if (nv == 2) {
        if (vc[vowels[0]].base == 'o' && vc[vowels[1]].base == 'a') {
            return vowels[1];
        }
        return vowels[0];
    }
    return vowels[1];
}

/* ------------------------------------------------------------------ */
/* Ghép một từ từ phím thô                                             */
/* ------------------------------------------------------------------ */
typedef struct {
    vc_t vc[VI_RAW_MAX];
    int n;
    int tone; /* 0..5 */
} syl_t;

static bool syl_has_vowel(const syl_t *s) {
    for (int i = 0; i < s->n; i++) {
        if (is_vowel_base(s->vc[i].base)) return true;
    }
    return false;
}

static void syl_push(syl_t *s, char base, int mod, bool upper) {
    if (s->n >= VI_RAW_MAX) return;
    s->vc[s->n].base = base;
    s->vc[s->n].mod = mod;
    s->vc[s->n].upper = upper;
    s->n++;
}

static int telex_tone_of(char lc) {
    switch (lc) {
        case 's': return 1;
        case 'f': return 2;
        case 'r': return 3;
        case 'x': return 4;
        case 'j': return 5;
        default: return 0;
    }
}

/* Phát lại phím thô theo luật Telex -> âm tiết đã ghép cấu trúc. */
static void telex_build(const char *raw, size_t len, syl_t *s) {
    s->n = 0;
    s->tone = 0;
    for (size_t k = 0; k < len; k++) {
        char rc = raw[k];
        bool upper = (rc >= 'A' && rc <= 'Z');
        char lc = upper ? (char)(rc - 'A' + 'a') : rc;
        if (lc < 'a' || lc > 'z') {
            syl_push(s, lc, MOD_NONE, upper); /* không xảy ra qua feed */
            continue;
        }
        /* dd -> đ: d thứ hai biến d ngay trước thành đ. */
        if (lc == 'd' && s->n > 0 && s->vc[s->n - 1].base == 'd' &&
            s->vc[s->n - 1].mod == MOD_NONE) {
            s->vc[s->n - 1].mod = MOD_DBAR;
            continue;
        }
        /* aa/ee/oo -> â/ê/ô: ký tự nhân đôi ngay sau nguyên âm gốc. */
        if ((lc == 'a' || lc == 'e' || lc == 'o') && s->n > 0 &&
            s->vc[s->n - 1].base == lc &&
            s->vc[s->n - 1].mod == MOD_NONE) {
            s->vc[s->n - 1].mod = MOD_CIRC;
            continue;
        }
        /* w: ă/ơ/ư — tìm nguyên âm đầu tiên khi quét ngược từ cuối;
         * chỉ áp cho nguyên âm đó nếu nó là a/o/u chưa có dấu phụ. */
        if (lc == 'w') {
            int vi = -1;
            for (int i = s->n - 1; i >= 0; i--) {
                if (is_vowel_base(s->vc[i].base)) { vi = i; break; }
            }
            if (vi < 0) {
                syl_push(s, 'u', MOD_HORN, upper); /* w đứng riêng = ư */
                continue;
            }
            vc_t *v = &s->vc[vi];
            if (v->mod == MOD_NONE && v->base == 'a') {
                v->mod = MOD_BREVE;
                continue;
            }
            if (v->mod == MOD_NONE && (v->base == 'o' || v->base == 'u')) {
                v->mod = MOD_HORN;
                /* "uow" = "ươ": o vừa gắn móc mà ngay trước nó là u
                 * chưa dấu phụ thì u cũng thành ư — trừ khi u là
                 * phụ âm trượt của "qu" ("quow" = "quơ"). */
                if (v->base == 'o' && vi >= 1 &&
                    s->vc[vi - 1].base == 'u' &&
                    s->vc[vi - 1].mod == MOD_NONE &&
                    !(vi - 1 == 1 && s->vc[0].base == 'q')) {
                    s->vc[vi - 1].mod = MOD_HORN;
                }
                continue;
            }
            syl_push(s, 'w', MOD_NONE, upper); /* không áp được: chữ w */
            continue;
        }
        /* Dấu thanh: chỉ khi đã có nguyên âm; chưa có -> chữ thường
         * (hoàn nguyên). Gõ dấu khác = thay dấu. */
        int tone = telex_tone_of(lc);
        if (tone != 0 && syl_has_vowel(s)) {
            s->tone = tone;
            continue;
        }
        if (lc == 'z') {
            if (s->tone != 0) {
                s->tone = 0;
                continue;
            }
            syl_push(s, 'z', MOD_NONE, upper);
            continue;
        }
        syl_push(s, lc, MOD_NONE, upper);
    }
}

/* Phím số VNI có áp dụng được lên âm tiết hiện tại không? (quyết
 * định biên: áp được -> phím của từ; không -> chữ số thường + chốt
 * từ). Phải khớp tuyệt đối với cách vni_build áp dụng. */
static bool vni_digit_applies(const syl_t *s, char d) {
    if (d >= '1' && d <= '5') {
        return syl_has_vowel(s);
    }
    switch (d) {
        case '6':
            for (int i = s->n - 1; i >= 0; i--) {
                char b = s->vc[i].base;
                if ((b == 'a' || b == 'e' || b == 'o') &&
                    s->vc[i].mod == MOD_NONE) return true;
            }
            return false;
        case '7':
            for (int i = s->n - 1; i >= 0; i--) {
                char b = s->vc[i].base;
                if ((b == 'o' || b == 'u') && s->vc[i].mod == MOD_NONE)
                    return true;
            }
            return false;
        case '8':
            for (int i = s->n - 1; i >= 0; i--) {
                if (s->vc[i].base == 'a' && s->vc[i].mod == MOD_NONE)
                    return true;
            }
            return false;
        case '9':
            for (int i = s->n - 1; i >= 0; i--) {
                if (s->vc[i].base == 'd' && s->vc[i].mod == MOD_NONE)
                    return true;
                if (is_vowel_base(s->vc[i].base)) return false;
            }
            return false;
        case '0':
            if (s->tone != 0) return true;
            for (int i = s->n - 1; i >= 0; i--) {
                if (is_vowel_base(s->vc[i].base) &&
                    s->vc[i].mod != MOD_NONE) return true;
            }
            return false;
        default:
            return false;
    }
}

/* Phát lại phím thô theo luật VNI. Phím số trong raw đều đã qua
 * vni_digit_applies ở feed() nên ở đây áp dụng vô điều kiện. */
static void vni_build(const char *raw, size_t len, syl_t *s) {
    s->n = 0;
    s->tone = 0;
    for (size_t k = 0; k < len; k++) {
        char rc = raw[k];
        bool upper = (rc >= 'A' && rc <= 'Z');
        char lc = upper ? (char)(rc - 'A' + 'a') : rc;
        if (lc >= 'a' && lc <= 'z') {
            syl_push(s, lc, MOD_NONE, upper);
            continue;
        }
        if (lc < '0' || lc > '9') {
            syl_push(s, lc, MOD_NONE, upper); /* không xảy ra qua feed */
            continue;
        }
        if (lc >= '1' && lc <= '5') {
            s->tone = lc - '0'; /* 1 sắc 2 huyền 3 hỏi 4 ngã 5 nặng */
            continue;
        }
        switch (lc) {
            case '6':
                for (int i = s->n - 1; i >= 0; i--) {
                    char b = s->vc[i].base;
                    if ((b == 'a' || b == 'e' || b == 'o') &&
                        s->vc[i].mod == MOD_NONE) {
                        s->vc[i].mod = MOD_CIRC;
                        break;
                    }
                }
                break;
            case '7':
                for (int i = s->n - 1; i >= 0; i--) {
                    char b = s->vc[i].base;
                    if ((b == 'o' || b == 'u') &&
                        s->vc[i].mod == MOD_NONE) {
                        s->vc[i].mod = MOD_HORN;
                        /* "uo7" = "ươ" như Telex "uow" (trừ "qu"). */
                        if (b == 'o' && i >= 1 &&
                            s->vc[i - 1].base == 'u' &&
                            s->vc[i - 1].mod == MOD_NONE &&
                            !(i - 1 == 1 && s->vc[0].base == 'q')) {
                            s->vc[i - 1].mod = MOD_HORN;
                        }
                        break;
                    }
                }
                break;
            case '8':
                for (int i = s->n - 1; i >= 0; i--) {
                    if (s->vc[i].base == 'a' &&
                        s->vc[i].mod == MOD_NONE) {
                        s->vc[i].mod = MOD_BREVE;
                        break;
                    }
                }
                break;
            case '9':
                for (int i = s->n - 1; i >= 0; i--) {
                    if (s->vc[i].base == 'd' &&
                        s->vc[i].mod == MOD_NONE) {
                        s->vc[i].mod = MOD_DBAR;
                        break;
                    }
                    if (is_vowel_base(s->vc[i].base)) break;
                }
                break;
            case '0':
                if (s->tone != 0) {
                    s->tone = 0;
                } else {
                    for (int i = s->n - 1; i >= 0; i--) {
                        if (is_vowel_base(s->vc[i].base) &&
                            s->vc[i].mod != MOD_NONE) {
                            s->vc[i].mod = MOD_NONE;
                            break;
                        }
                    }
                }
                break;
            default:
                break;
        }
    }
}

/* Âm tiết đã ghép cấu trúc -> chuỗi UTF-8. Trả số byte đã ghi. */
static size_t syl_render(const syl_t *s, char *out, size_t out_sz) {
    int target = s->tone != 0 ? tone_target(s->vc, s->n) : -1;
    size_t len = 0;
    for (int i = 0; i < s->n; i++) {
        const vc_t *v = &s->vc[i];
        uint32_t cp;
        if (v->mod == MOD_DBAR) {
            cp = 0x111;
        } else {
            const uint32_t *tab = vowel_table(v->base, v->mod);
            if (tab != NULL) {
                cp = tab[i == target ? s->tone : 0];
            } else {
                cp = (uint32_t)(unsigned char)v->base;
            }
        }
        if (v->upper) cp = cp_to_upper(cp);
        char tmp[3];
        int tl = utf8_encode(cp, tmp);
        if (len + (size_t)tl > out_sz) break;
        memcpy(out + len, tmp, (size_t)tl);
        len += (size_t)tl;
    }
    return len;
}

/* ------------------------------------------------------------------ */
/* Editor                                                              */
/* ------------------------------------------------------------------ */
static void editor_recompose(vi_editor_t *ed) {
    char comp[VI_TEXT_MAX + 1];
    size_t clen;
    if (ed->lang == VI_LANG_EN || ed->raw_len == 0) {
        memcpy(comp, ed->raw, ed->raw_len);
        clen = ed->raw_len;
    } else {
        syl_t s;
        if (ed->lang == VI_LANG_TELEX) {
            telex_build(ed->raw, ed->raw_len, &s);
        } else {
            vni_build(ed->raw, ed->raw_len, &s);
        }
        clen = syl_render(&s, comp, sizeof(comp) - 1);
    }
    /* Ghi đè phần đuôi text từ word_start bằng dạng đã ghép. */
    size_t room = VI_TEXT_MAX - ed->word_start;
    if (clen > room) clen = room;
    memcpy(ed->text + ed->word_start, comp, clen);
    ed->text_len = ed->word_start + clen;
    ed->text[ed->text_len] = '\0';
}

static void editor_flush_word(vi_editor_t *ed) {
    ed->raw_len = 0;
    ed->raw[0] = '\0';
    ed->word_start = ed->text_len;
}

static void editor_append_literal(vi_editor_t *ed, char c) {
    if (ed->text_len < VI_TEXT_MAX) {
        ed->text[ed->text_len++] = c;
        ed->text[ed->text_len] = '\0';
    }
    ed->word_start = ed->text_len;
}

void vi_editor_init(vi_editor_t *ed, vi_lang_t lang) {
    memset(ed, 0, sizeof(*ed));
    ed->lang = lang;
}

void vi_editor_set_text(vi_editor_t *ed, const char *text) {
    ed->text_len = 0;
    ed->text[0] = '\0';
    ed->raw_len = 0;
    ed->raw[0] = '\0';
    ed->word_start = 0;
    if (text == NULL) return;
    size_t n = strlen(text);
    if (n > VI_TEXT_MAX) {
        n = VI_TEXT_MAX;
        while (n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80) n--;
    }
    memcpy(ed->text, text, n);
    ed->text[n] = '\0';
    ed->text_len = n;
    ed->word_start = n;
}

void vi_editor_set_lang(vi_editor_t *ed, vi_lang_t lang) {
    editor_flush_word(ed);
    ed->lang = lang;
}

void vi_editor_clear(vi_editor_t *ed) {
    ed->text_len = 0;
    ed->text[0] = '\0';
    ed->raw_len = 0;
    ed->raw[0] = '\0';
    ed->word_start = 0;
}

static bool is_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
static bool is_digit(char c) { return c >= '0' && c <= '9'; }

void vi_editor_feed(vi_editor_t *ed, char c) {
    if (c < 0x20 || c > 0x7E) return;
    bool in_word = false;
    if (ed->lang == VI_LANG_EN) {
        in_word = is_letter(c) || is_digit(c);
    } else if (ed->lang == VI_LANG_TELEX) {
        in_word = is_letter(c);
    } else { /* VNI */
        if (is_letter(c)) {
            in_word = true;
        } else if (is_digit(c)) {
            syl_t s;
            vni_build(ed->raw, ed->raw_len, &s);
            in_word = vni_digit_applies(&s, c);
        }
    }
    if (!in_word) {
        editor_flush_word(ed);
        editor_append_literal(ed, c);
        return;
    }
    if (ed->raw_len >= VI_RAW_MAX) {
        editor_flush_word(ed); /* từ quá dài: chốt, bắt đầu từ mới */
    }
    ed->raw[ed->raw_len++] = c;
    ed->raw[ed->raw_len] = '\0';
    editor_recompose(ed);
}

void vi_editor_backspace(vi_editor_t *ed) {
    if (ed->raw_len > 0) {
        ed->raw[--ed->raw_len] = '\0';
        editor_recompose(ed);
        return;
    }
    if (ed->text_len == 0) return;
    size_t i = ed->text_len - 1;
    while (i > 0 && ((unsigned char)ed->text[i] & 0xC0) == 0x80) i--;
    ed->text_len = i;
    ed->text[i] = '\0';
    ed->word_start = ed->text_len;
}

const char *vi_editor_text(const vi_editor_t *ed) { return ed->text; }

size_t vi_editor_char_count(const vi_editor_t *ed) {
    size_t cnt = 0;
    for (size_t i = 0; i < ed->text_len; i++) {
        if (((unsigned char)ed->text[i] & 0xC0) != 0x80) cnt++;
    }
    return cnt;
}
