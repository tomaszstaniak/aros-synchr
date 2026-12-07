#!/bin/bash
# What 0.4 adds, on this host, against an unmodified Syncthing:
#
#   v1  names outside ASCII both ways (UTF-8 disk here: nothing converted)
#   v2  .stignore here: ignored files are not sent, the peer's ignored
#       names are not taken; a file that becomes ignored is not deleted
#       on the peer
#   v3  old versions: a file the peer changes or deletes is kept in
#       .stversions as name~YYYYMMDD-HHMMSS.ext, the newest 2 of each
#   v4  a send-only folder: our files go, the peer's changes are not taken
#   v5  a receive-only folder: the peer's files come, ours are not sent; a
#       newer version from the peer replaces our change, which is kept as
#       a conflict copy
#
#   scripts/v04-host-test.sh      (builds build/host/stpoc-asan)
#
# Own peer (ports 22188/8418), the engine listens on 22189; everything
# under build/v04-test, removed at the end (KEEP=1 keeps it).
set -e
. "$(dirname "$0")/env.sh"
st_require HOST_OPENSSL
SYNCTHING_BIN=${TW_SYNCTHING_BIN:-$ST_ROOT/deps/downloads/syncthing-v2.1.7/syncthing-macos-arm64-v2.1.7/syncthing}
[ -x "$SYNCTHING_BIN" ] || { echo "no Syncthing binary at $SYNCTHING_BIN (set TW_SYNCTHING_BIN)" >&2; exit 2; }
export SYNCTHING_BIN
W="$ST_ROOT/build/v04-test"
PEERCTL="$ST_ROOT/scripts/st-peer.sh"
BIN="$ST_ROOT/build/host/stpoc-asan"
LOG="$W/engine.log"
EPID=
pp() { # FOLDER-LETTER COMMAND...
    local f=$1
    shift
    ST_PEER_HOME="$W/peer" ST_PEER_PORT=22188 ST_PEER_GUI_PORT=8418 ST_PEER_FOLDER_TYPE=sendreceive \
        ST_PEER_FOLDER_ID=v04-$f ST_PEER_FOLDER_LABEL=v04-$f ST_PEER_FOLDER_DIR="$W/peer-$f" "$PEERCTL" "$@"
}

cleanup() {
    [ -n "$EPID" ] && kill -9 "$EPID" 2> /dev/null || true
    pp v stop > /dev/null 2>&1 || true
    if [ "${KEEP:-0}" != 1 ]; then rm -rf "$W"; fi
}
trap cleanup EXIT
fail() { echo "FAIL: $*"; [ -f "$LOG" ] && tail -25 "$LOG"; exit 1; }

SRCS=$(sed -n '/^stpoc)/,/;;/p' "$ST_ROOT/scripts/build.sh" | grep -o '\$ST_ROOT/src/[a-z0-9]*\.c' | sed "s#\$ST_ROOT#$ST_ROOT#")
cc -std=c99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -D_POSIX_C_SOURCE=200809L -DNET_TEST_HOOKS -I"$HOST_OPENSSL/include" $SRCS -L"$HOST_OPENSSL/lib" -lssl -lcrypto -o "$BIN"

pp v stop > /dev/null 2>&1 || true
rm -rf "$W"
mkdir -p "$W/id" "$W/peer-v" "$W/peer-s" "$W/peer-r" "$W/local-v/cache" "$W/local-s" "$W/local-r"
printf 'one\n' > "$W/peer-v/a.txt"
printf 'bee\n' > "$W/peer-v/b.txt"
printf 'polish here\n' > "$W/local-v/gęś.txt"
printf '// test patterns\n*.tmp\n/cache\n' > "$W/local-v/.stignore"
printf 'scratch\n' > "$W/local-v/x.tmp"
printf 'cached\n' > "$W/local-v/cache/y.txt"
printf 'kept\n' > "$W/local-v/later.dat"
printf 'from the peer\n' > "$W/peer-s/s-peer.txt"
printf 'made here\n' > "$W/local-s/s-local.txt"
printf 'peer one\n' > "$W/peer-r/r1.txt"
"$BIN" "$W/id.log" identity-create "$W/id" > /dev/null || fail "identity"
ME=$(sed -n 's/.*identity: Device ID \([A-Z0-9-]*\).*/\1/p' "$W/id.log" | head -1)
[ -n "$ME" ] || fail "identity"
echo "0.4 host test, peer $("$SYNCTHING_BIN" --version | cut -d' ' -f1-2)"

pp v init > /dev/null
pp v start > /dev/null
for f in v s r; do pp $f share "$ME" aros-v04 > /dev/null; done
pp v api PATCH "/rest/config/devices/$ME" '{"addresses":["tcp://127.0.0.1:22189"]}' > /dev/null
P=$(pp v id)

cat > "$W/engine.conf" << EOF
name aros-v04
listen 22189
global-discovery off
relays off
local-announce off
upnp off
quic off

device p
  id $P
  address 127.0.0.1:22188

folder v04-v
  path $W/local-v
  with p
  rescan 2
  versions 2

folder v04-s
  path $W/local-s
  with p
  rescan 2
  type send-only

folder v04-r
  path $W/local-r
  with p
  rescan 2
  type receive-only
EOF
export STPOC_CONTROL="$W/control"
export STPOC_DISCOVERY_PORT=21934
"$BIN" --log-max 8000000 "$LOG" engine "$W/id" "$W/engine.conf" >> "$W/console.txt" 2>&1 &
EPID=$!

wait_for() { # SECONDS DESCRIPTION COMMAND...
    local s=$1 d=$2
    shift 2
    for _ in $(seq 1 $((s * 2))); do
        "$@" && return 0
        sleep 0.5
    done
    fail "$d (after $s s)"
}
has() { [ -f "$1" ] && [ "$(cat "$1")" = "$2" ]; }
peerscan() { pp "$1" scan > /dev/null; }

# ---- v1 + v2: the first exchange ----
wait_for 90 "the peer's files did not arrive" has "$W/local-v/a.txt" one
wait_for 30 "b.txt did not arrive" has "$W/local-v/b.txt" bee
wait_for 30 "the Polish name did not reach the peer" has "$W/peer-v/gęś.txt" "polish here"
wait_for 30 "later.dat did not reach the peer" has "$W/peer-v/later.dat" kept
printf 'from the peer, Polish\n' > "$W/peer-v/zażółć.txt"
mkdir -p "$W/peer-v/Środa"
printf 'in a directory\n' > "$W/peer-v/Środa/plik.txt"
peerscan v
wait_for 30 "zażółć.txt did not arrive" has "$W/local-v/zażółć.txt" "from the peer, Polish"
wait_for 30 "Środa/plik.txt did not arrive" has "$W/local-v/Środa/plik.txt" "in a directory"
echo "  v1: names outside ASCII both ways"
sleep 3
[ ! -e "$W/peer-v/x.tmp" ] || fail "v2: the ignored x.tmp reached the peer"
[ ! -e "$W/peer-v/cache" ] || fail "v2: the ignored cache directory reached the peer"
[ ! -e "$W/peer-v/.stignore" ] || fail "v2: .stignore reached the peer"
printf 'peer scratch\n' > "$W/peer-v/z.tmp"
peerscan v
sleep 5
[ ! -e "$W/local-v/z.tmp" ] || fail "v2: the peer's ignored z.tmp was taken"
# later.dat becomes ignored: not deleted on the peer
printf '// test patterns\n*.tmp\n/cache\nlater.dat\n' > "$W/local-v/.stignore"
sleep 6
peerscan v
sleep 3
has "$W/peer-v/later.dat" kept || fail "v2: a file that became ignored here was deleted on the peer"
grep -q 'later.dat" is ignored now' "$LOG" || fail "v2: later.dat not announced as ignored"
echo "  v2: ignored files neither sent nor taken; one that became ignored stays on the peer"

# ---- v3: versions ----
printf 'two\n' > "$W/peer-v/a.txt"
peerscan v
wait_for 30 "a.txt two did not arrive" has "$W/local-v/a.txt" two
ls "$W"/local-v/.stversions/a~????????-??????.txt > /dev/null 2>&1 || fail "v3: no old version of a.txt"
grep -qx one "$W"/local-v/.stversions/a~*.txt || fail "v3: the old version does not hold the old content"
for c in three four; do
    sleep 1.2
    printf '%s\n' "$c" > "$W/peer-v/a.txt"
    peerscan v
    wait_for 30 "a.txt $c did not arrive" has "$W/local-v/a.txt" "$c"
done
n=$(ls "$W"/local-v/.stversions/a~*.txt | wc -l | tr -d ' ')
[ "$n" = 2 ] || fail "v3: $n old versions of a.txt kept, 2 expected"
grep -qx three "$W"/local-v/.stversions/a~*.txt || fail "v3: the newest old version (three) is not kept"
! grep -qx one "$W"/local-v/.stversions/a~*.txt || fail "v3: the oldest version was not removed"
rm "$W/peer-v/b.txt"
peerscan v
wait_for 30 "b.txt not deleted here" test ! -e "$W/local-v/b.txt"
grep -qx bee "$W"/local-v/.stversions/b~*.txt || fail "v3: the deleted b.txt is not kept"
sleep 3
[ ! -e "$W/peer-v/.stversions" ] || fail "v3: .stversions reached the peer"
echo "  v3: replaced and deleted files kept in .stversions, newest 2 per file"

# ---- v4: send-only ----
wait_for 30 "s-local.txt did not reach the peer" has "$W/peer-s/s-local.txt" "made here"
sleep 3
[ ! -e "$W/local-s/s-peer.txt" ] || fail "v4: a send-only folder took the peer's file"
printf 'changed on the peer\n' > "$W/peer-s/s-local.txt"
peerscan s
sleep 6
has "$W/local-s/s-local.txt" "made here" || fail "v4: a send-only folder took the peer's change"
grep -q 'not taken: the folder is send-only' "$LOG" || fail "v4: no line about the change not taken"
echo "  v4: send-only: ours sent, the peer's file and change not taken"

# ---- v5: receive-only ----
wait_for 30 "r1.txt did not arrive" has "$W/local-r/r1.txt" "peer one"
printf 'made here\n' > "$W/local-r/r-local.txt"
printf 'changed here\n' > "$W/local-r/r1.txt"
sleep 6
peerscan r
sleep 3
[ ! -e "$W/peer-r/r-local.txt" ] || fail "v5: a receive-only folder sent a new file"
has "$W/peer-r/r1.txt" "peer one" || fail "v5: a receive-only folder sent a change"
printf 'peer two\n' > "$W/peer-r/r1.txt"
peerscan r
wait_for 30 "the peer's newer r1.txt did not arrive" has "$W/local-r/r1.txt" "peer two"
grep -qx 'changed here' "$W"/local-r/r1.sync-conflict-*.txt 2> /dev/null || fail "v5: our change is not kept as a conflict copy"
sleep 3
ls "$W"/peer-r/r1.sync-conflict-* > /dev/null 2>&1 && fail "v5: the conflict copy reached the peer"
echo "  v5: receive-only: ours not sent; the peer's newer version replaced our change, kept as a conflict copy"

"$BIN" ctl STOP > /dev/null 2>&1 || true
for _ in $(seq 1 60); do kill -0 "$EPID" 2> /dev/null || break; sleep 0.5; done
kill -0 "$EPID" 2> /dev/null && fail "the engine did not stop"
EPID=
grep -q 'RESULT PASS STOPPED\|PASS STOPPED' "$W/console.txt" "$LOG" || fail "the engine did not end with PASS STOPPED"
echo "PASS: 0.4 host test"
