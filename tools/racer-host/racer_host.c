/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* Headless host test for FM-1 ARCADE (app/arcade.c + app/game_*.c).
 * Build: tools/racer-host/run.sh
 * Bots play each game through the real panel entry points; frames are saved
 * as PPM images. */
/* Built once per game (GAME=1 racer, 2 snake, 3 maze): the games keep their
 * state private, so each binary includes the kit and one game, and the other
 * two menu entries are inert stand-ins. */
#include "../../app/arcade.c"
#include <stdio.h>
#include <stdlib.h>
static void none_start(void) {}
static void none_frame(const struct arc_pad *p) { (void)p; }
static uint16_t none_ground(int x, int y) { (void)x; (void)y; return 0; }
static uint16_t none_pixel(const struct arc_sprite *s, int x, int y) { (void)s; (void)x; (void)y; return ARC_CLEAR; }
#define STAND_IN(name) const struct arc_game name = {"X", 0, none_start, none_frame, none_ground, none_pixel, NULL, 0}
#if GAME == 1
#include "../../app/game_race.c"
#else
STAND_IN(race_game);
#endif
#if GAME == 2
#include "../../app/game_snake.c"
#else
STAND_IN(snake_game);
#endif
#if GAME == 3
#include "../../app/game_maze.c"
#else
STAND_IN(maze_game);
#endif
#if GAME == 4
#include "../../app/game_pong.c"
#else
STAND_IN(pong_game);
#endif
#if GAME == 5
#include "../../app/game_ice.c"
#else
STAND_IN(ice_game);
#endif
#if GAME == 6
#include "../../app/game_jump.c"
#else
STAND_IN(jump_game);
#endif

static uint32_t clock_ms;
static uint16_t lcd[240 * 240];
static unsigned notes_on, notes_off, pixels_sent;
static struct fm1_controls panel;
uint32_t fm1_millis(void) { return clock_ms; }
void fm1_controls_init(void) {}
void fm1_controls_read(struct fm1_controls *c) { *c = panel; memset(panel.encoders, 0, sizeof panel.encoders); }
void fm1_led_set(unsigned key, int on) { (void)key; (void)on; }
void fm1_screen_init(void) { memset(lcd, 0, sizeof lcd); }
void fm1_screen_fill(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t color)
{
    for (unsigned r = y; r < y + h && r < 240; ++r)
        for (unsigned c = x; c < x + w && c < 240; ++c) lcd[r * 240 + c] = color;
    pixels_sent += w * h;
}
int fm1_screen_blit(unsigned x, unsigned y, unsigned w, unsigned h, const uint16_t *src, size_t count)
{
    if (x + w > 240 || y + h > 240 || count < (size_t)w * h) { printf("FAIL: bad blit %u,%u %ux%u\n", x, y, w, h); exit(1); }
    for (unsigned r = 0; r < h; ++r) memcpy(lcd + (y + r) * 240 + x, src + r * w, w * 2);
    pixels_sent += w * h;
    return 0;
}
int groove_master_update(unsigned adc) { (void)adc; return 0; }
int groove_midi_local(const uint8_t *m, size_t n)
{
    if (n == 3 && (m[0] & 0xf0) == 0x90) ++notes_on;
    if (n == 3 && (m[0] & 0xf0) == 0x80) ++notes_off;
    return 0;
}
static void save(const char *dir, const char *name)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P6\n240 240\n255\n");
    for (unsigned i = 0; i < 240 * 240; ++i) {
        uint16_t p = lcd[i];
        unsigned char rgb[3] = {(unsigned char)((p >> 11) * 255 / 31), (unsigned char)(((p >> 5) & 63) * 255 / 63),
                                (unsigned char)((p & 31) * 255 / 31)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}
static void run(unsigned ms) { for (unsigned t = 0; t < ms; t += 10) { clock_ms += 10; groove_screen_control(); } }
static void press(uint32_t buttons, uint32_t keys) { panel.buttons = buttons; panel.keys = keys; run(40); panel.buttons = panel.keys = 0; run(40); }
enum { K_LEFT = 1U << 0, K_DOWN = 1U << 2, K_UP = 1U << 3, K_RIGHT = 1U << 4 };

/* ---- bots ---- */
#if GAME == 1
static void race_bot(void)
{
    /* Clearance per lane = distance to the nearest car ahead; head for the
     * clearest lane, one step at a time, only when the next lane is free here. */
    const struct arc_sprite *p = &sprites[PLAYER];
    int clear[3] = {999, 999, 999}, beside[3] = {0, 0, 0};
    for (int i = CAR1; i <= CAR4; ++i) {
        const struct arc_sprite *c = &race_game.sprites[i];
        if (!c->on) continue;
        int l = (c->x - ROAD_X) / LANE_W, gap = p->y - (c->y + CAR_H);
        if (c->y + CAR_H > p->y - 50 && c->y < p->y + CAR_H + 4) beside[l] = 1;
        if (gap > -CAR_H && gap < clear[l]) clear[l] = gap;
    }
    int best = lane;
    for (int l = 0; l < 3; ++l)
        if (clear[l] > clear[best] + 20) best = l;
    if (clear[lane] > 140 || best == lane) return;
    int next = best < lane ? lane - 1 : lane + 1;
    if (!beside[next]) press(next < lane ? 1U << OCT_DOWN : 1U << OCT_UP, 0);
}
#elif GAME == 2
static unsigned snake_safe(int c, int r)
{
    return c >= 0 && c < COLS && r >= 0 && r < ROWS && (grid[r][c] == EMPTY || grid[r][c] == FOOD);
}
static void snake_bot(void)
{
    unsigned at = body[head];
    int c = (int)(at % COLS), r = (int)(at / COLS), fc = -1, fr = -1;
    for (int y = 0; y < ROWS; ++y)
        for (int x = 0; x < COLS; ++x)
            if (grid[y][x] == FOOD) { fc = x; fr = y; }
    int best = -1, best_d = 1 << 30;
    for (int d = 0; d < 4; ++d) {
        if ((unsigned)d == (dir + 2) % 4) continue;
        int nc = c + step_x[d], nr = r + step_y[d];
        if (!snake_safe(nc, nr)) continue;
        int free = 0; /* avoid dead ends: count safe neighbours */
        for (int e = 0; e < 4; ++e) free += snake_safe(nc + step_x[e], nr + step_y[e]);
        int dist = abs(nc - fc) + abs(nr - fr) + (free ? 0 : 1000);
        if (dist < best_d) { best_d = dist; best = d; }
    }
    static const uint32_t key[4] = {K_RIGHT, K_DOWN, K_LEFT, K_UP};
    if (best >= 0 && (unsigned)best != dir) { panel.keys = key[best]; run(10); panel.keys = 0; }
}
#elif GAME == 3
static int maze_path_dir(void)
{
    /* Breadth-first search from Volt's tile to the nearest dot or orb. */
    const struct arc_sprite *v = &maze_game.sprites[0];
    int sx = (v->x - OX + TILE / 2) / TILE, sy = (v->y - OY + TILE / 2) / TILE;
    int from[MH][MW], queue[MW * MH], qh = 0, qt = 0;
    memset(from, -1, sizeof from);
    from[sy][sx] = 4;
    queue[qt++] = sy * MW + sx;
    while (qh < qt) {
        int cur = queue[qh++], x = cur % MW, y = cur / MW;
        if ((tiles[y][x] == DOT || tiles[y][x] == ORB) && cur != sy * MW + sx) {
            while (from[y][x] != 4) { /* walk back to the first step */
                int d = from[y][x], px = x - step_x[d], py = y - step_y[d];
                if (px == sx && py == sy) return d;
                x = px; y = py;
            }
            return -1;
        }
        for (int d = 0; d < 4; ++d) {
            int nx = x + step_x[d], ny = y + step_y[d];
            if (tile_at(nx, ny) != WALL && from[ny][nx] < 0) { from[ny][nx] = d; queue[qt++] = ny * MW + nx; }
        }
    }
    return -1;
}
static unsigned maze_reachable(void)
{
    int seen[MH][MW] = {{0}}, queue[MW * MH], qh = 0, qt = 0, total = 0, reached = 0;
    queue[qt++] = 11 * MW + 7; seen[11][7] = 1;
    while (qh < qt) {
        int cur = queue[qh++], x = cur % MW, y = cur / MW;
        for (int d = 0; d < 4; ++d) {
            int nx = x + step_x[d], ny = y + step_y[d];
            if (tile_at(nx, ny) != WALL && !seen[ny][nx]) { seen[ny][nx] = 1; queue[qt++] = ny * MW + nx; }
        }
    }
    for (int y = 0; y < MH; ++y)
        for (int x = 0; x < MW; ++x)
            if (layout[y][x] == '.' || layout[y][x] == 'o') { ++total; reached += seen[y][x]; }
    return total == reached;
}
#elif GAME == 4
/* Pong bot: keep the paddle centre on the ball, a little slow to react. */
static void pong_bot(void)
{
    const struct arc_sprite *p = &sprites[YOU];
    int diff = (by >> 8) + BALL / 2 - (p->y + PADDLE_H / 2);
    panel.keys = vx < 0 && (diff > 6 || diff < -6) ? (diff > 0 ? K_DOWN : K_UP) : 0;
}
#elif GAME == 5
/* Ice bot: keep the paddle under the ball, aiming slightly off centre. */
static void ice_bot(void)
{
    const struct arc_sprite *p = &sprites[PADDLE];
    int diff = (bx >> 8) + BALL / 2 - (p->x + PADDLE_W / 2) + 6;
    panel.keys = diff > 4 ? K_RIGHT : diff < -4 ? K_LEFT : 0;
    panel.buttons = state == AIM ? 1U << BTN_PLAY : 0;
}
#else
/* Pip bot: run right; jump at walls, gaps, spikes and slugs ahead. */
static void jump_bot(void)
{
    int x = px >> 4, y = py >> 4, ahead = (x + 22) / TILE, foot = (y + 15) / TILE;
    int need = solid(ahead, foot - 0) || !solid(ahead, foot + 1) || tile(ahead, foot) == '^' || tile(ahead, foot + 1) == '^';
    for (unsigned i = 0; i < ENEMIES; ++i)
        if (slug[i].state == 1 && slug[i].x > x - 8 && slug[i].x - x < 56 && slug[i].y / TILE == foot) need = 1;
    panel.keys = K_RIGHT | (need && on_ground ? K_UP : 0);
    if (!on_ground && vy < 0) panel.keys |= K_UP; /* hold for the full jump */
}
#endif

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : ".";
    int failures = 0;
    clock_ms = 1000;
    groove_screen_init();
    run(100);
    save(out, "menu");
    if (game) { printf("FAIL: not on the menu\n"); ++failures; }

#if GAME == 1
    press(1U << BTN_PLAY, 0);
    if (game != &race_game) { printf("FAIL: PLAY did not start RACER\n"); ++failures; }
    for (unsigned t = 0; t < 60000 && state != OVER; t += 10) {
        if (state == RUN) race_bot();
        run(10);
        if (t == 15000) save(out, "race");
    }
    printf("racer: score %u level %u lives %u state %u (pixels/s %u)\n", score, level, lives, state,
           pixels_sent / 61);
    if (score < 10 || lives < LIVES) { printf("FAIL: the first minute should be easy (score %u, lives %u)\n", score, lives); ++failures; }
    while (state != OVER && clock_ms < 400000) run(10); /* idle driving must end the game */
    save(out, "race_over");
    if (state != OVER) { printf("FAIL: racer never ended\n"); ++failures; }
    press(1U << BTN_HOME, 0);
    if (game) { printf("FAIL: HOME did not return to the menu\n"); ++failures; }
#elif GAME == 2
    press(0, K_DOWN);
    press(1U << BTN_PLAY, 0);
    if (game != &snake_game) { printf("FAIL: menu did not start SNAKE\n"); ++failures; }
    for (unsigned t = 0; t < 90000 && !over; t += 10) { snake_bot(); run(10); if (t == 30000) save(out, "snake"); }
    printf("snake: apples %u length %u level %u lives %u over %u\n", apples, length, level, lives, over);
    if (over && lives) { printf("FAIL: game over with lives left\n"); ++failures; }
    /* Steer into the top wall: one life goes, the snake comes back short. */
    unsigned had = lives, kept = apples;
    if (!over) {
        press(0, K_UP);
        for (unsigned t = 0; t < 10000 && lives == had; t += 10) run(10);
        save(out, "snake_crash");
        run(3000);
        printf("snake crash: lives %u -> %u, length %u, apples %u, over %u\n", had, lives, length, apples, over);
        if (lives != had - 1 || length != 3 || apples != kept || over) { printf("FAIL: a crash should cost one life only\n"); ++failures; }
    }
    if (apples < 15) { printf("FAIL: snake bot ate too little\n"); ++failures; }
    press(1U << BTN_HOME, 0);
#elif GAME == 3
    if (!maze_reachable()) { printf("FAIL: some maze dots cannot be reached\n"); ++failures; }
    press(0, K_DOWN);
    press(0, K_DOWN);
    press(1U << BTN_PLAY, 0);
    if (game != &maze_game) { printf("FAIL: menu did not start VOLT MAZE\n"); ++failures; }
    unsigned start_dots = dots, deaths = 0, was = PLAY_ON;
    for (unsigned t = 0; t < 120000 && state != OVER && level == 1; t += 10) {
        int d = maze_path_dir();
        static const uint32_t key[4] = {K_RIGHT, K_DOWN, K_LEFT, K_UP};
        panel.keys = d >= 0 ? key[d] : 0;
        run(10);
        if (state == DYING && was != DYING) ++deaths;
        was = state;
        if (t == 8000) save(out, "maze");
    }
    panel.keys = 0;
    printf("maze: score %u, dots %u of %u left, level %u, deaths %u, state %u\n", score, dots, start_dots, level, deaths, state);
    if (score < 800) { printf("FAIL: maze bot scored too little\n"); ++failures; }
    press(1U << BTN_HOME, 0);
    save(out, "menu_scores");
#elif GAME == 4
    press(0, K_DOWN); press(0, K_DOWN); press(0, K_DOWN);
    press(1U << BTN_PLAY, 0);
    if (game != &pong_game) { printf("FAIL: menu did not start PING PONG\n"); ++failures; }
    if (state != CHOOSE) { printf("FAIL: no 1/2 player choice\n"); ++failures; }
    save(out, "pong_choose");
    press(1U << BTN_PLAY, 0); /* 1 PLAYER is preselected */
    unsigned matches = 0, total_you = 0, total_cpu = 0;
    for (unsigned t = 0; t < 600000 && matches < 3; t += 10) {
        pong_bot();
        run(10);
        if (t == 5000) save(out, "pong");
        if (state == DONE) { ++matches; total_you += you; total_cpu += cpu; save(out, "pong_done"); panel.keys = 0; press(1U << BTN_PLAY, 0); if (matches < 3) press(1U << BTN_PLAY, 0); }
    }
    panel.keys = 0;
    printf("pong: %u matches, points you %u / fm1 %u\n", matches, total_you, total_cpu);
    /* Two players: P1 on the low cross, P2 on the high cross, both played by bots. */
    while (state != CHOOSE) run(10);
    press(0, K_DOWN);
    if (players != 2) { printf("FAIL: could not choose 2 players\n"); ++failures; }
    press(1U << BTN_PLAY, 0);
    for (unsigned t = 0; t < 300000 && state != DONE; t += 10) {
        const struct arc_sprite *l = &sprites[YOU], *r = &sprites[CPU];
        int ball = (by >> 8) + BALL / 2, dl = ball - (l->y + PADDLE_H / 2), dr = ball - (r->y + PADDLE_H / 2);
        panel.keys = (vx < 0 && dl > 6 ? 1U << 2 : vx < 0 && dl < -6 ? 1U << 3 : 0) |
                     (vx > 0 && dr > 6 ? 1U << 21 : vx > 0 && dr < -6 ? 1U << 22 : 0);
        run(10);
        if (t == 4000) save(out, "pong_2p");
    }
    panel.keys = 0;
    printf("pong 2P: P1 %u / P2 %u, done %u\n", you, cpu, state == DONE);
    if (state != DONE) { printf("FAIL: 2-player match did not finish\n"); ++failures; }
    if (matches < 3) { printf("FAIL: matches did not finish\n"); ++failures; }
    if (total_you < 3) { printf("FAIL: the bot could not score\n"); ++failures; }
    press(1U << BTN_HOME, 0);
#elif GAME == 5
    for (int i = 0; i < 4; ++i) press(0, K_DOWN);
    press(1U << BTN_PLAY, 0);
    if (game != &ice_game) { printf("FAIL: menu did not start ICE BREAKER\n"); ++failures; }
    unsigned start_blocks = blocks;
    for (unsigned t = 0; t < 180000 && state != OVER && level == 1; t += 10) {
        ice_bot();
        run(10);
        if (t == 6000) save(out, "ice");
    }
    panel.keys = panel.buttons = 0;
    printf("ice: score %u, level %u, blocks %u of %u left, lives %u\n", score, level, blocks, start_blocks, lives);
    if (level == 1 && blocks > start_blocks / 2) { printf("FAIL: ice bot broke too little\n"); ++failures; }
    press(1U << BTN_HOME, 0);
#else
    press(0, K_UP);
    press(1U << BTN_PLAY, 0);
    if (game != &jump_game) { printf("FAIL: menu did not start PIP JUMP\n"); ++failures; }
    run(1500);
    if (!on_ground || cam != 0) { printf("FAIL: Pip does not stand on the start floor\n"); ++failures; }
    save(out, "jump");
    int furthest = 0;
    unsigned mismatches = 0, scroll_frames = 0, scroll_pixels = 0, worst = 0;
    int fastest = 0;
    static uint16_t copy[240 * 240];
    for (unsigned t = 0; t < 120000 && state != OVER && level == 1; t += 10) {
        jump_bot();
        int before = cam;
        unsigned sent = pixels_sent, was = state, was_level = level;
        run(10);
        if (cam != before && state == PLAY_ON) {
            if (was == PLAY_ON && was_level == level && abs(cam - before) > fastest) fastest = abs(cam - before);
            ++scroll_frames; scroll_pixels += pixels_sent - sent;
            if (pixels_sent - sent > worst) worst = pixels_sent - sent;
        }
        if (t % 250 == 0 && state == PLAY_ON) { /* the scrolled picture must equal a full redraw */
            memcpy(copy, lcd, sizeof lcd);
            arc_dirty(0, ARC_HUD, ARC_W, ARC_H - ARC_HUD);
            flush();
            if (memcmp(copy, lcd, sizeof lcd)) {
                int x0 = 240, y0 = 240, x1 = -1, y1 = -1;
                for (int i = 0; i < 240 * 240; ++i)
                    if (copy[i] != lcd[i]) {
                        int x = i % 240, y = i / 240;
                        if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
                    }
                if (mismatches++ < 4) printf("  mismatch at t %u: x %d..%d y %d..%d cam %d pip %d,%d\n", t, x0, x1, y0, y1, cam, px >> 4, py >> 4);
            }
        }
        int seen = (cam + ARC_W / 2) / ARC_W;
        if (seen > furthest) { furthest = seen; char name[16]; snprintf(name, sizeof name, "jump_s%d", seen); save(out, name); }
    }
    panel.keys = 0;
    printf("jump: level %u, furthest screen %d, score %u, lives %u, state %u\n", level, furthest, score, lives, state);
    printf("jump scroll: %u frames, %u px per frame on average, %u at most (full playfield %u)\n", scroll_frames,
           scroll_frames ? scroll_pixels / scroll_frames : 0, worst, ARC_W * (ARC_H - ARC_HUD));
    if (mismatches) { printf("FAIL: %u scrolled frames differ from a full redraw\n", mismatches); ++failures; }
    if (!scroll_frames) { printf("FAIL: the camera never moved\n"); ++failures; }
    printf("jump camera: at most %d px per frame (Pip runs %d.%d)\n", fastest, RUN / 16, RUN % 16 * 10 / 16);
    if (fastest > 3) { printf("FAIL: the camera moves faster than Pip\n"); ++failures; }
    if (furthest < 3 && level == 1) { printf("FAIL: Pip bot could not get through level 1\n"); ++failures; }
    press(1U << BTN_HOME, 0);
    save(out, "menu_all");
#endif

    printf("notes on %u / off %u\n", notes_on, notes_off);
    if (notes_off < notes_on) { printf("FAIL: hanging notes\n"); ++failures; }
    printf(failures ? "%d FAILURE(S)\n" : "OK\n", failures);
    return failures != 0;
}
