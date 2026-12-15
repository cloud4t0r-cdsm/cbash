#!/bin/sh
# ci/build_portable_rpm.sh — RPM x86_64 portable de cbash (baseline Debian 11 / glibc 2.31).
#
# Construit libcdsm (OpenSSL/zlib statiques) puis cbash dans un conteneur
# Debian 11 et produit rpm/cbash-<version>-1.x86_64.rpm. Docker est utilisé via
# le socket de l'hôte ; source et RPM transitent par stdin/stdout (pas de bind
# mount de chemins de l'hôte).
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
IMAGE="${PORTABLE_IMAGE:-buildpack-deps:bullseye-scm}"
OPENSSL_VERSION="${OPENSSL_VERSION:-3.5.4}"
ZLIB_VERSION="${ZLIB_VERSION:-1.3.1}"
JOBS="${JOBS:-4}"

if ! command -v docker >/dev/null 2>&1; then
    echo "build_portable_rpm: docker introuvable" >&2
    exit 1
fi

TMP="$(mktemp -d "${TMPDIR:-/tmp}/cbash-portable.XXXXXX")"
DOCKER_NAME="cbash-portable-$$"
cleanup() {
    docker rm -f "$DOCKER_NAME" >/dev/null 2>&1 || true
    rm -rf "$TMP"
}
trap cleanup EXIT INT TERM
mkdir -p "$TMP/src/cbash-$VERSION" "$TMP/src/libcdsm-$LIB_VERSION"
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
tar -C "$TMP/src" -czf "$TMP/input.tar.gz" .

CONTAINER_SCRIPT=$(cat <<'CONTAINER'
exec 3>&1
exec 1>&2
export DEBIAN_FRONTEND=noninteractive
JOBS="${JOBS:-4}"
mkdir -p /work /out /opt/cdsm-static
cat > /work/input.tar.gz
tar -C /work -xzf /work/input.tar.gz
echo "[portable] jobs=$JOBS nproc=$(nproc) source extraite"
echo "[portable] apt deps"
cat >/etc/apt/sources.list <<'EOF'
deb http://snapshot.debian.org/archive/debian/20260824T000000Z bullseye main
deb http://snapshot.debian.org/archive/debian-security/20260824T000000Z bullseye-security main
EOF
APT_OPTS="-o Acquire::Check-Valid-Until=false -o Acquire::ForceIPv4=true -o Acquire::http::Timeout=20 -o Acquire::https::Timeout=20 -o Acquire::Retries=2"
timeout 240 apt-get $APT_OPTS update -qq
timeout 480 apt-get $APT_OPTS install -y -qq build-essential libtool pkg-config perl curl ca-certificates \
    xz-utils file rpm bison libncurses-dev texinfo git patch >/dev/null
echo "[portable] apt deps ok"
CBASH_SRC="/work/cbash-${CBASH_VERSION}"
LIB_SRC="/work/libcdsm-${LIB_VERSION}"
[ -d "$CBASH_SRC" ] && [ -d "$LIB_SRC" ]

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

# libcdsm portable (en-têtes + libcdsm.so pour cbash)
cd "$LIB_SRC"
mkdir build
cd build
CPPFLAGS="-I/opt/cdsm-static/include" LDFLAGS="-L/opt/cdsm-static/lib" \
    LIBS="-ldl -lpthread" ../configure --prefix=/usr --libdir=/usr/lib64 --bindir=/usr/bin \
    --includedir=/usr/include --datadir=/usr/share --sysconfdir=/etc >&2
make -j"$JOBS" >&2
echo "[portable] libcdsm ok"
echo "[portable] rpmbuild cbash (bash + builtin)"

TOP=/work/rpm
mkdir -p "$TOP"/BUILD "$TOP"/BUILDROOT "$TOP"/RPMS "$TOP"/SOURCES "$TOP"/SPECS "$TOP"/SRPMS
tar -C /work --exclude='m4-build' --exclude='*.tar.gz' \
    -czf "$TOP/SOURCES/cbash-${CBASH_VERSION}.tar.gz" "cbash-${CBASH_VERSION}"

export CPATH="/opt/cdsm-static/include"
export LIBRARY_PATH="/opt/cdsm-static/lib"
export JOBS
rpmbuild -bb --nodeps --define "_topdir $TOP" --define "cdsm_dir $LIB_SRC" \
    "$CBASH_SRC/packaging/cbash.spec" >&2
cp "$TOP"/RPMS/x86_64/cbash-*.rpm /out/
echo "[portable] cbash rpmbuild ok"
tar -C /out -cf - . >&3
CONTAINER
)
echo "[portable] cbash $VERSION + libcdsm $LIB_VERSION (base Debian 11, jobs=$JOBS)" >&2
docker run --rm --name "$DOCKER_NAME" -i \
    -e CBASH_VERSION="$VERSION" \
    -e LIB_VERSION="$LIB_VERSION" \
    -e OPENSSL_VERSION="$OPENSSL_VERSION" \
    -e ZLIB_VERSION="$ZLIB_VERSION" \
    -e JOBS="$JOBS" \
    "$IMAGE" sh -eu -c "$CONTAINER_SCRIPT" < "$TMP/input.tar.gz" > "$TMP/out.tar"

mkdir -p "$ROOT/rpm"
rm -f "$ROOT"/rpm/cbash-*.rpm
tar -C "$ROOT/rpm" -xf "$TMP/out.tar"
ls -l "$ROOT"/rpm/cbash-*.rpm
