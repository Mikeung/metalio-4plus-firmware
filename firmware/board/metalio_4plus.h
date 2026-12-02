/*
 * metalio_4plus.h — Board profile: Metalio E-Ink 4 Plus (metalio-e-ink4-plus)
 *
 * Nguon so lieu: boot log firmware stock 2.0.83 chay tren may that cua Mike,
 * chup ngay 26/11/2026 (xem BAO-CAO-PHAN-CUNG-GD0.md va
 * device-backup/stock-boot.log). Moi hang so ghi ro nguon goc:
 *   - "boot log stock GD0"  = da kiem chung tren may that.
 *   - TODO_VERIFY           = chua co du kien, PHAI xac minh truoc khi dung.
 * File nay chi chua SO LIEU PHAN CUNG (su that ve phan cung), khong chua code
 * cua bat ky firmware nao khac.
 */
#ifndef METALIO_4PLUS_H
#define METALIO_4PLUS_H

/* Gia tri danh dau "chua biet" cho cac chan/dia chi chua co du kien. */
#define BOARD_TODO_VERIFY (-1)

/* ------------------------------------------------------------------ */
/* Nhan dang board — boot log stock GD0                                */
/* ------------------------------------------------------------------ */
#define BOARD_NAME            "Metalio E-Ink 4 Plus"
#define BOARD_SKU             "metalio-e-ink4-plus"
#define BOARD_UUID_STR        "ba8dae9b-bc8a-489e-bf88-b580a295b683" /* boot log stock GD0 */
#define BOARD_STOCK_FW_REF    "2.0.83"   /* ban stock lam moc doi chieu */

/* ------------------------------------------------------------------ */
/* SoC / bo nho — boot log stock GD0                                   */
/* ------------------------------------------------------------------ */
/* ESP32-S31NRV16 rev v0.0, CPU 320 MHz, ESP-IDF v6.1 (stock) */
#define BOARD_CPU_FREQ_MHZ        320
#define BOARD_FLASH_SIZE_MB       16
#define BOARD_FLASH_MODE          "DIO"   /* flash DIO @ 80 MHz — boot log stock GD0 */
#define BOARD_FLASH_FREQ_MHZ      80
#define BOARD_PSRAM_SIZE_MB       16
#define BOARD_PSRAM_TYPE          "AP Memory octal X8"  /* boot log stock GD0 */
#define BOARD_PSRAM_FREQ_MHZ      200

/* ------------------------------------------------------------------ */
/* Console UART — boot log stock GD0:                                  */
/* "GPIO 59 and 58 are used as console UART I/O pins"                  */
/* Chieu TX/RX theo thu tu log liet ke — TODO_VERIFY chieu chinh xac.  */
/* ------------------------------------------------------------------ */
#define BOARD_CONSOLE_UART_NUM    0
#define BOARD_CONSOLE_TX_GPIO     59   /* TODO_VERIFY: chieu TX/RX */
#define BOARD_CONSOLE_RX_GPIO     58   /* TODO_VERIFY: chieu TX/RX */

/* ------------------------------------------------------------------ */
/* I2C chinh — boot log stock GD0:                                     */
/* "MetalioI2C: new master I2C1 ready SDA=0 SCL=1 100kHz synchronous"   */
/* ------------------------------------------------------------------ */
#define BOARD_I2C_PORT_NUM        1
#define BOARD_I2C_SDA_GPIO        0
#define BOARD_I2C_SCL_GPIO        1
#define BOARD_I2C_FREQ_HZ         100000

/* ------------------------------------------------------------------ */
/* Touch: FocalTech FT6336U — DA CHOT tren may that (boot log GD0):    */
/* "metalio_touch: ok chip=0x64 (FT6336) fw=0x04 INT=GPIO5             */
/*  level=1 mode=irq+feed", feed 10 ms, panel muc tieu LT0470GF0430M   */
/* ------------------------------------------------------------------ */
#define BOARD_TOUCH_I2C_ADDR      0x38
#define BOARD_TOUCH_INT_GPIO      5
#define BOARD_TOUCH_CHIP_ID_EXP   0x64   /* gia tri doc duoc tu may that */
#define BOARD_TOUCH_FW_EXP        0x04
#define BOARD_TOUCH_PANEL_TARGET  "LT0470GF0430M"

/* ------------------------------------------------------------------ */
/* Gauge pin: TI BQ27220 — boot log stock GD0 (4365 mV luc boot)       */
/* ------------------------------------------------------------------ */
#define BOARD_GAUGE_I2C_ADDR      0x55

/* ------------------------------------------------------------------ */
/* IC sac: cx25601n — boot log stock GD0: VREG 4400 mV, ICHG max 960mA */
/* ------------------------------------------------------------------ */
#define BOARD_CHARGER_I2C_ADDR    0x6B
#define BOARD_CHARGER_VREG_MV     4400
#define BOARD_CHARGER_ICHG_MAX_MA 960

/* ------------------------------------------------------------------ */
/* RTC: NXP PCF8563 — boot log stock GD0.                              */
/* Chan INT cua RTC khong noi thang GPIO ma di qua expander TCA (P14). */
/* ------------------------------------------------------------------ */
#define BOARD_RTC_I2C_ADDR        0x51

/* ------------------------------------------------------------------ */
/* I/O expander: TCA (dong TCA9535/9555, 16-bit) — boot log stock GD0: */
/* "MetalioKeys: init IRQ: BOOT=GPIO61 TCA_INT=GPIO2 POWER=P17         */
/*  VOL=P10/P11 pulse=P13 ioexp=ok"                                    */
/* Dia chi I2C cua expander KHONG co trong boot log -> TODO_VERIFY     */
/* (dai ung vien chuan cua TCA9535/9555 la 0x20-0x27 tuy chan A0-A2;    */
/*  se tim thay bang quet I2C o GD1).                                  */
/* Cach danh so chan duoi day: Pxy = port x, bit y; chi so tuyen tinh  */
/* = port*8 + bit.                                                     */
/* ------------------------------------------------------------------ */
#define BOARD_EXPANDER_I2C_ADDR   BOARD_TODO_VERIFY  /* ung vien: 0x20..0x27 */
#define BOARD_EXPANDER_INT_GPIO   2                  /* TCA_INT — boot log GD0 */
#define BOARD_EXP_PIN_POWER       15  /* P17 — boot log GD0 */
#define BOARD_EXP_PIN_VOL_UP      8   /* P10 — boot log GD0 */
#define BOARD_EXP_PIN_VOL_DN      9   /* P11 — boot log GD0 */
#define BOARD_EXP_PIN_PULSE       11  /* P13 — boot log GD0 (chuc nang "pulse": TODO_VERIFY) */
#define BOARD_EXP_PIN_RTC_INT     12  /* P14 — boot log GD0 (RTC_INT qua expander) */

/* ------------------------------------------------------------------ */
/* Nut bam noi thang GPIO — boot log stock GD0                         */
/* ------------------------------------------------------------------ */
#define BOARD_BUTTON_BOOT_GPIO    61   /* phim BOOT */
/* So nut chuc nang con lai + vi tri chinh xac: qua expander (tren)    */
/* va TODO_VERIFY khi doi chieu so do that o GD1.                      */

/* ------------------------------------------------------------------ */
/* The SD: SDMMC 4-bit — boot log stock GD0:                           */
/* "SdCardManager: mount SDMMC width=4 CLK=24 CMD=25 D0=20"            */
/* Boot log chi ghi D0; D1/D2/D3 chua co du kien -> TODO_VERIFY.       */
/* ------------------------------------------------------------------ */
#define BOARD_SD_CLK_GPIO         24
#define BOARD_SD_CMD_GPIO         25
#define BOARD_SD_D0_GPIO          20
#define BOARD_SD_D1_GPIO          BOARD_TODO_VERIFY
#define BOARD_SD_D2_GPIO          BOARD_TODO_VERIFY
#define BOARD_SD_D3_GPIO          BOARD_TODO_VERIFY

/* ------------------------------------------------------------------ */
/* Den truoc (frontlight): PWM — boot log stock GD0:                   */
/* "frontlight: init ok mode=pwm cool=6 warm=7 freq=20000"             */
/* ------------------------------------------------------------------ */
#define BOARD_FRONTLIGHT_COOL_GPIO  6
#define BOARD_FRONTLIGHT_WARM_GPIO  7
#define BOARD_FRONTLIGHT_PWM_HZ     20000

/* ------------------------------------------------------------------ */
/* Panel hien thi: EPDiy E0470A14-AF — boot log stock GD0:             */
/* "MetalioEpd: EPDiy init E0470A14-AF 34Pin VCOM=1200 mV"             */
/* "ready native=1216x684 (UI logical 684x1216)", rotation=LANDSCAPE,  */
/* waveform=MY_WAVEFORM (waveform tuy bien cua hang — KHONG tu che).   */
/* Dinh nghia board/display tuong ung trong EPDiy cong khai co the    */
/* khac ban hang dung -> VERIFY khi noi EPDiy (xem README).            */
/* ------------------------------------------------------------------ */
#define BOARD_PANEL_MODEL         "E0470A14-AF"
#define BOARD_PANEL_PIN_COUNT     34
#define BOARD_PANEL_WIDTH         1216   /* native, chieu ngang vat ly */
#define BOARD_PANEL_HEIGHT        684
#define BOARD_PANEL_VCOM_MV       1200
#define BOARD_PANEL_WAVEFORM      "MY_WAVEFORM"  /* cua stock; cam sua tay */

/* ------------------------------------------------------------------ */
/* Quan sat phu trong boot log (NGOAI pham vi GD1, ghi lai de khong   */
/* mat du kien): "DvpCamera: sensor=0x3c, MCLK GPIO55" — board co     */
/* duong camera DVP, firmware cua minh chua dung toi.                  */
/* ------------------------------------------------------------------ */
/* BOARD_CAMERA_I2C_ADDR_OBSERVED  0x3C ; MCLK GPIO55 (chi quan sat)  */

#endif /* METALIO_4PLUS_H */
