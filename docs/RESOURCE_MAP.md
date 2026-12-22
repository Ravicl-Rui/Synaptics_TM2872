# 硬件与 RTOS 资源登记表

## 1. 芯片与系统资源

| 资源 | 当前用途与配置 | 所有者 | 接入限制 |
| :--- | :--- | :--- | :--- |
| 主控芯片 | ESP32-S3（双核 Xtensa LX7），ESP-IDF v5.5.4 | 系统内核 | 保持 `GPIO 26~37` 空闲以兼容 Quad/Octal PSRAM |
| 系统节拍 / 高精度计时 | FreeRTOS Tick + `esp_timer` 64位微秒计时器 | FreeRTOS / `bsp_board` | 任务周期等待用 `vTaskDelayUntil` |
| USB / UART0 控制台 | `GPIO 19/20` (USB) / `GPIO 43/44` (UART0) | `ESP_LOGx` | 严禁新外设复用 |
| `I2C_NUM_0` | `SDA=GPIO4` (`T9`), `SCL=GPIO5` (`T10`), 首选 400kHz，初始化失败回退 100kHz | `app_touch` (`bsp_tm2872`) | 单任务独占；超时上限 40ms；外部建议 4.7kΩ 上拉至 3.3V；快滑对比测试待实测 |
| `GPIO6` / INT_N | 触摸板数据就绪输入预留；本快照宏为GPIO_NUM_NC | 待启用 | 实际INT焊点与电平需核实 |
| `SPI2_HOST` + GDMA | `SCLK=12`, `MOSI=11`, `CS=10`, `DC=13`, `RST=14`, 40MHz | `app_disp` (`bsp_st7789`) | 原生 FSPI IOMUX 脚；纯 3.3V，严禁接 5V |
| `LEDC_TIMER_0` / `CH0` | `BLK=GPIO9`, 20kHz, 10-bit PWM（高有效驱动 `SI2302A`） | `app_disp` (`bsp_st7789`) | 清黑显存后再开启默认 85% 占空比 |
| 预留 I2S 音频 | `BCLK=15`, `WS=16`, `DOUT=17` | 待分配 | 已在 `board_config.h` 占位 |
| 预留实体按键 (8键) | `GPIO 1, 2, 7, 8, 18, 21, 47, 48` | 待分配 | 避开全部 Strapping 与 PSRAM 引脚 |


## 2. 外接硬件模块登记

| 模块型号 | 供电与电平 | 接口与地址 | 协议实现 | 断线重连与验收状态 |
| :--- | :--- | :--- | :--- | :--- |
| Synaptics `TM2872` (`S3203B`) | `3.3V` (`T20`), `GND` (`T23`) | `I2C0`，7位地址 `0x20` 或 `0x2C` | `drivers/tm2872`：自动探测 `RMI4-I2C` -> `HID-RMI4 (0x0F)` -> `I2C-HID` | 离线每 2000ms 限速重连；支持 SDA/SCL 反接探测；基础采集已有实物反馈；当前快照轮询，高速INT版本待合入 |
| 2.4寸 TFT `AESL0240TC_IPS` (`RH24099`) | `3.3V` (`H1-2`), `GND` (`H1-1`) | `SPI2` 单向写，240×320 RGB565 | `bsp_st7789` (`esp_lcd` 硬件小端 `0xB0`) + `drivers/st7789` | 蓝色8P测试屏已有显示反馈；正式2.4寸IPS转接板待验收 |

## 3. FreeRTOS 任务与同步对象

| 对象名称 | 核心 / 优先级 | 周期或等待 | 栈大小 (Bytes) | 职责说明 |
| :--- | :--- | :--- | :--- | :--- |
| `app_touch` | Core 0 / Prio 5 | 10ms (`vTaskDelayUntil`) | 4096 | 独占 I2C0 扫描、协议初始化、目标 100Hz 采样与故障限速重连 |
| `app_ctrl` | Core 0 / Prio 4 | 事件驱动，最长阻塞至 2000ms 诊断点 | 4096 | `app_state_t` 唯一写入者，处理样本与切页并覆盖发布快照 |
| `app_disp` | Core 1 / Prio 3 | 10ms (`vTaskDelayUntil`) | 6144 | 独占 SPI2+GDMA 与 LEDC（DMA缓冲20480B），三页面渲染；贪吃蛇额外使用4400B条带缓冲及1144B上一逻辑帧蛇身，动画检查间隔至少20ms |
| `s_event_queue` | 跨任务队列 | 深度 16，`sizeof(app_event_t)` | 内核堆 | 按值传递触控样本与切页请求，满队计入 `queue_drop_count` |
| `s_snapshot_queue` | 单元素覆盖队列 | 深度 1，`sizeof(app_state_t)` | 内核堆 | `xQueueOverwrite` 发布完整快照，`xQueuePeek` 多消费者无损读取 |
| `dma_done_sem` | 二值信号量 | 最长等待 200ms | 内核堆 | `on_color_trans_done_isr` 同步 GDMA 行缓冲复用安全 |
