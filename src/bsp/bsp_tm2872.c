/**
 * @file bsp_tm2872.c
 * @brief ESP32-S3 硬件 I2C 主机适配层实现（基于 ESP-IDF v5.5 driver/i2c_master.h）
 */

#include "bsp/bsp_tm2872.h"
#include "config/board_config.h"

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_rom_sys.h"
#include "esp_log.h"

static const char *TAG = "BSP_TM2872";

static tm2872_status_t bsp_i2c_write(void *ctx, const uint8_t *tx, size_t tx_len)
{
    bsp_tm2872_t *port = (bsp_tm2872_t *)ctx;
    if (!port || !port->dev_handle || !tx || tx_len == 0) {
        return TM2872_ERR_ARG;
    }
    esp_err_t err = i2c_master_transmit(port->dev_handle, tx, tx_len, BOARD_TP_I2C_TIMEOUT_MS);
    return (err == ESP_OK) ? TM2872_OK : TM2872_ERR_BUS;
}

static tm2872_status_t bsp_i2c_read(void *ctx, uint8_t *rx, size_t rx_len)
{
    bsp_tm2872_t *port = (bsp_tm2872_t *)ctx;
    if (!port || !port->dev_handle || !rx || rx_len == 0) {
        return TM2872_ERR_ARG;
    }
    /* 注意：严禁传 <10ms 的超时，否则在 100Hz FreeRTOS Tick 下 pdMS_TO_TICKS 会截断为 0 立即超时！ */
    esp_err_t err = i2c_master_receive(port->dev_handle, rx, rx_len, BOARD_TP_I2C_TIMEOUT_MS);
    return (err == ESP_OK) ? TM2872_OK : TM2872_ERR_BUS;
}

static tm2872_status_t bsp_i2c_write_read(void *ctx,
                                          const uint8_t *tx, size_t tx_len,
                                          uint8_t *rx, size_t rx_len)
{
    bsp_tm2872_t *port = (bsp_tm2872_t *)ctx;
    if (!port || !port->dev_handle || !tx || tx_len == 0 || !rx || rx_len == 0) {
        return TM2872_ERR_ARG;
    }
    esp_err_t err = i2c_master_transmit_receive(port->dev_handle,
                                                tx, tx_len,
                                                rx, rx_len,
                                                BOARD_TP_I2C_TIMEOUT_MS);
    return (err == ESP_OK) ? TM2872_OK : TM2872_ERR_BUS;
}

static void bsp_delay_us(void *ctx, uint32_t us)
{
    (void)ctx;
    esp_rom_delay_us(us);
}

static void bsp_sleep_ms(void *ctx, uint32_t ms)
{
    (void)ctx;
    TickType_t ticks = pdMS_TO_TICKS(ms);
    vTaskDelay((ticks > 0) ? ticks : 1);
}

void bsp_tm2872_deinit(bsp_tm2872_t *port)
{
    if (!port) {
        return;
    }
    if (port->dev_handle) {
        i2c_master_bus_rm_device(port->dev_handle);
        port->dev_handle = NULL;
    }
    if (port->bus_handle) {
        i2c_del_master_bus(port->bus_handle);
        port->bus_handle = NULL;
    }
    port->initialized = false;
}

tm2872_status_t bsp_tm2872_init(bsp_tm2872_t *port, bool swap_pins)
{
    if (!port) {
        return TM2872_ERR_ARG;
    }
    bsp_tm2872_deinit(port);

    gpio_num_t sda = swap_pins ? BOARD_TP_SCL_GPIO : BOARD_TP_SDA_GPIO;
    gpio_num_t scl = swap_pins ? BOARD_TP_SDA_GPIO : BOARD_TP_SCL_GPIO;

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = BOARD_TP_I2C_PORT,
        .sda_io_num = sda,
        .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = BOARD_TP_I2C_INTERNAL_PULLUP,
    };

    esp_err_t err = i2c_new_master_bus(&bus_cfg, &port->bus_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus failed (SDA=%d, SCL=%d): %s",
                 sda, scl, esp_err_to_name(err));
        return TM2872_ERR_BUS;
    }

    port->pins_swapped = swap_pins;
    port->initialized  = true;
    return TM2872_OK;
}

size_t bsp_tm2872_scan(bsp_tm2872_t *port, uint8_t *out_addrs, size_t max_addrs, bool log_grid)
{
    if (!port || !port->initialized || !port->bus_handle) {
        return 0;
    }

    size_t found = 0;
    char line[80];

    if (log_grid) {
        ESP_LOGI(TAG, "I2C Scan (%s: SDA=GPIO%d, SCL=GPIO%d):",
                 port->pins_swapped ? "SWAPPED" : "DEFAULT",
                 port->pins_swapped ? BOARD_TP_SCL_GPIO : BOARD_TP_SDA_GPIO,
                 port->pins_swapped ? BOARD_TP_SDA_GPIO : BOARD_TP_SCL_GPIO);
        ESP_LOGI(TAG, "     0  1  2  3  4  5  6  7  8  9  A  B  C  D  E  F");
    }

    for (uint8_t row = 0; row < 128; row += 16) {
        int pos = snprintf(line, sizeof(line), "%02X: ", row);
        for (uint8_t col = 0; col < 16; col++) {
            uint8_t addr = (uint8_t)(row + col);
            if (addr < 0x08 || addr > 0x77) {
                pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "   ");
                continue;
            }
            if (i2c_master_probe(port->bus_handle, addr, 25) == ESP_OK) {
                pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "%02X ", addr);
                if (out_addrs && found < max_addrs) {
                    out_addrs[found] = addr;
                }
                found++;
            } else {
                pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "-- ");
            }
        }
        if (log_grid) {
            ESP_LOGI(TAG, "%s", line);
        }
    }
    return found;
}

tm2872_status_t bsp_tm2872_select_addr(bsp_tm2872_t *port, uint8_t addr, uint32_t freq_hz)
{
    if (!port || !port->initialized || !port->bus_handle) {
        return TM2872_ERR_NOT_READY;
    }
    if (port->dev_handle) {
        i2c_master_bus_rm_device(port->dev_handle);
        port->dev_handle = NULL;
    }

    uint32_t speed = (freq_hz > 0) ? freq_hz : BOARD_TP_I2C_FREQ_HZ;
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = addr,
        .scl_speed_hz    = speed,
    };
    esp_err_t err = i2c_master_bus_add_device(port->bus_handle, &dev_cfg, &port->dev_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Attach I2C addr 0x%02X failed: %s", addr, esp_err_to_name(err));
        return TM2872_ERR_BUS;
    }

    port->scl_speed_hz = speed;
    port->active_addr  = addr;
    return TM2872_OK;
}

tm2872_bus_t bsp_tm2872_bus(bsp_tm2872_t *port)
{
    tm2872_bus_t bus = {
        .ctx        = port,
        .write      = bsp_i2c_write,
        .read       = bsp_i2c_read,
        .write_read = bsp_i2c_write_read,
        .delay_us   = bsp_delay_us,
        .sleep_ms   = bsp_sleep_ms,
    };
    return bus;
}
