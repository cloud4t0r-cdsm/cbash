# cdsm-agent — démon local

Un agent système par couple (machine, cluster) (jalon M0/M2).
**M0 : RPC Unix et table libvars en mémoire implémentés et testés**
(`make check-agent`, 57 assertions).
**M1 : transport `libcdsm` + hook de merge** (`--token/--cidr/--port`) ;
convergence multi-nœuds testée en loopback (`make check-transport`,
12 assertions). Sans ces options, l'agent reste en mode standalone M0.

Layout du segment : `[u32 wire_len LE][wire libvars][zeros]`. Le hook
`cdsm_set_merge_fn` (appelé sous `cdsm_shm_lock`) fusionne la table distante
dans `libvars`, réécrit le segment et retourne « changé » pour la rediffusion.
Ordre des verrous : verrou SHM `libcdsm` puis `st.lock` (table vars).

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

Reprise (M2) : au démarrage avec transport, si des pairs existent et que le
SHM n'est pas initialisé, l'agent attend le premier snapshot avant d'ouvrir
le socket RPC (`CDSM_AGENT_SYNC_TIMEOUT_MS`, défaut 5000 ms, borné à 60 s).
Cela évite qu'une écriture post-redémarrage parte avec `max_seen=0` et perde
au merge. Un cluster vide ou injoignable n'est pas bloqué au-delà du timeout.

Limites M0/M2 assumées : un seul client traité à la fois (connexion courte ou
client unique), pas encore de `SUBSCRIBE`/`NOTIFY` (le builtin fait du pull
via `shared_sync`/`PROMPT_COMMAND`), pas encore de socket activation systemd
(agent explicite `--socket`, packaging M3).
