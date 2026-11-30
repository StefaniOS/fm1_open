/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* Headless host test for app/racer.c (BRICK RACE).
 * Build: tools/racer-host/run.sh
 * A dodging bot must score; an idle player must crash to GAME OVER; HOME must
 * exit without hanging notes. Frames are written as PPM images. */
#include "../../app/racer.c"
#include <stdio.h>
#include <stdlib.h>

static uint32_t clock_ms;
static uint16_t screen[240 * 240];
static unsigned notes_on, notes_off, blits;
uint32_t fm1_millis(void) { return clock_ms; }
void fm1_screen_fill(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t color)
{
    for (unsigned r = y; r < y + h && r < 240; ++r)
        for (unsigned c = x; c < x + w && c < 240; ++c) screen[r * 240 + c] = color;
}
int fm1_screen_blit(unsigned x, unsigned y, unsigned w, unsigned h, const uint16_t *pixels, size_t count)
{
    if (x + w > 240 || y + h > 240 || count < (size_t)w * h) return -1;
    for (unsigned r = 0; r < h; ++r) memcpy(screen + (y + r) * 240 + x, pixels + r * w, w * 2);
    ++blits;
    return 0;
}
void fm1_led_set(unsigned key, int on) { (void)key; (void)on; }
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
        uint16_t p = screen[i];
        unsigned char rgb[3] = {(unsigned char)((p >> 11) * 255 / 31), (unsigned char)(((p >> 5) & 63) * 255 / 63),
                                (unsigned char)((p & 31) * 255 / 31)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}
static struct fm1_controls input;
static void run(unsigned ms)
{
    for (unsigned t = 0; t < ms; t += 10) {
        clock_ms += 10;
        racer_control(&input, clock_ms);
    }
}
static void tap(uint32_t buttons) { input.buttons = buttons; run(20); input.buttons = 0; run(20); }
/* Bot: if a car is coming down our lane, move to the neighbouring lane with the most room. */
static void dodge(void)
{
    int room[LANES];
    for (int l = 0; l < LANES; ++l) {
        room[l] = 99;
        for (unsigned i = 0; i < ENEMIES; ++i)
            if (enemy_lane[i] == l && enemy_y[i] > -CAR_H && enemy_y[i] < ROWS && PLAYER_Y - enemy_y[i] < room[l])
                room[l] = PLAYER_Y - enemy_y[i];
    }
    if (room[lane] > 8) return;
    int best_lane = lane;
    for (int l = 0; l < LANES; ++l)
        if (room[l] > room[best_lane] && (l + 1 == lane || l == lane + 1)) best_lane = l;
    if (best_lane < lane) tap(1U << OCT_DOWN);
    else if (best_lane > lane) tap(1U << OCT_UP);
}
int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : ".";
    int failures = 0;
    clock_ms = 1000;
    racer_enter(0, 0);
    run(100);
    save(out, "title");
    if (state != TITLE) { printf("FAIL: not on the title screen\n"); ++failures; }

    tap(1U << BTN_PLAY);
    if (state != RUN) { printf("FAIL: PLAY did not start the game\n"); ++failures; }
    unsigned crashes = 0, was = RUN;
    for (unsigned t = 0; t < 120000 && state != OVER; t += 10) {
        if (state == RUN) dodge();
        run(10);
        if (state == CRASH && was != CRASH) ++crashes;
        was = state;
        if (t == 20000) save(out, "run");
    }
    printf("bot: score %u, level %u, lives %u, crashes %u after %.0f s, %u brick blits\n",
           score, level, lives, crashes, (clock_ms - 1000) / 1000.0, blits);
    if (score < 30) { printf("FAIL: bot scored too little\n"); ++failures; }

    /* An idle player keeps crashing until GAME OVER. */
    while (state != OVER && clock_ms < 900000) run(10);
    save(out, "over");
    if (state != OVER || lives) { printf("FAIL: no GAME OVER\n"); ++failures; }
    printf("high score kept: %u\n", best);
    run(1000);
    tap(1U << BTN_PLAY);
    if (state != RUN || score != 0 || lives != LIVES) { printf("FAIL: restart\n"); ++failures; }
    run(4000);
    save(out, "run2");

    input.buttons = 1U << BTN_HOME;
    if (racer_control(&input, clock_ms += 10) != 0 || racer_active()) { printf("FAIL: HOME did not exit\n"); ++failures; }
    printf("notes on %u / off %u\n", notes_on, notes_off);
    if (notes_off < notes_on) { printf("FAIL: hanging notes\n"); ++failures; }
    printf(failures ? "%d FAILURE(S)\n" : "OK\n", failures);
    return failures != 0;
}
