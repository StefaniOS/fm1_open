/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* FM-1 ARCADE: a small game kit and launcher that replaces the synth UI.
 *
 * Drawing model: a game describes its screen with a ground(x, y) function and
 * a short list of sprites. Nothing is drawn as a full frame: games mark the
 * rectangles that changed (arc_dirty / arc_move) and the kit recomposes just
 * those pixels and sends them to the LCD. That keeps motion smooth on the
 * FM1's SPI display. */
#ifndef FM1_ARCADE_H
#define FM1_ARCADE_H
#include <stdint.h>
#include "fm1.h"

/* Program Flash is tight, so most game code is optimised for size. */
#define ARC_SMALL __attribute__((minsize))
#define RGB(r, g, b) ((uint16_t)((((r) & 0xf8) << 8) | (((g) & 0xfc) << 3) | ((b) >> 3)))
#define ARC_CLEAR 0x0020U /* a sprite pixel that lets the ground show through */
enum { ARC_W = FM1_SCREEN_WIDTH, ARC_H = FM1_SCREEN_HEIGHT, ARC_FRAME_MS = 33, ARC_HUD = 24 };
enum { ARC_INK = RGB(236, 240, 246), ARC_DIM = RGB(120, 132, 150), ARC_PANEL = RGB(18, 22, 36),
       ARC_CYAN = RGB(64, 220, 255), ARC_AMBER = RGB(255, 180, 40), ARC_RED = RGB(255, 70, 80) };

/* Directions and fire: held now, and pressed since the previous frame. */
struct arc_pad {
    uint8_t left, right, up, down, fire;
    uint8_t hit_left, hit_right, hit_up, hit_down, hit_fire;
    /* Two-player split: player 1 = low key cross (G#3 up, G3 down) or
     * OCT- (up) / OCT+ (down); player 2 = high key cross (D#5 up, D5 down). */
    uint8_t up1, down1, up2, down2;
};
struct arc_sprite { int16_t x, y; uint8_t w, h, kind, on; };

struct arc_game {
    const char *name;
    uint16_t accent;
    void (*start)(void);                             /* new game: draw the whole screen */
    void (*frame)(const struct arc_pad *pad);        /* one 30 Hz step */
    uint16_t (*ground)(int x, int y);                /* background pixel */
    uint16_t (*pixel)(const struct arc_sprite *s, int x, int y); /* inside the sprite, or ARC_CLEAR */
    struct arc_sprite *sprites;                      /* drawn in order, last on top */
    unsigned sprite_count;
};
extern const struct arc_game race_game, snake_game, maze_game, pong_game, ice_game, jump_game;

/* Kit, for games running on the control task. */
void arc_dirty(int x, int y, int w, int h);          /* recompose this area */
void arc_move(struct arc_sprite *s, int x, int y);   /* move; marks old and new area */
void arc_show(struct arc_sprite *s, unsigned on);    /* show or hide; marks its area */
void arc_fill(int x, int y, int w, int h, uint16_t color);
void arc_text(int x, int y, const char *s, int scale, uint16_t fg, uint16_t bg);
int arc_text_width(const char *s, int scale);
void arc_center(int y, const char *s, int scale, uint16_t fg, uint16_t bg);
char *arc_number(char *out, unsigned value);         /* writes digits, returns out */
void arc_hud(const char *left, const char *right);   /* top bar text */
void arc_banner(const char *title, const char *line); /* centred box, e.g. GAME OVER */
void arc_beep(unsigned delay, unsigned note, unsigned length);
void arc_tune(unsigned a, unsigned b, unsigned c);
unsigned arc_random(unsigned n);
void arc_score(unsigned score);                      /* offers a score to the high-score table */
unsigned arc_best(void);
uint32_t arc_now(void);
#endif
