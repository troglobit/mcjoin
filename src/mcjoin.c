/* Join a multicast group and/or generate UDP test data
 *
 * Copyright (C) 2004       David Stevens <dlstevens()us!ibm!com>
 * Copyright (C) 2008-2026  Joachim Wiberg <troglobit()gmail!com>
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

#include <arpa/inet.h>		/* inet_pton() on Solaris */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <libgen.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <sys/resource.h>

#include "addr.h"
#include "inetaddr.h"
#include "log.h"
#include "mcjoin.h"
#include "screen.h"

/* Mode flags */
int help = 0;
int pres = 2;			/* 0: none, 1: old dots, 2-4: interactive views */
int join = 1;
int quiet = 0;
int json = 0;
int debug = 0;
int hastty = 1;
int duplicate = 0;		/* duplicate seqnos as sender, for testing */
int foreground = 1;

/* Global data */
int period = 100000;		/* 100 msec in micro seconds*/
int width = 80;
int height = 24;
size_t bytes = 100;
size_t count = 0;
int port = DEFAULT_PORT;
unsigned char ttl = 1;
char *ident = PACKAGE_NAME;
time_t start;

int need4 = 0;
int need6 = 0;

struct gr_list groups = TAILQ_HEAD_INITIALIZER(groups);
size_t group_num = 0;

inet_addr_t *exclude;		/* sources to block in (*,G) joins, see issue #31 */
size_t exclude_num;
int igmp_version;

char iface[IFNAMSIZ];

#define REFRESH_PERIOD 100000	/* max 10 fps */

static char hostinfo[160];
static int period_fixed;	/* -f given, don't follow the sender */
static int interval = 100;	/* msec per plotter cell */
static int group_top;		/* first group shown, see issue #39 */
static int group_focus;		/* toggled with Tab, see group_focused() */
static int tui;


/* Leave room for the legend, the status row, log heading and three log rows */
int group_rows(void)
{
	int rows = MAX(height - GROUP_ROW - 6, 1);

	return MIN((int)group_num, rows);
}

/* PgUp/PgDn scroll the groups, not the log */
static int group_focused(void)
{
	return group_focus && group_rows() < (int)group_num;
}

static void group_scroll(int updown)
{
	int rows = group_rows();

	group_top += updown * MAX(rows / 2, 1);
	if (group_top > (int)group_num - rows)
		group_top = group_num - rows;
	if (group_top < 0)
		group_top = 0;
}

int64_t msec(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);

	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void progress_show(int signo)
{
	struct gr *g;
	char act = 0;

	(void)signo;

	if (!hastty)
		return;

	TAILQ_FOREACH(g, &groups, entry) {
		if (g->status[STATUS_POS] != ' ')
			act = g->status[STATUS_POS];
	}

	if (act)
		progress();
}

static int pad(int len)
{
	return len > 0 ? len : 0;
}

static int sgwidth(void)
{
	struct gr *g;
	int wmax = 0;

	TAILQ_FOREACH(g, &groups, entry) {
		int w = strlen(g->name);

		if (w > wmax)
			wmax = w;
	}

	return wmax;
}

static char *bytef(uint64_t num)
{
	static char buf[32];
	int gb, mb, kb, b;

	gb  = num / (1024 * 1024 * 1024);
	num = num % (1024 * 1024 * 1024);
	mb  = num / (1024 * 1024);
	num = num % (1024 * 1024);
	kb  = num / (1024);
	b   = num % (1024);

	if (gb)
		snprintf(buf, sizeof(buf), "%d.%dG", gb, mb / 102);
	else if (mb)
		snprintf(buf, sizeof(buf), "%d.%dM", mb, kb / 102);
	else
		snprintf(buf, sizeof(buf), "%d.%dk", kb, b / 102);

	return buf;
}

static char *ratef(size_t bps)
{
	static char buf[32];
	const char *unit = "kMG";
	double rate = bps * 8 / 1000.0;

	while (rate >= 1000.0 && unit[1]) {
		rate /= 1000.0;
		unit++;
	}
	snprintf(buf, sizeof(buf), "%.1f%c", rate, *unit);

	return buf;
}

static const char *state_name[] = {
	[GR_WAIT]  = "wait",
	[GR_OK]    = "ok",
	[GR_STALL] = "stall",
	[GR_FAIL]  = "fail",
};

static const char *state_color[] = {
	[GR_WAIT]  = "33",
	[GR_OK]    = "32",
	[GR_STALL] = "1;31",
	[GR_FAIL]  = "1;31",
};

static double loss(const struct gr *g)
{
	size_t expected = g->count - g->dupes - g->invalid + g->lost;

	return expected ? 100.0 * g->lost / expected : 0.0;
}

static const char *lossf(const struct gr *g)
{
	static char buf[16];

	snprintf(buf, sizeof(buf), "%.1f%%", loss(g));

	return buf;
}

static const char *grratef(const struct gr *g)
{
	return ratef(g->rate);
}

static const char *grbytef(const struct gr *g)
{
	return bytef(g->bytes);
}

#define RX 1
#define TX 2
#define VIEW(pres) (1 << (pres))

/* Columns right of the plotter, a counter in struct gr unless fmt is set */
static const struct {
	const char  *name;
	int          width;
	int          views;
	int          modes;
	size_t       counter;
	const char *(*fmt)(const struct gr *g);
} cols[] = {
	{ "Invalid", 7, VIEW(4),           RX,      offsetof(struct gr, invalid), NULL    },
	{ "Delayed", 7, VIEW(4),           RX,      offsetof(struct gr, delayed), NULL    },
	{ "Reorder", 7, VIEW(4),           RX,      offsetof(struct gr, order),   NULL    },
	{ "Dupes",   5, VIEW(4),           RX,      offsetof(struct gr, dupes),   NULL    },
	{ "Lost",    6, VIEW(4),           RX,      offsetof(struct gr, lost),    NULL    },
	{ "Errors",  7, VIEW(4),           TX,      offsetof(struct gr, gaps),    NULL    },
	{ "Loss",    6, VIEW(2) | VIEW(4), RX,      0,                            lossf   },
	{ "Rate",    6, VIEW(3),           RX | TX, 0,                            grratef },
	{ "Bytes",   7, VIEW(3) | VIEW(4), RX | TX, 0,                            grbytef },
	{ "Packets", 8, ~0,                RX | TX, offsetof(struct gr, count),   NULL    },
};

/* Heading when g is NULL */
static char *columns(const struct gr *g)
{
	static char buf[128];
	size_t i, len = 0;

	buf[0] = 0;
	for (i = 0; i < NELEMS(cols) && len < sizeof(buf); i++) {
		char num[24];

		if (!(cols[i].views & VIEW(pres)) || !(cols[i].modes & (join ? RX : TX)))
			continue;

		snprintf(num, sizeof(num), "%zu", g ? *(size_t *)((char *)g + cols[i].counter) : 0);
		len += snprintf(&buf[len], sizeof(buf) - len, " %*s", cols[i].width,
				!g ? cols[i].name : cols[i].fmt ? cols[i].fmt(g) : num);
	}

	return buf;
}

static int has_plotter(void)
{
	return pres != 4;
}

static const char *legend(void)
{
	if (!has_plotter())
		return "";
	if (!join)
		return ". sent   E send failed";

	return ". received   _ late   : duplicate   < out of order   x lost   I invalid";
}

static void groups_show(void)
{
	static char mid[STATUS_HISTORY + 4];
	char heading[32];
	int sgmax = sgwidth() + 2;
	int rows = group_rows();
	int row = GROUP_ROW;
	struct gr *g;
	int plot, fill;
	int i = 0;

	/* source,group state [plotter] columns */
	fill = pad(width - sgmax - 5 - (int)strlen(columns(NULL)));
	plot = fill - 3;
	if (plot > STATUS_HISTORY - 1)
		plot = STATUS_HISTORY - 1;
	if (!has_plotter() || plot < 0)
		plot = 0;

	snprintf(heading, sizeof(heading), "  Plotter, %d ms/cell", interval);
	scr_row(HEADING_ROW, "\e[7m", "%-*s%-5s%-*.*s%s", sgmax, "Source,Group", "State",
		fill, fill, plot ? heading : "", columns(NULL));

	group_scroll(0);
	TAILQ_FOREACH(g, &groups, entry) {
		if (i++ < group_top)
			continue;
		if (row >= GROUP_ROW + rows)
			break;

		if (plot)
			snprintf(mid, sizeof(mid), " [%s]", &g->status[STATUS_HISTORY - 1 - plot]);
		scr_row(row++, NULL, "%-*s\e[%sm%-5s\e[0m%-*s%s", sgmax, g->name,
			state_color[g->state], state_name[g->state],
			fill, plot ? mid : "", columns(g));
	}

	scr_row(LEGEND_ROW, "\e[2m", "%s", legend());
	if (rows < (int)group_num)
		scr_row(LEGEND_ROW + 1, "\e[2m", "Groups %d-%d of %zu, PgUp/PgDn scroll the %s, Tab the %s",
			group_top + 1, group_top + rows, group_num,
			group_focused() ? "groups" : "log", group_focused() ? "log" : "groups");
	else
		scr_row(LEGEND_ROW + 1, NULL, "%s", "");
}

static char *uptime(time_t up)
{
	static char buf[42];
	time_t day, hour, min, sec;

	day = up / (24 * 60 * 60);
	up  = up % (24 * 60 * 60);

	hour = up / (60 * 60);
	up   = up % (60 * 60);

	min = up / 60;
	up  = up % 60;

	sec = up;

	if (day)
		snprintf(buf, sizeof(buf), "%ldd %02ldh %02ldm %02lds", day, hour, min, sec);
	else if (hour)
		snprintf(buf, sizeof(buf), "%ldh %02ldm %02lds", hour, min, sec);
	else if (min)
		snprintf(buf, sizeof(buf), "%ldm %02lds", min, sec);
	else if (sec)
		snprintf(buf, sizeof(buf), "%lds", sec);

	return buf;
}

static void show_stats(void)
{
	struct gr *g;
	size_t total_count = 0;
	int len = sgwidth();
	time_t now;

	TAILQ_FOREACH(g, &groups, entry) {
		PRINT("%-*s: invalid %-5zu delay %-5zu gaps %-5zu reorder %-5zu dupes %-5zu bytes %-13zu packets %-8zu",
		      len, g->name, g->invalid, g->delayed, g->gaps, g->order, g->dupes, g->bytes, g->count);
		total_count += g->count;
	}
	PRINT("\nTotal: %zu packets", total_count);

	now = time(NULL);
	PRINT("Uptime: %s", uptime(now - start));
}

/* Prints "key": "str", or null for an empty string */
static void json_str(int indent, const char *key, const char *str)
{
	printf("%*s\"%s\": ", indent, "", key);
	if (!str || !str[0]) {
		printf("null,\n");
		return;
	}

	putchar('"');
	for (; *str; str++) {
		if (*str == '"' || *str == '\\')
			putchar('\\');
		if ((unsigned char)*str < ' ')
			printf("\\u%04x", *str);
		else
			putchar(*str);
	}
	printf("\",\n");
}

static void show_json(void)
{
	size_t packets = 0, lost = 0;
	uint64_t total = 0;
	struct gr *g;

	printf("{\n"
	       "  \"version\": \"%s\",\n"
	       "  \"mode\": \"%s\",\n"
	       "  \"duration\": %ld,\n", PACKAGE_VERSION, join ? "receiver" : "sender",
	       (long)(time(NULL) - start));
	json_str(2, "interface", iface);
	printf("  \"groups\": [\n");

	TAILQ_FOREACH(g, &groups, entry) {
		printf("    {\n");
		json_str(6, "source", g->source);
		json_str(6, "group", g->group);
		if (join)
			json_str(6, "sender", g->sender);
		printf("      \"port\": %d,\n"
		       "      \"state\": \"%s\",\n"
		       "      \"packets\": %zu,\n"
		       "      \"bytes\": %llu,\n", ntohs(inet_addr_get_port(&g->grp)),
		       state_name[g->state], g->count, (unsigned long long)g->bytes);
		if (join)
			printf("      \"lost\": %zu,\n"
			       "      \"loss\": %.2f,\n"
			       "      \"gaps\": %zu,\n"
			       "      \"delayed\": %zu,\n"
			       "      \"reordered\": %zu,\n"
			       "      \"duplicates\": %zu,\n"
			       "      \"invalid\": %zu\n", g->lost, loss(g), g->gaps, g->delayed,
			       g->order, g->dupes, g->invalid);
		else
			printf("      \"errors\": %zu\n", g->gaps);
		printf("    }%s\n", TAILQ_NEXT(g, entry) ? "," : "");

		packets += g->count;
		total   += g->bytes;
		lost    += g->lost;
	}

	printf("  ],\n"
	       "  \"total\": { \"packets\": %zu, \"bytes\": %llu", packets, (unsigned long long)total);
	if (join)
		printf(", \"lost\": %zu", lost);
	printf(" }\n}\n");
}

/* Returns first unused row */
static int help_show(void)
{
	const char *support[] = {
		PACKAGE_BUGREPORT,
		"Copyright (c) 2008-2026 Joachim Wiberg",
		NULL
	};
	const char *keys[] = {
		"d - Toggle frame duplication    PgUp - Scroll log view up",
		"h - Toggle this help text       PgDn - Scroll log view down",
		"l - Toggle debug log          Ctrl-L - Refresh display",
		"q - Quit mcjoin               Ctrl-C - Quit mcjoin",
		"t - Toggle viewing modes         Tab - Scroll groups or log",
		NULL
	};
	const char *views[] = {
		"State    wait: joined, no data yet.  ok: receiving.  stall: data stopped",
		"Plotter  One cell per interval, newest to the right, see legend above",
		"Loss     Packets missing from the sequence, in percent of those sent",
		NULL
	};
	int i, row, w = 0;

	for (i = 0; keys[i]; i++) {
		int l;

		l = (int)strlen(keys[i]);
		if (l > w)
			w = l;
	}

	row = LOGHEADING_ROW;
	scr_row(row++, "\e[7m", "Help");
	scr_row(row++, NULL, "%s", "");
	for (i = 0; keys[i]; i++)
		scr_row(row++, NULL, "%*s%s", pad((width - w) / 2), "", keys[i]);

	if (join) {
		scr_row(row++, NULL, "%s", "");
		for (i = 0; views[i]; i++)
			scr_row(row++, NULL, "%*s%s", pad((width - (int)strlen(views[0])) / 2), "", views[i]);
	}

	scr_row(row++, "\e[4m", "%s", "");
	w = (int)(strlen(support[0]) + strlen(support[1]) + 3);
	if (w > width) {
		for (i = 0; support[i]; i++) {
			w = strlen(support[i]);
			scr_row(row++, NULL, "%*s%s", pad((width - w) / 2), "", support[i]);
		}
	} else
		scr_row(row++, NULL, "%*s%s | %s", pad((width - w) / 2), "", support[0], support[1]);

	return row;
}

static void header_show(void)
{
	const char *title = join ? "mcjoin :: receiving multicast" : "mcjoin :: sending multicast";
	const int howto = 22;	/* [Help | Toggle | Quit] */
	time_t now = time(NULL);
	int pos;

	pos = pad((width - (int)strlen(title)) / 2);
	scr_row(TITLE_ROW, NULL, "%*s\e[1m%s\e[0m%*s", pos, "", title,
		pad(width - pos - (int)strlen(title)), uptime(now - start));

	pos = pad((width - howto) / 2 - (int)strlen(hostinfo));
	scr_row(HOSTDATE_ROW, NULL, "%s%*s"
		"\e[2m[\e[0;1mH\e[0;2melp | \e[0;1mT\e[0;2moggle | \e[0;1mQ\e[0;2muit]\e[0m"
		"%*.24s", hostinfo, pos, "",
		pad(width - (int)strlen(hostinfo) - pos - howto), ctime(&now));
}

static void paint(void)
{
	int row;

	header_show();
	groups_show();

	row = help ? help_show() : log_show();
	while (row <= height)
		scr_row(row++, NULL, "%s", "");

	scr_flush();
}

static void sigwinch_cb(int signo, void *arg)
{
	(void)signo;
	(void)arg;

	ttsize(&width, &height);
	cls();
	scr_dirty = 1;
}

static void refresh_cb(int id, void *arg)
{
	(void)id;
	(void)arg;

	if (scr_dirty)
		paint();
}

static void clock_cb(int id, void *arg);

static void tui_exit(void)
{
	if (!tui)
		return;
	tui = 0;

	stdscreen();
	showcursor();
	scr_flush();
	ttcooked();
	log_tui(0);
}

static void tui_init(void)
{
	tui = 1;
	atexit(tui_exit);

	ttraw();
	altscreen();
	cls();
	hidecursor();
	log_tui(1);
	clock_cb(0, NULL);
	paint();
}

static void exit_loop(int signo, void *arg)
{
	(void)arg;
	DEBUG("\nWe got signal! (signo: %d)", signo);
	pev_exit(0);
}

static void deadline_cb(int id, void *arg)
{
	(void)id;
	(void)arg;

	DEBUG("\nDeadline reached, exiting.");
	pev_exit(count ? EXIT_SHORT : 0);
}

#define PG_UP 1
#define PG_DN 2

static int check_esc(int sd)
{
	int rc = -1;
	char ch;

	if (read(sd, &ch, sizeof(ch)) != 1 || ch != '[')
		return -1;

	if (read(sd, &ch, sizeof(ch)) != 1)
		return -1;

	if (ch == '5')
		rc = PG_UP;
	if (ch == '6')
		rc = PG_DN;

	if (read(sd, &ch, sizeof(ch)) != 1 || ch != '~')
		return -1;

	return rc;
}

static void key_cb(int sd, void *arg)
{
	static int log_pri = -1;
	char ch;

	(void)arg;

	if (read(sd, &ch, sizeof(ch)) != -1) {
		switch (ch) {
		case '\f':
			cls();
			break;

		case '\e':
			switch (check_esc(sd)) {
			case PG_UP:
				if (group_focused())
					group_scroll(-1);
				else
					log_scroll(-1);
				break;

			case PG_DN:
				if (group_focused())
					group_scroll(+1);
				else
					log_scroll(+1);
				break;

			default:
				/* unhandled esc sequence */
				break;
			}
			break;

		case '\t':
			group_focus ^= 1;
			break;

		case 'd':
			if (!join) {
				duplicate ^= 1;
				PRINT("%s (%d) seqno duplication.", duplicate ? "Enabling" : "Disabling", duplicate);
			}
			break;

		case 'h':
			help ^= 1;
			break;

		case 'l':
			if (log_pri == -1)
				log_pri = log_level(NULL);
			if (log_level(NULL) != LOG_DEBUG)
				log_prio(LOG_DEBUG);
			else
				log_prio(log_pri);
			break;

		case 'q':
			pev_exit(0);
			break;

		case 't':
			pres++;
			if (pres > 4)
				pres = 2;
			break;

		default:
			DEBUG("Got char 0x%02x", ch);
			break;
		}

		scr_dirty = 1;
	}
}

static void scroll_cb(int id, void *arg)
{
	int slowest = join ? receiver_poll() : 0;
	static int64_t next;
	int64_t now = msec();
	struct gr *g;
	int cell;

	(void)id;
	(void)arg;

	if (pres == 1)
		progress_show(0);
	else
		scr_dirty = 1;

	/* A cell shorter than the sender's interval shows gaps between packets */
	cell = period / 1000;
	if (!period_fixed && slowest > cell)
		cell = slowest;

	/* A packet arrived within the last period, aim for mid-cell */
	if (cell != interval) {
		interval = cell;
		next = now + cell / 2;
	}

	if (now + period / 2000 < next)
		return;
	next += interval;

	/* age all groups */
	TAILQ_FOREACH(g, &groups, entry) {
		memmove(g->status, &g->status[1], STATUS_HISTORY - 1);
		memmove(g->seqnos, &g->seqnos[1], (STATUS_HISTORY - 1) * sizeof(size_t));
		g->status[STATUS_POS] = ' ';
		g->seqnos[STATUS_POS] = 0;
	}
}

static void clock_cb(int id, void *arg)
{
	char buf[INET_ADDRSTR_LEN] = "0.0.0.0";
	inet_addr_t addr = { 0 };
	char hostname[80];

	(void)id;
	(void)arg;

	gethostname(hostname, sizeof(hostname));
	ifinfo(iface, &addr, AF_UNSPEC);
	inet_address(&addr, buf, sizeof(buf));

	snprintf(hostinfo, sizeof(hostinfo), "%s (%s@%s)", hostname, buf, iface);
	scr_dirty = 1;
}

static void rate_cb(int id, void *arg)
{
	int64_t freq = pev_timer_get(id);
	struct gr *g;

	freq /= 1000000;	/* /sec */
	(void)arg;

	TAILQ_FOREACH(g, &groups, entry) {
		g->rate = (g->bytes - g->obytes) / freq;
		g->obytes = g->bytes;
	}
}

static int usage(int code)
{
	if (!iface[0])
		ifdefault(iface, sizeof(iface));

	printf("Usage: %s [-dhjJoqsv] [-b BYTES] [-c COUNT] [-f MSEC] [-i IFACE] [-I VER]\n"
	       "              [-l LEVEL] [-p PORT] [-t TTL] [-w SEC] [-W SEC] [-x SOURCE]\n"
	       "              [[SOURCE,]GROUP0[:PORT] .. [SOURCE,]GROUPN[:PORT] |\n"
	       "               [SOURCE,]GROUP[:PORT]+NUM]\n"
	       "Options:\n"
	       "  -b BYTES    Payload in bytes over IP/UDP header (42 bytes), default: 100\n"
	       "  -c COUNT    Stop sending/receiving after COUNT number of packets (per group)\n"
	       "  -d          Run as daemon in background, output except progress to syslog\n"
	       "  -f MSEC     Send every MSEC milliseconds, default: %d.  As receiver,\n"
	       "              length of a plotter cell, default: the sender's interval\n"
	       "              when longer than %d\n"
	       "  -h          This help text\n"
	       "  -i IFACE    Interface to use for sending/receiving multicast, default: %s\n"
	       "  -I VER      Force IGMP version VER, 1-3, on IFACE while running.  For\n"
	       "              IPv6 groups, MLDv1 with 1 and 2, and MLDv2 with 3.  Linux\n"
	       "              only, requires root\n"
	       "  -j          Join groups, default unless acting as sender\n"
	       "  -J          Quiet, with statistics in JSON format on stdout at exit\n"
	       "  -l LEVEL    Set log level; none, notice*, debug\n"
	       "  -o          Old (plain/ordinary) output, no fancy progress bars\n"
	       "  -p PORT     UDP port number to send/listen to, also possible to define\n"
	       "              custom port per group (see above), default: %d\n"
	       "  -q          Quiet, no output except errors\n"
	       "  -s          Act as sender, sends packets to select groups, default: no\n"
	       "  -t TTL      TTL to use when sending multicast packets, default: 1\n"
	       "  -v          Display program version\n"
	       "  -w SEC      Initial wait before opening sockets\n"
	       "  -W SEC      Timeout, in seconds, before %s exits.  With -c the exit\n"
	       "              status is 2 if COUNT packets have not been seen by then\n"
	       "  -x SOURCE   Exclude SOURCE when joining groups without a source.  Give\n"
	       "              the option again for more sources\n"
	       "\n"
	       "Note: IPv6 addresses can be within actual [1:2:3:::1] or have to contain\n"
	       "      more than one ':' to be differentiated from a custom port number.\n"
	       "\n"
	       "Bug report address : %-40s\n", ident, period / 1000, period / 1000, iface,
	       DEFAULT_PORT, ident, PACKAGE_BUGREPORT);
#ifdef PACKAGE_URL
	printf("Project homepage   : %s\n", PACKAGE_URL);
#endif

	return code;
}

static int exclude_add(const char *arg)
{
	inet_addr_t *addr;
	void *ptr;

	addr = realloc(exclude, (exclude_num + 1) * sizeof(*addr));
	if (!addr)
		return -1;
	exclude = addr;

	addr = &exclude[exclude_num];
	memset(addr, 0, sizeof(*addr));
#ifdef AF_INET6
	if (inet_ip6(arg)) {
		addr->ss_family = AF_INET6;
		ptr = &((struct sockaddr_in6 *)addr)->sin6_addr;
	} else
#endif
	{
		addr->ss_family = AF_INET;
		ptr = &((struct sockaddr_in *)addr)->sin_addr;
	}

	if (inet_pton_port(addr->ss_family, arg, ptr, NULL, 0))
		return -1;

#ifdef HAVE_STRUCT_SOCKADDR_STORAGE_SS_LEN
	addr->ss_len = inet_addrlen(addr);
#endif
	exclude_num++;

	return 0;
}

static char *progname(char *arg0)
{
	char *nm;

	nm = strrchr(arg0, '/');
	if (nm)
		nm++;
	else
		nm = arg0;

	return nm;
}

int main(int argc, char *argv[])
{
	struct rlimit rlim;
	struct gr *g;
	int deadline = 0;
	int wait = 0;
	int i, c, rc;
	size_t ilen, len;

	ident = progname(argv[0]);
	while ((c = getopt(argc, argv, "b:c:df:hi:I:jJl:op:qst:vw:W:x:")) != EOF) {
		switch (c) {
		case 'b':
			bytes = (size_t)atoi(optarg);
			if (bytes > BUFSZ) {
				ERROR("Too long payload, max %d bytes", BUFSZ);
				return 1;
			}
			break;

		case 'c':
			count = (size_t)atoi(optarg);
			break;

		case 'd':
			foreground = 0;
			break;

		case 'f':
			period = atoi(optarg) * 1000;
			period_fixed = 1;
			break;

		case 'h':
			return usage(0);

		case 'i':
			ilen = strlen(optarg);
			if (ilen >= sizeof(iface)) {
				ERROR("Too long interface name, max %zd chars.", sizeof(iface) - 1);
				return 1;
			}
			strlcpy(iface, optarg, sizeof(iface));
			DEBUG("IFACE: %s", iface);
			break;

		case 'I':
			igmp_version = atoi(optarg);
			if (igmp_version < 1 || igmp_version > 3) {
				ERROR("Invalid IGMP version %s, must be 1, 2 or 3", optarg);
				return 1;
			}
			break;

		case 'j':
			join++;
			break;

		case 'l':
			if (log_level(optarg)) {
				ERROR("Invalid log level: %s", optarg);
				return 1;
			}
			break;

		case 'o':
			pres = 1;
			break;

		case 'p':
			port = inet_port(optarg);
			if (port < 0) {
				ERROR("Invalid port: %s", optarg);
				return 1;
			}
			break;

		case 'J':
			json = 1;
			/* fallthrough */
		case 'q':
			quiet = 1;
			log_prio(LOG_ERR);
			break;

		case 's':
			join = 0;
			break;

		case 't':
			ttl = atoi(optarg);
			break;

		case 'v':
			printf("%s\n", PACKAGE_VERSION);
			return 0;

		case 'w':
			wait = atoi(optarg);
			break;

		case 'W':
			deadline = atoi(optarg);
			break;

		case 'x':
			if (exclude_add(optarg)) {
				ERROR("Invalid source address: %s", optarg);
				return 1;
			}
			break;

		default:
			return usage(1);
		}
	}

	if (optind == argc) {
		g = calloc(1, sizeof(*g));
		if (!g)
			FATAL("failed allocating group: %s", strerror(errno));

		g->group = DEFAULT_GROUP;
		TAILQ_INSERT_TAIL(&groups, g, entry);
		group_num++;
	}

	if (igmp_version && !join) {
		ERROR("-I only applies when receiving");
		return 1;
	}

	if (quiet)
		pres = 0;

	if (!foreground) {
		if (daemonize())
			FATAL("Failed backgrounding: %s", strerror(errno));
		pres = 0;
	} else if (pres > 1) {
		if (isatty(STDOUT_FILENO)) {
			setvbuf(stdout, NULL, _IONBF, 0);
			ttsize(&width, &height);
		} else {
			hastty = 0;
			pres = 1;
		}
	}

	if (wait)
		sleep(wait);

	log_init(foreground, ident);

	if (!iface[0])
		ifdefault(iface, sizeof(iface));

	/*
	 * mcjoin group+num
	 * mcjoin group0 group1 group2
	 */
	for (i = optind; i < argc; i++) {
		char *pos, *group, *source = NULL;
		char buf[2 * INET_ADDRSTR_LEN + 11];
		int j, num = 1;

		strlcpy(buf, argv[i], sizeof(buf));
		pos = strchr(buf, '+');
		if (pos) {
			*pos = 0;
			num = atoi(&pos[1]);
		}
		group = buf;

		pos = strchr(group, ',');
		if (pos) {
			*pos++ = 0;
			source = strdup(group);
			group  = pos;
		}

		if (num < 1) {
			ERROR("Invalid number of groups given (%d).", num);
			return usage(1);
		}

		for (j = 0; j < num; j++) {
#ifdef AF_INET6
			struct sockaddr_in6 *sin6;
#endif
			struct sockaddr_in *sin;
			inet_addr_t addr;
			socklen_t len;
			uint32_t step;
			void *ptr;
			int family;

#ifdef AF_INET6
			if (inet_ip6(group)) {
				family = AF_INET6;
				sin6 = (struct sockaddr_in6 *)&addr;
				ptr = &sin6->sin6_addr;
			} else
#endif
			{
				family = AF_INET;
				sin = (struct sockaddr_in *)&addr;
				ptr = &sin->sin_addr;
			}

			DEBUG("Converting family %d group %s to ptr %p, num :%d ... ", family, group, ptr, num);
			if (inet_pton_port(family, group, ptr, NULL, 0)) {
				ERROR("%s is not a valid multicast group", group);
				return usage(1);
			}

			DEBUG("Adding (S,G) %s,%s to list ...", source ?: "*", group);
			g = calloc(1, sizeof(*g));
			if (!g)
				FATAL("failed allocating group: %s", strerror(errno));

			g->source = source;
			g->group = strdup(group);
			TAILQ_INSERT_TAIL(&groups, g, entry);
			group_num++;

			/* Next group ... */
#ifdef AF_INET6
			if (inet_ip6(group)) {
				memcpy(&step, &sin6->sin6_addr.s6_addr[12],
				       sizeof(step));
				step = htonl(ntohl(step) + 1);
				memcpy(&sin6->sin6_addr.s6_addr[12], &step,
				       sizeof(step));
				len = sizeof(*sin6);
			} else
#endif
			{
				step = ntohl(sin->sin_addr.s_addr);
				step++;
				sin->sin_addr.s_addr = htonl(step);
				len = sizeof(*sin);
			}

			inet_ntop(family, ptr, buf, len);
			group = buf;
		}
	}

	if (getrlimit(RLIMIT_NOFILE, &rlim)) {
		ERROR("Failed reading RLIMIT_NOFILE");
		return 1;
	}

	DEBUG("NOFILE: current %ld max %ld", rlim.rlim_cur, rlim.rlim_max);
	rlim.rlim_cur = group_num + 10; /* Need stdio + pollfd, etc. */
	if (setrlimit(RLIMIT_NOFILE, &rlim)) {
		ERROR("Failed setting RLIMIT_NOFILE soft limit to %d", rlim.rlim_cur);
		return 1;
	}
	DEBUG("NOFILE: set new current %ld max %ld", rlim.rlim_cur, rlim.rlim_max);

	TAILQ_FOREACH(g, &groups, entry) {
#ifdef AF_INET6
		if (inet_ip6(g->group)) {
			struct sockaddr_in6 *grp = (struct sockaddr_in6 *)&g->grp;
			struct sockaddr_in6 *src = (struct sockaddr_in6 *)&g->src;
			char buf[INET_ADDRSTR_LEN + 1] = {0};
			int t_port;

			inet_pton_port(AF_INET6, g->group, &grp->sin6_addr, &t_port, port);
			grp->sin6_family = AF_INET6;
			grp->sin6_port   = htons(t_port);

			if (g->source) {
				inet_pton_port(AF_INET6, g->source, &src->sin6_addr, &t_port, 0);
				src->sin6_family = AF_INET6;
				src->sin6_port   = htons(t_port);
			}

			DEBUG("IP6: <%s> grp: %s:%u", g->group, inet_ntop(AF_INET6, &grp->sin6_addr, buf, sizeof(buf)), ntohs(grp->sin6_port));
			DEBUG("IP6: <%s> src: %s:%u", g->source?g->source:"", inet_ntop(AF_INET6, &src->sin6_addr, buf, sizeof(buf)), ntohs(src->sin6_port));
			need6++;
		} else
#endif
		{
			struct sockaddr_in *grp = (struct sockaddr_in *)&g->grp;
			struct sockaddr_in *src = (struct sockaddr_in *)&g->src;
			char buf[INET_ADDRSTR_LEN + 1] = {0};
			int t_port;

			inet_pton_port(AF_INET, g->group, &grp->sin_addr, &t_port, port);
			grp->sin_family = AF_INET;
			grp->sin_port   = htons(t_port);

			if (g->source) {
				inet_pton_port(AF_INET, g->source, &src->sin_addr, &t_port, 0);
				src->sin_family = AF_INET;
				src->sin_port   = htons(t_port);
			}

			DEBUG("IP4: <%s> grp: %s:%u", g->group, inet_ntop(AF_INET, &grp->sin_addr, buf, sizeof(buf)), ntohs(grp->sin_port));
			DEBUG("IP4: <%s> src: %s:%u", g->source?g->source:"", inet_ntop(AF_INET, &src->sin_addr, buf, sizeof(buf)), ntohs(src->sin_port));
			need4++;
		}
#ifdef HAVE_STRUCT_SOCKADDR_STORAGE_SS_LEN
		g->grp.ss_len = inet_addrlen(&g->grp);
		if (g->source)
			g->src.ss_len = inet_addrlen(&g->src);
#endif

		len = strlen(g->source ?: "*") + strlen(g->group) + 2;
		g->name = malloc(len);
		if (!g->name)
			FATAL("failed allocating group: %s", strerror(errno));
		snprintf(g->name, len, "%s,%s", g->source ?: "*", g->group);

		memset(g->status, ' ', STATUS_HISTORY - 1);
	}

	pev_init();
	pev_sig_add(SIGINT,   exit_loop, NULL);
	pev_sig_add(SIGHUP,   exit_loop, NULL);
	pev_sig_add(SIGTERM,  exit_loop, NULL);
	pev_timer_add(0, period, scroll_cb, NULL);
	if (pres > 1) {
		int flags;

		pev_sig_add(SIGWINCH, sigwinch_cb, NULL);
		pev_timer_add(0, 1000000, clock_cb, NULL);
		pev_timer_add(0, REFRESH_PERIOD, refresh_cb, NULL);
		pev_timer_add(0, 5000000, rate_cb, NULL);

		flags = fcntl(STDIN_FILENO, F_GETFL);
		if (flags != -1)
			(void)fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
		pev_sock_add(STDIN_FILENO, key_cb, NULL);
	}
	if (deadline)
		pev_timer_add(0, (int64_t)deadline * 1000000, deadline_cb, NULL);

	if (!join) {
		if ((rc = sender_init())) {
			printf("Failed initializing sender, return code %d, aborting.\n", rc);
			return 1;
		}
	} else {
		if ((rc = receiver_init())) {
			printf("Failed initializing receiver, return code %d, aborting.\n", rc);
			return 1;
		}
	}

	start = time(NULL);

	if (foreground && pres > 1)
		tui_init();

	rc = pev_run();
	tui_exit();

	if (rc == 0 || rc == EXIT_SHORT) {
		DEBUG("Leaving main loop");
		if (json)
			show_json();
		else if (!quiet)
			show_stats();
	}

	if (foreground && pres == 1)
		puts("");

	return rc;
}

/**
 * Local Variables:
 *  indent-tabs-mode: t
 *  c-file-style: "linux"
 * End:
 */
