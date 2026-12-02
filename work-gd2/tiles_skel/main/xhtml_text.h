// xhtml_text.h — Trích văn bản thuần từ một tài liệu XHTML (THUẦN C,
// không phụ thuộc ESP-IDF — chạy được trên host cho host test).
//
// Quy tắc (đủ cho sách EPUB thông thường):
//   - bỏ mọi thẻ; nội dung của <head>, <script>, <style>, <svg> bị
//     bỏ hẳn (không trích);
//   - thẻ block (p, div, h1..h6, li, ul, ol, table, tr, blockquote,
//     pre, section, article, header, footer, nav, figure, hr...) và
//     <br> -> đảm bảo xuống dòng (ngắt đoạn cho engine phân trang,
//     vốn coi '\n' là hết đoạn);
//   - entity: &amp; &lt; &gt; &quot; &apos; &nbsp; (-> dấu cách)
//     &#NNN; &#xHH; — qua xml_lite;
//   - khoảng trắng trong văn bản gốc (kể cả newline của mã nguồn)
//     gộp thành 1 dấu cách; dấu cách không bao giờ đứng đầu dòng.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Đích ghi do caller quản (trên máy thật: luồng văn bản trong PSRAM
// của module epub; trên host: buffer tĩnh của test).
typedef struct {
    void *ctx;
    // Nối n byte; trả false = dừng trích (hết trần/ hết bộ nhớ).
    bool (*append)(void *ctx, const char *data, size_t n);
    // Byte cuối hiện có trong đích, -1 nếu đang rỗng.
    int (*last_byte)(void *ctx);
} xhtml_sink_t;

// Trích text của tài liệu XHTML data[0..len) vào sink. Trả false nếu
// sink báo dừng giữa chừng (caller coi là cắt ngắn có log).
bool xhtml_extract_text(const char *data, size_t len,
                        const xhtml_sink_t *sink);

/* ------------------------------------------------------------------ */
/* Trich xuat theo luong (streaming) cho InflateStream cua tung chuong */
/* ------------------------------------------------------------------ */
#define XHTML_STREAM_PEND_CAP 1024

typedef struct {
    const xhtml_sink_t *sink;
    int last;
    uint8_t bom_pos;
    uint8_t bom_buf[3];
    bool in_skip;
    char skip_tag[8];
    size_t skip_tag_len;
    bool in_long_tag;
    char long_quote;
    bool in_long_comment;
    uint8_t comment_dashes;
    char pend[XHTML_STREAM_PEND_CAP];
    size_t pend_len;
    bool stopped;
} xhtml_stream_t;

void xhtml_stream_init(xhtml_stream_t *xs, const xhtml_sink_t *sink);
bool xhtml_stream_feed(xhtml_stream_t *xs, const char *data, size_t len);
bool xhtml_stream_finish(xhtml_stream_t *xs);
