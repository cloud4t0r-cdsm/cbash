# tests — oracles cbash

- Tests unitaires `libvars` : sérialisation, budget, merge LWW
  (commutativité/associativité/idempotence, ordre aléatoire, tombstones).
- Tests RPC agent : socket 0600, refus d'un autre uid, `GET`/`SET`/`DEL`.
- Scénarios bash (M0) : deux shells, même agent, `shared_export` puis
  `shared_sync` ; M1 : convergence multi-nœuds loopback/netns.
- Test d'installation : `enable -f sharedvars.so shared_export` sous la version
  de bash cible.
