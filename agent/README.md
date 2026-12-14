# cdsm-agent — démon local

Un agent par couple (machine, cluster) (jalon M0/M2).

Responsabilités :

- détenir l'instance `libcdsm` (`cdsm_init`/`cdsm_cleanup`) et la table
  `libvars` en mémoire ;
- exposer un RPC sur socket Unix (`$XDG_RUNTIME_DIR`, nom incluant l'empreinte
  token/cidr/port et l'uid, permissions 0600, `SO_PEERCRED` même uid,
  `PR_SET_DUMPABLE=0`) : `SET`, `DEL`, `GET`, `LIST`, `SUBSCRIBE`, `NOTIFY`,
  `PING` ;
- sérialiser la table dans `shm_ptr` sous `cdsm_shm_lock` ;
- journaliser via `Log`.

Auto-spawn par le builtin si le socket est absent (verrou anti-double
démarrage, détachement, remontée d'erreur) — détails à régler en M0/M3.
