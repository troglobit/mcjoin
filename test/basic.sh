#!/bin/sh
# Send to an IPv4 and an IPv6 group, expect every packet in both
. "$(dirname "$0")/lib.sh"

sender -f 20 225.1.2.3 ff2e::42
receiver -c 10 -W 10 225.1.2.3 ff2e::42 || fail "receiver exit status $?"

check mode receiver
for group in 225.1.2.3 ff2e::42; do
	check state ok $group
	check lost  0  $group
	[ "$(json packets $group)" -ge 10 ] || fail "expected 10 packets in $group"
done
check sender 10.0.0.1    225.1.2.3
check sender 2001:db8::1 ff2e::42
