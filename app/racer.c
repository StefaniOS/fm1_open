/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* BRICK RACE: a tiny brick-style racing game for the FM1 panel.
 *
 * The road is an 11 x 20 grid of 12 px cells. Your car sits at the bottom,
 * cars come down three lanes, and the side walls scroll to show speed. Only
 * cells that change are sent to the LCD, so each step moves a few hundred
 * pixels instead of a whole frame.
 *
 * Controls (any of them):
 *   left / right  OCT- / OCT+   or keys F3-G#3 / A3-C4
 *   faster        hold PLAY     or keys D#5-G5
 *   start         PLAY          or a D#5-G5 key
 *   HOME leaves the game. Sound effects play on the selected track. */
#include "racer.h"
#include "instrument.h"
#include <string.h>

/* Program Flash is nearly full, so the whole game is optimised for size. */
#define SMALL __attribute__((minsize))

enum {
    COLS = 11, ROWS = 20, CELL = 12, FIELD_W = COLS * CELL, PANEL_X = FIELD_W + 10,
    LANES = 3, CAR_H = 4, PLAYER_Y = ROWS - CAR_H, ENEMIES = 4, LIVES = 3, CRASH_MS = 1300
};
enum { OCT_DOWN, OCT_UP, BTN_HOME = 8, BTN_PLAY = 12 };
#define BIT(n) (1UL << (n))
/* fm1_controls.keys bit 0 is F3, bit 26 is G5. */
#define KEYS_LEFT  0x0000000fUL /* F3 F#3 G3 G#3 */
#define KEYS_RIGHT 0x000000f0UL /* A3 A#3 B3 C4 */
#define KEYS_GAS   0x07c00000UL /* D#5 E5 F5 F#5 G5 */
/* Classic LCD look in RGB565: olive background, faint unlit bricks, dark ink. */
enum { BG = 0x9d70, GHOST = 0x8cce, INK = 0x1943 };
enum { TITLE, RUN, CRASH, OVER };

/* Cars are 3 x 4 bricks, one 3-bit row each (bit 2 is the left column). */
static const uint8_t player_shape[CAR_H] = {2, 7, 2, 5};
static const uint8_t enemy_shape[CAR_H] = {5, 2, 7, 2};

static uint8_t active, channel, state, lane, lives, level, phase, gap, panel_dirty;
static uint16_t score, best;
static int8_t enemy_y[ENEMIES];
static uint8_t enemy_lane[ENEMIES];
static uint32_t prev_buttons, prev_keys, next_tick, state_ms, seed = 0x5eed;
static uint8_t cells[ROWS][COLS], shown[ROWS][COLS];
static uint16_t brick[2][CELL * CELL];

/* -------------------------------------------------------------- sound */
static struct { uint32_t due; uint8_t note, on; } sfx[16];
static unsigned sfx_count;
static SMALL void midi3(unsigned status, unsigned note, unsigned velocity)
{
    const uint8_t m[3] = {(uint8_t)status, (uint8_t)note, (uint8_t)velocity};
    (void)groove_midi_local(m, 3);
}
static SMALL void beep(uint32_t now, uint32_t delay, unsigned note, uint32_t length)
{
    if (sfx_count + 2 > sizeof sfx / sizeof sfx[0]) return;
    sfx[sfx_count].due = now + delay; sfx[sfx_count].note = (uint8_t)note; sfx[sfx_count++].on = 1;
    sfx[sfx_count].due = now + delay + length; sfx[sfx_count].note = (uint8_t)note; sfx[sfx_count++].on = 0;
}
/* Play due notes; with all set, silence everything still queued. */
static SMALL void sfx_run(uint32_t now, unsigned all)
{
    for (unsigned i = 0; i < sfx_count;)
        if (all || (int32_t)(now - sfx[i].due) >= 0) {
            if (sfx[i].on && !all) midi3(0x90U | channel, sfx[i].note, 100);
            else midi3(0x80U | channel, sfx[i].note, 0);
            sfx[i] = sfx[--sfx_count];
        } else
            ++i;
}
static SMALL void tune(uint32_t now, unsigned a, unsigned b, unsigned c)
{
    beep(now, 0, a, 90);
    beep(now, 100, b, 90);
    beep(now, 200, c, 220);
}

/* ------------------------------------------------------------ drawing */
static const uint8_t font[36][5] = {
    {0x3e, 0x51, 0x49, 0x45, 0x3e}, {0, 0x42, 0x7f, 0x40, 0},       {0x42, 0x61, 0x51, 0x49, 0x46},
    {0x21, 0x41, 0x45, 0x4b, 0x31}, {0x18, 0x14, 0x12, 0x7f, 0x10}, {0x27, 0x45, 0x45, 0x45, 0x39},
    {0x3c, 0x4a, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03}, {0x36, 0x49, 0x49, 0x49, 0x36},
    {0x06, 0x49, 0x49, 0x29, 0x1e}, {0x7e, 0x11, 0x11, 0x11, 0x7e}, {0x7f, 0x49, 0x49, 0x49, 0x36},
    {0x3e, 0x41, 0x41, 0x41, 0x22}, {0x7f, 0x41, 0x41, 0x22, 0x1c}, {0x7f, 0x49, 0x49, 0x49, 0x41},
    {0x7f, 0x09, 0x09, 0x09, 0x01}, {0x3e, 0x41, 0x49, 0x49, 0x7a}, {0x7f, 0x08, 0x08, 0x08, 0x7f},
    {0, 0x41, 0x7f, 0x41, 0},       {0x20, 0x40, 0x41, 0x3f, 0x01}, {0x7f, 0x08, 0x14, 0x22, 0x41},
    {0x7f, 0x40, 0x40, 0x40, 0x40}, {0x7f, 0x02, 0x0c, 0x02, 0x7f}, {0x7f, 0x04, 0x08, 0x10, 0x7f},
    {0x3e, 0x41, 0x41, 0x41, 0x3e}, {0x7f, 0x09, 0x09, 0x09, 0x06}, {0x3e, 0x41, 0x51, 0x21, 0x5e},
    {0x7f, 0x09, 0x19, 0x29, 0x46}, {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7f, 0x01, 0x01},
    {0x3f, 0x40, 0x40, 0x40, 0x3f}, {0x1f, 0x20, 0x40, 0x20, 0x1f}, {0x3f, 0x40, 0x38, 0x40, 0x3f},
    {0x63, 0x14, 0x08, 0x14, 0x63}, {0x07, 0x08, 0x70, 0x08, 0x07}, {0x61, 0x51, 0x49, 0x45, 0x43}};
/* Text on the side panel: clears its line, then draws lit pixels as blocks. */
static SMALL void label(unsigned y, const char *s, unsigned scale)
{
    fm1_screen_fill(PANEL_X, y, FM1_SCREEN_WIDTH - PANEL_X, 7 * scale, BG);
    for (unsigned x = PANEL_X; *s; ++s, x += 6 * scale) {
        char ch = *s;
        const uint8_t *g = ch >= '0' && ch <= '9' ? font[ch - '0'] : ch >= 'A' && ch <= 'Z' ? font[ch - 'A' + 10] : NULL;
        for (unsigned col = 0; g && col < 5; ++col)
            for (unsigned row = 0; row < 7; ++row)
                if ((g[col] >> row) & 1U) fm1_screen_fill(x + col * scale, y + row * scale, scale, scale, INK);
    }
}
static SMALL void number(unsigned y, unsigned value)
{
    char text[6], *p = text + sizeof text - 1;
    *p = 0;
    do { *--p = (char)('0' + value % 10); value /= 10; } while (value);
    label(y, p, 2);
}
static SMALL void panel(void)
{
    if (!panel_dirty) return;
    panel_dirty = 0;
    label(64, "SCORE", 1);
    number(76, score);
    label(108, "HI", 1);
    number(120, best);
    label(152, "LEVEL", 1);
    number(164, level);
    label(196, "LIVES", 1);
    number(208, lives);
    label(228, state == RUN || state == CRASH ? "" : state == OVER ? "GAME OVER" : "PLAY START", 1);
}
/* A brick: 1 px gap, a square outline and a filled centre, like an LCD game. */
static SMALL void build_bricks(void)
{
    for (unsigned y = 0; y < CELL; ++y)
        for (unsigned x = 0; x < CELL; ++x) {
            unsigned edge = x == 0 || y == 0 || x == CELL - 1 || y == CELL - 1;
            unsigned ring = x == 1 || y == 1 || x == CELL - 2 || y == CELL - 2;
            unsigned core = x >= 4 && x < CELL - 4 && y >= 4 && y < CELL - 4;
            unsigned lit = !edge && (ring || core);
            brick[0][y * CELL + x] = lit ? GHOST : BG;
            brick[1][y * CELL + x] = lit ? INK : BG;
        }
}
static SMALL void put_car(const uint8_t *shape, int top, unsigned which)
{
    for (int r = 0; r < CAR_H; ++r)
        if (top + r >= 0 && top + r < ROWS)
            for (unsigned c = 0; c < 3; ++c)
                if ((shape[r] >> (2 - c)) & 1U) cells[top + r][1 + which * 3 + c] = 1;
}
static SMALL void compose(uint32_t now)
{
    memset(cells, 0, sizeof cells);
    for (unsigned r = 0; r < ROWS; ++r) /* walls: three on, one off, moving down */
        cells[r][0] = cells[r][COLS - 1] = ((r + 4U - phase) & 3U) != 3U;
    for (unsigned i = 0; i < ENEMIES; ++i)
        if (enemy_y[i] > -CAR_H) put_car(enemy_shape, enemy_y[i], enemy_lane[i]);
    if (state != CRASH || ((now - state_ms) / 120U) & 1U) put_car(player_shape, PLAYER_Y, lane);
}
static SMALL void flush(void)
{
    for (unsigned r = 0; r < ROWS; ++r)
        for (unsigned c = 0; c < COLS; ++c)
            if (cells[r][c] != shown[r][c]) {
                shown[r][c] = cells[r][c];
                (void)fm1_screen_blit(c * CELL, r * CELL, CELL, CELL, brick[cells[r][c]], CELL * CELL);
            }
}

/* --------------------------------------------------------------- game */
static SMALL unsigned random_lane(void)
{
    seed = seed * 1664525U + 1013904223U;
    return (seed >> 16) % LANES;
}
static SMALL void clear_road(void)
{
    for (unsigned i = 0; i < ENEMIES; ++i) enemy_y[i] = -CAR_H;
    gap = 0;
}
static SMALL void set_state(unsigned next, uint32_t now)
{
    state = (uint8_t)next;
    state_ms = now;
    panel_dirty = 1;
}
static SMALL unsigned hit(void)
{
    for (unsigned i = 0; i < ENEMIES; ++i)
        if (enemy_lane[i] == lane && enemy_y[i] > PLAYER_Y - CAR_H && enemy_y[i] < ROWS) return 1;
    return 0;
}
static SMALL void crash(uint32_t now)
{
    --lives;
    set_state(CRASH, now);
    tune(now, 48, 43, 36);
}
/* One step of the road: everything moves down one row. */
static SMALL void step(uint32_t now)
{
    phase = (phase + 1U) & 3U;
    for (unsigned i = 0; i < ENEMIES; ++i) {
        if (enemy_y[i] <= -CAR_H || ++enemy_y[i] < ROWS) continue;
        enemy_y[i] = -CAR_H; /* passed: score it */
        ++score;
        panel_dirty = 1;
        unsigned next = 1U + score / 10U;
        if (next > 9) next = 9;
        if (next != level) { level = (uint8_t)next; tune(now, 76, 79, 84); }
        else beep(now, 0, 84, 40);
    }
    /* A new car every few rows, never closer than a lane change needs. */
    if (++gap >= 9U - level / 3U)
        for (unsigned i = 0; i < ENEMIES; ++i)
            if (enemy_y[i] <= -CAR_H) {
                enemy_y[i] = -CAR_H + 1;
                enemy_lane[i] = (uint8_t)random_lane();
                gap = 0;
                break;
            }
    if (hit()) crash(now);
}
static SMALL void new_game(uint32_t now)
{
    score = 0;
    level = 1;
    lives = LIVES;
    lane = 1;
    clear_road();
    set_state(RUN, now);
    next_tick = now + 500U;
    tune(now, 72, 76, 79);
}
static SMALL void lights(unsigned on)
{
    fm1_led_set(OCT_DOWN, on);
    fm1_led_set(OCT_UP, on);
    fm1_led_set(BTN_PLAY, on);
    for (unsigned k = 0; k < 27; ++k) fm1_led_set(14 + k, on && ((KEYS_LEFT | KEYS_RIGHT | KEYS_GAS) & BIT(k)));
}

/* ---------------------------------------------------------------- API */
SMALL int racer_active(void) { return active; }

SMALL void racer_enter(unsigned midi_channel, uint32_t buttons)
{
    active = 1;
    channel = (uint8_t)(midi_channel & 15U);
    prev_buttons = buttons;
    prev_keys = 0;
    sfx_count = 0;
    build_bricks();
    fm1_screen_fill(0, 0, FM1_SCREEN_WIDTH, FM1_SCREEN_HEIGHT, BG);
    fm1_screen_fill(FIELD_W + 3, 0, 2, FM1_SCREEN_HEIGHT, INK);
    label(8, "BRICK", 2);
    label(28, "RACE", 2);
    memset(shown, 0xff, sizeof shown);
    lane = 1;
    level = 1;
    lives = LIVES;
    score = 0;
    clear_road();
    set_state(TITLE, fm1_millis());
    lights(1);
}

SMALL int racer_control(const struct fm1_controls *controls, uint32_t now)
{
    if (!active || !controls) return 0;
    uint32_t pressed = controls->buttons & ~prev_buttons, key_down = controls->keys & ~prev_keys;
    prev_buttons = controls->buttons;
    prev_keys = controls->keys;
    if (pressed & BIT(BTN_HOME)) {
        sfx_run(now, 1);
        lights(0);
        active = 0;
        return 0;
    }
    seed += now;
    unsigned start = (pressed & BIT(BTN_PLAY)) || (key_down & KEYS_GAS);
    if (state == TITLE || (state == OVER && now - state_ms > 800U)) {
        if (start) new_game(now);
    } else if (state == RUN) {
        unsigned left = (pressed & BIT(OCT_DOWN)) || (key_down & KEYS_LEFT);
        unsigned right = (pressed & BIT(OCT_UP)) || (key_down & KEYS_RIGHT);
        if (left && lane > 0) --lane;
        if (right && lane < LANES - 1) ++lane;
        if (left || right) {
            beep(now, 0, 60, 30);
            if (hit()) crash(now);
        }
        unsigned fast = (controls->buttons & BIT(BTN_PLAY)) || (controls->keys & KEYS_GAS);
        uint32_t interval = 300U - level * 25U;
        if (fast) interval /= 2U;
        if (state == RUN && (int32_t)(now - next_tick) >= 0) {
            next_tick = now + interval;
            step(now);
        }
    } else if (state == CRASH && now - state_ms >= CRASH_MS) {
        if (!lives) {
            if (score > best) best = score;
            set_state(OVER, now);
            tune(now, 60, 55, 48);
        } else {
            clear_road();
            set_state(RUN, now);
            next_tick = now + 600U;
        }
    }
    compose(now);
    flush();
    panel();
    sfx_run(now, 0);
    return 1;
}
