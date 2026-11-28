#!/bin/bash
# Addresses that are not heard of again are forgotten (link.c,
# expire_addresses), with the lifetime shortened for the test: a device
# announced on the local network at an address where nothing answers is
# tried; once its announcements stop, the address is dropped and the
# device waits with no address (NO_ADDRESS), instead of being tried there
# for ever.
#
#   scripts/expire-host-test.sh      (builds build/host/stpoc-asan)
#
# Announcements go to UDP 21935; everything under build/expire-test,
# removed at the end (KEEP=1 keeps it).
set -e
. "$(dirname "$0")/env.sh"
st_require HOST_OPENSSL
W="$ST_ROOT/build/expire-test"
BIN="$ST_ROOT/build/host/stpoc-asan"
LOG="$W/engine.log"
EPID=
cleanup() {
    [ -n "$EPID" ] && kill -9 "$EPID" 2> /dev/null || true
    if [ "${KEEP:-0}" != 1 ]; then rm -rf "$W"; fi
}
trap cleanup EXIT
fail() { echo "FAIL: $*"; [ -f "$LOG" ] && tail -20 "$LOG"; exit 1; }
SRCS=$(sed -n '/^stpoc)/,/;;/p' "$ST_ROOT/scripts/build.sh" | grep -o '\$ST_ROOT/src/[a-z0-9]*\.c' | sed "s#\$ST_ROOT#$ST_ROOT#")
cc -std=c99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -D_POSIX_C_SOURCE=200809L -DNET_TEST_HOOKS -I"$HOST_OPENSSL/include" $SRCS -L"$HOST_OPENSSL/lib" -lssl -lcrypto -o "$BIN"
rm -rf "$W"
mkdir -p "$W/id" "$W/other"
"$BIN" "$W/id.log" identity-create "$W/id" > /dev/null || fail "identity"
"$BIN" "$W/other.log" identity-create "$W/other" > /dev/null || fail "identity"
Z=$(sed -n 's/.*identity: Device ID \([A-Z0-9-]*\).*/\1/p' "$W/other.log" | head -1)
cat > "$W/engine.conf" <<CONF
name aros-expire
listen off
global-discovery off
relays off
local-announce off
upnp off
quic off

device z
  id $Z
  address dynamic
CONF
export STPOC_CONTROL="$W/control" STPOC_DISCOVERY_PORT=21935 STPOC_LOCAL_ADDRESS_SECONDS=6
"$BIN" --log-max 8000000 "$LOG" engine "$W/id" "$W/engine.conf" > "$W/console.txt" 2>&1 &
EPID=$!
announce() {
    python3 - 21935 "$@" <<'PY'
import base64, socket, sys
port, devid, addresses = int(sys.argv[1]), sys.argv[2].replace("-", ""), sys.argv[3:]
text = "".join(c for i, c in enumerate(devid) if i % 14 != 13)
raw = base64.b32decode(text + "====")
msg = b"\x0a\x20" + raw
for a in addresses:
    a = a.encode()
    msg += b"\x12" + bytes([len(a)]) + a
msg += b"\x18\x2a"
socket.socket(socket.AF_INET, socket.SOCK_DGRAM).sendto(b"\x2e\xa7\xd9\x0b" + msg, ("127.0.0.1", port))
PY
}
for _ in $(seq 1 40); do grep -q 'discovery: listening on UDP 21935' "$LOG" && break; sleep 0.25; done
for i in 1 2 3; do announce "$Z" tcp://127.0.0.1:22198; sleep 2; done
grep -q 'discovery: the device announces 127.0.0.1:22198' "$LOG" || fail "the address was not learned"
grep -q '\[z\] tcp: \|connect' "$LOG" || fail "the address was not tried"
for _ in $(seq 1 40); do grep -q 'discovery: 127.0.0.1:22198 was last announced' "$LOG" && break; sleep 0.5; done
grep -q 'discovery: 127.0.0.1:22198 was last announced .* forgotten' "$LOG" || fail "the address was not forgotten"
for _ in $(seq 1 30); do "$BIN" ctl STATUS > "$W/status.txt" 2> /dev/null; grep -q '^device z .*addresses=0' "$W/status.txt" && break; sleep 0.5; done
grep -q '^device z .*addresses=0' "$W/status.txt" || { cat "$W/status.txt"; fail "STATUS still has an address"; }
"$BIN" ctl STOP > /dev/null
for _ in $(seq 1 30); do kill -0 "$EPID" 2> /dev/null || break; sleep 0.3; done
EPID=
echo "PASS: expire host test (announced address tried, then forgotten after its announcements stopped)"
