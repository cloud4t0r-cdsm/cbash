# builtin — builtin bash chargeable

Bibliothèque `sharedvars.so` chargée par `enable -f` (jalon M0 minimal,
M3 complet), compilée contre les en-têtes `bash-devel` de la version de bash
installée (contrôle de version au build).

Commandes prévues :

- `shared_export NAME=VALUE` : écrit dans l'agent, crée/maj la variable shell
  locale avec attribut exporté ;
- `shared_unset NAME` : tombe la variable dans l'agent et localement ;
- `shared_get NAME`, `shared_list` ;
- `shared_sync` : applique les notifications distantes (via
  `PROMPT_COMMAND`) ;
- `shared_status` : compteurs/état, dont conflits LWW.

Sous-shells : héritent de l'attribut et propagent leurs écritures ; tableaux,
namerefs et variables spéciales bash refusés.
