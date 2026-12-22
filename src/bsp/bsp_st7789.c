/**
 * @file bsp_st7789.c
 * @brief ESP32-S3 ST7789 官方 esp_lcd SPI2+GDMA 与 LEDC PWM 硬件适配实现
 */

#include "bsp/bsp_st7789.h"
#include "config/board_config.h"

#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "BSP_ST7789";

static bool IRAM_ATTR on_color_trans_done_isr(esp_lcd_panel_io_handle_t panel_io,
                                              esp_lcd_panel_io_event_data_t *edata,
                                              void *user_ctx)
{
    (void)panel_io;
    (void)edata;
    bsp_st7789_t *port = (bsp_st7789_t *)user_ctx;
    BaseType_t high_task_wakeup = pdFALSE;
    if (port && port->dma_done_sem) {
        xSemaphoreGiveFromISR(port->dma_done_sem, &high_task_wakeup);
    }
    return (high_task_wakeup == pdTRUE);
}

static esp_err_t bsp_backlight_pwm_init(void)
{
    ledc_timer_config_t timer_cfg = {
        .speed_mode      = BOARD_LCD_LEDC_MODE,
        .duty_resolution = BOARD_LCD_LEDC_DUTY_RES,
        .timer_num       = BOARD_LCD_LEDC_TIMER,
        .freq_hz         = BOARD_LCD_LEDC_FREQ_HZ,
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer_cfg), TAG, "LEDC timer config failed");

    ledc_channel_config_t ch_cfg = {
        .gpio_num   = BOARD_LCD_BLK_GPIO,
        .speed_mode = BOARD_LCD_LEDC_MODE,
        .channel    = BOARD_LCD_LEDC_CHANNEL,
        .intr_type  = LEDC_INTR_DISABLE,
        .timer_sel  = BOARD_LCD_LEDC_TIMER,
        .duty       = 0,
        .hpoint     = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ch_cfg), TAG, "LEDC channel config failed");
    return ESP_OK;
}

esp_err_t bsp_st7789_init(bsp_st7789_t *port)
{
    ESP_RETURN_ON_FALSE(port != NULL, ESP_ERR_INVALID_ARG, TAG, "port is NULL");
    if (port->initialized) {
        return ESP_OK;
    }

    port->dma_done_sem = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(port->dma_done_sem != NULL, ESP_ERR_NO_MEM, TAG, "create dma sem failed");

    ESP_RETURN_ON_ERROR(bsp_backlight_pwm_init(), TAG, "backlight init failed");

    spi_bus_config_t bus_cfg = {
        .sclk_io_num     = BOARD_LCD_SCLK_GPIO,
        .mosi_io_num     = BOARD_LCD_MOSI_GPIO,
        .miso_io_num     = -1,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = (int)(BOARD_LCD_V_RES * BOARD_LCD_DMA_CHUNK_LINES * sizeof(uint16_t)),
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(BOARD_LCD_SPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO),
                        TAG, "SPI2 bus init failed");

    esp_lcd_panel_io_spi_config_t io_cfg = {
        .dc_gpio_num         = BOARD_LCD_DC_GPIO,
        .cs_gpio_num         = BOARD_LCD_CS_GPIO,
        .pclk_hz             = BOARD_LCD_SPI_CLOCK_HZ,
        .lcd_cmd_bits        = 8,
        .lcd_param_bits      = 8,
        .spi_mode            = 0,
        .trans_queue_depth   = BOARD_LCD_TRANS_QUEUE_DEPTH,
        .on_color_trans_done = on_color_trans_done_isr,
        .user_ctx            = port,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)BOARD_LCD_SPI_HOST,
                                                 &io_cfg, &port->io_handle),
                        TAG, "new panel io spi failed");

    /* 利用官方 esp_lcd_panel_st7789 硬件小端特性 (RAMCTRL 0xB0 bit3 = 1)，
     * 让 ESP32-S3 小端 uint16_t RGB565 直接 DMA 推屏，零 CPU 字节序翻转开销！ */
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = BOARD_LCD_RST_GPIO,
        .rgb_ele_order  = LCD_RGB_ELEMENT_ORDER_RGB,
        .data_endian    = LCD_RGB_DATA_ENDIAN_LITTLE,
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(port->io_handle, &panel_cfg, &port->panel_handle),
                        TAG, "new st7789 panel failed");

    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(port->panel_handle), TAG, "panel reset failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(port->panel_handle), TAG, "panel init failed");

    port->initialized = true;
    ESP_LOGI(TAG, "esp_lcd ST7789 SPI2+GDMA ready (%u MHz, HW Little-Endian RGB565)",
             (unsigned)(BOARD_LCD_SPI_CLOCK_HZ / 1000000U));
    return ESP_OK;
}

esp_err_t bsp_st7789_tx_param(bsp_st7789_t *port, int lcd_cmd, const void *param, size_t param_size)
{
    ESP_RETURN_ON_FALSE(port && port->initialized, ESP_ERR_INVALID_STATE, TAG, "not initialized");
    return esp_lcd_panel_io_tx_param(port->io_handle, lcd_cmd, param, param_size);
}

esp_err_t bsp_st7789_draw_bitmap_sync(bsp_st7789_t *port,
                                      int x_start, int y_start,
                                      int x_end, int y_end,
                                      const void *color_data)
{
    ESP_RETURN_ON_FALSE(port && port->initialized, ESP_ERR_INVALID_STATE, TAG, "not initialized");
    /* 发起前清空残余信号量 */
    xSemaphoreTake(port->dma_done_sem, 0);

    esp_err_t err = esp_lcd_panel_draw_bitmap(port->panel_handle,
                                              x_start, y_start, x_end, y_end,
                                              color_data);
    if (err != ESP_OK) {
        return err;
    }

    if (xSemaphoreTake(port->dma_done_sem, pdMS_TO_TICKS(200)) != pdTRUE) {
        ESP_LOGE(TAG, "DMA transfer timeout!");
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t bsp_st7789_set_orientation(bsp_st7789_t *port, bool swap_xy, bool mirror_x, bool mirror_y)
{
    ESP_RETURN_ON_FALSE(port && port->initialized, ESP_ERR_INVALID_STATE, TAG, "not initialized");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_swap_xy(port->panel_handle, swap_xy), TAG, "swap_xy failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(port->panel_handle, mirror_x, mirror_y), TAG, "mirror failed");
    return ESP_OK;
}

esp_err_t bsp_st7789_set_backlight(bsp_st7789_t *port, uint8_t percent)
{
    ESP_RETURN_ON_FALSE(port && port->initialized, ESP_ERR_INVALID_STATE, TAG, "not initialized");
    if (percent > 100U) {
        percent = 100U;
    }
    uint32_t max_duty = (1U << BOARD_LCD_LEDC_DUTY_RES) - 1U;
    uint32_t duty = (max_duty * percent) / 100U;
    ESP_RETURN_ON_ERROR(ledc_set_duty(BOARD_LCD_LEDC_MODE, BOARD_LCD_LEDC_CHANNEL, duty), TAG, "set duty failed");
    return ledc_update_duty(BOARD_LCD_LEDC_MODE, BOARD_LCD_LEDC_CHANNEL);
}
