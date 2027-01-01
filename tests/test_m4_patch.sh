#!/bin/bash
# test_m4_patch.sh — shell cbash : chargement auto du builtin, attribution
# automatique (declare -C), sync automatique (prompt + non interactif).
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

# Pas de `enable -f` : cbash charge sharedvars.so automatiquement.
run_bash() {
    CBASH_SOCKET="$SOCK" CBASH_BUILTIN="$SHAREDVARS" "$BASH_BIN" \
        --noprofile --norc -c "$1"
}

# --version : GNU bash + ligne cbash avec la version et l'auteur.
CBASH_BIN="$(dirname "$BASH_BIN")/cbash"
[ -x "$CBASH_BIN" ] || CBASH_BIN="$BASH_BIN"
out=$("$CBASH_BIN" --version) || true
ck "$( printf '%s\n' "$out" | grep -q '^cbash 1\.0\.2@cloud4t0r$' && echo 0 || echo 1 )" \
   "cbash --version affiche cbash 1.0.2@cloud4t0r"
ck "$( printf '%s\n' "$out" | grep -q '^GNU bash, version ' && echo 0 || echo 1 )" \
   "cbash --version conserve la version GNU bash"

# Chargement automatique du builtin par CBASH_BUILTIN.
out=$(run_bash 'type shared_export shared_unset shared_status shared_list shared_reset') || true
ck "$( printf '%s\n' "$out" | grep -q 'shared_export is a shell builtin' && echo 0 || echo 1 )" \
   "builtin charge automatiquement"
ck "$( printf '%s\n' "$out" | grep -q 'shared_reset is a shell builtin' && echo 0 || echo 1 )" \
   "shared_reset charge automatiquement"

# shared_sync et shared_get ne sont pas proposés en cbash.
if run_bash 'type shared_sync' >/dev/null 2>&1; then
    ck 1 "shared_sync ne doit pas etre expose"
else
    ck 0 "shared_sync absent"
fi
if run_bash 'type shared_get' >/dev/null 2>&1; then
    ck 1 "shared_get ne doit pas etre expose"
else
    ck 0 "shared_get absent"
fi

out=$(run_bash 'declare -C FOO=bar; shared_list') || true
ck "$( printf '%s\n' "$out" | grep -qx 'FOO=bar' && echo 0 || echo 1 )" \
   "declare -C declenche le hook SET"

out=$(run_bash 'declare -C PDECL=bar; declare -p PDECL') || true
ck "$( printf '%s' "$out" | grep -q 'declare -C PDECL="bar"' && echo 0 || echo 1 )" \
   "declare -p affiche C"

out=$(run_bash 'declare -C FOO=bar; FOO=baz; shared_list') || true
ck "$( printf '%s\n' "$out" | grep -qx 'FOO=baz' && echo 0 || echo 1 )" \
   "affectation FOO=... declenche SET"

out=$(run_bash 'declare -C FOO=bar; unset FOO; shared_list') || true
ck "$( ! printf '%s\n' "$out" | grep -q '^FOO=' && echo 0 || echo 1 )" \
   "unset FOO declenche UNSET"

out=$(run_bash 'shared_export AUTO=init; AUTO=changed; shared_list') || true
ck "$( printf '%s\n' "$out" | grep -qx 'AUTO=changed' && echo 0 || echo 1 )" \
   "variable shared_export marquee cluster propage"

out=$(run_bash 'shared_export AUTO=init; shared_unset AUTO; shared_list') || true
ck "$( ! printf '%s\n' "$out" | grep -q '^AUTO=' && echo 0 || echo 1 )" \
   "shared_unset retire la variable de l'agent"

# Attributs orthogonaux : -C ne suppose pas -x ; -Cx exporte vers l'env.
out=$(run_bash 'declare -C NOEXP=one; env | grep "^NOEXP="') || true
ck "$( [ -z "$out" ] && echo 0 || echo 1 )" "declare -C seul n'exporte pas dans env"

out=$(run_bash 'declare -Cx EXP=one; env | grep "^EXP=one$"') || true
ck "$( [ "$out" = "EXP=one" ] && echo 0 || echo 1 )" "declare -Cx exporte dans env"

# Sync automatique dans un shell non interactif (-c).
run_bash 'shared_export REMOTE=fromagent' >/dev/null || true
out=$(run_bash 'printf "SYNC1=%s" "${REMOTE-unset}"') || true
ck "$( [ "$out" = "SYNC1=fromagent" ] && echo 0 || echo 1 )" \
   "sync automatique en -c recupere une valeur distante"

# Sync automatique dans un script stdin : mutation puis propagation.
out=$(printf 'printf "AUTO=%%s\\n" "${REMOTE-unset}"\nREMOTE=changed\necho DONE\n' | \
    CBASH_SOCKET="$SOCK" CBASH_BUILTIN="$SHAREDVARS" "$BASH_BIN" --noprofile --norc 2>/dev/null) || true
ck "$( printf '%s\n' "$out" | grep -qx 'AUTO=fromagent' && echo 0 || echo 1 )" \
   "sync automatique en script recupere la valeur"
out=$(run_bash 'printf "REMOTE=%s" "${REMOTE-unset}"') || true
ck "$( [ "$out" = "REMOTE=changed" ] && echo 0 || echo 1 )" \
   "affectation issue d'une sync auto propage"

# Tombe distante : un script voit la variable puis la voit disparaitre apres
# un unset fait par un autre cbash, sans commande de sync.
script="$TMP/tomb.sh"
cat >"$script" <<EOF
printf 'BEFORE=%s\n' "\${REMOTE-unset}"
CBASH_SOCKET="$SOCK" CBASH_BUILTIN="$SHAREDVARS" "$BASH_BIN" --noprofile --norc -c 'unset REMOTE'
printf 'AFTER=%s\n' "\${REMOTE-unset}"
EOF
out=$(CBASH_SOCKET="$SOCK" CBASH_BUILTIN="$SHAREDVARS" "$BASH_BIN" --noprofile --norc "$script") || true
ck "$( printf '%s\n' "$out" | grep -qx 'BEFORE=changed' && echo 0 || echo 1 )" \
   "script charge REMOTE avant la tombe"
ck "$( printf '%s\n' "$out" | grep -qx 'AFTER=unset' && echo 0 || echo 1 )" \
   "tombe distante retire la variable locale automatiquement"

# Hook de prompt : sans shared_sync ni PROMPT_COMMAND, le shell interactif
# synchronise avant la commande suivante.
run_bash 'shared_export REMOTE2=fromagent' >/dev/null || true
out=$(printf 'echo SYNC2=$REMOTE2\nexit\n' | \
    CBASH_SOCKET="$SOCK" CBASH_BUILTIN="$SHAREDVARS" "$BASH_BIN" \
    --noprofile --norc -i 2>/dev/null) || true
ck "$( printf '%s\n' "$out" | grep -qx 'SYNC2=fromagent' && echo 0 || echo 1 )" \
   "hook de prompt synchronise avant la commande"

# Sous-shell : hérite de l'attribut et propage.
run_bash 'declare -C G=one' >/dev/null || true
out=$(run_bash '( G=sub ); shared_list') || true
ck "$( printf '%s\n' "$out" | grep -qx 'G=sub' && echo 0 || echo 1 )" \
   "sous-shell herite et propage"

# declare +C retire l'attribut cluster : plus de propagation.
out=$(run_bash 'declare -C G=one; declare +C G; G=unshared; shared_list') || true
ck "$( printf '%s\n' "$out" | grep -qx 'G=one' && echo 0 || echo 1 )" \
   "declare +C coupe la propagation"

if run_bash 'declare -C -a ARR=(a b)' >/dev/null 2>"$TMP/err"; then
    ck 1 "declare -C -a doit echouer"
else
    ck 0 "declare -C -a refuse"
    grep -q 'cluster variables must be plain scalar' "$TMP/err" || ck 1 "message refus tableau"
fi

# Reset du cluster : confirmation obligatoire, efface agent + variables
# locales C du shell courant, et se propage aux autres shells.
if run_bash 'shared_reset' >/dev/null 2>"$TMP/err"; then
    ck 1 "shared_reset sans --yes doit echouer"
else
    ck 0 "shared_reset sans --yes refuse"
    grep -q 'shared_reset --yes' "$TMP/err" || ck 1 "usage shared_reset"
fi
out=$(run_bash 'declare -C RST=one; shared_reset --yes; printf "LOCAL=%s\n" "${RST-unset}"; shared_list') || true
ck "$( printf '%s\n' "$out" | grep -qx 'LOCAL=unset' && echo 0 || echo 1 )" \
   "shared_reset retire la variable locale C"
ck "$( ! printf '%s\n' "$out" | grep -q '^RST=' && echo 0 || echo 1 )" \
   "shared_reset vide la table de l'agent"

reset_script="$TMP/reset.sh"
cat >"$reset_script" <<EOF
shared_export TORST=initial
printf 'BEFORE=%s\n' "\${TORST-unset}"
CBASH_SOCKET="$SOCK" CBASH_BUILTIN="$SHAREDVARS" "$BASH_BIN" --noprofile --norc -c 'shared_reset --yes'
# Course possible : le NOTIFY du reset peut arriver apres le retour du shell
# enfant et avant le prompt suivant du shell parent. Ce sleep laisse le thread
# abonne de l'agent emettre la notification avant le hook de la commande
# suivante (qui declenche le sync). Sans ce delai le test etait flaky
# (echec constate une fois en CI sur pipeline 787).
sleep 0.5
printf 'AFTER=%s\n' "\${TORST-unset}"
EOF
out=$(CBASH_SOCKET="$SOCK" CBASH_BUILTIN="$SHAREDVARS" "$BASH_BIN" --noprofile --norc "$reset_script") || true
ck "$( printf '%s\n' "$out" | grep -qx 'BEFORE=initial' && echo 0 || echo 1 )" \
   "shell ouvert voit la variable avant reset distant"
ck "$( printf '%s\n' "$out" | grep -qx 'AFTER=unset' && echo 0 || echo 1 )" \
   "reset distant nettoie la variable locale au sync suivant"

# shared_status et erreurs de base.
out=$(run_bash 'shared_status') || true
ck "$( printf '%s' "$out" | grep -q '^max_seen=[0-9]* count=[0-9]* budget=[0-9]*$' && echo 0 || echo 1 )" \
   "shared_status"

if run_bash 'shared_export 1BAD=x' >/dev/null 2>"$TMP/err"; then
    ck 1 "nom invalide doit echouer"
else
    ck 0 "nom invalide refuse"
    grep -q "shared_export" "$TMP/err" || ck 1 "message d'erreur du nom invalide"
fi

if env -u CBASH_SOCKET CBASH_BUILTIN="$SHAREDVARS" "$BASH_BIN" \
        --noprofile --norc -c 'shared_export X=y' >/dev/null 2>"$TMP/err"; then
    ck 1 "CBASH_SOCKET absent doit echouer"
else
    ck 0 "CBASH_SOCKET absent refuse"
    grep -q "CBASH_SOCKET" "$TMP/err" || ck 1 "message CBASH_SOCKET absent"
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
