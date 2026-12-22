/**
 * @file main.c
 * @brief ESP32-S3 掌机应用入口：仅负责板级诊断与启动常驻 RTOS 任务管道
 *        业务逻辑位于 src/app，设备协议位于 src/drivers，外设硬件适配位于 src/bsp。
 */

#include "bsp/bsp_board.h"
#include "app/app_tasks.h"
#include "esp_system.h"
#include "esp_log.h"

static const char *TAG = "MAIN";

void app_main(void)
{
    bsp_board_init();

    if (!app_tasks_init()) {
        ESP_LOGE(TAG, "app_tasks_init failed, halting!");
        esp_restart();
    }
    /* ESP-IDF 中 FreeRTOS 调度器已在启动阶段运行，app_main 返回后主引导任务自动安全回收 */
}
