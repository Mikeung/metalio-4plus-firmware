// devcode.c — xem devcode.h.
// Uỷ quyền cho portal_client (nạp/sinh mã máy + khoá từ store.c NVS)
// để mọi nơi (About, Về máy, Portal, phonelink) luôn thấy cùng một
// mã máy hiện hành (kể cả ngay sau khi "Gỡ liên kết").
#include "devcode.h"

#include "portal_client.h"

const char *device_code(void) {
    return portal_device_code();
}
