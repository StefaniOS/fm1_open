/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* VOLT MAZE: guide Volt the chomping robot through a neon maze, collect every dot and
 * avoid the sparks. An energy orb makes the sparks catchable for a while; a
 * caught spark flies home and comes back. Level 1 has one slow spark, a second
 * joins at level 2 and a third at level 3; each level is a little faster.
 * Actors move pixel by pixel and only their own squares are redrawn. */
#include "edition.h"
#ifdef FM1_ARCADE
#include "arcade.h"
#include <string.h>

enum { MW = 15, MH = 13, TILE = 16, OX = 0, OY = 26, SPARKS = 3, LIVES = 3, HOME_X = 7, HOME_Y = 5 };
enum { NONE, WALL, DOT, ORB };
enum { RIGHT, DOWN, LEFT, UP };
enum { CHASE, SCARED, HOMING };
enum { PLAY_ON, DYING, OVER };
enum { BACK = RGB(6, 8, 18), WALL_FILL = RGB(18, 28, 84), WALL_EDGE = RGB(70, 110, 255),
       CREAM = RGB(255, 222, 170), VOLT = RGB(64, 220, 255), VISOR = RGB(8, 28, 48) };
static const char layout[MH][MW + 1] = {
    "###############",
    "#o.....#.....o#",
    "#.###.###.###.#",
    "#.............#",
    "#.#.##.#.##.#.#",
    "#.#.... ....#.#",
    "#...##...##...#",
    "#.#.........#.#",
    "#.#.##.#.##.#.#",
    "#.............#",
    "#.###.###.###.#",
    "#o.....P.....o#",
    "###############"};
static const int8_t step_x[4] = {1, 0, -1, 0}, step_y[4] = {0, 1, 0, -1};
static const uint16_t spark_color[SPARKS] = {RGB(255, 140, 40), RGB(255, 80, 180), RGB(170, 110, 255)};

static uint8_t tiles[MH][MW];
static struct arc_sprite sprites[1 + SPARKS];
static uint8_t dir[1 + SPARKS], mode[SPARKS], want;
static unsigned speed_acc[1 + SPARKS], release[SPARKS], scared_timer, combo, sparks;
static unsigned score, lives, level, dots, state, timer;

static ARC_SMALL unsigned tile_at(int tx, int ty) { return tx < 0 || ty < 0 || tx >= MW || ty >= MH ? WALL : tiles[ty][tx]; }
static uint16_t ground(int x, int y)
{
    if (x < OX || y < OY || x >= OX + MW * TILE || y >= OY + MH * TILE) return BACK;
    int tx = (x - OX) / TILE, ty = (y - OY) / TILE, lx = (x - OX) % TILE, ly = (y - OY) % TILE;
    unsigned t = tiles[ty][tx];
    if (t == WALL) { /* neon edge on every side that faces a corridor */
        if ((lx < 2 && tile_at(tx - 1, ty) != WALL) || (lx >= TILE - 2 && tile_at(tx + 1, ty) != WALL) ||
            (ly < 2 && tile_at(tx, ty - 1) != WALL) || (ly >= TILE - 2 && tile_at(tx, ty + 1) != WALL))
            return WALL_EDGE;
        return WALL_FILL;
    }
    int dx = 2 * lx - 15, dy = 2 * ly - 15, d = dx * dx + dy * dy;
    if (t == DOT && d <= 13) return CREAM;
    if (t == ORB && d <= 64) return d <= 16 ? ARC_INK : ARC_AMBER;
    return BACK;
}
static uint16_t pixel(const struct arc_sprite *s, int x, int y)
{
    unsigned i = s->kind;
    int look_x = step_x[dir[i]], look_y = step_y[dir[i]];
    if (i == 0) { /* Volt: a round robot with an antenna, one eye and a big mouth that chomps as it moves */
        int r = state == DYING ? (int)timer / 3 : 7;
        int dx = 2 * x - 15, dy = 2 * y - 17;
        if (state != DYING && dir[0] != UP && x >= 7 && x <= 8 && y <= 1) return y == 0 ? ARC_RED : ARC_INK; /* antenna */
        if (dx * dx + dy * dy > 4 * r * r + 4 * r) return ARC_CLEAR;
        /* Mouth: a wedge toward the way Volt faces, opening wide and shutting
         * every 16 pixels of travel (shut at 0, about 95 degrees wide at 8). */
        int phase = (s->x + s->y) & 15, tri = phase < 8 ? phase : 16 - phase, open = state == DYING ? 12 : tri + tri / 8;
        int ahead = dx * look_x + dy * look_y, side = dx * look_y - dy * look_x;
        if (ahead > 0 && (side < 0 ? -side : side) * 8 <= ahead * open) return ARC_CLEAR;
        int ex = look_x * 3 + (look_x ? 0 : -7) - dx, ey = -look_y * 4 + (look_x ? -8 : 0) - dy; /* eye above or beside the mouth */
        if (state != DYING && ex * ex + ey * ey <= 10) return ex * ex + ey * ey <= 3 ? VISOR : ARC_INK;
        int shine_x = dx + 7, shine_y = dy + 7; /* a small highlight up and to the left */
        return shine_x * shine_x + shine_y * shine_y <= 8 && dir[0] != LEFT && dir[0] != UP ? RGB(190, 245, 255) : VOLT;
    }
    unsigned m = mode[i - 1];
    for (int e = 0; e < 2; ++e) { /* two big eyes with pupils looking ahead */
        int ex = 3 + 6 * e + look_x, ey = 5 + look_y;
        if (x >= ex && x < ex + 4 && y >= ey && y < ey + 4) {
            int px = ex + 1 + (look_x > 0) - (look_x < 0), py = ey + 1 + (look_y > 0) - (look_y < 0);
            return (x == px || x == px + 1) && (y == py || y == py + 1) ? RGB(20, 20, 60) : ARC_INK;
        }
    }
    int dx = 2 * x - 15, dy = 2 * y - 15;
    if (m == HOMING || (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) > 16) return ARC_CLEAR; /* diamond */
    if (m == SCARED) return scared_timer < 75 && (scared_timer / 8) & 1 ? ARC_INK : RGB(60, 80, 255);
    return spark_color[i - 1];
}

static ARC_SMALL void hud(void)
{
    char left[16] = "SCORE ", right[16] = "LV  LIFE ";
    arc_number(left + 6, score);
    right[2] = (char)('0' + (level > 9 ? 9 : level));
    arc_number(right + 9, lives);
    arc_hud(left, right);
}
static ARC_SMALL void place(unsigned i, int tx, int ty)
{
    struct arc_sprite *s = &sprites[i];
    s->w = s->h = TILE;
    s->kind = (uint8_t)i;
    arc_move(s, OX + tx * TILE, OY + ty * TILE);
    arc_show(s, i == 0 || i <= sparks);
    dir[i] = i ? UP : LEFT;
    speed_acc[i] = 0;
}
static ARC_SMALL void reset_actors(void)
{
    sparks = level < SPARKS ? level : SPARKS;
    place(0, 7, 11);
    want = LEFT;
    for (unsigned i = 0; i < SPARKS; ++i) {
        place(1 + i, HOME_X - 1 + (int)i, HOME_Y);
        mode[i] = CHASE;
        release[i] = 60 + i * 90;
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
    return tile_at((s->x - OX) / TILE + step_x[d], (s->y - OY) / TILE + step_y[d]) != WALL;
}
/* At a junction a spark picks the open way (not back, if it can help it)
 * that gets closest to its target. Scared sparks wander. */
static ARC_SMALL unsigned spark_choice(unsigned i)
{
    const struct arc_sprite *s = &sprites[1 + i], *v = &sprites[0];
    int tx = (v->x - OX) / TILE, ty = (v->y - OY) / TILE;
    if (mode[i] == HOMING) { tx = HOME_X; ty = HOME_Y; }
    else if (i == 1) { tx += 3 * step_x[dir[0]]; ty += 3 * step_y[dir[0]]; } /* cuts Volt off */
    else if (i == 2 && (s->x - v->x) * (s->x - v->x) + (s->y - v->y) * (s->y - v->y) < 16 * TILE * TILE) {
        tx = 1; ty = MH - 2; /* shy: retreats to its corner when close */
    }
    unsigned back = (dir[1 + i] + 2) % 4, best = back, best_d = ~0U, options = 0;
    for (unsigned d = 0; d < 4; ++d) {
        if (d == back || !open_dir(s, d)) continue;
        ++options;
        int nx = (s->x - OX) / TILE + step_x[d] - tx, ny = (s->y - OY) / TILE + step_y[d] - ty;
        /* Early levels: a third of the choices are random, so sparks are easier to dodge. */
        unsigned dist = mode[i] == SCARED || (level < 3 && arc_random(3) == 0) ? arc_random(100) : (unsigned)(nx * nx + ny * ny);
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
            if (mode[i - 1] == HOMING && s->x == OX + HOME_X * TILE && s->y == OY + HOME_Y * TILE) mode[i - 1] = CHASE;
            dir[i] = (uint8_t)spark_choice(i - 1);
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
        scared_timer = level < 6 ? 330 - level * 40 : 90;
        for (unsigned i = 0; i < sparks; ++i)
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
    /* Speeds in quarter pixels per frame: Volt 2 px, sparks 1 px at level 1. */
    for (unsigned i = 0; i <= sparks; ++i) {
        unsigned speed = i == 0 ? 8 + (level > 4 ? 2 : level / 2) :
                         mode[i - 1] == HOMING ? 16 : mode[i - 1] == SCARED ? 3 : 3 + (level > 5 ? 5 : level);
        if (i && release[i - 1]) { --release[i - 1]; continue; }
        speed_acc[i] += speed;
        while (speed_acc[i] >= 4) { speed_acc[i] -= 4; step_actor(i); if (i == 0) eat(); }
    }
    if (scared_timer && !--scared_timer)
        for (unsigned i = 0; i < sparks; ++i)
            if (mode[i] == SCARED) mode[i] = CHASE;
    if (scared_timer) /* the blue sparks flash white as the orb wears off */
        for (unsigned i = 0; i < sparks; ++i)
            if (mode[i] == SCARED && scared_timer < 75) arc_dirty(sprites[1 + i].x, sprites[1 + i].y, TILE, TILE);
    for (unsigned i = 0; i < sparks; ++i) {
        const struct arc_sprite *s = &sprites[1 + i], *v = &sprites[0];
        int dx = s->x - v->x, dy = s->y - v->y;
        if (dx > -10 && dx < 10 && dy > -10 && dy < 10 && mode[i] != HOMING) {
            if (mode[i] == SCARED) {
                mode[i] = HOMING;
                score += 100U << (combo < 3 ? combo++ : 3);
                arc_beep(0, 84, 50); arc_beep(60, 91, 80);
                hud();
            } else {
                --lives;
                state = DYING;
                timer = 21;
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
