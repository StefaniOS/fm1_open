/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* PING PONG: 1 player against the FM1, or 2 players on one FM1.
 * 1 player: move the left (cyan) paddle with up/down on either key cross, or
 * OCT- (up) / OCT+ (down). 2 players: left paddle on the low cross
 * (G#3 up, G3 down) or OCT-/OCT+, right (amber) paddle on the high cross
 * (D#5 up, D5 down). Where the ball meets the paddle sets its angle; every
 * rally hit speeds it up. First to 7 wins.
 * Only the two paddles and the ball are redrawn while playing. */
#include "edition.h"
#ifdef FM1_ARCADE
#include "arcade.h"
#include <string.h>

enum { TOP = ARC_HUD + 2, BOTTOM = ARC_H - 2, PADDLE_W = 6, PADDLE_H = 36, BALL = 6,
       YOU_X = 10, CPU_X = ARC_W - 10 - PADDLE_W, WIN = 7 };
enum { YOU, CPU, BALL_SPRITE, SPRITES };
enum { CHOOSE, SERVE, PLAY, DONE };
enum { TABLE = RGB(14, 34, 58), TABLE_LINE = RGB(200, 215, 235) };

static struct arc_sprite sprites[SPRITES];
static int bx, by, vx, vy; /* ball, in 1/256 pixel */
static unsigned you, cpu, state, timer, serve_to_cpu;
static int cpu_aim; /* where on its paddle the FM1 tries to meet the ball this rally */
static unsigned players = 1;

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
    if (players == 2) { memcpy(left, "P1  ", 4); memcpy(right, "P2  ", 4); }
    arc_number(left + 4, you);
    arc_number(right + 4, cpu);
    arc_hud(left, right);
}
/* Mode choice shown when the game starts and after each match. */
static ARC_SMALL void choose_draw(void)
{
    arc_fill(30, 70, 180, 104, ARC_PANEL);
    arc_fill(30, 70, 180, 3, ARC_AMBER);
    arc_center(84, "PING PONG", 2, ARC_INK, ARC_PANEL);
    arc_center(112, players == 1 ? "> 1 PLAYER <" : "  1 PLAYER  ", 2, players == 1 ? ARC_AMBER : ARC_DIM, ARC_PANEL);
    arc_center(134, players == 2 ? "> 2 PLAYERS <" : "  2 PLAYERS  ", 2, players == 2 ? ARC_AMBER : ARC_DIM, ARC_PANEL);
    arc_center(160, "UP/DOWN CHOOSE   PLAY START", 1, ARC_DIM, ARC_PANEL);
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
    int speed = 420 + (int)(you + cpu) * 24; /* gentle first serves, livelier later */
    vx = serve_to_cpu ? speed : -speed;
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
    state = CHOOSE;
    arc_hud("PING PONG", "");
    arc_fill(0, ARC_HUD, ARC_W, ARC_H - ARC_HUD, TABLE);
    choose_draw();
}
static ARC_SMALL void begin_match(void)
{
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
        arc_banner(players == 2 ? (you == WIN ? "P1 WINS!" : "P2 WINS!") : you == WIN ? "YOU WIN!" : "FM1 WINS",
                   "PLAY: NEW MATCH   HOME: MENU");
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
    if (state == CHOOSE) {
        if (pad->hit_up || pad->hit_down || pad->hit_left || pad->hit_right) {
            players = 3 - players;
            arc_beep(0, 67, 30);
            choose_draw();
        }
        if (pad->hit_fire) begin_match();
        return;
    }
    if (players == 2) {
        move_paddle(&sprites[YOU], (pad->down1 - pad->up1) * 5);
        move_paddle(&sprites[CPU], (pad->down2 - pad->up2) * 5);
    } else {
        int up = pad->up || pad->left, down = pad->down || pad->right;
        move_paddle(&sprites[YOU], (down - up) * 5);
    }
    struct arc_sprite *c = &sprites[CPU];
    if (players == 1) {
        /* The FM1 reacts once the ball crosses the net and has a top speed,
         * so steep fast returns can beat it. */
        int target = vx > 0 && bx >> 8 > ARC_W / 2 ? (by >> 8) + BALL / 2 - cpu_aim * 3 / 4 : (TOP + BOTTOM) / 2;
        int diff = target - (c->y + PADDLE_H / 2), limit = 2 + (int)(you + cpu) / 4;
        if (limit > 5) limit = 5;
        move_paddle(c, diff > limit ? limit : diff < -limit ? -limit : diff);
    }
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
