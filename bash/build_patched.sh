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
PATCH_BASE="${PATCH_BASE:-https://ftp.gnu.org/gnu/bash/bash-5.3-patches}"
JOBS="${JOBS:-4}"

if [ ! -f "$ROOT/build/libcbashvars.a" ]; then
    echo "build_patched: lancer 'make' dans $ROOT avant" >&2
    exit 1
fi

rm -rf "$WORK"
mkdir -p "$WORK/gnu-patches"
cd "$WORK"

git clone --depth 1 --branch "$BASH_TAG" "$BASH_REPO" bash-5.3

i=1
while [ "$i" -le 15 ]; do
    n=$(printf '%03d' "$i")
    curl -fsS -o "gnu-patches/bash53-$n" "$PATCH_BASE/bash53-$n"
    patch -p0 -d bash-5.3 < "gnu-patches/bash53-$n"
    i=$((i + 1))
done

patch -p1 -d bash-5.3 < "$ROOT/bash/cbash-cluster.patch"

mkdir "$WORK/build"
(
    cd "$WORK/build"
    ../bash-5.3/configure --with-bash-malloc=no >/dev/null
    make -j"$JOBS" >/dev/null
)

cc -I"$ROOT/include" -std=c11 -Wall -Wextra -Werror \
    -I"$WORK/build" -I"$WORK/bash-5.3" \
    -I"$WORK/bash-5.3/include" -I"$WORK/bash-5.3/builtins" \
    -fPIC -shared "$ROOT/builtin/sharedvars.c" \
    -L"$ROOT/build" -lcbashvars -o "$WORK/sharedvars-bash53.so"

cat > "$WORK/paths.env" <<EOF
M4_BASH=$WORK/build/bash
M4_SHAREDVARS=$WORK/sharedvars-bash53.so
EOF
cat "$WORK/paths.env"
