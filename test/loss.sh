#!/bin/sh
# Lost packets are counted, and late ones are not taken for lost
. "$(dirname "$0")/lib.sh"

b tc qdisc add dev b0 root netem loss 20% 2>/dev/null || skip "no netem qdisc"
sender -f 10 225.1.2.3
receiver -c 200 -W 10 225.1.2.3 || fail "receiver exit status $?"

lost=$(json lost)
[ "$lost" -ge 10 ] && [ "$lost" -le 120 ] || fail "expected about 50 lost packets, got $lost"
check reordered  0
check duplicates 0
check invalid    0
