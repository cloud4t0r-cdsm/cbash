# builtin — builtin bash chargeable

Bibliothèque `sharedvars.so` chargée par `enable -f` (jalon M0 minimal,
M3 complet), compilée contre les en-têtes `bash-devel` de la version de bash
installée (contrôle de version au build).

**M0 fait** : `shared_export NAME=VALUE` et `shared_sync`, testés avec deux
shells (`make check-builtin`, 8 assertions). `CBASH_SOCKET` indique le socket
de l'agent (mode développement ; le service systemd le fournira en
production). `shared_export` crée la variable locale avec l'attribut exporté.

Commandes prévues :

- `shared_export NAME=VALUE` : **fait** — écrit dans l'agent, crée/maj la
  variable shell locale avec attribut exporté ;
- `shared_unset NAME` : tombe la variable dans l'agent et localement ;
- `shared_get NAME`, `shared_list` ;
- `shared_sync` : **fait** — relit la table de l'agent et applique les
  variables non supprimées (via `PROMPT_COMMAND`) ;
- `shared_status` : compteurs/état, dont conflits LWW.

Sous-shells : héritent de l'attribut et propagent leurs écritures ; tableaux,
namerefs et variables spéciales bash refusés.
