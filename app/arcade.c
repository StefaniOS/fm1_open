/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* FM-1 ARCADE launcher and game kit. In the arcade edition this file provides
 * the panel entry points the engine calls (groove_screen_init/control), so the
 * FM1 boots into the game menu. The synth engine keeps running underneath and
 * plays the games' sound effects on track 1. */
#include "edition.h"
#ifdef FM1_ARCADE
#include "arcade.h"
#include "instrument.h"
#include <string.h>

/* Panel buttons (fm1_controls.buttons bits) and the two key crosses:
 * F3 left, G3 down, G#3 up, A3 right; C5 left, D5 down, D#5 up, E5 right. */
enum { OCT_DOWN, OCT_UP, BTN_HOME = 8, BTN_PLAY = 12 };
#define BIT(n) (1UL << (n))
#define KEYS_LEFT  (BIT(0) | BIT(19))
#define KEYS_DOWN  (BIT(2) | BIT(21))
#define KEYS_UP    (BIT(3) | BIT(22))
#define KEYS_RIGHT (BIT(4) | BIT(23))
#define KEYS_ALL   (KEYS_LEFT | KEYS_DOWN | KEYS_UP | KEYS_RIGHT)

static const struct arc_game *const games[] = {&race_game, &snake_game, &maze_game, &pong_game, &ice_game, &jump_game};
enum { GAMES = sizeof games / sizeof games[0], MENU_Y = 44, CARD_H = 26 };
static const struct arc_game *game;
static unsigned selected, menu_drawn = ~0U, best[GAMES];
static uint32_t prev_buttons, prev_keys, last_frame, seed = 0x5eed;
static struct arc_pad latch;

/* -------------------------------------------------------------- sound */
static struct { uint32_t due; uint8_t note, on; } sfx[24];
static unsigned sfx_count;
static ARC_SMALL void midi3(unsigned status, unsigned note, unsigned velocity)
{
    const uint8_t m[3] = {(uint8_t)status, (uint8_t)note, (uint8_t)velocity};
    (void)groove_midi_local(m, 3);
}
ARC_SMALL uint32_t arc_now(void) { return fm1_millis(); }
ARC_SMALL void arc_beep(unsigned delay, unsigned note, unsigned length)
{
    if (sfx_count + 2 > sizeof sfx / sizeof sfx[0]) return;
    uint32_t now = fm1_millis();
    sfx[sfx_count].due = now + delay; sfx[sfx_count].note = (uint8_t)note; sfx[sfx_count++].on = 1;
    sfx[sfx_count].due = now + delay + length; sfx[sfx_count].note = (uint8_t)note; sfx[sfx_count++].on = 0;
}
ARC_SMALL void arc_tune(unsigned a, unsigned b, unsigned c)
{
    arc_beep(0, a, 90);
    arc_beep(100, b, 90);
    arc_beep(200, c, 240);
}
/* Play due notes; with all set, silence everything still queued. */
static ARC_SMALL void sfx_run(unsigned all)
{
    uint32_t now = fm1_millis();
    for (unsigned i = 0; i < sfx_count;)
        if (all || (int32_t)(now - sfx[i].due) >= 0) {
            if (sfx[i].on && !all) midi3(0x90, sfx[i].note, 100);
            else midi3(0x80, sfx[i].note, 0);
            sfx[i] = sfx[--sfx_count];
        } else
            ++i;
}
ARC_SMALL unsigned arc_random(unsigned n)
{
    seed = seed * 1664525U + 1013904223U;
    return n ? (seed >> 16) % n : 0;
}

/* --------------------------------------------------------------- text */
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
    {':', 0, 0x36, 0x36, 0, 0}, {'-', 8, 8, 8, 8, 8}, {'!', 0, 0, 0x5f, 0, 0},
    {'.', 0, 0x60, 0x60, 0, 0}, {'/', 0x60, 0x18, 6, 1, 0}, {'+', 8, 8, 0x3e, 8, 8}};
static uint16_t pixels[1024]; /* composition buffer, also used for text */
static ARC_SMALL const uint8_t *glyph(char ch)
{
    if (ch >= '0' && ch <= '9') return font[ch - '0'];
    if (ch >= 'A' && ch <= 'Z') return font[ch - 'A' + 10];
    for (unsigned i = 0; i < sizeof marks / sizeof marks[0]; ++i)
        if (marks[i][0] == ch) return marks[i] + 1;
    return NULL;
}
ARC_SMALL int arc_text_width(const char *s, int scale) { return ((int)strlen(s) * 6 - 1) * scale; }
/* Each character is rendered into a small buffer and sent as one block. */
ARC_SMALL void arc_text(int x, int y, const char *s, int scale, uint16_t fg, uint16_t bg)
{
    int w = 6 * scale, h = 7 * scale;
    for (; *s && x + w <= ARC_W; ++s, x += w) {
        const uint8_t *g = glyph(*s);
        for (int r = 0; r < h; ++r)
            for (int c = 0; c < w; ++c)
                pixels[r * w + c] = g && c / scale < 5 && ((g[c / scale] >> (r / scale)) & 1U) ? fg : bg;
        if (x >= 0 && y >= 0 && y + h <= ARC_H) (void)fm1_screen_blit((unsigned)x, (unsigned)y, (unsigned)w, (unsigned)h, pixels, (size_t)(w * h));
    }
}
ARC_SMALL void arc_center(int y, const char *s, int scale, uint16_t fg, uint16_t bg)
{
    arc_text((ARC_W - arc_text_width(s, scale)) / 2, y, s, scale, fg, bg);
}
ARC_SMALL char *arc_number(char *out, unsigned value)
{
    char tmp[10];
    unsigned n = 0;
    do { tmp[n++] = (char)('0' + value % 10); value /= 10; } while (value);
    for (unsigned i = 0; i < n; ++i) out[i] = tmp[n - 1 - i];
    out[n] = 0;
    return out;
}
ARC_SMALL void arc_fill(int x, int y, int w, int h, uint16_t color)
{
    if (w > 0 && h > 0) fm1_screen_fill((unsigned)x, (unsigned)y, (unsigned)w, (unsigned)h, color);
}
ARC_SMALL void arc_hud(const char *left, const char *right)
{
    arc_fill(0, 0, ARC_W, ARC_HUD, ARC_PANEL);
    arc_text(6, 5, left, 2, ARC_INK, ARC_PANEL);
    /* The right part drops to small text when both do not fit at full size. */
    int scale = arc_text_width(left, 2) + arc_text_width(right, 2) + 18 > ARC_W ? 1 : 2;
    arc_text(ARC_W - 6 - arc_text_width(right, scale), scale == 2 ? 5 : 9, right, scale, game ? game->accent : ARC_CYAN, ARC_PANEL);
}
ARC_SMALL void arc_banner(const char *title, const char *line)
{
    arc_fill(20, 84, 200, 72, ARC_PANEL);
    arc_fill(20, 84, 200, 3, game ? game->accent : ARC_CYAN);
    arc_center(100, title, 3, ARC_INK, ARC_PANEL);
    arc_center(134, line, 1, ARC_DIM, ARC_PANEL);
}

/* ------------------------------------------------------- composition */
static struct { int16_t x, y, w, h; } dirty[48];
static unsigned dirty_count;
/* Recompose one rectangle from the game's ground and sprites. */
static void compose(int x, int y, int w, int h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < ARC_HUD) { h -= ARC_HUD - y; y = ARC_HUD; } /* the top bar is drawn by arc_hud */
    if (x + w > ARC_W) w = ARC_W - x;
    if (y + h > ARC_H) h = ARC_H - y;
    if (w <= 0 || h <= 0 || !game) return;
    struct arc_sprite *near[16];
    unsigned count = 0;
    for (unsigned i = 0; i < game->sprite_count && count < 16; ++i) {
        struct arc_sprite *s = &game->sprites[i];
        if (s->on && s->x < x + w && s->x + s->w > x && s->y < y + h && s->y + s->h > y) near[count++] = s;
    }
    int rows = (int)(sizeof pixels / sizeof pixels[0]) / w;
    for (int top = y; top < y + h; top += rows) {
        int n = top + rows > y + h ? y + h - top : rows;
        uint16_t *p = pixels;
        for (int py = top; py < top + n; ++py)
            for (int px = x; px < x + w; ++px) {
                uint16_t c = game->ground(px, py);
                for (unsigned i = 0; i < count; ++i) {
                    const struct arc_sprite *s = near[i];
                    if (px >= s->x && px < s->x + s->w && py >= s->y && py < s->y + s->h) {
                        uint16_t v = game->pixel(s, px - s->x, py - s->y);
                        if (v != ARC_CLEAR) c = v;
                    }
                }
                *p++ = c;
            }
        (void)fm1_screen_blit((unsigned)x, (unsigned)top, (unsigned)w, (unsigned)n, pixels, (size_t)(w * n));
    }
}
static ARC_SMALL void flush(void)
{
    for (unsigned i = 0; i < dirty_count; ++i) compose(dirty[i].x, dirty[i].y, dirty[i].w, dirty[i].h);
    dirty_count = 0;
}
ARC_SMALL void arc_dirty(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) return;
    if (dirty_count == sizeof dirty / sizeof dirty[0]) flush();
    dirty[dirty_count].x = (int16_t)x; dirty[dirty_count].y = (int16_t)y;
    dirty[dirty_count].w = (int16_t)w; dirty[dirty_count].h = (int16_t)h;
    ++dirty_count;
}
ARC_SMALL void arc_move(struct arc_sprite *s, int x, int y)
{
    if (x == s->x && y == s->y) return;
    if (s->on) { /* one rectangle covering the old and the new place */
        int left = x < s->x ? x : s->x, top = y < s->y ? y : s->y;
        int right = (x > s->x ? x : s->x) + s->w, bottom = (y > s->y ? y : s->y) + s->h;
        if (right - left <= 2 * s->w && bottom - top <= 2 * s->h) arc_dirty(left, top, right - left, bottom - top);
        else { arc_dirty(s->x, s->y, s->w, s->h); arc_dirty(x, y, s->w, s->h); }
    }
    s->x = (int16_t)x;
    s->y = (int16_t)y;
}
ARC_SMALL void arc_show(struct arc_sprite *s, unsigned on)
{
    if (s->on == on) return;
    s->on = (uint8_t)on;
    arc_dirty(s->x, s->y, s->w, s->h);
}
ARC_SMALL void arc_score(unsigned score)
{
    for (unsigned i = 0; i < GAMES; ++i)
        if (games[i] == game && score > best[i]) best[i] = score;
}
ARC_SMALL unsigned arc_best(void)
{
    for (unsigned i = 0; i < GAMES; ++i)
        if (games[i] == game) return best[i];
    return 0;
}

/* ---------------------------------------------------------- launcher */
static ARC_SMALL void lights(void)
{
    fm1_led_set(OCT_DOWN, 1);
    fm1_led_set(OCT_UP, 1);
    fm1_led_set(BTN_PLAY, 1);
    fm1_led_set(BTN_HOME, game != NULL);
    for (unsigned k = 0; k < 27; ++k) fm1_led_set(14 + k, (KEYS_ALL & BIT(k)) != 0);
}
static ARC_SMALL void menu_card(unsigned i)
{
    int y = MENU_Y + (int)i * (CARD_H + 3);
    unsigned on = i == selected;
    uint16_t bg = on ? RGB(34, 42, 66) : ARC_PANEL, accent = games[i]->accent;
    arc_fill(16, y, 208, CARD_H, bg);
    arc_fill(16, y, on ? 6 : 3, CARD_H, on ? accent : RGB(60, 70, 96));
    arc_text(32, y + 6, games[i]->name, 2, on ? ARC_INK : ARC_DIM, bg);
    char score[12];
    arc_number(score, best[i]);
    arc_text(216 - arc_text_width(score, 1), y + 10, score, 1, on ? accent : ARC_DIM, bg);
}
static ARC_SMALL void menu_draw(void)
{
    if (menu_drawn == ~0U) {
        arc_fill(0, 0, ARC_W, ARC_H, RGB(8, 10, 20));
        arc_text(30, 12, "FM-1", 3, ARC_CYAN, RGB(8, 10, 20));
        arc_text(30 + arc_text_width("FM-1 ", 3), 12, "ARCADE", 3, ARC_AMBER, RGB(8, 10, 20));
        arc_center(226, "SELECT / KEYS CHOOSE  PLAY START", 1, ARC_DIM, RGB(8, 10, 20));
        for (unsigned i = 0; i < GAMES; ++i) menu_card(i);
    } else if (menu_drawn != selected) {
        menu_card(menu_drawn);
        menu_card(selected);
    }
    menu_drawn = selected;
}
static ARC_SMALL void play(unsigned index)
{
    game = games[index];
    memset(&latch, 0, sizeof latch);
    dirty_count = 0;
    for (unsigned i = 0; i < game->sprite_count; ++i) game->sprites[i].on = 0;
    game->start();
    last_frame = fm1_millis();
    lights();
}
static ARC_SMALL void menu(void)
{
    sfx_run(1);
    game = NULL;
    menu_drawn = ~0U;
    menu_draw();
    lights();
}

void groove_screen_init(void)
{
    fm1_controls_init();
    for (unsigned key = 0; key < 41; ++key) fm1_led_set(key, 0);
    fm1_screen_init();
    prev_buttons = prev_keys = 0;
    menu();
}

void groove_screen_control(void)
{
    struct fm1_controls c;
    fm1_controls_read(&c);
    (void)groove_master_update(c.knob);
    uint32_t now = fm1_millis();
    uint32_t pressed = c.buttons & ~prev_buttons, down = c.keys & ~prev_keys;
    prev_buttons = c.buttons;
    prev_keys = c.keys;
    seed += now;
    int turn = c.encoders[0] + c.encoders[6];
    struct arc_pad held = {
        (c.buttons & BIT(OCT_DOWN)) || (c.keys & KEYS_LEFT), (c.buttons & BIT(OCT_UP)) || (c.keys & KEYS_RIGHT),
        (c.keys & KEYS_UP) != 0, (c.keys & KEYS_DOWN) != 0, (c.buttons & BIT(BTN_PLAY)) != 0, 0, 0, 0, 0, 0,
        (c.keys & BIT(3)) || (c.buttons & BIT(OCT_DOWN)), (c.keys & BIT(2)) || (c.buttons & BIT(OCT_UP)),
        (c.keys & BIT(22)) != 0, (c.keys & BIT(21)) != 0};
    latch.hit_left |= (pressed & BIT(OCT_DOWN)) || (down & KEYS_LEFT);
    latch.hit_right |= (pressed & BIT(OCT_UP)) || (down & KEYS_RIGHT);
    latch.hit_up |= (down & KEYS_UP) != 0 || turn < 0;
    latch.hit_down |= (down & KEYS_DOWN) != 0 || turn > 0;
    latch.hit_fire |= (pressed & BIT(BTN_PLAY)) != 0;
    if (!game) {
        if (latch.hit_up || latch.hit_left) selected = (selected + GAMES - 1) % GAMES;
        if (latch.hit_down || latch.hit_right) selected = (selected + 1) % GAMES;
        unsigned start = latch.hit_fire;
        memset(&latch, 0, sizeof latch);
        if (start) play(selected);
        else menu_draw();
    } else if (pressed & BIT(BTN_HOME)) {
        menu();
    } else if (now - last_frame >= ARC_FRAME_MS) {
        last_frame = now - last_frame > 3 * ARC_FRAME_MS ? now : last_frame + ARC_FRAME_MS;
        held.hit_left = latch.hit_left; held.hit_right = latch.hit_right;
        held.hit_up = latch.hit_up; held.hit_down = latch.hit_down; held.hit_fire = latch.hit_fire;
        memset(&latch, 0, sizeof latch);
        game->frame(&held);
        flush();
    }
    sfx_run(0);
}

/* The firmware packager requires these runtime entry points to be linked.
 * The synth UI used to reach them from its Bluetooth page; keep them here. */
#ifndef FM1_HOST_TEST
__attribute__((used)) static const void *const runtime_keep[] = {
    (const void *)fm1_ble_set_role, (const void *)fm1_ble_scan, (const void *)fm1_ble_connect,
    (const void *)fm1_ble_disconnect, (const void *)fm1_ble_get_status, (const void *)fm1_ble_get_device,
    (const void *)fm1_bluetooth_configure, (const void *)fm1_bluetooth_get_status,
    (const void *)groove_tuning_capture, (const void *)groove_tuning_apply, (const void *)groove_project_apply_edit};
#endif

/* The synth UI's tap-tempo and MIDI Machine Control hooks have no page here. */
void groove_screen_tap(uint32_t now) { (void)now; }
void groove_screen_mmc(unsigned command) { (void)command; }

#ifdef FM1_HOST_TEST
/* Browser simulator hooks of the synth UI: nothing to show in the arcade. */
static uint8_t web_blank[4096];
void groove_screen_snapshot(uint8_t state[8]) { memset(state, 0, 8); }
int groove_screen_open(unsigned target) { (void)target; return 0; }
int groove_screen_preset(unsigned slot) { (void)slot; return GROOVE_PROJECT_INVALID; }
unsigned groove_screen_preset_position(void) { return 0; }
const char *groove_screen_web_knobs(void) { return (const char *)web_blank; }
unsigned groove_screen_web_first(void) { return 0; }
int groove_screen_web_step(unsigned step, unsigned toggle) { (void)step; (void)toggle; return -1; }
const void *groove_screen_web_targets(void) { return web_blank; }
unsigned groove_screen_web_target_count(void) { return 0; }
unsigned groove_screen_web_context(void) { return 0; }
unsigned groove_screen_web_mask(void) { return 0; }
int groove_screen_web_adjust(unsigned context, unsigned action, unsigned index, unsigned owner, int delta)
{ (void)context; (void)action; (void)index; (void)owner; (void)delta; return -1; }
void groove_screen_web_fine(unsigned fine) { (void)fine; }
#endif
#endif
