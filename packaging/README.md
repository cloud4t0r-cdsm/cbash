# packaging — paquets et service utilisateur

Jalon M3.

- Paquet `cbash` (ou `cdsm-cbash`) : `cdsm-agent`, `sharedvars.so` compilé
  pour la version de bash cible, documentation.
- Service `systemd --user` optionnel pour l'agent ; le builtin sait aussi
  l'auto-démarrer.
- Dépendances : `libcdsm` (pkg-config), `bash-devel` au build uniquement.
