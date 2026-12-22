/**
 * @file app_tasks.c
 * @brief 采集任务、状态机控制任务与显示刷新任务实现
 *
 * 资源所有权：
 * - touch_task   独占 I2C_NUM_0 (bsp_tm2872_t + tm2872_t)
 * - control_task 独占 app_state_t，消费 s_event_queue 并覆盖写入 s_snapshot_queue
 * - display_task 独占 SPI2_HOST / LEDC (bsp_st7789_t + st7789_t)，通过 app_get_snapshot 读取状态
 */

#include "app/app_tasks.h"
#include "app/app_flow.h"
#include "app/snake_game.h"
#include "config/app_config.h"
#include "config/board_config.h"
#include "bsp/bsp_board.h"
#include "bsp/bsp_tm2872.h"
#include "bsp/bsp_st7789.h"
#include "drivers/tm2872.h"
#include "drivers/st7789.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "APP_TASKS";

static QueueHandle_t  s_event_queue    = NULL;
static QueueHandle_t  s_snapshot_queue = NULL;
static atomic_uint    s_queue_drops    = 0;

/* ==========================================================================
 * 公共流控 API (app_flow.h)
 * ========================================================================== */

bool app_request_page(app_page_t target_page)
{
    if (!s_event_queue || target_page >= APP_PAGE_COUNT) {
        return false;
    }
    app_event_t evt = {
        .type         = APP_EVT_PAGE_REQUEST,
        .timestamp_ms = bsp_board_millis(),
    };
    evt.data.req_page = target_page;
    return (xQueueSend(s_event_queue, &evt, 0) == pdTRUE);
}

bool app_get_snapshot(app_state_t *out_snapshot)
{
    if (!s_snapshot_queue || !out_snapshot) {
        return false;
    }
    return (xQueuePeek(s_snapshot_queue, out_snapshot, 0) == pdTRUE);
}

static void post_sample_event(const app_event_t *evt)
{
    if (xQueueSend(s_event_queue, evt, 0) != pdTRUE) {
        atomic_fetch_add(&s_queue_drops, 1U);
    }
}

/* ==========================================================================
 * 任务 1：触摸板独占采集与重连任务 (touch_task)
 * ========================================================================== */

static bool touch_try_connect(bsp_tm2872_t *tp_bsp, tm2872_t *tp_drv, bool log_scan)
{
    if (bsp_tm2872_init(tp_bsp, false) != TM2872_OK) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(60));

    uint8_t addrs[8] = {0};
    size_t cnt = bsp_tm2872_scan(tp_bsp, addrs, 8, log_scan);

#if BOARD_TP_ALLOW_PIN_SWAP
    if (cnt == 0) {
        if (bsp_tm2872_init(tp_bsp, true) == TM2872_OK) {
            vTaskDelay(pdMS_TO_TICKS(30));
            cnt = bsp_tm2872_scan(tp_bsp, addrs, 8, log_scan);
            if (cnt > 0) {
                ESP_LOGW(TAG, "TM2872 responded on SWAPPED SDA/SCL pins!");
            }
        }
    }
#endif

    if (cnt == 0) {
        return false;
    }

    uint8_t target = addrs[0];
    for (size_t i = 0; i < cnt; i++) {
        if (addrs[i] == 0x20U || addrs[i] == 0x2CU) {
            target = addrs[i];
            break;
        }
    }

    /* 优先以 400kHz Fast-Mode 初始化，若未加外部上拉导致通信不稳则自动降级 100kHz */
    const uint32_t speeds[2] = { BOARD_TP_I2C_FREQ_HZ, BOARD_TP_I2C_FALLBACK_FREQ_HZ };
    bool init_ok = false;
    for (size_t s = 0; s < 2U; s++) {
        if (bsp_tm2872_select_addr(tp_bsp, target, speeds[s]) != TM2872_OK) {
            continue;
        }
        tm2872_bus_t bus = bsp_tm2872_bus(tp_bsp);
        if (tm2872_init(tp_drv, &bus) == TM2872_OK) {
            init_ok = true;
            break;
        }
        ESP_LOGW(TAG, "TM2872 init at %lu Hz failed, retrying fallback speed...", (unsigned long)speeds[s]);
    }

    if (!init_ok) {
        ESP_LOGW(TAG, "Device 0x%02X ACKed, but protocol init failed", target);
        return false;
    }

    ESP_LOGI(TAG, "TM2872 READY: addr=0x%02X clk=%lukHz xport=%s id=%s range=%ux%u maxIn=%u%s",
             target, (unsigned long)(tp_bsp->scl_speed_hz / 1000U),
             tm2872_xport_name(tp_drv->xport), tp_drv->product_id,
             tp_drv->max_x, tp_drv->max_y, tp_drv->hdesc.wMaxInputLength,
             tp_bsp->pins_swapped ? " [PIN_SWAPPED]" : "");
    for (uint8_t i = 0; i < tp_drv->pdt_count; i++) {
        const tm2872_rmi_fn_t *fn = &tp_drv->pdt_list[i];
        ESP_LOGI(TAG, "  PDT[%u] F%02X v%u | Q:0x%04X Ctrl:0x%04X Data:0x%04X IRQMask:0x%02X",
                 i, fn->fn_num, fn->version, fn->qry_addr, fn->ctrl_addr, fn->data_addr, fn->irq_mask);
    }

    app_event_t conn_evt = {
        .type         = APP_EVT_TP_CONNECTED,
        .timestamp_ms = bsp_board_millis(),
    };
    conn_evt.data.tp_conn.i2c_addr     = target;
    conn_evt.data.tp_conn.pins_swapped = tp_bsp->pins_swapped;
    conn_evt.data.tp_conn.xport        = tp_drv->xport;
    conn_evt.data.tp_conn.max_x        = tp_drv->max_x;
    conn_evt.data.tp_conn.max_y        = tp_drv->max_y;
    memcpy(conn_evt.data.tp_conn.product_id, tp_drv->product_id, sizeof(conn_evt.data.tp_conn.product_id));
    post_sample_event(&conn_evt);
    return true;
}

static void touch_task(void *arg)
{
    (void)arg;
    static bsp_tm2872_t s_tp_bsp;
    static tm2872_t     s_tp_drv;

    bool online = touch_try_connect(&s_tp_bsp, &s_tp_drv, true);
    uint32_t last_reconnect_ms = bsp_board_millis();
    uint32_t last_move_log_ms  = 0;
    uint8_t prev_fingers = 0;
    bool prev_sw1 = false;

    TickType_t last_wake = xTaskGetTickCount();
    const TickType_t period_ticks = pdMS_TO_TICKS(APP_TOUCH_POLL_PERIOD_MS);

    for (;;) {
        vTaskDelayUntil(&last_wake, (period_ticks > 0) ? period_ticks : 1);
        uint32_t now_ms = bsp_board_millis();

        if (!online) {
            if ((uint32_t)(now_ms - last_reconnect_ms) >= APP_TOUCH_RECONNECT_MS) {
                last_reconnect_ms = now_ms;
                online = touch_try_connect(&s_tp_bsp, &s_tp_drv, false);
                last_wake = xTaskGetTickCount(); /* 重连耗时后重对齐周期基准 */
            }
            continue;
        }

        tm2872_sample_t sample;
        tm2872_status_t st = tm2872_read_sample(&s_tp_drv, &sample);
        if (st < 0) {
            ESP_LOGW(TAG, "TM2872 bus read error (%d), entering reconnect state", (int)st);
            online = false;
            last_reconnect_ms = now_ms;
            app_event_t err_evt = {
                .type         = APP_EVT_TP_ERROR,
                .timestamp_ms = now_ms,
            };
            err_evt.data.error_code = st;
            post_sample_event(&err_evt);
            continue;
        }

        /* 持续发布最新样本刷新时间戳，并在有效触控/按键变化时输出串口观测日志 */
        app_event_t smp_evt = {
            .type         = APP_EVT_TP_SAMPLE,
            .timestamp_ms = now_ms,
        };
        smp_evt.data.tp_sample = sample;
        post_sample_event(&smp_evt);

        if (sample.touch_count > 0 || prev_fingers > 0 || sample.sw1_pressed != prev_sw1) {
            if (sample.touch_count > 0) {
                /* 按下瞬间或每 150ms 限流打印一次移动日志，避免 115200 串口阻塞拖慢 100Hz 采样 */
                if (prev_fingers == 0 || (uint32_t)(now_ms - last_move_log_ms) >= 150U) {
                    last_move_log_ms = now_ms;
                    tm2872_finger_t pf = {0};
                    uint8_t slot = 0;
                    tm2872_get_primary_finger(&sample, &pf, &slot);
                    uint16_t sx = 0, sy = 0;
                    tm2872_map_to_screen(&s_tp_drv, &sample, BOARD_LCD_H_RES, BOARD_LCD_V_RES, &sx, &sy);
                    ESP_LOGI(TAG, "TP n=%u s%u raw=(%4u,%4u) z=%3u lcd=(%3u,%3u) d=(%+4d,%+4d) sw1=%u",
                             sample.touch_count, slot,
                             pf.x, pf.y, pf.z,
                             sx, sy, sample.rel_dx, sample.rel_dy,
                             sample.sw1_pressed ? 1U : 0U);
                }
            } else if (prev_fingers > 0) {
                ESP_LOGI(TAG, "TP released | sw1=%u", sample.sw1_pressed ? 1U : 0U);
            }
            if (sample.sw1_pressed != prev_sw1) {
                ESP_LOGI(TAG, "SW1 -> %s", sample.sw1_pressed ? "PRESSED" : "RELEASED");
            }
            prev_fingers = sample.touch_count;
            prev_sw1     = sample.sw1_pressed;
        }
    }
}

/* ==========================================================================
 * 任务 2：状态机唯一写入者与快照发布任务 (control_task)
 * ========================================================================== */

static void control_task(void *arg)
{
    (void)arg;
    static app_state_t s_state;
    app_state_init(&s_state);
    xQueueOverwrite(s_snapshot_queue, &s_state);

    uint32_t next_report_ms = bsp_board_millis() + APP_MONITOR_REPORT_PERIOD_MS;

    for (;;) {
        uint32_t now_ms = bsp_board_millis();
        uint32_t wait_ms = (next_report_ms > now_ms) ? (next_report_ms - now_ms) : 1U;
        TickType_t wait_ticks = pdMS_TO_TICKS(wait_ms);
        if (wait_ticks == 0) {
            wait_ticks = 1;
        }

        app_event_t evt;
        if (xQueueReceive(s_event_queue, &evt, wait_ticks) == pdTRUE) {
            app_state_handle_event(&s_state, &evt);
            /* 排空当前批次剩余消息后再统一覆盖发布，减少高频切变开销 */
            while (xQueueReceive(s_event_queue, &evt, 0) == pdTRUE) {
                app_state_handle_event(&s_state, &evt);
            }
            xQueueOverwrite(s_snapshot_queue, &s_state);
        }

        now_ms = bsp_board_millis();
        if ((int32_t)(now_ms - next_report_ms) >= 0) {
            uint32_t drops = atomic_load(&s_queue_drops);
            app_state_periodic_check(&s_state, now_ms, APP_TOUCH_STALE_TIMEOUT_MS, drops);
            xQueueOverwrite(s_snapshot_queue, &s_state);

            ESP_LOGD(TAG, "Diag: page=%u link=%u err=%lu timeout=%lu drop=%lu",
                     (unsigned)s_state.active_page, (unsigned)s_state.tp_link,
                     (unsigned long)s_state.tp_read_error_count,
                     (unsigned long)s_state.tp_timeout_count,
                     (unsigned long)s_state.queue_drop_count);
            next_report_ms = now_ms + APP_MONITOR_REPORT_PERIOD_MS;
        }
    }
}

/* ==========================================================================
 * 任务 3：ST7789 独占显示渲染任务 (display_task)
 * ========================================================================== */

#define CANVAS_HEADER_H     46U
#define SNAKE_ARENA_BG      SNAKE_BACKGROUND

typedef struct {
    char     lines[8][34];
    uint16_t colors[8];
    bool     valid;
    bool     radar_dot_valid;
    uint16_t radar_dot_x;
    uint16_t radar_dot_y;
} dashboard_cache_t;

typedef struct {
    bool               valid;
    app_page_t         page;
    app_tp_orient_t    orient;
    app_shortcut_key_t held;
    uint8_t            sub_state;
} hud_bar_cache_t;

static void render_shortcut_bar_hud(st7789_t *lcd, hud_bar_cache_t *hud,
                                    const app_state_t *snap, uint8_t sub_state)
{
    if (hud->valid &&
        hud->page == snap->active_page &&
        hud->orient == snap->tp_orient &&
        hud->held == snap->shortcut_held &&
        hud->sub_state == sub_state) {
        return;
    }

    hud->valid     = true;
    hud->page      = snap->active_page;
    hud->orient    = snap->tp_orient;
    hud->held      = snap->shortcut_held;
    hud->sub_state = sub_state;

    const char *act_str = "ACT:CLR";
    if (snap->active_page == APP_PAGE_DASHBOARD) {
        act_str = "CLR ERR";
    } else if (snap->active_page == APP_PAGE_SNAKE) {
        if (sub_state == (uint8_t)SNAKE_STATE_PLAYING) {
            act_str = "ACT:PAUS";
        } else if (sub_state == (uint8_t)SNAKE_STATE_GAME_OVER) {
            act_str = "ACT:RTRY";
        } else {
            act_str = "ACT:PLAY";
        }
    } else {
        act_str = "ACT:COLR";
    }

    const char *labels[3] = {
        "PAGE >>",
        act_str,
        app_tp_orient_name(snap->tp_orient)
    };
    const app_shortcut_key_t keys[3] = {
        APP_SHORTCUT_PAGE,
        APP_SHORTCUT_ACTION,
        APP_SHORTCUT_ORIENT
    };

    st7789_draw_line(lcd, 0, APP_HUD_BAR_Y, lcd->width - 1U, APP_HUD_BAR_Y, ST7789_LIGHTBLUE);
    for (uint8_t i = 0; i < 3U; i++) {
        uint16_t bx = (uint16_t)(i * 80U);
        bool active = (snap->shortcut_held == keys[i]);
        uint16_t bg = active ? ST7789_YELLOW : ST7789_DARKBLUE;
        uint16_t fg = active ? ST7789_BLACK  : ST7789_WHITE;
        st7789_fill_rect(lcd, bx, APP_HUD_BAR_Y + 1U, 79U, APP_HUD_BAR_H - 1U, bg);
        if (i < 2U) {
            st7789_draw_line(lcd, (uint16_t)(bx + 79U), APP_HUD_BAR_Y + 1U,
                             (uint16_t)(bx + 79U), lcd->height - 1U, ST7789_BLACK);
        }
        st7789_draw_string(lcd, (uint16_t)(bx + 10U), APP_HUD_BAR_Y + 4U, labels[i], fg, bg, 12, false);
    }
}

static void draw_cached_line(st7789_t *lcd, dashboard_cache_t *cache, size_t idx,
                             uint16_t x, uint16_t y, const char *text,
                             uint16_t fg, uint8_t font_size)
{
    if (cache->valid && cache->colors[idx] == fg && strcmp(cache->lines[idx], text) == 0) {
        return; /* 内容与颜色均未变，0 SPI 开销直接跳过 */
    }
    snprintf(cache->lines[idx], sizeof(cache->lines[idx]), "%s", text);
    cache->colors[idx] = fg;
    st7789_draw_string(lcd, x, y, text, fg, ST7789_BLACK, font_size, false);
}

/* 仪表盘右下角 1:1 迷你触控雷达框，用于直观验证镜像与快捷栏分区 */
#define RADAR_X     176U
#define RADAR_Y     214U
#define RADAR_W     54U
#define RADAR_H1    60U
#define RADAR_H_BAR 18U

static void render_dashboard_static(st7789_t *lcd, dashboard_cache_t *cache)
{
    memset(cache, 0, sizeof(*cache));
    st7789_fill_rect(lcd, 0, 0, lcd->width, APP_HUD_BAR_Y, ST7789_BLACK);
    st7789_fill_rect(lcd, 0, 0, lcd->width, 26, ST7789_DARKBLUE);
    st7789_draw_string(lcd, 10, 5, "ESP32-S3 1:1 TOUCH", ST7789_WHITE, ST7789_DARKBLUE, 16, false);
    st7789_draw_line(lcd, 0, 27, lcd->width - 1U, 27, ST7789_LIGHTBLUE);
    st7789_draw_line(lcd, 8, 98, lcd->width - 9U, 98, ST7789_DARKGRAY);

    st7789_draw_rect(lcd, RADAR_X, RADAR_Y, RADAR_W, RADAR_H1, ST7789_DARKGRAY);
    st7789_draw_rect(lcd, RADAR_X, RADAR_Y + RADAR_H1, RADAR_W, RADAR_H_BAR, ST7789_DARKBLUE);
    st7789_draw_string(lcd, 8, 256, "1xSW1 / RightBar: Flip DIR", ST7789_GRAY, ST7789_BLACK, 12, false);
    st7789_draw_string(lcd, 8, 274, "LeftBar / 2xSW1 : Snake >>", ST7789_LIGHTBLUE, ST7789_BLACK, 12, false);
}

static void render_dashboard_dynamic(st7789_t *lcd, dashboard_cache_t *cache,
                                     const app_state_t *snap, bool is_stale)
{
    char buf[34];

    if (snap->tp_link == APP_LINK_READY && !is_stale) {
        snprintf(buf, sizeof(buf), "LINK: READY 0x%02X %-8s",
                 snap->tp_i2c_addr, tm2872_xport_name(snap->tp_xport));
        draw_cached_line(lcd, cache, 0, 8, 34, buf, ST7789_GREEN, 16);
    } else if (is_stale) {
        draw_cached_line(lcd, cache, 0, 8, 34, "LINK: STALE TIMEOUT      ", ST7789_ORANGE, 16);
    } else {
        draw_cached_line(lcd, cache, 0, 8, 34, "LINK: OFFLINE (SCANNING) ", ST7789_RED, 16);
    }

    snprintf(buf, sizeof(buf), "ID  : %-16s", snap->tp_product_id[0] ? snap->tp_product_id : "--");
    draw_cached_line(lcd, cache, 1, 8, 54, buf, ST7789_LIGHTBLUE, 16);

    snprintf(buf, sizeof(buf), "MAX : %4u x %-4u %s",
             snap->tp_max_x, snap->tp_max_y, snap->tp_pins_swapped ? "SWAP" : "400K");
    draw_cached_line(lcd, cache, 2, 8, 74, buf, ST7789_WHITE, 16);

    snprintf(buf, sizeof(buf), "FINGERS: %u   SW1: %-4s",
             snap->tp_latest.touch_count,
             snap->tp_latest.sw1_pressed ? "DOWN" : "UP  ");
    draw_cached_line(lcd, cache, 3, 8, 106, buf,
                     snap->tp_latest.sw1_pressed ? ST7789_MAGENTA : ST7789_YELLOW, 16);

    if (snap->tp_primary_valid) {
        snprintf(buf, sizeof(buf), "RAW X:%4u  Y:%4u  Z:%3u",
                 snap->tp_primary.x, snap->tp_primary.y, snap->tp_primary.z);
        draw_cached_line(lcd, cache, 4, 8, 128, buf, ST7789_CYAN, 16);
    } else {
        draw_cached_line(lcd, cache, 4, 8, 128, "RAW X: ---  Y: ---  Z: --", ST7789_GRAY, 16);
    }

    if (snap->map_in_screen) {
        snprintf(buf, sizeof(buf), "1:1 X:%4u  Y:%4u %-6s",
                 snap->map_x, snap->map_y, app_tp_orient_name(snap->tp_orient));
        draw_cached_line(lcd, cache, 5, 8, 150, buf, ST7789_GREEN, 16);
    } else if (snap->shortcut_zone != APP_SHORTCUT_NONE) {
        const char *zn = (snap->shortcut_zone == APP_SHORTCUT_PAGE) ? "PAGE" :
                         (snap->shortcut_zone == APP_SHORTCUT_ACTION) ? "ACT " : "DIR ";
        snprintf(buf, sizeof(buf), "BAR : [%s]       %-6s", zn, app_tp_orient_name(snap->tp_orient));
        draw_cached_line(lcd, cache, 5, 8, 150, buf, ST7789_YELLOW, 16);
    } else {
        snprintf(buf, sizeof(buf), "1:1 X: ---  Y: --- %-6s", app_tp_orient_name(snap->tp_orient));
        draw_cached_line(lcd, cache, 5, 8, 150, buf, ST7789_WHITE, 16);
    }

    snprintf(buf, sizeof(buf), "REL dX:%+4d dY:%+4d    ",
             snap->tp_latest.rel_dx, snap->tp_latest.rel_dy);
    draw_cached_line(lcd, cache, 6, 8, 174, buf, ST7789_WHITE, 16);

    snprintf(buf, sizeof(buf), "ERR:%3lu TMO:%3lu DRP:%3lu",
             (unsigned long)snap->tp_read_error_count,
             (unsigned long)snap->tp_timeout_count,
             (unsigned long)snap->queue_drop_count);
    draw_cached_line(lcd, cache, 7, 8, 222, buf, ST7789_GRAY, 12);

    /* 更新右下角 1:1 雷达光标点，便于肉眼秒查触摸镜像方向 */
    uint16_t nx = 0, ny = 0, dot_col = ST7789_GREEN;
    bool show_dot = false;
    if (!is_stale && snap->map_in_screen) {
        nx = (uint16_t)(RADAR_X + 2U + ((uint32_t)snap->map_x * (RADAR_W - 6U)) / (APP_MAP_SCREEN_W - 1U));
        ny = (uint16_t)(RADAR_Y + 2U + ((uint32_t)snap->map_y * (RADAR_H1 - 6U)) / (APP_MAP_SCREEN_H - 1U));
        show_dot = true;
    } else if (!is_stale && snap->shortcut_zone != APP_SHORTCUT_NONE) {
        uint8_t idx = (uint8_t)(snap->shortcut_zone - 1U);
        nx = (uint16_t)(RADAR_X + 8U + idx * 18U);
        ny = (uint16_t)(RADAR_Y + RADAR_H1 + 7U);
        dot_col  = ST7789_YELLOW;
        show_dot = true;
    }

    if (cache->radar_dot_valid && (!show_dot || cache->radar_dot_x != nx || cache->radar_dot_y != ny)) {
        st7789_fill_rect(lcd, cache->radar_dot_x, cache->radar_dot_y, 3U, 3U, ST7789_BLACK);
        cache->radar_dot_valid = false;
    }
    if (show_dot && (!cache->radar_dot_valid || cache->radar_dot_x != nx || cache->radar_dot_y != ny)) {
        st7789_fill_rect(lcd, nx, ny, 3U, 3U, dot_col);
        cache->radar_dot_x     = nx;
        cache->radar_dot_y     = ny;
        cache->radar_dot_valid = true;
    }

    cache->valid = true;
}

/* ==========================================================================
 * 页面 2：触控贪吃蛇（圆润蛇身 + 步间插值 + 条带差分 + 1:1 边缘准星）
 * ========================================================================== */

typedef struct {
    uint32_t      strip_hash[SNAKE_ARENA_H / SNAKE_STRIP_ROWS];
    bool          frame_valid;
    uint32_t      last_render_ms;
    char          prev_score_str[26];
    snake_state_t prev_banner_state;
    bool          cursor_valid;
    uint16_t      cursor_x;
    uint16_t      cursor_y;
} snake_view_cache_t;

static void render_snake_animation(st7789_t *lcd, const snake_game_t *game,
                                    snake_view_cache_t *vc, uint32_t now_ms)
{
    static uint16_t pixels[SNAKE_ARENA_W * SNAKE_STRIP_ROWS];
    if (vc->frame_valid && (uint32_t)(now_ms - vc->last_render_ms) < 20U) return;
    vc->last_render_ms = now_ms;
    bool frame_ok = true;
    for (uint16_t y = 0; y < SNAKE_ARENA_H; y += SNAKE_STRIP_ROWS) {
        snake_game_render_strip(game, now_ms, y, SNAKE_STRIP_ROWS, pixels);
        uint32_t hash = 2166136261U;
        for (size_t i = 0; i < SNAKE_ARENA_W * SNAKE_STRIP_ROWS; i++) {
            hash = (hash ^ pixels[i]) * 16777619U;
        }
        size_t row = y / SNAKE_STRIP_ROWS;
        if (!vc->frame_valid || hash != vc->strip_hash[row]) {
            if (st7789_draw_bitmap(lcd, SNAKE_ARENA_X, SNAKE_ARENA_Y + y,
                                    SNAKE_ARENA_W, SNAKE_STRIP_ROWS, pixels) == ESP_OK) {
                vc->strip_hash[row] = hash;
            } else {
                frame_ok = false;
            }
        }
    }
    vc->frame_valid = frame_ok;
}

static void render_snake_static(st7789_t *lcd, snake_view_cache_t *vc)
{
    memset(vc, 0, sizeof(*vc));
    vc->prev_banner_state = (snake_state_t)0xFF;

    st7789_fill_rect(lcd, 0, 0, lcd->width, APP_HUD_BAR_Y, ST7789_BLACK);
    st7789_fill_rect(lcd, 0, 0, lcd->width, 26, ST7789_DARKBLUE);
    st7789_draw_string(lcd, 8, 5, "SNAKE", ST7789_GREEN, ST7789_DARKBLUE, 16, false);

    st7789_draw_rect(lcd, SNAKE_ARENA_X - 2U, SNAKE_ARENA_Y - 2U,
                     SNAKE_ARENA_W + 4U, SNAKE_ARENA_H + 4U, ST7789_LIGHTBLUE);
    st7789_draw_rect(lcd, SNAKE_ARENA_X - 1U, SNAKE_ARENA_Y - 1U,
                     SNAKE_ARENA_W + 2U, SNAKE_ARENA_H + 2U, ST7789_DARKBLUE);
    st7789_fill_rect(lcd, SNAKE_ARENA_X, SNAKE_ARENA_Y, SNAKE_ARENA_W, SNAKE_ARENA_H, SNAKE_ARENA_BG);
}

static void render_snake_dynamic(st7789_t *lcd, snake_game_t *game, snake_view_cache_t *vc,
                                 const app_state_t *snap, bool is_stale,
                                 uint32_t now_ms, uint32_t *last_action_seq)
{
    if (*last_action_seq != snap->action_seq) {
        *last_action_seq = snap->action_seq;
        snake_game_on_action(game, now_ms);
    }

    bool valid_in_screen = (!is_stale && snap->tp_sample_valid && snap->map_in_screen);
    snake_game_on_touch(game, valid_in_screen, snap->map_x, snap->map_y, now_ms);
    snake_game_step(game, now_ms);

    /* 顶栏分数与最高分增量更新 */
    char score_str[26];
    snprintf(score_str, sizeof(score_str), "SCR:%4lu HI:%4lu",
             (unsigned long)game->score, (unsigned long)game->high_score);
    if (strcmp(vc->prev_score_str, score_str) != 0) {
        snprintf(vc->prev_score_str, sizeof(vc->prev_score_str), "%s", score_str);
        st7789_draw_string(lcd, 86, 5, score_str, ST7789_YELLOW, ST7789_DARKBLUE, 16, false);
    }

    /* 棋盘外缘 1:1 点对点准星游标：不侵入棋盘内部像素，实时反映手指绝对坐标 */
    if (valid_in_screen) {
        uint16_t cx = snap->map_x;
        uint16_t cy = snap->map_y;
        if (cx < SNAKE_ARENA_X) cx = SNAKE_ARENA_X;
        if (cx > SNAKE_ARENA_X + SNAKE_ARENA_W - 5U) cx = SNAKE_ARENA_X + SNAKE_ARENA_W - 5U;
        if (cy < SNAKE_ARENA_Y) cy = SNAKE_ARENA_Y;
        if (cy > SNAKE_ARENA_Y + SNAKE_ARENA_H - 5U) cy = SNAKE_ARENA_Y + SNAKE_ARENA_H - 5U;

        if (!vc->cursor_valid || vc->cursor_x != cx || vc->cursor_y != cy) {
            if (vc->cursor_valid) {
                st7789_fill_rect(lcd, vc->cursor_x, 29U, 5U, 2U, ST7789_BLACK);
                st7789_fill_rect(lcd, 4U, vc->cursor_y, 2U, 5U, ST7789_BLACK);
            }
            st7789_fill_rect(lcd, cx, 29U, 5U, 2U, ST7789_CYAN);
            st7789_fill_rect(lcd, 4U, cy, 2U, 5U, ST7789_CYAN);
            vc->cursor_x     = cx;
            vc->cursor_y     = cy;
            vc->cursor_valid = true;
        }
    } else if (vc->cursor_valid) {
        st7789_fill_rect(lcd, vc->cursor_x, 29U, 5U, 2U, ST7789_BLACK);
        st7789_fill_rect(lcd, 4U, vc->cursor_y, 2U, 5U, ST7789_BLACK);
        vc->cursor_valid = false;
    }

    bool state_changed = vc->prev_banner_state != game->state;
    if (state_changed) vc->frame_valid = false;
    if (game->state == SNAKE_STATE_PLAYING || state_changed) {
        render_snake_animation(lcd, game, vc, now_ms);
    }

    if (vc->prev_banner_state != game->state) {
        vc->prev_banner_state = game->state;
        if (game->state == SNAKE_STATE_READY) {
            st7789_fill_rect(lcd, 28U, 134U, 184U, 52U, ST7789_BLACK);
            st7789_draw_rect(lcd, 28U, 134U, 184U, 52U, ST7789_CYAN);
            st7789_draw_string(lcd, 44U, 143U, "SWIPE / 1:1 TAP", ST7789_CYAN, ST7789_BLACK, 16, false);
            st7789_draw_string(lcd, 52U, 165U, "TO START SNAKE!", ST7789_WHITE, ST7789_BLACK, 12, false);
        } else if (game->state == SNAKE_STATE_PAUSED) {
            st7789_fill_rect(lcd, 36U, 136U, 168U, 48U, ST7789_BLACK);
            st7789_draw_rect(lcd, 36U, 136U, 168U, 48U, ST7789_YELLOW);
            st7789_draw_string(lcd, 72U, 144U, "PAUSED", ST7789_YELLOW, ST7789_BLACK, 16, false);
            st7789_draw_string(lcd, 48U, 165U, "Swipe or Tap ACT:PLAY", ST7789_WHITE, ST7789_BLACK, 12, false);
        } else if (game->state == SNAKE_STATE_GAME_OVER) {
            st7789_fill_rect(lcd, 28U, 128U, 184U, 66U, ST7789_BLACK);
            st7789_draw_rect(lcd, 28U, 128U, 184U, 66U, ST7789_RED);
            st7789_draw_string(lcd, 54U, 136U, "GAME OVER", ST7789_RED, ST7789_BLACK, 24, false);
            st7789_draw_string(lcd, 44U, 170U, "Tap Arena / ACT:Retry", ST7789_WHITE, ST7789_BLACK, 12, false);
        }
    }
}

/* ==========================================================================
 * 页面 3：1:1 等比例触控画板页
 * ========================================================================== */

static const uint16_t k_canvas_palette[5] = {
    ST7789_GREEN, ST7789_CYAN, ST7789_YELLOW, ST7789_MAGENTA, ST7789_WHITE
};

static void render_canvas_static(st7789_t *lcd)
{
    st7789_fill_rect(lcd, 0, 0, lcd->width, APP_HUD_BAR_Y, ST7789_BLACK);
    st7789_fill_rect(lcd, 0, 0, lcd->width, 24, ST7789_DARKBLUE);
    st7789_draw_string(lcd, 8, 4, "1:1 CANVAS (1xSW1:CLR)", ST7789_WHITE, ST7789_DARKBLUE, 16, false);
    st7789_draw_line(lcd, 0, CANVAS_HEADER_H - 1U, lcd->width - 1U, CANVAS_HEADER_H - 1U, ST7789_DARKGRAY);
}

static void draw_thick_stroke(st7789_t *lcd, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t color)
{
    st7789_draw_line(lcd, x0, y0, x1, y1, color);
    if (y0 + 1U < lcd->height && y1 + 1U < lcd->height) {
        st7789_draw_line(lcd, x0, (uint16_t)(y0 + 1U), x1, (uint16_t)(y1 + 1U), color);
    }
}

typedef struct {
    bool active[TM2872_MAX_FINGERS];
    uint16_t x[TM2872_MAX_FINGERS];
    uint16_t y[TM2872_MAX_FINGERS];
    app_tp_orient_t orient;
} canvas_strokes_t;

static void render_canvas_dynamic(st7789_t *lcd, const app_state_t *snap, bool is_stale,
                                  uint32_t *last_clear_seq, canvas_strokes_t *strokes,
                                  char *prev_hdr)
{
    if (*last_clear_seq != snap->canvas_clear_seq) {
        *last_clear_seq = snap->canvas_clear_seq;
        memset(strokes, 0, sizeof(*strokes));
        st7789_fill_rect(lcd, 0, CANVAS_HEADER_H, lcd->width, APP_HUD_BAR_Y - CANVAS_HEADER_H, ST7789_BLACK);
    }

    if (strokes->orient != snap->tp_orient) {
        memset(strokes, 0, sizeof(*strokes));
        strokes->orient = snap->tp_orient;
    }
    if (!is_stale && snap->tp_sample_valid && snap->map_in_screen) {
        uint16_t sx = snap->map_x;
        uint16_t sy = snap->map_y;

        char pos_str[30];
        snprintf(pos_str, sizeof(pos_str), "1:1(%3u,%3u) N:%u %-6s",
                 sx, sy, snap->tp_latest.touch_count, app_tp_orient_name(snap->tp_orient));
        if (strcmp(prev_hdr, pos_str) != 0) {
            snprintf(prev_hdr, 30, "%s", pos_str);
            st7789_draw_string(lcd, 8, 26, pos_str, ST7789_YELLOW, ST7789_BLACK, 16, false);
        }

    }
    unsigned drawn = 0;
    for (uint8_t slot = 0; slot < TM2872_MAX_FINGERS; slot++) {
        uint16_t sx = 0, sy = 0;
        bool valid = !is_stale && snap->tp_sample_valid && !snap->touch_started_in_bar &&
                     drawn < 2U && app_map_finger(snap, &snap->tp_latest.fingers[slot], &sx, &sy);
        if (!valid || sy < CANVAS_HEADER_H + 2U || sx < 2U ||
            sx + 2U >= lcd->width || sy + 2U >= APP_HUD_BAR_Y) {
            strokes->active[slot] = false;
            continue;
        }
        uint16_t color = k_canvas_palette[(snap->canvas_color_idx + drawn) % 5U];
        drawn++;
        if (strokes->active[slot]) {
            draw_thick_stroke(lcd, strokes->x[slot], strokes->y[slot], sx, sy, color);
        } else {
            st7789_fill_rect(lcd, sx - 1U, sy - 1U, 3U, 3U, color);
        }
        strokes->active[slot] = true;
        strokes->x[slot] = sx;
        strokes->y[slot] = sy;
    }
}

static void display_task(void *arg)
{
    (void)arg;
    static bsp_st7789_t       s_lcd_bsp;
    static st7789_t           s_lcd_drv;
    static dashboard_cache_t  s_dash_cache;
    static snake_game_t       s_snake;
    static snake_view_cache_t s_snake_vc;
    static hud_bar_cache_t    s_hud_cache;
    static app_state_t        s_snap;
    static canvas_strokes_t   s_canvas_strokes;

    if (st7789_init(&s_lcd_drv, &s_lcd_bsp, ST7789_ROTATION_0) != ESP_OK) {
        ESP_LOGE(TAG, "ST7789 init failed, display_task suspended");
        vTaskSuspend(NULL);
    }

    snake_game_init(&s_snake, bsp_board_millis());

    app_page_t rendered_page  = APP_PAGE_COUNT;
    uint32_t   last_clear_seq = 0;
    uint32_t   last_act_seq   = 0;
    char       prev_canvas_hdr[30] = {0};

    TickType_t last_wake = xTaskGetTickCount();
    const TickType_t period_ticks = pdMS_TO_TICKS(APP_DISPLAY_REFRESH_PERIOD_MS);

    for (;;) {
        vTaskDelayUntil(&last_wake, (period_ticks > 0) ? period_ticks : 1);

        if (!app_get_snapshot(&s_snap)) {
            continue;
        }

        uint32_t now_ms = bsp_board_millis();
        if (s_snap.active_page != rendered_page) {
            rendered_page      = s_snap.active_page;
            last_clear_seq     = s_snap.canvas_clear_seq;
            last_act_seq       = s_snap.action_seq;
            memset(&s_canvas_strokes, 0, sizeof(s_canvas_strokes));
            prev_canvas_hdr[0] = '\0';
            s_hud_cache.valid  = false;

            if (rendered_page == APP_PAGE_DASHBOARD) {
                render_dashboard_static(&s_lcd_drv, &s_dash_cache);
            } else if (rendered_page == APP_PAGE_SNAKE) {
                if (s_snake.state == SNAKE_STATE_PLAYING) {
                    s_snake.state = SNAKE_STATE_PAUSED;
                }
                render_snake_static(&s_lcd_drv, &s_snake_vc);
            } else {
                render_canvas_static(&s_lcd_drv);
            }
        }

        bool is_stale = s_snap.tp_sample_valid &&
                        ((uint32_t)(now_ms - s_snap.tp_sampled_at_ms) > APP_TOUCH_STALE_TIMEOUT_MS);

        uint8_t sub_state = 0;
        if (rendered_page == APP_PAGE_DASHBOARD) {
            render_dashboard_dynamic(&s_lcd_drv, &s_dash_cache, &s_snap, is_stale);
        } else if (rendered_page == APP_PAGE_SNAKE) {
            render_snake_dynamic(&s_lcd_drv, &s_snake, &s_snake_vc,
                                 &s_snap, is_stale, now_ms, &last_act_seq);
            sub_state = (uint8_t)s_snake.state;
        } else {
            render_canvas_dynamic(&s_lcd_drv, &s_snap, is_stale, &last_clear_seq,
                                  &s_canvas_strokes, prev_canvas_hdr);
            sub_state = s_snap.canvas_color_idx;
        }

        render_shortcut_bar_hud(&s_lcd_drv, &s_hud_cache, &s_snap, sub_state);
    }
}

/* ==========================================================================
 * 初始化入口 (单次调用)
 * ========================================================================== */

bool app_tasks_init(void)
{
    if (s_event_queue || s_snapshot_queue) {
        return false;
    }

    s_event_queue    = xQueueCreate(APP_EVENT_QUEUE_LENGTH, sizeof(app_event_t));
    s_snapshot_queue = xQueueCreate(APP_SNAPSHOT_QUEUE_LENGTH, sizeof(app_state_t));
    if (!s_event_queue || !s_snapshot_queue) {
        ESP_LOGE(TAG, "Queue creation failed");
        return false;
    }

    BaseType_t r1 = xTaskCreatePinnedToCore(control_task, "app_ctrl",
                                            APP_TASK_STACK_CONTROL, NULL,
                                            APP_TASK_PRIO_CONTROL, NULL,
                                            APP_TASK_CORE_CONTROL);
    BaseType_t r2 = xTaskCreatePinnedToCore(touch_task, "app_touch",
                                            APP_TASK_STACK_TOUCH, NULL,
                                            APP_TASK_PRIO_TOUCH, NULL,
                                            APP_TASK_CORE_TOUCH);
    BaseType_t r3 = xTaskCreatePinnedToCore(display_task, "app_disp",
                                            APP_TASK_STACK_DISPLAY, NULL,
                                            APP_TASK_PRIO_DISPLAY, NULL,
                                            APP_TASK_CORE_DISPLAY);

    if (r1 != pdPASS || r2 != pdPASS || r3 != pdPASS) {
        ESP_LOGE(TAG, "Task creation failed (%d, %d, %d)", (int)r1, (int)r2, (int)r3);
        return false;
    }

    ESP_LOGI(TAG, "RTOS pipeline started (touch -> events -> control -> snapshot -> display)");
    return true;
}
