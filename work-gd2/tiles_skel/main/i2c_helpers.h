/*
 * i2c_helpers.h — Helper I2C dung chung cho cac driver ngoai vi (GD1 lan C).
 * Phong cach giao dich ke thua khung probe2 cua du an: moi driver giu mot
 * device handle co dinh tren bus master dung chung, doc thanh ghi kieu
 * ghi-dia-chi-roi-doc (repeated-start), timeout 100 ms.
 */
#ifndef I2C_HELPERS_H
#define I2C_HELPERS_H

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

/* Them mot device vao bus va tra handle qua out_dev. */
static inline esp_err_t i2c_dev_add(i2c_master_bus_handle_t bus, uint8_t addr,
                                    uint32_t speed_hz,
                                    i2c_master_dev_handle_t *out_dev)
{
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = speed_hz,
    };
    return i2c_master_bus_add_device(bus, &dev_cfg, out_dev);
}

/* Doc len byte bat dau tai thanh ghi reg (repeated-start). */
static inline esp_err_t i2c_reg_read(i2c_master_dev_handle_t dev, uint8_t reg,
                                     uint8_t *buf, size_t len)
{
    return i2c_master_transmit_receive(dev, &reg, 1, buf, len, 100);
}

/* Ghi len byte vao thanh ghi reg tro di (tu tang dia chi neu IC ho tro). */
static inline esp_err_t i2c_reg_write(i2c_master_dev_handle_t dev, uint8_t reg,
                                      const uint8_t *buf, size_t len)
{
    /* Buffer gui = 1 byte dia chi + toi da 15 byte du lieu (du cho moi
     * driver trong project nay: PCF8563 ghi gio = 7 byte). */
    if (len > 15) {
        return ESP_ERR_INVALID_SIZE;
    }
    uint8_t tx[16];
    tx[0] = reg;
    for (size_t i = 0; i < len; i++) {
        tx[1 + i] = buf[i];
    }
    return i2c_master_transmit(dev, tx, 1 + len, 100);
}

/* Doc 1 thanh ghi 16-bit little-endian (LSB tai dia chi thap). */
static inline esp_err_t i2c_reg_read_u16le(i2c_master_dev_handle_t dev,
                                           uint8_t reg, uint16_t *out)
{
    uint8_t b[2] = {0, 0};
    esp_err_t err = i2c_reg_read(dev, reg, b, sizeof(b));
    if (err == ESP_OK) {
        *out = (uint16_t)(b[0] | ((uint16_t)b[1] << 8));
    }
    return err;
}

#endif /* I2C_HELPERS_H */
