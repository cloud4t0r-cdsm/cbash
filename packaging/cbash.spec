%global debug_package %{nil}
%define _binary_payload w6.gzdio
%{!?_unitdir:%global _unitdir /usr/lib/systemd/system}

Name:           cbash
Version:        1.0.3
# Release générique : pas de balise de distribution, fichier sans suffixe .fcXX.
Release:        1
Summary:        Shared bash variables over libcdsm
License:        GPL-3.0-only
URL:            https://gitlab.cloud4t0r.freeddns.org/cdsm/cbash
Source0:        %{name}-%{version}.tar.gz
BuildRequires:  gcc make patch curl git bison
Requires:       libcdsm >= 1.0.3

%{!?cdsm_dir:%global cdsm_dir ../libcdsm}

%description
cbash provides a patched bash shell (cbash) whose declared cluster variables
are synchronized automatically between cbash sessions and machines through
cdsm-agent (libcdsm transport) with per-key LWW merge. It also provides the
local agent, its auto-loaded sharedvars.so builtin, systemd socket units and
bash completion.

%prep
%setup -q

%build
%if 0%{?portable_stage:1}
# Binaires construits en base Debian 11 (glibc 2.31) par ci/build_portable_rpm.sh.
%else
make CDSM_DIR=%{cdsm_dir} CDSM_RPATH= build/libcbashvars.a build/cdsm-agent
# Shell cbash = bash 5.3.15 + patch cbash-cluster, et builtin compilé contre
# les en-têtes patchés (attribut att_cluster).
M4_WORKDIR="$PWD/m4-build" JOBS="${JOBS:-%{?_smp_build_ncpus}%{!?_smp_build_ncpus:4}}" \
    sh bash/build_patched.sh
%endif

%install
%if 0%{?portable_stage:1}
mkdir -p %{buildroot}
cp -a %{portable_stage}/usr %{buildroot}/
%else
install -D -m 0755 build/cdsm-agent %{buildroot}%{_bindir}/cdsm-agent
install -D -m 0755 m4-build/build/bash %{buildroot}%{_bindir}/cbash
install -D -m 0755 m4-build/sharedvars-bash53.so \
    %{buildroot}%{_libdir}/cbash/sharedvars.so
%endif
install -D -m 0644 packaging/cbash-completion.bash \
    %{buildroot}%{_datadir}/bash-completion/completions/cbash
install -D -m 0644 packaging/cbash.env.example \
    %{buildroot}%{_datadir}/cbash/cbash.env.example
make install-systemd DESTDIR=%{buildroot} SYSTEMD_UNIT_DIR=%{_unitdir}

%files
%license LICENSE
%doc README.md docs/INSTALL.md docs/M4_PLAN.md
%{_bindir}/cbash
%{_bindir}/cdsm-agent
%{_libdir}/cbash/sharedvars.so
%{_datadir}/cbash/cbash.env.example
%{_datadir}/bash-completion/completions/cbash
%{_unitdir}/cbash-agent@.service
%{_unitdir}/cbash-agent@.socket

%changelog
* Fri Jan 01 2027 Cloud4t0r <superbezo@hotmail.fr> - 1.0.3-1
- Release 1.0.3 : reconstruit avec libcdsm 1.0.3 (protocole v9,
  fragmentation des snapshots/deltas) ; Requires libcdsm >= 1.0.3.
* Wed Dec 30 2026 Cloud4t0r <superbezo@hotmail.fr> - 1.0.2-1
- Release 1.0.2 : reconstruit avec libcdsm 1.0.2 (protocole v8, delta sync) ;
  Requires libcdsm >= 1.0.2.
* Tue Dec 22 2026 Cloud4t0r <superbezo@hotmail.fr> - 1.0.1-1
- Release 1.0.1 : installateur install.sh (RPM GitHub/sources, configuration
  interactive, services systemd/OpenRC/SysV, --uninstall), selection
  automatique de CBASH_SOCKET, messages multi-clusters, synchro GitHub
  (miroir, releases RPM, issues, PR/MR), correctif du nom de variable
  CDSM_AGENT_SYNC_TIMEOUT_MS et glyphe 0 de la banniere.
* Thu Dec 17 2026 Cloud4t0r <superbezo@gmail.com> - 1.0.0-1
- Release 1.0.0 : GC automatique des tombes, SUBSCRIBE/NOTIFY, reset LWW,
  RPM portables glibc 2.31 signes, terminfo statique (compatible Fedora/Rocky 9).
* Tue Dec 15 2026 Cloud4t0r <superbezo@gmail.com> - 0.1.0-1
- Initial RPM package
