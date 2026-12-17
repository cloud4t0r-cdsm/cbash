# bash — clone patché (M4)

`cbash` est GNU bash 5.3.15 patché. On part du dépôt Savannah
`https://git.savannah.gnu.org/git/bash.git` sur le tag `bash-5.3`, on applique
les patchlevels officiels GNU 1..15 puis `bash/cbash-cluster.patch` (voir
`docs/M4_PLAN.md`).

## Construction testée

Méthode reproductible (patchs officiels GNU `bash53-001..015`) :

```sh
make                     # construire libcbashvars.a
sh bash/build_patched.sh
. /tmp/cbash-m4/paths.env
make check-m4 M4_BASH="$M4_BASH" M4_SHAREDVARS="$M4_SHAREDVARS"
```

Le script clone le tag Savannah `bash-5.3` (repli automatique sur l'archive
officielle GNU si Savannah renvoie une erreur réseau), applique les patchs
officiels GNU `bash53-001..015` (`patch -p0`). Les archives et patchs sont
téléchargés avec repli sur des miroirs GNU (FAU, IBCP, Dogado, NLUUG) si
`ftp.gnu.org` / `ftpmirror.gnu.org` sont inaccessibles ; surcharge possible via
`BASH_TARBALLS` et `PATCH_BASES`. Le script applique
`bash/cbash-cluster.patch` (`-p1`), compile bash et `sharedvars.so` contre les
en-têtes patchés, et crée le lien `build/cbash`. `cbash --version` affiche
`cbash 1.0.0@cloud4t0r` en plus de la version GNU bash.

Le patch ajoute :

- l'attribut `att_cluster`, l'option `declare -C` et l'affichage `C` dans
  `declare -p` ;
- les hooks C `cbash_set_var_hook` (SET/UNSET) et `cbash_set_prompt_hook` ;
- le chargement automatique de `sharedvars.so` au démarrage
  (`cbash_enable_builtins_from_file`, chemins installés ou `$CBASH_BUILTIN`) ;
- la synchronisation automatique avant chaque invite et avant chaque commande
  de haut niveau non interactive (`reader_loop`, `-c`).

`sharedvars.so` propage automatiquement `declare -C FOO=bar`, `FOO=...` et
`unset FOO` vers l'agent et expose `shared_export`, `shared_unset`,
`shared_status`, `shared_list`, `shared_reset --yes` ; les variables distantes sont appliquées avant la
commande suivante. `shared_sync` et `shared_get` n'existent pas dans cbash.

Licence : GPLv3 (comme le reste du dépôt cbash).
