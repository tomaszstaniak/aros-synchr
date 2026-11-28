#!/bin/bash
# Our QUIC address from outside (src/stun.c) against STUN servers made up
# on this host (tests/host/fake-stun.py, given to the engine through the
# test hook STPOC_STUN_SERVERS):
#
#   s1  two servers report the same address: it is taken (STATUS quic=)
#       and the requests come from the QUIC listener's own port
#   s2  two servers report different ports (symmetric NAT): no address
#
#   scripts/stun-host-test.sh      (builds build/host/stpoc-asan)
#
# Servers on 127.0.0.1:19100..19103, the engine listens on 22198; global
# discovery is on but points at a server that does not exist, so nothing
# leaves this host. Everything under build/stun-test (KEEP=1 keeps it).
set -e
. "$(dirname "$0")/env.sh"
st_require HOST_OPENSSL
W="$ST_ROOT/build/stun-test"
BIN="$ST_ROOT/build/host/stpoc-asan"
LOG="$W/engine.log"
EPID=
SPID=
cleanup() {
    [ -n "$EPID" ] && kill -9 "$EPID" 2> /dev/null || true
    [ -n "$SPID" ] && kill "$SPID" 2> /dev/null || true
    if [ "${KEEP:-0}" != 1 ]; then rm -rf "$W"; fi
}
trap cleanup EXIT
fail() { echo "FAIL: $*"; [ -f "$LOG" ] && grep 'stun\|quic' "$LOG" | tail -10; exit 1; }
SRCS=$(sed -n '/^stpoc)/,/;;/p' "$ST_ROOT/scripts/build.sh" | grep -o '\$ST_ROOT/src/[a-z0-9]*\.c' | sed "s#\$ST_ROOT#$ST_ROOT#")
cc -std=c99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -D_POSIX_C_SOURCE=200809L -DNET_TEST_HOOKS -I"$HOST_OPENSSL/include" $SRCS -L"$HOST_OPENSSL/lib" -lssl -lcrypto -o "$BIN"
rm -rf "$W"
mkdir -p "$W/id"
"$BIN" "$W/id.log" identity-create "$W/id" > /dev/null || fail "identity"
python3 "$ST_ROOT/tests/host/fake-stun.py" "$W/stun.log" 19100=198.51.100.9:40000 19101=198.51.100.9:40000 \
    19102=198.51.100.9:40001 19103=198.51.100.9:40002 > "$W/stun.out" 2>&1 &
SPID=$!
sleep 1
cat > "$W/engine.conf" <<CONF
name aros-stun
listen 22198
global-discovery on
discovery-server https://127.0.0.1:1/
relays off
local-announce off
upnp off
quic on
CONF
export STPOC_CONTROL="$W/control" STPOC_DISCOVERY_PORT=21939
run() { # SERVERS PATTERN
    : > "$LOG"
    STPOC_STUN_SERVERS=$1 "$BIN" --log-max 8000000 "$LOG" engine "$W/id" "$W/engine.conf" >> "$W/console.txt" 2>&1 &
    EPID=$!
    for _ in $(seq 1 30); do "$BIN" ctl STATUS > "$W/status.txt" 2> /dev/null && grep -q "$2" "$W/status.txt" && break; sleep 0.5; done
    grep -q "$2" "$W/status.txt" || { cat "$W/status.txt"; fail "STATUS lacks $2"; }
    "$BIN" ctl STOP > /dev/null
    for _ in $(seq 1 30); do kill -0 "$EPID" 2> /dev/null || break; sleep 0.3; done
    EPID=
}
run 127.0.0.1:19100,127.0.0.1:19101 ' quic=198.51.100.9:40000$'
grep -q 'request 19100 from 127.0.0.1:22198' "$W/stun.log" || fail "s1: the request did not come from the QUIC listener's port"
grep -q 'stun: our QUIC address seen from outside is 198.51.100.9:40000' "$LOG" || fail "s1: no log line"
echo "  s1: both servers agree: quic://198.51.100.9:40000, asked from UDP 22198"
run 127.0.0.1:19102,127.0.0.1:19103 ' quic=symmetric$'
grep -q 'symmetric NAT' "$LOG" || fail "s2: no log line"
echo "  s2: the servers disagree: symmetric NAT, nothing announced"
grep -q "ERROR: AddressSanitizer\|runtime error" "$W/console.txt" && fail "sanitizer report"
echo "PASS: stun host test"
