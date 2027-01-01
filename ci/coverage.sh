#!/bin/sh
# ci/coverage.sh — couverture de lignes (gcov) de cbash.
#
# Mesure : test_vars (check), test_client (check-client), test_agent,
# test_socket_activation et test_transport (check-transport) sur un build
# instrumente dans build-cov/. check-auth n'est lance que si root (UID 0).
# check-m4 (shell cbash patche) n'est pas execute ici : builtin/sharedvars.so
# reste donc a 0 % tant que le shell patche n'est pas construit (couvert par
# le job CI m4-bash-patch-job).
#
# Sortie : tableau par fichier + total sur stdout.
# Variables : CDSM_COV_BUILD (defaut build-cov), CDSM_COV_KEEP (defaut 0 :
#             supprime le build a la fin), CDSM_DIR (defaut ../libcdsm),
#             JOBS (defaut 4).
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

# En CI, le clone de libcdsm est dans $LIBDSM_DIR (../libcdsm-$CI_JOB_ID).
CDSM_DIR="${CDSM_DIR:-${LIBDSM_DIR:-../libcdsm}}"
# Chemin relatif a la racine (le Makefile prefixe ./ pour lancer les binaires).
BUILD="${CDSM_COV_BUILD:-build-cov}"

run_make() {
    make CDSM_DIR="$CDSM_DIR" BUILD="$BUILD" \
        CFLAGS="--coverage -O2 -g" LDFLAGS="--coverage" "$@"
}

if [ ! -x "$CDSM_DIR/build/src/.libs/libcdsm.so" ] && [ ! -x "$CDSM_DIR/build/src/.libs/libcdsm.so.1" ]; then
    echo "libcdsm non construit dans $CDSM_DIR/build : lancer make libcdsm d'abord." >&2
    exit 1
fi

mkdir -p "$BUILD"
run_make -j"${JOBS:-4}" all
run_make check
run_make check-client
run_make check-agent
run_make check-socket
run_make check-transport

if [ "$(id -u)" = "0" ]; then
    run_make check-auth
else
    echo "check-auth ignore (root requis)."
fi

if ! find "$BUILD" -name '*.gcda' | grep -q .; then
    echo "aucun fichier .gcda : la couverture n'a pas ete instrumentee." >&2
    exit 1
fi

# gcov resout les chemins Source: (ex. libvars/vars.c) depuis son repertoire
# courant : on cree un repertoire temporaire avec des liens vers les sources
# du projet pour obtenir les .gcov complets sans polluer la racine.
GCOV_DIR=$(mktemp -d "${TMPDIR:-/tmp}/cbash-cov.XXXXXX")
trap 'rm -rf "$GCOV_DIR"' EXIT INT TERM
for d in libvars agent builtin include; do
    ln -s "$ROOT/$d" "$GCOV_DIR/$d"
done
for g in "$ROOT/$BUILD"/*.gcno; do
    [ -e "$g" ] || continue
    ( cd "$GCOV_DIR" && gcov -b -o "$ROOT/$BUILD" "$g" >/dev/null 2>&1 || true )
done

python3 "$ROOT/ci/gcov_summary.py" "$ROOT" "$GCOV_DIR"
rm -rf "$GCOV_DIR"
trap - EXIT INT TERM

if [ "${CDSM_COV_KEEP:-0}" != "1" ]; then
    rm -rf "$BUILD"
fi
