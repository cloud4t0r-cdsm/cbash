#ifndef CBASH_CLIENT_H
#define CBASH_CLIENT_H

#include <stddef.h>
#include <stdint.h>

/* Client RPC local cbash (builtin -> agent). Toutes les fonctions renvoient
   0 ou une erreur négative (libvars, CBASH_RPC_ERR_PROTO/IO). */

int cbash_rpc_connect(const char *socket_path);
void cbash_rpc_close(int fd);

int cbash_rpc_ping(int fd);
int cbash_rpc_set(int fd, const char *name, const void *value, size_t value_len,
                  uint64_t *out_version);
int cbash_rpc_del(int fd, const char *name, uint64_t *out_version);
int cbash_rpc_get(int fd, const char *name, int *deleted, uint64_t *version,
                  unsigned char **value, size_t *value_len);
int cbash_rpc_list(int fd, unsigned char **wire, size_t *wire_len);
int cbash_rpc_status(int fd, uint64_t *max_seen, uint64_t *count, uint32_t *budget);
int cbash_rpc_reset(int fd, uint64_t *out_version);
/* Ouvre un abonnement sur fd (connexion conservee ouverte). */
int cbash_rpc_subscribe(int fd, uint64_t *out_revision);

#endif /* CBASH_CLIENT_H */
