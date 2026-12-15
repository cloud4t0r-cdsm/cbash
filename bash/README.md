# bash — clone patché (M4)

M4 n'est pas encore un fork complet. On part du dépôt Savannah
`https://git.savannah.gnu.org/git/bash.git` sur le tag `bash-5.3`, puis on
applique les patchlevels 1..15 et le patch minimal
`bash/cbash-cluster.patch` (voir `docs/M4_PLAN.md`).

## Base testée

```sh
git clone --depth 1 --branch bash-5.3 \
  https://git.savannah.gnu.org/git/bash.git bash-sav53
cd bash-sav53
for p in ../src/bash-5.3-patch-{1..9}.patch; do patch -p1 < "$p"; done
filterdiff -x 'configure~' ../src/bash-5.3-patch-10.patch | patch -p1
for p in ../src/bash-5.3-patch-{11..15}.patch; do patch -p1 < "$p"; done
patch -p1 < ../bash/cbash-cluster.patch
./configure --with-bash-malloc=no
make -j4
```

Le patch minimal ajoute l'attribut `att_cluster`, l'option `declare -C`,
l'affichage `declare -p C` et un hook `cbash_set_var_hook()` que le builtin
installe au chargement. `-c` reste l'attribut `att_capcase` de bash.

Le builtin `sharedvars.so` compilé contre ces en-têtes (macro
`CBASH_CLUSTER_ATTR`) propage automatiquement `declare -C FOO=bar`,
`FOO=...` et `unset FOO` vers l'agent. Test :
`make check-m4 M4_BASH=... M4_SHAREDVARS=...`.

Licence : GPLv3 (comme le reste du dépôt cbash).
