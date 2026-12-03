# PATCHES.md — epdiy vendored cho display_test

Nguồn: **EPDiy upstream** (https://github.com/vroland/epdiy), bản master tại
commit `42c1612` ("Add support for Sverio Paperboard v1 board definition
(#438)"), idf_component.yml ghi version 2.1.3, license LGPL-3.0-or-later.
Vendor nguyên cây (trừ `.git`, `examples/`, `doc/`) vào `components/epdiy/`
ngày 2026-11-26 để build cho ESP32-S31 / ESP-IDF v6.1.

Đây là code upstream của dự án epdiy — KHÔNG phải code dpReader. Các sửa đổi
dưới đây là patch port tối thiểu do dự án tự viết, mọi chỗ đều ghi rõ:

1. `src/output_common/render_method.h` + `render_method.c`
   Upstream `#error` với mọi target ngoài ESP32/ESP32-S3. Thêm
   `CONFIG_IDF_TARGET_ESP32S31` vào nhánh `RENDER_METHOD_LCD` (S31 có
   LCDCAM I80 như S3 — `SOC_LCDCAM_I80_LCD_SUPPORTED=1`).

2. `src/epd_board.h`
   `#include <xtensa/core-macros.h>` vô điều kiện → bọc trong
   `#if defined(CONFIG_IDF_TARGET_ESP32) || defined(CONFIG_IDF_TARGET_ESP32S3)`
   (RISC-V không có header Xtensa).

3. `src/board/epd_board.c`
   `epd_busy_delay()` dùng `XTHAL_GET_CCOUNT()` (Xtensa) → thay bằng
   `esp_cpu_get_cycle_count()` của ESP-IDF (API xuyen kien truc), thêm
   `#include <esp_cpu.h>`.

4. `src/output_common/lut.S` + `src/diff.S`
   Hai dòng `#include <xtensa/...>` nằm NGOÀI khối `#ifdef
   CONFIG_IDF_TARGET_ESP32S3` có sẵn của file → bọc chúng vào cùng điều
   kiện. Trên S31 hai file này biên dịch thành rỗng; các hàm VE có bản C
   fallback trong `lut.c`/`render.c` của upstream.

5. `CMakeLists.txt`
   - Thêm `esp_hal_lcd` vào `epdiy_private_requires` ở nhánh IDF >= 6
     (header `hal/lcd_ll.h` của IDF 6.1 nằm trong component này).
   - Flag `-mno-fix-esp32-psram-cache-issue` cho `lut.c` chỉ áp khi
     `IDF_TARGET STREQUAL "esp32"` (flag riêng của toolchain Xtensa,
     gcc RISC-V báo lỗi không nhận diện được).

6. `idf_component.yml`
   Thêm `esp32s31` vào danh sách `targets` — IDF 6.1 áp dụng giới hạn
   này cả với component vendor local (báo lỗi "not compatible with
   target" ngay ở bước configure nếu thiếu).

7. `src/output_lcd/lcd_driver.c`
   ESP32-S31 không có nguồn clock LCD `LCD_CLK_SRC_PLL240M` (chỉ có
   PLL160M/XTAL/APLL). Thêm macro theo target `EPDIY_LCD_CLK_SRC` /
   `EPDIY_LCD_CLK_SRC_FREQ` (S31: PLL160M/160 MHz; còn lại giữ
   PLL240M/240 MHz như upstream) và dùng ở `lcd_ll_select_clk_src` +
   3 điểm gọi `lcd_hal_cal_pclk_freq`.

8. `src/output_lcd/render_lcd.c`
   API preload cache trong ROM của S31 tên `Cache_Start_L1_DCache_Preload`
   (chữ ký giống hệt bản S3) — gọi theo `#if CONFIG_IDF_TARGET_ESP32S31`.

9. File mới `src/output_common/ve_c_fallback.c` (code của dự án, không
   phải upstream) + đăng ký vào `CMakeLists.txt`
   Upstream chỉ có bản assembly Xtensa VE (S3) cho 3 hàm
   `calc_epd_input_1ppB_1k_S3_VE_aligned`, `epd_interlace_4bpp_line_VE`,
   `epd_apply_line_mask_VE` — thiếu chúng thì link lỗi trên S31. File
   mới cài đặt lại bằng C thuần, đối chiếu ngữ nghĩa từng byte với các
   bản scalar tham chiếu của chính upstream (`lookup_pixels_in_VE_LUT`
   trong lut.c, `_interlace_line_unaligned` trong render.c) và với
   assembly gốc. Chỉ biên dịch khi `RENDER_METHOD_LCD` mà không phải
   ESP32-S3 nên không đụng đường S3/I2S của upstream.

10. `src/output_lcd/lcd_driver.c` — `init_dma_trans_link()`, nhánh
    IDF >= 6
    Upstream cấp kênh DMA cứng bằng `gdma_new_ahb_channel()`. Trên
    ESP32-S31 ngoại vi LCD KHÔNG nằm trên bus AHB:
    `SOC_GDMA_TRIG_PERIPH_LCD0_BUS` = `SOC_GDMA_BUS_AXI`
    (`components/esp_hal_dma/esp32s31/include/hal/gdma_channel.h`
    của ESP-IDF v6.1), nên `gdma_connect()` trả lỗi
    "peripheral and DMA system bus mismatch"
    (`components/esp_driver_dma/src/gdma.c`) và `epd_lcd_init` abort
    (lần flash thật 26/11/2026). Patch: chọn hàm cấp kênh theo bus của
    trigger LCD — AXI thì `gdma_new_axi_channel()`, còn lại giữ
    `gdma_new_ahb_channel()` như upstream — sao đúng logic của driver
    esp_lcd i80 của chính IDF
    (`components/esp_lcd/i80/esp_lcd_panel_io_i80.c`,
    macro `LCD_GDMA_NEW_CHANNEL`). Trên ESP32-S3
    (LCD0_BUS = AHB) hành vi không đổi.

11. `src/output_lcd/lcd_driver.c` + `lcd_driver.h` + `CMakeLists.txt`
    — đồng bộ cache cho DMA (sửa lỗi TREO `epd_clear()`)
    Lần flash thật #2 (26/11/2026): power-on panel đạt 100%, LCD init
    qua, nhưng log chết cứng ở `epd_clear()` — không panic, không lỗi.
    Nguyên nhân: trên ESP32-S31, SRAM nội (nơi chứa DMA descriptor +
    bounce buffer) nằm sau L1 DCache write-back
    (`SOC_CACHE_WRITEBACK_SUPPORTED=1`;
    `cache_hal_get_cache_line_size(INT_MEM, DATA)` trả line size thật)
    — khác ESP32-S3, nơi SRAM nội không qua cache. Upstream không hề
    gọi `esp_cache_msync()`: descriptor CPU ghi nằm lại trong cache,
    AXI GDMA đọc bản stale/toàn 0 trong RAM vật lý → không truyền dữ
    liệu nào; mà trên S31 `lcd_always_out_en=1` nghĩa là "số chu kỳ dữ
    liệu do kích thước buffer DMA quyết định" (doc của
    `lcd_ll_enable_output_always_on` trong lcd_ll.h của S31) → pha dữ
    liệu không bao giờ kết thúc → không có `VSYNC_END` →
    `epd_push_pixels_lcd()` chờ `frame_done` vô hạn. Driver esp_lcd
    của chính IDF tránh đúng bẫy này: `esp_lcd_panel_rgb.c` msync
    bounce buffer nội lúc init và sau mỗi lần nạp lại trong ISR EOF,
    `gdma_link.c` msync mảng descriptor khi tạo link list.
    Patch: helper `epd_lcd_msync_c2m()` (DIR_C2M | UNALIGNED) gọi ở
    (a) cuối `fill_bounce_buffer()` — điểm funnel duy nhất, chạy cả ở
    ngữ cảnh ISR EOF như bản IDF; (b) sau khi dựng descriptor trong
    `init_dma_trans_link()`; (c) ngay trước `gdma_start()` trong
    `epd_lcd_start_frame()`. Thêm `esp_mm` vào PRIV_REQUIRES (IDF>=6).
    Kèm chẩn đoán: bộ đếm `vsync_isr_count`/`frame_done_count` trong
    `s3_lcd_t`, hàm `epd_lcd_diag_snapshot()` (thêm bb_eof_count,
    batches, display_lines, trạng thái ngắt LCD thô) và
    `epd_lcd_abort_frame()` (dừng LCD + reset GDMA + gỡ callback) —
    phục vụ patch #13. Đã kiểm và LOẠI TRỪ nghi vấn bit owner của
    descriptor (epdiy đặt OWNER_CPU): kiểm tra owner của AXI GDMA TX
    mặc định TẮT (`axi_dma_ll_tx_enable_owner_check`, "disabled by
    default") và driver gdma không bật nó — không đổi.

12. `src/output_common/rmt_compat.c` — cổng clock RMT trên S31
    `rmt_compat_set_periph_clock_enabled()` chỉ set
    `RMT.sys_conf.clk_en` + `mem_clk_force_on` cho ESP32S3, kèm comment
    của chính upstream compat: thiếu chúng thì ghi thanh ghi RMT bị bỏ
    qua lặng lẽ. Thanh ghi `rmt_sys_conf` của ESP32-S31 có đúng hai bit
    này (mặc định 0) → trên S31 xung CKV có thể không bao giờ chạy
    (panel không quét dòng — không gây treo epd_clear nhưng làm mất
    hình). Patch: mở điều kiện sang `ESP32S3 || ESP32S31`.

13. `src/epdiy.h` + `src/output_lcd/render_lcd.c` — chờ frame có
    timeout + log chẩn đoán thay cho chờ vô hạn
    Thêm bit lỗi `EPD_DRAW_TIMEOUT = 0x800`. Trong render_lcd.c, cả
    hai điểm chờ `portMAX_DELAY` (`epd_push_pixels_lcd()` chờ
    frame_done; `lcd_do_update()` chờ frame_done + feed_done) chuyển
    sang helper `epd_wait_semaphore()`: chờ từng lát 1 s, mỗi lát in
    snapshot chẩn đoán (vsync_isr / frame_done / bb_eof / batches /
    lines_consumed / lcd_int_st), quá 10 s thì log TIMEOUT, gọi
    `epd_lcd_abort_frame()` và đặt `ctx->error |= EPD_DRAW_TIMEOUT` để
    lỗi lan lên caller thay vì treo. `lcd_do_update()` thêm log mở đầu
    (số frame) và log khi một frame chậm > 1 s; `epd_push_pixels_lcd()`
    log khi một frame chậm > 500 ms — đường bình thường im lặng.

14. `src/render.c` — `epd_clear_area_cycles()`: log mốc từng nhóm
    push (dark x10 / white x10 / white2 x2 của từng cycle) và thoát
    sớm ngay khi `render_context.error` khác SUCCESS, để một lần clear
    chết được khoanh đúng nhóm và không thử nốt 66 push vào đường LCD
    đã chết. Lưu ý: error là trạng thái dính của render_context —
    `epd_draw_base()` reset nó mỗi lần vẽ nên luồng highlevel không bị
    ảnh hưởng.

    Bổ sung kiểm chứng cho mục 9 (26/11/2026): cả 3 hàm trong
    `ve_c_fallback.c` đã qua HOST TEST trên máy host (gcc + ASan/UBSan,
    thư mục `host_test/` ở gốc project display_test): so sánh từng byte
    với bản scalar tham chiếu của chính upstream
    (`lookup_pixels_in_VE_LUT` trong lut.c, `_interlace_line_unaligned`
    trong render.c, ngữ nghĩa khối-16-byte của `epd_apply_line_mask_VE`
    trong diff.S) trên vector ngẫu nhiên + trường hợp biên — 195 kiểm
    tra, 0 thất bại. Khác biệt duy nhất đã biết: với `mask_len` không
    chia hết 16, assembly để nguyên phần đuôi còn bản C AND cả đuôi —
    vô hại tại điểm gọi duy nhất (mask_len = display_width/4 = 304).

15. `src/output_lcd/render_lcd.c` — chẩn đoán + trần cứng cho vòng
    chờ queue trong `lcd_calculate_frame()` (sửa lỗi TREO
    `lcd_do_update`)
    Lần flash thật #3 (26/11/2026): patch msync (#11) đã đúng —
    `epd_clear()` chạy xong 3 cycle trong 1485 ms — nhưng ngay sau đó
    `lcd_do_update: bat dau, 48 frame` treo kiểu mới: cả hai task
    `epd_prep` quay bận 100% (addr2line từ dump thanh ghi của task_wdt
    xác nhận PC nằm trong `lq_current` / `vTaskDelay(0)` gọi từ
    `lcd_calculate_frame`), IDLE0 chết đói, task_wdt kích hoạt mỗi 5 s
    chỉ in dump, task rail watchdog của app (lúc đó priority 5) cũng
    bị chết đói nên rail không được cắt ở 45 s.
    Patch: hai vòng `while (buf == NULL) vTaskDelay(0)` (nhánh line
    trống và nhánh line dữ liệu) thay bằng helper chung
    `epd_lq_wait_buf()`: giữ nguyên ngữ nghĩa thoát khi
    `EPD_DRAW_EMPTY_LINE_QUEUE`, cộng (a) bộ đếm vòng quay — mỗi
    200.000 vòng in một snapshot đầy đủ từ bên trong
    `lcd_calculate_frame` (thread, line, spins, lines_prepared /
    lines_consumed / lines_total, min_y / max_y / trigger, trạng thái
    current/last của cả hai line queue, bộ đếm vsync_isr / frame_done
    / bb_eof / batches và lcd_int_st qua `epd_lcd_diag_snapshot()`);
    (b) trần cứng 2.000.000 vòng → đặt `EPD_DRAW_TIMEOUT`, reset queue
    và thoát thay vì quay vô hạn. Thêm log entry của
    `lcd_calculate_frame` cho frame đầu (total/min_y/max_y/trigger/
    area) và log tại điểm trigger mỗi khi một feeder gọi
    `epd_lcd_start_frame()` kèm bộ đếm `epd_frames_started` — lần flash
    sau sẽ phân biệt ngay "trigger không bao giờ cháy" với "frame đã
    chạy nhưng tiêu thụ đứng".

16. `src/render.c` — hạ priority của render thread `epd_prep`
    Upstream tạo 2 feeder ở `configMAX_PRIORITIES - 1`: khi chúng
    quay bận, mọi task khác (IDLE, rail watchdog của app) đều chết
    đói — kiến trúc an toàn rail vì thế không thật sự độc lập. Patch:
    feeder chạy ở `configMAX_PRIORITIES - 3`; phía app, task `rail_wd`
    đặt ở `configMAX_PRIORITIES - 1` (sửa trong
    `main/display_test_main.c`, ngoài cây epdiy) để luôn preempt được
    feeder. Kèm theo, `sdkconfig.defaults` của project bật
    `CONFIG_ESP_TASK_WDT_PANIC=y`: task_wdt kích hoạt thì reset chip
    thật, và stage A của app hạ rail trong ~1 s sau boot.

17. `src/output_lcd/lcd_driver.c` — re-arm descriptor ở ISR EOF +
    owner = DMA + alignment bộ nhớ DMA (sửa lỗi ĐÓNG BĂNG
    `lcd_do_update` sau đúng 1 EOF)
    Lần flash thật #4 (26/11/2026): `epd_clear()` đạt lần nữa (1485 ms),
    host test ve_c_fallback sạch (loại nghi phạm toán LUT), nhưng frame
    GC16 đầu tiên (kể cả vùng nhỏ C1 200×200) vẫn chết trong
    `lcd_calculate_frame`. Snapshot chẩn đoán (patch #15) đóng băng
    tuyệt đối qua 1,2 triệu vòng quay: frames_started=1, prepared=76,
    consumed=12 (= đúng 3 lần fill bounce buffer: 2 lần đầu ở
    `epd_lcd_start_frame` + 1 lần nạp lại), bb_eof=1, batches=2,
    frame_done=67 (66 của clear + 1), vsync_isr=134. Tức engine DMA
    hoàn thành descriptor 0 đúng MỘT lần, ISR EOF nạp lại buffer 0,
    rồi descriptor 1 không bao giờ hoàn thành — chuỗi vòng tròn chết
    ngay ở vòng lặp đầu tiên.
    Đối chiếu cơ chế thật với IDF v6.1 (đọc source trong
    ~/esp-idf-metalio):
    - Cơ chế nạp lại KHÔNG phải ISR tự `gdma_start` lại: danh sách là
      2 descriptor nối vòng tĩnh (nodes[0].next=nodes[1],
      nodes[1].next=nodes[0] trong `init_dma_trans_link()`),
      `gdma_start()` gọi đúng 1 lần mỗi frame trong
      `epd_lcd_start_frame()`; ISR EOF (`lcd_rgb_panel_eof_handler`)
      chỉ ghi lại DỮ LIỆU buffer qua `fill_bounce_buffer()` — giống hệt
      handler bounce-buffer của `esp_lcd_panel_rgb.c`, handler đó cũng
      không đụng descriptor. Khác biệt nằm ở CÁCH descriptor được dựng
      và chạm tới:
      (a) `gdma_link_mount_buffers()` (esp_driver_dma/src/gdma_link.c)
          đóng dấu `dw0.owner = GDMA_LLI_OWNER_DMA` cho mọi descriptor;
          cả hai panel esp_lcd (rgb + i80) đều đi qua gdma_link.
          Upstream epdiy đặt `DMA_DESCRIPTOR_BUFFER_OWNER_CPU` — trường
          descriptor duy nhất lệch khỏi thiết kế tham chiếu IDF. LL của
          S31 ghi owner check "disabled by default" và strategy epdiy
          áp (owner_check=false, auto_write_back=false — giống
          esp_lcd_panel_rgb) giữ nó tắt, nhưng không có lý do giữ một
          trạng thái descriptor mà không driver IDF nào tạo ra.
      (b) gdma_link cho CPU chạm descriptor qua ALIAS KHÔNG CACHE
          (items_nc = items + SOC_NON_CACHEABLE_OFFSET_SRAM) sau một
          lần msync C2M|INVALIDATE lúc tạo list — descriptor không bao
          giờ nằm lại trong DCache. epdiy giữ descriptor trong SRAM có
          cache và patch #11 chỉ msync TRƯỚC gdma_start lần đầu; sau
          khi engine đã tiêu thụ một descriptor, không có điểm nào
          đồng bộ lại nó cho vòng lặp kế.
      (c) esp_lcd_panel_rgb cấp bounce buffer căn theo
          gdma_get_alignment_constraints (int_mem_align) và descriptor
          theo LCD_GDMA_DESCRIPTOR_ALIGN (8 trên AXI, 4 trên AHB);
          upstream epdiy căn buffer theo 4 byte và descriptor không
          căn.
    Patch: (1) owner của cả 2 node = DMA_DESCRIPTOR_BUFFER_OWNER_DMA;
    (2) trong ISR EOF, sau khi nạp lại buffer, RE-ARM descriptor vừa
    hoàn thành (chính là nodes[bb] — thứ tự EOF luân phiên 0,1 khớp
    chỉ số buffer): ghi lại toàn bộ dw0 (size/length = bb_size,
    suc_eof = 1, owner = DMA) + buffer + next, rồi
    `epd_lcd_msync_c2m()` descriptor đó. Engine đang bận với descriptor
    còn lại suốt một lượt truyền buffer nên ghi lại ở đây không đua
    với lần fetch kế; (3) bounce buffer căn theo cache line
    (EPDIY_DATA_CACHE_LINE_SIZE, kích thước cấp phát làm tròn lên;
    length trong descriptor giữ nguyên bb_size), mảng descriptor căn
    8 byte.
    Kỳ vọng flash 5: bb_eof tăng liên tục, consumed đuổi kịp prepared,
    C1 xong rồi C2 chạy. Nếu bb_eof vẫn đóng băng ở 1 thì nghi phạm
    chuyển hẳn sang phía LCD (VSYNC_END sớm + lcd_ll_stop trong
    lcd_isr_vsync làm engine hết request) — snapshot vòng sau sẽ phân
    biệt được vì batches/frame_done sẽ lại tăng trong khi bb_eof đứng.

18. `src/output_lcd/render_lcd.c` — hạ trần spin `EPD_LQ_SPIN_LIMIT`
    2.000.000 → 500.000 (vòng 5, 26/11/2026)
    Lần flash thật #5 (26/11/2026): patch #17 cho kết quả GIỐNG HỆT
    flash 4 từng con số (prepared=76, consumed=12, bb_eof=1, batches=2,
    frame_done=67, vsync_isr=134) → giả thuyết descriptor/cache của
    chuỗi GDMA coi như bị bác bỏ. Đồng thời trần spin cũ 2.000.000
    vòng (~9,8 s) dài hơn task_wdt (~5,8 s kể từ lúc treo) nên nhánh
    EPD_DRAW_TIMEOUT của patch #15 không kịp chạy — chip lại rơi vào
    vòng lặp WDT panic thay vì kết thúc sạch qua power-off. Hạ trần
    xuống 500.000 (~2,5 s) để nhánh timeout thắng cuộc đua với WDT:
    feeder thoát → lcd_do_update đặt EPD_DRAW_TIMEOUT → harness tắt
    rail sạch + heartbeat, WDT panic chỉ còn là lưới an toàn cuối.
    Hằng số log snapshot (200.000) giữ nguyên.

19. `src/output_lcd/lcd_driver.c` — bố cục descriptor theo gdma_link:
    stride 16 byte + align 8 trên bus AXI (sửa lỗi chuỗi 2 node chết
    ở 1 EOF/frame)
    Bằng chứng khép kín từ vòng 6–8 trên lcd_min_test (máy thật):
    chuỗi 2 node của epdiy luôn dừng ở đúng 1 EOF/frame — engine
    hoàn thành node 0, prefetch node 1 rồi PARK vĩnh viễn, dù dump
    vật lý cho thấy mọi trường của node 1 đều đúng. Biến thể V4
    (node 0 tự lặp + re-arm trong ISR) chạy 344 EOF/frame đều,
    45.408 EOF/3 s → điểm gãy nằm chính xác ở bước chuyển node 0→1.
    Đối chiếu source IDF v6.1:
    - `hal/dma_types.h`: `dma_descriptor_t` (cái epdiy dùng) là
      `aligned(4)`, `sizeof == 12` (static assert); bản
      `dma_descriptor_align8_t` cùng layout trường nhưng
      `aligned(8)`, `sizeof == 16` (static assert).
    - `esp_driver_dma/src/gdma_link.c`: `gdma_link_list_item_t` cũng
      12 byte, nhưng `gdma_new_link_list()` tính
      `item_size = ALIGN_UP(sizeof, item_alignment)` và cấp phát
      bằng `heap_caps_aligned_calloc(item_alignment, …)`; địa chỉ
      node i = `items + i*item_size` (`gdma_link_get_item_addr`),
      trường `next` ghi đúng địa chỉ đó (`gdma_link_mount_buffers`).
    - `esp_lcd/rgb/esp_lcd_panel_rgb.c` + `i80/esp_lcd_panel_io_i80.c`:
      `LCD_GDMA_DESCRIPTOR_ALIGN` = 4 trên bus AHB, **8 trên bus
      AXI**; ESP32-S31 có `SOC_GDMA_TRIG_PERIPH_LCD0_BUS ==
      SOC_GDMA_BUS_AXI` (hal/gdma_channel.h) → item_size của
      gdma_link trên S31 = ALIGN_UP(12, 8) = **16**, node 1 ở
      base+16, cả hai địa chỉ đều ≡ 0 (mod 8).
    - epdiy (kể cả sau patch #17): mảng `dma_descriptor_t[2]` stride
      12 — patch #17 chỉ căn địa chỉ GỐC lên 8, node 1 vẫn ở
      base+12 ≡ 4 (mod 8). Số đo thật: desc[0] @0x2f07c558,
      desc[1] @0x2f07c564. Kết luận: lệch CẢ kích thước item (12 vs
      16) LẪN alignment của node lẻ (4 vs 8) — cùng một gốc: dùng
      type align4 trên bus AXI.
    Patch: typedef `epd_dma_desc_t` chọn theo bus — AXI →
    `dma_descriptor_align8_t`, AHB → `dma_descriptor_t` (giữ nguyên
    hành vi upstream trên S3) — và MỌI nơi dùng pool `dma_nodes`
    (trường struct, cấp phát, init, re-arm + msync trong ISR EOF,
    msync ở start_frame) đều đi qua typedef này. Kiểm chứng trước
    trên lcd_min_test biến thể 6 (build-v6, sha256 `4349aabe…`):
    cùng sửa, giữ nguyên chuỗi 2 node + ISR của đối chứng; kỳ vọng
    khi flash: dump cho desc[1] = desc[0]+16 và EOF/frame ≈ 344
    như V4. Patch này thay thế kỳ vọng của patch #17 (re-arm/owner/
    alignment gốc giữ nguyên — chúng vô hại và khớp IDF — nhưng
    không phải thuốc chữa; stride mới là phần thiếu).
    Build kiểm chứng (vòng 8, 26/11/2026): fullclean + build sạch,
    0 warning, `build/display_test.bin` = 266.464 byte, sha256
    `598225aa84f9abe0d0089a0df83cf0d5ac05297843e4e2a07ac0fca0ac6f4332`.
    Nhánh AXI của typedef chắc chắn được chọn trên target S31 vì
    cùng macro/cùng TU đã chọn `gdma_new_axi_channel` ở patch #10
    (chứng thực trên máy thật từ flash 2). Chưa flash — chờ
    coordinator nạp sau khi biến thể 6 của lcd_min_test xác nhận
    trên máy thật.

20. `src/output_lcd/render_lcd.c` — `retrieve_line_isr()`: thay
    assert bằng guard runtime + `src/render.c` — `line_threads` cấp
    bằng calloc (sửa CRASH flash #6: assert → panic_abort → reset
    vòng lặp ngay khi frame GC16 đầu tiên bắt đầu)
    Pháp chứng flash #6 (26/11/2026, bin sha 598225aa): log in
    "assert failed: retrieve_line_isr render_lcd.c:81 (thread <
    NUM_RENDER_THREADS)" rồi panic. addr2line bằng ELF của đúng bản
    build: MEPC 0x2f009d52 = `panic_abort` (panic.c:509) — MCAUSE=2
    (illegal instruction) là lệnh dừng cố ý trong panic_abort sau
    assert, KHÔNG phải nhảy vào ROM hay bộ nhớ bị phá; 0x2f0088de =
    `esp_libc_include_assert_impl`; các Saved PC ở các boot sau là
    của chính đường reset panic. Kết luận: patch #19 vô can — rà
    soát toàn bộ cho thấy display_test dùng `epd_dma_desc_t` nhất
    quán ở mọi nơi chạm pool (typedef, cấp phát
    `heap_caps_aligned_calloc(8, 1, sizeof*2)`, init, re-arm + msync
    trong ISR EOF, msync ở start_frame), khớp từng điểm với bản
    lcd_min_test biến thể V6 đã chạy; không còn sizeof/hằng số 12
    byte nào sót.
    Nguyên nhân thật: assert của upstream ngầm giả định consumer
    không bao giờ vượt qua `lines_prepared`. Khi chuỗi GDMA đã thông
    (patch #19), LCD tiêu thụ ở tốc độ tối đa trong khi feeder trên
    S31 chạy LUT bản C fallback (không có assembly VE như S3) nên bị
    vượt: `line_threads[lines_consumed]` lúc đó là byte heap CHƯA
    khởi tạo (mảng được malloc mới mỗi lần `epd_draw_base`, chỉ được
    ghi khi feeder claim dòng, `prepare_context_for_next_frame`
    không hề xoá) → thread rác ≥ 2 → assert → panic_abort → reset
    vòng lặp. Trước patch #19, DMA chết sau 12 dòng nên
    lines_consumed không bao giờ chạy tới vùng chưa claim — lỗi bị
    che. `epd_clear()` không dùng `retrieve_line_isr` (dùng
    `push_pixels_isr`) nên không dính.
    Sửa: (a) `retrieve_line_isr()`: nếu `lines_consumed >=
    lines_prepared` (đọc atomic) hoặc thread ngoài range → xử lý
    đúng như nhánh queue rỗng có sẵn: đặt `EPD_DRAW_EMPTY_LINE_QUEUE`,
    điền dòng 0, tăng lines_consumed, return — frame kết thúc có lỗi
    thay vì panic; (b) `render.c`: `line_threads` dùng
    `heap_caps_calloc` để mọi entry chưa claim đọc ra 0 xác định.
    Kiến trúc an toàn (watchdog rail, trần spin, WDT panic) giữ
    nguyên. Kỳ vọng flash 7: không còn reset vòng lặp; C1 hoặc chạy
    trọn, hoặc kết thúc với EPD_DRAW_EMPTY_LINE_QUEUE + tắt rail sạch
    — cả hai đều phân biệt được "feeder không theo kịp" với crash.

21. `src/output_lcd/render_lcd.c` — reset cờ lỗi THEO FRAME trong
    `lcd_do_update()` + khởi đầu sạch trong `epd_push_pixels_lcd()`
    (vòng 10, 26/11/2026; sửa "nhiễm cờ" của flash 7)
    Pháp chứng flash 7 đếm lại từ bootlog: C1 và C2 ĐỀU có đúng 94
    dòng cảnh báo "error flag is set: 400" = 47 frame × 2 feeder, và
    cả hai đều in log entry + trigger của frame 0 theo đường bình
    thường. Tức `epd_draw_base()` (render.c) VỐN ĐÃ reset
    `render_context.error = EPD_DRAW_SUCCESS` mỗi lần update — C2
    bắt đầu sạch thật; điều xảy ra là frame 0 của TỪNG update tự dính
    underrun mới (consumer vượt feeder, guard #20 đặt 0x400), và vì
    upstream giữ cờ dính suốt cả update trong khi
    `lcd_calculate_frame()` kiểm tra cờ ngay đầu frame, 47 frame còn
    lại của update đó đều chạy rỗng qua nhánh "error". Cờ thiếu reset
    là reset THEO FRAME, không phải theo update.
    Sửa: `lcd_do_update()` xoá `ctx->error` ngay trước khi notify
    feeder cho mỗi frame (điểm không đua: cả hai feeder đang chặn ở
    ulTaskNotifyTake vì feed_done của frame trước đã được lấy,
    consumer của frame trước cũng đã xong vì frame_done đã được lấy)
    và OR kết quả từng frame vào biến tích luỹ, cuối vòng lặp ghi lại
    vào `ctx->error` — `epd_draw_base()` vẫn trả lỗi cho caller như
    cũ, nhưng một frame xấu không còn đầu độc cả update, và update
    sau một update lỗi chạy như mới theo đúng tiêu chí. Ngữ nghĩa
    trong frame giữ nguyên: consumer đặt cờ giữa frame thì feeder
    đang chờ slot vẫn thoát qua kiểm tra trong `epd_lq_wait_buf()`.
    Kèm theo: `epd_push_pixels_lcd()` cũng bắt đầu bằng cờ sạch (như
    `epd_draw_base` vẫn làm) — trước đây cờ 0x400 sót từ một update
    lỗi khiến `epd_clear_area_cycles()` (patch #14) bỏ dở ngay sau
    nhóm push đầu tiên dù các push thành công.

22. `src/output_lcd/render_lcd.c` — đo thông lượng feeder một lần
    (vòng 10, 26/11/2026)
    Flash 7 chứng minh consumer nhanh hơn feeder nhưng không cho
    biết thua bao nhiêu và ở đoạn nào. Thêm đo bằng cycle counter
    CPU (esp_cpu_get_cycle_count, chi phí ~0) cho frame đầu tiên sau
    boot (ở harness: frame 0 của C1), tách mỗi dòng dữ liệu thành:
    chờ queue (gồm dựng con trỏ + preload cache PSRAM) / tra LUT /
    áp mask / tổng, cộng số dòng rỗng; in avg + max (µs, chia cho
    CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ = 320) khi feeder rời
    `lcd_calculate_frame()`. Sau khi mỗi feeder đã in một lần, các
    frame sau chạy không đo. Ngân sách đối chiếu in kèm trong log:
    LCD tiêu thụ 688 dòng/~23 ms ≈ 33 µs/dòng → mỗi feeder phải bền
    vững < ~66 µs/dòng. Số đo này là căn cứ quyết định các đòn thông
    lượng ở vòng sau (đọc từ bootlog flash 8).

23. `src/output_common/ve_c_fallback.c` — tối ưu vòng nóng LUT +
    mask (vòng 10, 26/11/2026)
    - `calc_epd_input_1ppB_1k_S3_VE_aligned`: bản scalar tham chiếu
      tính `(uint8_t)(entry << 6/4/2/0)` — sau khi cắt 8 bit, mỗi
      hạng chỉ phụ thuộc BYTE THẤP của entry LUT 32 bit đệm
      ((E<<6)&0xFF = (E&0x3)<<6, (E<<4)&0xFF = (E&0xF)<<4,
      (E<<2)&0xFF = (E&0x3F)<<2), và OR các hạng chưa cắt rồi cắt
      một lần cho cùng byte thấp vì OR là phép theo bit. Bản mới:
      nạp byte thấp (offset 4*idx, little-endian) thay vì word 32
      bit, unroll 4 word input/lần để 16 lần nạp LUT phát liên tiếp,
      đóng gói 4 byte output vào 1 word rồi ghi qua memcpy (đúng
      với mọi alignment của epd_input).
    - `epd_apply_line_mask_VE`: AND theo word 32 bit cho phần bulk
      khi cả hai con trỏ đều căn 4 (AND theo bit nên từng byte
      không đổi với mọi độ dài); đuôi/unaligned giữ vòng byte cũ.
    Kiểm chứng: host_test chạy lại sau khi sửa — 195 kiểm tra, 0
    thất bại, đầu ra khớp từng byte với bản scalar tham chiếu của
    upstream (khác biệt duy nhất vẫn là đuôi mask_len=300 đã biết
    từ patch #9, không đổi). Hàm interlace KHÔNG nằm trên đường
    feeder (chỉ chạy 1 lần/update ở tác vụ chính khi tính ảnh
    difference) nên không đụng.

24. `src/render.c` — độ sâu line queue mặc định 32 → 64 +
    `src/output_lcd/render_lcd.c` — trigger line 63 → 96 có kẹp
    theo sức chứa queue (vòng 10, 26/11/2026)
    Queue 64 dòng/feeder (thêm ~19,5 KB RAM nội cho cả hai queue ở
    304 B/dòng) + trigger 96: feeder gom sẵn ~96 dòng đã commit
    (~3 ms đầu ra) trước khi consumer bắt đầu, và trong trạng thái
    bền có thêm đệm hấp thụ giật cục (log print của feeder kia, bão
    ISR, tranh chấp PSRAM giữa hai feeder). Trigger được kẹp bởi
    sức chứa gom thật của hai queue (2 × (size − 1) − 2) nên cấu
    hình queue nông (option EPD_FEED_QUEUE_32/8 giữ nguyên nghĩa
    upstream) không bao giờ chờ một trigger không tới được. Nói rõ
    giới hạn: đòn này trị JITTER, không trị thiếu thông lượng TRUNG
    BÌNH — nếu số đo của patch #22 cho thấy LUT avg > ~66 µs/dòng
    thì hướng chính phải là tối ưu vòng lặp/LUT lớn hơn hoặc giảm
    tốc tiêu thụ phía LCD (đổi timing panel — việc của coordinator,
    vòng này chỉ đề xuất, không tự áp). Priority feeder giữ nguyên
    MAX − 3: mỗi feeder ghim một core riêng, tác vụ duy nhất cao
    hơn là rail watchdog của app (MAX − 1, poll 1 s rất ngắn); nâng
    feeder lên MAX − 2 không đổi gì đo được, còn MAX − 1 sẽ chia
    timeslice với rail watchdog (giao dịch I2C cỡ ms) — tệ hơn. Số
    max µs/dòng của patch #22 ở flash 8 sẽ xác nhận/phủ nhận điểm
    này.

25. `src/output_lcd/render_lcd.c` + `src/output_lcd/lcd_driver.c` +
    `lcd_driver.h` + `render_lcd.h` + `src/render.c` — pháp chứng
    underrun: snapshot tại thời điểm guard + bộ đo feeder mọi frame
    (vòng 11, 26/11/2026)
    Flash 8: C1 đạt tuyệt đối (err=0), C2 chạy trọn 48 frame có dữ
    liệu (draw 1115 ms) nhưng dính ĐÚNG 1 underrun ở t=5539 — ~20 ms
    sau trigger của frame 47, tức sâu trong pha drain của frame CUỐI.
    Bộ đo #22 chỉ đo frame 0 của update đầu nên sự kiện này vô hình.
    Patch này thêm:
    (a) Totals feeder luôn bật: các điểm đọc cycle counter trong
        `lcd_calculate_frame()` chuyển sang vô điều kiện (một lần đọc
        CSR tốn vài cycle so với ~45 µs/dòng — chi phí không đáng
        kể), cộng dồn cho MỌI frame của MỌI update: số dòng
        data/rỗng, tổng chu kỳ LUT/tổng, và max µs/dòng của từng
        đoạn chờ-queue / LUT / tổng (+ max của dòng rỗng). In tổng
        kết 1 dòng/feeder ở cuối `lcd_do_update()` (= cuối mỗi stage
        của harness) rồi reset ở đầu update kế — điểm reset race-free
        như patch #21. Bản in one-shot frame 0 của #22 giữ nguyên.
    (b) Snapshot underrun: `retrieve_line_isr()` gọi
        `epd_underrun_capture()` (IRAM, không log từ ISR) ở CẢ HAI
        điểm guard của patch #20 — path 1 (consumer vượt claim:
        consumed >= prepared hoặc thread ngoài range) và path 2
        (lq_read thấy queue rỗng). Lần chạm đầu tiên trong một cửa
        sổ capture thắng: lưu frame hiện tại, path, thread bị đói
        (giá trị thô line_threads[consumed]), prepared/consumed/total
        tại thời điểm đó, bb_eof + frame_done (qua accessor IRAM mới
        `epd_lcd_diag_counters_isr()` trong lcd_driver.c — chỉ load
        các biến volatile, không gọi bản snapshot flash-resident từ
        ISR), vị trí current/last của cả hai queue, và max µs/dòng
        của từng feeder tính đến thời điểm đó. Các lần chạm sau chỉ
        tăng bộ đếm guard_hits (bản thân nó có giá trị chẩn đoán: ≈
        số dòng consumer phải chế bù sau khi bắt đầu đói). In từ
        task context: cuối frame trong `lcd_do_update()` và backstop
        trong `epd_draw_base()` ngay trước log "line buffer underrun
        occurred!" (qua `epd_underrun_snapshot_flush()` khai báo ở
        render_lcd.h).
    Cách đọc kết quả ở flash 9 để phân định cơ chế: (a) feeder khựng
    dài → một feeder có tong_max/LUT_max vọt lên hàng ms và prepared
    đứng thấp trong khi consumed đuổi kịp; (b) consumer khựng rồi
    nuốt bù → max của feeder bình thường, wait_max lớn (feeder từng
    bị chặn vì queue đầy) và prepared cao hẳn trước khi consumed
    nhảy; (c) hiệu ứng đuôi/rãnh frame → frame=47 (hoặc frame cuối),
    prepared == total == 688, queue cả hai phía đều gần cạn, mọi max
    đều bình thường — feeder đã claim hết nhưng chưa commit kịp các
    dòng cuối khi consumer tới.
    ĐÃ CÂN NHẮC VÀ KHÔNG ÁP: cho feeder nạp frame kế tiếp trước khi
    frame hiện tại drain hết (prefetch qua ranh giới frame).
    `lcd_do_update()` chờ feed_done của cả hai feeder mới notify
    frame kế, và `prepare_context_for_next_frame()` reset các bộ đếm
    dùng chung — prefetch đòi một bộ context/queue thứ hai, không
    phải sửa cục bộ; đồng thời thời điểm underrun của flash 8 (~20 ms
    trong frame 47, không phải lúc mở frame) không cho bằng chứng
    nào về cơ chế ranh giới frame. Nếu snapshot flash 9 cho
    frame==0 hoặc consumed≈0 thì mới xét lại.

26. `src/render.c` — độ sâu line queue 64 → 96 +
    `src/output_lcd/render_lcd.c` — trigger line 96 → 120 (vòng 11,
    26/11/2026)
    Đòn rẻ nhất theo giả thuyết "thiếu đệm hấp thụ jitter ở trạng
    thái bền": thông lượng TRUNG BÌNH của feeder đã đủ (LUT avg
    41–44 µs, tổng 45 µs/dòng so với ngân sách ~66), nên tăng đệm
    thay vì đụng thuật toán. Trigger vẫn kẹp bởi sức chứa gom thật
    như patch #24: bank_capacity = 2 × (96 − 1) − 2 = 188 → trigger
    hiệu dụng = min(120, 684, 188) = 120 dòng ≈ 4,0 ms đầu ra ở tốc
    độ drain ~33 µs/dòng.
    Tính RAM nội: element_size = 1216/4 = 304 B (đã là bội 16 nên
    lq_init cấp đúng 304 B/dòng). Mỗi queue 96 dòng: 96 × 304 =
    29.184 B buffer + mảng con trỏ 96 × 4 = 384 B → 29.568 B; hai
    queue = 59.136 B (~57,8 KiB). Bố cục 64 dòng cũ: 2 × (64 × 304 +
    64 × 4) = 39.424 B → delta +19.712 B (~19,25 KiB), nhỏ so với
    heap nội ~429 KiB lúc boot (bootlog flash 8: 413 KiB + 16 KiB).
    Kỳ vọng flash 9: C2 err=0; nếu vẫn underrun, snapshot của patch
    #25 chỉ rõ cơ chế để vòng sau đánh trúng chỗ thay vì tăng đệm
    tiếp.

27. `src/output_lcd/lcd_driver.c` — BOUNCE_BUF_LINES 4 → 8 (vòng
    12, 26/11/2026; giảm tải ISR trên core của feeder 0)
    Pháp chứng flash 9 (đọc lại bootlog + rà code vòng 12):
    - Snapshot cả 48 frame của C2 đều là path=queue-empty với
      prepared−consumed ≈ 2 và prepared đứng ở ~517/688: consumer
      đuổi kịp feeder ở cùng một điểm mỗi frame, sau đó cờ lỗi làm
      cả hai feeder bỏ frame (kiểm tra lỗi ở đầu `epd_lq_wait_buf`)
      nên ~171 dòng còn lại/frame bị chế — 8.306 guard hit ≈ 8.212
      dòng không feeder nào commit (24.812/33.024 dòng được commit).
      Đây là thiếu thông lượng TRUNG BÌNH trong cửa sổ drain, không
      phải jitter: tỉ lệ sản xuất/tiêu thụ suy từ điểm đuổi kịp ≈
      0,77.
    - Feeder 0 là nút cổ chai, không phải feeder 1 (tổng kết C2:
      feeder 1 data=8.266 > feeder 0 data=6.946; kỳ vọng "~16,5k
      data/feeder" trong nhật ký là sai vì tổng data thật chỉ
      15.212 dòng — còn lại là dòng rỗng + dòng chế). Cùng một code
      LUT, feeder 0 chậm hơn hẳn: LUT avg 49 vs 42 µs, tổng avg 55
      vs 46 µs, wait_max 1.306 vs 57 µs, nhận ít dòng hơn
      (241 vs 276 dòng/frame). Consumer nạp theo thứ tự xen kẽ nên
      tốc độ hệ thống bị khóa theo feeder chậm hơn.
    - Khác biệt cấu trúc duy nhất giữa hai feeder: feeder i ghim
      core i (`xTaskCreatePinnedToCore(..., i)` trong render.c),
      còn core 0 phải gánh thêm: task chính của app
      (CONFIG_ESP_MAIN_TASK_AFFINITY_CPU0 trong sdkconfig của
      harness → app_main, epd_hl_update_screen, lcd_do_update,
      prepare_context_for_next_frame đều chạy core 0) VÀ toàn bộ
      chuỗi ISR LCD/GDMA (esp_intr_alloc + callback GDMA đăng ký
      từ luồng init trên core 0): EOF mỗi 4 dòng = 172 lần/frame,
      mỗi lần fill 4 dòng + msync bounce buffer + re-arm descriptor
      + msync descriptor, cộng ISR VSYNC. Core 1 chỉ có feeder 1.
    Đòn áp ở đây: bounce buffer 4 → 8 dòng → EOF còn 86 lần/frame,
    mọi chi phí cố định mỗi EOF (vào/ra ngắt, re-arm + msync
    descriptor, overhead gọi msync) giảm một nửa; công fill theo
    dòng không đổi. Ràng buộc đã kiểm: bb_size = 8 × (304 + 1) =
    2.440 B < DMA_DESCRIPTOR_BUFFER_MAX_SIZE 4.095 (trường size
    12 bit trong hal/dma_types.h của IDF; assert sẵn trong
    allocate_lcd_buffers giữ nó; 16 dòng = 4.880 B sẽ tràn), và
    display_lines 688 = 8 × 86 chia hết (chiều cao làm tròn bội 8
    ở assign_lcd_parameters_from_config). RAM nội +~2,4 KB.
    ĐÃ KIỂM VÀ LOẠI ở vòng 12: (a) hình học queue ở size 96 ĐÚNG —
    line_queue.c dùng modulo ở mọi phép chỉ số vòng
    (lq_current: (current+1) % size == last → đầy, sức chứa dùng
    được size−1; lq_commit/lq_read bọc ở size−1), không mask lũy
    thừa 2, không hằng 64 ở render.c/render_lcd.c/render_context.c;
    bank_capacity = 2×(96−1)−2 = 188 khớp patch #26, và log flash
    9 cho chỉ số queue chạy tới 87 (> 64) bình thường; (b)
    prepare_context_for_next_frame KHÔNG đáng kể: build LUT của nó
    (build_1ppB_lut_S3_VE_1k) là 64 vòng lặp ghi 256 word — cỡ vài
    µs — và nó chạy TRƯỚC khi notify feeder, khi consumer chưa bắt
    đầu, nên về nguyên tắc không ăn vào biên drain; vẫn đo lại
    bằng patch #28 để chốt bằng số; (c) ranh giới frame: feeder
    không prefetch được frame kế (context/queue dùng chung, prep
    reset bộ đếm) nhưng chi phí đó nằm ở chu kỳ frame, không nằm
    trong cửa sổ drain — consumer chỉ bắt đầu ở trigger 120 dòng.

28. `src/output_lcd/render_lcd.c` — đo prep/drain + tổng chờ của
    feeder + bỏ log trigger mỗi frame (vòng 12, 26/11/2026)
    - Totals feeder (#25) cộng thêm wait_sum_cyc (đoạn chờ queue
      của dòng data) và empty_sum_cyc (toàn đường dòng rỗng); bản
      in tổng kết nay có "cho avg" và "rong avg" — flash 10 sẽ
      tách được "feeder bị chặn" khỏi "feeder bận tính".
    - lcd_do_update(): đo bằng cycle counter quanh
      prepare_context_for_next_frame() (prep) và quanh cửa sổ
      notify → frame_done (drain), cộng tổng + max, in một dòng
      "frame timing" cuối mỗi update; kèm log một lần core của
      caller. Đây là số chốt cho nghi vấn (b) ở vòng 12.
    - Log trigger (patch #15) chỉ còn in ở frame 0: trước đây nó
      chạy trên core của feeder đúng tại thời điểm trigger mỗi
      frame — một lần ghi UART chặn ở đó làm trễ cả
      epd_lcd_start_frame() lẫn các dòng kế của chính feeder đó.
    Kiến trúc an toàn + guard #20 + giám sát #25 giữ nguyên.
    Kỳ vọng flash 10: EOF/frame giảm một nửa → feeder 0 hồi tốc độ
    (LUT avg tiến về ~42 µs như feeder 1, số dòng nhận được cân
    lại), guard_hits của C2 về 0 hoặc giảm mạnh, C2 err=0; dòng
    "frame timing" cho prep ≈ vài µs (loại hẳn nghi vấn prep) và
    drain ≈ thời gian drain thật để đối chiếu ngân sách.

29. `src/output_lcd/render_lcd.c` — reset line queue ở đầu mỗi
    frame + thoát sớm khỏi `epd_wait_semaphore()` khi feeder đã bỏ
    cuộc (vòng 13, 26/11/2026; sửa DEADLOCK frame 30 của flash 10)
    Giải mã err 0xc00 của flash 10 trước: `epdiy.h` dòng 166/170 —
    0x400 = `EPD_DRAW_EMPTY_LINE_QUEUE`, **0x800 =
    `EPD_DRAW_TIMEOUT`** (cờ do chính patch #13 thêm). Cả hai đường
    chờ đều ĐÃ có timeout: chờ semaphore có trần 10 s từng lát 1 s
    (#13), chờ slot queue có trần spin 500k (#15/#18) — con số drain
    max 10.485.782 µs của flash 10 chính là trần 10 s đó đang hoạt
    động (10 s chờ + ~0,49 s drain/log của frame), không phải treo
    vô hạn. Nhưng cơ chế sinh ra nó là một deadlock thật, chuỗi sự
    kiện đọc từ log flash 10 + code:
    - Các frame 0–29 của C2 đều underrun ở ~dòng 553: từ điểm đuổi
      kịp, consumer chế dòng rỗng KHÔNG đọc queue (guard #20), trong
      khi feeder vẫn sản xuất tiếp cho tới khi thấy cờ lỗi trong
      `epd_lq_wait_buf()`. Feeder nào bị chặn ở wait_buf thì thoát
      qua nhánh NULL và gọi `lq_reset()` cho queue của mình; feeder
      nào hết lượt claim trước khi bị chặn thì thoát vòng lặp BÌNH
      THƯỜNG — không reset — để lại tối đa 95 dòng đã commit mà
      consumer không bao giờ đọc nằm trong ring của nó.
    - Patch #21 (reset cờ lỗi theo frame) vô tình gỡ mất lối thoát
      sớm duy nhất của feeder bị chặn trên queue đầy: frame sau bắt
      đầu với cờ sạch nên feeder quay đủ 500k vòng spin thay vì
      thoát ngay. Tàn dư tích lũy qua 30 frame tới điểm gãy: ở frame
      30, snapshot lq-wait cho cả hai queue ĐỀU đầy (q0 cur=95/
      last=0, q1 cur=1/last=2 — đều là trạng thái (current+1)%96 ==
      last), feeder 0 giữ dòng 97, feeder 1 giữ dòng 1,
      prepared=98 < trigger=120 → `epd_lcd_start_frame()` không bao
      giờ được gọi (frames_started đóng băng ở 78), consumer không
      chạy (consumed=0, vsync_isr/frame_done đóng băng), hai feeder
      quay tới trần spin (~1,4–2,3 s) đặt EPD_DRAW_TIMEOUT rồi
      thoát, và caller chờ frame_done của một frame chưa từng bắt
      đầu cho tới trần 10 s của #13 → abort. err tích lũy =
      0x400 | 0x800 = 0xc00; C2 dừng ở frame 31/48.
    Sửa: (a) `lcd_do_update()` gọi `lq_reset()` cho cả hai queue
    ngay trước khi notify feeder mỗi frame — cùng điểm không đua
    mà #21 dùng để xoá cờ lỗi (feeder đang chặn ở
    ulTaskNotifyTake, consumer của frame trước đã xong) — xóa
    toàn bộ lớp lỗi "dòng thừa qua ranh giới frame"; (b)
    `epd_wait_semaphore()`: mỗi lát 1 s kiểm tra thêm
    `ctx->error & EPD_DRAW_TIMEOUT` — feeder đã bỏ cuộc thì frame
    không thể hoàn thành, hủy chờ ngay trong ≤1 s thay vì đốt hết
    10 s (đường push của epd_clear không kích hoạt được nhánh này:
    cờ sạch lúc vào và không có feeder nào chạy). Rail watchdog
    vẫn là chốt an toàn cuối như cũ.
    Kỳ vọng flash 11: C2 không còn dừng ở frame ~30, không còn
    drain max cỡ 10 s; nếu underrun vẫn còn thì mọi frame đều chạy
    hết 48 frame và err chỉ còn 0x400 thuần.

30. `src/output_lcd/render_lcd.c` — đo tách riêng dòng data theo
    ITERATION + sửa nhãn ngân sách (vòng 13, 26/11/2026)
    Số tổng kết cũ (wait/LUT/total trong vòng lặp) đo thiếu đoạn
    giữa hai dòng: `lq_commit`, claim nguyên tử, kiểm tra trigger,
    và mọi lần bị preempt giữa mask của dòng trước và cyc0 của
    dòng sau — đúng phần chênh giữa "tong avg 45–51 µs" và tỉ lệ
    sản xuất/tiêu thụ ~0,76 suy từ snapshot flash 10. Thêm vào
    totals feeder: `mask_sum_cyc` (trước chỉ có ở bản in one-shot
    frame 0), `iter_sum_cyc` / `empty_iter_sum_cyc` (chu kỳ từ cyc0
    của một dòng tới cyc0 của dòng kế, ghi cho lớp của dòng trước;
    đuôi của dòng cuối mỗi frame bị bỏ — ≤1 dòng/frame/feeder) và
    `cache_hits` (phục vụ #31). Bản in tổng kết thêm một dòng
    "feeder chi tiet": DATA iter avg = LUT + mask + cho + khac,
    rong iter avg, cache hit. Đồng thời sửa nhãn ngân sách ở cả hai
    bản in (totals + one-shot): con số "~66 µs/dòng" lấy từ frame
    23 ms của bản test tối thiểu là SAI cho driver này — chu kỳ
    dòng LCD là 16 µs (320 clock @ 20 MHz: lcd_res_h 304 + le 9 +
    porch 4 − 1, làm tròn +1 µs trong `epd_lcd_set_pixel_clock_MHz`)
    nên trong cửa sổ output mỗi feeder phải bền vững ≤ ~32 µs/dòng
    data; drain 14.222 µs đo ở flash 10 = ~2,9 ms feeder leo tới
    trigger 120 dòng + 688 × 16 µs output ≈ 13,9 ms — khớp.
    Số tách riêng ĐỌC ĐƯỢC TỪ flash 10 (chưa cần flash 11): LUT là
    đoạn đắt nhất của dòng data (feeder 0: 47, feeder 1: 41 µs),
    mask ~2 µs, chờ ~1 µs; in-loop total 51/45 µs. Phần "khac" chưa
    đo được ở flash 10 (chính là lý do có patch này) — flash 11 sẽ
    cho số.

31. `src/output_common/ve_c_fallback.c` — thuộc tính
    `optimize("O3")` cho cả 3 hàm + `src/output_lcd/render_lcd.c`
    — cache dòng lặp theo frame (vòng 13, 26/11/2026; đòn thông
    lượng chính)
    (a) O3: MỌI hàm tra LUT/mask nóng của upstream trong lut.c và
    render.c đều mang `__attribute__((optimize("O3")))`
    (lookup_pixels_in_VE_LUT, calc_epd_input_1ppB_64k, họ 2ppB...),
    và render_lcd.c cũng đặt O3 cho lcd_calculate_frame /
    retrieve_line_isr — nhưng 3 hàm của file dự án này (điểm nóng
    thật trên S31: LUT 41–47 µs/dòng đo ở flash 10) thì không, mà
    project build ở CONFIG_COMPILER_OPTIMIZATION_DEBUG = -Og: đây
    là các hàm nóng DUY NHẤT của đường render chạy -Og. Thêm O3
    cho cả 3 hàm (hàm interlace không nằm trên đường feeder nhưng
    cùng là đường nóng của update) — khớp quy ước của chính
    upstream, không đổi ngữ nghĩa; host_test vẫn chứng minh khớp
    từng byte (195 kiểm tra).
    (b) Cache dòng lặp: trong một frame, LUT + mask cố định nên
    hàm feeder là hàm thuần của dòng difference đầu vào — hai
    dòng data liên tiếp giống hệt nhau cho đầu ra sau-mask giống
    hệt từng byte. Thêm memo theo feeder: giữ dòng input + output
    sau-mask của dòng data trước trong frame; dòng kế kiểm tra
    bằng memcmp toàn dòng (1216 B), trúng thì memcpy 304 B thay
    cho LUT + mask. Memo bị vô hiệu ở đầu mỗi
    lcd_calculate_frame() (LUT dựng lại theo frame — memo không
    bao giờ sống qua ranh giới frame/update), chỉ áp cho layout
    1ppB (bytes_per_line == display_width), buffer cấp lười ở RAM
    nội (1216 + 304 B/feeder), cấp phát lỗi thì cache tự tắt im
    lặng. Kế toán đo: probe + copy tính vào đoạn LUT, lần lưu
    tính vào đoạn mask; totals in thêm số cache hit để đọc số
    không bị lầm. Tính chất thật cần nói rõ: đòn này mạnh trên
    nội dung phẳng (pattern test, vùng trắng/đặc) và yếu trên
    trang chữ dày — nó là đòn phụ; đòn chính là (a).
    Chưa áp ở vòng này (ghi để vòng sau cân nhắc nếu flash 11
    vẫn thiếu): bảng tiền tính theo phase (bảng dịch sẵn vị trí
    4×256 B phải dựng lại mỗi frame và cần trạng thái riêng theo
    feeder), gộp interlace (đã kiểm ở #23: không nằm trên đường
    feeder), giảm tốc drain bằng timing panel (đối chiếu vòng 13:
    timing epdiy ≈ stock — cùng pclk 20 MHz và cùng bộ 60/4/9;
    chu kỳ dòng epdiy 320 clock so với ~330 clock suy từ trường
    dummy_clocks_after_data=10 riêng của fork stock — epdiy nhanh
    hơn ~3%, không vượt spec panel, nên không đề xuất đổi timing).

32. `src/output_lcd/render_lcd.c` — trigger line 120 → 180
    (vòng 13, 26/11/2026)
    Toán từ số đo frame 0 flash 10: trong cửa sổ output, consumer
    nuốt 1 dòng/16 µs, hai feeder cộng lại sản xuất ~0,0476
    dòng/µs (376 dòng trong 7.904 µs sau trigger) → thâm hụt
    ~0,0149 dòng/µs × 11.008 µs output = cần bank ≥ ~164 dòng lúc
    LCD bắt đầu để frame chạy hết. Trigger 120 thiếu (đuổi kịp ở
    consumed=494); 180 vượt mức cần với biên ~10% và vẫn dưới
    clamp bank_capacity = 2×(96−1)−2 = 188 nên trigger hiệu dụng
    = min(180, 684, 188) = 180. Giới hạn thành thật: bound xấu
    nhất (mọi dòng đều là data ở tốc độ in-loop flash 10) cần
    bank ~228 > 188 — trigger một mình không cứu được trường hợp
    đó, nó là đòn đệm đi cùng #31 chứ không thay thế. Chi phí:
    dòng đầu ra muộn thêm ~60 dòng sản xuất (~1,5 ms/frame),
    không thêm RAM.
    Kỳ vọng flash 11 (gộp #29–#32): C1 err=0 như cũ; C2 chạy hết
    48 frame, err=0 (hoặc còn 0x400 với guard_hits nhỏ nếu thông
    lượng vẫn thiếu ở vài frame); dòng "feeder chi tiet" cho
    DATA iter avg tách LUT/mask/cho/khac — mục tiêu sau tối ưu:
    LUT ≤ ~30 µs, iter data ≤ 38 µs/feeder; không còn drain max
    cỡ giây.

33. `src/output_common/lut.c` — `find_lut_functions()`: trên LCD
    không phải ESP32-S3, ưu tiên cặp LUT 64K của upstream khi
    lut_size ≥ 64K + `src/render.c` — log "Using optimized vector
    implementation" chỉ còn in trên S3 + `main/display_test_main.c`
    (ngoài cây epdiy) — `epd_init(..., EPD_LUT_64K)` (vòng 14,
    26/11/2026; đòn thông lượng chính của vòng)
    Kết quả flash 11 (sha b92e2c1c, patch #29–#32): deadlock frame
    30 đã hết, C1 err=0 lần 4 (DATA iter 19–20 µs, LUT 11 µs), C2
    chạy hết 48 frame nhưng vẫn err 0x400 với 3.279 guard hit /
    2.206 ms. Số tách riêng (patch #30) trên nội dung pattern C2:
    DATA iter feeder 0/1 = 47/44 µs, trong đó LUT = 34/32 µs (mask
    4/3, cho 8/7, khac ~0) — so với ngân sách thật ~32 µs/dòng/feeder
    (chu kỳ dòng LCD 16 µs) thì riêng LUT đã ngốn hết ngân sách.
    Snapshot underrun: consumer đuổi kịp ở prepared ≈ 617–624/688
    mỗi frame → thâm hụt thực ≈ 65–70 dòng/frame.
    Phân tích layout: dòng difference 1ppB (mỗi byte = interlaced
    (to<<4)|from, 256 giá trị) → hàm fallback hiện tại
    (ve_c_fallback.c, patch #23) tốn 4 lần nạp byte LUT + 3 cặp
    shift/OR cho mỗi byte output (4 pixel). Upstream VỐN CÓ sẵn
    đường bảng 64K cho đúng layout này — `build_1ppB_lut_64k` +
    `calc_epd_input_1ppB_64k` (cả hai đều C thuần, đã mang O3):
    bảng 64 KiB tra theo từng cặp 2 pixel (mục [hi<<8|lo] =
    code(lo) | code(hi)<<2), mỗi byte output chỉ còn 2 lần nạp
    uint16 + 2 lần nạp byte bảng + 1 shift/OR. Nhưng
    `find_lut_functions()` trên RENDER_METHOD_LCD luôn chọn cặp VE
    1K trước mỗi khi lut_size ≥ 1024 (nhánh 64K chỉ tới được từ
    I2S), và mặc định epd_init trên LCD cấp LUT 1K — nên trên S31
    đường 64K là code chết cho tới patch này.
    Sửa: (a) lut.c — trong nhánh MODE_PACKING_1PPB_DIFFERENCE, thêm
    nhánh biên dịch `#if defined(RENDER_METHOD_LCD) &&
    !defined(CONFIG_IDF_TARGET_ESP32S3)` TRƯỚC nhánh VE: lut_size
    ≥ 64K → trả cặp 64K. S3 giữ nguyên VE; S31 với LUT 1K giữ
    nguyên fallback; nhánh 2ppB/8ppB không đụng. (b) render.c —
    dòng log "Using optimized vector implementation on the
    ESP32-S3, only 1k of %d LUT in use!" chỉ còn in khi
    CONFIG_IDF_TARGET_ESP32S3 (trên S31 nó sai: cả 64K được dùng
    thật). (c) harness: epd_init truyền EPD_LUT_64K thay
    EPD_OPTIONS_DEFAULT → conversion_lut được cấp 64 KiB RAM nội.
    Chi phí dựng bảng: build_1ppB_lut_64k chạy trong
    prepare_context_for_next_frame (caller core 0) mỗi frame —
    256 vòng × (memcpy 256 B + 64 OR word) ≈ 64 KiB copy + 16K op,
    ước ~0,2–0,3 ms/frame, nằm NGOÀI cửa sổ drain (feeder đang
    chặn chờ notify) nên không ăn vào biên thông lượng; cộng
    ~10–15 ms vào tổng thời gian update 48 frame — chấp nhận được.
    Cache dòng lặp (#31) không bị ảnh hưởng: nó memo hoá output
    sau-mask theo input trong cùng frame, độc lập hàm tra.
    Kiểm chứng ngữ nghĩa: host_test mở rộng (Test 4) trích NGUYÊN
    VĂN build_1ppB_lut_S3_VE_1k + build_1ppB_lut_64k +
    calc_epd_input_1ppB_64k từ lut.c thật (run_host_test.sh sinh
    lut64k_under_test.c lúc chạy): quét toàn bộ 65.536 mục bảng
    đối chiếu công thức code(lo)|code(hi)<<2 từ LUT 1K + so output
    từng byte với bản scalar tham chiếu trên 4 frame × 5 độ rộng —
    283 kiểm tra tổng (195 cũ + 88 mới), 0 thất bại.
    Kỳ vọng: LUT trên pattern từ 32–34 µs xuống ~15–20 µs/dòng,
    DATA iter về ~28–32 µs/feeder — chạm hoặc dưới ngân sách 32.

34. `src/render.c` — độ sâu line queue mặc định 96 → 128 +
    `src/output_lcd/render_lcd.c` — trigger line 180 → 240 +
    `main/display_test_main.c` — in heap nội sau epd_init (vòng 14,
    26/11/2026; đòn đệm đi cùng #33, KHÔNG phải sửa thông lượng)
    bank_capacity = 2 × (128 − 1) − 2 = 252 → trigger hiệu dụng =
    min(240, 684, 252) = 240 dòng. RAM nội: mỗi queue 128 × 304 B
    buffer + 128 × 4 B con trỏ = 39.424 B; hai queue 78.848 B
    (~77 KiB), delta +19.712 B so với bố cục 96 (59.136 B). Cộng
    LUT 64 KiB của #33 (thay 1 KiB cũ, +63 KiB): tổng phát sinh so
    với flash 11 ≈ +83 KiB trên heap nội ~427 KiB (411 + 16 KiB lúc
    boot) — harness nay in free + largest block ngay sau epd_init
    để flash 12 xác nhận còn headroom.
    Toán thâm hụt sau sửa (cửa sổ output 688 dòng × 16 µs =
    11.008 µs, tiêu thụ 0,0625 dòng/µs):
    - Kịch bản kỳ vọng (LUT 64K đạt ~18 µs, DATA iter ~30 µs):
      sản xuất 2/30 = 0,0667 > 0,0625 → thâm hụt 0, bank chỉ còn
      là đệm jitter.
    - Bound xấu nhất (mọi dòng đều data, cache hit = 0, LUT chỉ
      nhanh tới 22 µs → DATA iter ~35 µs): sản xuất 0,0571 →
      thâm hụt 0,0054 × 11.008 ≈ 59 dòng < bank 240 → frame vẫn
      chạy hết.
    - Ngay cả nếu #33 không nhanh hơn chút nào (DATA iter giữ
      47 µs như flash 11): thâm hụt = (0,0625 − 2/47) × 11.008 ≈
      219 dòng < 240 → vẫn đủ bank (đây là lý do trigger lấy 240
      thay vì 188 tối đa cũ). Điểm gãy thật của cấu hình này nằm ở
      DATA iter ≈ 51 µs — cao hơn mọi số đã đo.
    Chi phí: leo trigger lâu hơn ~60 dòng sản xuất (~1,3 ms/frame
    ở tốc độ flash 11, ~65 ms/update 48 frame) — độ trễ thuần, và
    thời gian feeder leo bank nằm ngoài cửa sổ output.
    Kỳ vọng flash 12 (gộp #33 + #34): C1 err=0 như cũ; C2 err=0,
    guard_hits=0, dòng "feeder chi tiet" cho LUT ≤ ~20 µs; log
    heap sau epd_init cho free nội bộ còn ≥ ~150 KiB. Nếu C2 vẫn
    underrun ở cấu hình này thì số liệu snapshot sẽ cho thâm hụt
    thật còn lại để coordinator quyết đòn timing (dummy clocks
    kiểu fork stock) — vòng này KHÔNG tự đổi timing panel.

35. `src/output_common/rmt_compat.c` — ép cấp nguồn RAM của RMT
    (ESP32-S31) trong `rmt_compat_set_periph_clock_enabled()`:
    `RMT.sys_conf.mem_force_pu=1`, `HP_SYSTEM.sys_rmt_mem_lp_ctrl`
    force_ctrl=1 + lp_en=0, `peri_mem_clk_force_on.rmt_mem_clk_force_on=1`.
    Bệnh "panel đông băng sau ngủ sâu" (từ GĐ1, 28/11, 30/11, 03/12):
    present báo err=0, TPS/TCA giống hệt lúc tốt, reset/nạp lại fw
    mình không gỡ, chỉ nạp stock gỡ được. Lệnh chẩn đoán 'G' (03/12)
    đo chân lúc vẽ: data + XCL chạy, riêng CKV (GPIO40) đứng im mức 0;
    RAM RMT ghi 0x12345678 đọc lại 0, `sys_prdyn_st.rmt_mem_prdyn=0`
    → bước sóng CKV toàn 0, RMT kết thúc ngay. Trạng thái tắt nguồn
    RAM sống qua reset chip. Sau vá: RAM ghi/đọc đúng, CKV đổi mức
    67k lần/14 s, Mike xác nhận màn lên lại (03/12).
