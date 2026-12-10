/*
 * Copyright (c) 2008-2026  Joachim Wiberg <troglobit()gmail!com>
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

#include "screen.h"

#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/ioctl.h>

/* Synchronized output, DEC private mode 2026, ignored if unsupported */
#define SYNC_BEGIN "\e[?2026h"
#define SYNC_END   "\e[?2026l"

int scr_dirty;

static char  *scr_buf;
static size_t scr_len;
static size_t scr_size;

static int scr_grow(size_t len)
{
	size_t size = scr_size ? scr_size : 4096;
	char *buf;

	len += sizeof(SYNC_BEGIN);
	while (size < scr_len + len + 1)
		size *= 2;

	if (size != scr_size) {
		buf = realloc(scr_buf, size);
		if (!buf)
			return -1;

		scr_buf  = buf;
		scr_size = size;
	}

	if (!scr_len) {
		strcpy(scr_buf, SYNC_BEGIN);
		scr_len = strlen(SYNC_BEGIN);
	}

	return 0;
}

void scr_puts(const char *str)
{
	size_t len = strlen(str);

	if (scr_grow(len))
		return;

	memcpy(&scr_buf[scr_len], str, len + 1);
	scr_len += len;
}

void scr_printf(const char *fmt, ...)
{
	char buf[128];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);

	scr_puts(buf);
}

/*
 * Full-width row, clipped and padded rather than erased so nothing
 * blinks.  SGR escape sequences in the text take up no columns.
 */
void scr_row(int row, const char *attr, const char *fmt, ...)
{
	char line[2048];
	const char *ptr;
	va_list ap;
	int col = 0;
	char *out;

	if (row < 1 || row > height)
		return;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);

	scr_printf("\e[%d;1H%s", row, attr ? attr : "");
	if (scr_grow(strlen(line) + width))
		return;

	out = &scr_buf[scr_len];
	for (ptr = line; *ptr; ptr++) {
		if (*ptr == '\e') {
			while (*ptr && *ptr != 'm')
				*out++ = *ptr++;
			if (!*ptr)
				break;
		} else if (col++ >= width)
			continue;

		*out++ = *ptr;
	}
	while (col++ < width)
		*out++ = ' ';
	scr_len = out - scr_buf;

	scr_puts("\e[0m");
}

static void scr_write(const char *buf, size_t len)
{
	while (len > 0) {
		struct pollfd pfd = { STDERR_FILENO, POLLOUT, 0 };
		ssize_t num;

		num = write(STDERR_FILENO, buf, len);
		if (num > 0) {
			buf += num;
			len -= num;
			continue;
		}

		if (errno == EINTR)
			continue;
		/* stdin is non-blocking and may share its tty with stderr */
		if (errno != EAGAIN || poll(&pfd, 1, 100) <= 0)
			break;
	}
}

void scr_flush(void)
{
	scr_dirty = 0;
	if (!scr_len)
		return;

	scr_puts(SYNC_END);
	scr_write(scr_buf, scr_len);
	scr_len = 0;
}

#ifdef HAVE_TERMIOS_H
static struct	termios	oldtty;			/* POSIX tty settings. */
static struct	termios	newtty;

/*
 * This function sets the terminal to RAW mode, as defined for the current
 * shell.  This is called both by ttopen() above and by spawncli() to
 * get the current terminal settings and then change them to what
 * mg expects.	Thus, tty changes done while spawncli() is in effect
 * will be reflected in mg.
 */
int ttraw(void)
{
	if (tcgetattr(0, &oldtty) == -1) {
		printf("can't get terminal attributes\n");
		return 1;
	}
	(void)memcpy(&newtty, &oldtty, sizeof(newtty));
	/* Set terminal to 'raw' mode and ignore a 'break' */
	newtty.c_cc[VMIN] = 1;
	newtty.c_cc[VTIME] = 0;
	newtty.c_iflag |= IGNBRK;
	newtty.c_iflag &= ~(BRKINT | PARMRK | INLCR | IGNCR | ICRNL | IXON);
	newtty.c_oflag &= ~OPOST;
	newtty.c_lflag &= ~(ECHO | ECHONL | ICANON | IEXTEN);

	if (tcsetattr(0, TCSASOFT | TCSADRAIN, &newtty) == -1) {
		printf("can't tcsetattr\n");
		return 1;
	}

	return 0;
}

/*
 * This function restores all terminal settings to their default values,
 * in anticipation of exiting or suspending the editor.
 */
int ttcooked(void)
{
	if (tcsetattr(0, TCSASOFT | TCSADRAIN, &oldtty) == -1) {
		printf("can't tcsetattr\n");
		return 1;
	}
	return 0;
}

int ttsize(int *cols, int *rows)
{
	struct pollfd fd = { STDIN_FILENO, POLLIN, 0 };
	struct termios tc, saved;
	int rc;

#ifdef TIOCGWINSZ
	struct winsize ws;

	/* Serial consoles report 0x0, fall back to probing */
	if (!ioctl(STDERR_FILENO, TIOCGWINSZ, &ws) && ws.ws_col && ws.ws_row) {
		if (rows)
			*rows = ws.ws_row;
		if (cols)
			*cols = ws.ws_col;

		return 0;
	}
#endif

	/* disable output while probing terminal size */
	rc = tcgetattr(STDERR_FILENO, &tc);
	if (!rc) {
		saved = tc;
		tc.c_cflag |= (CLOCAL | CREAD);
		tc.c_lflag &= ~(ICANON | ECHO | ECHOE | ISIG);
		tcsetattr(STDERR_FILENO, TCSANOW, &tc);
	}

	fprintf(stderr, "\e7\e[r\e[999;999H\e[6n");
	if (poll(&fd, 1, 300) > 0) {
		int row, col;

		if (scanf("\e[%d;%dR", &row, &col) == 2) {
			if (rows)
				*rows = row;
			if (cols)
				*cols = col;
		}
	}

	fprintf(stderr, "\e8");
	if (!rc)
		tcsetattr(STDERR_FILENO, TCSANOW, &saved);

	return rc;
}
#endif /* HAVE_TERMIOS_H */

void progress(void)
{
	const char *style = ".oOOo.";
	static unsigned int i = 0;
	size_t num = 6;

	if (!(i % num))
		printf(".");

	putchar(style[i++ % num]);
	putchar('\b');

	fflush(stdout);
}
