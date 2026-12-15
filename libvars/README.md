# libvars — table TLV et fusion LWW

Bibliothèque C indépendante de bash et du réseau (jalon M0). **Implémentée.**

- entrées `(name, value, flags, version, origin)` avec tombstones ;
- sérialisation/désérialisation little-endian, budget fixe, tri par nom pour
  un fil déterministe, refus `CBASH_VARS_ERR_BUDGET` sans mutation ;
- limite nom ≤ 127 o / valeur ≤ 64 Kio (constantes de `cbash_vars.h`) ;
- merge LWW par clé `(version, origine)`, atomique : en cas de format/budget/
  conflit, la table locale n'est pas modifiée ;
- API `new/free/set/del/del_at/gc/reset/get/at/count/serialize/deserialize/merge`,
  origine locale configurable, timestamp `deleted_at` des tombes, marqueur de
  reset LWW `(reset_version, reset_origin)` (format filaire v3).

Limites M0 assumées :

- une union de tables qui dépasse le budget est refusée en bloc (pas
  d'éviction déterministe) ;
- deux entrées de même `(version, origine)` mais de contenus différents sont
  rejetées comme conflit de format ;
- pas encore de GC des tombes (M2).

Tests : `make check` (426 assertions) et `make check-asan`.
