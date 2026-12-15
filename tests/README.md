# tests — oracles cbash

- Shell cbash / M4 (`test_m4_patch.sh`, **25 assertions**) : chargement auto
  de `sharedvars.so` (`CBASH_BUILTIN`), absence de `shared_sync`/`shared_get`,
  `declare -C`, propagation SET/UNSET, sync automatique en `-c`, script stdin
  et prompt interactif, tombe distante, sous-shell, `declare +C`, refus des
  tableaux, `shared_export`/`shared_unset`/`shared_status`/`shared_list`,
  `cbash --version`. Lancé via `make check-m4` après `bash/build_patched.sh` ;
  `make check-asan-m4` rejoue les 25 assertions avec le builtin compilé
  ASan/UBSan (`M4_SHAREDVARS_ASAN`, `LD_PRELOAD` libasan, `detect_leaks=0`).
- Transport M1/M2 (`test_transport.py`, **18 assertions**, ~45 s) : deux
  agents loopback (`127.99.0.1/.2`, segments SHM suffixés, port aléatoire),
  clés concurrentes conservées, même clé → même gagnant LWW des deux côtés,
  tombstone propagée, **redémarrage brutal SIGKILL de B** avec reprise de
  `max_seen`/état A, puis **remise à zéro** (arrêt propre des deux agents,
  sockets/SHM retirés, redémarrage, tables vides).
- Tests unitaires `libvars` (`test_vars`, **367 assertions**) : sérialisation,
  budget exact/ENOSPC atomique, merge LWW (24 permutations, idempotence,
  clés concurrentes, même clé, tombstones, résurrection), budget mismatch et
  trames malformées. `make check-asan` ajoute ASan/UBSan/LeakSanitizer.
- Socket activation (`test_socket_activation.sh`) :
  `systemd-socket-activate` fournit `LISTEN_FDS`, l'agent sert le RPC via le
  fd hérité (client RPC Python, sans bash standard).
- Auth par groupe (`test_auth.py`, **8 assertions**, root + `setpriv`) : agent
  sous uid `nobody` avec groupe autorisé → client root accepté ; groupe non
  autorisé → refusé et journalisé (`SO_PEERCRED`/`SO_PEERGROUPS`).
- Unités systemd : `systemd-analyze verify --root=<staging>` OK.
- Tests RPC agent (`test_agent.py`, **64 assertions**, dont valeur binaire
  avec NUL) : `PING`, `SET`, `DEL`, `GET` (tombe comprise), `LIST`
  (wire libvars), `STATUS`, noms/valeurs invalides, trames malformées, budget
  serré, refus d'un second agent sur le même socket, arrêt propre SIGTERM.
  Auth : même uid ou groupe autorisé (`SO_PEERCRED` + `SO_PEERGROUPS`).
- Agent sous ASan/UBSan (`make check-asan-agent`) : `test_agent` 64 assertions
  et `test_transport` 18 assertions relancés sur `build/cdsm-agent-asan`.
- Scénarios M1 : convergence multi-nœuds loopback/netns ; M4 : interactions
  shell via `cbash` uniquement (le bash standard n'est pas une interface du
  projet).
