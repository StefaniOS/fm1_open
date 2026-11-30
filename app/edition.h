/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* FM-1 GP edition. The stock application image leaves only a few hundred
 * bytes of program Flash, and the game needs about 14 KB. Device builds of
 * this edition therefore leave out:
 *   - the built-in 128-voice factory DX7 table (10.5 KB). Voices saved in the
 *     independent voice library (groups A-D) are used as before; a group that
 *     was never saved plays the single fallback voice instead;
 *   - the 16 FACTORY demo projects (about 3.3 KB). USER projects still work.
 * Browser and host builds (FM1_HOST_TEST) keep both. */
#ifndef FM1_EDITION_H
#define FM1_EDITION_H
#ifndef FM1_HOST_TEST
#define FM1_LEAN_FACTORY 1
#endif
#endif
