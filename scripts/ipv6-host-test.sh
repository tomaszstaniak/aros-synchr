#!/bin/bash
# IPv6 on this host (loopback ::1), with an unmodified Syncthing that
# listens on IPv6 only:
#
#   i1  a typed address [::1]:PORT: the engine connects over IPv6; both
#       sides equal
#   i2  the engine listens on IPv6 too and the peer is told
#       tcp://[::1]:PORT for us; the engine's own attempts go nowhere
#       (no address): the peer's connection comes in over IPv6, STATUS
#       shows it as incoming from ::1; both sides equal
#
#   scripts/ipv6-host-test.sh      (builds build/host/stpoc-asan)
#
# Own peer (ports 22190/8420), the engine listens on 22191; everything
# under build/ipv6-test, removed at the end (KEEP=1 keeps it).
set -e
. "$(dirname "$0")/env.sh"
st_require HOST_OPENSSL
SYNCTHING_BIN=${TW_SYNCTHING_BIN:-$ST_ROOT/deps/downloads/syncthing-v2.1.7/syncthing-macos-arm64-v2.1.7/syncthing}
[ -x "$SYNCTHING_BIN" ] || { echo "no Syncthing binary at $SYNCTHING_BIN (set TW_SYNCTHING_BIN)" >&2; exit 2; }
export SYNCTHING_BIN
W="$ST_ROOT/build/ipv6-test"
PEERCTL="$ST_ROOT/scripts/st-peer.sh"
BIN="$ST_ROOT/build/host/stpoc-asan"
LOG="$W/engine.log"
EPID=
pp() { ST_PEER_HOME="$W/peer" ST_PEER_PORT=22190 ST_PEER_GUI_PORT=8420 ST_PEER_FOLDER_TYPE=sendreceive \
       ST_PEER_FOLDER_ID=six-x ST_PEER_FOLDER_DIR="$W/peer-x" "$PEERCTL" "$@"; }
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
printf 'over IPv6\n' > "$W/peer-x/six.txt"
printf 'made here\n' > "$W/local-x/here.txt"
"$BIN" "$W/id.log" identity-create "$W/id" > /dev/null || fail "identity"
ME=$(sed -n 's/.*identity: Device ID \([A-Z0-9-]*\).*/\1/p' "$W/id.log" | head -1)
echo "ipv6 host test, peer $("$SYNCTHING_BIN" --version | cut -d' ' -f1-2)"
pp init > /dev/null
pp start > /dev/null
pp share "$ME" aros-six > /dev/null
pp api PATCH /rest/config/options '{"listenAddresses":["tcp://[::1]:22190"]}' > /dev/null
P=$(pp id)
export STPOC_CONTROL="$W/control" STPOC_DISCOVERY_PORT=21936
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
        [ "$(list "$W/local-x")" = "$(list "$W/peer-x")" ] && { echo "  $1: both sides equal"; return 0; }
        sleep 0.5
    done
    diff <(list "$W/local-x") <(list "$W/peer-x") | head; fail "$1: folders differ after $2 s"
}
start_engine() { "$BIN" --log-max 8000000 "$LOG" engine "$W/id" "$W/engine.conf" >> "$W/console.txt" 2>&1 & EPID=$!; }
stop_engine() {
    ctl STOP > /dev/null 2>&1 || true
    for _ in $(seq 1 60); do kill -0 "$EPID" 2> /dev/null || break; sleep 0.5; done
    EPID=
}
# ---- i1 ----
cat > "$W/engine.conf" <<CONF
name aros-six
listen off
global-discovery off
relays off
local-announce off
upnp off
quic off

device p
  id $P
  address [::1]:22190

folder six-x
  path $W/local-x
  with p
  rescan 2
CONF
start_engine
converge i1 90
status_has 20 '^device p connected .*address=\[::1\]:22190 via=direct'
echo "  i1: connected to [::1]:22190 over IPv6"
stop_engine
# ---- i2 ----
: > "$LOG"
cat > "$W/engine.conf" <<CONF
name aros-six
listen 22191
global-discovery off
relays off
local-announce off
upnp off
quic off

device p
  id $P
  address dynamic

folder six-x
  path $W/local-x
  with p
  rescan 2
CONF
pp api PATCH "/rest/config/devices/$ME" '{"addresses":["tcp://[::1]:22191"]}' > /dev/null
printf 'second\n' > "$W/peer-x/second.txt"
pp scan > /dev/null
start_engine
grep -q 'listen: waiting for connections on TCP 22191 over IPv6 too' "$LOG" || { sleep 1; grep -q 'over IPv6 too' "$LOG" || fail "i2: no IPv6 listener"; }
status_has 90 '^device p connected .*address=::1 via=incoming'
converge i2 60
echo "  i2: the peer came in over IPv6 (from ::1)"
stop_engine
echo "PASS: ipv6 host test"
