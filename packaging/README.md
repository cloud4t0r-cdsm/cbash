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
install -m 0640 -o root -g cdsm packaging/cbash.env.example /etc/cbash/moncluster.env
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

`ci/build_rpm.sh` construit `cbash-0.1.0-1.x86_64.rpm` à partir de
`git archive` et `rpmbuild -bb` avec `packaging/cbash.spec`. Le spec construit
le shell patché avec `bash/build_patched.sh` et installe `/usr/bin/cbash`,
`/usr/bin/cdsm-agent`, `/usr/lib64/cbash/sharedvars.so`, la complétion et les
unités. Le job CI `rpm-job` conserve le RPM en artifact (`expire_in: never`)
et l'uploade en Generic Package sur tag. Le nom est générique (sans `.fcXX`) ;
le binaire reste lié à l'ABI de l'image de build (glibc/OpenSSL).

## Limites

- Le compte `cdsm-agent` doit avoir accès aux segments POSIX `/dev/shm` et
  aux ports `port`/`port+1`/`port+2` (pas de `PrivateIPC` dans l'unité).
- Plusieurs clusters = plusieurs instances `%i` (fichier env et socket
  distincts).
- Le test local `make check-socket` couvre la socket activation
  (`systemd-socket-activate`) ; `systemd-analyze verify --root=<staging>` valide
  les unités avec le binaire installé.
- L'autorisation par groupe (`SO_PEERCRED`/`SO_PEERGROUPS`) a été vérifiée avec
  `setpriv` et avec un second compte local réel (uid 1002, gid du groupe
  autorisé) : accepté ; uid hors groupe : refusé. Le scénario complet
  systemd + deux comptes membres de `cdsm` reste à rejouer sur la cible.
- Le build RPM du shell cbash reconstruit bash depuis Savannah/GNU (réseau
  requis dans le job CI, comme pour le job M4).
