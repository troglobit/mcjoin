m c j o i n - tiny multicast testing tool
=========================================
[![License Badge][]][License] [![GitHub Status][]][GitHub] [![Coverity Status][]][Coverity Scan]

[mcjoin(1)](https://man.troglobit.com/man1/mcjoin.1.html) is a simple
and easy-to-use tool to test IPv4 and IPv6 multicast, featuring:

- a multicast generator (server)
- a multicast data sink (client)
- support for join/send to one or more groups
- support for both any source and source specific multicast:
  - ASM (*,G)
  - SSM (S,G)
  - ASM with excluded sources, `-x SOURCE`
- packet loss, duplicate, reorder and delay detection per group
- JSON output and exit status for use in test automation
- support for both IPv4 & IPv6
- support for the following operating systems:
  - Linux (GLIBC, musl libc)
  - FreeBSD
  - Apple macOS
  - OpenSolaris/Illumos
- no support for the following due to lack of [RFC3678][] support:
  - NetBSD
  - OpenBSD

> latest release available here: https://github.com/troglobit/mcjoin/releases


example
-------

this is a fairly odd example, joining multiple ipv6 asm groups and a
single ipv4 ssm group. the purpose is only to show that it's possible.

    mcjoin ff2e::42 ff2e::43 ff2e::44 ff2e::45 225.1.2.3

![mcjoin receiver](doc/mcjoin-recv.jpg)

the sender needs to have an ipv6 (and ipv4) address on the egressing
interface. here the system only has an ipv6 address.

    mcjoin -s ff2e::42

![mcjoin sender](doc/mcjoin-send.jpg)

by default, mcjoin use the ipv4 group 225.1.2.3 (which is very easy to
spot also when translated to mac multicast, [RFC1112][]). however, for
testing purposes you may want to instead use the `MCAST_TEST_NET` from
[RFC5771][], `233.252.0.0/24`, or possibly test group `232.43.211.234`,
UDP port `4321`, as defined in [this IETF draft][1].

for testing IPv6 you can use ff2e::42.  for ipv6 groups the ipv6 address
of the outbound interface will be used.

> **remember:** to set ipv4 and/or ipv6 address on the outbound interface!

usage
-----

without any arguments `mcjoin` defaults to act as a receiver, performing
an IPv4 ASM join (*,G) of group `225.1.2.3`, UDP port `1234`.  to act as
a sender of the same group and port, add `-s` to the command line.

    $ mcjoin -h
    Usage: mcjoin [-dhjJoqsv] [-b BYTES] [-c COUNT] [-f MSEC] [-i IFACE] [-I VER]
                  [-l LEVEL] [-p PORT] [-t TTL] [-w SEC] [-W SEC] [-x SOURCE]
                  [[SOURCE,]GROUP0 .. [SOURCE,]GROUPN | [SOURCE,]GROUP+NUM]
    
    Options:
      -b BYTES    Payload in bytes over IP/UDP header (42 bytes), default: 100
      -c COUNT    Stop sending/receiving after COUNT number of packets
      -d          Run as daemon in background, output except progress to syslog
      -f MSEC     Send every MSEC milliseconds, default: 100.  As receiver,
                  length of a plotter cell, default: the sender's interval
                  when longer than 100
      -h          This help text
      -i IFACE    Interface to use for sending/receiving multicast, default: eth0
      -I VER      Force IGMP version VER, 1-3, on IFACE while running.  For
                  IPv6 groups, MLDv1 with 1 and 2, and MLDv2 with 3.  Linux
                  only, requires root
      -j          Join groups, default unless acting as sender
      -J          Quiet, with statistics in JSON format on stdout at exit
      -l LEVEL    Set log level; none, notice*, debug
      -o          Old (plain/ordinary) output, no fancy progress bars
      -p PORT     UDP port number to listen to, default: 1234
      -q          Quiet, no output except errors
      -s          Act as sender, sends packets to select groups
      -t TTL      TTL to use when sending multicast packets, default 1
      -v          Display program version
      -w SEC      Initial wait before opening sockets
      -W SEC      Timeout, in seconds, before mcjoin exits.  With -c the exit
                  status is 2 if COUNT packets have not been seen by then
      -x SOURCE   Exclude SOURCE when joining groups without a source.  Give
                  the option again for more sources

    Bug report address : https://github.com/troglobit/mcjoin/issues
    Project homepage   : https://github.com/troglobit/mcjoin/

the `SOURCE` argument is optional, but when used it must be of the same
address family as the group.  to join multiple groups, either list them
all on the command line, separated with space, or use the `+NUM` syntax.
at the moment max 2048 groups can be joined.


reading the display
-------------------

    Source,Group State  Plotter, 100 ms/cell               Loss  Packets
    *,225.1.2.3  ok    [        ......... x..... x.....]   6.0%       47
    *,225.1.2.4  stall [        .............          ]   0.0%       13
    *,ff2e::42   wait  [                               ]   0.0%        0
    . received   _ late   : duplicate   < out of order   x lost   I invalid

each group has a row.  the state is `wait` until the first packet,
`ok` while packets arrive, and `stall` when three packets in a row are
overdue.  the plotter has one cell per interval, newest to the right,
and the legend below the groups explains the symbols.  an empty cell
means nothing arrived in that interval.

the receiver takes the length of a cell from the sender, which puts its
interval in every packet, so you only need `-f` on the sender.

press `t` to see rate and bytes, or the counters behind the plotter.
the log below the groups tells when a group starts receiving and from
which address, when it stalls and when it resumes.  with more groups
than rows in the terminal, press Tab and scroll with PgUp/PgDn.


test automation
---------------

`-q` silences everything but errors and `-J` prints the statistics in
JSON format when mcjoin exits.  to check that 100 packets arrive within
ten seconds:

    mcjoin -J -c 100 -W 10 225.1.2.3 > result.json

the exit status is 0 when all groups got their 100 packets, 2 when the
timeout came first, and 1 on error.  `result.json` has, for each group,
the state, the sender's address, and the number of packets, bytes, and
lost, delayed, reordered, duplicate and invalid packets.

mcjoin uses the IGMP or MLD version of the kernel.  to test with an
older version on Linux, run mcjoin as root with `-I`:

    mcjoin -I 2 -i eth0 225.1.2.3

this sets the following for as long as mcjoin runs, and affects all
programs that use the interface:

    sysctl net.ipv4.conf.eth0.force_igmp_version=2


troubleshooting
---------------

the multicast producer, `mcjoin -s`, can send without a default route,
but the sink (your receiver) need a net route back to the sender (or a
default route), or reverse-path filtering (RPF) disabled to be able to
receive the UDP stream.  the sink will be able to start without an IP
address or route, as long as the interface is UP and allows MULTICAST,
the IGMP or MLD join frames will also be sent while you wait for an
address+route, but the kernel will (likely) not forward any frames to
mcjoin even though it may be arriving at the interface if you check with
tcpdump.

in particular, this issue will arise if you run `mcjoin` in isolated
network namespaces in Linux.  e.g.

    ip netns add sink
    ip link set eth2 netns sink
    ip netns exec sink /bin/bash
    ip address add 127.0.0.1/8 dev lo
    ip link set lo up
    ip link set eth2 name eth0
    ip address add 10.0.0.42/24 dev eth0
    ip link set eth0 up
    ip route add default via 10.0.0.1
    mcjoin

depending on the route setup, and number of interfaces on a multihomed
system, you may also need to verify that you don't have strict reverse
path filtering (RPF) enabled.  on Linux `rp_filter` can be set to either
0 (no filtering), 1 (strict), or 2 (loose filtering), the latter is the
most common for distributions today.  the difference between 1 and 2 is
that 1 (strict) checks for the *best* route, while 2 checks for any
route back to the sender.  see RFC3704 for more on reverse path
filtering.


caveat
------

usually there is a limit of 20 group joins per socket in UNIX, this is
the `IP_MAX_MEMBERSHIPTS` define.  on Linux this can be tweaked using a
`/proc` setting:

    echo 40 > /proc/sys/net/ipv4/igmp_max_memberships

mcjoin has a different approach, it opens a unique socket per each group
to join, binds it to the address of the group, and for each socket
disables the odd `IP_MULTICAST_ALL` socket option, which is enabled by
default.  Citing the Linux `ip(7)` man page,
emphasis added:

> **IP_MULTICAST_ALL** *(since Linux 2.6.31)*
>
> This option can be used to modify the delivery policy of multicast
> messages to sockets bound to the wildcard INADDR_ANY address.  The
> argument is a boolean integer (defaults to 1).  If set to 1, the
> socket will **receive messages from all the groups that have been
> joined globally on the whole system**.  Otherwise, it will deliver
> messages only from the groups that have been explicitly joined (for
> example via the IP_ADD_MEMBERSHIP option) on this particular socket.

the same applies to `ipv6(7)`, although the `IPV6_MULTICAST_ALL` socket
option has only existed since Linux 4.20.

hence, by default all multicast applications in UNIX will receive all
multicast frames from all groups joined by all other applications on
the same system ...

... which IMO is a weird default since multicast by default is opt-in,
not opt-out, which is what POSIX makes it.  OK, maybe it's not mandated
by POSIX, and (unregulated) multicast is akin to broadcast, but still!
I bet most developer's don't know about this.


testing on the same machine
---------------------------

in many cases while using mcjoin for testing networking equipment, you
need to use at least two local network interfaces (nics): one acting as
multicast sender and one as receiver.  (often you need multiple sender
interfaces, which can be physical, virtual or vlan interfaces.)

            .-------.
            |       |
        .---+  dut  +---.
        |   |       |   |
        |   '-------'   |
        |               |
    .- eth0 ---------- eth1 -.
    |                        |
    |           pc           |
    |                        |
    '------------------------'

to get this to work on linux you need to *disable* the `rp_filter` and
*enable* `accept_local` sysctl settings for the involved interfaces.
here is an example of how to adjust this for *all* interfaces. use with
care, this can cause a lot of other problems if you use the same pc for
other purposes as well:

    $ cd /etc/sysctl.d/
    $ cat 10-network-security.conf
    # Allow receiving IP packets from local interfaces, useful for testing
    # rigs where looping packets via networking infrastructure.
    net.ipv4.conf.default.accept_all=1
    net.ipv4.conf.all.accept_all=1
    
    # Disable Source Address Verification in all interfaces to, usually set
    # to 1 to prevent some spoofing attacks.  But for a testing rig this is
    # usually the source of many woes, in particular for multicast testing.
    net.ipv4.conf.default.rp_filter=0
    net.ipv4.conf.all.rp_filter=0


build & install
---------------

the [GNU Configure & Build][buildsystem] system use `/usr/local` as the
default install prefix.  for most use-cases this is fine, but if you
want to change this to `/usr` use the `--prefix=/usr` configure option:

    $ ./configure --prefix=/usr
    $ make -j5
    $ sudo make install-strip


building from git
-----------------

if you want to contribute, or simply just try out the latest but
unreleased features, then you need to know a few things about the
[GNU Configure & Build][buildsystem] system:

- `configure.ac` and a per-directory `Makefile.am` are key files
- `configure` and `Makefile.in` are generated from `autogen.sh`,
  they are not stored in GIT but automatically generated for the
  release tarballs
- `Makefile` is generated by `configure` script

to build from GIT; clone the repository and run the `autogen.sh` script.
this requires `automake` and `autoconf` to be installed on your system.
(if you build from a released tarball you don't need them.)

    git clone https://github.com/troglobit/mcjoin.git
    cd mcjoin/
    ./autogen.sh
    ./configure && make
    sudo make install-strip


[1]:               http://tools.ietf.org/html/draft-ietf-mboned-ssmping-08
[RFC1112]:         https://tools.ietf.org/html/rfc1112
[RFC3678]:         https://tools.ietf.org/html/rfc3678
[RFC5771]:         https://tools.ietf.org/html/rfc5771
[License]:         https://en.wikipedia.org/wiki/ISC_license
[License Badge]:   https://img.shields.io/badge/License-ISC-blue.svg
[GitHub]:          https://github.com/troglobit/mcjoin/actions/workflows/build.yml/
[GitHub Status]:   https://github.com/troglobit/mcjoin/actions/workflows/build.yml/badge.svg
[Coverity Scan]:   https://scan.coverity.com/projects/9108
[Coverity Status]: https://scan.coverity.com/projects/9108/badge.svg
[buildsystem]:     https://airs.com/ian/configure/
