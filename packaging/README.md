# packaging — service systemd et paquet

Jalon M3/M4. L'agent recoit sa socket de systemd (`LISTEN_FDS`/`LISTEN_PID`,
fd 3) et lit ses options réseau dans l'environnement (`CBASH_TOKEN`,
`CBASH_CIDR`, `CBASH_PORT`, `CBASH_BUDGET`, `CBASH_GROUP`) quand elles ne sont
pas passées en ligne de commande. Le paquet `cbash` installe le shell patché
`cbash`, l'agent, `sharedvars.so` (compilé contre les en-têtes patchés), la
complétion et les unités systemd.

## Installation via Makefile (staging)

```sh
make install DESTDIR=/tmp/stage PREFIX=/usr/local
make install-cbash DESTDIR=/tmp/stage PREFIX=/usr/local \
     M4_CBASH="$M4_CBASH" M4_SHAREDVARS="$M4_SHAREDVARS"
make install-systemd DESTDIR=/tmp/stage
```

Pose l'agent, le builtin, le shell `cbash`, l'exemple d'environnement, la
complétion bash et les unités systemd. Aucun helper de chargement dans un bash
standard n'est fourni.

## Installation manuelle (Fedora)

```sh
# groupe autorisé + compte de service
getent group cdsm >/dev/null || groupadd --system cdsm
getent passwd cdsm-agent >/dev/null || \
  useradd --system --gid cdsm --home-dir /var/lib/cbash-agent \
          --shell /usr/sbin/nologin cdsm-agent

# configuration protégée : le token n'est pas dans la ligne de commande
install -d -m 0750 -o root -g cdsm /etc/cbash
install -m 0600 -o root -g root packaging/cbash.env.example /etc/cbash/moncluster.env
$EDITOR /etc/cbash/moncluster.env

# unités (socket + service)
install -m 0644 packaging/cbash-agent@.socket /etc/systemd/system/
install -m 0644 packaging/cbash-agent@.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable --now cbash-agent@moncluster.socket
```

Les utilisateurs autorisés doivent être membres du groupe `cdsm` :

```sh
usermod -aG cdsm alice
usermod -aG cdsm bob
```

Le socket est créé par systemd dans `/run/cbash/moncluster.sock`
(`0660 root:cdsm`). Le premier client réveille l'agent ; l'agent reçoit le fd
via `LISTEN_FDS` et ne recrée pas le socket.

## RPM

`ci/build_portable_rpm.sh` compile les binaires dans un conteneur **Debian 11
(glibc 2.31)** (`buildpack-deps:bullseye`, sans APT) avec OpenSSL, zlib et
libtinfo/termcap statiques, puis empaquette `cbash-1.0.0-1.x86_64.rpm` sur l'hôte avec
`rpmbuild -bb` et `packaging/cbash.spec` (staging prébuilt, payload gzip). Le spec construit le
shell patché avec `bash/build_patched.sh` et installe `/usr/bin/cbash`,
`/usr/bin/cdsm-agent`, `/usr/lib64/cbash/sharedvars.so`, la complétion et les
unités. Le job CI `rpm-job` conserve le RPM en artifact (`expire_in: never`)
et l'uploade en Generic Package sur tag. Les RPM sont signés GPG en CI avec la clé
stockée dans les variables protégées `RPM_GPG_PRIVATE_KEY` / `RPM_GPG_KEY_ID`
(clé publique `packaging/RPM-GPG-KEY-cloud4t0r.asc`, empreinte
`96212C2ED364CDF09CDD09CAFF491709126ABD7C`). Le paquet requiert une glibc ≥ 2.31
(sans dépendance `libtinfo.so.6`) ; pour une base antérieure, installer depuis
les sources.
`ci/build_rpm.sh` reste le build RPM natif Fedora pour usage local.

## Limites

- Le compte `cdsm-agent` doit avoir accès aux segments POSIX `/dev/shm` et
  aux ports `port`/`port+1`/`port+2` (pas de `PrivateIPC` dans l'unité).
- Plusieurs clusters = plusieurs instances `%i` (fichier env et socket
  distincts).
- Le test local `make check-socket` couvre la socket activation
  (`systemd-socket-activate`) ; `systemd-analyze verify --root=<staging>` valide
  les unités avec le binaire installé.
- L'autorisation par groupe (`SO_PEERCRED`/`SO_PEERGROUPS`) est couverte par
  `make check-auth` (`tests/test_auth.py`, root + `setpriv`) : agent sous uid
  `nobody` avec groupe autorisé → accepté ; groupe non autorisé → refusé. Le
  scénario complet avec les unités systemd installées et le compte
  `cdsm-agent` reste à rejouer sur la cible.
- Le fichier `/etc/cbash/<cluster>.env` est `0600 root:root` : systemd lit
  `EnvironmentFile=` avant de passer à `User=cdsm-agent`, donc le token réseau
  n'est pas lisible par les membres du groupe `cdsm` (socket seulement).
- Le build RPM du shell cbash reconstruit bash depuis Savannah/GNU (réseau
  requis dans le job CI, comme pour le job M4).
