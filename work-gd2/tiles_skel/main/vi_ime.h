// vi_ime.h — Engine gõ tiếng Việt THUẦN C (không phụ thuộc ESP-IDF)
// cho bàn phím chạm (GĐ5-C, quyết định 6.14).
//
// Mô hình: một "editor" giữ toàn bộ văn bản (UTF-8) của trường nhập.
// Từ đang gõ (word) được giữ dưới dạng các PHÍM THÔ (raw keystrokes,
// chỉ ASCII) và được GHÉP LẠI từ đầu sau mỗi phím — nhờ vậy:
//   - sửa dấu khi gõ thêm nguyên âm sau (a -> s -> a = "ấ") tự đúng;
//   - Backspace gỡ theo từng phím thô: "việt" (raw "vieetj") xoá 1
//     lần -> "viêt" (raw "vieet"), nhất quán và đoán trước được;
//   - chuyển chế độ ngôn ngữ = chốt (flush) từ đang gõ như cũ.
// Từ kết thúc khi gặp ký tự biên (khoảng trắng, dấu câu; ở Telex cả
// chữ số; ở VNI chữ số là phím dấu nên không phải biên trừ khi không
// áp dụng được — khi đó chữ số thành ký tự thường và cũng chốt từ).
//
// Chế độ:
//   - VI_LANG_EN: gõ nguyên văn (chữ + số thành từ, còn lại là biên).
//   - VI_LANG_TELEX: aa->â, aw->ă, ee->ê, oo->ô, ow->ơ, uw->ư,
//     w->ư (khi âm tiết chưa có nguyên âm), dd->đ; dấu thanh:
//     s=sắc, f=huyền, r=hỏi, x=ngã, j=nặng, z=gỡ dấu thanh. Phím dấu
//     gõ khi chưa có nguyên âm thì là chữ thường (hoàn nguyên: "sf"
//     giữ nguyên "sf"). Gõ lại phím dấu khác = thay dấu (chuẩn
//     UniKey). Đặt dấu thanh theo quy tắc HIỆN HÀNH:
//       1) nguyên âm có dấu phụ (ă â ê ô ơ ư) — lấy nguyên âm có dấu
//          phụ CUỐI cùng ("tiếng"->ê, "người"->ơ, "được"->ơ);
//       2) "qu"/"gi" + nguyên âm sau: u/i của cặp đôi tính là phụ âm
//          ("quý"->ý, "giá"->á, "quỳnh"->y);
//       3) có phụ âm cuối -> nguyên âm cuối ("toán"->a, "hoàn"->a);
//       4) không phụ âm cuối: 2 nguyên âm -> nguyên âm ĐẦU ("mía",
//          "túy", "khỏe", "mùa") — NGOẠI TRỪ cặp "oa" đặt trên a
//          (thứ hai) theo đúng từ mẫu "xoá" của yêu cầu GĐ5-C (cùng
//          họ quy ước với "hoà"); 3 nguyên âm -> nguyên âm GIỮA
//          ("thoài", "ngoài").
//   - VI_LANG_VNI: 1 sắc, 2 huyền, 3 hỏi, 4 ngã, 5 nặng, 6 mũ
//     (â/ê/ô), 7 móc (ơ/ư), 8 trăng (ă), 9 gạch (đ — áp cho d đứng
//     trước trong cùng từ, không qua nguyên âm), 0 gỡ dấu (gỡ dấu
//     thanh trước, rồi tới dấu phụ). Đặt dấu thanh như Telex.
//
// Giới hạn: văn bản tối đa VI_TEXT_MAX byte UTF-8; từ đang gõ tối
// đa VI_RAW_MAX phím thô (quá thì tự chốt từ và bắt đầu từ mới).
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VI_TEXT_MAX 255
#define VI_RAW_MAX 48

typedef enum {
    VI_LANG_EN = 0,
    VI_LANG_TELEX,
    VI_LANG_VNI,
} vi_lang_t;

typedef struct {
    vi_lang_t lang;
    char text[VI_TEXT_MAX + 1]; /* toàn bộ văn bản, UTF-8, có NUL */
    size_t text_len;            /* = strlen(text) */
    char raw[VI_RAW_MAX + 1];   /* phím thô của từ đang gõ */
    size_t raw_len;
    size_t word_start;          /* offset byte trong text: từ đang
                                   gõ (đã ghép) bắt đầu tại đây */
} vi_editor_t;

void vi_editor_init(vi_editor_t *ed, vi_lang_t lang);
/* Đặt văn bản ban đầu (đã chốt sẵn; từ đang gõ rỗng). Cắt an toàn
 * theo biên UTF-8 nếu quá dài. */
void vi_editor_set_text(vi_editor_t *ed, const char *text);
/* Chuyển ngôn ngữ: chốt từ đang gõ theo dạng hiện tại rồi đổi. */
void vi_editor_set_lang(vi_editor_t *ed, vi_lang_t lang);
void vi_editor_clear(vi_editor_t *ed);
/* Nạp 1 ký tự ASCII in được (0x20..0x7E). Ký tự ngoài khoảng bị bỏ
 * qua. Đây là điểm vào DUY NHẤT cho phím ký tự + dấu cách + dấu câu. */
void vi_editor_feed(vi_editor_t *ed, char c);
/* Xoá lùi: còn phím thô -> bỏ phím thô cuối và ghép lại; hết từ ->
 * xoá ký tự UTF-8 cuối của phần đã chốt. */
void vi_editor_backspace(vi_editor_t *ed);
const char *vi_editor_text(const vi_editor_t *ed);
/* Số ký tự (codepoint) trong văn bản — dùng cho mặt nạ mật khẩu. */
size_t vi_editor_char_count(const vi_editor_t *ed);

#ifdef __cplusplus
}
#endif
