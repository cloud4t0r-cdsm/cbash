# tests — oracles cbash

- Shell cbash / M4 (`test_m4_patch.sh`, **31 assertions**) : chargement auto
  de `sharedvars.so` (`CBASH_BUILTIN`), absence de `shared_sync`/`shared_get`,
  `declare -C`, propagation SET/UNSET, sync automatique en `-c`, script stdin
  et prompt interactif, tombe distante, sous-shell, `declare +C`, refus des
  tableaux, `shared_export`/`shared_unset`/`shared_status`/`shared_list`,
  `shared_reset --yes` (refus sans confirmation, purge locale + distante,
  nettoyage des shells ouverts), `cbash --version`. Lancé via `make check-m4`
  après `bash/build_patched.sh` ; `make check-asan-m4` rejoue les 31
  assertions avec le builtin compilé ASan/UBSan (`M4_SHAREDVARS_ASAN`,
  `LD_PRELOAD` libasan, `detect_leaks=0`).
- Transport M1/M2 (`test_transport.py`, **25 assertions**, ~55 s) : deux
  agents loopback (`127.99.0.1/.2`, segments SHM suffixés, port aléatoire),
  clés concurrentes conservées, même clé → même gagnant LWW des deux côtés,
  tombstone propagée, **redémarrage brutal SIGKILL de B** avec reprise de
  `max_seen`/état A, **`NOTIFY` reçu sur B après merge distant**, reset LWW
  propagé en ligne (tables vidées + écriture post-reset convergée), puis remise
  à zéro par arrêt/redémarrage complet.
- Tests unitaires `libvars` (`test_vars`, **426 assertions**) : sérialisation,
  budget exact/ENOSPC atomique, merge LWW (24 permutations, idempotence,
  clés concurrentes, même clé, tombstones, résurrection), GC automatique des
  tombes (TTL, timestamp `deleted_at`), reset LWW
  (propagation, resets concurrents, rejet des vieilles entrées), budget
  mismatch et trames malformées. `make check-asan` ajoute ASan/UBSan/LeakSanitizer.
- Socket activation (`test_socket_activation.sh`) :
  `systemd-socket-activate` fournit `LISTEN_FDS`, l'agent sert le RPC via le
  fd hérité (client RPC Python, sans bash standard).
- Auth par groupe (`test_auth.py`, **8 assertions**, root + `setpriv`) : agent
  sous uid `nobody` avec groupe autorisé → client root accepté ; groupe non
  autorisé → refusé et journalisé (`SO_PEERCRED`/`SO_PEERGROUPS`).
- Unités systemd : `systemd-analyze verify --root=<staging>` OK.
- Tests RPC agent (`test_agent.py`, **99 assertions**, dont valeur binaire
  avec NUL) : `PING`, `SET`, `DEL`, `GET` (tombe comprise), `LIST`
  (wire libvars), `STATUS`, noms/valeurs invalides, trames malformées, budget
  serré, refus d'un second agent sur le même socket, arrêt propre SIGTERM.
  Auth : même uid ou groupe autorisé (`SO_PEERCRED` + `SO_PEERGROUPS`).
  Abonnement `SUBSCRIBE` persistant + trame `NOTIFY` après SET.
- Agent sous ASan/UBSan (`make check-asan-agent`) : `test_agent` 90 assertions
  et `test_transport` 22 assertions relancés sur `build/cdsm-agent-asan`.
- GC automatique côté agent : `test_agent` démarre un agent avec
  `CBASH_GC_INTERVAL_S=1` et `CBASH_TOMBSTONE_TTL_S=0`, vérifie la tombe avant
  puis absente après la passe de GC, sans changement de `max_seen`.
- Scénarios M1 : convergence multi-nœuds loopback/netns ; M4 : interactions
  shell via `cbash` uniquement (le bash standard n'est pas une interface du
  projet).
