#!/bin/sh
# ci/build_portable_rpm.sh — RPM x86_64 portable de cbash (baseline Debian 11 / glibc 2.31).
#
# Compile libcdsm (OpenSSL/zlib statiques) + cbash dans un conteneur Debian 11
# (buildpack-deps:bullseye, sans APT), puis empaquette le RPM sur l'hôte avec
# rpmbuild via un staging prébuilt.
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
VERSION="$(tr -d '\r\n' < VERSION)"
if [ -z "$VERSION" ]; then
    echo "build_portable_rpm: VERSION vide" >&2
    exit 1
fi
CDSM_DIR="${CDSM_DIR:-$ROOT/../libcdsm}"
CDSM_DIR="$(cd "$CDSM_DIR" && pwd)"
if [ ! -f "$CDSM_DIR/configure.ac" ]; then
    echo "build_portable_rpm: libcdsm introuvable dans $CDSM_DIR" >&2
    exit 1
fi
LIB_VERSION="$(sed -n 's/^AC_INIT(\[libcdsm\], \[\([^]]*\)\].*/\1/p' "$CDSM_DIR/configure.ac")"
if [ -z "$LIB_VERSION" ]; then
    echo "build_portable_rpm: version libcdsm introuvable" >&2
    exit 1
fi
IMAGE="${PORTABLE_IMAGE:-buildpack-deps:bullseye}"
OPENSSL_VERSION="${OPENSSL_VERSION:-3.5.4}"
ZLIB_VERSION="${ZLIB_VERSION:-1.3.1}"
JOBS="${JOBS:-4}"

if ! command -v docker >/dev/null 2>&1 || ! command -v rpmbuild >/dev/null 2>&1; then
    echo "build_portable_rpm: docker et rpmbuild requis" >&2
    exit 1
fi

TMP="$(mktemp -d "${TMPDIR:-/tmp}/cbash-portable.XXXXXX")"
DOCKER_NAME="cbash-portable-$$-$(date +%s%N)-${CI_JOB_ID:-0}"
cleanup() {
    docker rm -f "$DOCKER_NAME" >/dev/null 2>&1 || true
    rm -rf "$TMP"
}
trap cleanup EXIT INT TERM

mkdir -p "$TMP/src/cbash-$VERSION" "$TMP/src/libcdsm-$LIB_VERSION" \
    "$TMP/stage" "$TMP/top/BUILD" "$TMP/top/BUILDROOT" "$TMP/top/RPMS" \
    "$TMP/top/SOURCES" "$TMP/top/SPECS" "$TMP/top/SRPMS"
tar -C "$ROOT" \
    --exclude=.git --exclude=build --exclude='build-*' \
    --exclude=autom4te.cache --exclude=rpm --exclude=m4-build \
    --exclude='*.tar.gz' -cf - . \
    | tar -C "$TMP/src/cbash-$VERSION" -xf -
tar -C "$CDSM_DIR" \
    --exclude=.git --exclude=build --exclude='build-*' \
    --exclude=autom4te.cache --exclude=rpm --exclude='*.tar.gz' \
    -cf - . | tar -C "$TMP/src/libcdsm-$LIB_VERSION" -xf -
( cd "$TMP/src/libcdsm-$LIB_VERSION" && autoreconf -fi >/dev/null 2>&1 )
tar -C "$TMP/src" -czf "$TMP/top/SOURCES/cbash-$VERSION.tar.gz" "cbash-$VERSION"
tar -C "$TMP/src" -czf "$TMP/input.tar.gz" .

CONTAINER_SCRIPT=$(cat <<'CONTAINER'
exec 3>&1
exec 1>&2
JOBS="${JOBS:-4}"
mkdir -p /work /stage/usr/bin /stage/usr/lib64/cbash /opt/cdsm-static
cat > /work/input.tar.gz
tar -C /work -xzf /work/input.tar.gz
CBASH_SRC="/work/cbash-${CBASH_VERSION}"
LIB_SRC="/work/libcdsm-${LIB_VERSION}"
[ -d "$CBASH_SRC" ] && [ -d "$LIB_SRC" ]
echo "[portable] jobs=$JOBS nproc=$(nproc) source extraite"

echo "[portable] OpenSSL ${OPENSSL_VERSION} statique"
cd /tmp
curl --connect-timeout 15 --max-time 240 --retry 3 -fsSL -o openssl.tar.gz "https://www.openssl.org/source/openssl-${OPENSSL_VERSION}.tar.gz"
tar -xzf openssl.tar.gz
cd "openssl-${OPENSSL_VERSION}"
./Configure no-shared no-tests no-docs no-module no-dso -fPIC \
    --prefix=/opt/cdsm-static --libdir=lib >/dev/null 2>&1
make -j"$JOBS" >/dev/null
make install_sw >/dev/null
echo "[portable] OpenSSL ok"

echo "[portable] zlib ${ZLIB_VERSION} statique"
cd /tmp
curl --connect-timeout 15 --max-time 120 --retry 3 -fsSL -o zlib.tar.gz "https://github.com/madler/zlib/releases/download/v${ZLIB_VERSION}/zlib-${ZLIB_VERSION}.tar.gz"
tar -xzf zlib.tar.gz
cd "zlib-${ZLIB_VERSION}"
CFLAGS="-O2 -fPIC" ./configure --static --prefix=/opt/cdsm-static >/dev/null
make -j"$JOBS" >/dev/null
make install >/dev/null
echo "[portable] zlib ok"

echo "[portable] build libcdsm"
cd "$LIB_SRC"
mkdir build
cd build
CPPFLAGS="-I/opt/cdsm-static/include" LDFLAGS="-L/opt/cdsm-static/lib" \
    LIBS="-ldl -lpthread" ../configure --prefix=/usr --libdir=/usr/lib64 \
    --bindir=/usr/bin --includedir=/usr/include --datadir=/usr/share \
    --sysconfdir=/etc >&2
make -j"$JOBS" >&2
echo "[portable] libcdsm ok"

echo "[portable] build cbash + bash patché"
cd "$CBASH_SRC"
export CPATH="/opt/cdsm-static/include"
export LIBRARY_PATH="/opt/cdsm-static/lib"
export JOBS
make CDSM_DIR="$LIB_SRC" CDSM_RPATH= build/libcbashvars.a build/cdsm-agent >&2
if [ -f /usr/lib/x86_64-linux-gnu/libtinfo.a ]; then
    export BASH_TERMCAP_LIB=/usr/lib/x86_64-linux-gnu/libtinfo.a
fi
M4_WORKDIR="$CBASH_SRC/m4-build" BASH_TARBALL_ONLY=1 SKIP_ASAN=1 \
    sh bash/build_patched.sh >&2
install -D -m 0755 build/cdsm-agent /stage/usr/bin/cdsm-agent
install -D -m 0755 m4-build/build/bash /stage/usr/bin/cbash
install -D -m 0755 m4-build/sharedvars-bash53.so /stage/usr/lib64/cbash/sharedvars.so
echo "[portable] staging cbash ok"
tar -C /stage -cf - . >&3
CONTAINER
)

echo "[portable] cbash $VERSION + libcdsm $LIB_VERSION (Debian 11 / glibc 2.31, jobs=$JOBS)" >&2
docker run --rm --name "$DOCKER_NAME" -i \
    -e CBASH_VERSION="$VERSION" \
    -e LIB_VERSION="$LIB_VERSION" \
    -e OPENSSL_VERSION="$OPENSSL_VERSION" \
    -e ZLIB_VERSION="$ZLIB_VERSION" \
    -e JOBS="$JOBS" \
    "$IMAGE" sh -eu -c "$CONTAINER_SCRIPT" \
    < "$TMP/input.tar.gz" > "$TMP/stage.tar"
tar -C "$TMP/stage" -xf "$TMP/stage.tar"

echo "[portable] rpmbuild cbash" >&2
rpmbuild -bb --nodeps --define "_topdir $TMP/top" \
    --define "portable_stage $TMP/stage" \
    "$TMP/src/cbash-$VERSION/packaging/cbash.spec" >&2

mkdir -p "$ROOT/rpm"
rm -f "$ROOT"/rpm/cbash-*.rpm
cp "$TMP"/top/RPMS/x86_64/cbash-*.rpm "$ROOT/rpm/"
ls -l "$ROOT"/rpm/cbash-*.rpm
if [ -n "${RPM_GPG_PRIVATE_KEY:-}" ] || [ "${RPM_SIGN_REQUIRED:-0}" = "1" ] || \
   [ "${CI_COMMIT_BRANCH:-}" = "main" ] || [ -n "${CI_COMMIT_TAG:-}" ]; then
    "$ROOT/ci/sign_rpm.sh" "$ROOT"/rpm/cbash-*.rpm
fi
