/**
 * @file bsp_board.c
 * @brief 板级基础初始化与硬件信息打印
 */

#include "bsp/bsp_board.h"
#include "config/board_config.h"

#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "BSP_BOARD";

void bsp_board_init(void)
{
    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);

    size_t free_sram  = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t free_dma   = heap_caps_get_free_size(MALLOC_CAP_DMA);
    size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);

    ESP_LOGI(TAG, "==========================================================");
    ESP_LOGI(TAG, "  ESP32-S3 Handheld Console | Cores=%u Rev=v%d.%d",
             chip_info.cores, chip_info.revision / 100, chip_info.revision % 100);
    ESP_LOGI(TAG, "  Heap Free: Internal=%u B | DMA=%u B | PSRAM=%u B",
             (unsigned)free_sram, (unsigned)free_dma, (unsigned)free_psram);
    ESP_LOGI(TAG, "  [TM2872 I2C0] SDA=GPIO%d(T9) SCL=GPIO%d(T10) @ %u Hz",
             BOARD_TP_SDA_GPIO, BOARD_TP_SCL_GPIO, BOARD_TP_I2C_FREQ_HZ);
    ESP_LOGI(TAG, "  [ST7789 SPI2] SCLK=%d MOSI=%d CS=%d DC=%d RST=%d BLK=%d",
             BOARD_LCD_SCLK_GPIO, BOARD_LCD_MOSI_GPIO, BOARD_LCD_CS_GPIO,
             BOARD_LCD_DC_GPIO, BOARD_LCD_RST_GPIO, BOARD_LCD_BLK_GPIO);
    ESP_LOGI(TAG, "==========================================================");
}

uint32_t bsp_board_millis(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}
