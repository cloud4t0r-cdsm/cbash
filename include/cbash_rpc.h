#ifndef CBASH_RPC_H
#define CBASH_RPC_H

#include <stdint.h>
#include <stddef.h>
#include "cbash_vars.h"

/* Protocole RPC local cbash (agent <-> builtin), format v1.
 *
 * Trame : [u32 magic "CBR1"][u16 version][u16 type][u32 payload_len][payload]
 * Tous les entiers sont little-endian. Une réponse a le même `type` que la
 * requête et commence par un `int32 status` (0 = OK, négatif = erreur).
 *
 * Les payloads de succès :
 *   PING   : rien
 *   SET    : u64 version
 *   DEL    : u64 version
 *   GET    : u8 deleted | u8 reserved[3] | u64 version | u32 value_len | value
 *   LIST   : représentation filaire libvars (cbash_vars_serialize)
 *   STATUS : u64 max_seen | u64 count | u32 budget
 *   RESET  : u64 reset_version (efface la table et pose un marqueur de reset)
 *   SUBSCRIBE : u64 revision courante ; la connexion reste ouverte et recoit
 *               ensuite des trames serveur->client NOTIFY (statut 0 + u64
 *               revision) a chaque changement de table.
 */

#define CBASH_RPC_MAGIC 0x31425243u /* "CBR1" en little-endian */
#define CBASH_RPC_VERSION 1u

#define CBASH_RPC_PING   1u
#define CBASH_RPC_SET    2u
#define CBASH_RPC_DEL    3u
#define CBASH_RPC_GET    4u
#define CBASH_RPC_LIST   5u
#define CBASH_RPC_STATUS 6u
#define CBASH_RPC_RESET  7u
#define CBASH_RPC_SUBSCRIBE 8u
#define CBASH_RPC_NOTIFY    9u

/* Taille maximale d'un payload, généreuse par rapport au budget max libvars. */
#define CBASH_RPC_MAX_PAYLOAD (CBASH_DEFAULT_BUDGET + 4096u)

/* Erreurs propres au transport local (les erreurs libvars restent négatives). */
#define CBASH_RPC_ERR_PROTO  (-100)
#define CBASH_RPC_ERR_AUTH   (-101)
#define CBASH_RPC_ERR_IO     (-102)

static inline void cbr_put_le16(unsigned char *p, uint16_t v) {
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
}
static inline void cbr_put_le32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
    p[2] = (unsigned char)((v >> 16) & 0xFFu);
    p[3] = (unsigned char)((v >> 24) & 0xFFu);
}
static inline void cbr_put_le64(unsigned char *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (unsigned char)((v >> (8 * i)) & 0xFFu);
}
static inline uint16_t cbr_get_le16(const unsigned char *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static inline uint32_t cbr_get_le32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t cbr_get_le64(const unsigned char *p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | (uint64_t)p[i];
    return v;
}

#endif /* CBASH_RPC_H */
