#!/bin/sh
# A source specific join receives from that source only
. "$(dirname "$0")/lib.sh"

sender -f 20 232.1.1.1 232.1.1.2
receiver -c 10 -W 3 10.0.0.1,232.1.1.1 10.0.0.9,232.1.1.2
[ $? -eq 2 ] || fail "expected exit status 2, the second group gets nothing"

check state   ok   232.1.1.1
check state   wait 232.1.1.2
check packets 0    232.1.1.2
