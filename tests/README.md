# tests — oracles cbash

- Tests unitaires `libvars` (`test_vars`, **367 assertions**) : sérialisation,
  budget exact/ENOSPC atomique, merge LWW (24 permutations, idempotence,
  clés concurrentes, même clé, tombstones, résurrection), budget mismatch et
  trames malformées. `make check-asan` ajoute ASan/UBSan/LeakSanitizer.
- Tests RPC agent : socket 0660 dans `/run/cbash`, accès autorisé par groupe
  (`SO_PEERGROUPS`), refus d'un uid hors groupe, `GET`/`SET`/`DEL`.
- Scénarios bash (M0) : deux shells, même agent, `shared_export` puis
  `shared_sync` ; M1 : convergence multi-nœuds loopback/netns.
- Test d'installation : `enable -f sharedvars.so shared_export` sous la version
  de bash cible.
