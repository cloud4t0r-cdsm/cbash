# libcdsm — conception M4 : attribut cluster dans bash

**Statut : livré (2026-12-15).** Le projet ne propose que le shell `cbash` ;
le bash standard n'est pas une interface supportée. `check-m4` : **31
assertions PASS**.

## 1. Objectif

Offrir un shell `cbash` (bash 5.3.15 patché) dans lequel `declare -C` marque
une variable scalaire comme partagée : toute affectation et tout `unset` sont
propagés automatiquement à l'agent cbash, et la table distante est relue
automatiquement. `shared_sync` et `shared_get` ne sont **pas** exposés : la
synchronisation et la lecture sont automatiques.

## 2. Base de travail

- Sources : dépôt Savannah `bash.git`, tag **`bash-5.3`**.
- Patchs officiels GNU `bash53-001..015` (`patch -p0`) depuis
  `https://ftp.gnu.org/gnu/bash/bash-5.3-patches/`.
- Patch cbash `bash/cbash-cluster.patch` appliqué ensuite (`patch -p1`).
- Script reproductible : `bash/build_patched.sh` (clone Savannah avec repli
  tarball GNU, patchs GNU/miroir, build bash et `sharedvars.so` patché ; sort
  `M4_BASH`, `M4_CBASH` et `M4_SHAREDVARS` dans `/tmp/cbash-m4/paths.env`).
- Garde-fou : `build_patched.sh` vérifie que les patchs GNU ont amené
  `patchlevel.h` à **15** avant d'appliquer le patch cbash.

Validation : `sh bash/build_patched.sh` puis `make check-m4` avec les
variables de `paths.env` → **31 assertions PASS**.

## 3. Sémantique

- **`declare -C`**, pas `declare -c` : `-c` est déjà l'attribut `att_capcase`.
- Variables **scalars uniquement** : refus si tableau, tableau associatif,
  nameref, integer ou attribut de casse est posé avec `-C`.
- `att_cluster` = `0x0400000`, affiché comme **`C`** dans `declare -p`.
  `-C` et `-x` sont orthogonaux : `declare -Cx` combine cluster + export.
- Toute affectation/unset d'une variable `C` appelle un **hook C** installé
  par `sharedvars.so` (`cbash_set_var_hook`), qui envoie SET/UNSET à l'agent.
- `shared_export` est un raccourci d'administration qui écrit dans l'agent et
  marque la variable locale `C` + `x` ; `shared_unset` écrit une tombe et
  retire la variable locale. `shared_list` et `shared_status` restent des
  commandes de diagnostic.
- **Synchronisation automatique** :
  - en interactif, `cbash_run_prompt_hook()` est appelé avant chaque invite
    (hook interne de `parse_command`, sans `PROMPT_COMMAND`) ;
  - en non interactif, il est appelé dans `reader_loop` avant chaque commande
    de haut niveau (script, flux stdin) et avant `-c` ;
  - `do_sync` applique les variables distantes avec `att_cluster` (les
    affectations ultérieures propagent) et retire les variables locales dont
    la tombe distante est présente ;
  - une garde `applying_remote` empêche de renvoyer les valeurs reçues vers
    l'agent.

## 4. Chargement automatique

- Le patch ajoute `cbash_enable_builtins_from_file()` dans `builtins/enable.def`
  (réutilise `dyn_load_builtin`) et `cbash_autoload_builtins()` dans
  `shell.c`, appelé à la fin de `shell_initialize()`.
- Chemins essayés : `$CBASH_BUILTIN` (ignoré si setuid/privileged), puis
  `/usr/local/lib/cbash/sharedvars.so`, `/usr/lib64/cbash/sharedvars.so`,
  `/usr/lib/cbash/sharedvars.so`.
- Builtins chargés automatiquement : `shared_export`, `shared_unset`,
  `shared_status`, `shared_list`, `shared_reset`.
- `sharedvars.so` peut être compilé contre les en-têtes bash 5.3.15 système
  (RPM/Makefile) grâce aux définitions de compatibilité `att_cluster`/hooks
  dans `builtin/sharedvars.c` ; le job CI et le RPM utilisent le module
  compilé contre les en-têtes patchés.

## 5. Points de branchement vérifiés dans bash 5.3.15

| Emplacement | Rôle | Intégration |
|---|---|---|
| `builtins/declare.def` | parsing des options `declare` | option `-C` |
| `builtins/setattr.def` | affichage `declare -p` | lettre `C` |
| `variables.h` | attribut + hook API | `att_cluster`, `cluster_p`, `CBASH_VAR_SET/UNSET` |
| `variables.c` | `bind_variable_internal` / `bind_variable_value` | hook SET après affectation |
| `variables.c` | `unbind_variable` | hook UNSET avant `makunbound` |
| `builtins/enable.def`, `shell.c` | chargement auto du `.so` | `cbash_enable_builtins_from_file`, `cbash_autoload_builtins` |
| `eval.c`, `shell.c` | sync automatique | prompt, `reader_loop`, `-c` |

## 6. Tests `check-m4` (31 assertions)

`make check-m4 M4_BASH=... M4_SHAREDVARS=...` vérifie notamment :

- `cbash --version` affiche `cbash 0.1.0@cloud4t0r` en plus de GNU bash ;
- chargement automatique du builtin par `CBASH_BUILTIN` (aucun `enable -f`) ;
- absence de `shared_sync` et `shared_get` ;
- `declare -C FOO=bar` déclenche SET, `declare -p` affiche `C`, `FOO=...`
  propage, `unset FOO` propage UNSET ;
- `shared_export`/`shared_unset`/`shared_status`/`shared_list` ;
- `shared_reset --yes` (refus sans `--yes`, purge agent/local, nettoyage des
  shells ouverts au sync suivant) ;
- attributs orthogonaux `-C` / `-Cx` ;
- synchronisation automatique en `-c`, en script stdin et au prompt
  interactif (sans `PROMPT_COMMAND`) ;
- propagation d'une affectation issue d'une sync automatique ;
- tombe distante retirant une variable locale au milieu d'un script ;
- sous-shell, `declare +C`, refus `declare -C -a`.

## 7. Décision : attributs orthogonaux

`declare -C` marque la variable comme cluster mais **n'implique pas**
`att_exported` ; `declare -Cx` combine cluster et export environnement.
Motif : cohérence avec bash, où chaque attribut a un sens propre ;
`shared_export` reste le raccourci qui pose les deux attributs.

## 8. Stratégie de fork (décision 2026-12-15)

**Patch maintenu dans `cbash/bash/cbash-cluster.patch`, pas de fork ni de
sous-module pour l'instant.** Le patch est petit (~350 lignes, 9 fichiers),
`bash/build_patched.sh` et le job CI `m4-bash-patch-job` reconstruisent bash
depuis Savannah + patchs officiels GNU à chaque pipeline, et la revue reste
lisible. On réévaluera si le patch dépasse environ 500 lignes ou s'il faut
suivre une branche amont en continu.

## 9. Limites et suites

- En interactif, la sync a lieu avant chaque invite ; en script, avant chaque
  commande de haut niveau. Une commande longue ne voit pas les changements
  distants survenus pendant son exécution (pas de `SUBSCRIBE`/`NOTIFY`).
- `declare -C`/`local -C` dans une fonction crée une variable locale partagée
  dont les affectations propagent ; pour une variable globale utiliser
  `declare -g -C`.
- Suites possibles : push `SUBSCRIBE`/`NOTIFY`, GC automatique des tombes
  (procédure de remise à zéro coordonnée documentée dans `INSTALL.md`),
  tests supplémentaires fonctions/sous-shells.
