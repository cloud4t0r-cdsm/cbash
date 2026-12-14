# cdsm-agent — démon local

Un agent système par couple (machine, cluster) (jalon M0/M2).
**M0 : RPC Unix et table libvars en mémoire implémentés et testés**
(`make check-agent`, 57 assertions). Le branchement `libcdsm` arrive en M1.

Responsabilités :

- détenir l'instance `libcdsm` (`cdsm_init`/`cdsm_cleanup`) et la table
  `libvars` en mémoire ;
- exposer un RPC sur socket Unix **système** : `/run/cbash/<cluster>.sock`,
  répertoire 0750 `root:cdsm`, socket 0660 `root:cdsm`, contrôle
  `SO_PEERCRED` + `SO_PEERGROUPS` (groupe autorisé `cdsm`),
  `PR_SET_DUMPABLE=0` ; commandes `SET`, `DEL`, `GET`, `LIST`, `SUBSCRIBE`,
  `NOTIFY`, `PING` ;
- sérialiser la table dans `shm_ptr` sous `cdsm_shm_lock` ;
- journaliser via `Log`.

Démarrage par **systemd socket activation** : le premier client réveille
l'agent système. Un shell utilisateur ne peut pas lancer un agent sous un
autre uid ; en développement, un agent explicite avec `--socket` reste
possible. Le token/CIDR/port viennent d'une config protégée (root:cdsm),
jamais des variables d'environnement du shell.

Limites M0 assumées : un seul client traité à la fois (connexion courte ou
client unique), pas encore de `SUBSCRIBE`/`NOTIFY`, pas encore de socket
activation systemd (agent explicite `--socket`, packaging M3).
