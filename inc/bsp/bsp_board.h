/**
 * @file bsp_board.h
 * @brief 板级基础初始化与单调毫秒时钟接口
 */

#ifndef BSP_BOARD_H
#define BSP_BOARD_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 打印芯片信息、内存余量与板级引脚核对清单
 */
void bsp_board_init(void);

/**
 * @brief 获取系统启动以来的单调毫秒计数（基于 esp_timer 64位微秒硬件定时器）
 */
uint32_t bsp_board_millis(void);

#ifdef __cplusplus
}
#endif

#endif /* BSP_BOARD_H */
