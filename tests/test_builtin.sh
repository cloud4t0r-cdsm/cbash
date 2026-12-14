#!/bin/bash
# test_builtin.sh — builtin chargeable cbash (M0, mono-machine).
# shellcheck disable=SC2016,SC2329
set -u

AGENT=${1:?chemin cdsm-agent}
BUILTIN=${2:?chemin sharedvars.so}
TMP=$(mktemp -d /tmp/cbash-builtin.XXXXXX)
SOCK="$TMP/agent.sock"
LOG="$TMP/agent.log"
PID=""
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
    if [ -n "$PID" ] && kill -0 "$PID" 2>/dev/null; then
        kill "$PID" 2>/dev/null || true
        wait "$PID" 2>/dev/null || true
    fi
    rm -rf "$TMP"
}
trap cleanup EXIT

"$AGENT" --socket "$SOCK" >"$LOG" 2>&1 &
PID=$!
for _ in $(seq 1 100); do
    [ -S "$SOCK" ] && break
    sleep 0.05
done
if [ ! -S "$SOCK" ]; then
    echo "FAIL: socket agent non cree"
    cat "$LOG"
    exit 1
fi

run_shell() {
    CBASH_SOCKET="$SOCK" bash --noprofile --norc -c \
        "for b in shared_export shared_sync shared_get shared_unset shared_status shared_list; do enable -f '$BUILTIN' \"\$b\"; done; $1"
}

out=$(run_shell 'shared_export FOO=bar; printf "%s" "$FOO"') || true
ck "$( [ "$out" = "bar" ] && echo 0 || echo 1 )" "shared_export met la variable locale"

out=$(run_shell 'shared_export FOO=bar; env | grep -c "^FOO=bar$"') || true
ck "$( [ "$out" = "1" ] && echo 0 || echo 1 )" "shared_export exporte dans l'environnement"

out=$(run_shell 'shared_sync; printf "%s" "$FOO"') || true
ck "$( [ "$out" = "bar" ] && echo 0 || echo 1 )" "shared_sync recupere la valeur d'un autre shell"

run_shell 'shared_export FOO=baz; shared_export BAR=qux' >/dev/null || true
out=$(run_shell 'shared_sync; printf "%s:%s" "$FOO" "$BAR"') || true
ck "$( [ "$out" = "baz:qux" ] && echo 0 || echo 1 )" "shared_sync multi-variables"

out=$(run_shell 'shared_get FOO') || true
ck "$( [ "$out" = "baz" ] && echo 0 || echo 1 )" "shared_get"

out=$(run_shell 'shared_status') || true
printf '%s' "$out" | grep -q '^max_seen=[0-9]* count=[0-9]* budget=[0-9]*$' || ck 1 "shared_status"

out=$(run_shell 'shared_list') || true
printf '%s\n' "$out" | grep -qx 'FOO=baz' || ck 1 "shared_list FOO"
printf '%s\n' "$out" | grep -qx 'BAR=qux' || ck 1 "shared_list BAR"

run_shell 'shared_unset FOO' >/dev/null || true
out=$(run_shell 'shared_get FOO' 2>/dev/null || true)
ck "$( [ -z "$out" ] && echo 0 || echo 1 )" "shared_unset puis shared_get echoue"
out=$(run_shell 'shared_sync; printf "%s" "${FOO-unset}"') || true
ck "$( [ "$out" = "unset" ] && echo 0 || echo 1 )" "shared_sync ne ressuscite pas FOO"

if run_shell 'shared_export 1BAD=x' >/dev/null 2>"$TMP/err"; then
    ck 1 "nom invalide doit echouer"
else
    ck 0 "nom invalide refuse"
    grep -q "shared_export" "$TMP/err" || ck 1 "message d'erreur du nom invalide"
fi

if env -u CBASH_SOCKET bash --noprofile --norc -c \
        "enable -f '$BUILTIN' shared_export; shared_export X=y" >/dev/null 2>"$TMP/err"; then
    ck 1 "CBASH_SOCKET absent doit echouer"
else
    ck 0 "CBASH_SOCKET absent refuse"
    grep -q "CBASH_SOCKET" "$TMP/err" || ck 1 "message CBASH_SOCKET absent"
fi

if CBASH_SOCKET="$TMP/absent.sock" bash --noprofile --norc -c \
        "enable -f '$BUILTIN' shared_export; shared_export X=y" >/dev/null 2>"$TMP/err"; then
    ck 1 "agent absent doit echouer"
else
    ck 0 "agent absent refuse"
    grep -q "connexion" "$TMP/err" || ck 1 "message agent absent"
fi

kill "$PID" 2>/dev/null || true
wait "$PID" 2>/dev/null || true
PID=""
ck "$( [ ! -e "$SOCK" ] && echo 0 || echo 1 )" "socket retire a l'arret"

if [ "$fails" -ne 0 ]; then
    echo "test_builtin : $fails FAIL / $checks assertions"
    cat "$LOG"
    exit 1
fi
echo "test_builtin : PASS ($checks assertions)"
exit 0
