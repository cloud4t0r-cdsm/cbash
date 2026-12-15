# libcdsm — conception M4 : attribut cluster dans bash

**Statut : prototype de patch + hook builtin validés de bout en bout.**
Rédigé le 2026-12-15 ; validation `check-m4` 6/6 ajoutée.

## 1. Objectif

Offrir, dans un clone de bash patché, la sémantique `declare -C` : la variable
est marquée « cluster » et toute affectation/unset est visible par l'agent
cbash, sans passer par `shared_export`/`shared_sync` pour chaque opération.

On n'implémente pas encore le fork complet : le patch minimal est écrit contre
bash 5.3.15, validé en compilation, et sera intégré au builtin seulement
après validation du comportement d'attribution/unset.

## 2. Base de travail

- Sources : dépôt Savannah `bash.git`, tag **`bash-5.3`**.
- Patchs officiels GNU `bash53-001..015` (`patch -p0`) depuis
  `https://ftp.gnu.org/gnu/bash/bash-5.3-patches/` (appliqués proprement sur
  le tag Savannah).
- Patch cbash `bash/cbash-cluster.patch` appliqué ensuite avec `patch -p1`.
- Script reproductible : `bash/build_patched.sh` (clone Savannah avec repli
  tarball GNU si erreur réseau, patchs GNU/miroir, build bash et
  `sharedvars.so` patché ; sort `M4_BASH` et `M4_SHAREDVARS` dans
  `/tmp/cbash-m4/paths.env`).

Validation : `sh bash/build_patched.sh` puis
`make check-m4 M4_BASH=... M4_SHAREDVARS=...` → **9 assertions PASS**.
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
- La synchronisation des valeurs distantes utilise désormais un **hook de
  prompt interne** (`cbash_run_prompt_hook` dans `parse_command`), qui appelle
  le pull du builtin avant chaque invite ; `shared_sync`/`PROMPT_COMMAND`
  reste disponible mais n'est plus requis.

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

## 6. État de l'intégration builtin (2026-12-15)

- `sharedvars.c` compile avec le bash patché (`CBASH_CLUSTER_ATTR` défini par
  `variables.h` patché) et installe le hook via un constructeur du `.so`.
- Le hook envoie `SET`/`UNSET` à l'agent via le client RPC existant.
- `shared_export` et `shared_sync` posent `att_cluster` **après** le bind
  initial pour éviter un double SET ; `shared_unset` retire l'attribut avant
  `unbind_variable` pour éviter un double DEL.
- **Hook de prompt interne** : `parse_command` appelle `cbash_run_prompt_hook()`
  avant `PROMPT_COMMAND` ; le builtin y branche `do_sync(1)` (pull silencieux),
  donc les variables distantes sont appliquées avant chaque invite sans
  dépendre de `PROMPT_COMMAND`. Une garde `applying_remote` empêche le hook
  SET de renvoyer les valeurs reçues vers l'agent.
- `make check-m4 M4_BASH=/chemin/bash M4_SHAREDVARS=/chemin/sharedvars.so`
  passe **13 assertions** :
  - `cbash --version` affiche `cbash 0.1.0@cloud4t0r` en plus de la version GNU bash ;
  - `declare -C FOO=bar` déclenche SET et `declare -p` affiche `C` ;
  - `FOO=baz` propage ;
  - `unset FOO` propage UNSET ;
  - une variable `shared_export` réaffectée propage ;
  - `declare -C` n'exporte pas, `declare -Cx` exporte ;
  - le hook de prompt synchronise avant la commande suivante ;
  - un sous-shell hérite de l'attribut et propage ;
  - `declare +C` retire l'attribut et coupe la propagation ;
  - `declare -C -a ARR=(a b)` est refusé.
- **Fonctions** : `declare -C`/`local -C` dans une fonction crée une variable
  locale partagée dont les affectations propagent ; l'agent conserve la
  dernière valeur après retour. Pour une variable globale, utiliser
  `declare -g -C`. Comportement documenté plutôt que restreint.

## 7. Décision : attributs orthogonaux

`declare -C` marque la variable comme cluster mais **n'implique pas**
`att_exported` ; `declare -Cx` combine cluster et export environnement
(comme `declare -Cx` = `shared_export`). Motif : cohérence avec bash, où
chaque attribut a un sens propre ; `shared_export` reste le raccourci qui pose
les deux attributs. Vérifié par `check-m4` : `declare -C NOEXP=one` est absent
de `env`, `declare -Cx EXP=one` y est présent.

## 8. Stratégie de fork (décision 2026-12-15)

**Patch maintenu dans `cbash/bash/cbash-cluster.patch`, pas de fork ni de
sous-module pour l'instant.** Justification : le patch reste petit (~150
lignes, 5 fichiers), `bash/build_patched.sh` et le job CI
`m4-bash-patch-job` reconstruisent bash depuis Savannah + patchs officiels GNU
à chaque pipeline, et la revue reste lisible. On réévaluera si le patch dépasse
environ 500 lignes ou s'il faut suivre une branche amont en continu.

Garde-fou ajouté dans `build_patched.sh` : le script vérifie que les patchs
GNU ont bien amené `patchlevel.h` à **15** avant d'appliquer le patch cbash.

## 9. Étapes suivantes

1. Ajouter le test `check-m4` dans la CI dédiée si un job construit bash
   patché (déjà fait : `m4-bash-patch-job`).
2. Revenir aux limites v1 restantes (`SUBSCRIBE`/`NOTIFY`, GC des tombes) ou
   étendre les cas limites M4 (fonctions/sous-shells) si le besoin se présente.
