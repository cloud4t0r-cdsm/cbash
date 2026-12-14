# packaging — paquets et service utilisateur

Jalon M3.

- Paquet `cbash` (ou `cdsm-cbash`) : `cdsm-agent`, `sharedvars.so` compilé
  pour la version de bash cible, documentation.
- Service **systemd système** + socket activation (`/run/cbash/<cluster>.sock`,
  0660 `root:cdsm`) ; le premier client réveille l'agent. En développement,
  lancement explicite avec `--socket`.
- Dépendances : `libcdsm` (pkg-config), `bash-devel` au build uniquement.
