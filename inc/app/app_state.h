/**
 * @file app_state.h
 * @brief 纯 C 无 RTOS 依赖的应用状态机与一致性快照定义（由 control_task 独占写入）
 */

#ifndef APP_STATE_H
#define APP_STATE_H

#include <stdbool.h>
#include <stdint.h>
#include "drivers/tm2872.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 方案 1 屏幕逻辑分区：上方 240x300 为严格 1:1 等比例点对点映射区，底部 240x20 为触控快捷栏 HUD */
#define APP_MAP_SCREEN_W    240U
#define APP_MAP_SCREEN_H    300U
#define APP_HUD_BAR_Y       300U
#define APP_HUD_BAR_H       20U

typedef enum {
    APP_PAGE_DASHBOARD = 0,     /*!< 硬件与 1:1 映射诊断页（默认页：SW1 单击切方向、快捷栏切页） */
    APP_PAGE_SNAKE     = 1,     /*!< 触控贪吃蛇游戏页（连续滑动 + 1:1 点对点点击双控） */
    APP_PAGE_CANVAS    = 2,     /*!< 1:1 等比例触控画板页（快捷栏 ACT 换色、SW1 单击清屏） */
    APP_PAGE_COUNT
} app_page_t;

typedef enum {
    APP_TP_ORIENT_V_CW   = 0,   /*!< 竖放顺时针 90°（正触无镜像） */
    APP_TP_ORIENT_V_CCW  = 1,   /*!< V-180，默认方向（用户于 2026-12-08 确认） */
    APP_TP_ORIENT_V_MIRX = 2,   /*!< 竖放左右镜像校准（适配背触或水平翻转） */
    APP_TP_ORIENT_V_MIRY = 3,   /*!< 竖放上下镜像校准（适配背触或垂直翻转） */
    APP_TP_ORIENT_H_NORM = 4,   /*!< 横放正触（已修正 RMI4 原生 Y 轴上下颠倒） */
    APP_TP_ORIENT_H_MIRX = 5,   /*!< 横放左右镜像校准 */
    APP_TP_ORIENT_COUNT
} app_tp_orient_t;

typedef enum {
    APP_SHORTCUT_NONE   = 0,
    APP_SHORTCUT_PAGE   = 1,    /*!< 快捷栏左键：切换页面 (Dashboard -> Snake -> Canvas) */
    APP_SHORTCUT_ACTION = 2,    /*!< 快捷栏中键：当前页操作 (暂停/重开/换画笔色/清零计数) */
    APP_SHORTCUT_ORIENT = 3,    /*!< 快捷栏右键：切换触摸板镜像/旋转预设 */
} app_shortcut_key_t;

typedef enum {
    APP_LINK_OFFLINE = 0,
    APP_LINK_CONNECTING,
    APP_LINK_READY,
    APP_LINK_ERROR,
} app_link_state_t;

typedef enum {
    APP_EVT_NONE = 0,
    APP_EVT_TP_CONNECTED,
    APP_EVT_TP_SAMPLE,
    APP_EVT_TP_ERROR,
    APP_EVT_PAGE_REQUEST,
} app_event_type_t;

typedef struct {
    app_event_type_t type;
    uint32_t         timestamp_ms;
    union {
        struct {
            uint8_t        i2c_addr;
            bool           pins_swapped;
            tm2872_xport_t xport;
            uint16_t       max_x;
            uint16_t       max_y;
            char           product_id[16];
        } tp_conn;

        tm2872_sample_t    tp_sample;
        int32_t            error_code;
        app_page_t         req_page;
    } data;
} app_event_t;

/* 单元素覆盖队列发布的完整一致性快照 */
typedef struct {
    app_page_t       active_page;
    app_link_state_t tp_link;
    bool             tp_sample_valid;
    uint8_t          tp_i2c_addr;
    bool             tp_pins_swapped;
    tm2872_xport_t   tp_xport;
    uint16_t         tp_max_x;
    uint16_t         tp_max_y;
    char             tp_product_id[16];

    tm2872_sample_t  tp_latest;
    uint32_t         tp_sampled_at_ms;
    uint32_t         tp_read_error_count;
    uint32_t         tp_timeout_count;
    uint32_t         queue_drop_count;

    /* 方案 1：1:1 等比例点对点映射 + 多出 ~28% 触控快捷栏状态 */
    app_tp_orient_t    tp_orient;
    bool               tp_primary_valid;
    uint8_t            tp_primary_slot;
    tm2872_finger_t    tp_primary;
    bool               map_in_screen;
    uint16_t           map_x;
    uint16_t           map_y;
    app_shortcut_key_t shortcut_zone;
    app_shortcut_key_t shortcut_held;
    bool               prev_touch_down;
    bool               touch_started_in_bar;
    uint32_t           last_shortcut_ms;

    /* SW1 边沿、快捷动作序号与画板状态 */
    bool               prev_sw1_pressed;
    uint32_t           last_sw1_press_ms;
    uint32_t           action_seq;
    uint32_t           canvas_clear_seq;
    uint8_t            canvas_color_idx;
} app_state_t;

void app_state_init(app_state_t *state);
bool app_map_finger(const app_state_t *state, const tm2872_finger_t *finger,
                    uint16_t *out_x, uint16_t *out_y);
void app_state_handle_event(app_state_t *state, const app_event_t *evt);
void app_state_periodic_check(app_state_t *state, uint32_t now_ms, uint32_t stale_timeout_ms, uint32_t drop_Total);
const char *app_tp_orient_name(app_tp_orient_t orient);

#ifdef __cplusplus
}
#endif

#endif /* APP_STATE_H */
