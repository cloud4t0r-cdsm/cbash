# libvars — table TLV et fusion LWW

Bibliothèque C indépendante de bash et du réseau (jalon M0).

À implémenter :

- entrées `(name, value, flags, version, origin)` avec tombstones ;
- sérialisation/désérialisation du payload dans un budget fixe (1 Mio par
  défaut), refus propre `ENOSPC` et limites nom ≤ 127 o / valeur ≤ 64 Kio ;
- merge LWW par clé `(version, origine)` : commutatif, associatif, idempotent ;
- API de lecture/écriture locale pour l'agent (`set`, `del`, `get`, `list`).

Tests attendus : ordre d'application aléatoire ⇒ même table ; conflits même
clé déterministes ; saturation du budget.
