/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* Headless host test for app/racer.c.
 * Build: tools/racer-host/run.sh
 * Runs the attract-mode race and a scripted player race, checks that every
 * car laps the circuit, and writes frames as PPM images. */
#include "../../app/racer.c"
#include <stdio.h>
#include <stdlib.h>

static uint32_t clock_ms;
static uint16_t screen[240 * 240];
static unsigned notes_on, notes_off;
uint32_t fm1_millis(void) { return clock_ms; }
int fm1_screen_pending(void) { return 0; }
int fm1_screen_submit(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t *pixels, size_t count)
{
    if (x + w > 240 || y + h > 240 || count < (size_t)w * h) return -1;
    for (unsigned r = 0; r < h; ++r) memcpy(screen + (y + r) * 240 + x, pixels + r * w, w * 2);
    return 0;
}
void fm1_led_set(unsigned key, int on) { (void)key; (void)on; }
int groove_midi_local(const uint8_t *m, size_t n)
{
    if (n == 3 && (m[0] & 0xf0) == 0x90) ++notes_on;
    if (n == 3 && (m[0] & 0xf0) == 0x80) ++notes_off;
    return 0;
}
static void save(const char *path)
{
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
/* A simple pilot for car 0: the same line-following used by the AI, mapped
 * onto the digital controls a person would press. */
static void pilot(void)
{
    float steer;
    unsigned gas, brake;
    ai_controls(&cars[0], 0.97f, &steer, &gas, &brake);
    input.buttons = 0;
    input.keys = 0;
    if (steer < -0.25f) input.buttons |= 1U << OCT_DOWN;
    if (steer > 0.25f) input.buttons |= 1U << OCT_UP;
    if (gas) input.keys |= 1U << 24;      /* F5 */
    if (brake) input.keys |= 1U << 19;    /* C5 */
}
int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : ".";
    char path[512];
    int failures = 0;
    clock_ms = 1000;
    racer_enter(0, 0);
    printf("track length %.0f px, %u trees\n", track_len, tree_count);
    run(500);
    snprintf(path, sizeof path, "%s/title.ppm", out); save(path);

    /* Attract mode: four AI cars for 75 seconds. */
    run(75000);
    for (unsigned i = 0; i < CARS; ++i) {
        float laps = cars[i].progress / track_len;
        printf("demo car %u: %.2f laps in 75 s\n", i, laps);
        if (laps < 2.0f) { printf("  FAIL: car %u is too slow or stuck\n", i); ++failures; }
    }

    /* Switch to car view (FX), then start a race and let the scripted pilot drive it. */
    input.buttons = 1U << BTN_FX; run(20); input.buttons = 0; run(100);
    if (!car_view) { printf("FAIL: FX did not switch to car view\n"); ++failures; }
    snprintf(path, sizeof path, "%s/title_car.ppm", out); save(path);
    input.buttons = 1U << BTN_PLAY; run(20); input.buttons = 0;
    run(1500);
    snprintf(path, sizeof path, "%s/countdown.ppm", out); save(path);
    run(1600);
    if (state != RACE) { printf("FAIL: race did not start (state %u)\n", state); ++failures; }
    unsigned frames = 0;
    while (state == RACE && clock_ms < 400000) {
        pilot();
        run(10);
        if (++frames == 900) { snprintf(path, sizeof path, "%s/race_car.ppm", out); save(path); }
        if (frames == 1400) { snprintf(path, sizeof path, "%s/race_car2.ppm", out); save(path); }
        if (frames == 2000) { input.buttons = 1U << BTN_FX; run(10); input.buttons = 0; }
        if (frames == 2600) { snprintf(path, sizeof path, "%s/race2.ppm", out); save(path); }
    }
    input.buttons = input.keys = 0;
    if (state != FINISHED) { printf("FAIL: player never finished\n"); ++failures; }
    printf("player finished P%u in %.1f s, best lap %.1f s\n", cars[0].place, player_time / 60.0, best_lap[0] / 60.0);
    run(2000);
    snprintf(path, sizeof path, "%s/finish.ppm", out); save(path);
    for (unsigned i = 1; i < CARS; ++i)
        printf("ai car %u: %.2f laps, finished %u place %u\n", i, cars[i].progress / track_len, cars[i].finished, cars[i].place);

    /* FX from the results screen: CAR, then VERTICAL (back to the title). */
    input.buttons = 1U << BTN_FX; run(20); input.buttons = 0; run(20);
    input.buttons = 1U << BTN_FX; run(20); input.buttons = 0; run(500);
    if (!vertical || state != TITLE) { printf("FAIL: FX did not reach the vertical course\n"); ++failures; }
    snprintf(path, sizeof path, "%s/title_vertical.ppm", out); save(path);
    run(30000);
    for (unsigned i = 0; i < CARS; ++i) {
        float laps = cars[i].progress / track_len;
        printf("vertical demo car %u: %.2f laps in 30 s\n", i, laps);
        if (laps < 1.0f) { printf("  FAIL: car %u is too slow or stuck\n", i); ++failures; }
    }
    input.buttons = 1U << BTN_PLAY; run(20); input.buttons = 0;
    run(1500);
    snprintf(path, sizeof path, "%s/vertical_countdown.ppm", out); save(path);
    run(1600);
    frames = 0;
    while (state == RACE && clock_ms < 900000) {
        pilot();
        run(10);
        if (++frames == 700) { snprintf(path, sizeof path, "%s/vertical_race.ppm", out); save(path); }
        if (frames == 1900) { snprintf(path, sizeof path, "%s/vertical_race2.ppm", out); save(path); }
    }
    input.buttons = input.keys = 0;
    if (state != FINISHED) { printf("FAIL: player never finished the vertical course\n"); ++failures; }
    printf("vertical: player P%u in %.1f s, best lap %.1f s\n", cars[0].place, player_time / 60.0, best_lap[1] / 60.0);

    /* HOME leaves and silences everything that was started. */
    input.buttons = 1U << BTN_HOME;
    if (racer_control(&input, clock_ms += 10) != 0 || racer_active()) { printf("FAIL: HOME did not exit\n"); ++failures; }
    printf("notes on %u / off %u\n", notes_on, notes_off);
    if (notes_off < notes_on) { printf("FAIL: hanging notes\n"); ++failures; }
    printf(failures ? "%d FAILURE(S)\n" : "OK\n", failures);
    return failures != 0;
}
