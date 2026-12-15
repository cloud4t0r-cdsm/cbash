# cbash — variables bash partagées entre machines

Projet F-1 : variables shell partagées entre bash de machines différentes,
au-dessus de la bibliothèque de transport [`libcdsm`](../libcdsm) (dépôt
`cdsm/libcdsm`).

**Statut : M2 cœur terminé (2026-12-14).** L'arbitrage de conception est
rendu ; voir [`docs/DESIGN_F1.md`](docs/DESIGN_F1.md) §11.
**M0 livré** : `libvars` (table TLV, budget, merge LWW), `cdsm-agent` (RPC
Unix), builtin `shared_export`/`shared_sync`, test deux shells.
**M1 livré** : hook de merge `cdsm_set_merge_fn` dans `libcdsm`, transport
`cdsm-agent` ↔ `libcdsm` (layout SHM `[u32 len][wire libvars]`), convergence
multi-nœuds LWW testée en loopback.
**M2 cœur livré** : barrière de synchronisation au redémarrage
(`CDSM_AGENT_SYNC_TIMEOUT_MS`, reprise de `max_seen`), redémarrage brutal
SIGKILL testé, valeurs binaires RPC, builtins `shared_status`, `shared_get`,
`shared_unset`, `shared_list`. Totaux : 367 table/merge, 64 RPC, 11 builtin,
17 transport ; ASan/UBSan propres.
**M3 livré (v1)** : socket activation systemd (`LISTEN_FDS`/`LISTEN_PID`),
options par variables d'environnement protégées (`CBASH_TOKEN`/`CBASH_CIDR`/
`CBASH_PORT`/`CBASH_BUDGET`/`CBASH_GROUP`), unités `packaging/cbash-agent@.socket`
et `.service` vérifiées par `systemd-analyze verify --root`, auth multi-uid
réelle validée avec un second compte local membre du groupe, CI GitLab verte.
Limites v1 assumées : pas de push `SUBSCRIBE`/`NOTIFY` (pull via
`shared_sync`/`PROMPT_COMMAND`), pas de GC des tombes (table bornée par le
budget).

## Installation et exemples

**Procédure complète (RPM x86_64, sources, systemd, exemples bash et M4) :
[`docs/INSTALL.md`](docs/INSTALL.md).**

Résumé :

```sh
# RPM (artifacts de pipeline ou Generic Packages sur tag)
sudo dnf install ./libcdsm-1.0.0-1.fc44.x86_64.rpm ./cbash-0.1.0-1.fc44.x86_64.rpm

# ou depuis les sources
cd ../libcdsm && ./autoregenere.sh && cd build && sudo make install && sudo ldconfig
cd /chemin/cbash && make CDSM_DIR=../libcdsm
sudo make install CDSM_DIR=../libcdsm PREFIX=/usr LIBDIR=/usr/lib64
sudo make install-systemd SYSTEMD_UNIT_DIR=/usr/lib/systemd/system
```

Exemple minimal avec un agent de test :

```sh
./build/cdsm-agent --socket /tmp/cbash.sock &
export CBASH_SOCKET=/tmp/cbash.sock
source packaging/cbash.bash

shared_export FOO=bar
echo "$FOO"
shared_get FOO
shared_sync
shared_unset FOO
```

Exemple avec le shell patché M4 (`declare -C`, sync automatique au prompt) :

```sh
make && sh bash/build_patched.sh
. /tmp/cbash-m4/paths.env
"$M4_CBASH" --version        # GNU bash ... + cbash 0.1.0@cloud4t0r
"$M4_CBASH" --noprofile --norc
# dans ce shell :
enable -f /tmp/cbash-m4/sharedvars-bash53.so shared_export
declare -C FOO=bar && FOO=baz && shared_get FOO
```

## Architecture retenue

```
bash A ─┐
bash B ─┼─ socket Unix ─► cdsm-agent ─► libcdsm ─► LAN
bash C ─┘  (1 par machine/cluster)
```

- **Agent système partagé par machine** (`cdsm-agent`) : détient le segment
  et les threads réseau, expose une table de variables en mémoire via socket
  Unix (`/run/cbash/<cluster>.sock`, 0660 `root:cdsm`, `SO_PEERCRED` +
  `SO_PEERGROUPS`). Plusieurs uid sur la même machine partagent le cluster via
  le groupe autorisé (`cdsm`).
- **Merge LWW par clé** `(version Lamport, origine)` avec hook de merge dans
  `libcdsm` ; le `memcpy` reste le comportement par défaut de la lib.
- **Sérialisation complète** de la table dans le segment, budget 1 Mio par
  défaut, identique sur le cluster.
- **Builtin chargeable** (`enable -f`) d'abord, clone patché de bash ensuite.
- **Démarrage par systemd socket activation** : le premier client réveille
  l'agent système. En développement, un agent explicite avec `--socket` est
  possible ; le builtin ne lance jamais un agent sous un autre uid.

Décisions détaillées : [`docs/DESIGN_F1.md`](docs/DESIGN_F1.md) §11.

## Arborescence

| Dossier | Rôle | Jalon |
|---|---|---|
| `libvars/` | Table TLV de variables : sérialisation, budget, merge LWW pur (indépendant de bash et du réseau) | M0 |
| `agent/` | `cdsm-agent` : démon local, RPC socket Unix, transport `libcdsm` + hook merge | **M0/M1 faits** |
| `builtin/` | `sharedvars.so` : `enable -f`, `shared_export`, `shared_sync`, `shared_get`, `shared_unset`, `shared_status`, `shared_list` | **M0/M2 faits** |
| `tests/` | Tests unitaires de fusion + scénarios bash | M0+ |
| `packaging/` | Paquets et service `systemd --user` | M3 |
| `bash/` | Clone de bash patché (`declare -c`) | M4 |
| `docs/` | Conception, dont `DESIGN_F1.md` | — |

## Compilation et tests (libvars)

```sh
make check            # test_vars, 367 assertions attendues
make check-asan       # ASan + UBSan + LeakSanitizer
make check-agent      # RPC agent, 57 assertions attendues
make check-builtin    # builtin + deux shells, 8 assertions attendues
make check-transport  # deux agents loopback libcdsm, 17 assertions (~30 s)
make check-socket     # socket activation via systemd-socket-activate
make check-all        # toutes les suites ci-dessus
```

Le transport lie `../libcdsm/build/src/.libs/libcdsm` par défaut
(`CDSM_DIR=...` pour surcharger) ; construire `libcdsm` avant.

Installation dans un staging (`DESTDIR`) :

```sh
make install DESTDIR=/tmp/stage PREFIX=/usr/local
make install-systemd DESTDIR=/tmp/stage
```

`make install` pose `cdsm-agent`, `sharedvars.so`, le helper
`packaging/cbash.bash` (chargement des builtins + `PROMPT_COMMAND=shared_sync`)
et la complétion bash. `make install-systemd` pose les unités
`cbash-agent@.socket/.service`.

`include/cbash_vars.h` documente l'API. Format filaire v1 : en-tête 24 o
(`CBV1`, format, budget, max_seen, count) + entrées triées par nom
(`name_len`, flags, value_len, version, origin[16], name, value), entiers
little-endian. Une tombe a `flags=1` et `value_len=0`.

## CI GitLab

`.gitlab-ci.yml` définit cinq jobs : `build-job`, `unit-test-job`
(`make check`, `make check-asan`), `integration-job` (`check-agent`,
`check-builtin`, `check-socket`, `check-transport`), `m4-bash-patch-job`
(construit bash patché depuis Savannah + patchs GNU, puis `make check-m4`) et
`rpm-job` (construit `cbash-0.1.0-1.fc<dist>.x86_64.rpm` dans `rpm/`, artifact
`expire_in: never`, et l'uploade en Generic Package sur tag).
Chaque job clone `cdsm/libcdsm` via `CI_JOB_TOKEN` (allowlist du projet
libcdsm), l'installe dans un répertoire de job puis compile `cbash` avec
`CDSM_DIR=...`.

Pipelines **293** (`b98487c`), **297** (`1522b17`) et **299** (`ea27c71`) :
**success 3/3** — build OK, `test_vars` 367 assertions normal + ASan,
`test_agent` 64, `test_builtin` 11, `test_socket_activation` PASS,
`test_transport` 17.

Pipeline **311** (`ec99bcd`) : **success 4/4** avec le nouveau job
`m4-bash-patch-job` — clone Savannah `bash-5.3`, patchs officiels GNU
`bash53-001..015`, `bash/cbash-cluster.patch`, build bash + `sharedvars.so`
patché, puis `check-m4` **9 assertions PASS**.

Pipeline **321** (`39d8415`) : **success 6/6**, dont `rpm-job` — artifact
`rpm/cbash-0.1.0-1.fc44.x86_64.rpm` (`expire_in: never`). Le job `libcdsm`
équivalent (**320**, `d4342b0`) produit `rpm/libcdsm-1.0.0-1.fc44.x86_64.rpm`.

## Dépendances

- `libcdsm` ≥ version à fixer (via `pkg-config libcdsm`), MIT.
- `bash-devel` système pour compiler le builtin (contrôle de version au
  build, test `enable -f`).
- OpenSSL ≥ 3.2 et zlib (transitivement via `libcdsm`), pthread.
- Linux (POSIX), socket Unix et `SO_PEERCRED`.

## Feuille de route

| Jalon | Contenu |
|---|---|
| **M0** | Table TLV + merge LWW + tests de propriétés ; agent + RPC Unix ; builtin minimal `shared_export`/`shared_sync` ; test deux shells mono-machine. |
| **M1** | Hook de merge dans `libcdsm` ; scénario multi-nœuds loopback/netns ; convergence de variables concurrentes. |
| **M2** | Robustesse : redémarrage agent (`max_seen`), budget, tombstones, erreurs, abonnements. |
| **M3** | Builtin complet (`unset`, `list`, `status`, `PROMPT_COMMAND`, complétion), packaging. |
| **M4** | Clone de bash patché (`declare -c`), UX transparente. |

## Licence

**GPLv3** — voir [LICENSE](LICENSE).
`libcdsm` reste distribué sous licence MIT ; il est consommé comme
dépendance externe via `pkg-config`.
