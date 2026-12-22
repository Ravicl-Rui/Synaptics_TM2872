/**
 * @file tm2872.h
 * @brief Synaptics TM2872 (S3203B) 协议层驱动（纯 C 平台无关实现，硬件适配见 bsp/bsp_tm2872.h）
 *
 * 参考规范与开源实现：
 * 1. Linux Kernel drivers/input/rmi4/rmi_i2c.c (原生 RMI4 Page Select 0xFF 传输)
 * 2. VoodooRMI / Linux hid-rmi.c (Synaptics 0x06CB HID-over-I2C 切换 RMI 模式 Feature 0x0F)
 * 3. VoodooRMI RMIBusPDT / F01 / F11 / F12 / F30 (PDT 扫描、F12 寄存器描述符、F30 微动按键)
 * 4. Microsoft HID-over-I2C v1.0 规范 (通用 I2C-HID 兜底解析)
 */

#ifndef DRIVERS_TM2872_H
#define DRIVERS_TM2872_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TM2872_MAX_FINGERS          5U
#define TM2872_VENDOR_SYNAPTICS     0x06CBU

typedef enum {
    TM2872_OK            = 0,
    TM2872_NO_NEW_DATA   = 1,
    TM2872_ERR_ARG       = -1,
    TM2872_ERR_BUS       = -2,
    TM2872_ERR_ID        = -3,
    TM2872_ERR_NOT_READY = -4,
} tm2872_status_t;

typedef enum {
    TM2872_XPORT_NONE = 0,
    TM2872_XPORT_RMI4_DIRECT,       /*!< 原生 I2C RMI4 (如 0x20 / 0x2C 直接暴露 Page 0) */
    TM2872_XPORT_HID_RMI4,          /*!< HID-over-I2C 封装 RMI4 (0x06CB 经 Feature 0x0F 解锁) */
    TM2872_XPORT_I2C_HID_GENERIC,   /*!< 通用标准 I2C-HID 鼠标/触控板报告 */
} tm2872_xport_t;

typedef struct {
    void *ctx;
    tm2872_status_t (*write)(void *ctx, const uint8_t *tx, size_t tx_len);
    tm2872_status_t (*read)(void *ctx, uint8_t *rx, size_t rx_len);
    tm2872_status_t (*write_read)(void *ctx,
                                  const uint8_t *tx, size_t tx_len,
                                  uint8_t *rx, size_t rx_len);
    void (*delay_us)(void *ctx, uint32_t us);
    void (*sleep_ms)(void *ctx, uint32_t ms);
} tm2872_bus_t;

typedef struct {
    bool     valid;
    uint16_t x;
    uint16_t y;
    uint8_t  z;
    uint8_t  wx;
    uint8_t  wy;
} tm2872_finger_t;

typedef struct {
    uint8_t         touch_count;
    tm2872_finger_t fingers[TM2872_MAX_FINGERS];
    int16_t         rel_dx;
    int16_t         rel_dy;
    bool            sw1_pressed;
} tm2872_sample_t;

/* RMI4 功能描述符 (16位虚地址 = page << 8 | offset) */
typedef struct {
    bool     present;
    uint8_t  fn_num;
    uint16_t qry_addr;
    uint16_t cmd_addr;
    uint16_t ctrl_addr;
    uint16_t data_addr;
    uint8_t  irq_bits;
    uint8_t  irq_offset_byte;
    uint8_t  irq_mask;
    uint8_t  version;
} tm2872_rmi_fn_t;

/* I2C-HID 30字节硬件描述符 */
typedef struct __attribute__((packed)) {
    uint16_t wHIDDescLength;
    uint16_t bcdVersion;
    uint16_t wReportDescLength;
    uint16_t wReportDescRegister;
    uint16_t wInputRegister;
    uint16_t wMaxInputLength;
    uint16_t wOutputRegister;
    uint16_t wMaxOutputLength;
    uint16_t wCommandRegister;
    uint16_t wDataRegister;
    uint16_t wVendorID;
    uint16_t wProductID;
    uint16_t wVersionID;
    uint32_t reserved;
} tm2872_hid_desc_t;

typedef struct {
    tm2872_bus_t        bus;
    tm2872_xport_t      xport;
    bool                ready;
    int16_t             cur_page;

    /* 设备标识与传感器物理范围 */
    char                product_id[16];
    uint16_t            vendor_id;
    uint16_t            product_code;
    uint16_t            max_x;
    uint16_t            max_y;

    /* HID-over-I2C 描述符缓存 */
    uint16_t            hid_desc_reg;
    tm2872_hid_desc_t   hdesc;

    /* RMI4 核心功能表与 PDT 顺序表 (用于 0x0C Attention 按位顺序解包) */
    uint8_t             irq_reg_count;
    uint8_t             pdt_count;
    tm2872_rmi_fn_t     pdt_list[12];
    tm2872_rmi_fn_t     f01;
    tm2872_rmi_fn_t     f11;
    tm2872_rmi_fn_t     f12;
    tm2872_rmi_fn_t     f30;

    /* F11 / F12 / F30 解析参数 */
    uint8_t             f11_fingers;
    uint8_t             f11_attn_size;
    bool                f11_has_rel;
    uint8_t             f12_fingers;
    uint8_t             f12_data1_offset;
    uint8_t             f12_pkt_size;
    uint8_t             f30_reg_count;
    uint8_t             f30_idle_raw;
    uint8_t             hid_poll_div;
    uint8_t             no_attn_streak;
    bool                attn_stream_seen;

    /* 上一帧状态用于计算相对位移（支持多指槽位平滑切换） */
    bool                prev_valid;
    uint8_t             prev_slot;
    uint16_t            prev_x;
    uint16_t            prev_y;
    tm2872_sample_t     last_sample;
} tm2872_t;

/**
 * @brief 探测传输模式（Direct RMI4 -> HID-RMI4 -> Generic I2C-HID）并初始化 S3203B 寄存器
 */
tm2872_status_t tm2872_init(tm2872_t *dev, const tm2872_bus_t *bus);

/**
 * @brief 读取一帧触控样本与微动按键 SW1 状态
 * @return TM2872_OK 有有效读取；TM2872_NO_NEW_DATA 空闲无新包（out_sample 保持上一状态）；负数表示总线故障
 */
tm2872_status_t tm2872_read_sample(tm2872_t *dev, tm2872_sample_t *out_sample);

/**
 * @brief 从所有有效触点槽位中选取主触控点（避免第 0 槽释放而其他槽仍有效时假归零）
 */
bool tm2872_get_primary_finger(const tm2872_sample_t *sample,
                               tm2872_finger_t *out_finger,
                               uint8_t *out_slot);

/**
 * @brief 将主触控点坐标按传感器量程线性映射到屏幕像素坐标
 */
bool tm2872_map_to_screen(const tm2872_t *dev, const tm2872_sample_t *sample,
                          uint16_t screen_w, uint16_t screen_h,
                          uint16_t *out_x, uint16_t *out_y);

/**
 * @brief 返回传输协议可读字符串（纯函数，不访问硬件）
 */
const char *tm2872_xport_name(tm2872_xport_t xport);

#ifdef __cplusplus
}
#endif

#endif /* DRIVERS_TM2872_H */
