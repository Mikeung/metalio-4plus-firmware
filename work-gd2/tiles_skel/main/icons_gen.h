// SINH TỰ ĐỘNG bởi tools/icons/gen_icons.py — đừng sửa tay.
#pragma once
#include <stdint.h>

typedef struct {
    uint16_t w, h;
    const uint8_t *data;  // 4 bit/điểm, x chẵn = nibble thấp
} ui_icon_t;

extern const ui_icon_t ICON_DOCK_HOME;
extern const ui_icon_t ICON_DOCK_HOME_ON;
extern const ui_icon_t ICON_DOCK_TRANSFER;
extern const ui_icon_t ICON_DOCK_TRANSFER_ON;
extern const ui_icon_t ICON_DOCK_DEVICE;
extern const ui_icon_t ICON_DOCK_DEVICE_ON;
extern const ui_icon_t ICON_DOCK_SETTINGS;
extern const ui_icon_t ICON_DOCK_SETTINGS_ON;
extern const ui_icon_t ICON_BOOK_BIG;
