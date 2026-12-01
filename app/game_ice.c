/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* ICE BREAKER: bounce the ball off your paddle to smash the ice. Thin ice
 * breaks at once; thick (blue) ice cracks on the first hit. Steer with
 * left/right or OCT-/OCT+, launch with PLAY or up. Where the ball meets the
 * paddle sets its angle. Clear the ice for the next layout. */
#include "edition.h"
#ifdef FM1_ARCADE
#include "arcade.h"
#include <string.h>

enum { COLS = 8, ROWS = 5, BLOCK_W = 30, BLOCK_H = 14, TOP_Y = 42, PADDLE_W = 44, PADDLE_H = 7,
       PADDLE_Y = ARC_H - 16, BALL = 6, LIVES = 3, LAYOUTS = 4 };
enum { PADDLE, BALL_SPRITE, SPRITES };
enum { AIM, PLAY, LOST, OVER };
enum { SKY_TOP = RGB(10, 24, 48), SKY_LOW = RGB(16, 40, 72), ICE = RGB(200, 236, 255), ICE_THICK = RGB(110, 180, 240),
       ICE_EDGE = RGB(250, 252, 255), ICE_SHADE = RGB(70, 130, 190) };
/* Layouts: '2' thick ice, '1' thin ice, '.' empty; one row per string. */
static const char layouts[LAYOUTS][ROWS][COLS + 1] = {
    {"........", "11111111", "11111111", "11111111", "........"},
    {"22222222", "11111111", "1.1111.1", "11111111", "........"},
    {"2.2..2.2", "12211221", "11111111", "1.1..1.1", "11111111"},
    {"22222222", "21111112", "21.22.12", "21111112", "22222222"}};

static struct arc_sprite sprites[SPRITES];
static uint8_t ice[ROWS][COLS]; /* hits left: 0 none, 1 thin or cracked, 2 thick */
static int bx, by, vx, vy;      /* ball, 1/256 px */
static unsigned score, lives, level, state, timer, blocks;

static uint16_t ground(int x, int y)
{
    int c = x / BLOCK_W, r = (y - TOP_Y) / BLOCK_H, lx = x % BLOCK_W, ly = (y - TOP_Y) % BLOCK_H;
    uint16_t sky = y < 132 ? SKY_TOP : SKY_LOW;
    if (y < TOP_Y || r >= ROWS || !ice[r][c] || lx == 0 || lx == BLOCK_W - 1 || ly == BLOCK_H - 1) return sky;
    if (ly == 0 || lx == 1) return ICE_EDGE;                       /* frosty top/left edge */
    if (ly == BLOCK_H - 2 || lx == BLOCK_W - 2) return ICE_SHADE;   /* shaded bottom/right */
    unsigned thick = ice[r][c] == 2, cracked = ice[r][c] == 1 && layouts[(level - 1) % LAYOUTS][r][c] == '2';
    if (cracked && (lx - 6 == ly || lx - 16 == 11 - ly || lx - 20 == ly / 2)) return SKY_LOW; /* cracks */
    return thick ? ICE_THICK : ((lx + ly) % 9 == 0 ? ICE_EDGE : ICE);
}
static uint16_t pixel(const struct arc_sprite *s, int x, int y)
{
    if (s->kind == BALL_SPRITE) {
        int dx = 2 * x - 5, dy = 2 * y - 5;
        return dx * dx + dy * dy <= 30 ? (dx + dy < -3 ? ARC_INK : RGB(255, 245, 210)) : ARC_CLEAR;
    }
    if ((y == 0 || y == PADDLE_H - 1) && (x < 2 || x >= PADDLE_W - 2)) return ARC_CLEAR; /* rounded ends */
    if (y == 1) return RGB(255, 220, 150);
    return x < 6 || x >= PADDLE_W - 6 ? ARC_RED : ARC_AMBER;
}

static ARC_SMALL void hud(void)
{
    char left[16] = "SCORE ", right[16] = "LV  LIFE ";
    arc_number(left + 6, score);
    right[2] = (char)('0' + (level > 9 ? 9 : level));
    arc_number(right + 9, lives);
    arc_hud(left, right);
}
static ARC_SMALL void ball_on_paddle(void)
{
    state = AIM;
    bx = (sprites[PADDLE].x + PADDLE_W / 2 - BALL / 2) << 8;
    by = (PADDLE_Y - BALL - 1) << 8;
    arc_move(&sprites[BALL_SPRITE], bx >> 8, by >> 8);
}
static ARC_SMALL void new_ice(void)
{
    blocks = 0;
    for (int r = 0; r < ROWS; ++r)
        for (int c = 0; c < COLS; ++c) {
            char k = layouts[(level - 1) % LAYOUTS][r][c];
            ice[r][c] = k == '2' ? 2 : k == '1' ? 1 : 0;
            blocks += ice[r][c] != 0;
        }
    arc_dirty(0, ARC_HUD, ARC_W, ARC_H - ARC_HUD);
}
static ARC_SMALL void start(void)
{
    memset(sprites, 0, sizeof sprites);
    sprites[PADDLE].w = PADDLE_W; sprites[PADDLE].h = PADDLE_H; sprites[PADDLE].kind = PADDLE; sprites[PADDLE].on = 1;
    sprites[PADDLE].x = (ARC_W - PADDLE_W) / 2; sprites[PADDLE].y = PADDLE_Y;
    sprites[BALL_SPRITE].w = sprites[BALL_SPRITE].h = BALL; sprites[BALL_SPRITE].kind = BALL_SPRITE; sprites[BALL_SPRITE].on = 1;
    score = 0; lives = LIVES; level = 1;
    new_ice();
    ball_on_paddle();
    hud();
    arc_tune(76, 83, 88);
}
/* Breaks or cracks the block at (c, r); returns 1 if there was one. */
static ARC_SMALL int hit(int c, int r)
{
    if (c < 0 || c >= COLS || r < 0 || r >= ROWS || !ice[r][c]) return 0;
    if (--ice[r][c]) { score += 5; arc_beep(0, 88, 30); }
    else { score += 10; --blocks; arc_beep(0, 84 + (r & 3) * 2, 40); }
    arc_dirty(c * BLOCK_W, TOP_Y + r * BLOCK_H, BLOCK_W, BLOCK_H);
    hud();
    return 1;
}
static ARC_SMALL void frame(const struct arc_pad *pad)
{
    if (state == OVER) {
        if (pad->hit_fire) start();
        return;
    }
    struct arc_sprite *p = &sprites[PADDLE];
    int px = p->x + ((pad->right != 0) - (pad->left != 0)) * 6;
    if (px < 0) px = 0;
    if (px > ARC_W - PADDLE_W) px = ARC_W - PADDLE_W;
    arc_move(p, px, p->y);
    if (state == LOST) {
        if (--timer) return;
        if (!lives) {
            state = OVER;
            arc_score(score);
            arc_banner("GAME OVER", "PLAY: AGAIN   HOME: MENU");
            arc_tune(60, 55, 48);
            return;
        }
        ball_on_paddle();
    }
    if (state == AIM) {
        bx = (p->x + PADDLE_W / 2 - BALL / 2) << 8;
        arc_move(&sprites[BALL_SPRITE], bx >> 8, by >> 8);
        if (pad->hit_fire || pad->hit_up) {
            state = PLAY;
            int speed = 640 + (int)level * 48;
            vx = (int)arc_random(2) ? speed / 2 : -speed / 2;
            vy = -speed;
        }
        return;
    }
    /* Move in two half steps so a fast ball cannot skip a block. */
    for (int half = 0; half < 2; ++half) {
        bx += vx / 2;
        if (bx < 0) { bx = 0; vx = -vx; arc_beep(0, 60, 20); }
        if (bx > (ARC_W - BALL) << 8) { bx = (ARC_W - BALL) << 8; vx = -vx; arc_beep(0, 60, 20); }
        int x = bx >> 8, y = by >> 8;
        if (hit((x + (vx > 0 ? BALL : 0)) / BLOCK_W, (y + BALL / 2 - TOP_Y) / BLOCK_H) && y + BALL / 2 >= TOP_Y) {
            vx = -vx; bx += vx / 2;
        }
        by += vy / 2;
        if (by < (ARC_HUD + 2) << 8) { by = (ARC_HUD + 2) << 8; vy = -vy; arc_beep(0, 60, 20); }
        x = bx >> 8; y = by >> 8;
        int edge = y + (vy > 0 ? BALL : 0);
        if (edge >= TOP_Y && hit((x + BALL / 2) / BLOCK_W, (edge - TOP_Y) / BLOCK_H)) { vy = -vy; by += vy / 2; }
        /* Paddle: the angle follows where the ball lands on it. */
        y = by >> 8;
        if (vy > 0 && y + BALL >= PADDLE_Y && y + BALL <= PADDLE_Y + PADDLE_H && x + BALL >= p->x && x <= p->x + PADDLE_W) {
            int speed = 640 + (int)level * 48 + (int)(score / 100) * 16, offset = x + BALL / 2 - (p->x + PADDLE_W / 2);
            vx = offset * speed / (PADDLE_W / 2);
            if (vx > speed * 3 / 4) vx = speed * 3 / 4;
            if (vx < -speed * 3 / 4) vx = -speed * 3 / 4;
            vy = -(speed - (vx < 0 ? -vx : vx) / 3);
            by = (PADDLE_Y - BALL) << 8;
            arc_beep(0, 67, 30);
        }
    }
    if (by >> 8 > ARC_H) {
        --lives;
        state = LOST;
        timer = 30;
        arc_beep(0, 52, 100); arc_beep(110, 45, 200);
        hud();
        return;
    }
    arc_move(&sprites[BALL_SPRITE], bx >> 8, by >> 8);
    if (!blocks) {
        ++level;
        arc_tune(76, 83, 88);
        new_ice();
        ball_on_paddle();
        hud();
    }
}

const struct arc_game ice_game = {"ICE BREAKER", RGB(130, 200, 255), start, frame, ground, pixel, sprites, SPRITES};
#endif
