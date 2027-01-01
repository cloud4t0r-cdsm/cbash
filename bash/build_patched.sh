#!/bin/sh
# build_patched.sh — construit bash-5.3.15 patché cbash depuis Savannah.
#
# Étapes : clone tag bash-5.3, applique les patchs officiels GNU
# bash53-001..015, applique bash/cbash-cluster.patch, compile bash puis
# sharedvars.so contre les en-têtes patchés.
#
# Sortie : $M4_WORKDIR/paths.env contient M4_BASH et M4_SHAREDVARS.
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${M4_WORKDIR:-/tmp/cbash-m4}"
BASH_TAG="${BASH_TAG:-bash-5.3}"
BASH_REPO="${BASH_REPO:-https://git.savannah.gnu.org/git/bash.git}"
# Miroirs GNU de repli si ftp.gnu.org / ftpmirror.gnu.org sont inaccessibles.
# Surcharge : BASH_TARBALLS="url1 url2 ..." et PATCH_BASES="url1 url2 ...".
BASH_TARBALLS="${BASH_TARBALLS:-${BASH_TARBALL:-https://ftp.gnu.org/gnu/bash/bash-5.3.tar.gz} ${BASH_TARBALL_FALLBACK:-https://ftpmirror.gnu.org/bash/bash-5.3.tar.gz} https://ftp.fau.de/gnu/bash/bash-5.3.tar.gz https://mirror.ibcp.fr/pub/gnu/bash/bash-5.3.tar.gz https://mirror.dogado.de/gnu/bash/bash-5.3.tar.gz https://ftp.nluug.nl/gnu/bash/bash-5.3.tar.gz}"
PATCH_BASES="${PATCH_BASES:-${PATCH_BASE:-https://ftp.gnu.org/gnu/bash/bash-5.3-patches} ${PATCH_BASE_FALLBACK:-https://ftpmirror.gnu.org/bash/bash-5.3-patches} https://ftp.fau.de/gnu/bash/bash-5.3-patches https://mirror.ibcp.fr/pub/gnu/bash/bash-5.3-patches https://mirror.dogado.de/gnu/bash/bash-5.3-patches https://ftp.nluug.nl/gnu/bash/bash-5.3-patches}"
JOBS="${JOBS:-4}"

if [ ! -f "$ROOT/build/libcbashvars.a" ]; then
    echo "build_patched: lancer 'make' dans $ROOT avant" >&2
    exit 1
fi

rm -rf "$WORK"
mkdir -p "$WORK/gnu-patches"
cd "$WORK"

fetch_first() {
    _out="$1"
    _max="$2"
    shift 2
    for _url in "$@"; do
        if curl -fsSL --connect-timeout 8 --max-time "$_max" -o "$_out" "$_url" \
                && [ -s "$_out" ]; then
            return 0
        fi
        echo "build_patched: echec $_url" >&2
    done
    return 1
}

fetch_bash_tarball() {
    # shellcheck disable=SC2086
    fetch_first bash-5.3.tar.gz 180 $BASH_TARBALLS
    rm -rf bash-5.3
    mkdir bash-5.3
    tar -xzf bash-5.3.tar.gz -C bash-5.3 --strip-components=1
}

if [ "${BASH_TARBALL_ONLY:-0}" = "1" ]; then
    echo "build_patched: BASH_TARBALL_ONLY=1, tarball GNU (sans clone)" >&2
    fetch_bash_tarball
elif ! git clone --depth 1 --branch "$BASH_TAG" "$BASH_REPO" bash-5.3; then
    echo "build_patched: clone Savannah indisponible, repli tarball GNU" >&2
    rm -rf bash-5.3
    fetch_bash_tarball
fi

i=1
while [ "$i" -le 15 ]; do
    n=$(printf '%03d' "$i")
    # Construit la liste des URLs de patch à partir des bases de miroirs.
    set --
    # shellcheck disable=SC2086
    for _base in $PATCH_BASES; do
        set -- "$@" "$_base/bash53-$n"
    done
    fetch_first "gnu-patches/bash53-$n" 30 "$@"
    patch -p0 -d bash-5.3 < "gnu-patches/bash53-$n"
    i=$((i + 1))
done

if ! grep -q '^#define PATCHLEVEL 15$' bash-5.3/patchlevel.h; then
    echo "build_patched: patchlevel 15 attendu apres application des patchs GNU" >&2
    exit 1
fi

patch -p1 -d bash-5.3 < "$ROOT/bash/cbash-cluster.patch"

mkdir "$WORK/build"
(
    cd "$WORK/build"
    ../bash-5.3/configure --with-bash-malloc=no >/dev/null
    if [ -n "${BASH_TERMCAP_LIB:-}" ]; then
        # Liaison termcap/tinfo statique (RPM portable : pas de dépendance
        # versionnée libtinfo.so.6(...) propre à Debian).
        make -j"$JOBS" TERMCAP_LIB="$BASH_TERMCAP_LIB" >/dev/null
    else
        make -j"$JOBS" >/dev/null
    fi
)

cc -I"$ROOT/include" -std=c11 -Wall -Wextra -Werror \
    -I"$WORK/build" -I"$WORK/bash-5.3" \
    -I"$WORK/bash-5.3/include" -I"$WORK/bash-5.3/builtins" \
    -fPIC -shared "$ROOT/builtin/sharedvars.c" \
    -L"$ROOT/build" -lcbashvars -o "$WORK/sharedvars-bash53.so"

# Variante instrumentee ASan/UBSan du builtin (module compile avec libvars).
if [ "${SKIP_ASAN:-0}" != "1" ]; then
    cc -I"$ROOT/include" -std=c11 -Wall -Wextra -Werror \
        -I"$WORK/build" -I"$WORK/bash-5.3" \
        -I"$WORK/bash-5.3/include" -I"$WORK/bash-5.3/builtins" \
        -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined \
        -fPIC -shared "$ROOT/libvars/vars.c" "$ROOT/libvars/client.c" \
        "$ROOT/builtin/sharedvars.c" -o "$WORK/sharedvars-bash53-asan.so"
fi

# Variante instrumentee gcov du builtin (couverture de builtin/sharedvars.c
# via ci/m4_coverage.sh). Ne couvre que sharedvars.c : libcbashvars.a reste
# non instrumentee ici (couverte par ci/coverage.sh).
if [ "${M4_COVERAGE:-0}" = "1" ]; then
    cc -I"$ROOT/include" -std=c11 -Wall -Wextra -Werror \
        -I"$WORK/build" -I"$WORK/bash-5.3" \
        -I"$WORK/bash-5.3/include" -I"$WORK/bash-5.3/builtins" \
        --coverage -O2 -g -fPIC -shared "$ROOT/builtin/sharedvars.c" \
        -L"$ROOT/build" -lcbashvars -o "$WORK/sharedvars-bash53-cov.so"
fi

ln -sf bash "$WORK/build/cbash"

cat > "$WORK/paths.env" <<EOF
M4_BASH=$WORK/build/bash
M4_CBASH=$WORK/build/cbash
M4_SHAREDVARS=$WORK/sharedvars-bash53.so
M4_SHAREDVARS_ASAN=${WORK}/sharedvars-bash53-asan.so
M4_SHAREDVARS_COV=$WORK/sharedvars-bash53-cov.so
EOF
cat "$WORK/paths.env"
