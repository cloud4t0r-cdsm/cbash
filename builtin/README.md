# builtin — module sharedvars.so du shell cbash

Bibliothèque `sharedvars.so` chargée **automatiquement** par le shell patché
`cbash` au démarrage (`$CBASH_BUILTIN` ou chemins `/usr/lib64/cbash`,
`/usr/lib/cbash`, `/usr/local/lib/cbash`). Elle installe les hooks
d'affectation/unset et de synchronisation automatique ; le bash standard n'est
pas supporté et `shared_sync`/`shared_get` ne sont pas exposés.

Commandes d'administration disponibles dans cbash :

- `shared_export NAME=VALUE` : écrit dans l'agent et marque la variable locale
  cluster (`-C`) et exportée (`-x`) ;
- `shared_unset NAME` : écrit une tombe LWW dans l'agent et retire la variable
  locale ;
- `shared_status` : compteurs/état de l'agent (`max_seen`, `count`, `budget`) ;
- `shared_list` : variables non supprimées de l'agent (`NAME=VALUE`) ;
- `shared_reset --yes` : efface la table du cluster via un marqueur de reset
  LWW (purge tombes/variables ; propagation aux autres nœuds et nettoyage des
  variables locales `C` des shells ouverts).

Le mécanisme principal est l'attribut bash `declare -C` : les affectations
`FOO=...` et `unset FOO` d'une variable `C` sont propagées à l'agent par le
hook, et la table de l'agent est relue automatiquement avant chaque invite
(prompt) ou commande de haut niveau (script, `-c`). `CBASH_SOCKET` indique le
socket de l'agent.

Le module peut être compilé contre les en-têtes bash 5.3.15 système (RPM /
Makefile) : `builtin/sharedvars.c` redéfinit `att_cluster` et les prototypes
de hooks du bash patché si `CBASH_CLUSTER_ATTR` n'est pas dans les en-têtes.
Le build M4/RPM utilise de préférence les en-têtes patchés.
