#!/bin/sh
# ci/build_rpm.sh — construit le RPM x86_64 de cbash dans rpm/.
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

VERSION="$(tr -d '\r\n' < VERSION)"
if [ -z "$VERSION" ]; then
    echo "build_rpm: VERSION vide" >&2
    exit 1
fi

CDSM_DIR="${CDSM_DIR:-$ROOT/../libcdsm}"
CDSM_DIR="$(cd "$CDSM_DIR" && pwd)"
if [ ! -f "$CDSM_DIR/include/libcdsm.h" ]; then
    echo "build_rpm: libcdsm introuvable dans $CDSM_DIR" >&2
    exit 1
fi

TOP="$(mktemp -d "${TMPDIR:-/tmp}/cbash-rpm.XXXXXX")"
trap 'rm -rf "$TOP"' EXIT
for d in BUILD BUILDROOT RPMS SOURCES SPECS SRPMS; do
    mkdir -p "$TOP/$d"
done

git archive --format=tar.gz --prefix="cbash-$VERSION/" HEAD \
    > "$TOP/SOURCES/cbash-$VERSION.tar.gz"

rpmbuild -bb --define "_topdir $TOP" --define "cdsm_dir $CDSM_DIR" packaging/cbash.spec

mkdir -p "$ROOT/rpm"
rm -f "$ROOT"/rpm/cbash-*.rpm
cp "$TOP"/RPMS/x86_64/cbash-*.rpm "$ROOT/rpm/"
ls -l "$ROOT"/rpm/cbash-*.rpm
if [ -n "${RPM_GPG_PRIVATE_KEY:-}" ] || [ "${RPM_SIGN_REQUIRED:-0}" = "1" ] || \
   [ "${CI_COMMIT_BRANCH:-}" = "main" ] || [ -n "${CI_COMMIT_TAG:-}" ]; then
    "$ROOT/ci/sign_rpm.sh" "$ROOT"/rpm/cbash-*.rpm
fi
