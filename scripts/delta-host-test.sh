#!/bin/bash
# Delta indexes on this host, with an unmodified Syncthing: the engine
# keeps the peer's entries between connections (state file .peer) and
# names the peer's index ID and sequence in its ClusterConfig, so that a
# reconnection brings only what changed.
#
#   d1  first connection: the whole index; both sides equal; the peer's
#       entries are stored
#   d2  engine stopped; on the peer a file added, one changed, one
#       deleted; engine started: it goes on from the stored sequence, the
#       first index message is an IndexUpdate that follows on from it, no
#       full Index; both sides equal (the deletion applied here)
#   d3  nothing changed: a reconnection receives no index entries at all
#   d4  the peer starts its index again (folder removed and added there):
#       the stored entries are dropped, the whole index is taken
#   d5  a damaged .peer file: not used, the whole index is taken
#
#   scripts/delta-host-test.sh      (builds build/host/stpoc-asan)
#
# Own peer (ports 22181/8410); everything under build/delta-test,
# removed at the end (KEEP=1 keeps it).
set -e
. "$(dirname "$0")/env.sh"
st_require HOST_OPENSSL
SYNCTHING_BIN=${TW_SYNCTHING_BIN:-$ST_ROOT/deps/downloads/syncthing-v2.1.7/syncthing-macos-arm64-v2.1.7/syncthing}
[ -x "$SYNCTHING_BIN" ] || { echo "no Syncthing binary at $SYNCTHING_BIN (set TW_SYNCTHING_BIN)" >&2; exit 2; }
export SYNCTHING_BIN
W="$ST_ROOT/build/delta-test"
PEERCTL="$ST_ROOT/scripts/st-peer.sh"
BIN="$ST_ROOT/build/host/stpoc-asan"
LOG="$W/engine.log"
EPID=
FOLDER=delta-x
pp() { ST_PEER_HOME="$W/peer" ST_PEER_PORT=22181 ST_PEER_GUI_PORT=8410 ST_PEER_FOLDER_TYPE=sendreceive \
       ST_PEER_FOLDER_ID=$FOLDER ST_PEER_FOLDER_DIR="$W/peer-x" "$PEERCTL" "$@"; }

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
for i in $(seq 1 300); do printf 'file %d from the peer\n' $i > "$W/peer-x/f$i.txt"; done
"$BIN" "$W/id.log" identity-create "$W/id" > /dev/null || fail "identity"
ME=$(sed -n 's/.*identity: Device ID \([A-Z0-9-]*\).*/\1/p' "$W/id.log" | head -1)
[ -n "$ME" ] || fail "identity"
echo "delta host test, peer $("$SYNCTHING_BIN" --version | cut -d' ' -f1-2)"
pp init > /dev/null
pp start > /dev/null
pp share "$ME" aros-delta > /dev/null
P=$(pp id)

export STPOC_CONTROL="$W/control"
export STPOC_DISCOVERY_PORT=21934
ctl() { "$BIN" ctl "$@"; }
cat > "$W/engine.conf" <<CONF
name aros-delta
listen off
global-discovery off
relays off
local-announce off
upnp off
quic off

device p
  id $P
  address 127.0.0.1:22181

folder $FOLDER
  path $W/local-x
  with p
  rescan 2
CONF
start_engine() {
    : > "$LOG"
    "$BIN" --log-max 8000000 "$LOG" engine "$W/id" "$W/engine.conf" >> "$W/console.txt" 2>&1 &
    EPID=$!
}
stop_engine() {
    ctl STOP > /dev/null 2>&1 || true
    for _ in $(seq 1 60); do kill -0 "$EPID" 2> /dev/null || break; sleep 0.5; done
    kill -0 "$EPID" 2> /dev/null && fail "the engine did not stop"
    EPID=
}
status_has() { # SECONDS PATTERN
    for _ in $(seq 1 $(($1 * 2))); do
        ctl STATUS > "$W/status.txt" 2> /dev/null && grep -q "$2" "$W/status.txt" && return 0
        sleep 0.5
    done
    cat "$W/status.txt"
    fail "STATUS lacks $2"
}
list() { (cd "$1" && find . -type f ! -path './.stfolder*' ! -path './.stversions*' ! -name '.syncthing.*' ! -name '.stpoc-*' | LC_ALL=C sort | xargs shasum -a 256 2> /dev/null); }
converge() { # NAME SECONDS
    for _ in $(seq 1 $(($2 * 2))); do
        kill -0 "$EPID" 2> /dev/null || fail "$1: the engine exited"
        [ "$(list "$W/local-x")" = "$(list "$W/peer-x")" ] && { echo "  $1: both sides equal ($(ls "$W/local-x" | wc -l | tr -d ' ') files)"; return 0; }
        sleep 0.5
    done
    diff <(list "$W/local-x") <(list "$W/peer-x") | head -6
    fail "$1: folders differ after $2 s"
}
peerfile() { ls "$W/id"/state-*.txt.peer 2> /dev/null | head -1; }
# Entries of index messages received in this run of the engine
received() { grep -c 'bep: \(Index\|IndexUpdate\), ' "$LOG" || true; }

# ---- d1 ----
start_engine
converge d1 90
status_has 30 "^folder $FOLDER in-sync "
stop_engine
[ -n "$(peerfile)" ] || fail "d1: no .peer file after the first connection"
grep -q 'bep: Index, ' "$LOG" || fail "d1: no full Index"
echo "  d1: whole index taken, the peer's entries stored ($(sed -n 's/^count //p' "$(peerfile)") entries)"

# ---- d2 ----
printf 'new while away\n' > "$W/peer-x/new.txt"
printf 'changed while away\n' > "$W/peer-x/f7.txt"
rm "$W/peer-x/f9.txt"
pp scan > /dev/null
sleep 2
start_engine
converge d2 90
status_has 30 "^folder $FOLDER in-sync "
grep -q 'tw: going on from the peer.s index up to sequence' "$LOG" || fail "d2: not resumed"
grep -q 'bep: Index, ' "$LOG" && fail "d2: a full Index arrived"
FIRST=$(grep -m1 'bep: IndexUpdate, ' "$LOG" | sed -n 's/.*prev_sequence \([0-9]*\).*/\1/p')
[ -n "$FIRST" ] && [ "$FIRST" -gt 0 ] || fail "d2: the first IndexUpdate does not follow on from a stored sequence"
[ -e "$W/local-x/f9.txt" ] && fail "d2: the deletion did not arrive"
echo "  d2: went on from sequence $FIRST; three changes made while away arrived, no full Index"
stop_engine

# ---- d3 ----
start_engine
status_has 60 "^folder $FOLDER in-sync "
sleep 3
N=$(grep -c 'tw: \(entry\|"\)' "$LOG" || true)
grep -q 'bep: Index, ' "$LOG" && fail "d3: a full Index arrived"
grep -q 'bep: IndexUpdate, ' "$LOG" && fail "d3: index entries arrived although nothing changed"
converge d3 10
echo "  d3: nothing changed: no index message at all"
stop_engine

# ---- d4 ----
pp api DELETE "/rest/config/folders/$FOLDER" > /dev/null
sleep 2
pp share "$ME" aros-delta > /dev/null
sleep 3
start_engine
converge d4 120
status_has 30 "^folder $FOLDER in-sync "
grep -q "tw: the peer's index is another one now" "$LOG" || fail "d4: the new index ID was not noticed"
grep -q 'bep: Index, ' "$LOG" || fail "d4: no full Index after the peer started again"
echo "  d4: the peer started its index again: stored entries dropped, whole index taken"
stop_engine

# ---- d5 ----
printf 'damaged\n' >> "$(peerfile)"
start_engine
converge d5 90
status_has 30 "^folder $FOLDER in-sync "
grep -q "state: the peer's entries not used" "$LOG" || fail "d5: the damaged file was not refused"
grep -q 'bep: Index, ' "$LOG" || fail "d5: no full Index"
echo "  d5: a damaged .peer file: refused, whole index taken"
stop_engine
echo "PASS: delta host test"
