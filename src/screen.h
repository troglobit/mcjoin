/*
 * Copyright (c) 2008-2025  Joachim Wiberg <troglobit()gmail!com>
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
*/

#ifndef MCJOIN_SCREEN_H_
#define MCJOIN_SCREEN_H_

#include "config.h"
#include "log.h"

#ifdef HAVE_TERMIOS_H
#include <termios.h>
#endif

/* Esc[2J                     - Clear screen */
#define cls()                 scr_puts("\e[2J")
/* Esc[?1049h                 - Switch to alternate screen */
#define altscreen()           scr_puts("\e[?1049h")
/* Esc[?1049l                 - Switch back to normal screen */
#define stdscreen()           scr_puts("\e[?1049l")
/* Esc[?25l (lower case L)    - Hide Cursor */
#define hidecursor()          scr_puts("\e[?25l")
/* Esc[?25h (lower case H)    - Show Cursor */
#define showcursor()          scr_puts("\e[?25h")

#ifdef HAVE_TERMIOS_H
/*
 * This flag is used on *BSD when calling tcsetattr() to prevent it
 * from changing speed, duplex, parity.  GNU says we should use the
 * CIGNORE flag to c_cflag, but that doesn't exist so ... we rely on
 * our initial tcgetattr() and prey that nothing changes on the TTY
 * before we exit and restore with tcsetattr()
 */
#ifndef TCSASOFT
#define TCSASOFT 0
#endif

int ttraw    (void);
int ttcooked (void);
int ttsize   (int *, int *);

#else
#define ttraw()     0
#define ttcooked()  0
#define ttsize(a,b) 0

#endif /* HAVE_TERMIOS_H */

extern int scr_dirty;

void scr_puts   (const char *str);
void scr_printf (const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void scr_row    (int row, const char *attr, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
void scr_flush  (void);

void progress(void);

#endif /* MCJOIN_SCREEN_H_ */
