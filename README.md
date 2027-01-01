# cbash — variables bash partagées entre machines

Projet F-1 : shell **cbash** (GNU bash 5.3.15 patché) dont les variables
marquées `declare -C` sont partagées automatiquement entre sessions et
machines, au-dessus de la bibliothèque de transport
[`libcdsm`](../libcdsm) (dépôt `cdsm/libcdsm`).

**Statut : v1.0.2 (release 2026-12-22).** Le projet ne propose que le shell cbash :
pas de chargement de builtins dans un bash standard, pas de commandes
`shared_sync` ni `shared_get` — la synchronisation et la lecture sont
automatiques.

- **M0** : `libvars` (table TLV, budget, merge LWW), `cdsm-agent` (RPC Unix).
- **M1** : hook de merge `cdsm_set_merge_fn` dans `libcdsm`, transport
  `cdsm-agent` ↔ `libcdsm`, convergence multi-nœuds LWW.
- **M2** : reprise de `max_seen` au redémarrage, valeurs binaires RPC,
  redémarrage brutal SIGKILL, tombes LWW.
- **M3** : socket activation systemd (`LISTEN_FDS`/`LISTEN_PID`), options par
  variables d'environnement protégées, auth multi-uid par groupe
  (`SO_PEERCRED` + `SO_PEERGROUPS`), unités systemd, RPM x86_64.
- **M4** : patch bash `bash/cbash-cluster.patch` intégré à un shell `cbash`,
  attribut `declare -C`, hooks SET/UNSET, synchronisation automatique
  (prompt + commandes non interactives), chargement automatique du builtin,
  `cbash --version` affiche `cbash 1.0.2@cloud4t0r`.

GC des tombes : automatique avec TTL configurable (`CBASH_TOMBSTONE_TTL_S`,
défaut 7 jours, intervalle `CBASH_GC_INTERVAL_S`, défaut 60 s) et purge
immédiate possible via `shared_reset --yes` (marqueur de reset LWW).
`SUBSCRIBE`/`NOTIFY` : chaque `cbash` garde un abonnement persistant auprès de
l'agent ; un changement local ou fusionné envoie une notification de révision
et le shell ne refait un `LIST` qu'à ce moment-là (repli pull complet à la
reconnexion). La synchronisation reste appliquée aux frontières de commande
(prompt / commande de haut niveau), pas au milieu d'une commande bloquante.
Limite restante : nœuds hors ligne plus longtemps que le TTL des tombes à
prendre en compte pour le GC.

## Installation et exemples

**Procédure complète (RPM x86_64, sources, systemd, exemples) :
[`docs/INSTALL.md`](docs/INSTALL.md).**

### Installation automatique : `install.sh`

Un installateur interactif et coloré (bannière `cloud4t0r / cbash`, animation
de chargement) gère l'installation ou la mise à jour complète :

```sh
curl -fsSL https://raw.githubusercontent.com/cloud4t0r-cdsm/cbash/main/install.sh | bash
```

Ou, plus prudent, télécharger puis lire avant d'exécuter :

```sh
curl -fsSLO https://raw.githubusercontent.com/cloud4t0r-cdsm/cbash/main/install.sh
less install.sh
bash install.sh
```

Le script (à lancer avec `sudo`/root, ou il demandera `sudo`) :

- **détecte la machine** (architecture, OS, libc/glibc, paquets) et choisit :
  - les **RPM portables GitHub Releases** (`libcdsm` + `cbash`) si x86_64,
    glibc ≥ 2.31 et distribution RPM avec `dnf`/`yum` (Fedora, RHEL/Rocky 9+...) :
    clé GPG importée, signatures `rpm --checksig` vérifiées, installation ou
    **mise à jour** via `dnf`/`yum`/`rpm` ;
  - sinon, la **compilation depuis les sources GitHub** : dépendances de build,
    OpenSSL 3.5.4 statique construit automatiquement si l'OpenSSL système n'a
    pas Argon2id, `libcdsm`, puis `cbash` + GNU bash 5.3.15 patché + builtin ;
- détecte si `cbash` est déjà installé et effectue une **mise à jour** ;
- demande ensuite les **paramètres du cluster CDSM** avec des valeurs par
  défaut (Entrée pour accepter) :
  - nom du cluster (`moncluster`),
  - token (réutilisé si existant, sinon généré automatiquement en 64 hex),
  - CIDR (détecté depuis le réseau local, ex. `192.168.1.0/24`),
  - port TCP (`9000`),
  - budget de la table (`1048576` octets),
  - options avancées optionnelles (timeout de synchro, intervalle GC, TTL des
    tombstones) ;
- propose soit le cluster par défaut **`moncluster`**, soit un nom de cluster
  personnalisé (ou `--cluster NAME` en non-interactif) ;
- écrit `/etc/cbash/<cluster>.env` en `0600 root:root` (répertoire `/etc/cbash`
  en `0750 root:cdsm` pour que `cbash` puisse lister les clusters), crée le
  groupe `cdsm` et le compte `cdsm-agent`, ajoute l'utilisateur au groupe `cdsm`
  (proposé) ;
- installe et **lance le service** avec démarrage automatique au boot :
  - **systemd** : `cbash-agent@<cluster>.socket` + `cbash-agent@<cluster>.service`
    (`systemctl enable --now`, tmpfiles `/run/cbash`) ;
  - **OpenRC** : `/etc/init.d/cbash-agent-<cluster>` + `rc-update` ;
  - **SysV init** : `/etc/init.d/cbash-agent-<cluster>` + `update-rc.d`/`chkconfig` ;
  - sans gestionnaire d'init : lanceur manuel `/usr/local/sbin/cbash-agent-<cluster>`.

À la fin, il affiche le résumé et la commande à utiliser :

```sh
export CBASH_SOCKET=/run/cbash/<cluster>.sock
exec cbash
```

Options utiles :

```sh
bash install.sh --help
bash install.sh --version v1.0.2        # version GitHub à installer
bash install.sh --from-rpm              # forcer les RPM
bash install.sh --from-source           # forcer les sources
bash install.sh --no-config             # installer sans configurer de cluster
bash install.sh --cluster prod --cidr 10.0.0.0/24 --port 9100 --budget 2097152
bash install.sh --non-interactive       # valeurs par défaut
bash install.sh --plain                 # sans couleurs ni animations
```

> Le script est disponible publiquement dans le miroir GitHub :
> [`cloud4t0r-cdsm/cbash/install.sh`](https://github.com/cloud4t0r-cdsm/cbash/blob/main/install.sh).

### Désinstallation : `install.sh --uninstall`

L’installateur gère aussi le démontage complet ou partiel de l’installation :

```sh
# Désinstallation complète (demande confirmation)
sudo bash install.sh --uninstall

# Sans question (scripts / automatisation)
sudo bash install.sh --uninstall --yes

# Retirer uniquement un cluster, en conservant les binaires et les autres clusters
sudo bash install.sh --uninstall --cluster moncluster --yes

# Depuis GitHub sans télécharger le script
curl -fsSL https://raw.githubusercontent.com/cloud4t0r-cdsm/cbash/main/install.sh \
  | sudo bash -s -- --uninstall
```

Ce que fait `--uninstall` :

- arrête, désactive et supprime le service du/des cluster(s) ciblé(s) et ses
  intégrations d’init : systemd (`cbash-agent@<cluster>.socket` + `.service`),
  OpenRC ou SysV init (`/etc/init.d/cbash-agent-<cluster>`), lanceur
  `/usr/local/sbin/cbash-agent-<cluster>` et pidfile éventuel ;
- supprime le socket `/run/cbash/<cluster>.sock`, le fichier
  `/etc/cbash/<cluster>.env` et les scripts d’init associés ;
- **si c’est le dernier cluster** (désinstallation complète) :
  - retire les paquets RPM `cbash` + `libcdsm` (`dnf`/`yum`/`rpm`) ou, en
    installation sources, les binaires, bibliothèques, en-têtes, complétion et
    unités systemd installés ;
  - supprime `/etc/tmpfiles.d/cbash.conf`, `/etc/cbash`, `/run/cbash`,
    `/var/lib/cbash-agent`, les unités systemd résiduelles, le compte
    `cdsm-agent` et le groupe `cdsm` ;
  - conserve le préfixe OpenSSL statique `/opt/openssl-3.5.4` s’il a été
    construit lors d’une installation depuis les sources (un avertissement
    rappelle de le supprimer manuellement si souhaité) ;
- si d’autres clusters restent configurés (`--cluster` ciblé), les binaires,
  le compte `cdsm-agent`, le groupe `cdsm` et les autres services sont
  conservés.

Sans `--yes`, la désinstallation demande une confirmation interactive
(`n` par défaut). Avec `--non-interactive` et sans `--yes`, elle refuse de
continuer pour éviter une suppression accidentelle.

Résumé :

```sh
# RPM portables (glibc >= 2.31, OpenSSL/zlib/terminfo statiques ; artifacts de
# pipeline ou Generic Packages sur tag) — sinon installation depuis les sources
sudo dnf install ./libcdsm-1.0.2-1.x86_64.rpm ./cbash-1.0.2-1.x86_64.rpm

# ou depuis les sources
cd ../libcdsm && ./autoregenere.sh && cd build && sudo make install && sudo ldconfig
cd /chemin/cbash && make CDSM_DIR=../libcdsm
sh bash/build_patched.sh
. /tmp/cbash-m4/paths.env
sudo make install CDSM_DIR=../libcdsm PREFIX=/usr LIBDIR=/usr/lib64
sudo make install-cbash M4_CBASH="$M4_CBASH" M4_SHAREDVARS="$M4_SHAREDVARS" \
     PREFIX=/usr LIBDIR=/usr/lib64
sudo make install-systemd SYSTEMD_UNIT_DIR=/usr/lib/systemd/system
sudo ldconfig
```

Exemple minimal avec un agent de test :

```sh
./build/cdsm-agent --socket /tmp/cbash.sock &
export CBASH_SOCKET=/tmp/cbash.sock
export CBASH_BUILTIN=/tmp/cbash-m4/sharedvars-bash53.so   # en dev
/tmp/cbash-m4/build/cbash --noprofile --norc
```

Dans cbash :

```bash
declare -C FOO=bar        # variable partagée (attribut C)
FOO=baz                   # propagée immédiatement à l'agent
declare -Cx EXPORTED=1    # partagée + exportée dans l'environnement
unset FOO                 # tombe LWW propagée
shared_list               # variables non supprimées de l'agent
shared_status             # max_seen / count / budget
shared_reset --yes        # purge toutes les tombes/variables (reset LWW)
```

Un autre cbash sur le même agent (ou une autre machine) voit `FOO` et les
mises à jour automatiquement, sans commande de synchronisation :

```bash
cbash
echo "$FOO"               # valeur à jour
FOO=nouvelle              # propagée
```

### Sélection automatique du cluster (`CBASH_SOCKET`)

Au démarrage de `cbash`, si la variable `CBASH_SOCKET` n'est pas définie :

- s'il existe **exactement un** fichier `/etc/cbash/<cluster>.env`, `cbash`
  initialise et exporte automatiquement
  `CBASH_SOCKET=/run/cbash/<cluster>.sock` ;
- s'il existe **zéro ou plusieurs** fichiers `/etc/cbash/*.env`, `CBASH_SOCKET`
  reste non définie. Si `declare -C` est utilisé (ou une commande de cluster),
  un message d'erreur explicite liste les clusters disponibles dans
  `/etc/cbash` et indique la valeur à définir, par exemple :
  ```text
  sharedvars: CBASH_SOCKET non defini — clusters disponibles dans /etc/cbash : moncluster, prod
  sharedvars: definir CBASH_SOCKET=/run/cbash/<cluster>.sock (ex. export CBASH_SOCKET=/run/cbash/moncluster.sock) puis relancer cbash
  ```
- si `CBASH_SOCKET` est explicitement définie, elle est toujours prioritaire.

Le répertoire `/etc/cbash` est en `0750 root:cdsm` (les fichiers `.env` restent
en `0600 root:root`) pour que les membres du groupe `cdsm` puissent lister les
clusters disponibles sans lire les secrets.

## Architecture retenue

```
cbash A ─┐
cbash B ─┼─ socket Unix ─► cdsm-agent ─► libcdsm ─► LAN
cbash C ─┘  (1 par machine/cluster)
```

- **Shell cbash** : bash 5.3.15 + patchs officiels GNU + patch
  `bash/cbash-cluster.patch`. L'attribut `declare -C` marque une variable
  scalaire comme variable de cluster ; toute affectation/unset déclenche un
  hook C vers le builtin. Le shell charge automatiquement `sharedvars.so` au
  démarrage (`$CBASH_BUILTIN`, puis `/usr/local/lib`, `/usr/lib64`,
  `/usr/lib`).
- **Synchronisation automatique** : hook de prompt avant chaque invite en
  interactif, et avant chaque commande de haut niveau en non interactif
  (scripts, `-c`). Les valeurs distantes sont appliquées avec l'attribut `C` ;
  les tombes distantes retirent les copies locales. Aucun `shared_sync` ni
  `shared_get` n'est exposé.
- **Agent système partagé par machine** (`cdsm-agent`) : détient le segment
  et les threads réseau, expose une table de variables en mémoire via socket
  Unix (`/run/cbash/<cluster>.sock`, 0660 `root:cdsm`, `SO_PEERCRED` +
  `SO_PEERGROUPS`). Plusieurs uid sur la même machine partagent le cluster via
  le groupe autorisé (`cdsm`).
- **Merge LWW par clé** `(version Lamport, origine)` avec hook de merge dans
  `libcdsm` ; sérialisation complète de la table dans le segment, budget 1 Mio
  par défaut, identique sur le cluster.
- **Démarrage par systemd socket activation** : le premier client réveille
  l'agent système. En développement, un agent explicite avec `--socket` est
  possible ; le builtin ne lance jamais un agent sous un autre uid.

Décisions détaillées : [`docs/DESIGN_F1.md`](docs/DESIGN_F1.md),
[`docs/M4_PLAN.md`](docs/M4_PLAN.md).

## Arborescence

| Dossier | Rôle | Jalon |
|---|---|---|
| `libvars/` | Table TLV de variables : sérialisation, budget, merge LWW pur | M0 |
| `agent/` | `cdsm-agent` : démon local, RPC socket Unix, transport `libcdsm` + hook merge | M0/M1 |
| `builtin/` | `sharedvars.so` : chargé automatiquement par cbash ; admin `shared_export`, `shared_unset`, `shared_status`, `shared_list`, `shared_reset --yes` | M4 |
| `bash/` | Patch `cbash-cluster.patch` et script `build_patched.sh` | M4 |
| `tests/` | Tests unitaires libvars, RPC, transport, socket, cbash M4 | M0+ |
| `packaging/` | Spec RPM, unités systemd, exemple d'environnement, complétion | M3 |
| `docs/` | Installation, conception, plan M4 | — |

## Compilation et tests

```sh
make check            # test_vars, 426 assertions attendues
make check-client     # client RPC (faux serveur socketpair), PASS attendu
make check-asan       # ASan + UBSan + LeakSanitizer
make check-agent      # RPC agent, 99 assertions attendues
make check-socket     # socket activation via systemd-socket-activate
make check-transport  # deux agents loopback libcdsm, 25 assertions (~55 s)
make check-auth       # auth multi-uid (root + setpriv, 8 assertions)
make check-asan-agent # test_agent + test_transport sous ASan/UBSan

make CDSM_DIR=../libcdsm
sh bash/build_patched.sh
. /tmp/cbash-m4/paths.env
make CDSM_DIR=../libcdsm check-m4 M4_BASH="$M4_BASH" M4_SHAREDVARS="$M4_SHAREDVARS"
                      # cbash auto-chargé/sync auto, 31 assertions attendues
make CDSM_DIR=../libcdsm check-asan-m4 M4_BASH="$M4_BASH" \
     M4_SHAREDVARS_ASAN="$M4_SHAREDVARS_ASAN"   # même scénario sous ASan/UBSan
```

Le transport lie `../libcdsm/build/src/.libs/libcdsm` par défaut
(`CDSM_DIR=...` pour surcharger) ; construire `libcdsm` avant.

Couverture : `ci/coverage.sh` (build `--coverage -O2 -g` dans `build-cov/`,
`check`, `check-client`, `check-agent`, `check-socket`, `check-transport`,
`check-auth` si root, puis résumé `gcov` via `ci/gcov_summary.py`). Mesure
locale hors M4 : `libvars/vars.c` 96,0 %, `libvars/client.c` 98,3 %,
`agent/agent.c` 81,1 %. Le builtin `builtin/sharedvars.c` est couvert via le
shell patché : `M4_COVERAGE=1 sh bash/build_patched.sh` construit
`sharedvars-bash53-cov.so`, `make check-m4 M4_BASH="$M4_BASH"
M4_SHAREDVARS="$M4_SHAREDVARS_COV"` l'exécute, puis `ci/m4_coverage.sh` sort
le résumé gcov (c'est ce que fait le job CI `m4-bash-patch-job`).

Installation dans un staging (`DESTDIR`) :

```sh
make install DESTDIR=/tmp/stage PREFIX=/usr/local
make install-cbash DESTDIR=/tmp/stage PREFIX=/usr/local \
     M4_CBASH="$M4_CBASH" M4_SHAREDVARS="$M4_SHAREDVARS"
make install-systemd DESTDIR=/tmp/stage
```

`make install` pose `cdsm-agent`, `sharedvars.so`, l'exemple d'environnement et
la complétion ; `make install-cbash` installe le shell patché `cbash` et le
`sharedvars.so` compilé contre les en-têtes patchés ; `make install-systemd`
pose les unités `cbash-agent@.socket/.service`.

`include/cbash_vars.h` documente l'API. Format filaire v3 : en-tête 48 o
(`CBV3`, format, budget, max_seen, count, reset_version, reset_origin[16]) +
entrées triées par nom (`name_len`, flags, value_len, version, origin[16],
deleted_at, name, value), entiers little-endian. Une tombe a `flags=1` et `value_len=0`.

## CI GitLab

`.gitlab-ci.yml` définit sept jobs : `build-job`, `lint-job` (`shellcheck`
niveau warning + syntaxe Python), `unit-test-job`
(`make check`, `make check-asan`, `make check-asan-agent`), `integration-job`
(`check-agent`, `check-client`, `check-auth`, `check-socket`, `check-transport`),
`coverage-job` (`ci/coverage.sh`, schedule planifié avec `CI_QUALITY=1`
uniquement), `m4-bash-patch-job` (construit bash patché depuis Savannah +
patchs GNU, puis `make check-m4` et `make check-asan-m4`) et `rpm-job` (construit
`cbash-1.0.2-1.x86_64.rpm` (signé GPG, clé publique dans `packaging/RPM-GPG-KEY-cloud4t0r.asc`) dans `rpm/`, artifact `expire_in: never`,
et l'uploade en Generic Package sur tag). Le RPM contient le shell `cbash`,
l'agent, le builtin compilé contre les en-têtes patchés, la complétion et les
unités systemd.
Chaque job clone `cdsm/libcdsm` via `CI_JOB_TOKEN` (allowlist du projet
libcdsm), l'installe dans un répertoire de job puis compile `cbash` avec
`CDSM_DIR=...`.

Pipelines antérieurs : **293**, **297**, **299** (3/3, tests M0/M2),
**311** (4/4, M4), **321** et **323** (6/6, RPM + docs), **326** (6/6,
passage « cbash only » : M4 25 assertions, RPM avec `cbash`). Les RPM sont
désormais nommés sans `.fcXX` (`libcdsm-1.0.2-1.x86_64.rpm`,
`cbash-1.0.2-1.x86_64.rpm`).

## Dépendances

- `libcdsm` (dépôt `cdsm/libcdsm`), MIT.
- `bash-devel` système pour le build du builtin (ABI bash 5.3.15) ; le shell
  `cbash` est construit depuis les sources bash 5.3.15 + patchs GNU + patch
  cbash.
- OpenSSL ≥ 3.2 et zlib (transitivement via `libcdsm`), pthread.
- Linux (POSIX), socket Unix et `SO_PEERCRED`.

## Feuille de route

M0 à M4 livrés. Durcissement v1 fait : test d'auth multi-uid automatisé,
agent et builtin M4 sous ASan/UBSan, token `/etc/cbash/*.env` en `0600 root:root`,
reset LWW `shared_reset --yes` (format filaire v3), GC automatique TTL des
tombes (`CBASH_TOMBSTONE_TTL_S`) et `SUBSCRIBE`/`NOTIFY` persistant. Reste à
traiter pour la v1 publique : packaging générique/statique, scénario systemd
complet rejoué sur cible, extension des cas limites M4 (fonctions/sous-shells).

## Licence

**GPLv3** — voir [LICENSE](LICENSE).
`libcdsm` reste distribué sous licence MIT ; il est consommé comme
dépendance externe via `pkg-config`.
