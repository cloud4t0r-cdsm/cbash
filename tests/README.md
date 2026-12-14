# tests — oracles cbash

- Transport M1 (`test_transport.py`, **12 assertions**, ~20 s) : deux agents
  loopback (`127.99.0.1/.2`, segments SHM suffixés, port 9810), clés
  concurrentes conservées, même clé → même gagnant LWW des deux côtés,
  tombstone propagée, `shared_export` sur A → `shared_sync` sur B.

- Tests unitaires `libvars` (`test_vars`, **367 assertions**) : sérialisation,
  budget exact/ENOSPC atomique, merge LWW (24 permutations, idempotence,
  clés concurrentes, même clé, tombstones, résurrection), budget mismatch et
  trames malformées. `make check-asan` ajoute ASan/UBSan/LeakSanitizer.
- Builtin (`test_builtin.sh`, **8 assertions**) : `enable -f`, `shared_export`
  local + export env, `shared_sync` depuis un autre shell, multi-variables,
  nom invalide, `CBASH_SOCKET` absent, agent absent, arrêt propre.
- Tests RPC agent (`test_agent.py`, **57 assertions**) : `PING`, `SET`, `DEL`,
  `GET` (tombe comprise), `LIST` (wire libvars), `STATUS`, noms/valeurs
  invalides, trames malformées, budget serré, refus d'un second agent sur le
  même socket, arrêt propre SIGTERM. Auth : même uid ou groupe autorisé
  (`SO_PEERCRED` + `SO_PEERGROUPS`) ; le test local couvre le cas même uid.
- Scénarios bash (M0) : deux shells, même agent, `shared_export` puis
  `shared_sync` ; M1 : convergence multi-nœuds loopback/netns.
- Test d'installation : `enable -f sharedvars.so shared_export` sous la version
  de bash cible.
