/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* FM-1 GP: a top-down arcade racer for the FM1 panel.
 *
 * The circuit is a closed Catmull-Rom spline. At start-up it is turned into a
 * coarse distance field (16 px cells) plus the arc-length position of the
 * nearest centreline point. Every LCD band is rasterised directly from those
 * two grids with bilinear interpolation, so no 240x240 framebuffer is needed:
 * two 240x16 band buffers double-buffer the display DMA.
 *
 * Controls (any of them):
 *   steer  OCT- / OCT+        or keys F3-G#3 (left) and A3-C4 (right)
 *   gas    PLAY               or keys D#5-G5
 *   brake  REC                or keys B4-D5
 *   view   FX cycles MAP (circuit, north up), CAR (circuit, camera turns so
 *          the car drives up) and VERTICAL (a scrolling course whose road always
 *          runs up the screen). During a circuit race FX swaps MAP and CAR.
 *   HOME leaves the game. Sound effects play on the selected track. */
#include "racer.h"
#include "instrument.h"
#include <string.h>

/* The firmware image is close to the flash layout limit, so the whole game is
 * optimised for size (the same choice the stock UI in screen.c makes). */
#define SMALL __attribute__((minsize))

enum {
    W = FM1_SCREEN_WIDTH, H = FM1_SCREEN_HEIGHT, ROWS = 16, BANDS = H / ROWS,
    WORLD = 1536, CELL = 16, GRID = WORLD / CELL + 1,
    CTRL = 23, SUB = 16, NPATH = CTRL * SUB,
    CARS = 4, LAPS = 3, MAX_TREES = 56,
    MINI = 64, MINI_X = W - MINI - 4, MINI_Y = H - MINI - 4, MINI_SCALE = WORLD / MINI,
    ROAD = 26, CURB = 5, RUNOFF = 11,
    FRAME_MS = 33, BUDGET_MS = 12, TICK_HZ = 60,
    COURSE = 4096,        /* vertical course length; the course repeats every lap */
    VERTICAL_CAR_Y = 172, /* screen row of the player on the vertical course */
    CAR_VIEW_Y = 160,     /* screen row of the player in car view: more road ahead */
    BAR_X = W - 9, BAR_Y = 44, BAR_H = 150
};
_Static_assert(W * ROWS <= FM1_SCREEN_DMA_PIXELS, "band fits one LCD DMA");

/* Panel buttons, matching the bit order of fm1_controls.buttons. */
enum { OCT_DOWN, OCT_UP, BTN_FX, BTN_SEL, BTN_HOME = 8, BTN_PLAY = 12, BTN_REC = 13 };
#define BIT(n) (1UL << (n))
/* fm1_controls.keys bit 0 is F3, bit 26 is G5. */
#define KEYS_LEFT  0x0000000fUL /* F3 F#3 G3 G#3 */
#define KEYS_RIGHT 0x000000f0UL /* A3 A#3 B3 C4 */
#define KEYS_BRAKE 0x003c0000UL /* B4 C5 C#5 D5 */
#define KEYS_GAS   0x07c00000UL /* D#5 E5 F5 F#5 G5 */

/* RGB565 palette. */
enum {
    BLACK = 0x0000, WHITE = 0xffff, CYAN = 0x07ff, AMBER = 0xfd20, GOLD = 0xfea0,
    SILVER = 0xc618, BRONZE = 0xcb08, ASPHALT0 = 0x4208, ASPHALT1 = 0x39c7, ASPHALT2 = 0x4a49,
    LINE = 0xd6ba, CURB_RED = 0xd8a3, CURB_WHITE = 0xef7d, GRAVEL0 = 0xcdb0, GRAVEL1 = 0xbd2e,
    GRASS0 = 0x3c66, GRASS1 = 0x44c7, GRASS2 = 0x3425, LEAF = 0x1ac4, LEAF_LIGHT = 0x33c5,
    GLASS = 0x1947, TYRE = 0x2104, LAMP = 0xffd6, MINI_ROAD = 0xbdf7
};
#define TOP_SPEED 4.1f /* pixels per 60 Hz tick on asphalt */
#define DARKEN(p) ((uint16_t)(((p) >> 1) & 0x7befU))

/* Circuit control points in world pixels; point 0 is the start/finish line. */
static const int16_t ctrl[CTRL][2] = {
    {600, 1320}, {1000, 1310}, {1260, 1230}, {1330, 1040}, {1200, 890},  {1010, 900},
    {870, 1010}, {710, 990},   {630, 830},   {760, 670},   {1010, 650},  {1250, 570},
    {1320, 380}, {1200, 230},  {900, 200},   {600, 270},   {380, 220},   {220, 340},
    {250, 560},  {420, 710},   {310, 890},   {200, 1080},  {300, 1280}};

static float path_x[NPATH], path_y[NPATH], path_s[NPATH], path_tx[NPATH], path_ty[NPATH], path_len[NPATH];
static float track_len, circuit_len; /* track_len is the length of the selected track */
static int track_len_i, circuit_len_i;
static unsigned vertical; /* 0: top-down circuit, 1: vertical scroller */
static uint8_t dist_grid[GRID * GRID];   /* distance to the centreline, half pixels */
static uint16_t along_grid[GRID * GRID]; /* arc length of the nearest centreline point */
static uint8_t mini_map[MINI * MINI / 8];
static struct { int16_t x, y; uint8_t r; } trees[MAX_TREES];
static unsigned tree_count;
static float sine[1024];
static uint8_t built;

struct car {
    float x, y, vx, vy, a, steer, progress, last_s, lane, skill;
    uint32_t finish_tick;
    int idx;
    uint16_t color, stripe;
    uint8_t finished, place;
};
static struct car cars[CARS];
enum { TITLE, COUNTDOWN, RACE, FINISHED };
/* SEL shows a performance readout, refreshed every second:
 * F frames, P control polls, B ms spent drawing+sending, W ms of that waiting
 * for the LCD DMA. */
static unsigned perf_show;
static uint32_t perf_since, perf_frames, perf_polls, perf_busy, perf_wait;
static char perf_text[28];
static unsigned state, active, channel, laps_done, wrong_ticks, finishers, countdown_shown, new_record;
static uint32_t held, keys, prev_buttons, prev_keys, state_ms, last_ms, acc, bump_ms;
static uint32_t race_ticks, lap_start, last_lap, player_time;
static uint32_t best_lap[2] = {UINT32_MAX, UINT32_MAX}, best_race[2] = {UINT32_MAX, UINT32_MAX};
static const char *message;
static uint32_t message_until;
static float cam_x, cam_y;
/* Car view camera: world position and the world angle that points up the screen. */
static float rot_x, rot_y, rot_a;
static unsigned car_view;

/* Values captured once per frame so every band of a frame agrees. */
static struct { int x8, y8, sx8, sy8, c14, s14, bar; uint16_t color, stripe; } shot[CARS];
static int view_x, view_y, tree_sx[MAX_TREES], tree_sy[MAX_TREES];
/* Car view transform: screen (x, y) shows world C + R*(x-120) + F*(CAR_VIEW_Y-y),
 * with F the camera direction and R = F turned 90 degrees clockwise (Q14). */
static struct { int cx8, cy8, f14x, f14y; } eye;
static unsigned band = BANDS, band_ready, buf_index;
static uint32_t frame_start;
static uint16_t bands[2][W * ROWS];
static struct {
    unsigned state, lap, place, speed, results, show_count;
    char time[12], best[24], total[24], count[4];
    const char *message;
} hud;

/* ---------------------------------------------------------------- math */
static SMALL float absf(float v) { return v < 0 ? -v : v; }
static SMALL float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static SMALL float root(float x)
{
    if (x <= 0) return 0;
    union { float f; uint32_t u; } v = {x};
    v.u = 0x1fbd1df5U + (v.u >> 1);
    float y = v.f;
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    return 0.5f * (y + x / y);
}
static SMALL int angle_index(float a) { return (int)(a * (1024.0f / 6.2831853f) + 4096.5f) & 1023; }
static SMALL float sin_of(float a) { return sine[angle_index(a)]; }
static SMALL float cos_of(float a) { return sine[(angle_index(a) + 256) & 1023]; }
static SMALL float wrap_angle(float a)
{
    while (a >= 6.2831853f) a -= 6.2831853f;
    while (a < 0) a += 6.2831853f;
    return a;
}
static SMALL void build_sine(void)
{
    const float step = 6.2831853f / 1024.0f;
    const float sn = step - step * step * step / 6.0f, cs = 1.0f - step * step / 2.0f;
    float s = 0, c = 1;
    for (int i = 0; i < 1024; ++i) {
        if ((i & 255) == 0) { /* exact quadrant points stop drift */
            int q = i >> 8;
            s = q == 1 ? 1.0f : q == 3 ? -1.0f : 0.0f;
            c = q == 0 ? 1.0f : q == 2 ? -1.0f : 0.0f;
        }
        sine[i] = s;
        float next = s * cs + c * sn;
        c = c * cs - s * sn;
        s = next;
    }
}
static uint32_t seed;
static SMALL unsigned random_below(unsigned n)
{
    seed = seed * 1664525U + 1013904223U;
    return (seed >> 16) % n;
}

/* --------------------------------------------------------------- track */
static SMALL float wrap_length(float v, float length)
{
    v -= (float)(int)(v / length) * length;
    return v < 0 ? v + length : v;
}
/* Vertical course: x of the road centre at world row y. It repeats every
 * COURSE pixels and is straight around the start line (y = 0). */
static SMALL float course_center(float y)
{
    float u = wrap_length(y, COURSE) * (6.2831853f / COURSE);
    float envelope = 0.5f - 0.5f * cos_of(u);
    return 120.0f + envelope * (40.0f * sin_of(2.0f * u) + 22.0f * sin_of(5.0f * u + 1.0f) +
                                10.0f * sin_of(9.0f * u + 2.0f));
}
static SMALL void build_path(void)
{
    int n = 0;
    for (int i = 0; i < CTRL; ++i) {
        const int16_t *p0 = ctrl[(i + CTRL - 1) % CTRL], *p1 = ctrl[i];
        const int16_t *p2 = ctrl[(i + 1) % CTRL], *p3 = ctrl[(i + 2) % CTRL];
        for (int k = 0; k < SUB; ++k, ++n) {
            float t = (float)k / SUB, t2 = t * t, t3 = t2 * t;
            path_x[n] = 0.5f * (2 * p1[0] + (p2[0] - p0[0]) * t + (2 * p0[0] - 5 * p1[0] + 4 * p2[0] - p3[0]) * t2 +
                                (3 * p1[0] - p0[0] - 3 * p2[0] + p3[0]) * t3);
            path_y[n] = 0.5f * (2 * p1[1] + (p2[1] - p0[1]) * t + (2 * p0[1] - 5 * p1[1] + 4 * p2[1] - p3[1]) * t2 +
                                (3 * p1[1] - p0[1] - 3 * p2[1] + p3[1]) * t3);
        }
    }
    float s = 0;
    for (int i = 0; i < NPATH; ++i) {
        int j = (i + 1) % NPATH;
        float dx = path_x[j] - path_x[i], dy = path_y[j] - path_y[i], len = root(dx * dx + dy * dy);
        path_s[i] = s;
        path_len[i] = len;
        path_tx[i] = dx / len;
        path_ty[i] = dy / len;
        s += len;
    }
    track_len = circuit_len = s;
    track_len_i = circuit_len_i = (int)(s + 0.5f);
}
/* Splat each centreline segment into the cells within reach of it. */
static SMALL void build_grid(void)
{
    memset(dist_grid, 255, sizeof dist_grid);
    memset(along_grid, 0, sizeof along_grid);
    const float reach = 128.0f;
    for (int i = 0; i < NPATH; ++i) {
        int j = (i + 1) % NPATH;
        float ax = path_x[i], ay = path_y[i], bx = path_x[j], by = path_y[j];
        int x0 = (int)(((ax < bx ? ax : bx) - reach) / CELL), x1 = (int)(((ax > bx ? ax : bx) + reach) / CELL) + 1;
        int y0 = (int)(((ay < by ? ay : by) - reach) / CELL), y1 = (int)(((ay > by ? ay : by) + reach) / CELL) + 1;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > GRID - 1) x1 = GRID - 1;
        if (y1 > GRID - 1) y1 = GRID - 1;
        for (int gy = y0; gy <= y1; ++gy)
            for (int gx = x0; gx <= x1; ++gx) {
                float px = (float)(gx * CELL) - ax, py = (float)(gy * CELL) - ay;
                float t = clampf(px * path_tx[i] + py * path_ty[i], 0, path_len[i]);
                float dx = px - path_tx[i] * t, dy = py - path_ty[i] * t, d2 = dx * dx + dy * dy;
                if (d2 >= 127.0f * 127.0f) continue;
                int d = (int)(root(d2) * 2.0f + 0.5f), k = gy * GRID + gx;
                if (d < dist_grid[k]) {
                    int s = (int)(path_s[i] + t + 0.5f);
                    dist_grid[k] = (uint8_t)d;
                    along_grid[k] = (uint16_t)(s >= track_len_i ? s - track_len_i : s);
                }
            }
    }
}
/* Distance in pixels from the centreline at a world point. */
static SMALL float road_distance(float x, float y)
{
    if (vertical) return absf(x - course_center(y));
    if (x < 0 || y < 0 || x >= WORLD || y >= WORLD) return 127.0f;
    int gx = (int)x / CELL, gy = (int)y / CELL, k = gy * GRID + gx;
    float fx = (x - (float)(gx * CELL)) / CELL, fy = (y - (float)(gy * CELL)) / CELL;
    float top = dist_grid[k] + (dist_grid[k + 1] - dist_grid[k]) * fx;
    float bottom = dist_grid[k + GRID] + (dist_grid[k + GRID + 1] - dist_grid[k + GRID]) * fx;
    return (top + (bottom - top) * fy) * 0.5f;
}
static SMALL void build_scenery(void)
{
    seed = 0x5eedU;
    tree_count = 0;
    for (unsigned tries = 0; tries < 4000 && tree_count < MAX_TREES; ++tries) {
        int x, y, r = 8 + (int)random_below(7), spacing = vertical ? 12 : 26;
        if (vertical) {
            x = 8 + (int)random_below(W - 16);
            y = (int)random_below(COURSE);
        } else {
            x = 30 + (int)random_below(WORLD - 60);
            y = 30 + (int)random_below(WORLD - 60);
        }
        float d = road_distance((float)x, (float)y);
        /* Keep a clear run-off, and favour trees that can be seen from the road. */
        if (d < ROAD + CURB + RUNOFF + r + (vertical ? 4 : 14) || d > 118) continue;
        unsigned clear = 1;
        for (unsigned i = 0; i < tree_count && clear; ++i) {
            int dx = x - trees[i].x, dy = y - trees[i].y, gap = r + trees[i].r + spacing;
            clear = dx * dx + dy * dy > gap * gap;
        }
        if (!clear) continue;
        trees[tree_count].x = (int16_t)x;
        trees[tree_count].y = (int16_t)y;
        trees[tree_count].r = (uint8_t)r;
        ++tree_count;
    }
    if (vertical) return;
    memset(mini_map, 0, sizeof mini_map);
    for (int my = 0; my < MINI; ++my)
        for (int mx = 0; mx < MINI; ++mx)
            if (road_distance((float)(mx * MINI_SCALE + MINI_SCALE / 2), (float)(my * MINI_SCALE + MINI_SCALE / 2)) < ROAD + 4)
                mini_map[(my * MINI + mx) >> 3] |= (uint8_t)(1U << (mx & 7));
}

/* --------------------------------------------------------------- sound */
static struct { uint32_t due; uint8_t note, on; } sfx[24];
static unsigned sfx_count;
static SMALL void midi3(unsigned status, unsigned a, unsigned b)
{
    const uint8_t m[3] = {(uint8_t)status, (uint8_t)a, (uint8_t)b};
    (void)groove_midi_local(m, 3);
}
static SMALL void sfx_at(uint32_t due, unsigned note, unsigned on)
{
    if (sfx_count >= sizeof sfx / sizeof sfx[0]) return;
    sfx[sfx_count].due = due;
    sfx[sfx_count].note = (uint8_t)note;
    sfx[sfx_count].on = (uint8_t)on;
    ++sfx_count;
}
static SMALL void beep(uint32_t now, uint32_t delay, unsigned note, uint32_t length)
{
    sfx_at(now + delay, note, 1);
    sfx_at(now + delay + length, note, 0);
}
static SMALL void sfx_run(uint32_t now)
{
    for (unsigned i = 0; i < sfx_count;)
        if ((int32_t)(now - sfx[i].due) >= 0) {
            midi3((sfx[i].on ? 0x90U : 0x80U) | channel, sfx[i].note, sfx[i].on ? 100U : 0U);
            sfx[i] = sfx[--sfx_count];
        } else
            ++i;
}
static SMALL void sfx_silence(void)
{
    for (unsigned i = 0; i < sfx_count; ++i) midi3(0x80U | channel, sfx[i].note, 0);
    sfx_count = 0;
}
static SMALL void bump(uint32_t now)
{
    if (state == TITLE || now - bump_ms < 250U) return;
    bump_ms = now;
    beep(now, 0, 36, 90);
}

/* ---------------------------------------------------------------- race */
static SMALL int nearest(int from, float x, float y, int window)
{
    int best = from;
    float best_d = 3.0e38f;
    for (int k = -window; k <= window; ++k) {
        int i = (from + k + NPATH) % NPATH;
        float dx = path_x[i] - x, dy = path_y[i] - y, d = dx * dx + dy * dy;
        if (d < best_d) { best_d = d; best = i; }
    }
    return best;
}
static SMALL float track_position(const struct car *c)
{
    int i = c->idx;
    return path_s[i] + (c->x - path_x[i]) * path_tx[i] + (c->y - path_y[i]) * path_ty[i];
}
/* Arc-length position of a car on the selected track. */
static SMALL float course_position(const struct car *c) { return vertical ? -c->y : track_position(c); }
/* Centreline point `ahead` pixels in front of the car, and its unit tangent. */
static SMALL void road_point(const struct car *c, float ahead, float *x, float *y, float *tx, float *ty)
{
    if (vertical) {
        float wy = c->y - ahead, slope = (course_center(wy + 8.0f) - course_center(wy - 8.0f)) / 16.0f;
        float len = root(slope * slope + 1.0f);
        *x = course_center(wy);
        *y = wy;
        *tx = -slope / len; /* driving up the screen: y decreases */
        *ty = -1.0f / len;
        return;
    }
    int j = (c->idx + (int)(ahead * NPATH / track_len + 0.5f) + NPATH) % NPATH;
    *x = path_x[j];
    *y = path_y[j];
    *tx = path_tx[j];
    *ty = path_ty[j];
}
static SMALL float heading_of(float dx, float dy)
{
    int best = 0;
    float best_dot = -2;
    for (int i = 0; i < 1024; ++i) {
        float dot = sine[(i + 256) & 1023] * dx + sine[i] * dy;
        if (dot > best_dot) { best_dot = dot; best = i; }
    }
    return (float)best * (6.2831853f / 1024.0f);
}
static SMALL void place_camera(void)
{
    cam_x = rot_x = cars[0].x;
    cam_y = rot_y = cars[0].y;
    rot_a = cars[0].a;
}
static SMALL void reset_grid(unsigned demo)
{
    static const uint16_t colors[CARS] = {0xe145, 0x2adc, 0xf643, 0xa9fb};
    static const uint16_t stripes[CARS] = {WHITE, WHITE, BLACK, WHITE};
    static const float skills[CARS] = {0.95f, 0.985f, 0.955f, 0.925f};
    static const float lanes[CARS] = {-9, 9, -9, 9};
    /* Start line: path point 0 on the circuit, row 0 on the vertical course. */
    float sx = vertical ? course_center(0) : path_x[0], sy = vertical ? 0.0f : path_y[0];
    float tx = vertical ? 0.0f : path_tx[0], ty = vertical ? -1.0f : path_ty[0];
    float heading = heading_of(tx, ty);
    for (unsigned i = 0; i < CARS; ++i) {
        struct car *c = &cars[i];
        memset(c, 0, sizeof *c);
        float back = 34.0f + 26.0f * (float)i, side = lanes[i];
        c->x = sx - tx * back - ty * side;
        c->y = sy - ty * back + tx * side;
        c->a = heading;
        c->lane = side * 0.6f;
        c->skill = skills[i];
        c->color = colors[i];
        c->stripe = stripes[i];
        c->idx = vertical ? 0 : nearest(0, c->x, c->y, NPATH / 2);
        c->last_s = course_position(c);
        c->progress = -back;
    }
    (void)demo;
    laps_done = wrong_ticks = finishers = new_record = 0;
    race_ticks = lap_start = last_lap = player_time = 0;
    message = NULL;
    place_camera();
}
static SMALL void set_message(const char *text, uint32_t now, uint32_t ms)
{
    message = text;
    message_until = now + ms;
}
static SMALL void set_state(unsigned next, uint32_t now)
{
    state = next;
    state_ms = now;
}

static SMALL void ai_controls(const struct car *c, float skill, float *steer, unsigned *gas, unsigned *brake)
{
    float hx = cos_of(c->a), hy = sin_of(c->a), fs = c->vx * hx + c->vy * hy;
    float px, py, tx, ty, t1x, t1y, t2x, t2y;
    road_point(c, 44.0f + clampf(fs, 0, TOP_SPEED) * 20.0f, &px, &py, &tx, &ty);
    px -= ty * c->lane;
    py += tx * c->lane;
    float dx = px - c->x, dy = py - c->y, len = root(dx * dx + dy * dy) + 0.001f;
    dx /= len;
    dy /= len;
    float cross = hx * dy - hy * dx, dot = hx * dx + hy * dy;
    *steer = dot < 0 ? (cross < 0 ? -1.0f : 1.0f) : clampf(cross * 3.0f, -1, 1);
    road_point(c, 30.0f, &px, &py, &t1x, &t1y);
    road_point(c, 74.0f + clampf(fs, 0, TOP_SPEED) * 47.0f, &px, &py, &t2x, &t2y);
    float bend = 1.0f - (t1x * t2x + t1y * t2y);
    float target = clampf(TOP_SPEED * skill * (1.0f - bend * 0.95f), 1.6f, TOP_SPEED);
    *gas = fs < target;
    *brake = fs > target + 0.3f;
}
static SMALL void drive(struct car *c, float steer, unsigned gas, unsigned brake)
{
    float d = road_distance(c->x, c->y);
    unsigned grass = d > ROAD + CURB + 1, gravel = grass && d < ROAD + CURB + RUNOFF;
    const float top = TOP_SPEED, top_grass = gravel ? 2.0f : 1.6f, accel = 0.06f;
    float limit = grass ? top_grass : top;
    float hx = cos_of(c->a), hy = sin_of(c->a);
    float fs = c->vx * hx + c->vy * hy, ls = -c->vx * hy + c->vy * hx;
    if (gas) fs += accel * (1.0f - clampf(fs / limit, -1, 1));
    if (brake) fs = fs > 0.15f ? fs - 0.11f : fs - accel * 0.6f;
    if (!gas && !brake) fs *= 0.988f;
    if (fs > limit) fs -= (fs - limit) * 0.06f;
    if (fs < -1.2f) fs = -1.2f;
    ls *= grass ? 0.86f : 0.74f;
    c->vx = hx * fs - hy * ls;
    c->vy = hy * fs + hx * ls;
    float speed = absf(fs), grip = clampf(speed / 1.1f, 0, 1) * (1.0f - 0.35f * clampf(speed / top, 0, 1));
    c->a = wrap_angle(c->a + 0.058f * steer * grip * (fs < 0 ? -1.0f : 1.0f));
    if (vertical) {
        c->x = clampf(c->x + c->vx, 8, W - 8);
        c->y += c->vy;
    } else {
        c->x = clampf(c->x + c->vx, 12, WORLD - 12);
        c->y = clampf(c->y + c->vy, 12, WORLD - 12);
    }
}
static SMALL void collide(uint32_t now)
{
    for (unsigned i = 0; i < CARS; ++i)
        for (unsigned j = i + 1; j < CARS; ++j) {
            struct car *a = &cars[i], *b = &cars[j];
            float dx = b->x - a->x, dy = b->y - a->y, d2 = dx * dx + dy * dy;
            if (d2 >= 12.0f * 12.0f || d2 < 0.0001f) continue;
            float d = root(d2), nx = dx / d, ny = dy / d, push = (12.0f - d) * 0.5f;
            a->x -= nx * push; a->y -= ny * push;
            b->x += nx * push; b->y += ny * push;
            float rv = (b->vx - a->vx) * nx + (b->vy - a->vy) * ny;
            if (rv < 0) {
                float k = rv * 0.9f;
                a->vx += nx * k; a->vy += ny * k;
                b->vx -= nx * k; b->vy -= ny * k;
                if (i == 0 && rv < -0.6f) bump(now);
            }
        }
    for (unsigned i = 0; i < CARS; ++i) {
        struct car *c = &cars[i];
        for (unsigned t = 0; t < tree_count; ++t) {
            /* Vertical course trees repeat every COURSE pixels. */
            float ty = trees[t].y;
            if (vertical) ty = c->y - (wrap_length(c->y - ty + COURSE / 2, COURSE) - COURSE / 2);
            float dx = c->x - trees[t].x, dy = c->y - ty, r = (float)trees[t].r + 5.0f;
            float d2 = dx * dx + dy * dy;
            if (d2 >= r * r) continue;
            float d = root(d2) + 0.001f, nx = dx / d, ny = dy / d;
            c->x = trees[t].x + nx * r;
            c->y = ty + ny * r;
            float vn = c->vx * nx + c->vy * ny;
            if (vn < 0) {
                c->vx = (c->vx - nx * vn * 1.4f) * 0.7f;
                c->vy = (c->vy - ny * vn * 1.4f) * 0.7f;
                if (i == 0 && vn < -0.5f) bump(now);
            }
        }
    }
}
static SMALL void lap_events(uint32_t now)
{
    struct car *p = &cars[0];
    for (unsigned i = 1; i < CARS; ++i) {
        struct car *c = &cars[i];
        if (!c->finished && c->progress >= LAPS * track_len) {
            c->finished = 1;
            c->finish_tick = race_ticks;
            c->place = (uint8_t)++finishers;
        }
    }
    if (state != RACE) return;
    /* Wrong way: moving against the circuit direction for most of a second. */
    float hx = cos_of(p->a), hy = sin_of(p->a), rx, ry, rtx, rty;
    road_point(p, 0, &rx, &ry, &rtx, &rty);
    float along = hx * rtx + hy * rty;
    float speed = absf(p->vx * hx + p->vy * hy);
    wrong_ticks = along < -0.3f && speed > 0.6f ? wrong_ticks + 1 : 0;
    if (p->progress < (float)(laps_done + 1) * track_len) return;
    ++laps_done;
    last_lap = race_ticks - lap_start;
    lap_start = race_ticks;
    if (last_lap < best_lap[vertical]) { best_lap[vertical] = last_lap; new_record |= 1; }
    if (laps_done >= LAPS) {
        p->finished = 1;
        p->finish_tick = race_ticks;
        p->place = (uint8_t)++finishers;
        player_time = race_ticks;
        if (player_time < best_race[vertical]) { best_race[vertical] = player_time; new_record |= 2; }
        set_state(FINISHED, now);
        set_message("FINISH!", now, 1500);
        static const uint8_t fanfare[] = {72, 76, 79, 84, 79, 84};
        for (unsigned i = 0; i < sizeof fanfare; ++i) beep(now, i * 110U, fanfare[i], i == 5 ? 500U : 100U);
    } else if (laps_done == LAPS - 1) {
        set_message("FINAL LAP", now, 1400);
        beep(now, 0, 79, 90); beep(now, 100, 83, 90); beep(now, 200, 86, 260);
    } else {
        set_message(laps_done == 1 ? "LAP 2" : "LAP 3", now, 1200);
        beep(now, 0, 76, 90); beep(now, 100, 79, 90); beep(now, 200, 84, 200);
    }
}
static SMALL void tick(uint32_t now)
{
    if (state != COUNTDOWN) {
        if (state != TITLE) ++race_ticks;
        struct car *p = &cars[0];
        for (unsigned i = 0; i < CARS; ++i) {
            struct car *c = &cars[i];
            float steer;
            unsigned gas, brake;
            if (i == 0 && state == RACE) {
                int left = (held & BIT(OCT_DOWN)) || (keys & KEYS_LEFT);
                int right = (held & BIT(OCT_UP)) || (keys & KEYS_RIGHT);
                c->steer += ((float)(right - left) - c->steer) * 0.35f;
                steer = c->steer;
                gas = (held & BIT(BTN_PLAY)) || (keys & KEYS_GAS);
                brake = (held & BIT(BTN_REC)) || (keys & KEYS_BRAKE);
            } else {
                float skill = c->skill;
                /* A little rubber band keeps the pack close without being obvious. */
                if (i && state == RACE)
                    skill += clampf((p->progress - c->progress) / 1600.0f, -0.07f, 0.05f);
                if (i == 0) skill = 0.93f;
                ai_controls(c, skill, &steer, &gas, &brake);
            }
            drive(c, steer, gas, brake);
        }
        collide(now);
        for (unsigned i = 0; i < CARS; ++i) {
            struct car *c = &cars[i];
            if (!vertical) c->idx = nearest(c->idx, c->x, c->y, 10);
            float s = course_position(c), delta = s - c->last_s;
            if (!vertical && delta > track_len * 0.5f) delta -= track_len;
            else if (!vertical && delta < -track_len * 0.5f) delta += track_len;
            c->progress += delta;
            c->last_s = s;
        }
        lap_events(now);
    }
    /* The endless attract-mode race on the repeating vertical course is moved
     * back one course length now and then, keeping the floats small. */
    if (vertical && state == TITLE && cars[0].y < -3.0f * COURSE) {
        for (unsigned i = 0; i < CARS; ++i) {
            cars[i].y += COURSE;
            cars[i].last_s -= COURSE;
        }
        cam_y += COURSE;
    }
    const struct car *p = &cars[0];
    if (vertical) {
        cam_y += (p->y - cam_y) * 0.35f; /* the vertical view never scrolls sideways */
        return;
    }
    float tx = p->x + p->vx * 20.0f, ty = p->y + p->vy * 20.0f;
    cam_x += (tx - cam_x) * 0.1f;
    cam_y += (ty - cam_y) * 0.1f;
    /* Car view follows tightly and turns smoothly, so drifts stay visible. */
    rot_x += (p->x - rot_x) * 0.5f;
    rot_y += (p->y - rot_y) * 0.5f;
    float turn = p->a - rot_a;
    if (turn > 3.1415927f) turn -= 6.2831853f;
    else if (turn < -3.1415927f) turn += 6.2831853f;
    rot_a = wrap_angle(rot_a + turn * 0.12f);
}
static SMALL unsigned player_place(void)
{
    const struct car *p = &cars[0];
    if (p->finished) return p->place;
    unsigned place = 1;
    for (unsigned i = 1; i < CARS; ++i) place += cars[i].finished || cars[i].progress > p->progress;
    return place;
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
static const uint8_t marks[][6] = {
    {':', 0, 0x36, 0x36, 0, 0}, {'.', 0, 0x60, 0x60, 0, 0}, {'/', 0x60, 0x18, 6, 1, 0},
    {'-', 8, 8, 8, 8, 8},       {'!', 0, 0, 0x5f, 0, 0},    {'+', 8, 8, 0x3e, 8, 8},
    {'#', 0x14, 0x7f, 0x14, 0x7f, 0x14}};
static SMALL const uint8_t *glyph(char ch)
{
    if (ch >= '0' && ch <= '9') return font[ch - '0'];
    if (ch >= 'A' && ch <= 'Z') return font[10 + ch - 'A'];
    if (ch >= 'a' && ch <= 'z') return font[10 + ch - 'a'];
    for (unsigned i = 0; i < sizeof marks / sizeof marks[0]; ++i)
        if (marks[i][0] == (uint8_t)ch) return marks[i] + 1;
    return NULL;
}
static SMALL int text_width(const char *s, int scale) { return ((int)strlen(s) * 6 - 1) * scale; }
static SMALL void band_text(uint16_t *buf, int top, int x, int y, const char *s, int scale, uint16_t color)
{
    int h = 7 * scale;
    if (y >= top + ROWS || y + h <= top) return;
    int first = y > top ? y : top, end = y + h < top + ROWS ? y + h : top + ROWS;
    for (; *s; ++s, x += 6 * scale) {
        const uint8_t *g = glyph(*s);
        if (!g) continue;
        for (int row = first; row < end; ++row) {
            unsigned mask = 1U << ((row - y) / scale);
            uint16_t *out = buf + (row - top) * W;
            for (int col = 0; col < 5 * scale; ++col) {
                int px = x + col;
                if (px >= 0 && px < W && (g[col / scale] & mask)) out[px] = color;
            }
        }
    }
}
/* Text with a drop shadow so it reads over the circuit. */
static SMALL void band_label(uint16_t *buf, int top, int x, int y, const char *s, int scale, uint16_t color)
{
    int offset = scale > 3 ? 3 : scale > 1 ? 2 : 1;
    band_text(buf, top, x + offset, y + offset, s, scale, BLACK);
    band_text(buf, top, x, y, s, scale, color);
}
static SMALL void band_center(uint16_t *buf, int top, int y, const char *s, int scale, uint16_t color)
{
    band_label(buf, top, (W - text_width(s, scale)) / 2, y, s, scale, color);
}
static SMALL void band_shade(uint16_t *buf, int top, int x, int y, int w, int h)
{
    int first = y > top ? y : top, end = y + h < top + ROWS ? y + h : top + ROWS;
    for (int row = first; row < end; ++row)
        for (int col = x; col < x + w; ++col) buf[(row - top) * W + col] = DARKEN(DARKEN(buf[(row - top) * W + col]));
}
static SMALL void band_disc(uint16_t *buf, int top, int cx, int cy, int r, uint16_t color, unsigned shadow)
{
    int first = cy - r > top ? cy - r : top, end = cy + r + 1 < top + ROWS ? cy + r + 1 : top + ROWS;
    for (int row = first; row < end; ++row) {
        int dy = row - cy, span = r;
        while (span > 0 && span * span + dy * dy > r * r) --span;
        uint16_t *out = buf + (row - top) * W;
        for (int x = cx - span; x <= cx + span; ++x)
            if (x >= 0 && x < W) out[x] = shadow ? DARKEN(out[x]) : color;
    }
}
static inline __attribute__((always_inline)) uint32_t noise(int x, int y)
{
    uint32_t h = (uint32_t)x * 73856093U ^ (uint32_t)y * 19349663U;
    h ^= h >> 13;
    return h * 0x5bd1e995U >> 24;
}
/* Surface colour at world pixel (wx, wy): d is the centreline distance in
 * 1/32 px, s the arc-length position (only read on the road and curbs). */
static inline __attribute__((always_inline)) uint16_t ground_color(int wx, int wy, int d, int s)
{
    const int L = track_len_i;
    if (d < (ROAD + CURB) * 32) {
        if (d >= ROAD * 32) return (s >> 3) & 1 ? CURB_RED : CURB_WHITE;
        if (s < 10) return ((wx >> 2) ^ (wy >> 2)) & 1 ? WHITE : BLACK;
        if (d >= (ROAD - 4) * 32 && d < (ROAD - 2) * 32) return LINE;
        if (vertical && d < 40 && (s >> 4) % 3 == 0) return LINE; /* centre dashes */
        if (s > L - 150 && (L - s) % 26 < 2 && d > 3 * 32 && d < 18 * 32) return LINE; /* grid slots */
        uint32_t n = noise(wx, wy);
        return n < 40 ? ASPHALT2 : n < 110 ? ASPHALT1 : ASPHALT0;
    }
    if (d < (ROAD + CURB + RUNOFF) * 32) return noise(wx, wy) < 90 ? GRAVEL1 : GRAVEL0;
    uint32_t n = noise(wx, wy);
    return n < 20 ? GRASS2 : (((wx + wy) >> 5) & 1) ? GRASS0 : GRASS1;
}
/* Map view: rows are axis aligned, so interpolate each grid column once per row. */
static SMALL void band_ground(uint16_t *buf, int top)
{
    const int L = track_len_i, gx0 = view_x / CELL, cols = (view_x + W - 1) / CELL - gx0 + 2;
    int col_d[W / CELL + 3], col_s[W / CELL + 3];
    for (int row = 0; row < ROWS; ++row) {
        int wy = view_y + top + row, gy = wy / CELL, fy = wy % CELL;
        for (int c = 0; c < cols; ++c) {
            int k = gy * GRID + gx0 + c;
            col_d[c] = dist_grid[k] * (CELL - fy) + dist_grid[k + GRID] * fy;
            int s0 = along_grid[k], s1 = along_grid[k + GRID];
            if (s1 - s0 > L / 2) s1 -= L;
            else if (s0 - s1 > L / 2) s1 += L;
            int s = s0 * (CELL - fy) + s1 * fy;
            if (c) {
                if (s - col_s[c - 1] > L * 8) s -= L * 16;
                else if (col_s[c - 1] - s > L * 8) s += L * 16;
            }
            col_s[c] = s;
        }
        uint16_t *out = buf + row * W;
        for (int x = 0; x < W; ++x) {
            int wx = view_x + x, c = wx / CELL - gx0, fx = wx % CELL;
            int d = (col_d[c] * (CELL - fx) + col_d[c + 1] * fx) >> 4; /* 1/32 px */
            int along = 0;
            if (d < (ROAD + CURB) * 32) {
                along = ((col_s[c] * (CELL - fx) + col_s[c + 1] * fx) >> 8) % L;
                if (along < 0) along += L;
            }
            uint16_t color = ground_color(wx, wy, d, along);
            out[x] = color;
        }
    }
}
/* Vertical course: the road centre is one function of the world row, so each
 * screen row needs a single centre lookup. */
static SMALL void band_ground_vertical(uint16_t *buf, int top)
{
    const int L = track_len_i;
    for (int row = 0; row < ROWS; ++row) {
        int wy = view_y + top + row, centre = (int)(course_center((float)wy) * 32.0f);
        int along = -wy % L;
        if (along < 0) along += L;
        uint16_t *out = buf + row * W;
        for (int x = 0; x < W; ++x) {
            int d = x * 32 + 16 - centre;
            out[x] = ground_color(x, wy, d < 0 ? -d : d, along);
        }
    }
}
/* Car view: walk each screen row through the rotated world in Q8 steps and
 * interpolate the four surrounding grid cells per pixel. */
static SMALL void band_ground_rotated(uint16_t *buf, int top)
{
    const int L = track_len_i, rx = -eye.f14y, ry = eye.f14x;
    for (int row = 0; row < ROWS; ++row) {
        int ahead = CAR_VIEW_Y - (top + row);
        int wx8 = eye.cx8 + ((-(W / 2) * rx + ahead * eye.f14x) >> 6);
        int wy8 = eye.cy8 + ((-(W / 2) * ry + ahead * eye.f14y) >> 6);
        const int step_x = rx >> 6, step_y = ry >> 6;
        uint16_t *out = buf + row * W;
        for (int x = 0; x < W; ++x, wx8 += step_x, wy8 += step_y) {
            int wx = wx8 >> 8, wy = wy8 >> 8;
            if (wx < 0 || wy < 0 || wx >= WORLD || wy >= WORLD) {
                out[x] = ground_color(wx, wy, 255 * 16, 0);
                continue;
            }
            int fx = wx % CELL, fy = wy % CELL, k = (wy / CELL) * GRID + wx / CELL;
            int top_d = dist_grid[k] * (CELL - fx) + dist_grid[k + 1] * fx;
            int low_d = dist_grid[k + GRID] * (CELL - fx) + dist_grid[k + GRID + 1] * fx;
            int d = (top_d * (CELL - fy) + low_d * fy) >> 4; /* 1/32 px */
            int along = 0;
            if (d < (ROAD + CURB) * 32) {
                int s0 = along_grid[k], s[3] = {along_grid[k + 1], along_grid[k + GRID], along_grid[k + GRID + 1]};
                for (int i = 0; i < 3; ++i) {
                    if (s[i] - s0 > L / 2) s[i] -= L;
                    else if (s0 - s[i] > L / 2) s[i] += L;
                }
                int top_s = s0 * (CELL - fx) + s[0] * fx, low_s = s[1] * (CELL - fx) + s[2] * fx;
                along = ((top_s * (CELL - fy) + low_s * fy) >> 8) % L;
                if (along < 0) along += L;
            }
            out[x] = ground_color(wx, wy, d, along);
        }
    }
}
static SMALL void band_car(uint16_t *buf, int top, unsigned i, unsigned shadow)
{
    int sx = shot[i].sx8 + (shadow ? 640 : 0), sy = shot[i].sy8 + (shadow ? 640 : 0);
    int cx = sx >> 8, cy = sy >> 8, c14 = shot[i].c14, s14 = shot[i].s14;
    int first = cy - 9 > top ? cy - 9 : top, end = cy + 10 < top + ROWS ? cy + 10 : top + ROWS;
    for (int py = first; py < end; ++py) {
        uint16_t *out = buf + (py - top) * W;
        int dy = py * 256 + 128 - sy;
        for (int px = cx - 9; px <= cx + 9; ++px) {
            if (px < 0 || px >= W) continue;
            int dx = px * 256 + 128 - sx;
            int lx = (dx * c14 + dy * s14) >> 14, ly = (dy * c14 - dx * s14) >> 14;
            int ax = lx < 0 ? -lx : lx, ay = ly < 0 ? -ly : ly;
            if (ax > 8 * 256 || ay > 1408) continue;
            uint16_t color;
            if (ay > 1088) { /* outside the body: only the tyres */
                if (ax < 896 || ax > 7 * 256) continue;
                color = TYRE;
            } else {
                if (ax > 1728 && ay > 832) continue; /* rounded corners */
                color = shot[i].color;
                if (lx > 128 && lx < 896 && ay < 768) color = GLASS;
                else if (lx < -768 && lx > -1344 && ay < 704) color = GLASS;
                else if (ay < 230) color = shot[i].stripe;
                else if (lx > 1856 && ay > 448) color = LAMP;
            }
            out[px] = shadow ? DARKEN(out[px]) : color;
        }
    }
}
static SMALL void band_minimap(uint16_t *buf, int top)
{
    int first = MINI_Y > top ? MINI_Y : top, end = MINI_Y + MINI < top + ROWS ? MINI_Y + MINI : top + ROWS;
    for (int row = first; row < end; ++row) {
        int my = row - MINI_Y;
        uint16_t *out = buf + (row - top) * W + MINI_X;
        for (int mx = 0; mx < MINI; ++mx)
            out[mx] = (mini_map[(my * MINI + mx) >> 3] >> (mx & 7)) & 1 ? MINI_ROAD : DARKEN(DARKEN(out[mx]));
    }
    for (int i = CARS - 1; i >= 0; --i) {
        int size = i ? 3 : 4, x = MINI_X + (shot[i].x8 >> 8) / MINI_SCALE - size / 2;
        int y = MINI_Y + (shot[i].y8 >> 8) / MINI_SCALE - size / 2;
        for (int row = y; row < y + size; ++row)
            if (row >= top && row < top + ROWS)
                for (int col = x; col < x + size; ++col) buf[(row - top) * W + col] = i ? shot[i].color : WHITE;
    }
}
/* Vertical course: race progress strip on the right; finish at the top. */
static SMALL void band_progress(uint16_t *buf, int top)
{
    int first = BAR_Y > top ? BAR_Y : top, end = BAR_Y + BAR_H < top + ROWS ? BAR_Y + BAR_H : top + ROWS;
    for (int row = first; row < end; ++row) {
        uint16_t *out = buf + (row - top) * W + BAR_X;
        out[1] = out[2] = row - BAR_Y < 4 ? (((row ^ BAR_X) & 1) ? WHITE : BLACK) : DARKEN(DARKEN(out[1]));
        out[0] = out[3] = BLACK;
    }
    for (int i = CARS - 1; i >= 0; --i) {
        int size = i ? 3 : 5, y = BAR_Y + BAR_H - shot[i].bar - size / 2, x = BAR_X + 2 - size / 2;
        for (int row = y; row < y + size; ++row)
            if (row >= top && row < top + ROWS)
                for (int col = x; col < x + size; ++col) buf[(row - top) * W + col] = i ? shot[i].color : WHITE;
    }
}
static SMALL void band_hud(uint16_t *buf, int top)
{
    if (perf_show) band_label(buf, top, 6, 40, perf_text, 1, CYAN);
    if (hud.state == TITLE) {
        band_shade(buf, top, 14, 30, 212, 182);
        band_center(buf, top, 40, "FM-1", 5, CYAN);
        band_center(buf, top, 80, "GRAND PRIX", 2, AMBER);
        band_center(buf, top, 104, "PLAY TO START", 1, WHITE);
        band_label(buf, top, 24, 120, "STEER  OCT- / OCT+", 1, SILVER);
        band_label(buf, top, 24, 130, "   OR  F3-G#3 / A3-C4", 1, SILVER);
        band_label(buf, top, 24, 142, "GAS    PLAY OR D#5-G5", 1, SILVER);
        band_label(buf, top, 24, 154, "BRAKE  REC OR B4-D5", 1, SILVER);
        band_label(buf, top, 24, 166, "VIEW   FX:", 1, SILVER);
        band_label(buf, top, 24 + 6 * 11, 166, vertical ? "VERTICAL" : car_view ? "CAR" : "MAP", 1, AMBER);
        band_label(buf, top, 24, 178, "HOME   BACK TO SYNTH", 1, SILVER);
        if (hud.best[0]) band_center(buf, top, 196, hud.best, 1, GOLD);
        return;
    }
    if (top < 40) {
        char lap[8] = "LAP 1/3";
        lap[4] = (char)('0' + hud.lap);
        band_label(buf, top, 6, 6, lap, 2, WHITE);
        char place[4] = {'P', (char)('0' + hud.place), 0, 0};
        band_label(buf, top, W - 6 - text_width(place, 3), 5, place, 3, hud.place == 1 ? GOLD : WHITE);
        band_label(buf, top, 6, 26, hud.time, 1, SILVER);
    }
    if (top + ROWS > 208) {
        char speed[8], *p = speed + sizeof speed - 1;
        unsigned v = hud.speed;
        *p = 0;
        do { *--p = (char)('0' + v % 10); v /= 10; } while (v);
        band_label(buf, top, 6, 214, p, 2, WHITE);
        band_label(buf, top, 8 + text_width(p, 2) + 4, 221, "KM/H", 1, SILVER);
        if (!vertical) band_minimap(buf, top);
    }
    if (vertical && hud.state != TITLE) band_progress(buf, top);
    if (hud.show_count) band_center(buf, top, 84, hud.count, 7, AMBER);
    if (hud.results) {
        static const uint16_t medal[] = {WHITE, GOLD, SILVER, BRONZE, WHITE};
        band_shade(buf, top, 30, 48, 180, 150);
        band_center(buf, top, 56, "FINISH", 3, WHITE);
        char place[3] = {'P', (char)('0' + hud.place), 0};
        band_center(buf, top, 84, place, 5, medal[hud.place < 5 ? hud.place : 4]);
        band_center(buf, top, 128, hud.total, 1, WHITE);
        band_center(buf, top, 140, hud.best, 1, new_record ? GOLD : SILVER);
        if (new_record) band_center(buf, top, 152, "NEW RECORD!", 1, GOLD);
        band_center(buf, top, 170, "PLAY  RACE AGAIN", 1, CYAN);
        band_center(buf, top, 182, "HOME  EXIT", 1, CYAN);
    } else if (hud.message)
        band_center(buf, top, 70, hud.message, 3, hud.message[0] == 'W' ? CURB_RED : WHITE);
}
static SMALL void render_band(uint16_t *buf, int top)
{
    if (vertical) band_ground_vertical(buf, top);
    else if (car_view) band_ground_rotated(buf, top);
    else band_ground(buf, top);
    for (unsigned t = 0; t < tree_count; ++t)
        band_disc(buf, top, tree_sx[t] + 4, tree_sy[t] + 4, trees[t].r, 0, 1);
    for (unsigned i = 0; i < CARS; ++i) band_car(buf, top, i, 1);
    for (int i = CARS - 1; i >= 0; --i) band_car(buf, top, (unsigned)i, 0);
    for (unsigned t = 0; t < tree_count; ++t) {
        int x = tree_sx[t], y = tree_sy[t], r = trees[t].r;
        if (y + r < top || y - r >= top + ROWS || x + r < 0 || x - r >= W) continue;
        band_disc(buf, top, x, y, r, LEAF, 0);
        band_disc(buf, top, x - r / 3, y - r / 3, r / 2, LEAF_LIGHT, 0);
    }
    band_hud(buf, top);
}

/* --------------------------------------------------------------- frame */
static SMALL char *put_number(char *p, uint32_t v, unsigned digits)
{
    char tmp[10];
    unsigned n = 0;
    do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v || n < digits);
    while (n) *p++ = tmp[--n];
    *p = 0;
    return p;
}
static SMALL char *put_text(char *p, const char *s)
{
    while (*s) *p++ = *s++;
    *p = 0;
    return p;
}
static SMALL void put_time(char *p, uint32_t ticks)
{
    uint32_t tenths = ticks / (TICK_HZ / 10);
    p = put_number(p, tenths / 600, 1);
    *p++ = ':';
    p = put_number(p, tenths / 10 % 60, 2);
    *p++ = '.';
    put_number(p, tenths % 10, 1);
}
static SMALL void snapshot(uint32_t now)
{
    if (vertical) {
        view_x = 0;
        view_y = (int)cam_y - VERTICAL_CAR_Y;
    } else {
        view_x = (int)cam_x - W / 2;
        view_y = (int)cam_y - H / 2;
        if (view_x < 0) view_x = 0;
        if (view_y < 0) view_y = 0;
        if (view_x > WORLD - W) view_x = WORLD - W;
        if (view_y > WORLD - H) view_y = WORLD - H;
    }
    /* Car view also rotates the world so the camera direction points up,
     * which turns every car by -(rot_a + 90 degrees). */
    unsigned rotate = car_view && !vertical;
    float fx = cos_of(rot_a), fy = sin_of(rot_a), turn = rotate ? rot_a + 1.5707963f : 0;
    eye.cx8 = (int)(rot_x * 256.0f);
    eye.cy8 = (int)(rot_y * 256.0f);
    eye.f14x = (int)(fx * 16384.0f);
    eye.f14y = (int)(fy * 16384.0f);
    for (unsigned t = 0; t < tree_count; ++t) {
        int y = trees[t].y;
        /* Vertical course trees repeat: use the copy nearest the middle of the view. */
        if (vertical) y = view_y + H / 2 - (int)(wrap_length((float)(view_y + H / 2 - y + COURSE / 2), COURSE) - COURSE / 2);
        float dx = trees[t].x - rot_x, dy = trees[t].y - rot_y;
        tree_sx[t] = rotate ? W / 2 + (int)(dx * -fy + dy * fx) : trees[t].x - view_x;
        tree_sy[t] = rotate ? CAR_VIEW_Y - (int)(dx * fx + dy * fy) : y - view_y;
    }
    for (unsigned i = 0; i < CARS; ++i) {
        shot[i].x8 = (int)(cars[i].x * 256.0f);
        shot[i].y8 = (int)(cars[i].y * 256.0f);
        float dx = cars[i].x - rot_x, dy = cars[i].y - rot_y;
        shot[i].sx8 = rotate ? (W / 2) * 256 + (int)((dx * -fy + dy * fx) * 256.0f) : shot[i].x8 - view_x * 256;
        shot[i].sy8 = rotate ? CAR_VIEW_Y * 256 - (int)((dx * fx + dy * fy) * 256.0f) : shot[i].y8 - view_y * 256;
        shot[i].c14 = (int)(cos_of(cars[i].a - turn) * 16384.0f);
        shot[i].s14 = (int)(sin_of(cars[i].a - turn) * 16384.0f);
        shot[i].bar = (int)(clampf(cars[i].progress / (LAPS * track_len), 0, 1) * BAR_H);
        shot[i].color = cars[i].color;
        shot[i].stripe = cars[i].stripe;
    }
    const struct car *p = &cars[0];
    hud.state = state;
    hud.lap = laps_done + 1 > LAPS ? LAPS : laps_done + 1;
    hud.place = player_place();
    hud.speed = (unsigned)(root(p->vx * p->vx + p->vy * p->vy) * 62.0f);
    put_time(hud.time, state == FINISHED ? player_time : race_ticks);
    hud.best[0] = 0;
    if (best_lap[vertical] != UINT32_MAX) put_time(put_text(hud.best, "BEST LAP "), best_lap[vertical]);
    put_time(put_text(hud.total, "TIME "), player_time);
    hud.results = state == FINISHED && now - state_ms >= 1500U;
    hud.show_count = 0;
    if (state == COUNTDOWN) {
        uint32_t left = 3 - (now - state_ms) / 1000U;
        hud.count[0] = (char)('0' + (left > 3 ? 3 : left));
        hud.count[1] = 0;
        hud.show_count = 1;
    }
    if (message && (int32_t)(now - message_until) >= 0) message = NULL;
    hud.message = wrong_ticks > 40 ? "WRONG WAY" : message;
}
static SMALL void render(void)
{
    uint32_t started = fm1_millis(), waiting = 0, wait_from = 0;
    for (unsigned work = 0; work < BANDS;) {
        if (band >= BANDS) {
            uint32_t now = fm1_millis();
            if (now - frame_start < FRAME_MS) break;
            frame_start = now;
            band = 0;
            band_ready = 0;
            snapshot(now);
        }
        if (!band_ready) {
            render_band(bands[buf_index], (int)(band * ROWS));
            band_ready = 1;
        }
        int pending = fm1_screen_pending();
        if (pending > 0) {
            if (!waiting) { waiting = 1; wait_from = fm1_millis(); }
            if (fm1_millis() - started >= BUDGET_MS) break;
            continue;
        }
        if (waiting) { perf_wait += fm1_millis() - wait_from; waiting = 0; }
        /* The DMA borrows this buffer; the next band is drawn into the other one. */
        (void)fm1_screen_submit(0, band * ROWS, W, ROWS, bands[buf_index], W * ROWS);
        buf_index ^= 1U;
        band_ready = 0;
        if (++band == BANDS) ++perf_frames;
        ++work;
        if (fm1_millis() - started >= BUDGET_MS) break;
    }
    uint32_t now = fm1_millis();
    if (waiting) perf_wait += now - wait_from;
    perf_busy += now - started;
}
static SMALL void perf_tick(uint32_t now)
{
    ++perf_polls;
    if (now - perf_since < 1000U) return;
    char *p = perf_text;
    *p++ = 'F'; p = put_number(p, perf_frames, 1);
    p = put_text(p, " P"); p = put_number(p, perf_polls, 1);
    p = put_text(p, " B"); p = put_number(p, perf_busy, 1);
    p = put_text(p, " W"); put_number(p, perf_wait, 1);
    perf_since = now;
    perf_frames = perf_polls = perf_busy = perf_wait = 0;
}
static SMALL void lights(unsigned on)
{
    unsigned left = on && !((held & BIT(OCT_DOWN)) || (keys & KEYS_LEFT));
    unsigned right = on && !((held & BIT(OCT_UP)) || (keys & KEYS_RIGHT));
    fm1_led_set(OCT_DOWN, on);
    fm1_led_set(OCT_UP, on);
    fm1_led_set(BTN_FX, on);
    fm1_led_set(BTN_PLAY, on);
    fm1_led_set(BTN_REC, on);
    for (unsigned k = 0; k < 27; ++k) {
        unsigned lit = 0;
        if (KEYS_LEFT & BIT(k)) lit = left;
        else if (KEYS_RIGHT & BIT(k)) lit = right;
        else if ((KEYS_GAS | KEYS_BRAKE) & BIT(k)) lit = on && !(keys & BIT(k));
        fm1_led_set(14 + k, lit);
    }
}

static SMALL void select_track(unsigned which)
{
    vertical = which != 0;
    track_len = vertical ? (float)COURSE : circuit_len;
    track_len_i = vertical ? COURSE : circuit_len_i;
    build_scenery();
    reset_grid(1);
    band = BANDS; /* start a fresh frame for the new track */
}

/* ----------------------------------------------------------------- API */
SMALL int racer_active(void) { return active != 0; }

SMALL void racer_enter(unsigned midi_channel, uint32_t buttons)
{
    if (!built) {
        build_sine();
        build_path();
        build_grid();
        built = 1;
    }
    active = 1;
    channel = midi_channel & 15U;
    prev_buttons = held = buttons;
    prev_keys = keys = 0;
    sfx_count = 0;
    select_track(vertical);
    uint32_t now = fm1_millis();
    set_state(TITLE, now);
    last_ms = now;
    acc = 0;
    band = BANDS;
    band_ready = 0;
    frame_start = now - FRAME_MS;
    beep(now, 0, 67, 80);
    beep(now, 90, 74, 80);
    beep(now, 180, 79, 160);
}

SMALL int racer_control(const struct fm1_controls *controls, uint32_t now)
{
    if (!active || !controls) return 0;
    uint32_t pressed = controls->buttons & ~prev_buttons, key_down = controls->keys & ~prev_keys;
    prev_buttons = held = controls->buttons;
    prev_keys = keys = controls->keys;
    if (pressed & BIT(BTN_HOME)) {
        sfx_silence();
        lights(0);
        active = 0;
        return 0;
    }
    if (pressed & BIT(BTN_FX)) {
        if (state == TITLE || state == FINISHED) {
            /* MAP -> CAR -> VERTICAL -> MAP. VERTICAL is its own course, so
             * changing course returns to the title screen. */
            unsigned was = vertical;
            if (vertical) { car_view = 0; select_track(0); }
            else if (car_view) select_track(1);
            else car_view = 1;
            if (vertical != was) set_state(TITLE, now);
        } else if (!vertical) {
            car_view ^= 1U;
            set_message(car_view ? "CAR VIEW" : "MAP VIEW", now, 900);
        }
        band = BANDS; /* restart the frame so it is not drawn half in each view */
        frame_start = now - FRAME_MS;
    }
    if (pressed & BIT(BTN_SEL)) perf_show ^= 1U;
    unsigned start = (pressed & BIT(BTN_PLAY)) || (key_down & KEYS_GAS);
    if (start && (state == TITLE || (state == FINISHED && now - state_ms >= 1500U))) {
        reset_grid(0);
        set_state(COUNTDOWN, now);
        countdown_shown = 0;
    }
    if (state == COUNTDOWN) {
        uint32_t elapsed = now - state_ms;
        unsigned step = elapsed / 1000U;
        if (step >= 3) {
            set_state(RACE, now);
            set_message("GO!", now, 700);
            beep(now, 0, 84, 350);
        } else if (step + 1 > countdown_shown) {
            countdown_shown = step + 1;
            beep(now, 0, 72, 150);
        }
    }
    uint32_t dt = now - last_ms;
    last_ms = now;
    acc += (dt > 100U ? 100U : dt) * TICK_HZ;
    while (acc >= 1000U) {
        acc -= 1000U;
        tick(now);
    }
    sfx_run(now);
    lights(1);
    perf_tick(now);
    render();
    return 1;
}
