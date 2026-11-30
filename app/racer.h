/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* FM-1 GP: a top-down arcade racer that takes over the panel while active. */
#ifndef FM1_RACER_H
#define FM1_RACER_H
#include <stdint.h>
#include "fm1.h"

/* Nonzero while the game owns the screen and controls. */
int racer_active(void);
/* Start the game. midi_channel (0..15) plays the sound effects through the
 * instrument; buttons is the current button state so held keys are not
 * treated as fresh presses. */
void racer_enter(unsigned midi_channel, uint32_t buttons);
/* Control task: run one poll. Returns 1 while running, 0 once HOME exits. */
int racer_control(const struct fm1_controls *controls, uint32_t now);

#endif
