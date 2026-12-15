# bash — clone patché (M4)

M4 n'est pas encore un fork complet. On part du dépôt Savannah
`https://git.savannah.gnu.org/git/bash.git` sur le tag `bash-5.3`, puis on
applique les patchlevels 1..15 et le patch minimal
`bash/cbash-cluster.patch` (voir `docs/M4_PLAN.md`).

## Base testée

Méthode reproductible (patchs officiels GNU `bash53-001..015`) :

```sh
make                     # construire libcbashvars.a
sh bash/build_patched.sh
. /tmp/cbash-m4/paths.env
make check-m4 M4_BASH="$M4_BASH" M4_SHAREDVARS="$M4_SHAREDVARS"
```

Le script clone le tag Savannah `bash-5.3` (avec repli automatique sur
l'archive officielle GNU si Savannah renvoie une erreur réseau), applique les
patchs officiels GNU `bash53-001..015` (`patch -p0`), applique
`bash/cbash-cluster.patch` (`-p1`), compile bash et `sharedvars.so` contre les
en-têtes patchés, et crée le lien `build/cbash`. `cbash --version` affiche
`cbash 0.1.0@cloud4t0r` en plus de la version GNU bash.

Le patch minimal ajoute l'attribut `att_cluster`, l'option `declare -C`,
l'affichage `declare -p C` et un hook `cbash_set_var_hook()` que le builtin
installe au chargement. `-c` reste l'attribut `att_capcase` de bash.

Le builtin `sharedvars.so` compilé contre ces en-têtes (macro
`CBASH_CLUSTER_ATTR`) propage automatiquement `declare -C FOO=bar`,
`FOO=...` et `unset FOO` vers l'agent. Test :
`make check-m4 M4_BASH=... M4_SHAREDVARS=...`.

Licence : GPLv3 (comme le reste du dépôt cbash).
