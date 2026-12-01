/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* SNAKE: steer with the key crosses (or OCT-/OCT+ for left/right), eat apples
 * to grow, avoid the walls and yourself. It starts slow and speeds up a level
 * at a time as the apples add up; hold PLAY to dash. Three lives: a crash
 * costs one and the snake starts again short, keeping the score and level.
 * The board is drawn from a cell grid; each step redraws only the new head,
 * the old head and the old tail. */
#include "edition.h"
#ifdef FM1_ARCADE
#include "arcade.h"
#include <string.h>

enum { COLS = 20, ROWS = 18, CELL = 12, MAX_LEN = COLS * ROWS, LIVES = 3, CRASH_FRAMES = 40 };
enum { EMPTY, BODY, HEAD, FOOD };
enum { RIGHT, DOWN, LEFT, UP };
enum { BOARD_A = RGB(18, 24, 38), BOARD_B = RGB(22, 30, 46), GREEN = RGB(70, 210, 110),
       GREEN_DARK = RGB(40, 150, 80), GREEN_HEAD = RGB(130, 240, 150), APPLE = RGB(240, 60, 70) };
static const int8_t step_x[4] = {1, 0, -1, 0}, step_y[4] = {0, 1, 0, -1};
/* Apples needed for each level; frames per step are 9 - level, never under 3. */
static const uint8_t level_apples[] = {0, 5, 12, 20, 30, 42, 56, 72};
enum { LEVELS = sizeof level_apples };

static uint8_t grid[ROWS][COLS];
static uint16_t body[MAX_LEN];
static unsigned head, length, dir, queued[2], queue_count, ticks, apples, over, lives, level, crashed;

static uint16_t ground(int x, int y)
{
    int c = x / CELL, r = (y - ARC_HUD) / CELL, lx = x % CELL, ly = (y - ARC_HUD) % CELL;
    uint16_t base = (r + c) & 1 ? BOARD_A : BOARD_B;
    if (r < 0 || r >= ROWS) return base;
    unsigned what = grid[r][c];
    if (what == FOOD) {
        int dx = lx - 6, dy = ly - 7;
        if (dx * dx + dy * dy <= 16) return dx + dy < -2 ? RGB(255, 150, 150) : APPLE;
        if (lx >= 6 && lx < 9 && ly >= 1 && ly < 3) return GREEN_DARK;
        return base;
    }
    if (what == EMPTY) return base;
    int ex = lx < 6 ? lx - 1 : 10 - lx, ey = ly < 6 ? ly - 1 : 10 - ly;
    if (ex < 0 || ey < 0 || ex + ey < 2) return base; /* 1 px gap and rounded corners */
    if (what == HEAD) {
        /* Two eyes placed toward the direction of travel. */
        int fx = step_x[dir], fy = step_y[dir];
        for (int side = -1; side <= 1; side += 2) {
            int eye_x = 5 + fx * 2 + (fy ? side * 2 : 0), eye_y = 5 + fy * 2 + (fx ? side * 2 : 0);
            if (lx >= eye_x && lx < eye_x + 2 && ly >= eye_y && ly < eye_y + 2)
                return lx == eye_x + (fx > 0) && ly == eye_y + (fy > 0) ? RGB(10, 20, 20) : ARC_INK;
        }
        return crashed && (crashed / 4) & 1 ? ARC_RED : GREEN_HEAD;
    }
    if (crashed) return ex + ey < 4 ? RGB(90, 110, 90) : RGB(130, 150, 130); /* greyed while crashed */
    return ex + ey < 4 ? GREEN_DARK : GREEN;
}
static uint16_t pixel(const struct arc_sprite *s, int x, int y) { (void)s; (void)x; (void)y; return ARC_CLEAR; }

static ARC_SMALL void cell(unsigned at, unsigned what)
{
    grid[at / COLS][at % COLS] = (uint8_t)what;
    arc_dirty((int)(at % COLS) * CELL, ARC_HUD + (int)(at / COLS) * CELL, CELL, CELL);
}
static ARC_SMALL void hud(void)
{
    char left[16] = "SCORE ", right[16] = "LV  LIFE ";
    arc_number(left + 6, apples);
    right[2] = (char)('0' + level);
    arc_number(right + 9, lives);
    arc_hud(left, right);
}
static ARC_SMALL void food(void)
{
    for (unsigned tries = 0; tries < 1000; ++tries) {
        unsigned at = arc_random(MAX_LEN);
        if (grid[at / COLS][at % COLS] == EMPTY) { cell(at, FOOD); return; }
    }
}
/* A fresh three-cell snake on the middle row, heading right; an apple in its
 * way moves elsewhere. */
static ARC_SMALL void new_snake(void)
{
    unsigned moved = 0;
    for (unsigned at = 0; at < MAX_LEN; ++at)
        if (grid[at / COLS][at % COLS] == BODY || grid[at / COLS][at % COLS] == HEAD) cell(at, EMPTY);
    length = 3; head = 2; dir = RIGHT; queue_count = 0; ticks = 0; crashed = 0;
    for (unsigned i = 0; i < length; ++i) {
        unsigned at = (ROWS / 2) * COLS + 4 + i;
        moved |= grid[ROWS / 2][4 + i] == FOOD;
        body[i] = (uint16_t)at;
        cell(at, i == head ? HEAD : BODY);
    }
    if (moved) food();
}
static ARC_SMALL void start(void)
{
    memset(grid, 0, sizeof grid);
    apples = 0; over = 0; lives = LIVES; level = 1;
    new_snake();
    food();
    hud();
    arc_dirty(0, ARC_HUD, ARC_W, ARC_H - ARC_HUD);
    arc_tune(67, 71, 74);
}
static ARC_SMALL void crash(void)
{
    --lives;
    crashed = CRASH_FRAMES;
    for (unsigned at = 0; at < MAX_LEN; ++at) /* redraw the snake greyed out */
        if (grid[at / COLS][at % COLS] == BODY || grid[at / COLS][at % COLS] == HEAD) cell(at, grid[at / COLS][at % COLS]);
    hud();
    arc_beep(0, 48, 150); arc_beep(160, 41, 300);
}
static ARC_SMALL void turn(unsigned want)
{
    unsigned last = queue_count ? queued[queue_count - 1] : dir;
    if (want == last || want == (last + 2) % 4 || queue_count == 2) return;
    queued[queue_count++] = want;
}
static ARC_SMALL void frame(const struct arc_pad *pad)
{
    if (over) {
        if (pad->hit_fire) start();
        return;
    }
    if (crashed) {
        if (!(--crashed & 3)) cell(body[head], HEAD); /* blink the head */
        if (crashed) return;
        if (!lives) {
            crashed = 1; /* keep the snake grey under the banner */
            over = 1;
            arc_score(apples);
            arc_banner("GAME OVER", "PLAY: AGAIN   HOME: MENU");
            return;
        }
        new_snake();
        return;
    }
    if (pad->hit_up) turn(UP);
    if (pad->hit_down) turn(DOWN);
    if (pad->hit_left) turn(LEFT);
    if (pad->hit_right) turn(RIGHT);
    unsigned interval = level >= 6 ? 3 : 9 - level;
    if (pad->fire) interval = interval > 4 ? interval / 2 : 2; /* dash */
    if (++ticks < interval) return;
    ticks = 0;
    if (queue_count) { dir = queued[0]; queued[0] = queued[1]; --queue_count; }
    unsigned at = body[head];
    int c = (int)(at % COLS) + step_x[dir], r = (int)(at / COLS) + step_y[dir];
    unsigned tail = (head + MAX_LEN + 1 - length) % MAX_LEN;
    unsigned next = (unsigned)(r * COLS + c);
    unsigned what = c < 0 || c >= COLS || r < 0 || r >= ROWS ? BODY : grid[r][c];
    if (what == BODY && !(next == body[tail])) { crash(); return; }
    if (what != FOOD) cell(body[tail], EMPTY); /* move: the tail leaves */
    else {
        ++length; ++apples;
        if (level < LEVELS && apples >= level_apples[level]) { ++level; arc_tune(72, 76, 79); }
        else { arc_beep(0, 79, 40); arc_beep(50, 86, 60); }
        hud();
    }
    cell(at, BODY);
    head = (head + 1) % MAX_LEN;
    body[head] = (uint16_t)next;
    cell(next, HEAD);
    if (what == FOOD) food();
}

const struct arc_game snake_game = {"SNAKE", RGB(70, 210, 110), start, frame, ground, pixel, NULL, 0};
#endif
