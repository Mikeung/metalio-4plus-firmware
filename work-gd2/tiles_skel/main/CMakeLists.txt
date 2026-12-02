idf_component_register(SRCS "tiles_skel_main.c"
                            "display_epd.c"
                            "fb.c"
                            "text.c"
                            "fonts.c"
                            "ui.c"
                            "icons_gen.c"
                            "panel_power.c"
                            "metalio_board.c"
                            "metalio_waveform.c"
                            "ft6336u.c"
                            "tca9555_keys.c"
                            "button_classifier.c"
                            "frontlight.c"
                            "store.c"
                            "library.c"
                            "reader.c"
                            "ttf_font.c"
                            "stb_impl.c"
                            "readcfg.c"
                            "epub.c"
                            "img_gray.c"
                            "prog_jpeg.c"
                            "xml_lite.c"
                            "xhtml_text.c"
                            "png_gray.c"
                            "bq27220.c"
                            "pcf8563.c"
                            "periph.c"
                            "powerman.c"
                            "settings_ui.c"
                            "transfer.c"
                            "sleepui.c"
                            "usb_msc.c"
                            "btnmap.c"
                            "btnui.c"
                            "docmd5.c"
                            "timesync.c"
                            "wifiui.c"
                            "webfile.c"
                            "otaupd.c"
                            "vi_ime.c"
                            "keyboard.c"
                            "btui.c"
                            "bt_hid.c"
                            "devcode.c"
                            "portal_client.c"
                            "trash.c"
                            "phonelink.c"
                            "syncplan.c"
                            "mirrorplan.c"
                            "mirror.c"
                            "onedrive.c"
                            "audio_out.c"
                            "tts_runner.c"
                            "tts_dl.c"
                            "tts_ui.c"
                       REQUIRES epdiy esp_psram freertos
                                esp_driver_i2c esp_driver_gpio
                                esp_driver_i2s esp_driver_uart
                                esp_driver_ledc esp_timer
                                nvs_flash fatfs esp_driver_sdmmc sdmmc
                                esp_rom esp_hw_support wifi_manager
                                esp_tinyusb esp_netif
                                esp_http_server esp_http_client
                                app_update mbedtls cjson bt
                                esp_driver_usb_serial_jtag
                                vtts
                       INCLUDE_DIRS "" "../../../firmware/board"
                            "../../../work-gd1/panel")

# Chan va boc cac callback MSC manh trong esp_tinyusb ma khong sua
# managed_components: theo doi START STOP UNIT (eject) va READ10/WRITE10
# (idle timeout), van chuyen tiep ve ham __real_* cua esp_tinyusb.
target_link_options(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=tud_msc_start_stop_cb"
    "-Wl,--wrap=tud_msc_test_unit_ready_cb"
    "-Wl,--wrap=tud_msc_read10_cb"
    "-Wl,--wrap=tud_msc_write10_cb"
    "-Wl,--wrap=tud_msc_capacity_cb"
    "-Wl,--wrap=tud_msc_scsi_cb"
)
