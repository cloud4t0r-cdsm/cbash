#!/bin/sh
# ci/m4_coverage.sh — couverture gcov de builtin/sharedvars.c.
#
# À lancer APRÈS `M4_COVERAGE=1 sh bash/build_patched.sh` puis
# `make check-m4 M4_BASH="$M4_BASH" M4_SHAREDVARS="$M4_SHAREDVARS_COV"`
# (le shell patché charge le builtin instrumenté et chaque invocation écrit
# ses compteurs .gcda à côté du .gcno de la variante -cov).
#
# Sortie : tableau gcov (sharedvars.c + en-têtes inclus), écrit dans un
# répertoire temporaire pour ne pas polluer la racine.
# Variables : M4_WORKDIR (defaut /tmp/cbash-m4).
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${M4_WORKDIR:-/tmp/cbash-m4}"

GCNO=$(find "$WORK" -maxdepth 2 -name '*sharedvars*-cov*.gcno' | head -1)
if [ -z "$GCNO" ]; then
    echo "m4_coverage: aucun .gcno de variante -cov dans $WORK" >&2
    echo "rejouer build_patched.sh avec M4_COVERAGE=1." >&2
    exit 1
fi
if [ ! -f "${GCNO%.gcno}.gcda" ]; then
    echo "m4_coverage: aucun .gcda (${GCNO%.gcno}.gcda) : check-m4 avec M4_SHAREDVARS_COV n'a pas tourne." >&2
    exit 1
fi

TMP=$(mktemp -d "${TMPDIR:-/tmp}/cbash-m4-cov.XXXXXX")
trap 'rm -rf "$TMP"' EXIT INT TERM

( cd "$TMP" && gcov -b -o "$(dirname "$GCNO")" "$GCNO" >/dev/null 2>&1 || true )
if ! ls "$TMP"/*.gcov >/dev/null 2>&1; then
    echo "m4_coverage: gcov n'a produit aucun .gcov" >&2
    exit 1
fi

# gcov_summary.py filtre sur les sources du projet ; il affichera ici
# builtin/sharedvars.c et les en-têtes inclus (cbash_rpc.h, etc.).
python3 "$ROOT/ci/gcov_summary.py" "$ROOT" "$TMP"
