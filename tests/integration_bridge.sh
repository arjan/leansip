#!/usr/bin/env bash
# leansipd with a profile bridge, against a real leansipd and stand-ins for baresip and the
# bridge (no network, no SIP):
#
#  1. A daemon the dialer started (--ui-owned) accepts the dialer's leansipd_bind while it is
#     still waiting for the bridge's READY, and so stays up past the bind grace period
#     (regression: binding used to be refused during the wait, and the daemon quit).
#  2. The bridge gets the profile in LEANSIP_* plus its env table; READY becomes BRIDGE_READY.
#  3. Closing the dialer's connection stops the daemon and the bridge.
#  4. SIGTERM during the READY wait stops the daemon and the bridge.
#
#   integration_bridge.sh <dir with leansipd>
set -euo pipefail

BIN=${1:?usage: integration_bridge.sh <bin dir>}
T=$(mktemp -d)
D1= D2= DIALER=
cleanup() {
    for p in $D1 $D2 $DIALER; do kill "$p" 2>/dev/null || true; done
    for f in "$T"/bridge-*.pid; do [ -f "$f" ] && kill "$(cat "$f")" 2>/dev/null || true; done
    rm -rf "$T"
}
trap cleanup EXIT
fail() {
    echo "FAIL: $*" >&2
    for l in "$T"/run/leansip-*/leansipd.log; do [ -f "$l" ] && { echo "--- $l" >&2; tail -30 "$l" >&2; }; done
    exit 1
}
alive() { kill -0 "$1" 2>/dev/null; }
waitfor() { # seconds command...
    local n=$(( $1 * 10 )); shift
    for _ in $(seq "$n"); do "$@" && return 0; sleep 0.1; done
    return 1
}

export XDG_RUNTIME_DIR="$T/run"
mkdir -m 700 "$XDG_RUNTIME_DIR"
unset LEANSIP_PROFILE

# baresip stand-in: leansipd only needs a process; nothing answers ctrl_tcp.
printf '#!/bin/sh\nexec sleep 600\n' >"$T/baresip"
# bridge stand-in: records its pid and environment, says READY after $1 seconds (never if 0).
cat >"$T/bridge" <<'EOF'
#!/bin/sh
echo $$ >"$BRIDGE_DIR/bridge-$LEANSIP_PROFILE.pid"
env | grep -E '^(LEANSIP_|EXTRA=)' | sort >"$BRIDGE_DIR/bridge-$LEANSIP_PROFILE.env"
echo "starting as $LEANSIP_AUTH_USER"
trap 'exit 0' TERM
if [ "$1" != 0 ]; then sleep "$1"; echo "READY sip=127.0.0.1:5999"; fi
while :; do sleep 1; done
EOF
chmod +x "$T/baresip" "$T/bridge"
export LEANSIP_BARESIP="$T/baresip"

CONFIG="$T/leansip.toml"
cat >"$CONFIG" <<EOF
[profiles.slow]
aor = "sip:alice@bridge.local"
auth_user = "demo@example.com"
password = "s3cret"
outbound = "sip:127.0.0.1:5999"
[profiles.slow.bridge]
command = ["$T/bridge", "3"]
env = { BRIDGE_DIR = "$T", EXTRA = "x" }
ready_timeout = 20

[profiles.never]
aor = "sip:never@bridge.local"
[profiles.never.bridge]
command = ["$T/bridge", "0"]
env = { BRIDGE_DIR = "$T" }
ready_timeout = 60
EOF
chmod 600 "$CONFIG"

# The dialer: leansipd_hello ui + leansipd_bind as soon as the socket is there, then hold the
# connection until stdin closes. Writes the bind reply to $2.
cat >"$T/dialer.py" <<'EOF'
import json, socket, sys
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
buf = b""
def call(cmd, params, token):
    global buf
    body = json.dumps({"command": cmd, "params": params, "token": token}).encode()
    s.sendall(b"%d:%s," % (len(body), body))
    while True:  # replies and events are netstrings; return the reply with our token
        while b":" not in buf or len(buf) < buf.index(b":") + 1 + int(buf[:buf.index(b":")]) + 1:
            chunk = s.recv(65536)
            if not chunk:
                sys.exit("connection closed")
            buf += chunk
        n = buf.index(b":"); size = int(buf[:n])
        msg = json.loads(buf[n + 1:n + 1 + size]); buf = buf[n + 2 + size:]
        if msg.get("token") == token:
            return msg
call("leansipd_hello", "ui", "1")
r = call("leansipd_bind", "", "2")
open(sys.argv[2], "w").write(json.dumps(r))
sys.stdin.read()  # hold the connection
EOF

# --- 1-3: dialer-owned daemon, bound during the READY wait ----------------------------------
"$BIN/leansipd" --profile slow --config "$CONFIG" --ui-owned >/dev/null 2>&1 &
D1=$!
sock="$XDG_RUNTIME_DIR/leansip-slow/leansipd.sock"
waitfor 5 test -S "$sock" || fail "no socket"
mkfifo "$T/hold"
python3 "$T/dialer.py" "$sock" "$T/bound" <"$T/hold" &
DIALER=$!
exec 3>"$T/hold" # keeps the dialer's stdin (and so its connection) open
waitfor 5 test -s "$T/bound" || fail "no bind reply"
grep -q '"ok": true' "$T/bound" || fail "bind refused during the READY wait: $(cat "$T/bound")"
test -f "$T/bridge-slow.pid" || fail "bridge not started before the bind"
grep -q READY "$XDG_RUNTIME_DIR/leansip-slow/leansipd.log" && fail "bound only after READY: the test did not hit the wait"

# Past the 10 s bind grace period the daemon must still be up.
sleep 12
alive "$D1" || fail "daemon exited although the dialer bound"
grep -q "never attached" "$XDG_RUNTIME_DIR/leansip-slow/leansipd.log" && fail "daemon thinks the dialer never attached"
grep -q "BRIDGE_READY\|bridge: READY" "$XDG_RUNTIME_DIR/leansip-slow/leansipd.log" || fail "READY not seen"

env_file="$T/bridge-slow.env"
grep -qx 'LEANSIP_AOR=sip:alice@bridge.local' "$env_file" || fail "LEANSIP_AOR: $(cat "$env_file")"
grep -qx 'LEANSIP_AUTH_USER=demo@example.com' "$env_file" || fail "LEANSIP_AUTH_USER"
grep -qx 'LEANSIP_PASSWORD=s3cret' "$env_file" || fail "LEANSIP_PASSWORD"
grep -qx 'LEANSIP_OUTBOUND=sip:127.0.0.1:5999' "$env_file" || fail "LEANSIP_OUTBOUND"
grep -qx 'LEANSIP_PROFILE=slow' "$env_file" || fail "LEANSIP_PROFILE"
grep -qx 'EXTRA=x' "$env_file" || fail "env table"
grep -q 's3cret' "$XDG_RUNTIME_DIR/leansip-slow/leansipd.log" && fail "password in the log"

# Dialer closes: daemon and bridge stop.
bridge1=$(cat "$T/bridge-slow.pid")
exec 3>&-
waitfor 10 sh -c "! kill -0 $D1 2>/dev/null" || fail "daemon still running after the dialer closed"
waitfor 5 sh -c "! kill -0 $bridge1 2>/dev/null" || fail "bridge still running after the daemon stopped"
D1= DIALER=

# --- 4: SIGTERM while waiting for READY -----------------------------------------------------
"$BIN/leansipd" --profile never --config "$CONFIG" >/dev/null 2>&1 &
D2=$!
waitfor 5 test -f "$T/bridge-never.pid" || fail "second bridge not started"
bridge2=$(cat "$T/bridge-never.pid")
kill -TERM "$D2"
waitfor 8 sh -c "! kill -0 $D2 2>/dev/null" || fail "daemon ignored SIGTERM during the READY wait"
waitfor 5 sh -c "! kill -0 $bridge2 2>/dev/null" || fail "bridge left running after SIGTERM during the wait"
D2=
echo "integration_bridge: ok"
