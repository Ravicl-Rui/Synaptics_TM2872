/**
 * @file board_config.h
 * @brief ESP32-S3 掌机板级硬件资源唯一入口（接新板或改线前先核对本文与 docs/RESOURCE_MAP.md）
 *
 * 引脚约束：
 * 1. 严禁占用启动 Strapping 脚：GPIO 0, 3, 45, 46
 * 2. 严禁占用原生 USB 调试/烧录脚：GPIO 19 (D-), GPIO 20 (D+)
 * 3. 严禁占用 Flash 及 Quad/Octal PSRAM 脚：GPIO 26 ~ 37（同时兼容 N8R2 与 N16R8）
 * 4. 严禁占用 UART0 默认控制台脚：GPIO 43 (TX), GPIO 44 (RX)
 */

#ifndef BOARD_CONFIG_H
#define BOARD_CONFIG_H

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"

/* ==========================================================================
 * 1. Synaptics TM2872 (S3203B) 触摸板硬件资源（由 touch_task 独占）
 *    模块测试点（用户更正）：T20=VCC(3.3V)，T9=SDA，T10=SCL，T11=INT；GND=T23（用户确认）
 * ========================================================================== */
#define BOARD_TP_I2C_PORT               I2C_NUM_0
#define BOARD_TP_SDA_GPIO               GPIO_NUM_4      /* 绿线 T9 (SDA) */
#define BOARD_TP_SCL_GPIO               GPIO_NUM_5      /* 黄线 T10 (SCL) */
#define BOARD_TP_INT_GPIO               GPIO_NUM_NC     /* 预留 GPIO_NUM_6，当前 4 线飞线轮询 */

#define BOARD_TP_I2C_FREQ_HZ            400000U         /* 快滑对比测试：首选 400kHz，初始化失败时回退 100kHz；建议外部 4.7kΩ 上拉 */
#define BOARD_TP_I2C_FALLBACK_FREQ_HZ   100000U         /* 兜底速率 */
#define BOARD_TP_I2C_TIMEOUT_MS         40U             /* 必须 >= 20ms (100Hz Tick 下 <10ms 会被整除为 0 Tick!) */
#define BOARD_TP_I2C_INTERNAL_PULLUP    1               /* 启用内部弱上拉（建议外部并 4.7kΩ 至 3.3V） */
#define BOARD_TP_ALLOW_PIN_SWAP         1               /* 默认线序无应答时尝试对调 SDA/SCL 探测 */

/* ==========================================================================
 * 2. 2.4寸 ST7789 IPS 屏幕 (AESL0240TC_IPS / RH24099) 资源（由 display_task 独占）
 *    H1 8P 排针：1=GND, 2=3V3(禁5V), 3=SCLK, 4=MOSI, 5=RST, 6=DC, 7=CS, 8=BLK
 *    绑定 ESP32-S3 FSPI (SPI2) 原生 IOMUX 引脚 (GPIO 10/11/12)
 * ========================================================================== */
#define BOARD_LCD_SPI_HOST              SPI2_HOST
#define BOARD_LCD_SCLK_GPIO             GPIO_NUM_12     /* H1-3: 原生 FSPICLK */
#define BOARD_LCD_MOSI_GPIO             GPIO_NUM_11     /* H1-4: 原生 FSPID (单向写) */
#define BOARD_LCD_RST_GPIO              GPIO_NUM_14     /* H1-5: 硬件复位，低有效 */
#define BOARD_LCD_DC_GPIO               GPIO_NUM_13     /* H1-6: 数据/指令选择 */
#define BOARD_LCD_CS_GPIO               GPIO_NUM_10     /* H1-7: 原生 FSPICS0 */
#define BOARD_LCD_BLK_GPIO              GPIO_NUM_9      /* H1-8: N-MOS SI2302A 栅极，高有效 */

#define BOARD_LCD_H_RES                 240U
#define BOARD_LCD_V_RES                 320U
#define BOARD_LCD_INVERT_COLOR          0               /* 临时蓝色测试屏设为 0；新打板 2.4寸 IPS 屏到货后改为 1 */
#define BOARD_LCD_SPI_CLOCK_HZ          (40U * 1000U * 1000U)
#define BOARD_LCD_TRANS_QUEUE_DEPTH     10U
#define BOARD_LCD_DMA_CHUNK_LINES       32U             /* 每次 DMA 分块缓冲行数 (最大边 320*32*2 = 20480B) */

/* 背光 LEDC PWM：20kHz 超声频消除电感/电容啸叫，10-bit 占空比 */
#define BOARD_LCD_LEDC_MODE             LEDC_LOW_SPEED_MODE
#define BOARD_LCD_LEDC_TIMER            LEDC_TIMER_0
#define BOARD_LCD_LEDC_CHANNEL          LEDC_CHANNEL_0
#define BOARD_LCD_LEDC_DUTY_RES         LEDC_TIMER_10_BIT
#define BOARD_LCD_LEDC_FREQ_HZ          20000U
#define BOARD_LCD_DEFAULT_BRIGHTNESS    85U             /* 开机默认亮度 (0~100%) */

/* ==========================================================================
 * 3. 预留外设引脚登记（当前未启用，禁止其他新模块抢占）
 * ========================================================================== */
#define BOARD_AUDIO_I2S_BCLK_GPIO       GPIO_NUM_15
#define BOARD_AUDIO_I2S_WS_GPIO         GPIO_NUM_16
#define BOARD_AUDIO_I2S_DOUT_GPIO       GPIO_NUM_17

#define BOARD_KEY_UP_GPIO               GPIO_NUM_1
#define BOARD_KEY_DOWN_GPIO             GPIO_NUM_2
#define BOARD_KEY_LEFT_GPIO             GPIO_NUM_7
#define BOARD_KEY_RIGHT_GPIO            GPIO_NUM_8
#define BOARD_KEY_A_GPIO                GPIO_NUM_18
#define BOARD_KEY_B_GPIO                GPIO_NUM_21
#define BOARD_KEY_START_GPIO            GPIO_NUM_47
#define BOARD_KEY_SELECT_GPIO           GPIO_NUM_48

#endif /* BOARD_CONFIG_H */
