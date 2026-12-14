#!/bin/bash
# test_socket_activation.sh — cdsm-agent recoit sa socket de systemd (LISTEN_FDS).
# shellcheck disable=SC2016,SC2329
set -u

AGENT=${1:?chemin cdsm-agent}
BUILTIN=${2:?chemin sharedvars.so}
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

out=$(CBASH_SOCKET="$SOCK" bash --noprofile --norc -c \
    "enable -f '$BUILTIN' shared_export; enable -f '$BUILTIN' shared_get; shared_export SYS=ok; shared_get SYS") || true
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
