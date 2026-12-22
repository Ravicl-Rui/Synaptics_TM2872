/**
 * @file st7789.h
 * @brief 2.4寸 ST7789 IPS (240x320) 显示与图形字库驱动层（硬件适配见 bsp/bsp_st7789.h）
 *
 * 参考来源：
 * 1. ESP-IDF 官方 esp_lcd_panel_st7789.c (RAMCTRL 0xB0 硬件小端 RGB565 加速)
 * 2. nopnop2002/esp-idf-st7789 & 240x320 IPS 伽马/VCOM 初始化序列
 * 3. esp32s3-lvgl-st7789 异步/同步块推屏架构
 */

#ifndef DRIVERS_ST7789_H
#define DRIVERS_ST7789_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "bsp/bsp_st7789.h"

#ifdef __cplusplus
extern "C" {
#endif

/* RGB565 标准调色板 */
#define ST7789_WHITE        0xFFFFU
#define ST7789_BLACK        0x0000U
#define ST7789_RED          0xF800U
#define ST7789_GREEN        0x07E0U
#define ST7789_BLUE         0x001FU
#define ST7789_CYAN         0x07FFU
#define ST7789_MAGENTA      0xF81FU
#define ST7789_YELLOW       0xFFE0U
#define ST7789_GRAY         0x8430U
#define ST7789_DARKGRAY     0x3186U
#define ST7789_DARKBLUE     0x01CFU
#define ST7789_LIGHTBLUE    0x7D7CU
#define ST7789_ORANGE       0xFD20U

typedef enum {
    ST7789_ROTATION_0 = 0,      /*!< 竖屏正向 240 x 320 */
    ST7789_ROTATION_90,         /*!< 横屏正向 320 x 240 (掌机横握推荐) */
    ST7789_ROTATION_180,        /*!< 竖屏倒置 240 x 320 */
    ST7789_ROTATION_270,        /*!< 横屏反向 320 x 240 */
} st7789_rotation_t;

typedef struct {
    bsp_st7789_t      *bsp;
    st7789_rotation_t  rotation;
    uint16_t           width;
    uint16_t           height;
    bool               ready;
} st7789_t;

/**
 * @brief 初始化 2.4寸 ST7789 IPS 面板寄存器、清黑显存并开启默认背光
 */
esp_err_t st7789_init(st7789_t *dev, bsp_st7789_t *bsp, st7789_rotation_t rotation);

/**
 * @brief 动态切换屏幕旋转方向，自动更新 dev->width 与 dev->height
 */
esp_err_t st7789_set_rotation(st7789_t *dev, st7789_rotation_t rotation);

/**
 * @brief 调节背光亮度 (0 ~ 100%)
 */
esp_err_t st7789_set_backlight(st7789_t *dev, uint8_t brightness_percent);

/**
 * @brief 填充矩形区域 [x, x+w) x [y, y+h)（走硬件 GDMA 分块连发）
 */
void st7789_fill_rect(st7789_t *dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);

/**
 * @brief 直接推送小端 RGB565 位图缓冲 [x, x+w) x [y, y+h)
 */
esp_err_t st7789_draw_bitmap(st7789_t *dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *rgb565_le);

/* 几何与字符绘制接口 */
void st7789_draw_pixel(st7789_t *dev, uint16_t x, uint16_t y, uint16_t color);
void st7789_draw_line(st7789_t *dev, uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color);
void st7789_draw_rect(st7789_t *dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
void st7789_draw_circle(st7789_t *dev, uint16_t x0, uint16_t y0, uint8_t r, uint16_t color);

void st7789_draw_char(st7789_t *dev, uint16_t x, uint16_t y, char ch,
                      uint16_t fg, uint16_t bg, uint8_t font_size, bool overlay);
void st7789_draw_string(st7789_t *dev, uint16_t x, uint16_t y, const char *str,
                        uint16_t fg, uint16_t bg, uint8_t font_size, bool overlay);
void st7789_draw_text_utf8(st7789_t *dev, uint16_t x, uint16_t y, const char *utf8_str,
                           uint16_t fg, uint16_t bg, uint8_t font_size, bool overlay);

#ifdef __cplusplus
}
#endif

#endif /* DRIVERS_ST7789_H */
