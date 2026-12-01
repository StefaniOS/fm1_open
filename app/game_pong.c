/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* PING PONG: you (left, cyan) against the FM1 (right, amber). Move with
 * up/down on a key cross, or OCT- (up) and OCT+ (down). Where the ball meets
 * the paddle sets its angle; every rally hit speeds it up. First to 7 wins.
 * Only the two paddles and the ball are redrawn while playing. */
#include "edition.h"
#ifdef FM1_ARCADE
#include "arcade.h"
#include <string.h>

enum { TOP = ARC_HUD + 2, BOTTOM = ARC_H - 2, PADDLE_W = 6, PADDLE_H = 36, BALL = 6,
       YOU_X = 10, CPU_X = ARC_W - 10 - PADDLE_W, WIN = 7 };
enum { YOU, CPU, BALL_SPRITE, SPRITES };
enum { SERVE, PLAY, DONE };
enum { TABLE = RGB(14, 34, 58), TABLE_LINE = RGB(200, 215, 235) };

static struct arc_sprite sprites[SPRITES];
static int bx, by, vx, vy; /* ball, in 1/256 pixel */
static unsigned you, cpu, state, timer, serve_to_cpu;
static int cpu_aim; /* where on its paddle the FM1 tries to meet the ball this rally */

static uint16_t ground(int x, int y)
{
    if (y < TOP || y >= BOTTOM) return TABLE_LINE;
    if (x >= ARC_W / 2 - 1 && x < ARC_W / 2 + 1 && (y - TOP) % 12 < 7) return RGB(90, 110, 140);
    return TABLE;
}
static uint16_t pixel(const struct arc_sprite *s, int x, int y)
{
    if (s->kind == BALL_SPRITE) {
        int dx = 2 * x - 5, dy = 2 * y - 5;
        return dx * dx + dy * dy <= 30 ? (dx + dy < -3 ? ARC_INK : RGB(255, 245, 210)) : ARC_CLEAR;
    }
    if ((y == 0 || y == PADDLE_H - 1) && (x == 0 || x == PADDLE_W - 1)) return ARC_CLEAR; /* rounded ends */
    uint16_t c = s->kind == YOU ? ARC_CYAN : ARC_AMBER;
    return x == 1 ? RGB(240, 250, 255) : c;
}

static ARC_SMALL void hud(void)
{
    char left[12] = "YOU ", right[12] = "FM1 ";
    arc_number(left + 4, you);
    arc_number(right + 4, cpu);
    arc_hud(left, right);
}
static ARC_SMALL void place_ball(void)
{
    arc_move(&sprites[BALL_SPRITE], bx >> 8, by >> 8);
}
static ARC_SMALL void serve(void)
{
    state = SERVE;
    timer = 40;
    bx = (ARC_W / 2 - BALL / 2) << 8;
    by = ((TOP + BOTTOM) / 2 - BALL / 2) << 8;
    vx = serve_to_cpu ? 640 : -640;
    vy = (int)arc_random(512) - 256;
    place_ball();
}
static ARC_SMALL void start(void)
{
    memset(sprites, 0, sizeof sprites);
    for (unsigned i = YOU; i <= CPU; ++i) {
        sprites[i].w = PADDLE_W; sprites[i].h = PADDLE_H; sprites[i].kind = (uint8_t)i; sprites[i].on = 1;
        sprites[i].x = i == YOU ? YOU_X : CPU_X;
        sprites[i].y = (TOP + BOTTOM - PADDLE_H) / 2;
    }
    sprites[BALL_SPRITE].w = sprites[BALL_SPRITE].h = BALL;
    sprites[BALL_SPRITE].kind = BALL_SPRITE;
    sprites[BALL_SPRITE].on = 1;
    you = cpu = 0;
    serve_to_cpu = 0;
    hud();
    arc_dirty(0, ARC_HUD, ARC_W, ARC_H - ARC_HUD);
    serve();
    arc_tune(72, 79, 84);
}
static ARC_SMALL void move_paddle(struct arc_sprite *p, int dy)
{
    int y = p->y + dy;
    if (y < TOP) y = TOP;
    if (y > BOTTOM - PADDLE_H) y = BOTTOM - PADDLE_H;
    arc_move(p, p->x, y);
}
/* Returns 1 when the paddle returned the ball. */
static ARC_SMALL int bounce(const struct arc_sprite *p, int toward_right)
{
    int ball_x = bx >> 8, ball_y = by >> 8;
    if (ball_y + BALL < p->y || ball_y > p->y + PADDLE_H) return 0;
    if (toward_right ? ball_x + BALL < p->x || ball_x > p->x + PADDLE_W : ball_x > p->x + PADDLE_W || ball_x + BALL < p->x)
        return 0;
    int speed = (vx < 0 ? -vx : vx) * 9 / 8;
    if (speed > 2400) speed = 2400;
    vx = toward_right ? -speed : speed;
    /* -1 at the top end of the paddle, +1 at the bottom: steeper returns at the ends. */
    int offset = (ball_y + BALL / 2) - (p->y + PADDLE_H / 2);
    vy = offset * speed / (PADDLE_H / 2) + ((int)arc_random(5) - 2) * 48; /* a little spin */
    if (vy > -120 && vy < 120) vy = vy < 0 ? -120 : 120; /* never perfectly flat */
    if (!toward_right) cpu_aim = (int)arc_random(PADDLE_H) - PADDLE_H / 2;
    bx = (toward_right ? p->x - BALL : p->x + PADDLE_W) << 8;
    arc_beep(0, toward_right ? 67 : 72, 40);
    return 1;
}
static ARC_SMALL void point(unsigned to_you)
{
    if (to_you) ++you; else ++cpu;
    hud();
    serve_to_cpu = !to_you;
    if (you == WIN || cpu == WIN) {
        state = DONE;
        arc_score(you);
        arc_banner(you == WIN ? "YOU WIN!" : "FM1 WINS", "PLAY: NEW MATCH   HOME: MENU");
        if (you == WIN) arc_tune(72, 76, 84); else arc_tune(60, 55, 48);
        return;
    }
    if (to_you) { arc_beep(0, 79, 60); arc_beep(70, 84, 120); }
    else { arc_beep(0, 52, 80); arc_beep(90, 45, 160); }
    serve();
}
static ARC_SMALL void frame(const struct arc_pad *pad)
{
    if (state == DONE) {
        if (pad->hit_fire) start();
        return;
    }
    int up = pad->up || pad->left, down = pad->down || pad->right;
    move_paddle(&sprites[YOU], (down - up) * 5);
    /* The FM1 follows the ball when it is coming, with a speed limit. */
    struct arc_sprite *c = &sprites[CPU];
    /* It reacts once the ball crosses the net and has a top speed, so steep
     * fast returns can beat it. */
    int target = vx > 0 && bx >> 8 > ARC_W / 2 ? (by >> 8) + BALL / 2 - cpu_aim * 3 / 4 : (TOP + BOTTOM) / 2;
    int diff = target - (c->y + PADDLE_H / 2), limit = 3 + (int)(you + cpu) / 6;
    if (limit > 5) limit = 5;
    move_paddle(c, diff > limit ? limit : diff < -limit ? -limit : diff);
    if (state == SERVE) {
        if (--timer) return;
        state = PLAY;
    }
    bx += vx;
    by += vy;
    if (by < TOP << 8) { by = TOP << 8; vy = -vy; arc_beep(0, 60, 25); }
    if (by > (BOTTOM - BALL) << 8) { by = (BOTTOM - BALL) << 8; vy = -vy; arc_beep(0, 60, 25); }
    if (vx < 0) bounce(&sprites[YOU], 0);
    else bounce(c, 1);
    if (bx >> 8 < -BALL) { point(0); return; }
    if (bx >> 8 > ARC_W) { point(1); return; }
    place_ball();
}

const struct arc_game pong_game = {"PING PONG", RGB(255, 180, 40), start, frame, ground, pixel, sprites, SPRITES};
#endif
