/**
 * @file snake_game.c
 * @brief 纯 C 触控贪吃蛇游戏引擎实现（连续微滑动转向 + 1:1 点对点点击导向双模式融合）
 */

#include "app/snake_game.h"
#include <string.h>

#define SNAKE_BASE_INTERVAL_MS  145U
#define SNAKE_MIN_INTERVAL_MS   60U
#define SNAKE_TAP_MAX_MS        320U

static uint32_t snake_rand32(snake_game_t *g)
{
    uint32_t x = g->rng_state ? g->rng_state : 0x9E3779B9U;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g->rng_state = x;
    return x;
}

static bool is_opposite_dir(snake_dir_t a, snake_dir_t b)
{
    return ((a == SNAKE_DIR_UP && b == SNAKE_DIR_DOWN) ||
            (a == SNAKE_DIR_DOWN && b == SNAKE_DIR_UP) ||
            (a == SNAKE_DIR_LEFT && b == SNAKE_DIR_RIGHT) ||
            (a == SNAKE_DIR_RIGHT && b == SNAKE_DIR_LEFT));
}

static snake_dir_t effective_last_dir(const snake_game_t *g)
{
    if (g->turn_q_len > 0U) {
        return g->turn_q[g->turn_q_len - 1U];
    }
    return g->dir;
}

static void enqueue_turn(snake_game_t *g, snake_dir_t new_dir)
{
    snake_dir_t base = effective_last_dir(g);
    if (new_dir == base || is_opposite_dir(base, new_dir)) {
        return;
    }
    if (g->turn_q_len < 2U) {
        g->turn_q[g->turn_q_len++] = new_dir;
    } else {
        /* 队列满时更新最后一拍预输入 */
        if (!is_opposite_dir(g->turn_q[0], new_dir) && g->turn_q[0] != new_dir) {
            g->turn_q[1] = new_dir;
        }
    }
}

static bool cell_occupied(const snake_game_t *g, uint8_t x, uint8_t y, bool check_food)
{
    for (uint16_t i = 0; i < g->length; i++) {
        if (g->body[i].x == x && g->body[i].y == y) {
            return true;
        }
    }
    if (check_food && g->food.x == x && g->food.y == y) {
        return true;
    }
    if (check_food && g->bonus_active && g->bonus_food.x == x && g->bonus_food.y == y) {
        return true;
    }
    return false;
}

static bool spawn_item(snake_game_t *g, snake_pt_t *out_pt, bool avoid_existing_food)
{
    uint32_t start_idx = snake_rand32(g) % SNAKE_MAX_LEN;
    for (uint32_t k = 0; k < SNAKE_MAX_LEN; k++) {
        uint32_t idx = (start_idx + k * 7U) % SNAKE_MAX_LEN;
        uint8_t cx = (uint8_t)(idx % SNAKE_GRID_W);
        uint8_t cy = (uint8_t)(idx / SNAKE_GRID_W);
        if (!cell_occupied(g, cx, cy, avoid_existing_food)) {
            out_pt->x = cx;
            out_pt->y = cy;
            return true;
        }
    }
    return false;
}

void snake_game_reset_round(snake_game_t *g, uint32_t now_ms)
{
    if (!g) {
        return;
    }
    uint32_t best = g->high_score;
    uint32_t rng  = g->rng_state ^ (now_ms * 2654435761UL + 1U);

    memset(g, 0, sizeof(*g));
    g->high_score       = best;
    g->rng_state        = rng ? rng : 0x12345678U;
    g->state            = SNAKE_STATE_READY;
    g->length           = 4U;
    g->dir              = SNAKE_DIR_RIGHT;
    g->step_interval_ms = SNAKE_BASE_INTERVAL_MS;
    g->last_step_ms     = now_ms;

    uint8_t cx = SNAKE_GRID_W / 2U;
    uint8_t cy = SNAKE_GRID_H / 2U;
    for (uint16_t i = 0; i < g->length; i++) {
        g->body[i].x = (uint8_t)(cx - i);
        g->body[i].y = cy;
    }
    memcpy(g->previous_body, g->body, g->length * sizeof(g->body[0]));
    g->previous_length = g->length;
    spawn_item(g, &g->food, false);
}

void snake_game_init(snake_game_t *g, uint32_t seed)
{
    if (!g) {
        return;
    }
    memset(g, 0, sizeof(*g));
    g->rng_state = seed ? seed : 0xA5A5F00DU;
    snake_game_reset_round(g, seed);
}

void snake_game_on_action(snake_game_t *g, uint32_t now_ms)
{
    if (!g) {
        return;
    }
    if (g->state == SNAKE_STATE_READY || g->state == SNAKE_STATE_PAUSED) {
        g->state        = SNAKE_STATE_PLAYING;
        g->last_step_ms = now_ms;
    } else if (g->state == SNAKE_STATE_PLAYING) {
        g->state = SNAKE_STATE_PAUSED;
    } else if (g->state == SNAKE_STATE_GAME_OVER) {
        snake_game_reset_round(g, now_ms);
        g->state = SNAKE_STATE_PLAYING;
    }
}

static void steer_toward_1to1_point(snake_game_t *g, uint16_t sx, uint16_t sy)
{
    int32_t hx = (int32_t)SNAKE_ARENA_X + (int32_t)g->body[0].x * (int32_t)SNAKE_CELL_PX + (int32_t)(SNAKE_CELL_PX / 2U);
    int32_t hy = (int32_t)SNAKE_ARENA_Y + (int32_t)g->body[0].y * (int32_t)SNAKE_CELL_PX + (int32_t)(SNAKE_CELL_PX / 2U);
    int32_t dx = (int32_t)sx - hx;
    int32_t dy = (int32_t)sy - hy;

    snake_dir_t cur = effective_last_dir(g);
    if (cur == SNAKE_DIR_LEFT || cur == SNAKE_DIR_RIGHT) {
        /* 水平行进时：点在蛇头上方转 UP，点在蛇头下方转 DOWN（点对点直觉导向） */
        if (dy < -4) {
            enqueue_turn(g, SNAKE_DIR_UP);
        } else if (dy > 4) {
            enqueue_turn(g, SNAKE_DIR_DOWN);
        }
    } else {
        /* 垂直行进时：点在蛇头左侧转 LEFT，点在蛇头右侧转 RIGHT */
        if (dx < -4) {
            enqueue_turn(g, SNAKE_DIR_LEFT);
        } else if (dx > 4) {
            enqueue_turn(g, SNAKE_DIR_RIGHT);
        }
    }
}

void snake_game_on_touch(snake_game_t *g, bool in_screen, uint16_t sx, uint16_t sy, uint32_t now_ms)
{
    if (!g) {
        return;
    }
    g->rng_state ^= ((uint32_t)sx << 16) ^ ((uint32_t)sy << 4) ^ now_ms;

    if (!in_screen) {
        /* 抬手瞬间：若本次未发生滑动且为短按，触发 1:1 点对点点击导向或开局/重开 */
        if (g->touch_tracking) {
            if (!g->swiped_in_stroke && (uint32_t)(now_ms - g->touch_down_ms) <= SNAKE_TAP_MAX_MS) {
                if (g->state == SNAKE_STATE_GAME_OVER) {
                    snake_game_reset_round(g, now_ms);
                    g->state = SNAKE_STATE_PLAYING;
                } else if (g->state == SNAKE_STATE_READY || g->state == SNAKE_STATE_PAUSED) {
                    g->state        = SNAKE_STATE_PLAYING;
                    g->last_step_ms = now_ms;
                    steer_toward_1to1_point(g, g->anchor_x, g->anchor_y);
                } else if (g->state == SNAKE_STATE_PLAYING) {
                    steer_toward_1to1_point(g, g->anchor_x, g->anchor_y);
                }
            }
            g->touch_tracking   = false;
            g->swiped_in_stroke = false;
        }
        return;
    }

    if (!g->touch_tracking) {
        g->touch_tracking   = true;
        g->swiped_in_stroke = false;
        g->anchor_x         = sx;
        g->anchor_y         = sy;
        g->touch_down_ms    = now_ms;
        return;
    }

    /* 连续滑动手势检测：手指每滑过 12px 立即触发一次转向并更新锚点，支持一笔画连续拐弯 */
    int32_t dx = (int32_t)sx - (int32_t)g->anchor_x;
    int32_t dy = (int32_t)sy - (int32_t)g->anchor_y;
    int32_t adx = (dx >= 0) ? dx : -dx;
    int32_t ady = (dy >= 0) ? dy : -dy;

    if (adx >= SNAKE_SWIPE_THRESH_PX || ady >= SNAKE_SWIPE_THRESH_PX) {
        snake_dir_t swipe_dir;
        if (adx >= ady) {
            swipe_dir = (dx > 0) ? SNAKE_DIR_RIGHT : SNAKE_DIR_LEFT;
        } else {
            swipe_dir = (dy > 0) ? SNAKE_DIR_DOWN : SNAKE_DIR_UP;
        }

        if (g->state == SNAKE_STATE_READY || g->state == SNAKE_STATE_PAUSED) {
            g->state        = SNAKE_STATE_PLAYING;
            g->last_step_ms = now_ms;
        }
        if (g->state == SNAKE_STATE_PLAYING) {
            enqueue_turn(g, swipe_dir);
        }

        g->anchor_x         = sx;
        g->anchor_y         = sy;
        g->swiped_in_stroke = true;
    }
}

bool snake_game_step(snake_game_t *g, uint32_t now_ms)
{
    if (!g || g->state != SNAKE_STATE_PLAYING) {
        return false;
    }
    if ((uint32_t)(now_ms - g->last_step_ms) < g->step_interval_ms) {
        return false;
    }
    g->last_step_ms = now_ms;

    if (g->turn_q_len > 0U) {
        g->dir = g->turn_q[0];
        g->turn_q[0] = g->turn_q[1];
        g->turn_q_len--;
    }

    int16_t nx = (int16_t)g->body[0].x;
    int16_t ny = (int16_t)g->body[0].y;
    if (g->dir == SNAKE_DIR_UP)         ny--;
    else if (g->dir == SNAKE_DIR_DOWN)  ny++;
    else if (g->dir == SNAKE_DIR_LEFT)  nx--;
    else if (g->dir == SNAKE_DIR_RIGHT) nx++;

    if (nx < 0 || nx >= (int16_t)SNAKE_GRID_W || ny < 0 || ny >= (int16_t)SNAKE_GRID_H) {
        g->state = SNAKE_STATE_GAME_OVER;
        return true;
    }

    bool eat_normal = ((uint8_t)nx == g->food.x && (uint8_t)ny == g->food.y);
    bool eat_bonus  = (g->bonus_active && (uint8_t)nx == g->bonus_food.x && (uint8_t)ny == g->bonus_food.y);
    bool grow       = (eat_normal || eat_bonus) && (g->length < SNAKE_MAX_LEN);

    /* 检查自撞（不增长时尾巴最后一节会在本步移走，允许追尾闭环走位） */
    uint16_t check_len = grow ? g->length : (uint16_t)(g->length - 1U);
    for (uint16_t i = 0; i < check_len; i++) {
        if (g->body[i].x == (uint8_t)nx && g->body[i].y == (uint8_t)ny) {
            g->state = SNAKE_STATE_GAME_OVER;
            return true;
        }
    }

    memcpy(g->previous_body, g->body, g->length * sizeof(g->body[0]));
    g->previous_length = g->length;
    if (grow) {
        g->length++;
    }
    for (uint16_t i = (uint16_t)(g->length - 1U); i > 0U; i--) {
        g->body[i] = g->body[i - 1U];
    }
    g->body[0].x = (uint8_t)nx;
    g->body[0].y = (uint8_t)ny;

    if (g->bonus_active) {
        if (eat_bonus) {
            g->score += 30U;
            g->bonus_active = false;
        } else if (g->bonus_ticks_left > 0U) {
            g->bonus_ticks_left--;
            if (g->bonus_ticks_left == 0U) {
                g->bonus_active = false;
            }
        }
    }

    if (eat_normal) {
        g->score += 10U;
        g->apples_eaten++;
        uint32_t dec = (uint32_t)g->apples_eaten * 5U;
        g->step_interval_ms = (SNAKE_BASE_INTERVAL_MS > SNAKE_MIN_INTERVAL_MS + dec)
                              ? (SNAKE_BASE_INTERVAL_MS - dec)
                              : SNAKE_MIN_INTERVAL_MS;
        spawn_item(g, &g->food, true);

        if ((g->apples_eaten % 5U) == 0U && !g->bonus_active) {
            if (spawn_item(g, &g->bonus_food, true)) {
                g->bonus_active     = true;
                g->bonus_ticks_left = 45U;
            }
        }
    }

    if (g->score > g->high_score) {
        g->high_score = g->score;
    }
    return true;
}

void snake_game_build_grid(const snake_game_t *g, uint8_t out_grid[SNAKE_GRID_H][SNAKE_GRID_W])
{
    memset(out_grid, SNAKE_CELL_EMPTY, SNAKE_GRID_H * SNAKE_GRID_W);
    if (!g) {
        return;
    }
    if (g->food.x < SNAKE_GRID_W && g->food.y < SNAKE_GRID_H) {
        out_grid[g->food.y][g->food.x] = SNAKE_CELL_FOOD;
    }
    if (g->bonus_active && g->bonus_food.x < SNAKE_GRID_W && g->bonus_food.y < SNAKE_GRID_H) {
        out_grid[g->bonus_food.y][g->bonus_food.x] = SNAKE_CELL_BONUS;
    }
    for (uint16_t i = 1U; i < g->length; i++) {
        if (g->body[i].x < SNAKE_GRID_W && g->body[i].y < SNAKE_GRID_H) {
            out_grid[g->body[i].y][g->body[i].x] = SNAKE_CELL_BODY;
        }
    }
    if (g->length > 0U && g->body[0].x < SNAKE_GRID_W && g->body[0].y < SNAKE_GRID_H) {
        out_grid[g->body[0].y][g->body[0].x] = SNAKE_CELL_HEAD;
    }
}

/* 合成小条带，避免为整屏分配 framebuffer；四个子像素采样柔化圆边。 */
typedef struct {
    uint16_t *pixels;
    int y;
    int rows;
} snake_strip_t;

static uint16_t blend565(uint16_t bg, uint16_t fg, unsigned coverage)
{
    unsigned r = (((bg >> 11) & 31U) * (4U - coverage) + ((fg >> 11) & 31U) * coverage) / 4U;
    unsigned g = (((bg >> 5) & 63U) * (4U - coverage) + ((fg >> 5) & 63U) * coverage) / 4U;
    unsigned b = ((bg & 31U) * (4U - coverage) + (fg & 31U) * coverage) / 4U;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static bool inside_capsule(int x, int y, int ax, int ay, int bx, int by, int radius)
{
    int dx = bx - ax, dy = by - ay;
    int px = x - ax, py = y - ay;
    int len2 = dx * dx + dy * dy;
    int dot = px * dx + py * dy;
    int r2 = radius * radius;
    if (len2 == 0 || dot <= 0) return px * px + py * py <= r2;
    if (dot >= len2) {
        px = x - bx; py = y - by;
        return px * px + py * py <= r2;
    }
    int cross = px * dy - py * dx;
    return (int64_t)cross * cross <= (int64_t)r2 * len2;
}

static void paint_capsule(snake_strip_t *strip, int ax, int ay, int bx, int by,
                           int radius, uint16_t color)
{
    int left = (ax < bx ? ax : bx) - radius;
    int right = (ax > bx ? ax : bx) + radius;
    int top = (ay < by ? ay : by) - radius;
    int bottom = (ay > by ? ay : by) + radius;
    if (left < 0) left = 0;
    if (right >= (int)SNAKE_ARENA_W) right = SNAKE_ARENA_W - 1;
    if (top < strip->y) top = strip->y;
    if (bottom >= strip->y + strip->rows) bottom = strip->y + strip->rows - 1;
    for (int y = top; y <= bottom; y++) {
        for (int x = left; x <= right; x++) {
            unsigned cover = 0;
            for (int sy = 1; sy <= 3; sy += 2) {
                for (int sx = 1; sx <= 3; sx += 2) {
                    cover += inside_capsule(x * 4 + sx, y * 4 + sy,
                                             ax * 4, ay * 4, bx * 4, by * 4, radius * 4);
                }
            }
            if (cover) {
                size_t index = (size_t)(y - strip->y) * SNAKE_ARENA_W + (size_t)x;
                strip->pixels[index] = blend565(strip->pixels[index], color, cover);
            }
        }
    }
}

static void animated_center(const snake_game_t *g, uint16_t index, uint32_t phase,
                             int *x, int *y)
{
    const snake_pt_t *current = &g->body[index];
    const snake_pt_t *previous = current;
    if (g->previous_length > 0U) {
        uint16_t old_index = index < g->previous_length ? index : (uint16_t)(g->previous_length - 1U);
        previous = &g->previous_body[old_index];
    }
    *x = ((int)previous->x * (int)(256U - phase) + (int)current->x * (int)phase) * SNAKE_CELL_PX / 256 + SNAKE_CELL_PX / 2;
    *y = ((int)previous->y * (int)(256U - phase) + (int)current->y * (int)phase) * SNAKE_CELL_PX / 256 + SNAKE_CELL_PX / 2;
}

void snake_game_render_strip(const snake_game_t *g, uint32_t now_ms,
                             uint16_t y, uint16_t rows, uint16_t *out_pixels)
{
    if (!g || !out_pixels || y >= SNAKE_ARENA_H || rows == 0U) return;
    if (rows > SNAKE_ARENA_H - y) rows = SNAKE_ARENA_H - y;
    for (size_t i = 0; i < (size_t)SNAKE_ARENA_W * rows; i++) out_pixels[i] = SNAKE_BACKGROUND;
    snake_strip_t strip = {out_pixels, y, rows};
    int fx = g->food.x * SNAKE_CELL_PX + 5;
    int fy = g->food.y * SNAKE_CELL_PX + 5;
    paint_capsule(&strip, fx - 1, fy, fx + 1, fy, 3, 0xF9C5U);
    paint_capsule(&strip, fx, fy - 3, fx + 2, fy - 4, 1, 0x5EE7U);
    if (g->bonus_active) {
        int bx = g->bonus_food.x * SNAKE_CELL_PX + 5;
        int by = g->bonus_food.y * SNAKE_CELL_PX + 5;
        paint_capsule(&strip, bx, by, bx, by, 4, 0xF81FU);
        paint_capsule(&strip, bx - 1, by - 1, bx, by - 1, 1, 0xFFE0U);
    }
    uint32_t phase = 256U;
    if (g->state == SNAKE_STATE_PLAYING && g->step_interval_ms > 0U) {
        uint32_t elapsed = now_ms - g->last_step_ms;
        if (elapsed < g->step_interval_ms) phase = elapsed * 256U / g->step_interval_ms;
    }
    /* 从尾向头连接圆角胶囊，取消每格之间的空隙。 */
    for (uint16_t n = g->length; n > 1U; n--) {
        int ax, ay, bx, by;
        animated_center(g, (uint16_t)(n - 1U), phase, &ax, &ay);
        animated_center(g, (uint16_t)(n - 2U), phase, &bx, &by);
        paint_capsule(&strip, ax, ay, bx, by, 4, 0x3E68U);
    }
    if (g->length > 0U) {
        int hx, hy;
        animated_center(g, 0U, phase, &hx, &hy);
        paint_capsule(&strip, hx, hy, hx, hy, 4, 0x8FE9U);
        int dx = 0, dy = 0;
        if (g->length > 1U) {
            int nx, ny;
            animated_center(g, 1U, phase, &nx, &ny);
            dx = hx - nx; dy = hy - ny;
        }
        bool horizontal = dx * dx >= dy * dy;
        int forward = horizontal ? (dx < 0 ? -1 : 1) : (dy < 0 ? -1 : 1);
        for (int side = -1; side <= 1; side += 2) {
            int ex = hx + (horizontal ? forward : side * 2);
            int ey = hy + (horizontal ? side * 2 : forward);
            paint_capsule(&strip, ex, ey, ex, ey, 1, 0xFFFFU);
        }
    }
}
