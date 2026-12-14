# tests — oracles cbash

- Transport M1/M2 (`test_transport.py`, **17 assertions**, ~30 s) : deux
  agents loopback (`127.99.0.1/.2`, segments SHM suffixés, port aléatoire),
  clés concurrentes conservées, même clé → même gagnant LWW des deux côtés,
  tombstone propagée, **redémarrage brutal SIGKILL de B** avec reprise de
  `max_seen`/état A, `shared_export` sur A → `shared_sync` sur B.

- Tests unitaires `libvars` (`test_vars`, **367 assertions**) : sérialisation,
  budget exact/ENOSPC atomique, merge LWW (24 permutations, idempotence,
  clés concurrentes, même clé, tombstones, résurrection), budget mismatch et
  trames malformées. `make check-asan` ajoute ASan/UBSan/LeakSanitizer.
- Socket activation (`test_socket_activation.sh`) : `systemd-socket-activate`
  fournit `LISTEN_FDS`, l'agent sert le RPC via le fd hérité.
- Auth par groupe : vérifiée manuellement avec `setpriv` (client uid 0,
  gid du groupe autorisé → accepté ; gid hors groupe → refusé) et avec un
  second compte local réel (uid 1002, gid autorisé) → accepté.
- Unités systemd : `systemd-analyze verify --root=<staging>` OK.
- Builtin (`test_builtin.sh`, **11 assertions**) : `enable -f`, `shared_export`
  local + export env, `shared_sync` depuis un autre shell, multi-variables,
  `shared_get`, `shared_status`, `shared_list`, `shared_unset` (sans
  résurrection), nom invalide, `CBASH_SOCKET` absent, agent absent, arrêt
  propre.
- Tests RPC agent (`test_agent.py`, **64 assertions**, dont valeur binaire
  avec NUL) : `PING`, `SET`, `DEL`,
  `GET` (tombe comprise), `LIST` (wire libvars), `STATUS`, noms/valeurs
  invalides, trames malformées, budget serré, refus d'un second agent sur le
  même socket, arrêt propre SIGTERM. Auth : même uid ou groupe autorisé
  (`SO_PEERCRED` + `SO_PEERGROUPS`) ; le test local couvre le cas même uid.
- Scénarios bash (M0) : deux shells, même agent, `shared_export` puis
  `shared_sync` ; M1 : convergence multi-nœuds loopback/netns.
- Test d'installation : `enable -f sharedvars.so shared_export` sous la version
  de bash cible.
