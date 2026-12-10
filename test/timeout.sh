#!/bin/sh
# Exit status with -c and -W, and no sender
. "$(dirname "$0")/lib.sh"

"$MCJOIN" -q -i a0 -c 5 -W 1
[ $? -eq 2 ] || fail "expected exit status 2 with -c, -W and no sender"

"$MCJOIN" -q -i a0 -W 1 || fail "expected exit status 0 with only -W"

"$MCJOIN" -q -i nonesuch -W 1 2>/dev/null
[ $? -eq 1 ] || fail "expected exit status 1 for a missing interface"

b "$MCJOIN" -q -i b0 -s -c 1000 -W 1
[ $? -eq 2 ] || fail "expected exit status 2 from sender cut short"
