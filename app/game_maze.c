/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* VOLT MAZE: guide Volt the robot through a neon maze, collect every dot and
 * avoid the three sparks. An energy orb makes the sparks catchable for a few
 * seconds; a caught spark flies home and comes back. Clear the maze to reach
 * the next, faster level. Actors move pixel by pixel and only their own
 * rectangles are redrawn. */
#include "edition.h"
#ifdef FM1_ARCADE
#include "arcade.h"
#include <string.h>

enum { MW = 19, MH = 17, TILE = 12, OX = 6, OY = 30, SPARKS = 3, LIVES = 3 };
enum { NONE, WALL, DOT, ORB };
enum { RIGHT, DOWN, LEFT, UP, STOP };
enum { CHASE, SCARED, HOMING };
enum { PLAY_ON, DYING, OVER };
enum { BACK = RGB(6, 8, 18), WALL_FILL = RGB(18, 28, 84), WALL_EDGE = RGB(70, 110, 255),
       CREAM = RGB(255, 222, 170), VOLT = RGB(64, 220, 255), VISOR = RGB(8, 28, 48) };
static const char layout[MH][MW + 1] = {
    "###################",
    "#o.......#.......o#",
    "#.##.###.#.###.##.#",
    "#.................#",
    "#.##.#.#####.#.##.#",
    "#....#...#...#....#",
    "####.###.#.###.####",
    "####.#...G...#.####",
    "####.#.#####.#.####",
    "#........#........#",
    "#.##.###.#.###.##.#",
    "#o.#.....P.....#.o#",
    "##.#.#.#####.#.#.##",
    "#....#...#...#....#",
    "#.######.#.######.#",
    "#.................#",
    "###################"};
static const int8_t step_x[5] = {1, 0, -1, 0, 0}, step_y[5] = {0, 1, 0, -1, 0};
static const uint16_t spark_color[SPARKS] = {RGB(255, 140, 40), RGB(255, 80, 180), RGB(170, 110, 255)};

static uint8_t tiles[MH][MW];
static struct arc_sprite sprites[1 + SPARKS];
static uint8_t dir[1 + SPARKS], mode[SPARKS], want;
static unsigned speed_acc[1 + SPARKS], release[SPARKS], scared_timer, combo;
static unsigned score, lives, level, dots, state, timer;

static ARC_SMALL unsigned tile_at(int tx, int ty) { return tx < 0 || ty < 0 || tx >= MW || ty >= MH ? WALL : tiles[ty][tx]; }
static uint16_t ground(int x, int y)
{
    int tx = (x - OX) / TILE, ty = (y - OY) / TILE, lx = (x - OX) % TILE, ly = (y - OY) % TILE;
    if (x < OX || y < OY || tx >= MW || ty >= MH) return BACK;
    unsigned t = tiles[ty][tx];
    if (t == WALL) { /* neon edge on every side that faces a corridor */
        if ((lx < 2 && tile_at(tx - 1, ty) != WALL) || (lx >= TILE - 2 && tile_at(tx + 1, ty) != WALL) ||
            (ly < 2 && tile_at(tx, ty - 1) != WALL) || (ly >= TILE - 2 && tile_at(tx, ty + 1) != WALL))
            return WALL_EDGE;
        return WALL_FILL;
    }
    if (t == DOT && lx >= 5 && lx < 7 && ly >= 5 && ly < 7) return CREAM;
    if (t == ORB) {
        int dx = 2 * lx - 11, dy = 2 * ly - 11, d = dx * dx + dy * dy;
        if (d <= 49) return d <= 12 ? ARC_INK : ARC_AMBER;
    }
    return BACK;
}
static uint16_t pixel(const struct arc_sprite *s, int x, int y)
{
    int dx = 2 * x - 11, dy = 2 * y - 11;
    unsigned i = s->kind;
    int look_x = step_x[dir[i]], look_y = step_y[dir[i]];
    if (i == 0) { /* Volt: a round robot with a visor; it shrinks when hit */
        int r = state == DYING ? (int)timer / 4 : 6;
        if (dx * dx + dy * dy > 4 * r * r) return ARC_CLEAR;
        if (y >= 4 + look_y && y < 7 + look_y && x >= 2 && x < 10) {
            if (y == 5 + look_y && (x == 4 + look_x || x == 7 + look_x)) return ARC_INK;
            return VISOR;
        }
        return dx + dy < -8 ? RGB(190, 245, 255) : VOLT;
    }
    unsigned m = mode[i - 1];
    for (int e = 0; e < 2; ++e) { /* two eyes with pupils looking ahead */
        int ex = 3 + 4 * e + look_x, ey = 4 + look_y;
        if (x >= ex && x < ex + 2 && y >= ey && y < ey + 2)
            return x == ex + (look_x > 0) && y == ey + (look_y > 0) ? RGB(20, 20, 60) : ARC_INK;
    }
    if (m == HOMING || (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) > 12) return ARC_CLEAR;
    if (m == SCARED) return scared_timer < 60 && (scared_timer / 6) & 1 ? ARC_INK : RGB(60, 80, 255);
    return spark_color[i - 1];
}

static ARC_SMALL void hud(void)
{
    char left[16] = "SCORE ", right[16] = "LIFE ";
    arc_number(left + 6, score);
    arc_number(right + 5, lives);
    arc_hud(left, right);
}
static ARC_SMALL void place(unsigned i, int tx, int ty)
{
    struct arc_sprite *s = &sprites[i];
    s->w = s->h = TILE;
    s->kind = (uint8_t)i;
    arc_move(s, OX + tx * TILE, OY + ty * TILE);
    arc_show(s, 1);
    dir[i] = i ? UP : LEFT;
    speed_acc[i] = 0;
}
static ARC_SMALL void reset_actors(void)
{
    place(0, 9, 11);
    want = LEFT;
    for (unsigned i = 0; i < SPARKS; ++i) {
        place(1 + i, 8 + (int)i, 7);
        mode[i] = CHASE;
        release[i] = 30 + i * 70;
    }
    scared_timer = 0;
}
static ARC_SMALL void new_maze(void)
{
    dots = 0;
    for (int y = 0; y < MH; ++y)
        for (int x = 0; x < MW; ++x) {
            char c = layout[y][x];
            tiles[y][x] = c == '#' ? WALL : c == '.' ? DOT : c == 'o' ? ORB : NONE;
            dots += tiles[y][x] == DOT || tiles[y][x] == ORB;
        }
    arc_fill(0, ARC_HUD, ARC_W, ARC_H - ARC_HUD, BACK);
    arc_dirty(OX, OY, MW * TILE, MH * TILE);
    reset_actors();
}
static ARC_SMALL void start(void)
{
    memset(sprites, 0, sizeof sprites);
    score = 0; lives = LIVES; level = 1; state = PLAY_ON;
    new_maze();
    hud();
    arc_tune(64, 67, 72);
}
static ARC_SMALL unsigned open_dir(const struct arc_sprite *s, unsigned d)
{
    if (d == STOP) return 0;
    return tile_at((s->x - OX) / TILE + step_x[d], (s->y - OY) / TILE + step_y[d]) != WALL;
}
/* At a junction a spark picks the open way (not back, if it can help it)
 * that gets closest to its target. Scared sparks wander. */
static ARC_SMALL unsigned spark_choice(unsigned i)
{
    const struct arc_sprite *s = &sprites[1 + i], *v = &sprites[0];
    int tx = (v->x - OX) / TILE, ty = (v->y - OY) / TILE;
    if (mode[i] == HOMING) { tx = 9; ty = 7; }
    else if (i == 1) { tx += 4 * step_x[dir[0]]; ty += 4 * step_y[dir[0]]; } /* cuts Volt off */
    else if (i == 2 && (s->x - v->x) * (s->x - v->x) + (s->y - v->y) * (s->y - v->y) < 64 * TILE * TILE / 4) {
        tx = 1; ty = MH - 2; /* shy: retreats to its corner when close */
    }
    unsigned back = (dir[1 + i] + 2) % 4, best = back, best_d = ~0U, options = 0;
    for (unsigned d = 0; d < 4; ++d) {
        if (d == back || !open_dir(s, d)) continue;
        ++options;
        int nx = (s->x - OX) / TILE + step_x[d] - tx, ny = (s->y - OY) / TILE + step_y[d] - ty;
        unsigned dist = mode[i] == SCARED ? arc_random(100) : (unsigned)(nx * nx + ny * ny);
        if (dist < best_d) { best_d = dist; best = d; }
    }
    return options ? best : back;
}
/* Moves an actor one pixel; decisions happen on exact tile positions. */
static ARC_SMALL void step_actor(unsigned i)
{
    struct arc_sprite *s = &sprites[i];
    if ((s->x - OX) % TILE == 0 && (s->y - OY) % TILE == 0) {
        if (i == 0) {
            if (open_dir(s, want)) dir[0] = want;
            else if (!open_dir(s, dir[0])) return;
        } else {
            dir[i] = (uint8_t)spark_choice(i - 1);
            if (mode[i - 1] == HOMING && s->x == OX + 9 * TILE && s->y == OY + 7 * TILE) mode[i - 1] = CHASE;
        }
    } else if (i == 0 && want == (dir[0] + 2) % 4) {
        dir[0] = want; /* reversing is allowed anywhere */
    }
    arc_move(s, s->x + step_x[dir[i]], s->y + step_y[dir[i]]);
}
static ARC_SMALL void eat(void)
{
    const struct arc_sprite *v = &sprites[0];
    int tx = (v->x - OX + TILE / 2) / TILE, ty = (v->y - OY + TILE / 2) / TILE;
    unsigned t = tiles[ty][tx];
    if (t != DOT && t != ORB) return;
    tiles[ty][tx] = NONE;
    arc_dirty(OX + tx * TILE, OY + ty * TILE, TILE, TILE);
    --dots;
    if (t == DOT) { score += 10; arc_beep(0, (dots & 1) ? 76 : 79, 25); }
    else {
        score += 50;
        combo = 0;
        scared_timer = level < 5 ? 210 - level * 30 : 75;
        for (unsigned i = 0; i < SPARKS; ++i)
            if (mode[i] == CHASE) { mode[i] = SCARED; dir[1 + i] = (uint8_t)((dir[1 + i] + 2) % 4); }
        arc_beep(0, 60, 60); arc_beep(70, 67, 60); arc_beep(140, 72, 60);
    }
    hud();
}
static ARC_SMALL void frame(const struct arc_pad *pad)
{
    if (state == OVER) {
        if (pad->hit_fire) start();
        return;
    }
    if (state == DYING) {
        arc_dirty(sprites[0].x, sprites[0].y, TILE, TILE);
        if (--timer) return;
        if (!lives) {
            state = OVER;
            arc_score(score);
            arc_banner("GAME OVER", "PLAY: AGAIN   HOME: MENU");
            arc_tune(60, 55, 48);
            return;
        }
        state = PLAY_ON;
        reset_actors();
        return;
    }
    if (pad->hit_left || pad->left) want = LEFT;
    if (pad->hit_right || pad->right) want = RIGHT;
    if (pad->hit_up || pad->up) want = UP;
    if (pad->hit_down || pad->down) want = DOWN;
    /* Speeds in quarter pixels per frame. */
    unsigned volt_speed = 7 + (level > 4 ? 4 : level);
    for (unsigned i = 0; i <= SPARKS; ++i) {
        unsigned speed = i == 0 ? volt_speed : mode[i - 1] == HOMING ? 16 : mode[i - 1] == SCARED ? 4 : 5 + (level > 5 ? 5 : level);
        if (i && release[i - 1]) { --release[i - 1]; continue; }
        speed_acc[i] += speed;
        while (speed_acc[i] >= 4) { speed_acc[i] -= 4; step_actor(i); if (i == 0) eat(); }
    }
    if (scared_timer && !--scared_timer)
        for (unsigned i = 0; i < SPARKS; ++i)
            if (mode[i] == SCARED) mode[i] = CHASE;
    if (scared_timer) /* the blue sparks flash white as the orb wears off */
        for (unsigned i = 0; i < SPARKS; ++i)
            if (mode[i] == SCARED && scared_timer < 60) arc_dirty(sprites[1 + i].x, sprites[1 + i].y, TILE, TILE);
    for (unsigned i = 0; i < SPARKS; ++i) {
        const struct arc_sprite *s = &sprites[1 + i], *v = &sprites[0];
        int dx = s->x - v->x, dy = s->y - v->y;
        if (dx > -8 && dx < 8 && dy > -8 && dy < 8 && mode[i] != HOMING) {
            if (mode[i] == SCARED) {
                mode[i] = HOMING;
                score += 100U << (combo < 3 ? combo++ : 3);
                arc_beep(0, 84, 50); arc_beep(60, 91, 80);
                hud();
            } else {
                --lives;
                state = DYING;
                timer = 24;
                arc_beep(0, 55, 100); arc_beep(110, 50, 100); arc_beep(220, 43, 250);
                hud();
                return;
            }
        }
    }
    if (!dots) {
        ++level;
        arc_tune(72, 79, 84);
        new_maze();
        hud();
    }
}

const struct arc_game maze_game = {"VOLT MAZE", RGB(64, 220, 255), start, frame, ground, pixel, sprites, 1 + SPARKS};
#endif
