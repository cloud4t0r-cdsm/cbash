#define _GNU_SOURCE
#include "cbash_client.h"
#include "cbash_rpc.h"
#include "cbash_vars.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

static int read_exact(int fd, void *buf, size_t len) {
    unsigned char *p = buf;
    size_t got = 0;
    while (got < len) {
        ssize_t r = read(fd, p + got, len - got);
        if (r == 0) return -1;
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        got += (size_t)r;
    }
    return 0;
}

static int write_exact(int fd, const void *buf, size_t len) {
    const unsigned char *p = buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t w = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        sent += (size_t)w;
    }
    return 0;
}

int cbash_rpc_connect(const char *socket_path) {
    if (!socket_path) return CBASH_RPC_ERR_PROTO;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(socket_path) >= sizeof(addr.sun_path)) return CBASH_RPC_ERR_PROTO;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", socket_path);

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return CBASH_RPC_ERR_IO;
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return CBASH_RPC_ERR_IO;
    }
    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return fd;
}

void cbash_rpc_close(int fd) {
    if (fd >= 0) close(fd);
}

/* Envoie une requête et renvoie le statut. *body reçoit les octets après le
   statut (alloués par malloc) et *body_len leur longueur ; à libérer. */
static int rpc_call(int fd, uint16_t type, const void *payload, uint32_t payload_len,
                    unsigned char **body, uint32_t *body_len) {
    if (body) *body = NULL;
    if (body_len) *body_len = 0;
    if (payload_len > CBASH_RPC_MAX_PAYLOAD) return CBASH_RPC_ERR_PROTO;

    unsigned char hdr[12];
    cbr_put_le32(hdr, CBASH_RPC_MAGIC);
    cbr_put_le16(hdr + 4, CBASH_RPC_VERSION);
    cbr_put_le16(hdr + 6, type);
    cbr_put_le32(hdr + 8, payload_len);
    if (write_exact(fd, hdr, sizeof(hdr)) != 0 ||
        (payload_len && write_exact(fd, payload, payload_len) != 0))
        return CBASH_RPC_ERR_IO;

    if (read_exact(fd, hdr, sizeof(hdr)) != 0) return CBASH_RPC_ERR_IO;
    if (cbr_get_le32(hdr) != CBASH_RPC_MAGIC ||
        cbr_get_le16(hdr + 4) != CBASH_RPC_VERSION ||
        cbr_get_le16(hdr + 6) != type)
        return CBASH_RPC_ERR_PROTO;
    uint32_t total = cbr_get_le32(hdr + 8);
    if (total < 4 || total > CBASH_RPC_MAX_PAYLOAD) return CBASH_RPC_ERR_PROTO;
    unsigned char *buf = malloc(total);
    if (!buf) return CBASH_VARS_ERR_NOMEM;
    if (read_exact(fd, buf, total) != 0) { free(buf); return CBASH_RPC_ERR_IO; }
    int32_t status = (int32_t)cbr_get_le32(buf);
    if (status != 0) { free(buf); return status; }
    if (body) {
        if (total == 4) {
            *body = NULL;
            if (body_len) *body_len = 0;
        } else {
            *body = malloc(total - 4);
            if (!*body) { free(buf); return CBASH_VARS_ERR_NOMEM; }
            memcpy(*body, buf + 4, total - 4);
            if (body_len) *body_len = total - 4;
        }
    }
    free(buf);
    return 0;
}

int cbash_rpc_ping(int fd) {
    return rpc_call(fd, CBASH_RPC_PING, NULL, 0, NULL, NULL);
}

static int name_payload(const char *name, unsigned char *buf, size_t *len) {
    if (!name) return CBASH_RPC_ERR_PROTO;
    size_t nlen = strlen(name);
    if (nlen == 0 || nlen > CBASH_VAR_NAME_MAX || nlen > UINT16_MAX) return CBASH_VARS_ERR_INVAL;
    cbr_put_le16(buf, (uint16_t)nlen);
    memcpy(buf + 2, name, nlen);
    *len = 2 + nlen;
    return 0;
}

int cbash_rpc_set(int fd, const char *name, const void *value, size_t value_len,
                  uint64_t *out_version) {
    if (value_len > CBASH_VAR_VALUE_MAX || (value_len && !value))
        return CBASH_VARS_ERR_INVAL;
    unsigned char *req = malloc(2 + CBASH_VAR_NAME_MAX + 4 + value_len);
    if (!req) return CBASH_VARS_ERR_NOMEM;
    size_t used = 0;
    int rc = name_payload(name, req, &used);
    if (rc != 0) { free(req); return rc; }
    cbr_put_le32(req + used, (uint32_t)value_len);
    used += 4;
    if (value_len) memcpy(req + used, value, value_len);
    used += value_len;
    unsigned char *body = NULL;
    uint32_t blen = 0;
    rc = rpc_call(fd, CBASH_RPC_SET, req, (uint32_t)used, &body, &blen);
    free(req);
    if (rc == 0) {
        if (!body || blen != 8) rc = CBASH_RPC_ERR_PROTO;
        else if (out_version) *out_version = cbr_get_le64(body);
    }
    free(body);
    return rc;
}

int cbash_rpc_del(int fd, const char *name, uint64_t *out_version) {
    unsigned char req[2 + CBASH_VAR_NAME_MAX];
    size_t used = 0;
    int rc = name_payload(name, req, &used);
    if (rc != 0) return rc;
    unsigned char *body = NULL;
    uint32_t blen = 0;
    rc = rpc_call(fd, CBASH_RPC_DEL, req, (uint32_t)used, &body, &blen);
    if (rc == 0) {
        if (!body || blen != 8) rc = CBASH_RPC_ERR_PROTO;
        else if (out_version) *out_version = cbr_get_le64(body);
    }
    free(body);
    return rc;
}

int cbash_rpc_get(int fd, const char *name, int *deleted, uint64_t *version,
                  unsigned char **value, size_t *value_len) {
    if (deleted) *deleted = 0;
    if (version) *version = 0;
    if (value) *value = NULL;
    if (value_len) *value_len = 0;
    unsigned char req[2 + CBASH_VAR_NAME_MAX];
    size_t used = 0;
    int rc = name_payload(name, req, &used);
    if (rc != 0) return rc;
    unsigned char *body = NULL;
    uint32_t blen = 0;
    rc = rpc_call(fd, CBASH_RPC_GET, req, (uint32_t)used, &body, &blen);
    if (rc != 0) { free(body); return rc; }
    if (!body || blen < 20) { free(body); return CBASH_RPC_ERR_PROTO; }
    uint32_t vlen = cbr_get_le32(body + 12);
    if ((size_t)vlen + 20 != blen) { free(body); return CBASH_RPC_ERR_PROTO; }
    if (deleted) *deleted = body[0] ? 1 : 0;
    if (version) *version = cbr_get_le64(body + 4);
    if (vlen) {
        unsigned char *v = malloc(vlen);
        if (!v) { free(body); return CBASH_VARS_ERR_NOMEM; }
        memcpy(v, body + 20, vlen);
        if (value) *value = v;
        else free(v);
    }
    if (value_len) *value_len = vlen;
    free(body);
    return 0;
}

int cbash_rpc_list(int fd, unsigned char **wire, size_t *wire_len) {
    if (wire) *wire = NULL;
    if (wire_len) *wire_len = 0;
    unsigned char *body = NULL;
    uint32_t blen = 0;
    int rc = rpc_call(fd, CBASH_RPC_LIST, NULL, 0, &body, &blen);
    if (rc != 0) { free(body); return rc; }
    if (wire) *wire = body;
    else free(body);
    if (wire_len) *wire_len = blen;
    return 0;
}

int cbash_rpc_status(int fd, uint64_t *max_seen, uint64_t *count, uint32_t *budget) {
    unsigned char *body = NULL;
    uint32_t blen = 0;
    int rc = rpc_call(fd, CBASH_RPC_STATUS, NULL, 0, &body, &blen);
    if (rc != 0) { free(body); return rc; }
    if (!body || blen != 20) { free(body); return CBASH_RPC_ERR_PROTO; }
    if (max_seen) *max_seen = cbr_get_le64(body);
    if (count) *count = cbr_get_le64(body + 8);
    if (budget) *budget = cbr_get_le32(body + 16);
    free(body);
    return 0;
}

int cbash_rpc_reset(int fd, uint64_t *out_version) {
    unsigned char *body = NULL;
    uint32_t blen = 0;
    int rc = rpc_call(fd, CBASH_RPC_RESET, NULL, 0, &body, &blen);
    if (rc == 0) {
        if (!body || blen != 8) rc = CBASH_RPC_ERR_PROTO;
        else if (out_version) *out_version = cbr_get_le64(body);
    }
    free(body);
    return rc;
}

int cbash_rpc_subscribe(int fd, uint64_t *out_revision) {
    unsigned char *body = NULL;
    uint32_t blen = 0;
    int rc = rpc_call(fd, CBASH_RPC_SUBSCRIBE, NULL, 0, &body, &blen);
    if (rc == 0) {
        if (!body || blen != 8) rc = CBASH_RPC_ERR_PROTO;
        else if (out_revision) *out_revision = cbr_get_le64(body);
    }
    free(body);
    return rc;
}
