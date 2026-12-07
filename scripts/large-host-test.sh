#!/bin/bash
# A large folder on this host, with an unmodified Syncthing: FILES small
# files in directories of 100, and BIG files of BIG_MB each, from the
# peer; then a change of 1% of the small files and one big file, and a
# reconnection (delta index). Reports times, the state file sizes and the
# engine's peak memory; fails when the sides differ.
#
#   FILES=15000 BIG=3 BIG_MB=200 scripts/large-host-test.sh
#
# Own peer (ports 22199/8429); everything under build/large-test, removed
# at the end (KEEP=1 keeps it). Not part of the regular host tests.
set -e
. "$(dirname "$0")/env.sh"
st_require HOST_OPENSSL
FILES=${FILES:-15000} BIG=${BIG:-3} BIG_MB=${BIG_MB:-200}
SYNCTHING_BIN=${TW_SYNCTHING_BIN:-$ST_ROOT/deps/downloads/syncthing-v2.1.7/syncthing-macos-arm64-v2.1.7/syncthing}
export SYNCTHING_BIN
W="$ST_ROOT/build/large-test"
PEERCTL="$ST_ROOT/scripts/st-peer.sh"
BIN="$ST_ROOT/build/host/stpoc"
LOG="$W/engine.log"
EPID=
pp() { ST_PEER_HOME="$W/peer" ST_PEER_PORT=22199 ST_PEER_GUI_PORT=8429 ST_PEER_FOLDER_TYPE=sendreceive \
       ST_PEER_FOLDER_ID=large-x ST_PEER_FOLDER_DIR="$W/peer-x" "$PEERCTL" "$@"; }
cleanup() {
    [ -n "$EPID" ] && kill -9 "$EPID" 2> /dev/null || true
    pp stop > /dev/null 2>&1 || true
    if [ "${KEEP:-0}" != 1 ]; then rm -rf "$W"; fi
}
trap cleanup EXIT
fail() { echo "FAIL: $*"; [ -f "$LOG" ] && tail -15 "$LOG"; exit 1; }
"$ST_ROOT/scripts/build.sh" host > /dev/null
pp stop > /dev/null 2>&1 || true
rm -rf "$W"
mkdir -p "$W/id" "$W/peer-x" "$W/local-x"
python3 - "$W/peer-x" "$FILES" "$BIG" "$BIG_MB" <<'PY'
import os, sys
root, files, big, mb = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4])
for i in range(files):
    d = os.path.join(root, "d%03d" % (i // 100))
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "f%05d.txt" % i), "w") as f:
        f.write("file %d\n" % i * (1 + i % 40))
for b in range(big):
    with open(os.path.join(root, "big%d.bin" % b), "wb") as f:
        for _ in range(mb):
            f.write(os.urandom(1 << 20))
PY
"$BIN" "$W/id.log" identity-create "$W/id" > /dev/null
ME=$(sed -n 's/.*identity: Device ID \([A-Z0-9-]*\).*/\1/p' "$W/id.log" | head -1)
pp init > /dev/null
pp start > /dev/null
pp share "$ME" aros-large > /dev/null
P=$(pp id)
cat > "$W/engine.conf" <<CONF
name aros-large
listen off
global-discovery off
relays off
local-announce off
upnp off
quic off

device p
  id $P
  address 127.0.0.1:22199

folder large-x
  path $W/local-x
  with p
  rescan 30
CONF
export STPOC_CONTROL="$W/control" STPOC_DISCOVERY_PORT=21940
list() { (cd "$1" && find . -type f ! -path './.stfolder*' ! -path './.stversions*' ! -name '.syncthing.*' ! -name '.stpoc-*' | LC_ALL=C sort | xargs shasum -a 256 2> /dev/null); }
converge() {
    local t0=$(date +%s)
    for _ in $(seq 1 $(($2 / 5))); do
        if [ "$("$BIN" ctl STATUS 2> /dev/null | grep -c '^folder large-x in-sync')" = 1 ] \
           && [ "$(list "$W/local-x" | shasum)" = "$(list "$W/peer-x" | shasum)" ]; then
            echo "  $1: both sides equal after $(( $(date +%s) - t0 )) s"
            return 0
        fi
        sleep 5
    done
    fail "$1: not equal after $2 s"
}
start_engine() { /usr/bin/time -l "$BIN" --log-max 20000000 "$LOG" engine "$W/id" "$W/engine.conf" >> "$W/console.txt" 2>> "$W/time.txt" & EPID=$!; }
stop_engine() {
    "$BIN" ctl STOP > /dev/null 2>&1 || true
    for _ in $(seq 1 120); do kill -0 "$EPID" 2> /dev/null || break; sleep 0.5; done
    EPID=
}
echo "large host test: $FILES files, $BIG x $BIG_MB MB"
pp scan > /dev/null 2>&1 || true
start_engine
converge first 3600
stop_engine
ls -la "$W/id"/state-*.txt* | awk '{print "  state file " $NF ": " $5 " bytes"}'
python3 - "$W/peer-x" "$FILES" <<'PY'
import os, sys
root, files = sys.argv[1], int(sys.argv[2])
for i in range(0, files, 100):
    with open(os.path.join(root, "d%03d" % (i // 100), "f%05d.txt" % i), "a") as f:
        f.write("changed\n")
with open(os.path.join(root, "big0.bin"), "r+b") as f:
    f.seek(5 << 20)
    f.write(os.urandom(4096))
PY
pp scan > /dev/null 2>&1 || true
sleep 5
start_engine
converge again 1800
grep -q 'tw: going on from the peer.s index' "$LOG" || fail "again: not resumed from the stored index"
echo "  again: $(grep -c 'bep: IndexUpdate, ' "$LOG") IndexUpdate(s) received, $(grep -c 'bep: Index, ' "$LOG") full Index"
stop_engine
grep 'maximum resident set size' "$W/time.txt" | awk '{print "  peak memory: " int($1/1048576) " MB"}'
echo "PASS: large host test"
