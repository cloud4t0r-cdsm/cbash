#ifndef CBASH_VARS_H
#define CBASH_VARS_H

#include <stddef.h>
#include <stdint.h>

/*
 * libvars — table de variables nommées pour cbash (F-1, jalon M0).
 *
 * Fusion LWW par clé : chaque entrée porte une version Lamport et l'origine
 * (16 octets) du nœud écrivain. Le couple (version, origine) définit un ordre
 * total déterministe : deux répliques qui reçoivent les mêmes entrées dans un
 * ordre différent convergent vers la même table.
 *
 * La table est sérialisée dans un format little-endian borné par un budget
 * fixe. Toute opération qui ferait dépasser le budget échoue avec
 * CBASH_VARS_ERR_BUDGET sans modifier la table.
 *
 * Remise à zéro (format v2) : la table porte un marqueur de reset
 * (reset_version Lamport, reset_origin). Un reset efface toutes les entrées et
 * avance reset_version à max_seen+1. Au merge, le marqueur de reset le plus
 * grand (reset_version puis origine) gagne : la table perdante est remplacée
 * (ou ses entrées ignorées), ce qui empêche un nœud en retard de ressusciter
 * des variables supprimées et permet de purger les tombes sans arrêt complet.
 */

#define CBASH_VAR_NAME_MAX      127u
#define CBASH_VAR_VALUE_MAX     (64u * 1024u)
#define CBASH_DEFAULT_BUDGET    (1024u * 1024u)
#define CBASH_ORIGIN_SIZE       16u

/* Erreurs (toutes négatives). */
enum {
    CBASH_VARS_OK                 = 0,
    CBASH_VARS_ERR_INVAL          = -1,
    CBASH_VARS_ERR_NOMEM          = -2,
    CBASH_VARS_ERR_BUDGET         = -3,  /* ENOSPC : budget de sérialisation */
    CBASH_VARS_ERR_FORMAT         = -4,
    CBASH_VARS_ERR_BUDGET_MISMATCH= -5,
    CBASH_VARS_ERR_CONFLICT       = -6,  /* (version, origine) égal, contenu différent */
    CBASH_VARS_ERR_NOTFOUND       = -7
};

typedef struct cbash_vars cbash_vars_t;

/* Vue empruntée sur une entrée. Les pointeurs restent valides jusqu'à la
   prochaine mutation (set/del/merge) de la table. */
typedef struct {
    const char    *name;
    const void    *value;
    size_t         value_len;
    uint64_t       version;
    uint8_t        origin[CBASH_ORIGIN_SIZE];
    uint64_t       deleted_at;   /* timestamp Unix de la tombe (0 si vivante) */
    int            deleted;      /* tombe : value_len == 0 */
} cbash_vars_entry_view_t;

/* Crée une table vide avec le budget de sérialisation donné (octets).
   budget < 48 est refusé (taille minimale de l'en-tête v2). */
cbash_vars_t *cbash_vars_new(uint32_t budget);
void cbash_vars_free(cbash_vars_t *v);

/* Origine utilisée pour les écritures locales (16 octets). */
int cbash_vars_set_origin(cbash_vars_t *v, const uint8_t origin[CBASH_ORIGIN_SIZE]);

/* Écriture locale. Version = max_seen + 1, origine = origine locale.
   - set : remplace la valeur courante (ou crée l'entrée) ;
   - del : écrit une tombe (deleted=1, value_len=0), y compris si la clé
     n'existe pas localement, pour empêcher une résurrection par un merge.
   `out_version` peut être NULL. */
int cbash_vars_set(cbash_vars_t *v, const char *name,
                   const void *value, size_t value_len, uint64_t *out_version);
int cbash_vars_del(cbash_vars_t *v, const char *name, uint64_t *out_version);
/* Variante deterministe pour les tests/GC : timestamp explicite de la tombe. */
int cbash_vars_del_at(cbash_vars_t *v, const char *name, uint64_t deleted_at,
                      uint64_t *out_version);

/* GC automatique des tombes : retire les entrees deleted dont
   deleted_at + ttl <= now. out_purged (optionnel) recoit le nombre retire.
   Ne modifie ni max_seen ni le marqueur de reset. */
int cbash_vars_gc(cbash_vars_t *v, uint64_t now, uint64_t ttl, size_t *out_purged);

/* Remise à zéro locale : efface toutes les entrées (tombes comprises), pose
   reset_version = max_seen + 1 et met max_seen à jour. out_version peut être
   NULL. Refusé si max_seen == UINT64_MAX. */
int cbash_vars_reset(cbash_vars_t *v, uint64_t *out_version);
uint64_t cbash_vars_reset_version(const cbash_vars_t *v);

/* Lecture locale. Une tombe est rendue avec deleted=1 (pas NOTFOUND). */
int cbash_vars_get(const cbash_vars_t *v, const char *name,
                   cbash_vars_entry_view_t *out);
/* Nombre d'entrées, tombes comprises ; ordre non spécifié. */
size_t cbash_vars_count(const cbash_vars_t *v);
int cbash_vars_at(const cbash_vars_t *v, size_t index,
                  cbash_vars_entry_view_t *out);

uint64_t cbash_vars_max_seen(const cbash_vars_t *v);
uint32_t cbash_vars_budget(const cbash_vars_t *v);

/* Sérialise la table (entrées triées par nom, format LE). *out est alloué
   par malloc et à libérer par l'appelant. Échoue avec ERR_BUDGET si la
   représentation dépasse le budget. */
int cbash_vars_serialize(const cbash_vars_t *v, unsigned char **out, size_t *out_len);

/* Relit une représentation dont le budget doit valoir expected_budget.
   Valide magic/version/limites/unicité des noms. *out est une nouvelle table
   (origine locale nulle) à libérer par cbash_vars_free. */
int cbash_vars_deserialize(const unsigned char *buf, size_t len,
                           uint32_t expected_budget, cbash_vars_t **out);

/* Fusionne une représentation distante dans `local`, de manière atomique :
   en cas d'erreur (format, budget, conflit), `local` est inchangée.
   Les entrées distantes plus anciennes sont ignorées ; max_seen progresse
   toujours au moins jusqu'au max_seen distant. Une union qui ne tient pas
   dans le budget échoue avec ERR_BUDGET (pas d'éviction en M0). */
int cbash_vars_merge(cbash_vars_t *local, const unsigned char *buf, size_t len);

/* Variante qui indique si la table locale a changé (entrée ajoutée/remplacée
   ou max_seen avancé). *changed est mis à 0 en cas d'erreur. */
int cbash_vars_merge_ex(cbash_vars_t *local, const unsigned char *buf, size_t len,
                        int *changed);

const char *cbash_vars_strerror(int err);

#endif /* CBASH_VARS_H */
