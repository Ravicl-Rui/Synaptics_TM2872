# ESP32-S3 自制掌机工程开发规范

本工程目录与软件分层对标 `GD32_RTOS_STLink_Examples_II` 模板规范，适配 ESP-IDF v5.5.x 与双核 ESP32-S3。修改前先阅读 `docs/RESOURCE_MAP.md`、`docs/APPLICATION_FLOW.md`、`inc/config/board_config.h` 和 `inc/config/app_config.h`。

## 工程结构

- `main/main.c`：仅负责调用 `bsp_board_init()` 与 `app_tasks_init()`，不堆放驱动轮询或业务逻辑。
- `main/CMakeLists.txt`：显式白名单维护参与编译的 `.c` 源文件，禁止通配递归把参考目录、备份或测试文件编入固件。
- `inc/config/`：板级引脚/外设唯一入口（`board_config.h`）与 RTOS 周期/栈深/优先级配置（`app_config.h`）。
- `src/bsp/` 与 `inc/bsp/`：ESP-IDF 硬件外设适配（`i2c_master`、`esp_lcd` SPI+GDMA、`ledc`、`esp_timer`），按 `bsp_<module>.c/.h` 命名。
- `src/drivers/` 与 `inc/drivers/`：与 MCU 寄存器解耦的模块协议与图形算法，使用 `<module>_` 前缀（如 `tm2872_*`、`st7789_*`）。
- `src/app/` 与 `inc/app/`：采集任务、纯 C 单所有者状态机（`app_state.c`）与单元素快照渲染任务。
- `docs/`：硬件/RTOS 资源登记表（`RESOURCE_MAP.md`）与事件流说明（`APPLICATION_FLOW.md`）。

## 关键约束

1. **引脚禁区**：严禁分配 Strapping 脚（`GPIO 0/3/45/46`）、USB（`GPIO 19/20`）、SPI Flash/PSRAM（`GPIO 26~37`）与 UART0（`GPIO 43/44`）。
2. **单所有者总线**：`I2C_NUM_0` 由 `app_touch` 任务独占；`SPI2_HOST` 与 `LEDC_CHANNEL_0` 由 `app_disp` 任务独占；`app_state_t` 由 `app_ctrl` 任务独占写入。
3. **不伪造硬件成功**：未应答或协议不匹配必须返回负错误码并进入 `OFFLINE/ERROR` 限速重连，禁止返回伪成功；编译通过不等同于实物验收通过。
4. **ISR 与 DMA 边界**：`esp_lcd` 颜色传输完成回调（`IRAM_ATTR`）仅释放二值信号量 `xSemaphoreGiveFromISR`，不打印日志、不做耗时计算；复用静态 DMA 行缓冲前必须等待信号量完成。
