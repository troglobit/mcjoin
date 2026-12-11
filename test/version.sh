#!/bin/sh
# -I forces the IGMP and MLD version while mcjoin runs
. "$(dirname "$0")/lib.sh"

igmp=/proc/sys/net/ipv4/conf/a0/force_igmp_version
mld=/proc/sys/net/ipv6/conf/a0/force_mld_version

receiver -I 2 -W 3 225.1.2.3 ff2e::42 &
sleep 1
[ "$(cat $igmp)" = 2 ] || fail "expected IGMPv2 forced, got $(cat $igmp)"
[ "$(cat $mld)"  = 1 ] || fail "expected MLDv1 forced, got $(cat $mld)"
grep -q "a0 .* V2" /proc/net/igmp || fail "a0 does not run IGMPv2"
wait $! || fail "receiver exit status $?"

[ "$(cat $igmp)" = 0 ] || fail "IGMP version not restored, got $(cat $igmp)"
[ "$(cat $mld)"  = 0 ] || fail "MLD version not restored, got $(cat $mld)"

receiver -I 4 225.1.2.3 2>/dev/null
[ $? -eq 1 ] || fail "expected exit status 1 for invalid version"

receiver -I 2 -s 225.1.2.3 2>/dev/null
[ $? -eq 1 ] || fail "expected exit status 1 for -I as sender"
