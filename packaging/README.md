# packaging — service systemd et paquet

Jalon M3. L'agent M2 sait déjà recevoir une socket de systemd
(`LISTEN_FDS`/`LISTEN_PID`, fd 3) et lit ses options réseau dans
l'environnement (`CBASH_TOKEN`, `CBASH_CIDR`, `CBASH_PORT`, `CBASH_BUDGET`,
`CBASH_GROUP`) quand elles ne sont pas passées en ligne de commande.

## Installation via Makefile (staging)

```sh
make install DESTDIR=/tmp/stage PREFIX=/usr/local
make install-systemd DESTDIR=/tmp/stage
```

Pose l'agent, le builtin, `cbash.bash` (builtins + `PROMPT_COMMAND=shared_sync`),
la complétion bash et les unités systemd.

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
