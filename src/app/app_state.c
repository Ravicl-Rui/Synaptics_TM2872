/**
 * @file app_state.c
 * @brief 纯 C 应用状态机实现（无任何 RTOS 头文件依赖）
 */

#include "app/app_state.h"
#include <string.h>

#define SW1_DOUBLE_CLICK_WINDOW_MS  380U
#define SHORTCUT_DEBOUNCE_MS        200U

const char *app_tp_orient_name(app_tp_orient_t orient)
{
    switch (orient) {
        case APP_TP_ORIENT_V_CW:   return "V-90CW";
        case APP_TP_ORIENT_V_CCW:  return "V-180 ";
        case APP_TP_ORIENT_V_MIRX: return "V-MIRX";
        case APP_TP_ORIENT_V_MIRY: return "V-MIRY";
        case APP_TP_ORIENT_H_NORM: return "H-NORM";
        case APP_TP_ORIENT_H_MIRX: return "H-MIRX";
        default:                   return "V-90CW";
    }
}

static void trigger_shortcut_action(app_state_t *state, app_shortcut_key_t key)
{
    if (key == APP_SHORTCUT_PAGE) {
        state->active_page = (app_page_t)((state->active_page + 1U) % APP_PAGE_COUNT);
    } else if (key == APP_SHORTCUT_ACTION) {
        if (state->active_page == APP_PAGE_DASHBOARD) {
            state->tp_read_error_count = 0;
            state->tp_timeout_count    = 0;
        } else if (state->active_page == APP_PAGE_SNAKE) {
            state->action_seq++;
        } else if (state->active_page == APP_PAGE_CANVAS) {
            state->canvas_color_idx = (uint8_t)((state->canvas_color_idx + 1U) % 5U);
        }
    } else if (key == APP_SHORTCUT_ORIENT) {
        state->tp_orient = (app_tp_orient_t)((state->tp_orient + 1U) % APP_TP_ORIENT_COUNT);
    }
}

/**
 * @brief 方案 1 核心几何变换：
 *        将 4029x2173 触摸板划分为严格 1:1 等比例主屏映射区 (240x300) + 多出 ~28% 长度的三键触控快捷栏
 */
static void update_scheme1_mapping(app_state_t *state, uint32_t now_ms)
{
    state->tp_primary_valid = tm2872_get_primary_finger(&state->tp_latest,
                                                        &state->tp_primary,
                                                        &state->tp_primary_slot);
    state->map_in_screen = false;
    state->shortcut_zone = APP_SHORTCUT_NONE;

    if (!state->tp_primary_valid || state->tp_max_x == 0U || state->tp_max_y == 0U) {
        state->prev_touch_down      = false;
        state->touch_started_in_bar = false;
        state->shortcut_held        = APP_SHORTCUT_NONE;
        return;
    }

    /* 统一提取触摸板长边 (4029) 与短边 (2173) 原始坐标 */
    uint32_t raw_long, raw_short, len_long, len_short;
    if (state->tp_max_x >= state->tp_max_y) {
        raw_long  = state->tp_primary.x;
        len_long  = state->tp_max_x;
        raw_short = state->tp_primary.y;
        len_short = state->tp_max_y;
    } else {
        raw_long  = state->tp_primary.y;
        len_long  = state->tp_max_y;
        raw_short = state->tp_primary.x;
        len_short = state->tp_max_x;
    }
    if (raw_long > len_long)   raw_long  = len_long;
    if (raw_short > len_short) raw_short = len_short;

    bool is_portrait = (state->tp_orient <= APP_TP_ORIENT_V_MIRY);
    if (is_portrait) {
        /* 竖放模式：短边(2173)对应屏幕宽 240px，长边前段(2716) 1:1 对应屏幕高 300px，尾部多出段作为三键触控栏 */
        uint32_t s = raw_short;
        uint32_t l = raw_long;
        if (state->tp_orient == APP_TP_ORIENT_V_CCW || state->tp_orient == APP_TP_ORIENT_V_MIRX) {
            s = len_short - s;
        }
        if (state->tp_orient == APP_TP_ORIENT_V_CCW || state->tp_orient == APP_TP_ORIENT_V_MIRY) {
            l = len_long - l;
        }

        uint32_t roi_long = (len_short * APP_MAP_SCREEN_H) / APP_MAP_SCREEN_W;
        if (roi_long == 0U || roi_long > len_long) {
            roi_long = len_long;
        }
        uint32_t guard_end = roi_long + (len_long - roi_long) / 14U;

        if (!state->touch_started_in_bar && l <= roi_long) {
            uint32_t sx = (s * (APP_MAP_SCREEN_W - 1U)) / len_short;
            uint32_t sy = (l * (APP_MAP_SCREEN_H - 1U)) / roi_long;
            state->map_x         = (uint16_t)((sx < APP_MAP_SCREEN_W) ? sx : (APP_MAP_SCREEN_W - 1U));
            state->map_y         = (uint16_t)((sy < APP_MAP_SCREEN_H) ? sy : (APP_MAP_SCREEN_H - 1U));
            state->map_in_screen = true;
        } else if (l > guard_end && len_long > guard_end) {
            if (s < len_short / 3U) {
                state->shortcut_zone = APP_SHORTCUT_PAGE;
            } else if (s < (len_short * 2U) / 3U) {
                state->shortcut_zone = APP_SHORTCUT_ACTION;
            } else {
                state->shortcut_zone = APP_SHORTCUT_ORIENT;
            }
        }
    } else {
        /* 横放模式：已修正 Synaptics RMI4 原生 Y=0 在底边的上下镜像问题 (v = len_short - raw_short) */
        uint32_t h = (state->tp_orient == APP_TP_ORIENT_H_MIRX) ? (len_long - raw_long) : raw_long;
        uint32_t v = len_short - raw_short;

        uint32_t roi_horiz = (len_short * APP_MAP_SCREEN_W) / APP_MAP_SCREEN_H;
        if (roi_horiz == 0U || roi_horiz > len_long) {
            roi_horiz = len_long;
        }
        uint32_t guard_end = roi_horiz + (len_long - roi_horiz) / 16U;

        if (!state->touch_started_in_bar && h <= roi_horiz) {
            uint32_t sx = (h * (APP_MAP_SCREEN_W - 1U)) / roi_horiz;
            uint32_t sy = (v * (APP_MAP_SCREEN_H - 1U)) / len_short;
            state->map_x         = (uint16_t)((sx < APP_MAP_SCREEN_W) ? sx : (APP_MAP_SCREEN_W - 1U));
            state->map_y         = (uint16_t)((sy < APP_MAP_SCREEN_H) ? sy : (APP_MAP_SCREEN_H - 1U));
            state->map_in_screen = true;
        } else if (h > guard_end && len_long > guard_end) {
            if (v < len_short / 3U) {
                state->shortcut_zone = APP_SHORTCUT_PAGE;
            } else if (v < (len_short * 2U) / 3U) {
                state->shortcut_zone = APP_SHORTCUT_ACTION;
            } else {
                state->shortcut_zone = APP_SHORTCUT_ORIENT;
            }
        }
    }

    /* 仅当手指刚落板就在快捷栏区域时才触发虚拟按键，防止游戏快滑/画线滑出底边时误触切页 */
    if (!state->prev_touch_down) {
        if (state->shortcut_zone != APP_SHORTCUT_NONE) {
            state->touch_started_in_bar = true;
            state->shortcut_held        = state->shortcut_zone;
            if ((uint32_t)(now_ms - state->last_shortcut_ms) >= SHORTCUT_DEBOUNCE_MS) {
                state->last_shortcut_ms = now_ms;
                trigger_shortcut_action(state, state->shortcut_zone);
            }
        } else {
            state->touch_started_in_bar = false;
            state->shortcut_held        = APP_SHORTCUT_NONE;
        }
    } else if (state->touch_started_in_bar) {
        state->shortcut_held = state->shortcut_zone;
    }

    state->prev_touch_down = true;
}

bool app_map_finger(const app_state_t *state, const tm2872_finger_t *finger,
                    uint16_t *out_x, uint16_t *out_y)
{
    if (!state || !finger || !finger->valid || !out_x || !out_y) {
        return false;
    }
    /* 独立临时状态复用同一套几何变换；快捷栏动作只会改变此局部副本。 */
    app_state_t mapped = {0};
    mapped.tp_orient = state->tp_orient;
    mapped.tp_max_x = state->tp_max_x;
    mapped.tp_max_y = state->tp_max_y;
    mapped.tp_latest.fingers[0] = *finger;
    mapped.tp_latest.touch_count = 1U;
    update_scheme1_mapping(&mapped, 0U);
    if (!mapped.map_in_screen) {
        return false;
    }
    *out_x = mapped.map_x;
    *out_y = mapped.map_y;
    return true;
}

void app_state_init(app_state_t *state)
{
    if (!state) {
        return;
    }
    memset(state, 0, sizeof(*state));
    state->active_page = APP_PAGE_DASHBOARD;
    state->tp_link     = APP_LINK_OFFLINE;
    state->tp_orient   = APP_TP_ORIENT_V_CCW;
}

void app_state_handle_event(app_state_t *state, const app_event_t *evt)
{
    if (!state || !evt) {
        return;
    }

    switch (evt->type) {
        case APP_EVT_TP_CONNECTED:
            state->tp_link         = APP_LINK_READY;
            state->tp_i2c_addr     = evt->data.tp_conn.i2c_addr;
            state->tp_pins_swapped = evt->data.tp_conn.pins_swapped;
            state->tp_xport        = evt->data.tp_conn.xport;
            state->tp_max_x        = evt->data.tp_conn.max_x;
            state->tp_max_y        = evt->data.tp_conn.max_y;
            memcpy(state->tp_product_id, evt->data.tp_conn.product_id, sizeof(state->tp_product_id));
            state->tp_sampled_at_ms = evt->timestamp_ms;
            state->tp_sample_valid  = true;
            break;

        case APP_EVT_TP_SAMPLE: {
            state->tp_link          = APP_LINK_READY;
            state->tp_latest        = evt->data.tp_sample;
            state->tp_sampled_at_ms = evt->timestamp_ms;
            state->tp_sample_valid  = true;

            update_scheme1_mapping(state, evt->timestamp_ms);

            /* 微动按键 SW1 上升沿：双击切页；单击在仪表盘切镜像方向、贪吃蛇暂停/重开、画板清屏 */
            bool now_sw1 = evt->data.tp_sample.sw1_pressed;
            if (now_sw1 && !state->prev_sw1_pressed) {
                uint32_t dt = evt->timestamp_ms - state->last_sw1_press_ms;
                if (state->last_sw1_press_ms != 0U && dt <= SW1_DOUBLE_CLICK_WINDOW_MS) {
                    state->active_page = (app_page_t)((state->active_page + 1U) % APP_PAGE_COUNT);
                    state->last_sw1_press_ms = 0U;
                } else {
                    if (state->active_page == APP_PAGE_DASHBOARD) {
                        state->tp_orient = (app_tp_orient_t)((state->tp_orient + 1U) % APP_TP_ORIENT_COUNT);
                    } else if (state->active_page == APP_PAGE_SNAKE) {
                        state->action_seq++;
                    } else if (state->active_page == APP_PAGE_CANVAS) {
                        state->canvas_clear_seq++;
                    }
                    state->last_sw1_press_ms = evt->timestamp_ms;
                }
            }
            state->prev_sw1_pressed = now_sw1;
            break;
        }

        case APP_EVT_TP_ERROR:
            state->tp_link = APP_LINK_ERROR;
            state->tp_sample_valid = false;
            state->tp_read_error_count++;
            break;

        case APP_EVT_PAGE_REQUEST:
            if (evt->data.req_page < APP_PAGE_COUNT) {
                state->active_page = evt->data.req_page;
            }
            break;

        default:
            break;
    }
}

void app_state_periodic_check(app_state_t *state, uint32_t now_ms, uint32_t stale_timeout_ms, uint32_t drop_total)
{
    if (!state) {
        return;
    }
    state->queue_drop_count = drop_total;
    if (state->tp_sample_valid && (uint32_t)(now_ms - state->tp_sampled_at_ms) > stale_timeout_ms) {
        state->tp_timeout_count++;
    }
}
