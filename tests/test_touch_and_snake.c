/* Host regression: compile with TinyCC, no ESP-IDF hardware required. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "app/app_state.h"
#include "app/snake_game.h"
/* Exercise the actual private F11 decoder with synthetic HID payloads. */
#include "../src/drivers/tm2872.c"

static void test_multitouch(void)
{
    tm2872_t dev = {0};
    tm2872_sample_t sample = {0};
    dev.f11_fingers = 5;
    uint8_t packet[27] = {0};
    packet[0] = 1; packet[1] = 1; /* slots 0 and 4, not just adjacent slots */
    packet[2] = 40; packet[3] = 50; packet[6] = 40;
    packet[22] = 80; packet[23] = 60; packet[26] = 50;
    parse_f11_bytes(&dev, packet, sizeof(packet), &sample);
    assert(sample.touch_count == 2);
    assert(sample.fingers[0].valid && sample.fingers[4].valid);
    assert(sample.fingers[0].x != sample.fingers[4].x);
    packet[0] = 0;
    parse_f11_bytes(&dev, packet, sizeof(packet), &sample);
    uint8_t slot = 0;
    tm2872_finger_t finger;
    assert(sample.touch_count == 1 && !sample.fingers[0].valid);
    assert(tm2872_get_primary_finger(&sample, &finger, &slot) && slot == 4);

    app_state_t state;
    app_state_init(&state);
    assert(state.tp_orient == APP_TP_ORIENT_V_CCW);
    state.tp_max_x = 4029; state.tp_max_y = 2173;
    tm2872_finger_t a = {0}, b = {0};
    a.valid = b.valid = true;
    a.x = 2800; a.y = 1500; b.x = 2300; b.y = 800;
    uint16_t ax, ay, bx, by;
    assert(app_map_finger(&state, &a, &ax, &ay));
    assert(app_map_finger(&state, &b, &bx, &by));
    assert(ax < bx && ay < by);
    assert(state.active_page == APP_PAGE_DASHBOARD && state.tp_orient == APP_TP_ORIENT_V_CCW);
    a.valid = false;
    assert(!app_map_finger(&state, &a, &ax, &ay));
    b.x = 0; /* V-180 shortcut region must not turn into a canvas stroke */
    assert(!app_map_finger(&state, &b, &bx, &by));
}

static snake_game_t demo;
static uint16_t frame[SNAKE_ARENA_W * SNAKE_ARENA_H];
static void render_frame(uint32_t now)
{
    for (uint16_t y = 0; y < SNAKE_ARENA_H; y += SNAKE_STRIP_ROWS) {
        snake_game_render_strip(&demo, now, y, SNAKE_STRIP_ROWS, frame + y * SNAKE_ARENA_W);
    }
}

int main(int argc, char **argv)
{
    test_multitouch();
    snake_game_t game;
    snake_game_init(&game, 1);
    snake_game_on_touch(&game, true, 100, 100, 0);
    snake_game_on_touch(&game, true, 100, 60, 20);
    assert(game.state == SNAKE_STATE_PLAYING);
    uint8_t old_y = game.body[0].y;
    assert(snake_game_step(&game, 200));
    assert(game.dir == SNAKE_DIR_UP && game.body[0].y == old_y - 1);
    assert(game.previous_body[0].y == old_y);
    snake_game_on_action(&game, 210);
    assert(game.state == SNAKE_STATE_PAUSED && !snake_game_step(&game, 500));

    snake_game_init(&demo, 2);
    demo.state = SNAKE_STATE_PLAYING;
    demo.length = demo.previous_length = 16;
    demo.last_step_ms = 0; demo.step_interval_ms = 145;
    for (uint16_t i = 0; i < demo.length; i++) {
        demo.body[i].x = i < 8 ? (uint8_t)(16 - i) : 9;
        demo.body[i].y = i < 8 ? 10 : (uint8_t)(10 + i - 7);
    }
    for (uint16_t i = 0; i < demo.length; i++) {
        demo.previous_body[i] = demo.body[i + 1 < demo.length ? i + 1 : i];
    }
    demo.food.x = 18; demo.food.y = 6;
    render_frame(0);
    uint16_t first[SNAKE_ARENA_W * SNAKE_STRIP_ROWS];
    memcpy(first, frame + 10 * SNAKE_CELL_PX * SNAKE_ARENA_W, sizeof(first));
    render_frame(72);
    assert(memcmp(first, frame + 10 * SNAKE_CELL_PX * SNAKE_ARENA_W, sizeof(first)) != 0);
    uint16_t guarded[SNAKE_ARENA_W * SNAKE_STRIP_ROWS + 2];
    guarded[0] = 0x1234; guarded[sizeof(guarded) / sizeof(guarded[0]) - 1] = 0x5678;
    guarded[1 + SNAKE_ARENA_W * 5] = 0xABCD;
    snake_game_render_strip(&demo, 72, 255, 10, guarded + 1);
    assert(guarded[0] == 0x1234 && guarded[sizeof(guarded) / sizeof(guarded[0]) - 1] == 0x5678);
    assert(guarded[1 + SNAKE_ARENA_W * 5] == 0xABCD);
    if (argc > 1) {
        FILE *f = fopen(argv[1], "wb");
        assert(f);
        for (uint32_t t = 0; t <= 140; t += 20) {
            render_frame(t);
            assert(fwrite(frame, sizeof(frame), 1, f) == 1);
        }
        fclose(f);
    }
    puts("PASS: slots 0+4, release, V-180 two-point mapping, swipe/pause, interpolation, strip bounds");
    return 0;
}
