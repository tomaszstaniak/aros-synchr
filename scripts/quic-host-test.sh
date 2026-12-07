#!/bin/bash
# QUIC on this host (loopback), with an unmodified Syncthing that listens
# on QUIC only:
#
#   q1  a typed address quic://127.0.0.1:PORT: the engine connects over
#       QUIC (its stream opened with our Hello); both sides equal; STATUS
#       shows via=quic
#   q2  the engine listens for QUIC and the peer is told quic://... for
#       us; the engine's own attempts go nowhere (no address): the peer's
#       connection comes in over QUIC; both sides equal
#
#   scripts/quic-host-test.sh      (builds build/host/stpoc-asan)
#
# Own peer (ports 22196/8426), the engine listens on 22197 (TCP and UDP);
# everything under build/quic-test, removed at the end (KEEP=1 keeps it).
set -e
. "$(dirname "$0")/env.sh"
st_require HOST_OPENSSL
SYNCTHING_BIN=${TW_SYNCTHING_BIN:-$ST_ROOT/deps/downloads/syncthing-v2.1.7/syncthing-macos-arm64-v2.1.7/syncthing}
[ -x "$SYNCTHING_BIN" ] || { echo "no Syncthing binary at $SYNCTHING_BIN (set TW_SYNCTHING_BIN)" >&2; exit 2; }
export SYNCTHING_BIN
W="$ST_ROOT/build/quic-test"
PEERCTL="$ST_ROOT/scripts/st-peer.sh"
BIN="$ST_ROOT/build/host/stpoc-asan"
LOG="$W/engine.log"
EPID=
pp() { ST_PEER_HOME="$W/peer" ST_PEER_PORT=22196 ST_PEER_GUI_PORT=8426 ST_PEER_FOLDER_TYPE=sendreceive \
       ST_PEER_FOLDER_ID=quic-x ST_PEER_FOLDER_DIR="$W/peer-x" "$PEERCTL" "$@"; }
cleanup() {
    [ -n "$EPID" ] && kill -9 "$EPID" 2> /dev/null || true
    pp stop > /dev/null 2>&1 || true
    if [ "${KEEP:-0}" != 1 ]; then rm -rf "$W"; fi
}
trap cleanup EXIT
fail() { echo "FAIL: $*"; [ -f "$LOG" ] && tail -25 "$LOG"; exit 1; }
SRCS=$(sed -n '/^stpoc)/,/;;/p' "$ST_ROOT/scripts/build.sh" | grep -o '\$ST_ROOT/src/[a-z0-9]*\.c' | sed "s#\$ST_ROOT#$ST_ROOT#")
cc -std=c99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -D_POSIX_C_SOURCE=200809L -DNET_TEST_HOOKS -I"$HOST_OPENSSL/include" $SRCS -L"$HOST_OPENSSL/lib" -lssl -lcrypto -o "$BIN"
pp stop > /dev/null 2>&1 || true
rm -rf "$W"
mkdir -p "$W/id" "$W/peer-x" "$W/local-x"
printf 'over QUIC\n' > "$W/peer-x/quic.txt"
head -c 3000000 /dev/urandom > "$W/peer-x/big.bin"
printf 'made here\n' > "$W/local-x/here.txt"
"$BIN" "$W/id.log" identity-create "$W/id" > /dev/null || fail "identity"
ME=$(sed -n 's/.*identity: Device ID \([A-Z0-9-]*\).*/\1/p' "$W/id.log" | head -1)
echo "quic host test, peer $("$SYNCTHING_BIN" --version | cut -d' ' -f1-2)"
pp init > /dev/null
pp start > /dev/null
pp share "$ME" aros-quic > /dev/null
pp api PATCH /rest/config/options '{"listenAddresses":["quic://127.0.0.1:22196"]}' > /dev/null
P=$(pp id)
export STPOC_CONTROL="$W/control" STPOC_DISCOVERY_PORT=21938
ctl() { "$BIN" ctl "$@"; }
status_has() {
    for _ in $(seq 1 $(($1 * 2))); do
        ctl STATUS > "$W/status.txt" 2> /dev/null && grep -q "$2" "$W/status.txt" && return 0
        sleep 0.5
    done
    cat "$W/status.txt"; fail "STATUS lacks $2"
}
list() { (cd "$1" && find . -type f ! -path './.stfolder*' ! -path './.stversions*' ! -name '.syncthing.*' ! -name '.stpoc-*' | LC_ALL=C sort | xargs shasum -a 256 2> /dev/null); }
converge() {
    for _ in $(seq 1 $(($2 * 2))); do
        kill -0 "$EPID" 2> /dev/null || fail "$1: the engine exited"
        [ "$(list "$W/local-x")" = "$(list "$W/peer-x")" ] && { echo "  $1: both sides equal"; return 0; }
        sleep 0.5
    done
    diff <(list "$W/local-x") <(list "$W/peer-x") | head; fail "$1: folders differ after $2 s"
}
start_engine() { "$BIN" --log-max 8000000 "$LOG" engine "$W/id" "$W/engine.conf" >> "$W/console.txt" 2>&1 & EPID=$!; }
stop_engine() {
    ctl STOP > /dev/null 2>&1 || true
    for _ in $(seq 1 60); do kill -0 "$EPID" 2> /dev/null || break; sleep 0.5; done
    kill -0 "$EPID" 2> /dev/null && fail "the engine did not stop"
    EPID=
}
# ---- q1 ----
cat > "$W/engine.conf" <<CONF
name aros-quic
listen off
global-discovery off
relays off
local-announce off
upnp off

device p
  id $P
  address quic://127.0.0.1:22196

folder quic-x
  path $W/local-x
  with p
  rescan 2
CONF
start_engine
converge q1 120
status_has 20 '^device p connected .*address=127.0.0.1:22196 via=quic'
grep -q 'quic: handshake done' "$LOG" || fail "q1: no QUIC handshake in the log"
echo "  q1: connected to quic://127.0.0.1:22196 (3 MB file included)"
stop_engine
grep -q "ERROR: AddressSanitizer\|runtime error" "$W/console.txt" && fail "q1: sanitizer report"
# ---- q2 ----
: > "$LOG"
cat > "$W/engine.conf" <<CONF
name aros-quic
listen 22197
global-discovery off
relays off
local-announce off
upnp off
quic on

device p
  id $P
  address dynamic

folder quic-x
  path $W/local-x
  with p
  rescan 2
CONF
pp api PATCH "/rest/config/devices/$ME" '{"addresses":["quic://127.0.0.1:22197"]}' > /dev/null
printf 'second\n' > "$W/peer-x/second.txt"
pp scan > /dev/null
start_engine
status_has 120 '^device p connected .*via=quic'
converge q2 60
grep -q 'quic: waiting for connections on UDP 22197' "$LOG" || fail "q2: no QUIC listener"
grep -q 'quic: the peer opened its stream' "$LOG" || fail "q2: no stream from the peer"
echo "  q2: the peer came in over QUIC"
stop_engine
grep -q "ERROR: AddressSanitizer\|runtime error" "$W/console.txt" && fail "q2: sanitizer report"
echo "PASS: quic host test"
