// xml_lite.h — Tiện ích XML/HTML tối thiểu, THUẦN C (không phụ thuộc
// ESP-IDF) để biên dịch được cả trên host cho host test.
//
// Phục vụ engine EPUB (GĐ3-B1): quét thẻ, lấy thuộc tính, lấy text của
// một element (container.xml / OPF / NCX / nav.xhtml). Không phải một
// XML parser đầy đủ: không kiểm tra well-formed, không xử lý namespace
// ngoài việc giữ nguyên tên thẻ có tiền tố (dc:title, epub:type...),
// không hỗ trợ CDATA trong text (gặp thì bỏ qua như một thẻ).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Mã hoá 1 codepoint Unicode thành UTF-8 trong out (cần >= 4 byte).
// Codepoint không hợp lệ -> U+FFFD. Trả số byte đã ghi (1..4).
size_t xml_utf8_encode(uint32_t cp, char out[4]);

// Giải mã entity XML/HTML trong src[0..len) vào out (luôn kết thúc
// NUL, cap tính cả NUL). Hỗ trợ: &amp; &lt; &gt; &quot; &apos;
// &nbsp; (-> U+00A0) &#NNN; &#xHH;. Entity lạ -> chép nguyên văn.
// Trả số byte đã ghi (không tính NUL).
size_t xml_decode_entities(const char *src, size_t len, char *out,
                           size_t out_cap);

// Một thẻ tìm thấy trong tài liệu. Các con trỏ trỏ vào tài liệu gốc
// (không sở hữu, không kết thúc NUL — dùng kèm độ dài).
typedef struct {
    const char *name;  // tên thẻ, vd "item", "dc:title"
    size_t name_len;
    const char *attrs;  // vùng thuộc tính thô (sau tên thẻ, trước '>')
    size_t attrs_len;
    const char *after;  // byte đầu tiên sau '>'
    bool closing;       // </name>
    bool self_closing;  // <name/>
} xml_tag_t;

// Tìm thẻ kế tiếp tại/từ *cursor trong [cursor, end): bỏ qua text,
// comment <!-- -->, khai báo <!...> và <?...?>. Thành công: điền
// *out, *cursor = out->after, trả true. Hết tài liệu: *cursor = end,
// trả false.
bool xml_next_tag(const char **cursor, const char *end, xml_tag_t *out);

// Tìm thuộc tính `attr_name` (phân biệt hoa thường như XML) trong thẻ;
// giá trị được giải mã entity vào out. Trả true nếu có thuộc tính.
bool xml_tag_attr(const xml_tag_t *tag, const char *attr_name, char *out,
                  size_t out_cap);

// Text của element mà thẻ mở kết thúc tại content_start: lấy nội dung
// tới thẻ đóng </name> đầu tiên khớp (không xử lý lồng cùng tên), bỏ
// mọi thẻ con, giải mã entity, gộp chuỗi khoảng trắng (kể cả U+00A0)
// thành 1 dấu cách, cắt đầu/cuối. Ghi vào out, trả số byte.
size_t xml_element_text(const char *content_start, const char *end,
                        const char *name, char *out, size_t out_cap);
