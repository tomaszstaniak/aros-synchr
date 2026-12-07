#!/bin/bash
# Devices and folders offered from the other side, on this host, with an
# unmodified Syncthing:
#
#   a1  the engine starts with no device at all and listens; a Syncthing
#       that has added it connects: its name is read from its Hello and
#       STATUS lists it as asking
#   a2  the device is added without a folder: it shows as connected, and
#       the folder it shares with us is listed as offered, with its label
#   a3  a second folder shared later arrives as offered on the same
#       connection (a new ClusterConfig, no reconnection)
#   a4  the offered folder is added: both sides equal, and it is no
#       longer offered; the second one still is
#
#   scripts/ask-host-test.sh      (builds build/host/stpoc-asan)
#
# Own peer (ports 22177/8406), the engine listens on 22176; everything
# under build/ask-test, removed at the end (KEEP=1 keeps it).
set -e
. "$(dirname "$0")/env.sh"
st_require HOST_OPENSSL
SYNCTHING_BIN=${TW_SYNCTHING_BIN:-$ST_ROOT/deps/downloads/syncthing-v2.1.7/syncthing-macos-arm64-v2.1.7/syncthing}
[ -x "$SYNCTHING_BIN" ] || { echo "no Syncthing binary at $SYNCTHING_BIN (set TW_SYNCTHING_BIN)" >&2; exit 2; }
export SYNCTHING_BIN
W="$ST_ROOT/build/ask-test"
PEERCTL="$ST_ROOT/scripts/st-peer.sh"
BIN="$ST_ROOT/build/host/stpoc-asan"
LOG="$W/engine.log"
EPID=
pp() { ST_PEER_HOME="$W/peer" ST_PEER_PORT=22177 ST_PEER_GUI_PORT=8406 ST_PEER_FOLDER_TYPE=sendreceive \
       ST_PEER_FOLDER_ID=shared-x ST_PEER_FOLDER_LABEL="Shared X" ST_PEER_FOLDER_DIR="$W/peer-x" "$PEERCTL" "$@"; }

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
mkdir -p "$W/id" "$W/peer-x" "$W/peer-y" "$W/local-x"
printf 'from the peer\n' > "$W/peer-x/peer.txt"
printf 'made here\n' > "$W/local-x/here.txt"
"$BIN" "$W/id.log" identity-create "$W/id" > /dev/null || fail "identity"
ME=$(sed -n 's/.*identity: Device ID \([A-Z0-9-]*\).*/\1/p' "$W/id.log" | head -1)
[ -n "$ME" ] || fail "identity"
echo "ask host test, peer $("$SYNCTHING_BIN" --version | cut -d' ' -f1-2)"

pp init > /dev/null
pp start > /dev/null
pp share "$ME" aros-ask > /dev/null
pp api PATCH "/rest/config/devices/$ME" '{"addresses":["tcp://127.0.0.1:22176"]}' > /dev/null
P=$(pp id)
PNAME=$(pp api GET "/rest/config/devices/$P" | python3 -c 'import json,sys; print(json.load(sys.stdin)["name"])')

export STPOC_CONTROL="$W/control"
export STPOC_DISCOVERY_PORT=21933
ctl() { "$BIN" ctl "$@"; }
status_has() { # SECONDS PATTERN
    for _ in $(seq 1 $(($1 * 2))); do
        ctl STATUS > "$W/status.txt" 2> /dev/null && grep -q "$2" "$W/status.txt" && return 0
        sleep 0.5
    done
    cat "$W/status.txt"
    fail "STATUS lacks $2"
}
status_lacks() { # PATTERN
    ctl STATUS > "$W/status.txt" 2> /dev/null || fail "no STATUS"
    ! grep -q "$1" "$W/status.txt" || { cat "$W/status.txt"; fail "STATUS still has $1"; }
}
start_engine() {
    "$BIN" --log-max 8000000 "$LOG" engine "$W/id" "$W/engine.conf" >> "$W/console.txt" 2>&1 &
    EPID=$!
}
stop_engine() {
    ctl STOP > /dev/null 2>&1 || true
    for _ in $(seq 1 60); do kill -0 "$EPID" 2> /dev/null || break; sleep 0.5; done
    kill -0 "$EPID" 2> /dev/null && fail "the engine did not stop"
    EPID=
}
list() { (cd "$1" && find . -type f ! -path './.stfolder*' ! -path './.stversions*' ! -name '.syncthing.*' ! -name '.stpoc-*' | LC_ALL=C sort | xargs shasum -a 256 2> /dev/null); }
converge() { # NAME SECONDS
    for _ in $(seq 1 $(($2 * 2))); do
        [ "$(list "$W/local-x")" = "$(list "$W/peer-x")" ] && { echo "  $1: both sides equal"; return 0; }
        sleep 0.5
    done
    diff <(list "$W/local-x") <(list "$W/peer-x") | head -6
    fail "$1: folders differ after $2 s"
}
HEAD='name aros-ask
listen 22176
global-discovery off
relays off
local-announce off
upnp off
quic off'

# ---- a1: nobody configured ----
printf '%s\n' "$HEAD" > "$W/engine.conf"
start_engine
status_has 90 "^asking $P from=127.0.0.1 ago=[0-9]* name=$PNAME\$"
grep -q 'engine: configuration .*: 0 device(s), 0 folder(s)' "$LOG" || fail "a1: no start without devices in the log"
echo "  a1: started with no device; the peer asked to connect as \"$PNAME\""

# ---- a2: the device, no folder ----
stop_engine
printf '%s\n\ndevice p\n  id %s\n  address dynamic\n' "$HEAD" "$P" > "$W/engine.conf"
start_engine
status_has 90 '^device p connected '
status_has 10 '^offered shared-x device=p label=Shared X$'
status_lacks '^asking '
echo "  a2: added without a folder: connected, shared-x offered with its label"

# ---- a3: another folder shared later ----
SESSIONS=$(sed -n 's/^device p connected sessions=\([0-9]*\).*/\1/p' "$W/status.txt")
pp api POST /rest/config/folders "{\"id\":\"later-y\",\"label\":\"Later Y\",\"path\":\"$W/peer-y\",\"type\":\"sendreceive\",\"devices\":[{\"deviceID\":\"$ME\"}]}" > /dev/null
status_has 60 '^offered later-y device=p label=Later Y$'
status_has 5 "^device p connected sessions=$SESSIONS "
echo "  a3: a folder shared later is offered on the same connection"

# ---- a4: the offered folder added ----
stop_engine
printf '%s\n\ndevice p\n  id %s\n  address dynamic\n\nfolder shared-x\n  path %s\n  with p\n  rescan 2\n' \
    "$HEAD" "$P" "$W/local-x" > "$W/engine.conf"
start_engine
converge a4 90
status_has 30 '^folder shared-x in-sync '
status_has 10 '^offered later-y device=p label=Later Y$'
status_lacks '^offered shared-x'
echo "  a4: the offered folder added and synchronised; the other is still offered"

stop_engine
echo "PASS: ask host test"
