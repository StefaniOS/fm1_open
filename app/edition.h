/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* FM-1 BRICK RACE edition. The stock application image leaves only a few
 * hundred bytes of program Flash, so device builds of this edition leave out
 * the 16 FACTORY demo projects (about 4 KB) to make room for the game. USER
 * projects work as before.
 *
 * FM1_LEAN_VOICES additionally drops the built-in 128-voice factory DX7 table
 * (10.5 KB): saved voice library groups are then used as before, and a group
 * that was never saved plays one fallback voice. The brick game is small
 * enough not to need it.
 *
 * Browser and host builds (FM1_HOST_TEST) keep everything. */
#ifndef FM1_EDITION_H
#define FM1_EDITION_H
#ifndef FM1_HOST_TEST
#define FM1_LEAN_PROJECTS 1
#endif
#endif
