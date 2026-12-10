# Test library, sourced by each test.  Sets up two network namespaces
# joined by a veth pair: the receiver end, a0, in the namespace of the
# test itself and the sender end, b0, in the namespace "b".
#
#     10.0.0.1/24, 2001:db8::1/64  b0 ---- a0  10.0.0.2/24, 2001:db8::2/64

MCJOIN=${MCJOIN:-$(dirname "$0")/../src/mcjoin}
MCJOIN=$(realpath "$MCJOIN")

# Re-run the test in a network and mount namespace of its own
if [ -z "$MCJOIN_TEST_NS" ]; then
	export MCJOIN_TEST_NS=1
	if unshare -rnm true 2>/dev/null; then
		exec unshare -rnm sh "$0" "$@"
	fi
	if [ "$(id -u)" -eq 0 ] && unshare -nm true 2>/dev/null; then
		exec unshare -nm sh "$0" "$@"
	fi
	echo "SKIP: cannot create network namespaces"
	exit 77
fi

OUT=$(mktemp)
trap 'kill $(jobs -p) 2>/dev/null; rm -f "$OUT"' EXIT

skip()
{
	echo "SKIP: $*"
	exit 77
}

fail()
{
	echo "FAIL: $*"
	[ -s "$OUT" ] && cat "$OUT"
	exit 1
}

# Run in the sender's namespace
b()
{
	ip netns exec b "$@"
}

# Start a sender in the background, on b0
sender()
{
	b "$MCJOIN" -q -i b0 -s "$@" &
}

# Run a receiver on a0, with its statistics in $OUT
receiver()
{
	"$MCJOIN" -J -i a0 "$@" > "$OUT"
}

# Value of field $1 in the receiver's statistics, of group $2 if given
json()
{
	range=
	[ -n "$2" ] && range="/\"group\": \"$2\"/,/}/"
	sed -n "${range}s/.*\"$1\": \"\{0,1\}\([^\",]*\).*/\1/p" "$OUT" | head -1
}

# Fail unless field $1 is $2, in group $3 if given
check()
{
	val=$(json "$1" "$3")
	[ "$val" = "$2" ] || fail "expected $1 $2${3:+ in $3}, got '$val'"
}

mount -t tmpfs none /run   || skip "cannot mount /run"
mkdir -p /run/netns
ip netns add b             || skip "cannot create network namespace"
ip link add a0 type veth peer name b0 netns b || skip "cannot create veth pair"

ip link set lo up
ip addr add 10.0.0.2/24 dev a0
ip -6 addr add 2001:db8::2/64 dev a0 nodad
ip link set a0 up

b ip link set lo up
b ip addr add 10.0.0.1/24 dev b0
b ip -6 addr add 2001:db8::1/64 dev b0 nodad
b ip link set b0 up

# Carrier, and IPv6 duplicate address detection done on both ends
ready()
{
	ip link show dev a0 | grep -q LOWER_UP                || return 1
	[ -z "$(ip -6 addr show tentative)$(b ip -6 addr show tentative)" ]
}

for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
	ready && break
	sleep 0.2
done
ready || skip "veth pair not ready"
