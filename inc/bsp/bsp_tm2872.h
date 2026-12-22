/**
 * @file bsp_tm2872.h
 * @brief ESP32-S3 硬件 I2C 主机适配层（为 drivers/tm2872.h 提供平台无关总线回调）
 */

#ifndef BSP_TM2872_H
#define BSP_TM2872_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "drivers/tm2872.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    i2c_master_bus_handle_t bus_handle;
    i2c_master_dev_handle_t dev_handle;
    uint32_t                scl_speed_hz;
    uint8_t                 active_addr;
    bool                    pins_swapped;
    bool                    initialized;
} bsp_tm2872_t;

/**
 * @brief 初始化（或重建）触摸板 I2C 主机总线，不代表从机存在
 * @param port      BSP 实例（调用者持有生命周期）
 * @param swap_pins false=默认 SDA/SCL；true=交换 SDA/SCL 用于飞线反接排查
 */
tm2872_status_t bsp_tm2872_init(bsp_tm2872_t *port, bool swap_pins);

/**
 * @brief 释放 I2C 设备与主机句柄
 */
void bsp_tm2872_deinit(bsp_tm2872_t *port);

/**
 * @brief 扫描 0x08~0x77 地址区间，返回真实收到 ACK 的从机数量
 */
size_t bsp_tm2872_scan(bsp_tm2872_t *port, uint8_t *out_addrs, size_t max_addrs, bool log_grid);

/**
 * @brief 绑定目标 7-bit 从机地址与通信速率（传 0 则使用默认 BOARD_TP_I2C_FREQ_HZ）
 */
tm2872_status_t bsp_tm2872_select_addr(bsp_tm2872_t *port, uint8_t addr, uint32_t freq_hz);

/**
 * @brief 导出供协议层 drivers/tm2872 使用的抽象总线接口
 */
tm2872_bus_t bsp_tm2872_bus(bsp_tm2872_t *port);

#ifdef __cplusplus
}
#endif

#endif /* BSP_TM2872_H */
