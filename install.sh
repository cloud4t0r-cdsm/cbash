#!/usr/bin/env bash
# install.sh — installateur convivial de cbash (cloud4t0r / cbash)
#
# - installe/maj les RPM portables depuis GitHub Releases si la machine et
#   l'OS le permettent (x86_64, glibc >= 2.31, distribution RPM avec dnf/yum),
#   sinon compile et installe libcdsm + cbash depuis les sources ;
# - propose ensuite de configurer un cluster CDSM : nom, token, CIDR, port,
#   budget et options avancees (GC/timeouts), avec valeurs par defaut ;
# - cree le groupe cdsm, le compte cdsm-agent, /etc/cbash/<cluster>.env (0600)
#   et active le socket systemd cbash-agent@<cluster>.socket.
#
# Usage : installer.sh [options]
#   --version TAG        version GitHub a installer (defaut : derniere release)
#   --from-rpm           forcer l'installation via les RPM GitHub
#   --from-source        forcer l'installation depuis les sources
#   --no-config          ne pas configurer de cluster apres l'installation
#   --non-interactive    configurer avec les valeurs par defaut sans question
#   --plain              desactiver couleurs et animations
#   --help               afficher cette aide

set -Eeuo pipefail

REPO_ORG="cloud4t0r-cdsm"
DEFAULT_TAG="v1.0.1"
INSTALL_MODE="auto"       # auto | rpm | source
VERSION_TAG=""
NO_CONFIG=0
NONINTERACTIVE=0
PLAIN=0
UNINSTALL=0
ASSUME_YES=0
OPT_CLUSTER=""
OPT_CIDR=""
OPT_PORT=""
OPT_BUDGET=""
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 2)}"
TMP_DIR=""
SPINNER_PID=""
SUDO=()
ANIM=0
COLOR=0
INTERACTIVE=0
PKG_MGR=""
ARCH=""
LIBC="glibc"
GLIBC_VERSION=""
OS_NAME=""
OS_ID=""
TARGET_USER="${SUDO_USER:-${USER:-}}"
SERVICE_KIND=""
SERVICE_OK=1
OPENSSL_PREFIX="/opt/openssl-3.5.4"
OPENSSL_VERSION_INSTALL="3.5.4"
CPPFLAGS_EXTRA=""
LDFLAGS_EXTRA=""
LIBS_EXTRA=""
M4_WORK=""
LIB_SRC=""
CB_SRC=""

# ---------------------------------------------------------------------------
# Affichage / fun
# ---------------------------------------------------------------------------

setup_ui() {
    if [ -t 1 ] && [ "${TERM:-dumb}" != "dumb" ] && [ -z "${NO_COLOR:-}" ] && [ "$PLAIN" -ne 1 ]; then
        COLOR=1
        ANIM=1
    fi
    if [ "$COLOR" -eq 1 ]; then
        R=$'\033[0m'
        B=$'\033[1m'
        D=$'\033[2m'
        CY=$'\033[38;5;51m'
        BL=$'\033[38;5;39m'
        MG=$'\033[38;5;213m'
        YL=$'\033[38;5;226m'
        GR=$'\033[38;5;82m'
        RD=$'\033[38;5;196m'
        OR=$'\033[38;5;208m'
        DM=$'\033[38;5;240m'
    else
        R="" B="" D="" CY="" BL="" MG="" YL="" GR="" RD="" OR="" DM=""
    fi
    if [ -t 0 ] && [ -t 1 ] && [ "$NONINTERACTIVE" -ne 1 ]; then
        INTERACTIVE=1
    fi
}

cleanup() {
    if [ -n "${SPINNER_PID:-}" ] && kill -0 "$SPINNER_PID" 2>/dev/null; then
        kill "$SPINNER_PID" 2>/dev/null || true
    fi
    if [ -n "${TMP_DIR:-}" ] && [ -d "$TMP_DIR" ]; then
        rm -rf "$TMP_DIR"
    fi
}
trap cleanup EXIT INT TERM

banner() {
    local art=(
'  ██████╗██╗      ██████╗ ██╗   ██╗██████╗ ██╗  ██╗████████╗ ██████╗ ██████╗ '
' ██╔════╝██║     ██╔═══██╗██║   ██║██╔══██╗██║  ██║╚══██╔══╝██╔═████╗██╔══██╗'
' ██║     ██║     ██║   ██║██║   ██║██║  ██║███████║   ██║   ██║██╔██║██████╔╝'
' ██║     ██║     ██║   ██║██║   ██║██║  ██║╚════██║   ██║   ████╔╝██║██╔══██╗'
' ╚██████╗███████╗╚██████╔╝╚██████╔╝██████╔╝     ██║   ██║   ╚██████╔╝██║  ██║'
'  ╚═════╝╚══════╝ ╚═════╝  ╚═════╝ ╚═════╝      ╚═╝   ╚═╝    ╚═════╝ ╚═╝  ╚═╝'
    )
    local cols=("$CY" "$BL" "$MG" "$YL" "$GR" "$OR")
    local i=0 line
    printf '\n'
    for line in "${art[@]}"; do
        printf '  %s%s%s\n' "${cols[$((i % 6))]}" "$line" "$R"
        if [ "$ANIM" -eq 1 ]; then sleep 0.04; fi
        i=$((i + 1))
    done
    printf '\n  %s%scloud4t0r / cbash%s  %s·  shell clusteré, variables partagées, zéro friction%s\n\n' \
        "$B" "$MG" "$R" "$D" "$R"
    if [ "$ANIM" -eq 1 ]; then sleep 0.15; fi
}

section() {
    local num="$1" title="$2"
    printf '\n%s%s━━━ [%s] %s ━━━%s\n' "$B" "$CY" "$num" "$title" "$R"
}

ok()   { printf '  %s✔%s %s\n' "$GR" "$R" "$*"; }
warn() { printf '  %s⚠%s %s\n' "$YL" "$R" "$*" >&2; }
info() { printf '  %s•%s %s\n' "$BL" "$R" "$*"; }
die()  { printf '\n  %s✘ ERREUR :%s %s\n\n' "$RD" "$R" "$*" >&2; exit 1; }

run_spin() {
    local label="$1"; shift
    if [ "$ANIM" -ne 1 ]; then
        printf '  %s→%s %s\n' "$BL" "$R" "$label"
        "$@"
        return
    fi
    local log pid rc i=0
    log="$(mktemp)"
    "$@" >"$log" 2>&1 &
    pid=$!
    SPINNER_PID="$pid"
    local frames=('⠋' '⠙' '⠹' '⠸' '⠼' '⠴' '⠦' '⠧' '⠇' '⠏')
    rc=0
    while kill -0 "$pid" 2>/dev/null; do
        printf '\r  %s%s%s %s ' "$MG" "${frames[$((i % 10))]}" "$R" "$label"
        sleep 0.1
        i=$((i + 1))
    done
    wait "$pid" || rc=$?
    SPINNER_PID=""
    if [ "$rc" -eq 0 ]; then
        printf '\r  %s✔%s %s\033[K\n' "$GR" "$R" "$label"
    else
        printf '\r  %s✘%s %s\n' "$RD" "$R" "$label"
        printf '  %s── sortie de la commande ──%s\n' "$DM" "$R"
        sed -n '1,160p' "$log" | sed 's/^/  /'
        printf '  %s──────────────────────────%s\n' "$DM" "$R"
    fi
    rm -f "$log"
    return "$rc"
}

usage() {
    cat <<'EOF'
cloud4t0r / cbash — installateur

Usage : install.sh [options]

Sans option, le script choisit tout seul :
  - RPM portables signes depuis les Releases GitHub si la machine est
    x86_64, glibc >= 2.31, et dispose de dnf/yum (Fedora, RHEL, Rocky, ...) ;
  - sinon, compilation et installation de libcdsm + cbash depuis les sources
    (OpenSSL 3.5.4 statique construit automatiquement si necessaire).

Si cbash/cdsm-agent existent deja, ils sont mis a jour.

Options :
  --version TAG        version a installer (ex. v1.0.1 ; defaut : derniere release)
  --from-rpm           forcer l'installation par les RPM GitHub
  --from-source        forcer l'installation depuis les sources
  --no-config          installer/mettre a jour sans configurer de cluster
  --uninstall          desinstaller les services, la configuration et les binaires
  --yes, -y            confirmer automatiquement une desinstallation
  --non-interactive    utiliser les valeurs par defaut du cluster sans question
  --cluster NAME       nom du cluster (defaut : moncluster ; avec --uninstall :
                       ne supprimer que ce cluster)
  --cidr CIDR          CIDR du cluster (defaut : reseau local detecte)
  --port PORT          port TCP du cluster (defaut : 9000)
  --budget OCTETS      budget de la table (defaut : 1048576)
  --plain              desactiver les couleurs et animations
  -h, --help           afficher cette aide

Apres l'installation, le script configure un cluster CDSM (nom, token, CIDR,
port, budget, options GC/timeouts) et active le socket systemd
cbash-agent@<cluster>.socket.
EOF
}

parse_args() {
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --version)
                [ "$#" -ge 2 ] || die "--version attend une valeur"
                VERSION_TAG="$2"; shift 2 ;;
            --from-rpm)
                INSTALL_MODE="rpm"; shift ;;
            --from-source)
                INSTALL_MODE="source"; shift ;;
            --no-config)
                NO_CONFIG=1; shift ;;
            --uninstall)
                UNINSTALL=1; shift ;;
            --yes|-y)
                ASSUME_YES=1; shift ;;
            --non-interactive)
                NONINTERACTIVE=1; shift ;;
            --cluster)
                [ "$#" -ge 2 ] || die "--cluster attend une valeur"
                OPT_CLUSTER="$2"; shift 2 ;;
            --cidr)
                [ "$#" -ge 2 ] || die "--cidr attend une valeur"
                OPT_CIDR="$2"; shift 2 ;;
            --port)
                [ "$#" -ge 2 ] || die "--port attend une valeur"
                OPT_PORT="$2"; shift 2 ;;
            --budget)
                [ "$#" -ge 2 ] || die "--budget attend une valeur"
                OPT_BUDGET="$2"; shift 2 ;;
            --plain)
                PLAIN=1; shift ;;
            -h|--help)
                usage; exit 0 ;;
            *)
                die "option inconnue : $1 (voir --help)" ;;
        esac
    done
}

# ---------------------------------------------------------------------------
# Privileges, OS, paquets, telechargement
# ---------------------------------------------------------------------------

setup_privileges() {
    if [ "$(id -u)" -eq 0 ]; then
        SUDO=()
    elif command -v sudo >/dev/null 2>&1; then
        SUDO=(sudo)
        if ! sudo -v; then
            die "authentification sudo requise pour installer cbash"
        fi
    else
        die "root ou sudo requis pour installer cbash"
    fi
}

as_root() {
    "${SUDO[@]}" "$@"
}

detect_os() {
    OS_ID=""; OS_NAME="inconnu"
    if [ -r /etc/os-release ]; then
        # shellcheck disable=SC1091
        . /etc/os-release
        OS_ID="${ID:-}"
        OS_NAME="${PRETTY_NAME:-${NAME:-$OS_ID}}"
    fi
    ARCH="$(uname -m)"
    if command -v getconf >/dev/null 2>&1 && getconf GNU_LIBC_VERSION >/dev/null 2>&1; then
        LIBC="glibc"
        GLIBC_VERSION="$(getconf GNU_LIBC_VERSION | awk '{print $2}')"
    elif ldd --version 2>&1 | head -n1 | grep -qi musl; then
        LIBC="musl"
        GLIBC_VERSION=""
    else
        LIBC="inconnue"
        GLIBC_VERSION=""
    fi
    if command -v apt-get >/dev/null 2>&1; then PKG_MGR="apt"
    elif command -v dnf >/dev/null 2>&1; then PKG_MGR="dnf"
    elif command -v yum >/dev/null 2>&1; then PKG_MGR="yum"
    elif command -v apk >/dev/null 2>&1; then PKG_MGR="apk"
    elif command -v pacman >/dev/null 2>&1; then PKG_MGR="pacman"
    elif command -v zypper >/dev/null 2>&1; then PKG_MGR="zypper"
    else PKG_MGR="unknown"
    fi
}

glibc_at_least_231() {
    [ "$LIBC" = "glibc" ] || return 1
    [ -n "$GLIBC_VERSION" ] || return 1
    awk -v v="$GLIBC_VERSION" 'BEGIN {
        n=split(v,a,"."); if (n<2) exit 1;
        if (a[1]>2) exit 0;
        if (a[1]==2 && a[2]>=31) exit 0;
        exit 1
    }'
}

can_use_rpm() {
    [ "$ARCH" = "x86_64" ] || return 1
    glibc_at_least_231 || return 1
    command -v rpm >/dev/null 2>&1 || return 1
    command -v dnf >/dev/null 2>&1 || command -v yum >/dev/null 2>&1 || return 1
}

choose_mode() {
    if [ "$INSTALL_MODE" = "rpm" ]; then
        can_use_rpm || die "mode RPM demande mais machine/OS incompatible (x86_64 + glibc >= 2.31 + dnf/yum requis)"
        return
    fi
    if [ "$INSTALL_MODE" = "source" ]; then
        return
    fi
    if can_use_rpm; then
        INSTALL_MODE="rpm"
    else
        INSTALL_MODE="source"
    fi
}

install_packages() {
    [ "$#" -gt 0 ] || return 0
    case "$PKG_MGR" in
        apt)
            as_root env DEBIAN_FRONTEND=noninteractive apt-get update -qq
            as_root env DEBIAN_FRONTEND=noninteractive apt-get install -y -qq "$@" ;;
        dnf)
            as_root dnf install -y -q --setopt=install_weak_deps=False "$@" ;;
        yum)
            as_root yum install -y -q "$@" ;;
        apk)
            as_root apk add --no-cache "$@" ;;
        pacman)
            as_root pacman -Sy --noconfirm --needed "$@" ;;
        zypper)
            as_root zypper --non-interactive --quiet install "$@" ;;
        *)
            return 1 ;;
    esac
}

ensure_downloader() {
    if command -v curl >/dev/null 2>&1 || command -v wget >/dev/null 2>&1; then
        return 0
    fi
    info "Ni curl ni wget detecte, installation d'un client HTTP..."
    if install_packages curl >/dev/null 2>&1 || install_packages wget >/dev/null 2>&1; then
        :
    fi
    if command -v curl >/dev/null 2>&1 || command -v wget >/dev/null 2>&1; then
        return 0
    fi
    die "curl ou wget est requis pour telecharger cbash"
}

fetch_to_file() {
    local url="$1" out="$2" max_time="${3:-300}"
    if command -v curl >/dev/null 2>&1; then
        curl -fsSL --connect-timeout 10 --max-time "$max_time" --retry 2 -o "$out" "$url"
    elif command -v wget >/dev/null 2>&1; then
        wget -q -T 30 -O "$out" "$url"
    else
        return 1
    fi
}

fetch_text() {
    local url="$1"
    if command -v curl >/dev/null 2>&1; then
        curl -fsSL --connect-timeout 8 --max-time 20 "$url" 2>/dev/null || true
    elif command -v wget >/dev/null 2>&1; then
        wget -q -T 15 -O - "$url" 2>/dev/null || true
    fi
}

fetch_required() {
    local url="$1" out="$2" max_time="${3:-300}"
    fetch_to_file "$url" "$out" "$max_time" || return 1
    [ -s "$out" ]
}

extract_tarball() {
    local archive="$1" dest="$2"
    rm -rf "$dest"
    mkdir -p "$dest"
    tar -xzf "$archive" -C "$dest" --strip-components=1
}

resolve_version() {
    local tag="$VERSION_TAG"
    if [ -z "$tag" ]; then
        local api="https://api.github.com/repos/${REPO_ORG}/cbash/releases/latest"
        tag="$(fetch_text "$api" | sed -n 's/.*"tag_name"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' | head -n1)"
        if [ -z "$tag" ]; then
            tag="$DEFAULT_TAG"
            warn "Release GitHub introuvable (API), utilisation de ${tag}"
        fi
    fi
    case "$tag" in
        v*) ;;
        *) tag="v${tag}" ;;
    esac
    VERSION_TAG="$tag"
    VER="${VERSION_TAG#v}"
}

# ---------------------------------------------------------------------------
# Installation via RPM GitHub
# ---------------------------------------------------------------------------

verify_rpm_signatures() {
    local key="$1" lib_rpm="$2" cb_rpm="$3" out
    as_root rpm --import "$key"
    out="$(as_root rpm --checksig "$lib_rpm" "$cb_rpm" 2>&1)" || { printf '%s\n' "$out"; return 1; }
    printf '%s\n' "$out"
    printf '%s\n' "$out" | grep -q 'OK'
}

install_rpm_files() {
    local lib_rpm="$1" cb_rpm="$2"
    if command -v dnf >/dev/null 2>&1; then
        as_root dnf install -y --setopt=install_weak_deps=False "$lib_rpm" "$cb_rpm"
    elif command -v yum >/dev/null 2>&1; then
        as_root yum install -y "$lib_rpm" "$cb_rpm"
    else
        as_root rpm -Uvh --replacepkgs "$lib_rpm" "$cb_rpm"
        as_root ldconfig
    fi
}

install_from_rpm() {
    section "2/4" "Installation / mise a jour par RPM GitHub"
    local dir="$TMP_DIR/rpm"
    mkdir -p "$dir"
    local lib_url="https://github.com/${REPO_ORG}/libcdsm/releases/download/${VERSION_TAG}/libcdsm-${VER}-1.x86_64.rpm"
    local cb_url="https://github.com/${REPO_ORG}/cbash/releases/download/${VERSION_TAG}/cbash-${VER}-1.x86_64.rpm"
    local key_url="https://raw.githubusercontent.com/${REPO_ORG}/libcdsm/${VERSION_TAG}/packaging/RPM-GPG-KEY-cloud4t0r.asc"
    local lib_rpm="$dir/libcdsm-${VER}.rpm" cb_rpm="$dir/cbash-${VER}.rpm" key="$dir/RPM-GPG-KEY-cloud4t0r.asc"

    run_spin "Téléchargement de libcdsm-${VER} (RPM GitHub)" fetch_required "$lib_url" "$lib_rpm" 300
    run_spin "Téléchargement de cbash-${VER} (RPM GitHub)" fetch_required "$cb_url" "$cb_rpm" 300
    run_spin "Téléchargement de la clé publique GPG" fetch_required "$key_url" "$key" 60
    run_spin "Vérification des signatures RSA/SHA512" verify_rpm_signatures "$key" "$lib_rpm" "$cb_rpm"
    run_spin "Installation / mise à jour des paquets RPM" install_rpm_files "$lib_rpm" "$cb_rpm"
}

# ---------------------------------------------------------------------------
# Installation depuis les sources
# ---------------------------------------------------------------------------

install_source_dependencies() {
    local pkgs=()
    case "$PKG_MGR" in
        apt)
            pkgs=(build-essential autoconf automake libtool pkg-config zlib1g-dev
                  libssl-dev bash-builtins patch curl git ca-certificates bison perl xz-utils) ;;
        dnf|yum)
            pkgs=(gcc gcc-c++ make autoconf automake libtool pkgconf-pkg-config
                  zlib-devel openssl-devel bash-devel patch curl git ca-certificates bison perl) ;;
        apk)
            pkgs=(build-base autoconf automake libtool pkgconf zlib-dev openssl-dev
                  bash-dev patch curl git ca-certificates bison perl) ;;
        pacman)
            pkgs=(base-devel autoconf automake libtool pkgconf zlib bash patch
                  curl git bison perl openssl) ;;
        zypper)
            pkgs=(gcc gcc-c++ make autoconf automake libtool pkg-config zlib-devel
                  libopenssl-devel bash-devel patch curl git bison perl) ;;
        *)
            die "gestionnaire de paquets inconnu : installez manuellement gcc make autoconf>=2.69 automake libtool pkg-config zlib-dev en-tetes bash patch curl git" ;;
    esac
    run_spin "Installation des outils de compilation (${PKG_MGR})" install_packages "${pkgs[@]}"
}

check_source_prereqs() {
    local missing=()
    local cmd
    for cmd in gcc make autoconf automake libtoolize pkg-config patch tar; do
        command -v "$cmd" >/dev/null 2>&1 || missing+=("$cmd")
    done
    if [ "${#missing[@]}" -gt 0 ]; then
        die "outils manquants apres installation : ${missing[*]}"
    fi
    if [ ! -f /usr/include/bash/builtins.h ]; then
        die "en-tetes bash introuvables (/usr/include/bash/builtins.h). Installez bash-devel (Fedora), bash-builtins (Debian/Ubuntu) ou bash-dev (Alpine)."
    fi
    if ! command -v curl >/dev/null 2>&1 && ! command -v wget >/dev/null 2>&1; then
        die "curl ou wget requis pour telecharger les sources"
    fi
}

system_openssl_ok() {
    command -v cc >/dev/null 2>&1 || return 1
    local c="$TMP_DIR/argon_test.c" bin="$TMP_DIR/argon_test"
    cat >"$c" <<'EOF'
#include <openssl/evp.h>
#include <openssl/kdf.h>
int main(void) {
    EVP_KDF *k = EVP_KDF_fetch(NULL, "ARGON2ID", NULL);
    if (!k) return 1;
    EVP_KDF_free(k);
    return 0;
}
EOF
    if cc "$c" -o "$bin" -lcrypto >/dev/null 2>&1 && "$bin"; then
        rm -f "$c" "$bin"
        return 0
    fi
    rm -f "$c" "$bin"
    return 1
}

build_openssl_static() {
    local archive="$1"
    local src="$TMP_DIR/openssl-src"
    extract_tarball "$archive" "$src"
    (
        cd "$src"
        ./Configure no-shared no-tests no-docs no-module no-dso -fPIC \
            --prefix="$OPENSSL_PREFIX" --libdir=lib
        make -j"$JOBS"
        as_root make install_sw
    )
}

ensure_openssl_for_source() {
    if system_openssl_ok; then
        info "OpenSSL système avec Argon2id détecté : utilisation de la bibliothèque système."
        return 0
    fi
    warn "OpenSSL système < 3.2 ou sans Argon2id : construction d'OpenSSL ${OPENSSL_VERSION_INSTALL} statique."
    if [ ! -f "$OPENSSL_PREFIX/lib/libssl.a" ] || [ ! -f "$OPENSSL_PREFIX/lib/libcrypto.a" ]; then
        local archive="$TMP_DIR/openssl-${OPENSSL_VERSION_INSTALL}.tar.gz"
        run_spin "Téléchargement d'OpenSSL ${OPENSSL_VERSION_INSTALL}" fetch_required \
            "https://github.com/openssl/openssl/archive/refs/tags/openssl-${OPENSSL_VERSION_INSTALL}.tar.gz" \
            "$archive" 300
        run_spin "Compilation d'OpenSSL ${OPENSSL_VERSION_INSTALL} statique (patience...)" \
            build_openssl_static "$archive"
    else
        info "OpenSSL statique deja present dans ${OPENSSL_PREFIX} : réutilisation."
    fi
    CPPFLAGS_EXTRA="-I${OPENSSL_PREFIX}/include"
    LDFLAGS_EXTRA="-L${OPENSSL_PREFIX}/lib"
    LIBS_EXTRA="-ldl -lpthread"
    export CPPFLAGS="${CPPFLAGS_EXTRA}"
    export LDFLAGS="${LDFLAGS_EXTRA}"
    export LIBS="${LIBS_EXTRA}"
}

build_libcdsm_source() {
    local src="$1"
    (
        cd "$src"
        ./autoregenere.sh
    )
}

install_libcdsm_source() {
    local src="$1"
    as_root make -C "$src/build" install
    as_root ldconfig
}

build_cbash_source() {
    local cb_src="$1" lib_src="$2" m4_dir="$3"
    (
        cd "$cb_src"
        make CDSM_DIR="$lib_src" CDSM_RPATH=/usr/local/lib JOBS="$JOBS" \
            build/libcbashvars.a build/cdsm-agent build/sharedvars.so
        BASH_TARBALL_ONLY=1 SKIP_ASAN=1 JOBS="$JOBS" M4_WORKDIR="$m4_dir" \
            sh bash/build_patched.sh
    )
}

install_cbash_source() {
    local cb_src="$1" lib_src="$2" m4_dir="$3"
    as_root make -C "$cb_src" CDSM_DIR="$lib_src" CDSM_RPATH=/usr/local/lib \
        install PREFIX=/usr LIBDIR=/usr/lib64
    as_root make -C "$cb_src" CDSM_DIR="$lib_src" \
        install-cbash M4_CBASH="$m4_dir/build/bash" \
        M4_SHAREDVARS="$m4_dir/sharedvars-bash53.so" \
        PREFIX=/usr LIBDIR=/usr/lib64
    as_root make -C "$cb_src" install-systemd \
        SYSTEMD_UNIT_DIR=/usr/lib/systemd/system
    as_root ldconfig
}

install_from_source() {
    section "2/4" "Installation / mise a jour depuis les sources"
    info "OS : ${OS_NAME} (${ARCH}, ${LIBC}${GLIBC_VERSION:+ ${GLIBC_VERSION}}) — paquets : ${PKG_MGR}"
    install_source_dependencies
    ensure_downloader
    check_source_prereqs
    ensure_openssl_for_source

    local srcroot="$TMP_DIR/src"
    mkdir -p "$srcroot/libcdsm" "$srcroot/cbash"
    LIB_SRC="$srcroot/libcdsm"
    CB_SRC="$srcroot/cbash"
    M4_WORK="$srcroot/m4-build"
    local lib_tar="$srcroot/libcdsm.tar.gz" cb_tar="$srcroot/cbash.tar.gz"
    local lib_url="https://github.com/${REPO_ORG}/libcdsm/archive/refs/tags/${VERSION_TAG}.tar.gz"
    local cb_url="https://github.com/${REPO_ORG}/cbash/archive/refs/tags/${VERSION_TAG}.tar.gz"

    run_spin "Téléchargement des sources libcdsm ${VERSION_TAG}" fetch_required "$lib_url" "$lib_tar" 300
    run_spin "Téléchargement des sources cbash ${VERSION_TAG}" fetch_required "$cb_url" "$cb_tar" 300
    run_spin "Extraction des archives" bash -c "rm -rf '$LIB_SRC' '$CB_SRC' && mkdir -p '$LIB_SRC' '$CB_SRC' && tar -xzf '$lib_tar' -C '$LIB_SRC' --strip-components=1 && tar -xzf '$cb_tar' -C '$CB_SRC' --strip-components=1"
    run_spin "Autoreconf + compilation de libcdsm" build_libcdsm_source "$LIB_SRC"
    run_spin "Installation de libcdsm" install_libcdsm_source "$LIB_SRC"
    run_spin "Compilation de cbash + GNU bash 5.3.15 patché (ça mitonne...)" \
        build_cbash_source "$CB_SRC" "$LIB_SRC" "$M4_WORK"
    run_spin "Installation de cbash, du builtin et des unités systemd" \
        install_cbash_source "$CB_SRC" "$LIB_SRC" "$M4_WORK"
}

# ---------------------------------------------------------------------------
# Verification binaire
# ---------------------------------------------------------------------------

binary_present() {
    command -v cbash >/dev/null 2>&1
}

verify_binaries() {
    section "3/4" "Vérification des binaires"
    local out
    command -v cbash >/dev/null 2>&1 || die "cbash introuvable apres installation"
    command -v cdsm-agent >/dev/null 2>&1 || die "cdsm-agent introuvable apres installation"
    command -v cdsm-agent >/dev/null 2>&1 && ok "agent : $(command -v cdsm-agent)"
    out="$(cbash --version 2>/dev/null | grep -m1 '^cbash ' || true)"
    if [ -n "$out" ]; then
        ok "shell  : $out ($(command -v cbash))"
    else
        out="$(cbash --version 2>/dev/null | head -n1 || true)"
        warn "cbash --version n'a pas affiche la ligne cloud4t0r (${out:-aucune sortie})"
    fi
}

# ---------------------------------------------------------------------------
# Configuration du cluster
# ---------------------------------------------------------------------------

generate_token() {
    if command -v openssl >/dev/null 2>&1; then
        openssl rand -hex 32
    else
        od -An -N32 -tx1 /dev/urandom 2>/dev/null | tr -d ' \n'
    fi
}

ask_value() {
    local prompt="$1" default="$2" out="$3" input
    if [ "$INTERACTIVE" -ne 1 ]; then
        printf -v "$out" '%s' "$default"
        return 0
    fi
    if [ -n "$default" ]; then
        read -r -p "  ${YL}?${R} ${prompt} ${D}[${default}]${R} : " input || true
        [ -n "$input" ] || input="$default"
    else
        read -r -p "  ${YL}?${R} ${prompt} : " input || true
    fi
    printf -v "$out" '%s' "$input"
}

ask_yes_no() {
    local prompt="$1" default="${2:-o}" ans
    if [ "$INTERACTIVE" -ne 1 ]; then
        [ "$default" = "o" ] || [ "$default" = "O" ]
        return
    fi
    local hint="[O/n]"
    [ "$default" = "o" ] || [ "$default" = "O" ] || hint="[o/N]"
    read -r -p "  ${YL}?${R} ${prompt} ${hint} : " ans || true
    [ -n "$ans" ] || ans="$default"
    case "$ans" in
        o|O|oui|OUI|y|Y|yes|YES) return 0 ;;
        *) return 1 ;;
    esac
}

ask_token() {
    local existing="$1" out="$2" input
    if [ "$INTERACTIVE" -ne 1 ]; then
        if [ -n "$existing" ]; then
            printf -v "$out" '%s' "$existing"
        else
            printf -v "$out" '%s' "$(generate_token)"
        fi
        return 0
    fi
    if [ -n "$existing" ]; then
        read -r -s -p "  ${YL}?${R} Token du cluster ${D}[Entrée = conserver l'existant]${R} : " input || true
    else
        read -r -s -p "  ${YL}?${R} Token du cluster ${D}[Entrée = générer automatiquement]${R} : " input || true
    fi
    printf '\n'
    if [ -z "$input" ]; then
        if [ -n "$existing" ]; then input="$existing"; else input="$(generate_token)"; fi
    fi
    printf -v "$out" '%s' "$input"
}

validate_cluster_name() {
    [[ "$1" =~ ^[A-Za-z0-9][A-Za-z0-9_.-]*$ ]]
}

validate_cidr() {
    local cidr="$1" ip o1 o2 o3 o4
    [[ "$cidr" =~ ^([0-9]{1,3}\.){3}[0-9]{1,3}/([0-9]|[12][0-9]|3[0-2])$ ]] || return 1
    ip="${cidr%/*}"
    IFS=. read -r o1 o2 o3 o4 <<<"$ip"
    local o
    for o in "$o1" "$o2" "$o3" "$o4"; do
        [ "$o" -le 255 ] 2>/dev/null || return 1
    done
    return 0
}

validate_port() {
    [[ "$1" =~ ^[0-9]+$ ]] && [ "$1" -ge 1 ] && [ "$1" -le 65533 ]
}

validate_budget() {
    [[ "$1" =~ ^[0-9]+$ ]] && [ "$1" -ge 48 ] && [ "$1" -le 4294967295 ]
}

cidr_from_ip_prefix() {
    local ip="${1%/*}" prefix="${1#*/}" a b c d num mask net
    [[ "$prefix" =~ ^[0-9]+$ ]] && [ "$prefix" -ge 1 ] && [ "$prefix" -le 32 ] || return 1
    IFS=. read -r a b c d <<<"$ip"
    local o
    for o in "$a" "$b" "$c" "$d"; do
        [[ "$o" =~ ^[0-9]+$ ]] && [ "$o" -le 255 ] || return 1
    done
    num=$(( (a << 24) | (b << 16) | (c << 8) | d ))
    mask=$(( (0xFFFFFFFF << (32 - prefix)) & 0xFFFFFFFF ))
    net=$(( num & mask ))
    printf '%d.%d.%d.%d/%d\n' $(( (net >> 24) & 255 )) $(( (net >> 16) & 255 )) \
        $(( (net >> 8) & 255 )) $(( net & 255 )) "$prefix"
}

detect_local_cidr() {
    local ipf ip4
    if command -v ip >/dev/null 2>&1; then
        ipf="$(ip -o -4 addr show scope global 2>/dev/null | awk '
            { for (i = 1; i <= NF; i++) if ($i == "inet") { print $(i + 1); exit } }')"
        if [ -n "$ipf" ] && cidr_from_ip_prefix "$ipf"; then
            return 0
        fi
    fi
    if command -v hostname >/dev/null 2>&1; then
        ip4="$(hostname -I 2>/dev/null | tr ' ' '\n' | awk '
            /^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$/ { print; exit }')"
        if [ -n "$ip4" ]; then
            printf '%s\n' "$(printf '%s' "$ip4" | awk -F. '{print $1"."$2"."$3".0}')/24"
            return 0
        fi
    fi
    printf '%s\n' "192.168.1.0/24"
}

load_existing_env() {
    local file="/etc/cbash/${CLUSTER}.env"
    EX_TOKEN=""; EX_CIDR=""; EX_PORT=""; EX_BUDGET=""
    EX_SYNC=""; EX_GC=""; EX_TTL=""
    if as_root test -r "$file"; then
        local line k v
        while IFS= read -r line || [ -n "$line" ]; do
            case "$line" in
                \#*|"") continue ;;
            esac
            k="${line%%=*}"; v="${line#*=}"
            case "$k" in
                CBASH_TOKEN) EX_TOKEN="$v" ;;
                CBASH_CIDR) EX_CIDR="$v" ;;
                CBASH_PORT) EX_PORT="$v" ;;
                CBASH_BUDGET) EX_BUDGET="$v" ;;
                CBASH_AGENT_SYNC_TIMEOUT_MS|CDSM_AGENT_SYNC_TIMEOUT_MS) EX_SYNC="$v" ;;
                CBASH_GC_INTERVAL_S) EX_GC="$v" ;;
                CBASH_TOMBSTONE_TTL_S) EX_TTL="$v" ;;
            esac
        done < <(as_root cat "$file")
    fi
}

ensure_service_accounts() {
    if ! getent group cdsm >/dev/null 2>&1 && ! grep -q '^cdsm:' /etc/group 2>/dev/null; then
        if command -v groupadd >/dev/null 2>&1; then
            as_root groupadd --system cdsm
        elif command -v addgroup >/dev/null 2>&1; then
            as_root addgroup -S cdsm
        else
            die "impossible de creer le groupe cdsm"
        fi
        ok "groupe système cdsm créé"
    else
        info "groupe cdsm déjà présent"
    fi

    if ! id cdsm-agent >/dev/null 2>&1; then
        local nologin="/usr/sbin/nologin"
        [ -x "$nologin" ] || nologin="/sbin/nologin"
        [ -x "$nologin" ] || nologin="/bin/false"
        if command -v useradd >/dev/null 2>&1; then
            as_root useradd --system --gid cdsm --home-dir /var/lib/cbash-agent \
                --no-create-home --shell "$nologin" cdsm-agent >/dev/null 2>&1 || true
        elif command -v adduser >/dev/null 2>&1; then
            as_root adduser -S -D -H -h /var/lib/cbash-agent -s "$nologin" -G cdsm cdsm-agent >/dev/null 2>&1 || true
        fi
        if id cdsm-agent >/dev/null 2>&1; then
            ok "compte de service cdsm-agent créé"
        else
            warn "creation du compte cdsm-agent impossible (systemd utilisera un compte existant ?)"
        fi
    else
        info "compte de service cdsm-agent déjà présent"
    fi

    local dir="/var/lib/cbash-agent"
    as_root install -d -m 0750 -o cdsm-agent -g cdsm "$dir" 2>/dev/null || true
}

write_agent_launcher() {
    local cluster="$1"
    local dir="/usr/local/sbin"
    local launcher="${dir}/cbash-agent-${cluster}"
    local tmp
    tmp="$(mktemp)"
    cat >"$tmp" <<EOF
#!/bin/sh
# Lanceur cbash-agent-${cluster} (lit le fichier env root-only puis drop privileges)
PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
export PATH
set -eu
set -a
. /etc/cbash/${cluster}.env
set +a
RUN_CMD='cd /var/lib/cbash-agent && exec /usr/bin/cdsm-agent --socket "/run/cbash/${cluster}.sock" --group cdsm'
if command -v runuser >/dev/null 2>&1; then
    exec runuser -u cdsm-agent --preserve-environment -- /bin/sh -c "\$RUN_CMD"
elif command -v setpriv >/dev/null 2>&1; then
    exec setpriv --reuid=cdsm-agent --regid=cdsm --init-groups /bin/sh -c "\$RUN_CMD"
elif command -v chroot >/dev/null 2>&1; then
    exec chroot --userspec=cdsm-agent:cdsm / /bin/sh -c "\$RUN_CMD"
elif command -v su >/dev/null 2>&1; then
    exec su -p -s /bin/sh cdsm-agent -c "\$RUN_CMD"
else
    echo "cbash-agent-${cluster}: aucun outil pour changer d'utilisateur (runuser/setpriv/chroot/su)" >&2
    exit 1
fi
EOF
    as_root install -d -m 0755 "$dir"
    as_root install -m 0755 "$tmp" "$launcher"
    rm -f "$tmp"
}

wait_for_socket() {
    local socket="$1" i=0
    while [ "$i" -lt 150 ]; do
        [ -S "$socket" ] && return 0
        sleep 0.1
        i=$((i + 1))
    done
    return 1
}

setup_systemd_service() {
    local cluster="$1"
    local svc="cbash-agent@${cluster}.service"
    local sock="cbash-agent@${cluster}.socket"
    local socket="/run/cbash/${cluster}.sock"
    local unit=""
    local candidate
    for candidate in \
        /usr/lib/systemd/system/cbash-agent@.service \
        /lib/systemd/system/cbash-agent@.service \
        /etc/systemd/system/cbash-agent@.service; do
        [ -f "$candidate" ] && { unit="$candidate"; break; }
    done
    if [ -z "$unit" ]; then
        warn "unité systemd cbash-agent@.service introuvable"
        return 1
    fi
    # /run est un tmpfs : garantir le repertoire 0750 root:cdsm a chaque boot
    # pour que les membres du groupe cdsm puissent acceder au socket.
    local tmpf
    tmpf="$(mktemp)"
    cat >"$tmpf" <<EOF
d /run/cbash 0750 root cdsm -
EOF
    as_root install -d -m 0755 /etc/tmpfiles.d
    as_root install -m 0644 "$tmpf" /etc/tmpfiles.d/cbash.conf
    rm -f "$tmpf"
    as_root install -d -m 0750 -o root -g cdsm /run/cbash
    if command -v systemd-tmpfiles >/dev/null 2>&1; then
        as_root systemd-tmpfiles --create /etc/tmpfiles.d/cbash.conf >/dev/null 2>&1 || true
    fi

    run_spin "Rechargement de systemd" as_root systemctl daemon-reload
    if ! run_spin "Activation au démarrage + lancement de ${svc}" \
        as_root systemctl enable --now "$sock" "$svc"; then
        warn "échec de l'activation systemd de ${svc}"
        return 1
    fi
    wait_for_socket "$socket" || true
    if as_root systemctl is-active --quiet "$sock" \
        && as_root systemctl is-active --quiet "$svc" \
        && [ -S "$socket" ]; then
        ok "service systemd ${svc} actif (démarrage automatique activé)"
        ok "socket systemd ${sock} actif : ${socket}"
        return 0
    fi
    warn "service systemd non actif : ${svc}"
    as_root systemctl status --no-pager -l "$svc" 2>&1 | sed -n '1,25p' || true
    return 1
}

setup_openrc_service() {
    local cluster="$1"
    local name="cbash-agent-${cluster}"
    local script="/etc/init.d/${name}"
    local tmp
    write_agent_launcher "$cluster"
    tmp="$(mktemp)"
    cat >"$tmp" <<EOF
#!/sbin/openrc-run
name="${name}"
description="cbash agent cluster ${cluster}"
command="/usr/local/sbin/cbash-agent-${cluster}"
command_background="yes"
pidfile="/run/${name}.pid"

depend() {
    need net
    after firewall
}

start_pre() {
    checkpath --directory --mode 0770 --owner root:cdsm /run/cbash
}
EOF
    as_root install -d -m 0755 /etc/init.d
    as_root install -m 0755 "$tmp" "$script"
    rm -f "$tmp"
    run_spin "Enregistrement OpenRC (démarrage auto)" as_root rc-update add "$name" default
    if ! run_spin "Démarrage du service OpenRC ${name}" as_root rc-service "$name" start; then
        warn "échec du démarrage OpenRC de ${name}"
        return 1
    fi
    if wait_for_socket "/run/cbash/${cluster}.sock" && as_root rc-service "$name" status >/dev/null 2>&1; then
        ok "service OpenRC ${name} actif (démarrage automatique activé)"
        ok "socket : /run/cbash/${cluster}.sock"
        return 0
    fi
    warn "service OpenRC ${name} non actif"
    return 1
}

setup_sysv_service() {
    local cluster="$1"
    local initdir="/etc/init.d"
    [ -d "$initdir" ] || initdir="/etc/rc.d/init.d"
    local name="cbash-agent-${cluster}"
    local script="${initdir}/${name}"
    local tmp
    write_agent_launcher "$cluster"
    tmp="$(mktemp)"
    cat >"$tmp" <<EOF
#!/bin/sh
### BEGIN INIT INFO
# Provides:          ${name}
# Required-Start:    \$network \$local_fs
# Required-Stop:     \$network \$local_fs
# Default-Start:     2 3 4 5
# Default-Stop:      0 1 6
# Short-Description: cbash agent cluster ${cluster}
### END INIT INFO
NAME="${name}"
DAEMON="/usr/local/sbin/cbash-agent-${cluster}"
PIDFILE="/run/${name}.pid"
SOCKET="/run/cbash/${cluster}.sock"

start_service() {
    install -d -m 0770 -o root -g cdsm /run/cbash 2>/dev/null || true
    if [ -f "\$PIDFILE" ] && kill -0 "\$(cat "\$PIDFILE")" 2>/dev/null; then
        echo "\$NAME déjà démarré"
        return 0
    fi
    if command -v start-stop-daemon >/dev/null 2>&1; then
        start-stop-daemon --start --quiet --background --make-pidfile \\
            --pidfile "\$PIDFILE" --exec "\$DAEMON"
    else
        "\$DAEMON" >/dev/null 2>&1 &
        echo \$! >"\$PIDFILE"
    fi
    i=0
    while [ \$i -lt 50 ]; do
        [ -S "\$SOCKET" ] && return 0
        sleep 0.1
        i=\$((i + 1))
    done
    return 0
}

stop_service() {
    if [ -f "\$PIDFILE" ]; then
        pid="\$(cat "\$PIDFILE" 2>/dev/null || true)"
        if [ -n "\$pid" ] && kill -0 "\$pid" 2>/dev/null; then
            kill "\$pid" 2>/dev/null || true
            i=0
            while [ \$i -lt 30 ] && kill -0 "\$pid" 2>/dev/null; do
                sleep 0.1
                i=\$((i + 1))
            done
            kill -9 "\$pid" 2>/dev/null || true
        fi
        rm -f "\$PIDFILE"
    fi
}

status_service() {
    if [ -f "\$PIDFILE" ] && kill -0 "\$(cat "\$PIDFILE")" 2>/dev/null; then
        echo "\$NAME actif (pid \$(cat "\$PIDFILE"))"
        return 0
    fi
    echo "\$NAME inactif"
    return 3
}

case "\$1" in
    start) start_service ;;
    stop) stop_service ;;
    restart) stop_service; start_service ;;
    status) status_service ;;
    *) echo "usage: \$0 {start|stop|restart|status}"; exit 2 ;;
esac
EOF
    as_root install -d -m 0755 "$initdir"
    as_root install -m 0755 "$tmp" "$script"
    rm -f "$tmp"
    if command -v update-rc.d >/dev/null 2>&1; then
        run_spin "Enregistrement SysV (update-rc.d, démarrage auto)" \
            as_root update-rc.d "$name" defaults
    elif command -v chkconfig >/dev/null 2>&1; then
        as_root chkconfig --add "$name"
        as_root chkconfig "$name" on
    else
        warn "ni update-rc.d ni chkconfig : démarrage auto SysV non enregistré"
    fi
    if ! run_spin "Démarrage du service SysV ${name}" as_root "$script" start; then
        warn "échec du démarrage SysV de ${name}"
        return 1
    fi
    if wait_for_socket "/run/cbash/${cluster}.sock" && as_root "$script" status >/dev/null 2>&1; then
        ok "service SysV ${name} actif"
        ok "socket : /run/cbash/${cluster}.sock"
        return 0
    fi
    warn "service SysV ${name} non actif"
    return 1
}

setup_fallback_service() {
    local cluster="$1"
    local name="cbash-agent-${cluster}"
    local launcher="/usr/local/sbin/cbash-agent-${cluster}"
    local pidfile="/run/${name}.pid"
    write_agent_launcher "$cluster"
    as_root install -d -m 0770 -o root -g cdsm /run/cbash
    if [ -f "$pidfile" ] && as_root kill -0 "$(as_root cat "$pidfile" 2>/dev/null || true)" 2>/dev/null; then
        info "agent deja lance (pid $(as_root cat "$pidfile" 2>/dev/null || true))"
    else
        if command -v start-stop-daemon >/dev/null 2>&1; then
            run_spin "Lancement de l'agent ${name}" as_root start-stop-daemon \
                --start --quiet --background --make-pidfile --pidfile "$pidfile" --exec "$launcher"
        else
            run_spin "Lancement de l'agent ${name}" as_root sh -c \
                "nohup '${launcher}' >/dev/null 2>&1 & echo \$! > '${pidfile}'"
        fi
    fi
    if wait_for_socket "/run/cbash/${cluster}.sock"; then
        ok "agent lance : /run/cbash/${cluster}.sock (pid $(as_root cat "$pidfile" 2>/dev/null || echo '?'))"
        warn "aucun gestionnaire d'init detecte : demarrage auto au boot non configure"
        return 0
    fi
    warn "agent non lance (socket absent)"
    return 1
}

install_and_start_cluster_service() {
    local cluster="$1"
    if command -v systemctl >/dev/null 2>&1 && [ -d /run/systemd/system ]; then
        SERVICE_KIND="systemd"
        setup_systemd_service "$cluster"
        return $?
    fi
    if command -v rc-service >/dev/null 2>&1 && command -v rc-update >/dev/null 2>&1; then
        SERVICE_KIND="openrc"
        setup_openrc_service "$cluster"
        return $?
    fi
    if [ -d /etc/init.d ] || [ -d /etc/rc.d/init.d ]; then
        if command -v update-rc.d >/dev/null 2>&1 || command -v chkconfig >/dev/null 2>&1 \
            || command -v service >/dev/null 2>&1; then
            SERVICE_KIND="sysv"
            setup_sysv_service "$cluster"
            return $?
        fi
    fi
    SERVICE_KIND="fallback"
    setup_fallback_service "$cluster"
}

configure_cluster() {
    section "4/4" "Configuration du cluster CDSM"
    if [ "$INTERACTIVE" -eq 1 ]; then
        printf '  %sQuelques questions pour façonner ton cluster (Entrée = valeur proposée).%s\n\n' "$D" "$R"
    fi
    local cluster_input
    local default_cluster="moncluster"
    if [ -n "$OPT_CLUSTER" ]; then
        validate_cluster_name "$OPT_CLUSTER" || die "nom de cluster invalide : $OPT_CLUSTER"
        cluster_input="$OPT_CLUSTER"
    elif [ "$INTERACTIVE" -eq 1 ]; then
        if ask_yes_no "Utiliser le cluster par défaut '${default_cluster}' ?" "o"; then
            cluster_input="$default_cluster"
        else
            ask_value "Nom du cluster personnalisé" "" cluster_input
            while ! validate_cluster_name "$cluster_input"; do
                if [ -z "$cluster_input" ]; then
                    warn "le nom du cluster ne peut pas être vide"
                else
                    warn "nom invalide (lettres, chiffres, . _ - uniquement)"
                fi
                ask_value "Nom du cluster personnalisé" "" cluster_input
            done
        fi
    else
        cluster_input="${OPT_CLUSTER:-$default_cluster}"
        validate_cluster_name "$cluster_input" || die "nom de cluster invalide : $cluster_input"
    fi
    CLUSTER="$cluster_input"

    load_existing_env

    local token cidr port budget sync_ms gc_s ttl_s
    local default_cidr default_port default_budget
    default_cidr="${EX_CIDR:-${OPT_CIDR:-$(detect_local_cidr)}}"
    default_port="${EX_PORT:-${OPT_PORT:-9000}}"
    default_budget="${EX_BUDGET:-${OPT_BUDGET:-1048576}}"

    ask_token "$EX_TOKEN" token
    if [ "${#token}" -lt 16 ] || [[ "$token" == *[[:space:]]* ]]; then
        if [ "$INTERACTIVE" -ne 1 ]; then
            token="$(generate_token)"
            warn "token existant/par defaut invalide : nouveau token aleatoire genere"
        else
            while [ "${#token}" -lt 16 ] || [[ "$token" == *[[:space:]]* ]]; do
                warn "token trop court (>= 16 caractères) ou contient un espace"
                ask_token "" token
            done
        fi
    fi

    ask_value "CIDR du réseau du cluster" "$default_cidr" cidr
    if ! validate_cidr "$cidr"; then
        [ "$INTERACTIVE" -eq 1 ] || die "CIDR invalide : $cidr"
        while ! validate_cidr "$cidr"; do
            warn "CIDR invalide (exemple attendu : 192.168.1.0/24)"
            ask_value "CIDR du réseau du cluster" "$default_cidr" cidr
        done
    fi

    ask_value "Port d'écoute TCP (3 ports consécutifs)" "$default_port" port
    if ! validate_port "$port"; then
        [ "$INTERACTIVE" -eq 1 ] || die "port invalide : $port (1 à 65533)"
        while ! validate_port "$port"; do
            warn "port invalide (1 à 65533)"
            ask_value "Port d'écoute TCP (3 ports consécutifs)" "$default_port" port
        done
    fi

    ask_value "Budget de la table (octets)" "$default_budget" budget
    if ! validate_budget "$budget"; then
        [ "$INTERACTIVE" -eq 1 ] || die "budget invalide : $budget (entier >= 48)"
        while ! validate_budget "$budget"; do
            warn "budget invalide (entier >= 48)"
            ask_value "Budget de la table (octets)" "$default_budget" budget
        done
    fi

    sync_ms="${EX_SYNC:-5000}"
    gc_s="${EX_GC:-60}"
    ttl_s="${EX_TTL:-604800}"
    if ask_yes_no "Configurer les options avancées (timeouts/GC/tombstones) ?" "n"; then
        ask_value "Timeout de synchro inter-agents (ms)" "$sync_ms" sync_ms
        ask_value "Intervalle GC automatique (secondes, 0 = désactivé)" "$gc_s" gc_s
        ask_value "TTL des tombstones (secondes)" "$ttl_s" ttl_s
    fi
    [[ "$sync_ms" =~ ^[0-9]+$ ]] || sync_ms=5000
    [[ "$gc_s" =~ ^[0-9]+$ ]] || gc_s=60
    [[ "$ttl_s" =~ ^[0-9]+$ ]] || ttl_s=604800

    # Comptes/groupe requis avant de creer /etc/cbash avec le groupe cdsm
    # (permet a cbash de lister les clusters dans /etc/cbash).
    ensure_service_accounts

    # Ecriture du fichier d'environnement (jamais de token dans les logs/arguments)
    local tmp_env
    tmp_env="$(mktemp)"
    chmod 600 "$tmp_env"
    cat >"$tmp_env" <<EOF
# /etc/cbash/${CLUSTER}.env — configuré par l'installateur cloud4t0r / cbash
# Fichier root:root 0600 : le token n'est pas lisible par les utilisateurs.
CBASH_TOKEN=${token}
CBASH_CIDR=${cidr}
CBASH_PORT=${port}
CBASH_BUDGET=${budget}
CDSM_AGENT_SYNC_TIMEOUT_MS=${sync_ms}
CBASH_GC_INTERVAL_S=${gc_s}
CBASH_TOMBSTONE_TTL_S=${ttl_s}
EOF
    as_root install -d -m 0750 -o root -g cdsm /etc/cbash
    as_root chown root:cdsm /etc/cbash
    as_root chmod 0750 /etc/cbash
    as_root install -m 0600 -o root -g root "$tmp_env" "/etc/cbash/${CLUSTER}.env"
    rm -f "$tmp_env"
    ok "configuration écrite : /etc/cbash/${CLUSTER}.env (0600 root:root)"

    if [ -n "$TARGET_USER" ] && [ "$TARGET_USER" != "root" ] && id "$TARGET_USER" >/dev/null 2>&1; then
        if id -nG "$TARGET_USER" 2>/dev/null | tr ' ' '\n' | grep -qx cdsm; then
            info "l'utilisateur ${TARGET_USER} est déjà membre du groupe cdsm"
        elif ask_yes_no "Ajouter ${TARGET_USER} au groupe cdsm ?" "o"; then
            if command -v usermod >/dev/null 2>&1; then
                as_root usermod -aG cdsm "$TARGET_USER"
            elif command -v addgroup >/dev/null 2>&1; then
                as_root addgroup "$TARGET_USER" cdsm 2>/dev/null || true
            fi
            ok "utilisateur ${TARGET_USER} ajouté au groupe cdsm (reconnexion requise)"
            USER_ADDED_TO_GROUP=1
        else
            warn "utilisateur ${TARGET_USER} non ajouté au groupe cdsm"
        fi
    fi

    if ! install_and_start_cluster_service "$CLUSTER"; then
        SERVICE_OK=0
        warn "le service ${CLUSTER} n'a pas pu être activé/démarré (${SERVICE_KIND:-inconnu})"
    fi

    # Resume final
    local svc_label="échec"
    if [ "$SERVICE_OK" -eq 1 ]; then
        if [ "$SERVICE_KIND" = "fallback" ]; then
            svc_label="lancé manuellement (pas de boot auto)"
        else
            svc_label="démarrage auto + actif"
        fi
    fi
    printf '\n%s%s╭──────────────────────────────────────────────────────────────╮%s\n' "$B" "$MG" "$R"
    printf '%s%s│%s  %sCluster prêt : %s%s%s\n' "$B" "$MG" "$R" "$GR" "$B" "$CLUSTER" "$R"
    printf '%s%s│%s  %sConfig      : %s/etc/cbash/%s.env (0600 root:root)%s\n' "$B" "$MG" "$R" "$D" "$R" "$CLUSTER" "$R"
    printf '%s%s│%s  %sSocket      : %s/run/cbash/%s.sock%s\n' "$B" "$MG" "$R" "$D" "$R" "$CLUSTER" "$R"
    printf '%s%s│%s  %sService     : %s%s (%s)%s\n' "$B" "$MG" "$R" "$D" "$R" "$SERVICE_KIND" "$svc_label" "$R"
    printf '%s%s│%s  %sRéseau      : %s%s  port %s  budget %s octets%s\n' "$B" "$MG" "$R" "$D" "$R" "$cidr" "$port" "$budget" "$R"
    printf '%s%s╰──────────────────────────────────────────────────────────────╯%s\n\n' "$B" "$MG" "$R"
    printf '  %sPour utiliser ton cluster :%s\n' "$B" "$R"
    printf '    %sexport CBASH_SOCKET=/run/cbash/%s.sock%s\n' "$CY" "$CLUSTER" "$R"
    printf '    %sexec cbash%s\n\n' "$CY" "$R"
    printf '  %sPuis dans cbash : %sdeclare -C HELLO=world%s  %s·%s  %sshared_status%s\n' \
        "$D" "$B" "$R" "$D" "$R" "$B" "$R"
    if [ "${USER_ADDED_TO_GROUP:-0}" -eq 1 ]; then
        printf '\n  %sℹ Groupe cdsm modifié : déconnecte-toi / reconnecte-toi (ou lance newgrp cdsm) avant de lancer cbash.%s\n' "$YL" "$R"
    fi
    printf '\n  %s%sBon cluster et que la mémoire partagée soit avec toi !%s\n\n' "$B" "$YL" "$R"
    [ "$SERVICE_OK" -eq 1 ]
}

# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

list_configured_clusters() {
    local f base
    if as_root test -d /etc/cbash; then
        # shellcheck disable=SC2016
        as_root sh -c 'for f in /etc/cbash/*.env; do
            [ -f "$f" ] || continue
            b="${f##*/}"
            printf "%s\n" "${b%.env}"
        done' 2>/dev/null || true
    fi
    for f in /usr/local/sbin/cbash-agent-* \
             /etc/init.d/cbash-agent-* \
             /etc/rc.d/init.d/cbash-agent-*; do
        [ -e "$f" ] || continue
        base="${f##*/}"
        printf '%s\n' "${base#cbash-agent-}"
    done
}

remove_rpm_packages() {
    local pkgs=()
    rpm -q cbash >/dev/null 2>&1 && pkgs+=(cbash)
    rpm -q libcdsm >/dev/null 2>&1 && pkgs+=(libcdsm)
    [ "${#pkgs[@]}" -gt 0 ] || return 0
    if command -v dnf >/dev/null 2>&1; then
        as_root dnf remove -y "${pkgs[@]}"
    elif command -v yum >/dev/null 2>&1; then
        as_root yum remove -y "${pkgs[@]}"
    else
        as_root rpm -e "${pkgs[@]}"
    fi
}

remove_source_files() {
    local p
    for p in \
        /usr/bin/cbash /usr/bin/cdsm-agent \
        /usr/lib64/cbash /usr/lib/cbash /usr/local/lib/cbash \
        /usr/share/cbash \
        /usr/share/bash-completion/completions/cbash \
        /usr/local/bin/cdsm_node /usr/local/bin/cdsm_view \
        /usr/local/include/cdsm \
        /usr/local/lib/pkgconfig/libcdsm.pc \
        /usr/local/lib/libcdsm.so /usr/local/lib/libcdsm.a /usr/local/lib/libcdsm.la \
        /usr/lib/systemd/system/cbash-agent@.service \
        /usr/lib/systemd/system/cbash-agent@.socket \
        /lib/systemd/system/cbash-agent@.service \
        /lib/systemd/system/cbash-agent@.socket \
        /etc/systemd/system/cbash-agent@.service \
        /etc/systemd/system/cbash-agent@.socket; do
        if as_root test -e "$p" || as_root test -L "$p"; then
            as_root rm -rf "$p"
        fi
    done
    as_root sh -c 'rm -f /usr/local/lib/libcdsm.so.* 2>/dev/null || true'
    if command -v ldconfig >/dev/null 2>&1; then
        as_root ldconfig
    fi
}

remove_cluster_files() {
    local cluster="$1"
    local name="cbash-agent-${cluster}"
    local script="/etc/init.d/${name}"
    local script_rc="/etc/rc.d/init.d/${name}"
    local launcher="/usr/local/sbin/${name}"
    local pidfile="/run/${name}.pid"

    if command -v systemctl >/dev/null 2>&1 && [ -d /run/systemd/system ]; then
        as_root systemctl disable --now "cbash-agent@${cluster}.service" \
            "cbash-agent@${cluster}.socket" >/dev/null 2>&1 || true
        as_root systemctl reset-failed "cbash-agent@${cluster}.service" \
            "cbash-agent@${cluster}.socket" >/dev/null 2>&1 || true
    fi
    if command -v rc-service >/dev/null 2>&1; then
        as_root rc-service "$name" stop >/dev/null 2>&1 || true
    fi
    if command -v rc-update >/dev/null 2>&1; then
        as_root rc-update del "$name" default >/dev/null 2>&1 || true
    fi
    if as_root test -x "$script"; then
        as_root "$script" stop >/dev/null 2>&1 || true
    fi
    if as_root test -x "$script_rc"; then
        as_root "$script_rc" stop >/dev/null 2>&1 || true
    fi
    if command -v update-rc.d >/dev/null 2>&1; then
        as_root update-rc.d "$name" remove >/dev/null 2>&1 || true
    fi
    if command -v chkconfig >/dev/null 2>&1; then
        as_root chkconfig --del "$name" >/dev/null 2>&1 || true
    fi

    if as_root test -f "$pidfile"; then
        local pid i=0
        pid="$(as_root cat "$pidfile" 2>/dev/null || true)"
        if [ -n "$pid" ] && as_root kill -0 "$pid" 2>/dev/null; then
            as_root kill "$pid" 2>/dev/null || true
            while [ "$i" -lt 30 ] && as_root kill -0 "$pid" 2>/dev/null; do
                sleep 0.1
                i=$((i + 1))
            done
            as_root kill -9 "$pid" 2>/dev/null || true
        fi
        as_root rm -f "$pidfile"
    fi

    as_root rm -f "$script" "$script_rc" "$launcher" "/etc/cbash/${cluster}.env"
    as_root rm -f "/run/cbash/${cluster}.sock"
}

run_uninstall() {
    section "Désinstallation" "Démontage de cbash / libcdsm"
    detect_os
    info "OS : ${OS_NAME} — gestionnaire de paquets : ${PKG_MGR}"

    local all_clusters=() targets=() cluster
    mapfile -t all_clusters < <(list_configured_clusters | sort -u)
    if [ -n "$OPT_CLUSTER" ]; then
        validate_cluster_name "$OPT_CLUSTER" || die "nom de cluster invalide : $OPT_CLUSTER"
        targets=("$OPT_CLUSTER")
    elif [ "${#all_clusters[@]}" -gt 0 ]; then
        targets=("${all_clusters[@]}")
    fi

    local remaining=0 is_target keep
    for cluster in "${all_clusters[@]}"; do
        is_target=0
        for keep in "${targets[@]}"; do
            [ "$cluster" = "$keep" ] && is_target=1
        done
        [ "$is_target" -eq 0 ] && remaining=$((remaining + 1))
    done
    local full_remove=0
    [ "$remaining" -eq 0 ] && full_remove=1

    local rpm_present=0
    if command -v rpm >/dev/null 2>&1; then
        if rpm -q cbash >/dev/null 2>&1 || rpm -q libcdsm >/dev/null 2>&1; then
            rpm_present=1
        fi
    fi

    info "Clusters configurés : ${all_clusters[*]:-(aucun)}"
    info "Clusters ciblés     : ${targets[*]:-(aucun)}"
    if [ "$full_remove" -eq 1 ]; then
        if [ "$rpm_present" -eq 1 ]; then
            info "Binaires            : suppression des paquets RPM cbash/libcdsm"
        else
            info "Binaires            : suppression des fichiers installés depuis les sources"
        fi
        info "Service/configuration : suppression complète (compte cdsm-agent, groupe cdsm)"
    else
        info "D'autres clusters restent configurés : binaires et compte cdsm-agent conservés"
    fi

    if [ "$ASSUME_YES" -ne 1 ]; then
        if [ "$INTERACTIVE" -ne 1 ]; then
            die "désinstallation non interactive : ajoute --yes pour confirmer"
        fi
        if ! ask_yes_no "Confirmer la désinstallation ?" "n"; then
            info "Désinstallation annulée."
            return 0
        fi
    fi

    for cluster in "${targets[@]}"; do
        remove_cluster_files "$cluster"
        ok "cluster ${cluster} : service, socket et configuration supprimés"
    done

    if [ "$full_remove" -eq 1 ]; then
        as_root rm -f /etc/tmpfiles.d/cbash.conf
        as_root rmdir /etc/cbash 2>/dev/null || true
        as_root rm -rf /run/cbash /var/lib/cbash-agent

        if [ "$rpm_present" -eq 1 ]; then
            run_spin "Suppression des paquets RPM cbash/libcdsm" remove_rpm_packages
            ok "paquets RPM cbash/libcdsm supprimés"
        fi
        run_spin "Suppression des fichiers et unités installés" remove_source_files
        ok "binaires, bibliothèques et unités systemd supprimés"

        if command -v systemctl >/dev/null 2>&1 && [ -d /run/systemd/system ]; then
            as_root systemctl daemon-reload >/dev/null 2>&1 || true
        fi

        if id cdsm-agent >/dev/null 2>&1; then
            if command -v userdel >/dev/null 2>&1; then
                as_root userdel cdsm-agent >/dev/null 2>&1 || true
            elif command -v deluser >/dev/null 2>&1; then
                as_root deluser cdsm-agent >/dev/null 2>&1 || true
            fi
            if ! id cdsm-agent >/dev/null 2>&1; then
                ok "compte de service cdsm-agent supprimé"
            else
                warn "compte cdsm-agent non supprimé (à retirer manuellement)"
            fi
        fi
        if getent group cdsm >/dev/null 2>&1 || grep -q '^cdsm:' /etc/group 2>/dev/null; then
            if command -v groupdel >/dev/null 2>&1; then
                as_root groupdel cdsm >/dev/null 2>&1 || true
            elif command -v delgroup >/dev/null 2>&1; then
                as_root delgroup cdsm >/dev/null 2>&1 || true
            fi
            if ! { getent group cdsm >/dev/null 2>&1 || grep -q '^cdsm:' /etc/group 2>/dev/null; }; then
                ok "groupe cdsm supprimé"
            else
                warn "groupe cdsm non supprimé (utilisé ailleurs ?)"
            fi
        fi
        if [ -d "$OPENSSL_PREFIX" ]; then
            warn "OpenSSL statique conservé dans ${OPENSSL_PREFIX} (supprimez-le manuellement si souhaité)"
        fi
        printf '\n  %s%sDésinstallation terminée. À bientôt dans le cluster !%s\n\n' "$B" "$GR" "$R"
    else
        printf '\n  %s%sCluster(s) retiré(s). Les autres clusters restent opérationnels.%s\n\n' "$B" "$GR" "$R"
    fi
}

main() {
    parse_args "$@"
    setup_ui
    banner
    setup_privileges
    mkdir -p /tmp
    TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/cbash-install.XXXXXX")"

    if [ "$UNINSTALL" -eq 1 ]; then
        run_uninstall
        return 0
    fi

    section "1/4" "Détection de la machine"
    detect_os
    info "OS : ${OS_NAME} (${ARCH}, ${LIBC}${GLIBC_VERSION:+ ${GLIBC_VERSION}})"
    info "Gestionnaire de paquets : ${PKG_MGR}"
    if command -v cbash >/dev/null 2>&1; then
        info "cbash déjà présent : mise à jour de l'installation existante"
    else
        info "cbash absent : installation fraîche"
    fi
    ensure_downloader
    choose_mode
    resolve_version
    if [ "$INSTALL_MODE" = "rpm" ]; then
        info "Mode choisi : RPM portables GitHub (${VERSION_TAG})"
        install_from_rpm
    else
        info "Mode choisi : compilation depuis les sources GitHub (${VERSION_TAG})"
        install_from_source
    fi

    verify_binaries
    if [ "$NO_CONFIG" -eq 1 ]; then
        printf '\n  %s✔ Installation terminée (configuration ignorée avec --no-config).%s\n\n' "$GR" "$R"
        return 0
    fi
    configure_cluster
}

main "$@"
