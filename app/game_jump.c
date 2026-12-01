/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* PIP JUMP: an original flip-screen platformer. Run with left/right, jump
 * with up or PLAY (hold for a higher jump). Land on slugs to stomp them, bump
 * crates from below, collect gems, avoid spikes and pits, and reach the flag.
 * Each level is four screens wide; walking off an edge shows the next screen,
 * so the display never has to scroll. */
#include "edition.h"
#ifdef FM1_ARCADE
#include "arcade.h"
#include <string.h>

enum { TILE = 16, SW = 15, SH = 13, SCREENS = 4, MAPW = SW * SCREENS, OY = 26, LEVELS = 2, ENEMIES = 6, LIVES = 3 };
enum { PIP, SPRITES = 1 + ENEMIES };
enum { PLAY_ON, DYING, CLEAR, OVER };
/* Motion in 1/16 pixel. */
enum { GRAVITY = 9, MAX_FALL = 112, JUMP = 130, JUMP_CUT = 40, RUN = 40, ACCEL = 6, STOMP_BOUNCE = 90 };
enum { SKY_A = RGB(96, 170, 255), SKY_B = RGB(124, 190, 255), SKY_C = RGB(156, 208, 255),
       GRASS = RGB(70, 190, 70), GRASS_LIGHT = RGB(150, 235, 110), DIRT = RGB(150, 96, 52), DIRT_DARK = RGB(116, 72, 40),
       STONE = RGB(150, 156, 170), STONE_LIGHT = RGB(205, 210, 222), STONE_DARK = RGB(92, 96, 110),
       WOOD = RGB(214, 140, 60), WOOD_DARK = RGB(140, 84, 34), PIP_BODY = RGB(255, 140, 40), SLUG = RGB(160, 80, 220) };

#include "game_jump_levels.inc"
static const char (*const levels[LEVELS])[61] = {level_1, level_2};

static char map[SH][MAPW];
static struct arc_sprite sprites[SPRITES];
static struct { int16_t x, y; int8_t dir; uint8_t state, timer; } slug[ENEMIES]; /* state: 0 none, 1 walking, 2 squashed */
static int px, py, vx, vy, start_x, start_y; /* Pip: world position and speed, 1/16 px */
static int screen, facing, on_ground, jump_held, anim;
static unsigned score, lives, level, state, timer, slugs;

static ARC_SMALL char tile(int tx, int ty)
{
    if (tx < 0 || tx >= MAPW) return '#'; /* level ends are walls */
    if (ty < 0 || ty >= SH) return ' ';
    return map[ty][tx];
}
static ARC_SMALL int solid(int tx, int ty)
{
    char t = tile(tx, ty);
    return t == '#' || t == '=' || t == '+' || t == 'u';
}
static uint16_t ground(int x, int y)
{
    int wy = y - OY, wx = x + screen * SW * TILE;
    uint16_t sky = wy < 70 ? SKY_A : wy < 140 ? SKY_B : SKY_C;
    if (wy < 0 || wy >= SH * TILE) return sky;
    int tx = wx / TILE, ty = wy / TILE, lx = wx % TILE, ly = wy % TILE;
    switch (map[ty][tx]) {
    case '#':
        if (ly < 4 && tile(tx, ty - 1) != '#') return ly == 0 ? GRASS_LIGHT : GRASS;
        return (lx * 7 + ly * 5 + tx * 3) % 11 == 0 ? DIRT_DARK : DIRT;
    case '=':
        if (ly == 0 || lx == 0) return STONE_LIGHT;
        return ly == TILE - 1 || lx == TILE - 1 ? STONE_DARK : STONE;
    case '+': case 'u': {
        uint16_t wood = map[ty][tx] == '+' ? WOOD : WOOD_DARK;
        if (lx == 0 || ly == 0 || lx == TILE - 1 || ly == TILE - 1 || lx == ly || lx == TILE - 1 - ly) return RGB(70, 40, 20);
        return wood;
    }
    case '*': {
        int d = (lx < 8 ? 7 - lx : lx - 8) + (ly < 8 ? 7 - ly : ly - 8);
        if (d <= 6) return d <= 2 && lx < 8 && ly < 8 ? ARC_INK : RGB(80, 230, 230);
        return sky;
    }
    case '^':
        if (ly >= 8) {
            int h = ly - 8, c = lx % 8;
            if ((c < 4 ? 3 - c : c - 4) * 2 <= h) return ly == TILE - 1 ? STONE_DARK : STONE_LIGHT;
        }
        return sky;
    case '|':
        return lx == 7 || lx == 8 ? STONE : sky;
    case 'F':
        if (ly < 2 && lx >= 6 && lx <= 9) return ARC_AMBER;
        if (lx == 7 || lx == 8) return STONE;
        if (lx >= 9 && ly >= 2 && ly < 10 && lx - 9 <= (ly < 6 ? ly - 2 : 9 - ly) * 2) return RGB(60, 200, 90);
        return sky;
    }
    return sky;
}
static uint16_t pixel(const struct arc_sprite *s, int x, int y)
{
    if (s->kind == PIP) { /* round body, leaf sprout, big eyes, little feet */
        if (state == DYING && (timer / 3) & 1) return ARC_CLEAR;
        if ((x == 8 || x == 9) && y <= 2) return RGB(60, 200, 90);
        if (x >= 10 && x <= 11 && y == 1) return RGB(60, 200, 90);
        int lift = anim & 1;
        if (y >= 14 && ((x >= 4 && x <= 6 && !(lift && y == 15)) || (x >= 9 && x <= 11 && !(!lift && y == 15) && on_ground)))
            return RGB(90, 40, 10);
        int dx = x - 8, dy = y - 8;
        if (dx * dx + dy * dy > 40) return ARC_CLEAR;
        for (int e = 0; e < 2; ++e) {
            int ex = 5 + 4 * e + facing, ey = 6;
            if (x >= ex && x < ex + 3 && y >= ey && y < ey + 4)
                return x == ex + 1 + (facing > 0) - (facing < 0) && y >= ey + 1 && y < ey + 3 ? RGB(20, 20, 30) : ARC_INK;
        }
        return dx + dy < -6 ? RGB(255, 200, 120) : PIP_BODY;
    }
    unsigned i = (unsigned)s->kind - 1;
    if (slug[i].state == 2) /* squashed */
        return y >= 13 && x >= 1 && x < 15 ? SLUG : ARC_CLEAR;
    int dx = x - 8, dy = y - 11;
    if (dx * dx * 16 + dy * dy * 49 > 49 * 16) return ARC_CLEAR; /* half-dome body */
    for (int e = 0; e < 2; ++e) {
        int ex = 4 + 5 * e + slug[i].dir;
        if (x >= ex && x < ex + 3 && y >= 8 && y < 11)
            return x == ex + 1 + slug[i].dir && y == 9 ? RGB(20, 20, 30) : ARC_INK;
    }
    return dy < -2 && dx < 0 ? RGB(200, 140, 250) : SLUG;
}

static ARC_SMALL void hud(void)
{
    char left[16] = "SCORE ", right[16] = "LV  LIFE ";
    arc_number(left + 6, score);
    right[2] = (char)('0' + level);
    arc_number(right + 9, lives);
    arc_hud(left, right);
}
/* Places every sprite for the current screen. */
static ARC_SMALL void show_screen(void)
{
    int left = screen * SW * TILE;
    sprites[PIP].x = (int16_t)((px >> 4) - left);
    sprites[PIP].y = (int16_t)((py >> 4) + OY);
    for (unsigned i = 0; i < ENEMIES; ++i) {
        struct arc_sprite *s = &sprites[1 + i];
        s->x = (int16_t)(slug[i].x - left);
        s->y = (int16_t)(slug[i].y + OY);
        s->on = slug[i].state && s->x > -TILE && s->x < ARC_W;
    }
    arc_dirty(0, ARC_HUD, ARC_W, ARC_H - ARC_HUD);
}
static ARC_SMALL void load_level(void)
{
    memset(slug, 0, sizeof slug);
    slugs = 0;
    for (int y = 0; y < SH; ++y)
        for (int x = 0; x < MAPW; ++x) {
            char c = levels[level - 1][y][x];
            if (c == 'P') { start_x = x * TILE << 4; start_y = y * TILE << 4; c = ' '; }
            if (c == 'e') {
                if (slugs < ENEMIES) {
                    slug[slugs].x = (int16_t)(x * TILE); slug[slugs].y = (int16_t)(y * TILE);
                    slug[slugs].dir = -1; slug[slugs].state = 1; ++slugs;
                }
                c = ' ';
            }
            map[y][x] = c;
        }
}
static ARC_SMALL void respawn(void)
{
    px = start_x; py = start_y; vx = vy = 0; facing = 1; on_ground = 0; screen = 0;
    state = PLAY_ON;
    show_screen();
}
static ARC_SMALL void start(void)
{
    memset(sprites, 0, sizeof sprites);
    for (unsigned i = 0; i < SPRITES; ++i) { sprites[i].w = sprites[i].h = TILE; sprites[i].kind = (uint8_t)i; }
    sprites[PIP].on = 1;
    score = 0; lives = LIVES; level = 1;
    load_level();
    respawn();
    hud();
    arc_tune(67, 72, 79);
}
/* Pip's body box at a world pixel position touches a solid tile. */
static ARC_SMALL int blocked(int x, int y)
{
    for (int ty = (y + 2) / TILE; ty <= (y + 15) / TILE; ++ty)
        for (int tx = (x + 3) / TILE; tx <= (x + 12) / TILE; ++tx)
            if (solid(tx, ty)) return 1;
    return 0;
}
static ARC_SMALL void lose_life(void)
{
    --lives;
    state = DYING;
    timer = 36;
    arc_beep(0, 60, 80); arc_beep(90, 55, 80); arc_beep(180, 48, 220);
    hud();
}
/* What Pip touches: gems, spikes, the flag. */
static ARC_SMALL void touch(void)
{
    int x = px >> 4, y = py >> 4;
    for (int ty = (y + 3) / TILE; ty <= (y + 14) / TILE; ++ty)
        for (int tx = (x + 4) / TILE; tx <= (x + 11) / TILE; ++tx) {
            char t = tile(tx, ty);
            if (t == '*') {
                map[ty][tx] = ' ';
                score += 10;
                arc_beep(0, 88, 40); arc_beep(45, 93, 50);
                arc_dirty(tx * TILE - screen * SW * TILE, OY + ty * TILE, TILE, TILE);
                hud();
            } else if (t == '^' && (y + 15) % TILE >= 8) {
                lose_life();
                return;
            } else if (t == 'F' || t == '|') {
                state = CLEAR;
                timer = 45;
                score += 100 + lives * 50;
                arc_tune(72, 79, 84);
                hud();
                return;
            }
        }
}
static ARC_SMALL void move_pip(const struct arc_pad *pad)
{
    int want = (pad->right != 0) - (pad->left != 0);
    if (want) { vx += want * ACCEL; facing = want; if (on_ground) ++anim; }
    else vx = vx > ACCEL ? vx - ACCEL : vx < -ACCEL ? vx + ACCEL : 0;
    if (vx > RUN) vx = RUN;
    if (vx < -RUN) vx = -RUN;
    unsigned jump = pad->up || pad->fire;
    if (jump && !jump_held && on_ground) { vy = -JUMP; on_ground = 0; arc_beep(0, 72, 40); }
    if (!jump && vy < -JUMP_CUT) vy = -JUMP_CUT; /* let go early for a short hop */
    jump_held = (int)jump;
    vy += GRAVITY;
    if (vy > MAX_FALL) vy = MAX_FALL;
    /* Horizontal, then vertical, one pixel at a time. */
    int x = px >> 4, target = (px + vx) >> 4;
    while (x != target) {
        int nx = x + (target > x ? 1 : -1);
        if (blocked(nx, py >> 4)) { vx = 0; break; }
        x = nx;
    }
    px = x == target ? px + vx : x << 4;
    int y = py >> 4;
    target = (py + vy) >> 4;
    on_ground = 0;
    while (y != target) {
        int ny = y + (target > y ? 1 : -1);
        if (blocked(px >> 4, ny)) {
            if (vy > 0) on_ground = 1;
            else { /* head bump: crates give points */
                int tx = ((px >> 4) + 8) / TILE, ty = (ny + 2) / TILE;
                if (tile(tx, ty) == '+') {
                    map[ty][tx] = 'u';
                    score += 20;
                    arc_beep(0, 79, 40); arc_beep(50, 86, 60);
                    arc_dirty(tx * TILE - screen * SW * TILE, OY + ty * TILE, TILE, TILE);
                    hud();
                }
            }
            vy = 0;
            break;
        }
        y = ny;
    }
    py = y == target ? py + vy : y << 4;
    if (!on_ground && blocked(px >> 4, (py >> 4) + 1) && vy >= 0) on_ground = 1;
    if ((py >> 4) > SH * TILE) { lose_life(); return; } /* fell into a pit */
    /* Flip to the next or previous screen when Pip's centre crosses an edge. */
    int centre = (px >> 4) + 8, flip = centre >= (screen + 1) * SW * TILE ? 1 : centre < screen * SW * TILE ? -1 : 0;
    if (flip) { screen += flip; show_screen(); }
    else arc_move(&sprites[PIP], (px >> 4) - screen * SW * TILE, (py >> 4) + OY);
    touch();
}
static ARC_SMALL void move_slugs(unsigned tick)
{
    int left = screen * SW * TILE, x = px >> 4, y = py >> 4;
    for (unsigned i = 0; i < ENEMIES; ++i) {
        struct arc_sprite *s = &sprites[1 + i];
        if (!slug[i].state) continue;
        if (slug[i].x + TILE <= left || slug[i].x >= left + SW * TILE) continue; /* only this screen moves */
        if (slug[i].state == 2) {
            if (!--slug[i].timer) { slug[i].state = 0; arc_show(s, 0); }
            continue;
        }
        if (level > 1 || tick & 1) { /* slower on level 1 */
            int front = slug[i].dir > 0 ? slug[i].x + 15 : slug[i].x;
            if (solid((front + slug[i].dir) / TILE, slug[i].y / TILE) || !solid((front + slug[i].dir) / TILE, slug[i].y / TILE + 1))
                slug[i].dir = (int8_t)-slug[i].dir;
            slug[i].x = (int16_t)(slug[i].x + slug[i].dir);
        }
        s->on = 1;
        arc_move(s, slug[i].x - left, slug[i].y + OY);
        arc_dirty(s->x, s->y, TILE, TILE); /* eyes follow the walking direction */
        /* Touching Pip: a stomp from above, otherwise Pip is hurt. */
        if (x + 12 > slug[i].x + 2 && x + 3 < slug[i].x + 14 && y + 15 > slug[i].y + 6 && y + 2 < slug[i].y + 16) {
            if (vy > 0 && y + 15 <= slug[i].y + 11) {
                slug[i].state = 2;
                slug[i].timer = 20;
                vy = -STOMP_BOUNCE;
                score += 50;
                arc_beep(0, 84, 40); arc_beep(50, 77, 60);
                hud();
            } else {
                lose_life();
                return;
            }
        }
    }
}
static ARC_SMALL void frame(const struct arc_pad *pad)
{
    static unsigned tick;
    ++tick;
    if (state == OVER) {
        if (pad->hit_fire) start();
        return;
    }
    if (state == DYING || state == CLEAR) {
        arc_dirty(sprites[PIP].x, sprites[PIP].y, TILE, TILE);
        if (--timer) return;
        if (state == CLEAR && level < LEVELS) {
            ++level;
            load_level();
            respawn();
            hud();
            return;
        }
        if (state == CLEAR || !lives) {
            state = OVER;
            arc_score(score);
            arc_banner(lives && level == LEVELS ? "YOU WIN!" : "GAME OVER", "PLAY: AGAIN   HOME: MENU");
            if (!lives) arc_tune(60, 55, 48);
            return;
        }
        respawn();
        return;
    }
    move_pip(pad);
    if (state == PLAY_ON) move_slugs(tick);
}

const struct arc_game jump_game = {"PIP JUMP", RGB(255, 140, 40), start, frame, ground, pixel, sprites, SPRITES};
#endif
