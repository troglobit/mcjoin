/* Join multicast group(s) and display receive progress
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

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

#include "mcjoin.h"

static int alloc_socket(inet_addr_t group)
{
	inet_addr_t ina = { 0 };
	int sd, val, proto;
	int port;

	ina = group;
	port = inet_addr_get_port(&group);

#ifdef AF_INET6
	if (group.ss_family == AF_INET6)
		proto = IPPROTO_IPV6;
	else
#endif
		proto = IPPROTO_IP;

	sd = socket(group.ss_family, SOCK_DGRAM, IPPROTO_UDP);
	if (sd < 0) {
		ERROR("Failed opening socket(): %s", strerror(errno));
		return -1;
	}

	val = 1;
#ifdef SO_REUSEPORT
	if (setsockopt(sd, SOL_SOCKET, SO_REUSEPORT, &val, sizeof(val)))
		ERROR("Failed enabling SO_REUSEPORT: %s", strerror(errno));
#endif
	if (setsockopt(sd, SOL_SOCKET, SO_REUSEADDR, &val, sizeof(val)))
		ERROR("Failed enabling SO_REUSEADDR: %s", strerror(errno));

#ifdef AF_INET6
	if (proto == IPPROTO_IPV6) {
		if (setsockopt(sd, IPPROTO_IPV6, IPV6_RECVPKTINFO, &val, sizeof(val)))
			ERROR("Failed enabling IPV6_RECVPKTINFO: %s", strerror(errno));
#ifdef IPV6_MULTICAST_ALL
		val = 0;
		if (setsockopt(sd, proto, IPV6_MULTICAST_ALL, &val, sizeof(val)))
			ERROR("Failed disabling IPV6_MULTICAST_ALL: %s", strerror(errno));
#endif
	}
#endif
	else {
		val = 1;
#if defined(IP_PKTINFO) || !defined(IP_RECVDSTADDR)
		if (setsockopt(sd, SOL_IP, IP_PKTINFO, &val, sizeof(val)))
			ERROR("Failed enabling IP_PKTINFO: %s", strerror(errno));
#elif defined(IP_RECVDSTADDR)
		if (setsockopt(sd, proto, IP_RECVDSTADDR, &val, sizeof(val)))
			ERROR("Failed enabling IP_RECVDSTADDR: %s", strerror(errno));
#endif
#ifdef IP_MULTICAST_ALL
		val = 0;
		if (setsockopt(sd, proto, IP_MULTICAST_ALL, &val, sizeof(val)))
			ERROR("Failed disabling IP_MULTICAST_ALL: %s", strerror(errno));
#endif
	}

	if (bind(sd, (struct sockaddr *)&ina, inet_addrlen(&ina))) {
		switch (errno) {
		case EPERM:
		case EACCES:
			if (ntohs(port) < 1024)
				FATAL("Not root, or no capabilities, binding to privileged port %d.", ntohs(port));
			/* fallthrough */
		default:
			ERROR("Failed binding to socket: %s", strerror(errno));
			break;
		}
		close(sd);
		return -1;
	}

	return sd;
}

/* An any-source join less the sources given with -x, EXCLUDE mode in RFC3376 */
static int block_sources(int sd, int proto, int ifindex, struct gr *sg)
{
	char src[INET_ADDRSTR_LEN];
	size_t i;

	for (i = 0; i < exclude_num; i++) {
		struct group_source_req gsr = { 0 };

		if (exclude[i].ss_family != sg->grp.ss_family)
			continue;

		gsr.gsr_interface = ifindex;
		gsr.gsr_group     = sg->grp;
		gsr.gsr_source    = exclude[i];

		inet_address(&exclude[i], src, sizeof(src));
		if (setsockopt(sd, proto, MCAST_BLOCK_SOURCE, &gsr, sizeof(gsr))) {
			ERROR("Failed excluding source %s from group %s: %s", src, sg->group,
			      strerror(errno));
			return 1;
		}
		PRINT("Excluding source %s from (%s)", src, sg->name);
	}

	return 0;
}

static int join_group(struct gr *sg)
{
	char src[INET_ADDRSTR_LEN] = "*";
	char grp[INET_ADDRSTR_LEN] = "";
	struct group_source_req gsr;
	struct group_req gr;
	int sd, op, proto;
	int ifindex;
	size_t len;
	void *arg;

	ifindex = if_nametoindex(iface);
	if (!ifindex) {
		ERROR("invalid interface: %s", *iface ? iface : "(nil)");
		return 1;
	}
	DEBUG("Added iface %s, ifindex %d", iface, ifindex);

	sd = alloc_socket(sg->grp);
	if (sd < 0) {
		DEBUG("Failed allocating socket.");
		return 1;
	}

#ifdef AF_INET6
	if (sg->grp.ss_family == AF_INET6)
		proto = IPPROTO_IPV6;
	else
#endif
		proto = IPPROTO_IP;

	if (sg->source) {
		gsr.gsr_interface  = ifindex;
		gsr.gsr_source     = sg->src;
		gsr.gsr_group      = sg->grp;
		op                 = MCAST_JOIN_SOURCE_GROUP;
		arg                = &gsr;
		len                = sizeof(gsr);
	} else {
		gr.gr_interface    = ifindex;
		gr.gr_group        = sg->grp;
		op                 = MCAST_JOIN_GROUP;
		arg                = &gr;
		len                = sizeof(gr);
	}

	if (sg->source)
		inet_address(&sg->src, src, sizeof(src));
	inet_address(&sg->grp, grp, sizeof(grp));
	PRINT("Joining (%s,%s) on %s, ifindex: %d, sd: %d", src, grp, iface, ifindex, sd);

	if (setsockopt(sd, proto, op, arg, len)) {
		ERROR("Failed joining group (%s,%s) on sd %d ... %d: %s",
		      src, grp, sd, errno, strerror(errno));
		goto error;
	}
	if (!sg->source && block_sources(sd, proto, ifindex, sg))
		goto error;
	sg->sd = sd;

	return 0;

error:
	close(sd);
	return 1;
}

struct in_addr *find_dstaddr(struct msghdr *msgh)
{
	struct cmsghdr *cmsg;

	for (cmsg = CMSG_FIRSTHDR(msgh); cmsg; cmsg = CMSG_NXTHDR(msgh, cmsg)) {
#if defined(IP_PKTINFO) || !defined(IP_RECVDSTADDR)
		if (cmsg->cmsg_level == SOL_IP &&
		    cmsg->cmsg_type == IP_PKTINFO)
			return &((struct in_pktinfo *)CMSG_DATA(cmsg))->ipi_addr;
#elif defined(IP_RECVDSTADDR)
		if (cmsg->cmsg_level == IPPROTO_IP &&
		    cmsg->cmsg_type == IP_RECVDSTADDR)
			return (struct in_addr *)CMSG_DATA(cmsg);
#endif
	}

	return NULL;
}

struct in6_addr *find_dstaddr6(struct msghdr *msgh)
{
	struct cmsghdr *cmsg;

	for (cmsg = CMSG_FIRSTHDR(msgh); cmsg; cmsg = CMSG_NXTHDR(msgh, cmsg)) {
#if defined(IPV6_PKTINFO)
		if (cmsg->cmsg_level == IPPROTO_IPV6 &&
		    cmsg->cmsg_type == IPV6_PKTINFO)
			return &((struct in6_pktinfo *)CMSG_DATA(cmsg))->ipi6_addr;
#endif
	}

	return NULL;
}

/* Returns msec since the previous packet, 0 for the first */
static int64_t stream_up(struct gr *g, inet_addr_t *src)
{
	char sender[INET_ADDRSTR_LEN];
	int64_t now = msec();
	int64_t since = g->last ? now - g->last : 0;

	inet_address(src, sender, sizeof(sender));
	if (strcmp(sender, g->sender)) {
		/* Two senders to one group take turns, don't flood the log */
		if (!g->sender[0])
			PRINT("(%s) receiving from %s", g->name, sender);
		else if (now - g->changed > 1000) {
			PRINT("(%s) sender changed from %s to %s", g->name, g->sender, sender);
			g->changed = now;
		}
		strlcpy(g->sender, sender, sizeof(g->sender));
	}

	if (g->state == GR_STALL)
		PRINT("(%s) resumed after %lld sec", g->name, (long long)since / 1000);

	g->state = GR_OK;
	g->last  = now;

	return since;
}

/*
 * A stream has stalled when three packets in a row are overdue.
 * Returns the longest interval, in msec, of the senders heard so far.
 */
int receiver_poll(void)
{
	int64_t now = msec();
	int slowest = 0;
	struct gr *g;

	TAILQ_FOREACH(g, &groups, entry) {
		int interval = g->freq ? g->freq : period / 1000;

		slowest = MAX(slowest, g->freq);
		if (g->state != GR_OK || now - g->last < MAX(3 * interval, 1000))
			continue;

		g->state = GR_STALL;
		PRINT("(%s) stalled, nothing from %s", g->name, g->sender);
	}

	return slowest;
}

/* Several packets may share a plotter cell, show the worst, see mcjoin(1) */
static void mark(struct gr *g, char ch)
{
	const char *worst = " ._:<xI";
	char *cell = &g->status[STATUS_POS];

	if (strchr(worst, ch) > strchr(worst, *cell))
		*cell = ch;
}

static int isdup(const struct gr *g, size_t seq)
{
	size_t i;

	for (i = 0; i <= STATUS_POS; i++) {
		if (g->seqnos[i] == 0)
			continue;

		if (g->seqnos[i] == seq)
			return 1;
	}

	return 0;
}

/*
 * rcvmsg() wrapper which uses out-of-band info to verify expected
 * destination address (multicast group)
 */
static ssize_t recv_mcast(int sd, struct gr *g)
{
	struct sockaddr_storage src;
	char addr[INET6_ADDRSTRLEN];
	struct in_addr *dstaddr;
	struct iovec iov[1];
	struct msghdr msgh;
	char cmbuf[0x100];
	char buf[BUFSZ];
	const char *dst;
	const char *ptr;
	size_t seq = 0;
	ssize_t bytes;
	int pid = 0;
	int grp_eq = 0;
	int64_t since;

	iov[0].iov_base = buf;
	iov[0].iov_len  = sizeof(buf);

	memset(&msgh, 0, sizeof(msgh));
	msgh.msg_name       = &src;
	msgh.msg_namelen    = sizeof(src);
	msgh.msg_iov        = iov;
	msgh.msg_iovlen     = NELEMS(iov);
	msgh.msg_control    = cmbuf;
	msgh.msg_controllen = sizeof(cmbuf);

	bytes = recvmsg(sd, &msgh, MSG_DONTWAIT);
	if (bytes < 0)
		return -1;

	dstaddr = find_dstaddr(&msgh);
	if (dstaddr) {
		struct sockaddr_in *grp = (struct sockaddr_in *)&g->grp;
		dst = inet_ntop(AF_INET, dstaddr, addr, sizeof(addr));
		grp_eq = !memcmp(&dstaddr->s_addr, &grp->sin_addr.s_addr,
		                 sizeof(dstaddr->s_addr));
	} else {
#ifdef AF_INET6
		struct in6_addr *dstaddr6;
		struct sockaddr_in6 *grp = (struct sockaddr_in6 *)&g->grp;

		dstaddr6 = find_dstaddr6(&msgh);
		if (!dstaddr6)
			return -1;

		dst = inet_ntop(AF_INET6, dstaddr6, addr, sizeof(addr));
		grp_eq = !memcmp(&dstaddr6->s6_addr, &grp->sin6_addr.s6_addr,
		                 sizeof(dstaddr6->s6_addr));
#else
		return -1;
#endif
	}

	if (!grp_eq) {
		ERROR("Packet for group %s received on wrong socket, expected group %s.",
		      dst, g->group);
		return -1;
	}

	since = stream_up(g, (inet_addr_t *)&src);

	buf[bytes] = 0;
	ptr = strstr(buf, MAGIC_KEY);
	if (ptr)
		pid = atoi(ptr + strlen(MAGIC_KEY));
	ptr = strstr(buf, SEQ_KEY);
	if (!ptr) {
		g->invalid++;
		mark(g, 'I');
		g->count++;
		return -1;
	}
	seq = atoi(ptr + strlen(SEQ_KEY));
	if (!g->freq || seq == 0) {
		ptr = strstr(buf, FREQ_KEY);
		if (ptr)
			g->freq = atoi(ptr + strlen(FREQ_KEY));
	}

	DEBUG("Count %5zu, our PID %d, sender PID %d, group %s, exp. seq: %zu, recv. seq: %zu, msg: %s",
	      g->count, getpid(), pid, g->group, g->seq, seq, buf);

	if (g->seq > 0 && g->seq != seq) {
		if (seq == 0) {
			size_t i;

			/* sender restarted, clear history to prevent false dup counts */
			for (i = 0; i < STATUS_POS; i++)
				g->seqnos[i] = 0;
			PRINT("(%s) sender restarted", g->name);

			g->gaps++;
			mark(g, '.');
		} else {
			if (isdup(g, seq)) {
				g->dupes++;
				mark(g, ':');
			} else if (seq < g->seq) {
				g->order++;
				if (g->lost > 0)
					g->lost--;
				mark(g, '<');
			} else { /* seq > g->seq */
				g->gaps++;
				g->lost += seq - g->seq;
				mark(g, 'x');
			}
		}
	} else {
		/* Late when more than half an interval overdue, allow for jitter */
		if (g->freq && since > g->freq + MAX(g->freq / 2, 10)) {
			mark(g, '_');
			g->delayed++;
		} else
			mark(g, '.');
	}

	g->seqnos[STATUS_POS] = seq;
	g->seq = seq + 1; /* Next expected sequence number */
	g->bytes += bytes;
	g->count++;

	return 0;
}

static void receive_cb(int sd, void *arg)
{
	static size_t done;
	struct gr *g = arg;
	size_t before = g->count;

	recv_mcast(sd, g);

	/* Done when the last group reaches -c COUNT */
	if (count > 0 && before < count && g->count >= count && ++done == group_num)
		pev_exit(0);
}

static const char *force_path[] = {
	"/proc/sys/net/ipv4/conf/%s/force_igmp_version",
	"/proc/sys/net/ipv6/conf/%s/force_mld_version",
};
static int force_old[] = { -1, -1 };

static int force_set(int proto, int val, int *old)
{
	char path[128];
	FILE *fp;

	snprintf(path, sizeof(path), force_path[proto], iface);
	fp = fopen(path, "r+");
	if (!fp)
		return -1;

	if (old && fscanf(fp, "%d", old) != 1) {
		fclose(fp);
		errno = EIO;
		return -1;
	}
	rewind(fp);
	fprintf(fp, "%d\n", val);

	return fclose(fp);
}

/* Leave the groups first, for the leave to use the forced version */
static void force_restore(void)
{
	struct gr *g;
	int proto;

	TAILQ_FOREACH(g, &groups, entry) {
		if (g->sd > 0)
			close(g->sd);
	}

	for (proto = 0; proto < 2; proto++) {
		if (force_old[proto] != -1)
			force_set(proto, force_old[proto], NULL);
	}
}

static int force_version(int proto, int val)
{
	const char *name = proto ? "MLD" : "IGMP";
	int old;

	if (force_set(proto, val, &old)) {
		ERROR("Failed forcing %sv%d on %s, -I requires root and Linux: %s",
		      name, val, iface, strerror(errno));
		return 1;
	}
	force_old[proto] = old;
	PRINT("Forcing %sv%d on %s", name, val, iface);

	return 0;
}

int receiver_init(void)
{
	struct gr *g;

	if (igmp_version) {
		atexit(force_restore);
		if (need4 && force_version(0, igmp_version))
			return 1;
		if (need6 && force_version(1, igmp_version == 3 ? 2 : 1))
			return 1;
	}

	TAILQ_FOREACH(g, &groups, entry) {
		if (join_group(g))
			return 1;

		if (pev_sock_add(g->sd, receive_cb, g) == -1)
			return 1;
	}

	return 0;
}

/**
 * Local Variables:
 *  indent-tabs-mode: t
 *  c-file-style: "linux"
 * End:
 */
