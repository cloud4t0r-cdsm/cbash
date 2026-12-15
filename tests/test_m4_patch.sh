#!/bin/bash
# test_m4_patch.sh — attribut declare -C + hook dans bash patché.
# shellcheck disable=SC2016,SC2329
set -u

BASH_BIN=${1:?chemin bash patché}
SHAREDVARS=${2:?chemin sharedvars.so compilé pour bash patché}
AGENT=${3:?chemin cdsm-agent}
TMP=$(mktemp -d /tmp/cbash-m4.XXXXXX)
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

run_bash() {
    CBASH_SOCKET="$SOCK" "$BASH_BIN" --noprofile --norc -c \
        "for b in shared_export shared_sync shared_get shared_unset shared_status shared_list; do enable -f '$SHAREDVARS' \"\$b\" || exit 90; done; $1"
}

# --version : GNU bash + ligne cbash avec la version et l'auteur.
CBASH_BIN="$(dirname "$BASH_BIN")/cbash"
[ -x "$CBASH_BIN" ] || CBASH_BIN="$BASH_BIN"
out=$("$CBASH_BIN" --version) || true
ck "$( printf '%s\n' "$out" | grep -q '^cbash 0\.1\.0@cloud4t0r$' && echo 0 || echo 1 )" \
   "cbash --version affiche cbash 0.1.0@cloud4t0r"
ck "$( printf '%s\n' "$out" | grep -q '^GNU bash, version ' && echo 0 || echo 1 )" \
   "cbash --version conserve la version GNU bash"

out=$(run_bash 'declare -C FOO=bar; shared_get FOO') || true
ck "$( [ "$out" = "bar" ] && echo 0 || echo 1 )" "declare -C declenche le hook SET"

out=$(run_bash 'declare -C FOO=bar; declare -p FOO') || true
ck "$( printf '%s' "$out" | grep -q 'declare -C FOO="bar"' && echo 0 || echo 1 )" "declare -p affiche C"

out=$(run_bash 'declare -C FOO=bar; FOO=baz; shared_get FOO') || true
ck "$( [ "$out" = "baz" ] && echo 0 || echo 1 )" "affectation FOO=... declenche SET"

out=$(run_bash 'declare -C FOO=bar; unset FOO; shared_get FOO') 2>/dev/null || true
ck "$( [ -z "$out" ] && echo 0 || echo 1 )" "unset FOO declenche UNSET"

out=$(run_bash 'shared_export AUTO=init; AUTO=changed; shared_get AUTO') || true
ck "$( [ "$out" = "changed" ] && echo 0 || echo 1 )" "variable shared_export marquee cluster propage"

# Attributs orthogonaux : -C ne suppose pas -x ; -Cx exporte vers l'env.
out=$(run_bash 'declare -C NOEXP=one; env | grep "^NOEXP="') || true
ck "$( [ -z "$out" ] && echo 0 || echo 1 )" "declare -C seul n'exporte pas dans env"

out=$(run_bash 'declare -Cx EXP=one; env | grep "^EXP=one$"') || true
ck "$( [ "$out" = "EXP=one" ] && echo 0 || echo 1 )" "declare -Cx exporte dans env"

# Hook de prompt : sans shared_sync ni PROMPT_COMMAND, le bash interactif
# patché synchronise avant la commande suivante.
run_bash 'shared_export REMOTE=fromagent' >/dev/null || true
out=$(printf "enable -f '%s' shared_export\necho SYNC1=\$REMOTE\nexit\n" "$SHAREDVARS" | \
    CBASH_SOCKET="$SOCK" "$BASH_BIN" --noprofile --norc -i 2>/dev/null) || true
ck "$( printf '%s\n' "$out" | grep -q '^SYNC1=fromagent$' && echo 0 || echo 1 )" \
   "hook de prompt synchronise avant la commande"

# Sous-shell : hérite de l'attribut et propage.
out=$(run_bash 'declare -C G=one; ( G=sub ); shared_get G') || true
ck "$( [ "$out" = "sub" ] && echo 0 || echo 1 )" "sous-shell herite et propage"

# declare +C retire l'attribut cluster : plus de propagation.
out=$(run_bash 'declare -C G=one; declare +C G; G=unshared; shared_get G') || true
ck "$( [ "$out" = "one" ] && echo 0 || echo 1 )" "declare +C coupe la propagation"

if run_bash 'declare -C -a ARR=(a b)' >/dev/null 2>"$TMP/err"; then
    ck 1 "declare -C -a doit echouer"
else
    ck 0 "declare -C -a refuse"
    grep -q 'cluster variables must be plain scalar' "$TMP/err" || ck 1 "message refus tableau"
fi

kill "$PID" 2>/dev/null || true
wait "$PID" 2>/dev/null || true
PID=""

if [ "$fails" -ne 0 ]; then
    echo "test_m4_patch : $fails FAIL / $checks assertions"
    cat "$LOG"
    exit 1
fi
echo "test_m4_patch : PASS ($checks assertions)"
exit 0
