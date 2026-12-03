// SINH TỰ ĐỘNG bởi tools/icons/gen_icons.py — đừng sửa tay.
#pragma once
#include <stdint.h>

typedef struct {
    uint16_t w, h;
    const uint8_t *data;  // 4 bit/điểm, x chẵn = nibble thấp
} ui_icon_t;

#define ICON_SLOT_COUNT 12
#define ICON_PACK_COUNT 10

extern const ui_icon_t ICON_BOOK_BIG;

#define ICON_PACK_PHOSPHOR 0
#define ICON_PACK_LUCIDE 1
#define ICON_PACK_MATROUND 2
#define ICON_PACK_MATSHARP 3
#define ICON_PACK_PIXEL 4
#define ICON_PACK_ICONOIR 5
#define ICON_PACK_BOOTSTRAP 6
#define ICON_PACK_CARBON 7
#define ICON_PACK_TABLER 8
#define ICON_PACK_HERO 9

extern const ui_icon_t *const ICONPACK[ICON_PACK_COUNT][ICON_SLOT_COUNT][2];
