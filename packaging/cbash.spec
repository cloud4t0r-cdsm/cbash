%global debug_package %{nil}

Name:           cbash
Version:        0.1.0
Release:        1%{?dist}
Summary:        Shared bash variables over libcdsm
License:        GPL-3.0-only
URL:            https://gitlab.cloud4t0r.freeddns.org/cdsm/cbash
Source0:        %{name}-%{version}.tar.gz
BuildRequires:  gcc make bash-devel
Requires:       libcdsm >= 1.0.0

%{!?cdsm_dir:%global cdsm_dir ../libcdsm}

%description
cbash synchronizes shell variables between bash sessions and machines through
cdsm-agent (libcdsm transport) with per-key LWW merge. It provides the local
agent, the loadable bash builtin sharedvars.so, an activation helper and a
bash completion file.

%prep
%setup -q

%build
make CDSM_DIR=%{cdsm_dir} CDSM_RPATH=

%install
make install DESTDIR=%{buildroot} PREFIX=/usr LIBDIR=%{_libdir} \
     DATADIR=%{_datadir} CDSM_DIR=%{cdsm_dir} CDSM_RPATH=
make install-systemd DESTDIR=%{buildroot} SYSTEMD_UNIT_DIR=%{_unitdir}

%files
%license LICENSE
%doc README.md docs/INSTALL.md docs/M4_PLAN.md
%{_bindir}/cdsm-agent
%{_libdir}/cbash/sharedvars.so
%{_datadir}/cbash/cbash.bash
%{_datadir}/cbash/cbash.env.example
%{_datadir}/bash-completion/completions/cbash
%{_unitdir}/cbash-agent@.service
%{_unitdir}/cbash-agent@.socket

%changelog
* Tue Dec 15 2026 Cloud4t0r <superbezo@gmail.com> - 0.1.0-1
- Initial RPM package
