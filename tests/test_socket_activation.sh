#!/bin/bash
# test_socket_activation.sh — cdsm-agent recoit sa socket de systemd (LISTEN_FDS).
# Le RPC est teste directement en Python (pas de bash standard).
# shellcheck disable=SC2016,SC2329
set -u

AGENT=${1:?chemin cdsm-agent}
TMP=$(mktemp -d /tmp/cbash-sa.XXXXXX)
SOCK="$TMP/agent.sock"
LOG="$TMP/act.log"
SA_PID=""
fails=0
checks=0

ck() {
    checks=$((checks + 1))
    if [ "$1" -ne 0 ]; then
        echo "FAIL: $2"
        fails=$((fails + 1))
    fi
}

cleanup() {
    if [ -n "$SA_PID" ] && kill -0 "$SA_PID" 2>/dev/null; then
        kill "$SA_PID" 2>/dev/null || true
        wait "$SA_PID" 2>/dev/null || true
    fi
    pkill -f "cdsm-agent --socket $SOCK" 2>/dev/null || true
    rm -rf "$TMP"
}
trap cleanup EXIT

if ! command -v systemd-socket-activate >/dev/null 2>&1; then
    echo "test_socket_activation : SKIP (systemd-socket-activate absent)"
    exit 0
fi

systemd-socket-activate --now -l "$SOCK" "$AGENT" --socket "$SOCK" >"$LOG" 2>&1 &
SA_PID=$!
for _ in $(seq 1 100); do
    [ -S "$SOCK" ] && break
    sleep 0.05
done
if [ ! -S "$SOCK" ]; then
    echo "FAIL: socket non cree par systemd-socket-activate"
    cat "$LOG"
    exit 1
fi
sleep 0.3

out=$(python3 - "$SOCK" <<'PY'
import socket, struct, sys

sock_path = sys.argv[1]
HDR = struct.Struct("<IHHI")
MAGIC, VERSION = 0x31425243, 1
PING, SET, GET = 1, 2, 4

def recv_exact(s, n):
    buf = b""
    while len(buf) < n:
        b = s.recv(n - len(buf))
        if not b:
            raise RuntimeError("ferme")
        buf += b
    return buf

def call(s, typ, payload=b""):
    s.sendall(HDR.pack(MAGIC, VERSION, typ, len(payload)) + payload)
    magic, ver, rtype, length = HDR.unpack(recv_exact(s, 12))
    body = recv_exact(s, length)
    st = struct.unpack("<i", body[:4])[0]
    if (magic, ver, rtype) != (MAGIC, VERSION, typ) or st != 0:
        raise RuntimeError(f"rpc type={typ} st={st}")
    return body[4:]

s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.connect(sock_path)
call(s, PING)
name = b"SYS"
assert call(s, SET, struct.pack("<H", len(name)) + name +
            struct.pack("<I", 2) + b"ok")
body = call(s, GET, struct.pack("<H", len(name)) + name)
assert body[0] == 0
vlen = struct.unpack_from("<I", body, 12)[0]
assert body[20:20 + vlen] == b"ok"
s.close()
print("ok")
PY
) || true
ck "$( [ "$out" = "ok" ] && echo 0 || echo 1 )" "agent active par socket systemd sert le RPC"
grep -q 'socket active par systemd' "$LOG" || ck 1 "log d'activation systemd"
grep -q 'group=' "$LOG" || ck 1 "log de demarrage"

kill "$SA_PID" 2>/dev/null || true
wait "$SA_PID" 2>/dev/null || true
SA_PID=""

if [ "$fails" -ne 0 ]; then
    echo "test_socket_activation : $fails FAIL / $checks assertions"
    cat "$LOG"
    exit 1
fi
echo "test_socket_activation : PASS ($checks assertions)"
exit 0
