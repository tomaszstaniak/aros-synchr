#!/bin/bash
# A port on the router (src/upnp.c) against a router made up on this host
# (tests/host/fake-igd.py; the SSDP search goes to it on loopback through
# the test hook STPOC_UPNP_SSDP):
#
#   u1  the router is found and its description read; the port the
#       engine listens on is refused once (error 718), another one is
#       mapped to our listener; the external address 203.0.113.7 is
#       taken and shown in STATUS
#   u2  on STOP the mapping is given back (DeletePortMapping for the same
#       port)
#
#   scripts/upnp-host-test.sh      (builds build/host/stpoc-asan)
#
# Router on 127.0.0.1:19001 (SSDP) and :19002 (HTTP), the engine listens
# on 22192; everything under build/upnp-test, removed at the end (KEEP=1).
set -e
. "$(dirname "$0")/env.sh"
st_require HOST_OPENSSL
W="$ST_ROOT/build/upnp-test"
BIN="$ST_ROOT/build/host/stpoc-asan"
LOG="$W/engine.log"
EPID=
RPID=
cleanup() {
    [ -n "$EPID" ] && kill -9 "$EPID" 2> /dev/null || true
    [ -n "$RPID" ] && kill "$RPID" 2> /dev/null || true
    if [ "${KEEP:-0}" != 1 ]; then rm -rf "$W"; fi
}
trap cleanup EXIT
fail() { echo "FAIL: $*"; [ -f "$LOG" ] && grep upnp "$LOG" | tail -10; [ -f "$W/router.log" ] && cat "$W/router.log"; exit 1; }
SRCS=$(sed -n '/^stpoc)/,/;;/p' "$ST_ROOT/scripts/build.sh" | grep -o '\$ST_ROOT/src/[a-z0-9]*\.c' | sed "s#\$ST_ROOT#$ST_ROOT#")
cc -std=c99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -D_POSIX_C_SOURCE=200809L -DNET_TEST_HOOKS -I"$HOST_OPENSSL/include" $SRCS -L"$HOST_OPENSSL/lib" -lssl -lcrypto -o "$BIN"
rm -rf "$W"
mkdir -p "$W/id"
"$BIN" "$W/id.log" identity-create "$W/id" > /dev/null || fail "identity"
python3 "$ST_ROOT/tests/host/fake-igd.py" 19001 19002 "$W/router.log" 22192 > "$W/router.out" 2>&1 &
RPID=$!
sleep 1
cat > "$W/engine.conf" <<CONF
name aros-upnp
listen 22192
global-discovery off
relays off
local-announce off
upnp on
CONF
export STPOC_CONTROL="$W/control" STPOC_DISCOVERY_PORT=21937 STPOC_UPNP_SSDP=127.0.0.1:19001
"$BIN" --log-max 8000000 "$LOG" engine "$W/id" "$W/engine.conf" > "$W/console.txt" 2>&1 &
EPID=$!
for _ in $(seq 1 40); do "$BIN" ctl STATUS > "$W/status.txt" 2> /dev/null && grep -q 'upnp=203.0.113.7:' "$W/status.txt" && break; sleep 0.5; done
grep -q 'upnp=203.0.113.7:' "$W/status.txt" || { cat "$W/status.txt"; fail "u1: no external address in STATUS"; }
PORT=$(sed -n 's/.*upnp=203.0.113.7:\([0-9]*\).*/\1/p' "$W/status.txt")
grep -q '^SEARCH' "$W/router.log" || fail "u1: no search"
grep -q '^AddPortMapping 22192 22192 127.0.0.1' "$W/router.log" || fail "u1: the listening port was not asked for first"
grep -q "^AddPortMapping $PORT 22192 127.0.0.1" "$W/router.log" || fail "u1: port $PORT was not mapped to our listener"
[ "$PORT" != 22192 ] || fail "u1: the refused port was used"
grep -q 'upnp: the router refused port 22192 (718); trying another' "$LOG" || fail "u1: the refusal is not in the log"
grep -q "upnp: port $PORT on the router leads here; external address 203.0.113.7:$PORT" "$LOG" || fail "u1: no log line for the mapping"
echo "  u1: port 22192 refused, $PORT mapped to our listener; external address 203.0.113.7:$PORT"
"$BIN" ctl STOP > /dev/null
for _ in $(seq 1 30); do kill -0 "$EPID" 2> /dev/null || break; sleep 0.3; done
EPID=
grep -q "^DeletePortMapping $PORT" "$W/router.log" || fail "u2: the mapping was not given back"
grep -q "upnp: port $PORT on the router given back" "$LOG" || fail "u2: no log line for giving it back"
echo "  u2: given back on STOP"
echo "PASS: upnp host test"
