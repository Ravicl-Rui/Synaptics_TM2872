/**
 * @file snake_game.h
 * @brief 纯 C 无 RTOS/SPI 依赖的触控贪吃蛇游戏引擎（支持连续滑动 + 方案1 1:1 点对点点击双控）
 *
 * 参考设计：
 * - Esp32-Snake-Game (240x320 网格布局、增量脏格擦绘、动态提速曲线)
 * - ESP32_eSPI_snake (状态控制与防 180° 掉头自撞，升级为 2 级转向输入缓冲队列)
 */

#ifndef APP_SNAKE_GAME_H
#define APP_SNAKE_GAME_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 22x26 网格 (每格 10x10px -> 220x260px 棋盘，外加 2px 边框，居中置于 240x300 1:1 映射区内) */
#define SNAKE_CELL_PX           10U
#define SNAKE_GRID_W            22U
#define SNAKE_GRID_H            26U
#define SNAKE_MAX_LEN           (SNAKE_GRID_W * SNAKE_GRID_H)

#define SNAKE_ARENA_X           10U
#define SNAKE_ARENA_Y           34U
#define SNAKE_ARENA_W           (SNAKE_GRID_W * SNAKE_CELL_PX)
#define SNAKE_ARENA_H           (SNAKE_GRID_H * SNAKE_CELL_PX)

#define SNAKE_SWIPE_THRESH_PX   12
#define SNAKE_STRIP_ROWS        10U
#define SNAKE_BACKGROUND        0x0861U

typedef enum {
    SNAKE_DIR_UP = 0,
    SNAKE_DIR_RIGHT,
    SNAKE_DIR_DOWN,
    SNAKE_DIR_LEFT,
} snake_dir_t;

typedef enum {
    SNAKE_STATE_READY = 0,      /*!< 等待首次滑动/点击或 ACT 开局 */
    SNAKE_STATE_PLAYING,        /*!< 进行中 */
    SNAKE_STATE_PAUSED,         /*!< 暂停中 */
    SNAKE_STATE_GAME_OVER,      /*!< 撞墙或撞自身结束 */
} snake_state_t;

typedef enum {
    SNAKE_CELL_EMPTY = 0,
    SNAKE_CELL_BODY  = 1,
    SNAKE_CELL_HEAD  = 2,
    SNAKE_CELL_FOOD  = 3,
    SNAKE_CELL_BONUS = 4,
} snake_cell_t;

typedef struct {
    uint8_t x;
    uint8_t y;
} snake_pt_t;

typedef struct {
    snake_state_t state;
    snake_pt_t    body[SNAKE_MAX_LEN];
    snake_pt_t    previous_body[SNAKE_MAX_LEN];
    uint16_t      previous_length;
    uint16_t      length;
    snake_dir_t   dir;

    /* 2 级转向指令缓冲，确保高速连续 L/U 型滑动不吞键、不误自撞 */
    snake_dir_t   turn_q[2];
    uint8_t       turn_q_len;

    snake_pt_t    food;
    bool          bonus_active;
    snake_pt_t    bonus_food;
    uint8_t       bonus_ticks_left;
    uint16_t      apples_eaten;

    uint32_t      score;
    uint32_t      high_score;
    uint32_t      step_interval_ms;
    uint32_t      last_step_ms;
    uint32_t      rng_state;

    /* 触控手势与 1:1 点对点点击跟踪 */
    bool          touch_tracking;
    bool          swiped_in_stroke;
    uint16_t      anchor_x;
    uint16_t      anchor_y;
    uint32_t      touch_down_ms;
} snake_game_t;

void snake_game_init(snake_game_t *g, uint32_t seed);
void snake_game_reset_round(snake_game_t *g, uint32_t now_ms);
void snake_game_on_action(snake_game_t *g, uint32_t now_ms);
void snake_game_on_touch(snake_game_t *g, bool in_screen, uint16_t sx, uint16_t sy, uint32_t now_ms);
bool snake_game_step(snake_game_t *g, uint32_t now_ms);
void snake_game_build_grid(const snake_game_t *g, uint8_t out_grid[SNAKE_GRID_H][SNAKE_GRID_W]);
/* 逐条带合成圆润蛇身与步间动画；out_pixels 容量至少 SNAKE_ARENA_W * rows。 */
void snake_game_render_strip(const snake_game_t *g, uint32_t now_ms,
                             uint16_t y, uint16_t rows, uint16_t *out_pixels);

#ifdef __cplusplus
}
#endif

#endif /* APP_SNAKE_GAME_H */
