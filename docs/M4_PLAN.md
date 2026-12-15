# libcdsm — conception M4 : attribut cluster dans bash

**Statut : prototype de patch testé, plan figé avant intégration du builtin.**
Rédigé le 2026-12-15.

## 1. Objectif

Offrir, dans un clone de bash patché, la sémantique `declare -C` : la variable
est marquée « cluster » et toute affectation/unset est visible par l'agent
cbash, sans passer par `shared_export`/`shared_sync` pour chaque opération.

On n'implémente pas encore le fork complet : le patch minimal est écrit contre
bash 5.3.15, validé en compilation, et sera intégré au builtin seulement
après validation du comportement d'attribution/unset.

## 2. Base de travail

- Sources : dépôt Savannah `bash.git`.
- Base : tag **`bash-5.3`** + patchlevels **1..15**.
- Patchlevel 10 ne modifie que `configure~`, absent du dépôt git : appliquer
  `filterdiff -x 'configure~'` sur ce patch, puis les patchlevels 11..15.
- Le patch cbash s'applique ensuite avec `patch -p1`.

Clone/validation vérifiés :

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

Le patch minimal compile (`bash` produit, 4.6 Mio) sur la base Savannah
5.3.15. Il est stocké dans `bash/cbash-cluster.patch`.

## 3. Sémantique proposée

- **`declare -C`**, pas `declare -c` : `-c` est déjà l'attribut
  `att_capcase` (vérifié : `declare -c x=abc` donne `Abc`).
- Variables **scalars uniquement** : refus si `att_array`, `att_assoc`,
  `att_nameref`, `att_integer`, `att_uppercase`, `att_lowercase`,
  `att_capcase` sont posés avec `-C`.
- `att_cluster` = `0x0400000`, affiché comme **`C`** dans `declare -p`.
- L'attribution/unset d'une variable cluster déclenche un **hook C**
  installable par le builtin `sharedvars.so`, plutôt qu'un appel direct à
  l'agent depuis le cœur de bash :
  ```c
  typedef void (*cbash_var_hook_t)(int kind, const char *name,
                                   const char *value);
  void cbash_set_var_hook (cbash_var_hook_t fn);
  #define CBASH_VAR_SET   1
  #define CBASH_VAR_UNSET 2
  ```
- Le builtin installera ce hook au `enable -f` et enverra les SET/UNSET à
  l'agent. Pour la v1, `declare -C` est un attribut simple : il ne crée pas
  encore la variable partagée lui-même.
- La synchronisation des valeurs distantes vers le shell reste, pour l'instant,
  via `shared_sync` / `PROMPT_COMMAND` (déjà en place). Un hook de prompt n'est
  pas nécessaire au premier jalon.

## 4. Points de branchement vérifiés dans bash 5.3.15

| Emplacement | Rôle | Intégration |
|---|---|---|
| `builtins/declare.def` | parsing des options `declare` | option `-C` |
| `builtins/setattr.def` | affichage `declare -p` | lettre `C` |
| `variables.h` | attribut + hook API | `att_cluster`, `cluster_p`, `CBASH_VAR_SET/UNSET` |
| `variables.c` | `bind_variable_internal` | hook SET après affectation |
| `variables.c` | `bind_variable_value` | hook SET pour `declare -C` |
| `variables.c` | `unbind_variable` | hook UNSET avant `makunbound` |

## 5. Ce que le patch minimal fait

- Ajoute l'attribut `att_cluster` et `cluster_p`.
- Ajoute l'option `declare -C` et l'affichage `C` dans `declare -p`.
- Refuse les variables non scalaires avec `-C`.
- Ajoute `cbash_set_var_hook()` exportable depuis bash.
- Déclenche `CBASH_VAR_SET` :
  - dans `bind_variable_internal` ;
  - dans `bind_variable_value` (utilisé par `declare`).
- Déclenche `CBASH_VAR_UNSET` dans `unbind_variable`.

Le patch est volontairement **minimal** : pas d'appel réseau, pas de threads,
pas de liaison directe à l'agent. Il laisse au builtin le soin de faire le
pont RPC.

## 6. Étapes suivantes

1. Étendre `sharedvars.so` pour installer le hook et gérer les variables
   `att_cluster`.
2. Ajouter un test harnais qui :
   - charge le builtin dans le bash patché ;
   - `declare -C FOO=bar` ;
   - observe le hook SET/UNSET via un fichier de trace ;
   - vérifie que `shared_export`/`shared_sync` continuent de fonctionner.
3. Décider si `declare -C` doit automatiquement marquer `att_exported`.
4. Ensuite seulement, envisager un fork/sous-module si le patch devient
   volumineux ou si l'on veut suivre le dépôt amont en branche.
