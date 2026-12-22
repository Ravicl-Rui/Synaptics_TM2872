/**
 * @file st7789.c
 * @brief 2.4寸 ST7789 IPS (240x320) 图形与字库驱动实现
 */

#include "drivers/st7789.h"
#include "drivers/st7789_font.h"
#include "config/board_config.h"

#include <string.h>
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "DRV_ST7789";

#define ST7789_DMA_BUF_PIXELS   (BOARD_LCD_V_RES * BOARD_LCD_DMA_CHUNK_LINES)
/* 由 display_task 单任务独占使用，每次 bsp_st7789_draw_bitmap_sync 等待 DMA 完成后再复用 */
static DMA_ATTR uint16_t s_dma_px_buf[ST7789_DMA_BUF_PIXELS];

/* 2.4寸 IPS (AESL0240TC_IPS-DA14585) 专属模拟电压与 Gamma 校准表 */
typedef struct {
    uint8_t cmd;
    uint8_t data[14];
    uint8_t len;
} st7789_init_cmd_t;

static const st7789_init_cmd_t s_ips_24_vendor_cmds[] = {
    { 0xB2, { 0x0C, 0x0C, 0x00, 0x33, 0x33 }, 5 }, /* Porch Setting */
    { 0xB7, { 0x35 }, 1 },                         /* Gate Control */
    { 0xBB, { 0x32 }, 1 },                         /* VCOM = 1.35V */
    { 0xC2, { 0x01 }, 1 },                         /* LCM Control */
    { 0xC3, { 0x15 }, 1 },                         /* GVDD = 4.8V */
    { 0xC4, { 0x20 }, 1 },                         /* VDV = 0V */
    { 0xC6, { 0x0F }, 1 },                         /* 60Hz Frame Rate */
    { 0xD0, { 0xA4, 0xA1 }, 2 },                   /* Power Control 1 */
    { 0xE0, { 0xD0, 0x08, 0x0E, 0x09, 0x09, 0x05, 0x31, 0x33, 0x48, 0x17, 0x14, 0x15, 0x31, 0x34 }, 14 },
    { 0xE1, { 0xD0, 0x08, 0x0E, 0x09, 0x09, 0x15, 0x31, 0x33, 0x48, 0x17, 0x14, 0x15, 0x31, 0x34 }, 14 },
};

esp_err_t st7789_set_rotation(st7789_t *dev, st7789_rotation_t rotation)
{
    ESP_RETURN_ON_FALSE(dev && dev->bsp, ESP_ERR_INVALID_ARG, TAG, "invalid dev");

    bool swap_xy = false, mir_x = false, mir_y = false;
    switch (rotation) {
        case ST7789_ROTATION_0:
            swap_xy = false; mir_x = false; mir_y = false;
            dev->width  = BOARD_LCD_H_RES;
            dev->height = BOARD_LCD_V_RES;
            break;
        case ST7789_ROTATION_90:
            swap_xy = true;  mir_x = true;  mir_y = false;
            dev->width  = BOARD_LCD_V_RES;
            dev->height = BOARD_LCD_H_RES;
            break;
        case ST7789_ROTATION_180:
            swap_xy = false; mir_x = true;  mir_y = true;
            dev->width  = BOARD_LCD_H_RES;
            dev->height = BOARD_LCD_V_RES;
            break;
        case ST7789_ROTATION_270:
        default:
            swap_xy = true;  mir_x = false; mir_y = true;
            dev->width  = BOARD_LCD_V_RES;
            dev->height = BOARD_LCD_H_RES;
            break;
    }

    dev->rotation = rotation;
    return bsp_st7789_set_orientation(dev->bsp, swap_xy, mir_x, mir_y);
}

esp_err_t st7789_set_backlight(st7789_t *dev, uint8_t brightness_percent)
{
    ESP_RETURN_ON_FALSE(dev && dev->bsp, ESP_ERR_INVALID_ARG, TAG, "invalid dev");
    return bsp_st7789_set_backlight(dev->bsp, brightness_percent);
}

esp_err_t st7789_init(st7789_t *dev, bsp_st7789_t *bsp, st7789_rotation_t rotation)
{
    ESP_RETURN_ON_FALSE(dev && bsp, ESP_ERR_INVALID_ARG, TAG, "NULL arg");
    memset(dev, 0, sizeof(*dev));
    dev->bsp = bsp;

    ESP_RETURN_ON_ERROR(bsp_st7789_init(bsp), TAG, "bsp_st7789_init failed");

    /* 写入 2.4寸 IPS 模拟与伽马参数 */
    for (size_t i = 0; i < sizeof(s_ips_24_vendor_cmds) / sizeof(s_ips_24_vendor_cmds[0]); i++) {
        ESP_RETURN_ON_ERROR(bsp_st7789_tx_param(bsp,
                                                s_ips_24_vendor_cmds[i].cmd,
                                                s_ips_24_vendor_cmds[i].data,
                                                s_ips_24_vendor_cmds[i].len),
                            TAG, "vendor cmd 0x%02X failed", s_ips_24_vendor_cmds[i].cmd);
    }

    /* 根据面板类型设置反显 (IPS 屏为 true/0x21，普通 TN 测试屏为 false/0x20) */
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(bsp->panel_handle, BOARD_LCD_INVERT_COLOR != 0),
                        TAG, "invert color failed");
    ESP_RETURN_ON_ERROR(st7789_set_rotation(dev, rotation), TAG, "set rotation failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(bsp->panel_handle, true), TAG, "disp on failed");
    vTaskDelay(pdMS_TO_TICKS(20));

    dev->ready = true;

    /* 先全屏刷黑再开启 PWM 背光，杜绝开机雪花屏闪烁 */
    st7789_fill_rect(dev, 0, 0, dev->width, dev->height, ST7789_BLACK);
    ESP_RETURN_ON_ERROR(st7789_set_backlight(dev, BOARD_LCD_DEFAULT_BRIGHTNESS), TAG, "set bl failed");

    ESP_LOGI(TAG, "2.4\" ST7789 IPS ready (%ux%u, brightness=%u%%)",
             dev->width, dev->height, BOARD_LCD_DEFAULT_BRIGHTNESS);
    return ESP_OK;
}

void st7789_fill_rect(st7789_t *dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    if (!dev || !dev->ready || w == 0 || h == 0 || x >= dev->width || y >= dev->height) {
        return;
    }
    if ((uint32_t)x + w > dev->width)  w = dev->width - x;
    if ((uint32_t)y + h > dev->height) h = dev->height - y;

    uint16_t max_rows_per_chunk = (uint16_t)(ST7789_DMA_BUF_PIXELS / w);
    if (max_rows_per_chunk == 0) {
        max_rows_per_chunk = 1;
    }
    uint16_t init_rows = (h < max_rows_per_chunk) ? h : max_rows_per_chunk;
    uint32_t fill_px = (uint32_t)w * init_rows;
    for (uint32_t i = 0; i < fill_px; i++) {
        s_dma_px_buf[i] = color; /* 硬件小端模式，直接存原生 RGB565! */
    }

    uint16_t cur_y = y;
    uint16_t rem_h = h;
    while (rem_h > 0) {
        uint16_t rows = (rem_h > max_rows_per_chunk) ? max_rows_per_chunk : rem_h;
        bsp_st7789_draw_bitmap_sync(dev->bsp, x, cur_y, x + w, cur_y + rows, s_dma_px_buf);
        cur_y = (uint16_t)(cur_y + rows);
        rem_h = (uint16_t)(rem_h - rows);
    }
}

esp_err_t st7789_draw_bitmap(st7789_t *dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *rgb565_le)
{
    if (!dev || !dev->ready || !rgb565_le || w == 0 || h == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (x >= dev->width || y >= dev->height) {
        return ESP_OK;
    }
    if ((uint32_t)x + w > dev->width)  w = dev->width - x;
    if ((uint32_t)y + h > dev->height) h = dev->height - y;

    uint16_t max_rows = (uint16_t)(ST7789_DMA_BUF_PIXELS / w);
    uint16_t cur_y = y;
    uint16_t rem_h = h;
    const uint16_t *src = rgb565_le;

    while (rem_h > 0) {
        uint16_t rows = (rem_h > max_rows) ? max_rows : rem_h;
        size_t bytes = (size_t)w * rows * sizeof(uint16_t);
        memcpy(s_dma_px_buf, src, bytes);
        esp_err_t err = bsp_st7789_draw_bitmap_sync(dev->bsp, x, cur_y, x + w, cur_y + rows, s_dma_px_buf);
        if (err != ESP_OK) {
            return err;
        }
        src   += (size_t)w * rows;
        cur_y = (uint16_t)(cur_y + rows);
        rem_h = (uint16_t)(rem_h - rows);
    }
    return ESP_OK;
}

void st7789_draw_pixel(st7789_t *dev, uint16_t x, uint16_t y, uint16_t color)
{
    if (!dev || !dev->ready || x >= dev->width || y >= dev->height) {
        return;
    }
    s_dma_px_buf[0] = color;
    bsp_st7789_draw_bitmap_sync(dev->bsp, x, y, x + 1, y + 1, s_dma_px_buf);
}

void st7789_draw_line(st7789_t *dev, uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color)
{
    if (!dev || !dev->ready) {
        return;
    }
    if (y1 == y2) {
        uint16_t xs = (x1 < x2) ? x1 : x2;
        uint16_t xe = (x1 < x2) ? x2 : x1;
        st7789_fill_rect(dev, xs, y1, (uint16_t)(xe - xs + 1U), 1U, color);
        return;
    }
    if (x1 == x2) {
        uint16_t ys = (y1 < y2) ? y1 : y2;
        uint16_t ye = (y1 < y2) ? y2 : y1;
        st7789_fill_rect(dev, x1, ys, 1U, (uint16_t)(ye - ys + 1U), color);
        return;
    }

    int xerr = 0, yerr = 0;
    int dx = (int)x2 - (int)x1;
    int dy = (int)y2 - (int)y1;
    int ux = x1, uy = y1;
    int incx = (dx > 0) ? 1 : -1;
    int incy = (dy > 0) ? 1 : -1;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int dist = (dx > dy) ? dx : dy;

    for (int t = 0; t <= dist; t++) {
        st7789_draw_pixel(dev, (uint16_t)ux, (uint16_t)uy, color);
        xerr += dx;
        yerr += dy;
        if (xerr > dist) { xerr -= dist; ux += incx; }
        if (yerr > dist) { yerr -= dist; uy += incy; }
    }
}

void st7789_draw_rect(st7789_t *dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    if (w == 0 || h == 0) return;
    st7789_fill_rect(dev, x, y, w, 1U, color);
    st7789_fill_rect(dev, x, (uint16_t)(y + h - 1U), w, 1U, color);
    st7789_fill_rect(dev, x, y, 1U, h, color);
    st7789_fill_rect(dev, (uint16_t)(x + w - 1U), y, 1U, h, color);
}

void st7789_draw_circle(st7789_t *dev, uint16_t x0, uint16_t y0, uint8_t r, uint16_t color)
{
    int a = 0, b = r;
    while (a <= b) {
        st7789_draw_pixel(dev, (uint16_t)(x0 - b), (uint16_t)(y0 - a), color);
        st7789_draw_pixel(dev, (uint16_t)(x0 + b), (uint16_t)(y0 - a), color);
        st7789_draw_pixel(dev, (uint16_t)(x0 - a), (uint16_t)(y0 + b), color);
        st7789_draw_pixel(dev, (uint16_t)(x0 - a), (uint16_t)(y0 - b), color);
        st7789_draw_pixel(dev, (uint16_t)(x0 + b), (uint16_t)(y0 + a), color);
        st7789_draw_pixel(dev, (uint16_t)(x0 + a), (uint16_t)(y0 - b), color);
        st7789_draw_pixel(dev, (uint16_t)(x0 + a), (uint16_t)(y0 + b), color);
        st7789_draw_pixel(dev, (uint16_t)(x0 - b), (uint16_t)(y0 + a), color);
        a++;
        if ((a * a + b * b) > (r * r)) {
            b--;
        }
    }
}

static void render_glyph_bitmap(st7789_t *dev, uint16_t x, uint16_t y,
                                uint8_t gw, uint8_t gh,
                                const uint8_t *msk, uint16_t msk_bytes,
                                uint16_t fg, uint16_t bg, bool overlay)
{
    if (!dev || !dev->ready || x + gw > dev->width || y + gh > dev->height) {
        return;
    }

    if (!overlay) {
        uint32_t px = 0;
        uint8_t col = 0;
        for (uint16_t i = 0; i < msk_bytes; i++) {
            uint8_t byte = msk[i];
            for (uint8_t b = 0; b < 8U; b++) {
                s_dma_px_buf[px++] = (byte & (1U << b)) ? fg : bg;
                if (++col == gw) {
                    col = 0;
                    break;
                }
            }
        }
        bsp_st7789_draw_bitmap_sync(dev->bsp, x, y, x + gw, y + gh, s_dma_px_buf);
    } else {
        uint16_t cx = x, cy = y;
        for (uint16_t i = 0; i < msk_bytes; i++) {
            uint8_t byte = msk[i];
            for (uint8_t b = 0; b < 8U; b++) {
                if (byte & (1U << b)) {
                    st7789_draw_pixel(dev, cx, cy, fg);
                }
                if (++cx == x + gw) {
                    cx = x;
                    cy++;
                    break;
                }
            }
        }
    }
}

void st7789_draw_char(st7789_t *dev, uint16_t x, uint16_t y, char ch,
                      uint16_t fg, uint16_t bg, uint8_t font_size, bool overlay)
{
    uint8_t uc = (uint8_t)ch;
    if (uc < ' ' || uc > '~') {
        return;
    }
    uint8_t gw = font_size / 2U;
    uint16_t bytes = (uint16_t)((gw / 8U + ((gw % 8U) ? 1U : 0U)) * font_size);
    uint8_t idx = (uint8_t)(uc - ' ');

    const uint8_t *glyph = NULL;
    if (font_size == 12U)      glyph = ascii_1206[idx];
    else if (font_size == 16U) glyph = ascii_1608[idx];
    else if (font_size == 24U) glyph = ascii_2412[idx];
    else if (font_size == 32U) glyph = ascii_3216[idx];
    else return;

    render_glyph_bitmap(dev, x, y, gw, font_size, glyph, bytes, fg, bg, overlay);
}

void st7789_draw_string(st7789_t *dev, uint16_t x, uint16_t y, const char *str,
                        uint16_t fg, uint16_t bg, uint8_t font_size, bool overlay)
{
    if (!dev || !dev->ready || !str || *str == '\0' || y + font_size > dev->height) {
        return;
    }
    uint8_t gw = font_size / 2U;
    if (gw == 0 || (font_size != 12U && font_size != 16U && font_size != 24U && font_size != 32U)) {
        return;
    }

    /* 叠加模式维持逐字符绘制；非叠加模式将整行文本一次性合成到 DMA 缓冲区单次推屏，提速约 20~30 倍 */
    if (overlay) {
        while (*str != '\0' && x + gw <= dev->width) {
            st7789_draw_char(dev, x, y, *str, fg, bg, font_size, true);
            x = (uint16_t)(x + gw);
            str++;
        }
        return;
    }

    size_t max_chars = (dev->width - x) / gw;
    size_t len = strlen(str);
    if (len > max_chars) {
        len = max_chars;
    }
    if (len == 0) {
        return;
    }

    uint16_t total_w = (uint16_t)(len * gw);
    if ((uint32_t)total_w * font_size > ST7789_DMA_BUF_PIXELS) {
        len = ST7789_DMA_BUF_PIXELS / ((uint32_t)gw * font_size);
        total_w = (uint16_t)(len * gw);
    }

    uint8_t row_bytes = (uint8_t)((gw + 7U) / 8U);
    for (size_t ci = 0; ci < len; ci++) {
        uint8_t uc = (uint8_t)str[ci];
        if (uc < ' ' || uc > '~') {
            uc = ' ';
        }
        uint8_t idx = (uint8_t)(uc - ' ');
        const uint8_t *glyph = NULL;
        if (font_size == 12U)      glyph = ascii_1206[idx];
        else if (font_size == 16U) glyph = ascii_1608[idx];
        else if (font_size == 24U) glyph = ascii_2412[idx];
        else                       glyph = ascii_3216[idx];

        uint16_t x_off = (uint16_t)(ci * gw);
        for (uint8_t r = 0; r < font_size; r++) {
            const uint8_t *row_ptr = glyph + (size_t)r * row_bytes;
            uint16_t *dst = &s_dma_px_buf[(uint32_t)r * total_w + x_off];
            for (uint8_t c = 0; c < gw; c++) {
                uint8_t bit = (row_ptr[c >> 3] >> (c & 7U)) & 1U;
                dst[c] = bit ? fg : bg;
            }
        }
    }

    bsp_st7789_draw_bitmap_sync(dev->bsp, x, y, x + total_w, y + font_size, s_dma_px_buf);
}

static void draw_single_utf8_cn(st7789_t *dev, uint16_t x, uint16_t y, const char *s,
                                uint16_t fg, uint16_t bg, uint8_t font_size, bool overlay)
{
    if (font_size == 12U) {
        for (size_t k = 0; k < sizeof(tfont12) / sizeof(tfont12[0]); k++) {
            if (memcmp(tfont12[k].Index, s, 3) == 0) {
                render_glyph_bitmap(dev, x, y, 12U, 12U, tfont12[k].Msk, 24U, fg, bg, overlay);
                return;
            }
        }
    } else if (font_size == 16U) {
        for (size_t k = 0; k < sizeof(tfont16) / sizeof(tfont16[0]); k++) {
            if (memcmp(tfont16[k].Index, s, 3) == 0) {
                render_glyph_bitmap(dev, x, y, 16U, 16U, tfont16[k].Msk, 32U, fg, bg, overlay);
                return;
            }
        }
    } else if (font_size == 24U) {
        for (size_t k = 0; k < sizeof(tfont24) / sizeof(tfont24[0]); k++) {
            if (memcmp(tfont24[k].Index, s, 3) == 0) {
                render_glyph_bitmap(dev, x, y, 24U, 24U, tfont24[k].Msk, 72U, fg, bg, overlay);
                return;
            }
        }
    } else if (font_size == 32U) {
        for (size_t k = 0; k < sizeof(tfont32) / sizeof(tfont32[0]); k++) {
            if (memcmp(tfont32[k].Index, s, 3) == 0) {
                render_glyph_bitmap(dev, x, y, 32U, 32U, tfont32[k].Msk, 128U, fg, bg, overlay);
                return;
            }
        }
    }
}

void st7789_draw_text_utf8(st7789_t *dev, uint16_t x, uint16_t y, const char *utf8_str,
                           uint16_t fg, uint16_t bg, uint8_t font_size, bool overlay)
{
    while (utf8_str && *utf8_str != '\0') {
        if ((uint8_t)*utf8_str < 0x80U) {
            st7789_draw_char(dev, x, y, *utf8_str, fg, bg, font_size, overlay);
            x = (uint16_t)(x + font_size / 2U);
            utf8_str += 1;
        } else {
            draw_single_utf8_cn(dev, x, y, utf8_str, fg, bg, font_size, overlay);
            x = (uint16_t)(x + font_size);
            utf8_str += 3;
        }
    }
}
