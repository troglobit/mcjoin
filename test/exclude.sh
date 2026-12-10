#!/bin/sh
# Sources given with -x are excluded from an any-source join
. "$(dirname "$0")/lib.sh"

sender -f 20 225.1.2.3 ff2e::42

receiver -W 1 -x 10.0.0.1 -x 2001:db8::1 225.1.2.3 ff2e::42 || fail "receiver exit status $?"
check packets 0 225.1.2.3
check packets 0 ff2e::42

receiver -c 5 -W 5 -x 10.0.0.9 -x 2001:db8::9 225.1.2.3 ff2e::42 \
	|| fail "nothing received with other sources excluded"
