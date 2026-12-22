/**
 * @file tm2872.c
 * @brief Synaptics TM2872 (S3203B) 协议层实现（Direct RMI4 + HID-RMI4 + Generic I2C-HID）
 */

#include "drivers/tm2872.h"

#include <stdio.h>
#include <string.h>

/* RMI4 常量 (参考 rmi_i2c.c / RMIBusPDT.cpp) */
#define RMI_PAGE_SELECT_REG             0xFFU
#define RMI_PDT_START                   0xE9U
#define RMI_PDT_STOP                    0x05U
#define RMI_PDT_ENTRY_SIZE              6U
#define RMI_PAGE(addr)                  ((uint8_t)(((addr) >> 8) & 0xFFU))
#define RMI_OFFSET(addr)                ((uint8_t)((addr) & 0xFFU))

/* HID-RMI 报表 ID (参考 VoodooRMI RMII2C.hpp / Linux hid-rmi.c) */
#define RMI_MOUSE_REPORT_ID             0x01U
#define RMI_WRITE_REPORT_ID             0x09U
#define RMI_READ_ADDR_REPORT_ID         0x0AU
#define RMI_READ_DATA_REPORT_ID         0x0BU
#define RMI_ATTN_REPORT_ID              0x0CU
#define RMI_SET_RMI_MODE_REPORT_ID      0x0FU

#define RMI_MODE_ATTN_REPORTS           0x01U
#define RMI_MODE_NO_PACKED_ATTN         0x02U

/* ==========================================================================
 * 统一 RMI4 16位虚地址读写传输层（透明支持 Direct I2C 与 HID-RMI 封装）
 * ========================================================================== */

/* 前向声明：供 rmi_read_block 在跨过 0x0C 异步包时顺带解析触控数据 */
static void parse_hid_rmi_attn_packet(tm2872_t *dev, const uint8_t *rx, uint16_t pkt_len, tm2872_sample_t *sample);

static tm2872_status_t rmi_set_page(tm2872_t *dev, uint8_t page)
{
    if (dev->cur_page == (int16_t)page) {
        return TM2872_OK;
    }

    tm2872_status_t st = TM2872_ERR_BUS;
    if (dev->xport == TM2872_XPORT_RMI4_DIRECT) {
        uint8_t tx[2] = { RMI_PAGE_SELECT_REG, page };
        st = dev->bus.write(dev->bus.ctx, tx, sizeof(tx));
    } else if (dev->xport == TM2872_XPORT_HID_RMI4) {
        /* 参考 Linux hid-rmi.c:126-130 & 295-299：
         * RMI_WRITE_REPORT_ID (0x09) 载荷格式：[0x09, len=1, addr_lo=0xFF, addr_hi=0x00, page] */
        uint8_t report[9] = {
            (uint8_t)(dev->hdesc.wOutputRegister & 0xFFU),
            (uint8_t)(dev->hdesc.wOutputRegister >> 8),
            0x07U, 0x00U,
            RMI_WRITE_REPORT_ID,
            0x01U,
            RMI_PAGE_SELECT_REG,
            0x00U,
            page
        };
        st = dev->bus.write(dev->bus.ctx, report, sizeof(report));
    }

    if (st == TM2872_OK) {
        dev->cur_page = (int16_t)page;
    }
    return st;
}

static tm2872_status_t rmi_read_block(tm2872_t *dev, uint16_t rmi_addr, uint8_t *buf, size_t len)
{
    if (!dev || !buf || len == 0 || len > 56) {
        return TM2872_ERR_ARG;
    }

    tm2872_status_t st = rmi_set_page(dev, RMI_PAGE(rmi_addr));
    if (st != TM2872_OK) {
        return st;
    }

    if (dev->xport == TM2872_XPORT_RMI4_DIRECT) {
        uint8_t reg = RMI_OFFSET(rmi_addr);
        return dev->bus.write_read(dev->bus.ctx, &reg, 1, buf, len);
    }

    if (dev->xport == TM2872_XPORT_HID_RMI4) {
        /* 参考 Linux hid-rmi.c:208-261：支持多包 0x0B 分片拼接，并使用 128B 接收缓冲避免截断 */
        uint8_t req[10] = {
            (uint8_t)(dev->hdesc.wOutputRegister & 0xFFU),
            (uint8_t)(dev->hdesc.wOutputRegister >> 8),
            0x08U, 0x00U,
            RMI_READ_ADDR_REPORT_ID,
            0x00U,
            (uint8_t)(rmi_addr & 0xFFU),
            (uint8_t)(rmi_addr >> 8),
            (uint8_t)(len & 0xFFU),
            (uint8_t)(len >> 8)
        };
        size_t rx_max = dev->hdesc.wMaxInputLength;
        if (rx_max < len + 4U) rx_max = len + 4U;
        if (rx_max > 128U)     rx_max = 128U;

        st = dev->bus.write(dev->bus.ctx, req, sizeof(req));
        if (st != TM2872_OK) {
            return st;
        }

        /* 给 S3203B 内部固件预留 800us 准备 0x0B 报表 */
        dev->bus.delay_us(dev->bus.ctx, 800U);

        size_t bytes_read = 0;
        int attn_drained = 0;
        for (int attempt = 0; attempt < 8 && bytes_read < len; ) {
            uint8_t rx[128] = {0};
            st = dev->bus.read(dev->bus.ctx, rx, rx_max);
            if (st == TM2872_OK) {
                uint16_t pkt_len = (uint16_t)(rx[0] | (rx[1] << 8));
                if (pkt_len >= 4U && pkt_len <= rx_max && pkt_len != 0xFFFFU) {
                    if (rx[2] == RMI_ATTN_REPORT_ID && dev->ready) {
                        /* 发现从机主动推送 0x0C 流：立即解锁纯 0x0C 流模式，且排空不占用 0x0B 重试预算 */
                        dev->attn_stream_seen = true;
                        parse_hid_rmi_attn_packet(dev, rx, pkt_len, &dev->last_sample);
                        if (++attn_drained < 8) {
                            dev->bus.delay_us(dev->bus.ctx, 300U);
                            continue;
                        }
                    } else if (rx[2] == RMI_READ_DATA_REPORT_ID && pkt_len > 4U) {
                        size_t avail = (size_t)pkt_len - 4U;
                        size_t chunk = (rx[3] > 0U && (size_t)rx[3] <= avail) ? (size_t)rx[3] : avail;
                        if (chunk > len - bytes_read) {
                            chunk = len - bytes_read;
                        }
                        if (chunk > 0U) {
                            memcpy(buf + bytes_read, &rx[4], chunk);
                            bytes_read += chunk;
                            if (bytes_read < len) {
                                dev->bus.delay_us(dev->bus.ctx, 500U);
                            }
                            continue;
                        }
                    }
                }
            }
            /* 前 4 次用 1.2ms 短延时保证运行期高速响应；后 4 次用 sleep_ms 保证上电初始化大余量 */
            if (attempt < 4) {
                dev->bus.delay_us(dev->bus.ctx, 1200U);
            } else {
                dev->bus.sleep_ms(dev->bus.ctx, 10U);
            }
            attempt++;
        }
        /* 未读够指定字节必须返回真实错误，禁止返回 NO_NEW_DATA 掩盖通信超时 */
        return (bytes_read == len) ? TM2872_OK : TM2872_ERR_BUS;
    }

    return TM2872_ERR_NOT_READY;
}

static tm2872_status_t rmi_write_block(tm2872_t *dev, uint16_t rmi_addr, const uint8_t *buf, size_t len)
{
    if (!dev || !buf || len == 0 || len > 32) {
        return TM2872_ERR_ARG;
    }

    tm2872_status_t st = rmi_set_page(dev, RMI_PAGE(rmi_addr));
    if (st != TM2872_OK) {
        return st;
    }

    if (dev->xport == TM2872_XPORT_RMI4_DIRECT) {
        uint8_t tx[33];
        tx[0] = RMI_OFFSET(rmi_addr);
        memcpy(&tx[1], buf, len);
        return dev->bus.write(dev->bus.ctx, tx, len + 1U);
    }

    if (dev->xport == TM2872_XPORT_HID_RMI4) {
        /* 参考 RMII2C::blockWrite (RMII2C.cpp:349-368) */
        uint8_t tx[40];
        uint16_t rep_size = (uint16_t)(len + 6U);
        tx[0] = (uint8_t)(dev->hdesc.wOutputRegister & 0xFFU);
        tx[1] = (uint8_t)(dev->hdesc.wOutputRegister >> 8);
        tx[2] = (uint8_t)(rep_size & 0xFFU);
        tx[3] = (uint8_t)(rep_size >> 8);
        tx[4] = RMI_WRITE_REPORT_ID;
        tx[5] = (uint8_t)len;
        tx[6] = (uint8_t)(rmi_addr & 0xFFU);
        tx[7] = (uint8_t)(rmi_addr >> 8);
        memcpy(&tx[8], buf, len);
        return dev->bus.write(dev->bus.ctx, tx, len + 8U);
    }

    return TM2872_ERR_NOT_READY;
}

/* ==========================================================================
 * F12 寄存器描述符解析（严格移植自 VoodooRMI Functions/F12.cpp:313-395）
 * ========================================================================== */

typedef struct {
    uint16_t reg;
    uint16_t reg_size;
    uint8_t  num_subpackets;
} f12_reg_item_t;

#define F12_MAX_DESC_ITEMS  16U

typedef struct {
    uint8_t        count;
    f12_reg_item_t items[F12_MAX_DESC_ITEMS];
} f12_reg_desc_t;

static tm2872_status_t rmi_f12_read_reg_desc(tm2872_t *dev, uint16_t addr, f12_reg_desc_t *out_desc)
{
    memset(out_desc, 0, sizeof(*out_desc));

    uint8_t size_presence = 0;
    if (rmi_read_block(dev, addr, &size_presence, 1) != TM2872_OK) {
        return TM2872_ERR_BUS;
    }
    if (size_presence == 0 || size_presence > 35U) {
        return TM2872_ERR_ID;
    }

    uint8_t pbuf[35] = {0};
    if (rmi_read_block(dev, (uint16_t)(addr + 1U), pbuf, size_presence) != TM2872_OK) {
        return TM2872_ERR_BUS;
    }

    uint16_t struct_size = 0;
    uint8_t presence_off = 1U;
    if (pbuf[0] == 0) {
        presence_off = 3U;
        struct_size = (uint16_t)(pbuf[1] | (pbuf[2] << 8));
    } else {
        struct_size = pbuf[0];
    }
    if (struct_size == 0 || struct_size > 96U) {
        return TM2872_ERR_ID;
    }

    uint8_t sbuf[96] = {0};
    /* 分块读取描述符结构体内容 */
    size_t s_off = 0;
    while (s_off < struct_size) {
        size_t chunk = struct_size - s_off;
        if (chunk > 32U) chunk = 32U;
        /* 注意 RMI4 F12 Query+2 寄存器是流式 FIFO 口，直接同地址或递增读取；F12 规范为固定 addr+2 读取整块 */
        if (s_off == 0 && struct_size <= 52U) {
            if (rmi_read_block(dev, (uint16_t)(addr + 2U), sbuf, struct_size) != TM2872_OK) {
                return TM2872_ERR_BUS;
            }
            break;
        }
        if (rmi_read_block(dev, (uint16_t)(addr + 2U), sbuf + s_off, chunk) != TM2872_OK) {
            return TM2872_ERR_BUS;
        }
        s_off += chunk;
    }

    size_t idx = 0;
    for (uint8_t i = presence_off; i < size_presence; i++) {
        for (uint8_t b = 0; b < 8U; b++) {
            if ((pbuf[i] & (1U << b)) == 0) {
                continue;
            }
            if (idx >= struct_size || out_desc->count >= F12_MAX_DESC_ITEMS) {
                return TM2872_OK;
            }

            uint16_t reg_num = (uint16_t)(((i - presence_off) * 8U) + b);
            uint16_t r_size = sbuf[idx++];
            if (r_size == 0 && idx + 1U < struct_size) {
                r_size = (uint16_t)(sbuf[idx] | (sbuf[idx + 1U] << 8));
                idx += 2U;
            }

            uint8_t subpkt_cnt = 0;
            bool more;
            do {
                if (idx >= struct_size) break;
                more = (sbuf[idx] & 0x80U) != 0;
                uint8_t bitmap = sbuf[idx++] & 0x7FU;
                for (uint8_t sb = 0; sb < 7U; sb++) {
                    if (bitmap & (1U << sb)) {
                        subpkt_cnt++;
                    }
                }
            } while (more);

            f12_reg_item_t *it = &out_desc->items[out_desc->count++];
            it->reg            = reg_num;
            it->reg_size       = r_size;
            it->num_subpackets = subpkt_cnt;
        }
    }
    return TM2872_OK;
}

static const f12_reg_item_t *f12_find_item(const f12_reg_desc_t *desc, uint16_t reg_num, uint16_t *out_offset)
{
    uint16_t off = 0;
    for (uint8_t i = 0; i < desc->count; i++) {
        if (desc->items[i].reg == reg_num) {
            if (out_offset) *out_offset = off;
            return &desc->items[i];
        }
        off = (uint16_t)(off + desc->items[i].reg_size);
    }
    return NULL;
}

/* ==========================================================================
 * RMI4 PDT 扫描与 F01 / F11 / F12 / F30 初始化
 * ========================================================================== */

static tm2872_status_t rmi_scan_and_configure(tm2872_t *dev)
{
    dev->cur_page  = -1;
    dev->pdt_count = 0;
    memset(dev->pdt_list, 0, sizeof(dev->pdt_list));
    memset(&dev->f01, 0, sizeof(dev->f01));
    memset(&dev->f11, 0, sizeof(dev->f11));
    memset(&dev->f12, 0, sizeof(dev->f12));
    memset(&dev->f30, 0, sizeof(dev->f30));

    uint8_t total_irq_bits = 0;
    int blank_pages = 0;

    /* 参考 RMIBusPDT.cpp:52-80：扫描直到连续 2 个空白页（上限扫前 6 页足够覆盖全部 S3203B 功能） */
    for (uint8_t page = 0; page < 6U; page++) {
        uint16_t page_base = (uint16_t)page << 8;
        int entries_on_page = 0;

        for (int off = (int)RMI_PDT_START; off >= (int)RMI_PDT_STOP; off -= (int)RMI_PDT_ENTRY_SIZE) {
            uint8_t pdt[RMI_PDT_ENTRY_SIZE] = {0};
            if (rmi_read_block(dev, (uint16_t)(page_base + (uint16_t)off), pdt, sizeof(pdt)) != TM2872_OK) {
                if (page == 0 && off == (int)RMI_PDT_START) {
                    return TM2872_ERR_BUS;
                }
                break;
            }

            uint8_t fn_num = pdt[5];
            if (fn_num == 0x00U || fn_num == 0xFFU) {
                break;
            }

            entries_on_page++;
            uint8_t irq_bits = pdt[4] & 0x07U;
            tm2872_rmi_fn_t fn = {
                .present         = true,
                .fn_num          = fn_num,
                .qry_addr        = (uint16_t)(page_base + pdt[0]),
                .cmd_addr        = (uint16_t)(page_base + pdt[1]),
                .ctrl_addr       = (uint16_t)(page_base + pdt[2]),
                .data_addr       = (uint16_t)(page_base + pdt[3]),
                .irq_bits        = irq_bits,
                .irq_offset_byte = (uint8_t)(total_irq_bits / 8U),
                .irq_mask        = (uint8_t)(((1U << irq_bits) - 1U) << (total_irq_bits % 8U)),
                .version         = (uint8_t)((pdt[4] >> 5) & 0x03U),
            };
            total_irq_bits = (uint8_t)(total_irq_bits + irq_bits);
            if (dev->pdt_count < (sizeof(dev->pdt_list) / sizeof(dev->pdt_list[0]))) {
                dev->pdt_list[dev->pdt_count++] = fn;
            }

            if (fn_num == 0x01U && !dev->f01.present) {
                dev->f01 = fn;
            } else if (fn_num == 0x11U && !dev->f11.present) {
                dev->f11 = fn;
            } else if (fn_num == 0x12U && !dev->f12.present) {
                dev->f12 = fn;
            } else if ((fn_num == 0x30U || fn_num == 0x3AU || fn_num == 0x1AU) && !dev->f30.present) {
                dev->f30 = fn;
            }
        }

        if (page == 0 && !dev->f01.present) {
            return TM2872_ERR_ID;
        }

        blank_pages = (entries_on_page == 0) ? (blank_pages + 1) : 0;
        if (blank_pages >= 2) {
            break;
        }
    }

    dev->irq_reg_count = (uint8_t)((total_irq_bits + 7U) / 8U);
    if (dev->irq_reg_count == 0) {
        dev->irq_reg_count = 1U;
    }

    /* F01: 校验厂商 ID 并读取 10 字节产品型号 (如 TM2872-001) */
    uint8_t q0 = 0;
    if (rmi_read_block(dev, dev->f01.qry_addr, &q0, 1) == TM2872_OK && q0 == 0x01U) {
        dev->vendor_id = TM2872_VENDOR_SYNAPTICS;
    }

    uint8_t prod[11] = {0};
    if (rmi_read_block(dev, (uint16_t)(dev->f01.qry_addr + 11U), prod, 10) == TM2872_OK) {
        for (int i = 0; i < 10; i++) {
            if (prod[i] < 0x20U || prod[i] > 0x7EU) {
                prod[i] = '\0';
                break;
            }
        }
        if (prod[0] != '\0') {
            snprintf(dev->product_id, sizeof(dev->product_id), "%s", (const char *)prod);
        }
    }
    if (dev->product_id[0] == '\0') {
        snprintf(dev->product_id, sizeof(dev->product_id), "S3203B");
    }

    /* F01: 唤醒至 Normal Mode (Sleep=0)、开启 NoSleep (Bit 2=1) 并置位 Configured (Bit 7=1) */
    uint8_t ctrl0 = 0;
    if (rmi_read_block(dev, dev->f01.ctrl_addr, &ctrl0, 1) == TM2872_OK) {
        ctrl0 = (uint8_t)((ctrl0 & ~0x03U) | 0x84U);
        rmi_write_block(dev, dev->f01.ctrl_addr, &ctrl0, 1);
    }

    /* 使能全部中断源掩码 (Ctrl[1..]) 并清一次 F01 Data 状态 */
    uint8_t irq_en[4] = { 0xFFU, 0xFFU, 0xFFU, 0xFFU };
    if (dev->irq_reg_count <= 4U) {
        rmi_write_block(dev, (uint16_t)(dev->f01.ctrl_addr + 1U), irq_en, dev->irq_reg_count);
    }
    uint8_t clr_irq[5] = {0};
    rmi_read_block(dev, dev->f01.data_addr, clr_irq, (size_t)dev->irq_reg_count + 1U);

    dev->max_x = 1920U;
    dev->max_y = 1080U;

    /* F11 初始化 (参考 F11.cpp:141-150 & 643-656) */
    if (dev->f11.present) {
        uint8_t q1 = 0;
        if (rmi_read_block(dev, (uint16_t)(dev->f11.qry_addr + 1U), &q1, 1) == TM2872_OK) {
            uint8_t nf = q1 & 0x07U;
            dev->f11_fingers = (nf == 5U) ? 10U : (uint8_t)(nf + 1U);
            dev->f11_has_rel = (q1 & (1U << 3)) != 0;
        } else {
            dev->f11_fingers = 5U;
            dev->f11_has_rel = false;
        }
        dev->f11_attn_size = (uint8_t)(((dev->f11_fingers + 3U) / 4U) + dev->f11_fingers * 5U);

        /* 关键修复：将 F11 Ctrl0[2:0] 清为 000 (Continuous Data Reporting 连续上报模式) */
        uint8_t f11_ctrl0 = 0;
        if (rmi_read_block(dev, dev->f11.ctrl_addr, &f11_ctrl0, 1) == TM2872_OK) {
            f11_ctrl0 &= (uint8_t)~0x07U;
            rmi_write_block(dev, dev->f11.ctrl_addr, &f11_ctrl0, 1);
        }

        uint8_t max_xy[4] = {0};
        if (rmi_read_block(dev, (uint16_t)(dev->f11.ctrl_addr + 6U), max_xy, 4) == TM2872_OK) {
            uint16_t mx = (uint16_t)(max_xy[0] | ((max_xy[1] & 0x0FU) << 8));
            uint16_t my = (uint16_t)(max_xy[2] | ((max_xy[3] & 0x0FU) << 8));
            if (mx > 64U && my > 64U) {
                dev->max_x = mx;
                dev->max_y = my;
            }
        }
    }
    /* F12 初始化 (参考 F12.cpp:49-98 & 183-205) */
    else if (dev->f12.present) {
        dev->f12_fingers      = 5U;
        dev->f12_data1_offset = 0U;
        dev->f12_pkt_size     = (uint8_t)(TM2872_MAX_FINGERS * 8U);

        uint8_t gen_info = 0;
        if (rmi_read_block(dev, dev->f12.qry_addr, &gen_info, 1) == TM2872_OK && (gen_info & 0x01U)) {
            f12_reg_desc_t ctrl_desc, data_desc;
            if (rmi_f12_read_reg_desc(dev, (uint16_t)(dev->f12.qry_addr + 4U), &ctrl_desc) == TM2872_OK) {
                uint16_t c8_off = 0;
                const f12_reg_item_t *c8 = f12_find_item(&ctrl_desc, 8U, &c8_off);
                if (c8 && c8->reg_size >= 4U) {
                    uint8_t c8_buf[4] = {0};
                    if (rmi_read_block(dev, (uint16_t)(dev->f12.ctrl_addr + c8_off), c8_buf, 4) == TM2872_OK) {
                        uint16_t mx = (uint16_t)(c8_buf[0] | (c8_buf[1] << 8));
                        uint16_t my = (uint16_t)(c8_buf[2] | (c8_buf[3] << 8));
                        if (mx > 64U && my > 64U) {
                            dev->max_x = mx;
                            dev->max_y = my;
                        }
                    }
                }
            }
            if (rmi_f12_read_reg_desc(dev, (uint16_t)(dev->f12.qry_addr + 7U), &data_desc) == TM2872_OK) {
                uint16_t d1_off = 0;
                const f12_reg_item_t *d1 = f12_find_item(&data_desc, 1U, &d1_off);
                if (d1 && d1->reg_size >= 8U) {
                    dev->f12_data1_offset = (uint8_t)d1_off;
                    dev->f12_fingers = (d1->num_subpackets > 0 && d1->num_subpackets <= TM2872_MAX_FINGERS)
                                       ? d1->num_subpackets : TM2872_MAX_FINGERS;
                    uint16_t need = (uint16_t)(d1_off + (uint16_t)dev->f12_fingers * 8U);
                    dev->f12_pkt_size = (need <= 48U) ? (uint8_t)need : 48U;
                }
            }
        }
    }

    /* F30 GPIO / 微动开关 SW1 初始化 (参考 F30.cpp:92-102) */
    if (dev->f30.present) {
        uint8_t f30_q[2] = {0};
        if (rmi_read_block(dev, dev->f30.qry_addr, f30_q, 2) == TM2872_OK) {
            uint8_t gpio_cnt = f30_q[1] & 0x1FU;
            dev->f30_reg_count = (uint8_t)((gpio_cnt + 7U) / 8U);
        }
        if (dev->f30_reg_count == 0) {
            dev->f30_reg_count = 1U;
        }
        rmi_read_block(dev, dev->f30.data_addr, &dev->f30_idle_raw, 1);
    }

    rmi_set_page(dev, 0);
    return TM2872_OK;
}

/* ==========================================================================
 * HID-over-I2C 探测与 HID-RMI 模式切换 (参考 RMII2C.cpp:214-263)
 * ========================================================================== */

static tm2872_status_t hid_probe_descriptor(tm2872_t *dev)
{
    const uint16_t desc_regs[2] = { 0x0020U, 0x0001U };
    for (size_t i = 0; i < 2U; i++) {
        uint8_t cmd[2] = { (uint8_t)(desc_regs[i] & 0xFFU), (uint8_t)(desc_regs[i] >> 8) };
        tm2872_hid_desc_t d = {0};
        if (dev->bus.write_read(dev->bus.ctx, cmd, 2, (uint8_t *)&d, sizeof(d)) == TM2872_OK) {
            if (d.wHIDDescLength == sizeof(tm2872_hid_desc_t) && d.bcdVersion == 0x0100U) {
                dev->hid_desc_reg = desc_regs[i];
                dev->hdesc        = d;
                dev->vendor_id    = d.wVendorID;
                dev->product_code = d.wProductID;
                snprintf(dev->product_id, sizeof(dev->product_id), "%04X:%04X", d.wVendorID, d.wProductID);
                return TM2872_OK;
            }
        }
    }
    return TM2872_ERR_ID;
}

static tm2872_status_t hid_send_power_and_reset(tm2872_t *dev)
{
    uint8_t pwr_on[4] = {
        (uint8_t)(dev->hdesc.wCommandRegister & 0xFFU),
        (uint8_t)(dev->hdesc.wCommandRegister >> 8),
        0x00U, 0x08U /* SET_POWER ON */
    };
    dev->bus.write(dev->bus.ctx, pwr_on, sizeof(pwr_on));
    dev->bus.sleep_ms(dev->bus.ctx, 20);

    uint8_t host_rst[4] = {
        (uint8_t)(dev->hdesc.wCommandRegister & 0xFFU),
        (uint8_t)(dev->hdesc.wCommandRegister >> 8),
        0x00U, 0x01U /* RESET */
    };
    tm2872_status_t st = dev->bus.write(dev->bus.ctx, host_rst, sizeof(host_rst));
    dev->bus.sleep_ms(dev->bus.ctx, 100);

    uint8_t drain[16] = {0};
    dev->bus.read(dev->bus.ctx, drain, sizeof(drain));
    return st;
}

static tm2872_status_t hid_rmi_set_mode(tm2872_t *dev, uint8_t mode)
{
    /* 参考 RMII2C::rmi_set_mode (RMII2C.cpp:241-258)：
     * Report ID = 0x0F (>= 15，I2C-HID 规范在 opcode 后追加一字节扩展 ReportID 0x0F) */
    uint8_t cmd[12] = {
        (uint8_t)(dev->hdesc.wCommandRegister & 0xFFU),
        (uint8_t)(dev->hdesc.wCommandRegister >> 8),
        (uint8_t)(RMI_SET_RMI_MODE_REPORT_ID | (0x03U << 4)), /* Feature Report 0x3F */
        0x03U,                                                /* SET_REPORT */
        RMI_SET_RMI_MODE_REPORT_ID,                           /* Extended Report ID 0x0F */
        (uint8_t)(dev->hdesc.wDataRegister & 0xFFU),
        (uint8_t)(dev->hdesc.wDataRegister >> 8),
        0x04U, 0x00U,
        RMI_SET_RMI_MODE_REPORT_ID,
        mode
    };
    return dev->bus.write(dev->bus.ctx, cmd, 11U);
}

/* ==========================================================================
 * 数据帧解析实现
 * ========================================================================== */

static void parse_f11_bytes(tm2872_t *dev, const uint8_t *buf, size_t len, tm2872_sample_t *sample)
{
    uint8_t nf = (dev->f11_fingers > 0) ? dev->f11_fingers : 5U;
    size_t state_bytes = ((size_t)nf + 3U) / 4U;
    uint8_t report_fingers = (nf > TM2872_MAX_FINGERS) ? TM2872_MAX_FINGERS : nf;
    uint8_t active = 0;

    for (uint8_t i = 0; i < report_fingers; i++) {
        if (state_bytes + ((size_t)i + 1U) * 5U > len) {
            break;
        }
        uint8_t f_state = (buf[i / 4U] >> ((i % 4U) * 2U)) & 0x03U;
        const uint8_t *p = &buf[state_bytes + (size_t)i * 5U];
        if (f_state == 0x01U || f_state == 0x02U) {
            uint16_t x = (uint16_t)(((uint16_t)p[0] << 4) | (p[2] & 0x0FU));
            uint16_t y = (uint16_t)(((uint16_t)p[1] << 4) | ((p[2] >> 4) & 0x0FU));
            sample->fingers[i].valid = true;
            sample->fingers[i].x     = x;
            sample->fingers[i].y     = y;
            sample->fingers[i].wx    = p[3] & 0x0FU;
            sample->fingers[i].wy    = (p[3] >> 4) & 0x0FU;
            sample->fingers[i].z     = p[4];
            if (x > dev->max_x) dev->max_x = x;
            if (y > dev->max_y) dev->max_y = y;
            active++;
        } else {
            memset(&sample->fingers[i], 0, sizeof(tm2872_finger_t));
        }
    }
    sample->touch_count = active;
}

static void parse_f12_bytes(tm2872_t *dev, const uint8_t *buf, size_t len, size_t base_off, tm2872_sample_t *sample)
{
    uint8_t nf = (dev->f12_fingers > 0 && dev->f12_fingers <= TM2872_MAX_FINGERS)
                 ? dev->f12_fingers : TM2872_MAX_FINGERS;
    uint8_t active = 0;

    for (uint8_t i = 0; i < nf; i++) {
        size_t pos = base_off + (size_t)i * 8U;
        if (pos + 8U > len) {
            break;
        }
        const uint8_t *p = &buf[pos];
        if (p[0] == 0x01U || p[0] == 0x02U) {
            uint16_t x = (uint16_t)(p[1] | (p[2] << 8));
            uint16_t y = (uint16_t)(p[3] | (p[4] << 8));
            sample->fingers[i].valid = true;
            sample->fingers[i].x     = x;
            sample->fingers[i].y     = y;
            sample->fingers[i].z     = p[5];
            sample->fingers[i].wx    = p[6];
            sample->fingers[i].wy    = p[7];
            if (x > dev->max_x) dev->max_x = x;
            if (y > dev->max_y) dev->max_y = y;
            active++;
        } else {
            memset(&sample->fingers[i], 0, sizeof(tm2872_finger_t));
        }
    }
    sample->touch_count = active;
}

bool tm2872_get_primary_finger(const tm2872_sample_t *sample,
                               tm2872_finger_t *out_finger,
                               uint8_t *out_slot)
{
    if (!sample) {
        return false;
    }
    for (uint8_t i = 0; i < TM2872_MAX_FINGERS; i++) {
        if (sample->fingers[i].valid) {
            if (out_finger) {
                *out_finger = sample->fingers[i];
            }
            if (out_slot) {
                *out_slot = i;
            }
            return true;
        }
    }
    return false;
}

static void update_rel_delta(tm2872_t *dev, tm2872_sample_t *sample)
{
    tm2872_finger_t primary;
    uint8_t slot = 0;
    if (tm2872_get_primary_finger(sample, &primary, &slot)) {
        if (dev->prev_valid && dev->prev_slot == slot) {
            sample->rel_dx = (int16_t)primary.x - (int16_t)dev->prev_x;
            sample->rel_dy = (int16_t)primary.y - (int16_t)dev->prev_y;
        } else {
            sample->rel_dx = 0;
            sample->rel_dy = 0;
        }
        dev->prev_x     = primary.x;
        dev->prev_y     = primary.y;
        dev->prev_slot  = slot;
        dev->prev_valid = true;
    } else {
        sample->rel_dx  = 0;
        sample->rel_dy  = 0;
        dev->prev_valid = false;
    }
}

static void parse_hid_rmi_attn_packet(tm2872_t *dev, const uint8_t *rx, uint16_t pkt_len, tm2872_sample_t *sample)
{
    /* 参考 Linux hid-rmi.c:354 & VoodooRMI RMIBus.cpp:118：
     * rx[0..1] = 包长, rx[2] = 0x0C, rx[3] = 1字节 irq_status 位图, rx[4..] = 按 PDT 顺序排列的数据载荷 */
    if (pkt_len <= 4U) {
        return;
    }
    uint8_t irq_status = rx[3];
    const uint8_t *payload = &rx[4];
    size_t rem = pkt_len - 4U;

    for (uint8_t i = 0; i < dev->pdt_count; i++) {
        const tm2872_rmi_fn_t *fn = &dev->pdt_list[i];
        if (fn->irq_offset_byte != 0 || (irq_status & fn->irq_mask) == 0) {
            continue;
        }
        if (fn->fn_num == 0x11U) {
            size_t sz = dev->f11_attn_size;
            parse_f11_bytes(dev, payload, rem, sample);
            if (dev->f11_has_rel) {
                sz += (size_t)dev->f11_fingers * 2U;
            }
            if (rem >= sz) { payload += sz; rem -= sz; } else { rem = 0; }
        } else if (fn->fn_num == 0x12U) {
            size_t sz = (size_t)dev->f12_fingers * 8U;
            parse_f12_bytes(dev, payload, rem, 0U, sample);
            if (rem >= sz) { payload += sz; rem -= sz; } else { rem = 0; }
        } else if (fn->fn_num == 0x30U || fn->fn_num == 0x3AU || fn->fn_num == 0x1AU) {
            if (rem >= 1U) {
                sample->sw1_pressed = (payload[0] != dev->f30_idle_raw);
                size_t sz = (dev->f30_reg_count > 0) ? dev->f30_reg_count : 1U;
                if (rem >= sz) { payload += sz; rem -= sz; } else { rem = 0; }
            }
        } else if (fn->fn_num == 0x01U) {
            if (rem >= 1U) { payload += 1U; rem -= 1U; }
        }
    }
    update_rel_delta(dev, sample);
}

static tm2872_status_t read_rmi_registers_poll(tm2872_t *dev, tm2872_sample_t *sample)
{
    /* 关键：RMI4 必须读取 F01 Data (Interrupt Status) 释放硬件影子寄存器锁存，否则坐标永远卡在第一帧！
     * 高速优化：若 F01 与 F11 同在 Page 0 且总跨度 <= 18B（单包 0x0B 容量），合并为 1 次连续块读取！ */
    if (dev->f11.present &&
        RMI_PAGE(dev->f01.data_addr) == 0U &&
        RMI_PAGE(dev->f11.data_addr) == 0U) {
        uint8_t nf = (dev->f11_fingers > 0) ? dev->f11_fingers : 5U;
        uint8_t req_f = (nf > TM2872_MAX_FINGERS) ? TM2872_MAX_FINGERS : nf; /* 双指可出现在任意槽位，完整读取软件支持的槽位 */
        size_t f11_len = ((size_t)nf + 3U) / 4U + (size_t)req_f * 5U;
        size_t f01_len = (size_t)dev->irq_reg_count + 1U;
        size_t max_single_span = (dev->hdesc.wMaxInputLength > 24U) ? 22U : 20U;

        uint16_t start_addr = (dev->f01.data_addr < dev->f11.data_addr) ? dev->f01.data_addr : dev->f11.data_addr;
        uint16_t end_f01    = (uint16_t)(dev->f01.data_addr + f01_len);
        uint16_t end_f11    = (uint16_t)(dev->f11.data_addr + f11_len);
        uint16_t end_addr   = (end_f01 > end_f11) ? end_f01 : end_f11;

        bool f30_merged = false;
        if (dev->f30.present && RMI_PAGE(dev->f30.data_addr) == 0U) {
            uint16_t s2 = (dev->f30.data_addr < start_addr) ? dev->f30.data_addr : start_addr;
            uint16_t e2 = ((uint16_t)(dev->f30.data_addr + 1U) > end_addr) ? (uint16_t)(dev->f30.data_addr + 1U) : end_addr;
            if ((size_t)(e2 - s2) <= max_single_span) {
                start_addr = s2;
                end_addr   = e2;
                f30_merged = true;
            }
        }

        size_t span = (size_t)(end_addr - start_addr);
        if (span <= max_single_span) {
            uint8_t blk[28] = {0};
            tm2872_status_t st = rmi_read_block(dev, start_addr, blk, span);
            if (st != TM2872_OK) {
                return st;
            }
            parse_f11_bytes(dev, &blk[dev->f11.data_addr - start_addr], f11_len, sample);
            if (f30_merged) {
                uint8_t btn_raw = blk[dev->f30.data_addr - start_addr];
                sample->sw1_pressed = (btn_raw != dev->f30_idle_raw);
            } else if (dev->f30.present && ((++dev->hid_poll_div & 0x01U) == 0U)) {
                uint8_t btn_raw = dev->f30_idle_raw;
                if (rmi_read_block(dev, dev->f30.data_addr, &btn_raw, 1) == TM2872_OK) {
                    sample->sw1_pressed = (btn_raw != dev->f30_idle_raw);
                }
            }
            update_rel_delta(dev, sample);
            return TM2872_OK;
        }
    }

    /* 通用分步回退路径：1. 必读 F01 Data 释放锁存 */
    uint8_t status_buf[5] = {0};
    tm2872_status_t st = rmi_read_block(dev, dev->f01.data_addr, status_buf, (size_t)dev->irq_reg_count + 1U);
    if (st != TM2872_OK) {
        return st;
    }

    /* 2. 读取 F11 或 F12 触控坐标 */
    if (dev->f11.present) {
        uint8_t nf = (dev->f11_fingers > 0) ? dev->f11_fingers : 5U;
        uint8_t req_f = (nf > TM2872_MAX_FINGERS) ? TM2872_MAX_FINGERS : nf;
        size_t pkt_len = ((size_t)nf + 3U) / 4U + (size_t)req_f * 5U;
        uint8_t buf[32] = {0};
        if (rmi_read_block(dev, dev->f11.data_addr, buf, pkt_len) == TM2872_OK) {
            parse_f11_bytes(dev, buf, pkt_len, sample);
        }
    } else if (dev->f12.present) {
        uint8_t buf[56] = {0};
        size_t pkt_len = dev->f12_pkt_size;
        if (pkt_len == 0U || pkt_len > sizeof(buf)) {
            return TM2872_ERR_ARG;
        }
        if (rmi_read_block(dev, dev->f12.data_addr, buf, pkt_len) == TM2872_OK) {
            parse_f12_bytes(dev, buf, pkt_len, dev->f12_data1_offset, sample);
        }
    }

    /* 3. 读取 F30 微动开关 SW1 */
    if (dev->f30.present) {
        bool same_page = (RMI_PAGE(dev->f30.data_addr) == dev->cur_page);
        if (same_page || ((++dev->hid_poll_div & 0x01U) == 0U)) {
            uint8_t btn_raw = dev->f30_idle_raw;
            if (rmi_read_block(dev, dev->f30.data_addr, &btn_raw, 1) == TM2872_OK) {
                sample->sw1_pressed = (btn_raw != dev->f30_idle_raw);
            }
        }
    }

    update_rel_delta(dev, sample);
    return TM2872_OK;
}

static tm2872_status_t read_hid_attn_or_generic(tm2872_t *dev, tm2872_sample_t *sample)
{
    /* 若探测到未接 INT 线时固件不主动推送 0x0C 流，则跳过空读直接走 400kHz 寄存器极速轮询 */
    if (dev->xport == TM2872_XPORT_HID_RMI4 && !dev->attn_stream_seen && dev->no_attn_streak >= 8U) {
        return read_rmi_registers_poll(dev, sample);
    }

    size_t max_in = dev->hdesc.wMaxInputLength;
    if (max_in < 6U)   max_in = 48U;
    if (max_in > 128U) max_in = 128U;

    uint8_t rx[128] = {0};
    bool got_valid_pkt = false;

    if (dev->bus.read(dev->bus.ctx, rx, max_in) == TM2872_OK) {
        uint16_t pkt_len = (uint16_t)(rx[0] | (rx[1] << 8));
        if (pkt_len >= 4U && pkt_len <= max_in && pkt_len != 0xFFFFU) {
            got_valid_pkt = true;
        }
    }

    if (!got_valid_pkt) {
        if (dev->xport == TM2872_XPORT_HID_RMI4) {
            if (!dev->attn_stream_seen) {
                dev->no_attn_streak++;
                return read_rmi_registers_poll(dev, sample);
            }
            /* 已工作在 0x0C 流模式但当前无新包：保持零开销返回 */
        }
        sample->rel_dx = 0;
        sample->rel_dy = 0;
        return TM2872_NO_NEW_DATA;
    }

    uint16_t pkt_len = (uint16_t)(rx[0] | (rx[1] << 8));
    uint8_t rep_id   = rx[2];

    if (dev->xport == TM2872_XPORT_HID_RMI4) {
        if (rep_id == RMI_ATTN_REPORT_ID) {
            dev->attn_stream_seen = true;
            parse_hid_rmi_attn_packet(dev, rx, pkt_len, sample);

            /* 排空 FIFO 中积压的后续 0x0C 包，确保屏幕光标永远紧跟最新手指位置（零积压延迟） */
            for (int drain = 0; drain < 4; drain++) {
                if (dev->bus.read(dev->bus.ctx, rx, max_in) != TM2872_OK) {
                    break;
                }
                uint16_t next_len = (uint16_t)(rx[0] | (rx[1] << 8));
                if (next_len < 4U || next_len > max_in || next_len == 0xFFFFU || rx[2] != RMI_ATTN_REPORT_ID) {
                    break;
                }
                parse_hid_rmi_attn_packet(dev, rx, next_len, sample);
            }
            return TM2872_OK;
        }

        /* 若在 HID_RMI4 模式下意外收到普通鼠标报告 (0x01/0x02)，说明从机复位退回鼠标模式，自动重发 0x0F */
        if (rep_id == 0x01U || rep_id == 0x02U) {
            hid_rmi_set_mode(dev, RMI_MODE_ATTN_REPORTS);
        }
        /* 严禁将非 0x0C 的 HID_RMI4 报文（如残留 0x0B）穿透到下方通用鼠标/PTP 分支误清零坐标 */
        sample->rel_dx = 0;
        sample->rel_dy = 0;
        return TM2872_NO_NEW_DATA;
    }

    /* 通用 I2C-HID 相对鼠标 / Precision Touchpad 解析 */
    if (pkt_len <= 9U || rep_id == 0x01U || rep_id == 0x02U) {
        uint8_t btns = rx[3];
        int8_t dx = (int8_t)rx[4];
        int8_t dy = (int8_t)rx[5];

        sample->sw1_pressed = (btns & 0x01U) != 0;
        sample->rel_dx      = dx;
        sample->rel_dy      = dy;

        int32_t nx = (int32_t)sample->fingers[0].x + (int32_t)dx * 4;
        int32_t ny = (int32_t)sample->fingers[0].y + (int32_t)dy * 4;
        if (nx < 0) nx = 0;
        if (nx > (int32_t)dev->max_x) nx = dev->max_x;
        if (ny < 0) ny = 0;
        if (ny > (int32_t)dev->max_y) ny = dev->max_y;

        sample->fingers[0].x     = (uint16_t)nx;
        sample->fingers[0].y     = (uint16_t)ny;
        sample->fingers[0].z     = (dx != 0 || dy != 0 || sample->sw1_pressed) ? 64U : 0U;
        sample->fingers[0].valid = (dx != 0 || dy != 0 || sample->sw1_pressed);
        sample->touch_count      = sample->fingers[0].valid ? 1U : 0U;
        return TM2872_OK;
    }

    /* PTP 绝对坐标兼容 */
    bool tip = (rx[3] & 0x01U) != 0;
    sample->sw1_pressed = (rx[3] & 0x02U) != 0;
    sample->fingers[0].valid = tip;
    if (tip && pkt_len >= 8U) {
        uint16_t x = (uint16_t)(rx[4] | (rx[5] << 8));
        uint16_t y = (uint16_t)(rx[6] | (rx[7] << 8));
        sample->fingers[0].x = x;
        sample->fingers[0].y = y;
        sample->fingers[0].z = 80U;
        if (x > dev->max_x) dev->max_x = x;
        if (y > dev->max_y) dev->max_y = y;
        sample->touch_count = 1U;
    } else {
        sample->touch_count = 0U;
    }
    update_rel_delta(dev, sample);
    return TM2872_OK;
}

/* ==========================================================================
 * 公开接口实现
 * ========================================================================== */

tm2872_status_t tm2872_init(tm2872_t *dev, const tm2872_bus_t *bus)
{
    if (!dev || !bus || !bus->write || !bus->read || !bus->write_read || !bus->delay_us || !bus->sleep_ms) {
        return TM2872_ERR_ARG;
    }

    memset(dev, 0, sizeof(*dev));
    dev->bus      = *bus;
    dev->cur_page = -1;

    /* 路径 A：先探测原生 Direct RMI4 (如 0x20 或原生 RMI4 固件的 0x2C) */
    dev->xport = TM2872_XPORT_RMI4_DIRECT;
    if (rmi_scan_and_configure(dev) == TM2872_OK) {
        dev->ready = true;
        return TM2872_OK;
    }

    /* 路径 B：探测 HID-over-I2C 描述符 (0x0020 / 0x0001) */
    dev->xport = TM2872_XPORT_NONE;
    if (hid_probe_descriptor(dev) == TM2872_OK) {
        hid_send_power_and_reset(dev);

        /* 若厂商为 Synaptics (0x06CB)，发送 Feature 0x0F 切换至完整 HID-RMI4 多指绝对模式 */
        if (dev->vendor_id == TM2872_VENDOR_SYNAPTICS) {
            for (int attempt = 0; attempt < 3; attempt++) {
                if (hid_rmi_set_mode(dev, RMI_MODE_ATTN_REPORTS) == TM2872_OK) {
                    dev->bus.sleep_ms(dev->bus.ctx, 60);
                    dev->xport    = TM2872_XPORT_HID_RMI4;
                    dev->cur_page = -1;
                    if (rmi_scan_and_configure(dev) == TM2872_OK) {
                        dev->ready = true;
                        return TM2872_OK;
                    }
                }
                hid_send_power_and_reset(dev);
            }
            /* Synaptics 发送 0x0F 失败时禁止误入 I2C-HID 假就绪状态，返回错误由上层重试 */
            dev->ready = false;
            return TM2872_ERR_BUS;
        }

        /* 路径 C：回退至标准 I2C-HID 模式 */
        dev->xport = TM2872_XPORT_I2C_HID_GENERIC;
        dev->max_x = 1920U;
        dev->max_y = 1080U;
        dev->last_sample.fingers[0].x = dev->max_x / 2U;
        dev->last_sample.fingers[0].y = dev->max_y / 2U;
        dev->ready = true;
        return TM2872_OK;
    }

    dev->ready = false;
    return TM2872_ERR_ID;
}

tm2872_status_t tm2872_read_sample(tm2872_t *dev, tm2872_sample_t *out_sample)
{
    if (!dev || !out_sample) {
        return TM2872_ERR_ARG;
    }
    if (!dev->ready) {
        return TM2872_ERR_NOT_READY;
    }

    tm2872_status_t st = TM2872_ERR_NOT_READY;
    if (dev->xport == TM2872_XPORT_RMI4_DIRECT) {
        st = read_rmi_registers_poll(dev, &dev->last_sample);
    } else if (dev->xport == TM2872_XPORT_HID_RMI4 || dev->xport == TM2872_XPORT_I2C_HID_GENERIC) {
        st = read_hid_attn_or_generic(dev, &dev->last_sample);
    }

    *out_sample = dev->last_sample;
    return st;
}

bool tm2872_map_to_screen(const tm2872_t *dev, const tm2872_sample_t *sample,
                          uint16_t screen_w, uint16_t screen_h,
                          uint16_t *out_x, uint16_t *out_y)
{
    tm2872_finger_t primary;
    if (!dev || !sample || !tm2872_get_primary_finger(sample, &primary, NULL) ||
        dev->max_x == 0 || dev->max_y == 0 || screen_w == 0 || screen_h == 0) {
        return false;
    }

    uint32_t sx = ((uint32_t)primary.x * (uint32_t)(screen_w - 1U)) / dev->max_x;
    uint32_t sy = ((uint32_t)primary.y * (uint32_t)(screen_h - 1U)) / dev->max_y;
    if (sx >= screen_w) sx = screen_w - 1U;
    if (sy >= screen_h) sy = screen_h - 1U;

    if (out_x) *out_x = (uint16_t)sx;
    if (out_y) *out_y = (uint16_t)sy;
    return true;
}

const char *tm2872_xport_name(tm2872_xport_t xport)
{
    switch (xport) {
        case TM2872_XPORT_RMI4_DIRECT:     return "RMI4-I2C";
        case TM2872_XPORT_HID_RMI4:        return "HID-RMI4";
        case TM2872_XPORT_I2C_HID_GENERIC: return "I2C-HID";
        default:                           return "NONE";
    }
}
