/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* RACER: three-lane traffic dodging in a modern look. Same rules as the brick
 * racer: change lanes to pass slower cars, hold up/PLAY to go faster, every
 * passed car scores, ten cars raise the level. Per frame only the scrolling
 * curbs and lane dashes and the moving cars are redrawn. */
#include "edition.h"
#ifdef FM1_ARCADE
#include "arcade.h"
#include <string.h>

enum {
    ROAD_X = 42, LANE_W = 52, ROAD_R = ROAD_X + 3 * LANE_W, CURB = 8,
    CAR_W = 26, CAR_H = 40, PLAYER_Y = 190, TRAFFIC = 4, LIVES = 3
};
enum { PLAYER, CAR1, CAR2, CAR3, CAR4, BUSH1, BUSH2, BOOM, SPRITES };
enum { RUN, CRASH, OVER };
enum {
    GRASS = RGB(56, 150, 70), GRASS_DARK = RGB(44, 128, 58), ASPHALT = RGB(60, 64, 74),
    LINE = RGB(232, 234, 238), CURB_RED = RGB(224, 52, 56), TYRE = RGB(22, 22, 26),
    GLASS = RGB(46, 70, 104), LEAF = RGB(30, 104, 48), LEAF_LIGHT = RGB(80, 176, 84)
};
static const uint16_t paint[5] = {RGB(255, 64, 72), RGB(64, 140, 255), RGB(255, 200, 40), RGB(180, 90, 240),
                                  RGB(240, 240, 244)};

static struct arc_sprite sprites[SPRITES];
static int scroll, speed_px, own_speed[TRAFFIC], lane, spawn_gap;
static unsigned score, lives, level, state, timer;
static int last_scroll;

static ARC_SMALL int lane_x(int l) { return ROAD_X + l * LANE_W + (LANE_W - CAR_W) / 2; }

static uint16_t ground(int x, int y)
{
    if (x < ROAD_X - CURB || x >= ROAD_R + CURB)
        return ((unsigned)(x * 7 + y * 13) ^ (unsigned)(x * y)) % 29U == 0 ? GRASS_DARK : GRASS;
    int v = y - scroll;
    if (x < ROAD_X || x >= ROAD_R) return (v & 15) < 8 ? CURB_RED : LINE;
    if (x < ROAD_X + 2 || x >= ROAD_R - 2) return LINE;
    int d = x - ROAD_X - LANE_W + 2;
    if ((d >= 0 && d < 4) || (d >= LANE_W && d < LANE_W + 4)) return (v & 31) < 18 ? LINE : ASPHALT;
    return ASPHALT;
}
static uint16_t car(const struct arc_sprite *s, int x, int y)
{
    if (x < 3 || x >= CAR_W - 3) return (y >= 7 && y < 15) || (y >= 26 && y < 34) ? TYRE : ARC_CLEAR;
    int cx = x < CAR_W / 2 ? x - 3 : CAR_W - 4 - x, cy = y < CAR_H / 2 ? y : CAR_H - 1 - y;
    if (cx + cy < 3) return ARC_CLEAR; /* rounded corners */
    uint16_t body = paint[s->kind == PLAYER ? 0 : 1 + (s->kind - CAR1) % 4];
    if (cx >= 3 && ((y >= 11 && y < 18) || (y >= 28 && y < 33))) return y == 11 || y == 28 ? RGB(120, 150, 190) : GLASS;
    if (s->kind == PLAYER && y < 2 && cx >= 2 && cx < 5) return RGB(255, 240, 150);
    if (s->kind != PLAYER && y >= CAR_H - 2 && cx >= 2 && cx < 5) return RGB(255, 40, 40);
    if (s->kind == PLAYER && x >= 11 && x < 15) return LINE;
    return cx < 2 ? (uint16_t)((body >> 1) & 0x7bef) : body;
}
static uint16_t pixel(const struct arc_sprite *s, int x, int y)
{
    if (s->kind <= CAR4) return car(s, x, y);
    if (s->kind == BOOM) {
        int dx = x - 18, dy = y - 18, d = dx * dx + dy * dy;
        if (d < 36) return LINE;
        if (d < 121) return RGB(255, 230, 80);
        if (d < 256) return RGB(255, 140, 30);
        if (d < 324 && ((x ^ y) & 2)) return CURB_RED;
        return ARC_CLEAR;
    }
    /* Bush: three overlapping leaf circles with a highlight. */
    static const int8_t blobs[3][3] = {{6, 11, 6}, {15, 10, 7}, {10, 6, 5}};
    for (int i = 2; i >= 0; --i) {
        int dx = x - blobs[i][0], dy = y - blobs[i][1], r = blobs[i][2];
        if (dx * dx + dy * dy <= r * r) return dx + dy < -r / 2 ? LEAF_LIGHT : LEAF;
    }
    return ARC_CLEAR;
}

static ARC_SMALL void hud(void)
{
    char left[24], right[12], *p = left;
    arc_number(p, score);
    p += strlen(p);
    memcpy(p, "  LV", 5);
    arc_number(p + 4, level);
    memcpy(right, "LIFE ", 5);
    arc_number(right + 5, lives);
    arc_hud(left, right);
}
static ARC_SMALL void clear_traffic(void)
{
    for (int i = CAR1; i <= CAR4; ++i) arc_show(&sprites[i], 0);
    spawn_gap = 60;
}
static ARC_SMALL void start(void)
{
    memset(sprites, 0, sizeof sprites);
    for (int i = PLAYER; i <= CAR4; ++i) { sprites[i].w = CAR_W; sprites[i].h = CAR_H; sprites[i].kind = (uint8_t)i; }
    for (int i = BUSH1; i <= BUSH2; ++i) {
        sprites[i].w = 22; sprites[i].h = 18; sprites[i].kind = BUSH1; sprites[i].on = 1;
        sprites[i].x = (int16_t)(i == BUSH1 ? 6 : ROAD_R + CURB + 6);
        sprites[i].y = (int16_t)(40 + (i - BUSH1) * 110);
    }
    sprites[BOOM].w = sprites[BOOM].h = 36;
    sprites[BOOM].kind = BOOM;
    lane = 1;
    sprites[PLAYER].x = (int16_t)lane_x(lane);
    sprites[PLAYER].y = PLAYER_Y;
    sprites[PLAYER].on = 1;
    scroll = last_scroll = 0;
    score = 0; lives = LIVES; level = 1; state = RUN; timer = 0;
    clear_traffic();
    hud();
    arc_dirty(0, ARC_HUD, ARC_W, ARC_H - ARC_HUD);
    arc_tune(72, 76, 79);
}
static ARC_SMALL void crash(void)
{
    --lives;
    state = CRASH;
    timer = 45;
    arc_move(&sprites[BOOM], sprites[PLAYER].x - 5, sprites[PLAYER].y + 2);
    arc_show(&sprites[BOOM], 1);
    arc_beep(0, 43, 120); arc_beep(130, 38, 120); arc_beep(260, 31, 300);
    hud();
}
/* Score needed for each level: the first levels last a while. */
static const uint8_t level_score[] = {0, 10, 25, 45, 70, 100, 135, 175, 220};
enum { LEVELS = sizeof level_score / sizeof level_score[0] };
/* A new car in a random lane. Up to level 3 there is never more than one car
 * in any stretch of road, so two lanes are always open; later two cars may
 * share a row, but never all three lanes. */
static ARC_SMALL void spawn(void)
{
    unsigned busy = 0, window = level < 4 ? 170 : 100;
    for (int i = CAR1; i <= CAR4; ++i)
        if (sprites[i].on && sprites[i].y < ARC_HUD + (int)window) {
            if (level < 4) { spawn_gap = 20; return; }
            busy |= 1U << ((sprites[i].x - ROAD_X) / LANE_W);
        }
    for (int i = CAR1; i <= CAR4; ++i) {
        if (sprites[i].on) continue;
        int l = (int)arc_random(3);
        if (busy & (1U << l)) l = (l + 1 + (int)arc_random(2)) % 3;
        if ((busy | (1U << l)) == 7U || (busy & (1U << l))) return;
        sprites[i].x = (int16_t)lane_x(l);
        sprites[i].y = -CAR_H;
        own_speed[i - CAR1] = 1; /* one traffic speed keeps the gaps the spawn rule left */
        arc_show(&sprites[i], 1);
        spawn_gap = 150 - (int)level * 10 + (int)arc_random(60);
        if (spawn_gap < 60) spawn_gap = 60;
        return;
    }
}
static ARC_SMALL void frame(const struct arc_pad *pad)
{
    if (state == OVER) {
        if (pad->hit_fire) start();
        return;
    }
    if (state == CRASH) {
        if (--timer) return;
        arc_show(&sprites[BOOM], 0);
        if (!lives) {
            state = OVER;
            arc_score(score);
            arc_banner("GAME OVER", "PLAY: RACE AGAIN   HOME: MENU");
            arc_tune(60, 55, 48);
            return;
        }
        clear_traffic();
        state = RUN;
    }
    speed_px = 3 + (int)level / 2; /* 3 px per frame at level 1, up to 7 */
    if (pad->up || pad->fire) speed_px += speed_px / 2 + 1;
    if (pad->down) speed_px /= 2;
    scroll += speed_px;
    if (pad->hit_left && lane > 0) { --lane; arc_beep(0, 60, 30); }
    if (pad->hit_right && lane < 2) { ++lane; arc_beep(0, 60, 30); }
    struct arc_sprite *p = &sprites[PLAYER];
    int tx = lane_x(lane), step = tx > p->x ? 8 : -8;
    arc_move(p, tx - p->x > 8 || tx - p->x < -8 ? p->x + step : tx, p->y);
    /* Moving road: curbs and lane dashes. */
    if (scroll != last_scroll) {
        arc_dirty(ROAD_X - CURB, ARC_HUD, CURB, ARC_H - ARC_HUD);
        arc_dirty(ROAD_R, ARC_HUD, CURB, ARC_H - ARC_HUD);
        arc_dirty(ROAD_X + LANE_W - 2, ARC_HUD, 4, ARC_H - ARC_HUD);
        arc_dirty(ROAD_X + 2 * LANE_W - 2, ARC_HUD, 4, ARC_H - ARC_HUD);
        last_scroll = scroll;
    }
    for (int i = BUSH1; i <= BUSH2; ++i) {
        struct arc_sprite *b = &sprites[i];
        int y = b->y + speed_px;
        if (y >= ARC_H) { arc_show(b, 0); y = ARC_HUD - 40 - (int)arc_random(60); b->y = (int16_t)y; b->on = 1; }
        arc_move(b, b->x, y);
    }
    for (int i = CAR1; i <= CAR4; ++i) {
        struct arc_sprite *c = &sprites[i];
        if (!c->on) continue;
        int y = c->y + speed_px - own_speed[i - CAR1];
        if (y >= ARC_H) {
            arc_show(c, 0);
            ++score;
            unsigned next = level;
            while (next < LEVELS && score >= level_score[next]) ++next;
            if (next != level) { level = next; arc_tune(76, 79, 84); }
            else arc_beep(0, 84, 40);
            hud();
            continue;
        }
        arc_move(c, c->x, y);
        if (c->x < p->x + CAR_W - 5 && c->x + CAR_W - 5 > p->x && c->y < p->y + CAR_H - 6 && c->y + CAR_H - 6 > p->y) {
            crash();
            return;
        }
    }
    spawn_gap -= speed_px;
    if (spawn_gap <= 0) spawn();
}

const struct arc_game race_game = {"RACER", RGB(255, 64, 72), start, frame, ground, pixel, sprites, SPRITES};
#endif
