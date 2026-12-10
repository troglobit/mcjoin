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

#include "config.h"

#define SYSLOG_NAMES
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#ifdef HAVE_UTILITY_H
#include <utility.h>		/* MIN() SYSV */
#else
#include <sys/param.h>		/* MIN() */
#endif

#include "log.h"
#include "mcjoin.h"
#include "screen.h"

char **log_buf;			/* Ring buffer of LOG_MAX entries of width length */

#ifdef SYSV			/* Only SVR4, the BSD's and Linux have it */
#define INTERNAL_INVPRI 0x00	/* Value to indicate no priority in f_pmask */
#define INTERNAL_NOPRI  0x10	/* the "no priority" priority */
				/* mark "facility" */
#define INTERNAL_ALLPRI 0xFF   /* Value to indicate all priorities in f_pmask */
#define INTERNAL_MARK   LOG_MAKEPRI(LOG_NFACILITIES, 0)

typedef struct _code {
	char	*c_name;
	int	 c_val;
} CODE;

CODE prioritynames[] = {
	{ "alert",	LOG_ALERT },
	{ "crit",	LOG_CRIT },
	{ "debug",	LOG_DEBUG },
	{ "emerg",	LOG_EMERG },
	{ "err",	LOG_ERR },
	{ "error",	LOG_ERR },		/* DEPRECATED */
	{ "info",	LOG_INFO },
	{ "none",	INTERNAL_NOPRI },	/* INTERNAL */
	{ "notice",	LOG_NOTICE },
	{ "panic",	LOG_EMERG },		/* DEPRECATED */
	{ "warn",	LOG_WARNING },		/* DEPRECATED */
	{ "warning",	LOG_WARNING },
	{ "*",		INTERNAL_ALLPRI },	/* INTERNAL */
	{ NULL,		-1 }
};
#endif /* SYSV */

static int log_pri   = LOG_NOTICE;
static int log_syslog = 0;
static int log_ui     = 0;
static int log_ui_pending = 0;
static int log_max    = 0;
static int log_width  = 0;
static int log_offset = 0;
static int log_opts   = LOG_NDELAY | LOG_PID;

#define LOG_ERRS 8
static char log_errs[LOG_ERRS][256];
static int  log_errnum;

int log_init(int fg, char *ident)
{
	if (fg) {
		int i;

		if (pres == 1)
			return 0;

		log_max = LOG_MAX;
		if (log_max < 100)
			log_max = 100;
		log_width = width;
		if (log_width < 256)
			log_width = 256;

		log_scroll(0);	/* reset to lwh */

		log_buf = calloc(log_max, sizeof(char *));
		if (!log_buf)
			return -1;

		for (i = 0; i < log_max; i++) {
			log_buf[i] = calloc(log_width, sizeof(char));
			if (!log_buf[i]) {
				while (i)
					free(log_buf[--i]);
				free(log_buf);
				return -1;
			}
		}

		log_ui_pending = 1;
		return 0;
	}

	log_syslog = 1;

	openlog(ident, log_opts, LOG_DAEMON);
	setlogmask(LOG_UPTO(log_pri));

	return 0;
}

int log_exit(void)
{
	if (!foreground) {
		int i;

		for (i = 0; i < log_max; i++)
			free(log_buf[i]);
		if (log_buf)
			free(log_buf);

		return 0;
	}

	closelog();

	return 0;
}

/*
 * When disabled, log to stdout/stderr instead of the log pane.  Errors
 * shown in the pane are lost with it, so replay them.  Before the pane
 * is first enabled it collects what it will show, see logit().
 */
void log_tui(int enable)
{
	int i;

	if (log_ui && !enable) {
		for (i = MAX(log_errnum - LOG_ERRS, 0); i < log_errnum; i++)
			fprintf(stderr, "%s\n", log_errs[i % LOG_ERRS]);
	}

	log_ui = enable && log_buf;
	log_ui_pending = 0;
}

int log_prio(int pri)
{
	log_pri = pri;

	return setlogmask(LOG_UPTO(log_pri));
}

int log_level(const char *level)
{
	int i;

	if (!level)
		return log_pri;

	for (i = 0; prioritynames[i].c_name; i++) {
		size_t len = MIN(strlen(prioritynames[i].c_name), strlen(level));

		if (strncasecmp(prioritynames[i].c_name, level, len))
			continue;

		log_prio(prioritynames[i].c_val);
		return 0;
	}

	if (!isdigit(level[0])) {
		errno = EINVAL;
		return -1;
	}

	errno = 0;
	i = strtol(level, NULL, 0);
	if (errno)
		return -1;

	log_prio(i);
	return 0;
}

/* scroll one page up/down or reset */
void log_scroll(int updown)
{
	const int lwh = height - LOG_ROW; /* log window height */
	const int bot = log_max - lwh;
	const int top = 0;

	/* reset */
	if (updown == 0) {
		log_offset = bot;
		return;
	}

	/* up/down, half-page increments */
	log_offset += updown * lwh / 2;

	if (log_offset < top)
		log_offset = top;
	if (log_offset > bot)
		log_offset = bot;

	scr_dirty = 1;
}

/* Returns first unused row */
int log_show(void)
{
	int y = LOG_ROW;
	int i;

	scr_row(LOGHEADING_ROW, "\e[7m", "%-24s  Log", "Time"); /* Thu Nov  5 09:08:59 2020 */

	for (i = log_offset; i < log_max; i++) {
		if (y >= height)
			break;

		if (strlen(log_buf[i]) < 2)
			continue;

		scr_row(y++, NULL, "%s", log_buf[i]);
	}

	return y;
}

int logit(int prio, char *fmt, ...)
{
	const char *snow;
	va_list ap;
	time_t now;
	int rc = 0;

	va_start(ap, fmt);
	if (log_syslog)
		vsyslog(prio, fmt, ap);
	else if (prio <= log_pri) {
		if (log_ui || log_ui_pending) {
			char buf[log_width];
			va_list aq;
			char *ptr;
			int i;

			for (i = 0; i < LOG_POS; i++)
				strlcpy(log_buf[i], log_buf[i + 1], log_width);

			now = time(NULL);
			snow = ctime(&now);

			va_copy(aq, ap);
			vsnprintf(buf, sizeof(buf), fmt, aq);
			va_end(aq);
			for (i = strlen(buf); i > 0 && isspace((int)buf[i - 1]); i--)
				buf[i - 1] = 0;
			for (ptr = buf; *ptr && isspace((int)*ptr); ptr++)
				;

			snprintf(log_buf[LOG_POS], log_width, "%24.24s  %s", snow, ptr);
			if (log_ui && prio <= LOG_ERR)
				strlcpy(log_errs[log_errnum++ % LOG_ERRS], log_buf[LOG_POS], sizeof(log_errs[0]));
			scr_dirty = 1;
		}

		/* No pane yet to show errors in, see issue #46 */
		if (!log_ui && (!log_ui_pending || prio <= LOG_ERR)) {
			FILE *fp = stdout;
			int sync = 0;

			if (prio <= LOG_ERR) {
				fp = stderr;
				sync = 1;
			}

			rc = vfprintf(fp, fmt, ap);
			if (sync)
				fflush(fp);
		}
	}
	va_end(ap);

	if (prio <= LOG_CRIT)
		exit(1);

	return rc;
}
