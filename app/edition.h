/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* Build edition switches.
 *
 * FM1_ARCADE: the FM1 boots into the FM-1 ARCADE game menu (app/arcade.c and
 * app/game_*.c) instead of the synth UI (app/screen.c). The sound engine still
 * runs and plays the games' effects. Remove the define to build the synth.
 *
 * FM1_LEAN_PROJECTS: device builds leave out the 16 FACTORY demo projects
 * (about 4 KB of program Flash); the arcade never loads them.
 *
 * FM1_LEAN_VOICES (not set): would also drop the 10.5 KB factory DX7 table;
 * saved voice library groups are then used, and unsaved groups play one
 * fallback voice.
 *
 * Browser and host builds (FM1_HOST_TEST) keep the factory data. */
#ifndef FM1_EDITION_H
#define FM1_EDITION_H
#define FM1_ARCADE 1
#ifndef FM1_HOST_TEST
#define FM1_LEAN_PROJECTS 1
#endif
#endif
