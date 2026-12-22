/**
 * @file bsp_st7789.h
 * @brief ESP32-S3 ST7789 硬件适配层（基于官方 esp_lcd SPI2+GDMA 面板接口 + LEDC 背光）
 *
 * 参考来源：
 * - ESP-IDF 官方组件 esp_lcd_panel_st7789.c
 * - esp32s3-lvgl-st7789（保留 esp_lcd_panel_handle_t 供后续 LVGL 无缝挂载）
 */

#ifndef BSP_ST7789_H
#define BSP_ST7789_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    esp_lcd_panel_io_handle_t io_handle;
    esp_lcd_panel_handle_t    panel_handle;
    SemaphoreHandle_t         dma_done_sem;
    bool                      initialized;
} bsp_st7789_t;

/**
 * @brief 初始化 SPI2+GDMA 总线、esp_lcd ST7789 面板对象及 20kHz LEDC 背光通道
 *        背光初始占空比为 0%，待上层完成清屏后再点亮，避免上电花屏闪烁
 */
esp_err_t bsp_st7789_init(bsp_st7789_t *port);

/**
 * @brief 发送底层 LCD 控制指令及参数字节
 */
esp_err_t bsp_st7789_tx_param(bsp_st7789_t *port, int lcd_cmd, const void *param, size_t param_size);

/**
 * @brief 使用硬件 GDMA 向 [x_start, x_end) x [y_start, y_end) 窗口推送像素块并等待 DMA 完成
 *        有界等待 200ms，保证调用者可安全复用同一块 DMA 行缓冲区
 */
esp_err_t bsp_st7789_draw_bitmap_sync(bsp_st7789_t *port,
                                      int x_start, int y_start,
                                      int x_end, int y_end,
                                      const void *color_data);

/**
 * @brief 设置屏幕旋转/镜像方向（委托给官方 esp_lcd_panel_swap_xy / mirror）
 */
esp_err_t bsp_st7789_set_orientation(bsp_st7789_t *port, bool swap_xy, bool mirror_x, bool mirror_y);

/**
 * @brief 设置 LEDC PWM 背光亮度百分比 (0 ~ 100%，高电平导通 SI2302A)
 */
esp_err_t bsp_st7789_set_backlight(bsp_st7789_t *port, uint8_t percent);

#ifdef __cplusplus
}
#endif

#endif /* BSP_ST7789_H */
