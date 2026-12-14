#define _GNU_SOURCE
#include "cbash_vars.h"
#include "cbash_rpc.h"

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <grp.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#define AGENT_IO_TIMEOUT_S 2

static volatile sig_atomic_t stop_requested = 0;

static void on_signal(int sig) {
    (void)sig;
    stop_requested = 1;
}

static void logmsg(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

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

static int random_origin(uint8_t origin[CBASH_ORIGIN_SIZE]) {
    size_t got = 0;
    while (got < CBASH_ORIGIN_SIZE) {
        ssize_t r = getrandom(origin + got, CBASH_ORIGIN_SIZE - got, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        got += (size_t)r;
    }
    return 0;
}

/* Autorise le propriétaire de l'agent et les membres du groupe autorisé.
   Sans --group, seul le même uid est accepté (mode développement). */
static int peer_authorized(int fd, const char *group) {
    struct ucred cred;
    socklen_t clen = sizeof(cred);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) != 0) {
        logmsg("cdsm-agent: SO_PEERCRED indisponible: %s", strerror(errno));
        return 0;
    }
    if (cred.uid == geteuid()) return 1;
    if (!group) {
        logmsg("cdsm-agent: refus uid=%u gid=%u (même uid requis)", cred.uid, cred.gid);
        return 0;
    }
    struct group *g = getgrnam(group);
    if (!g) {
        logmsg("cdsm-agent: groupe '%s' introuvable", group);
        return 0;
    }
    if (cred.gid == g->gr_gid) return 1;
#ifdef SO_PEERGROUPS
    gid_t groups[256];
    socklen_t glen = sizeof(groups);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERGROUPS, groups, &glen) == 0) {
        size_t n = glen / sizeof(gid_t);
        for (size_t i = 0; i < n; i++)
            if (groups[i] == g->gr_gid) return 1;
    }
#endif
    logmsg("cdsm-agent: refus uid=%u gid=%u (groupe '%s' requis)", cred.uid, cred.gid, group);
    return 0;
}

static int send_status(int fd, uint16_t type, int32_t status,
                       const void *extra, uint32_t extra_len) {
    unsigned char hdr[12];
    uint32_t len = 4 + extra_len;
    cbr_put_le32(hdr, CBASH_RPC_MAGIC);
    cbr_put_le16(hdr + 4, CBASH_RPC_VERSION);
    cbr_put_le16(hdr + 6, type);
    cbr_put_le32(hdr + 8, len);
    unsigned char *buf = malloc(len ? len : 1);
    if (!buf) return -1;
    cbr_put_le32(buf, (uint32_t)status);
    if (extra_len) memcpy(buf + 4, extra, extra_len);
    int rc = write_exact(fd, hdr, sizeof(hdr));
    if (rc == 0) rc = write_exact(fd, buf, len);
    free(buf);
    return rc;
}

static int parse_name(const unsigned char *p, size_t len,
                      char name[CBASH_VAR_NAME_MAX + 1], size_t *used) {
    if (len < 2) return -1;
    size_t nlen = cbr_get_le16(p);
    if (nlen == 0 || nlen > CBASH_VAR_NAME_MAX || 2 + nlen > len) return -1;
    if (memchr(p + 2, '\0', nlen) != NULL) return -1; /* nom C-string */
    memcpy(name, p + 2, nlen);
    name[nlen] = '\0';
    *used = 2 + nlen;
    return 0;
}

static int handle_request(int cfd, cbash_vars_t *vars,
                          uint16_t type, const unsigned char *payload, uint32_t len) {
    int32_t status = CBASH_VARS_OK;
    unsigned char extra[20];
    uint32_t elen = 0;

    switch (type) {
        case CBASH_RPC_PING:
            if (len != 0) status = CBASH_RPC_ERR_PROTO;
            break;
        case CBASH_RPC_SET: {
            char name[CBASH_VAR_NAME_MAX + 1];
            size_t used = 0;
            if (parse_name(payload, len, name, &used) != 0 || len < used + 4) {
                status = CBASH_RPC_ERR_PROTO;
                break;
            }
            uint32_t vlen = cbr_get_le32(payload + used);
            if (vlen > CBASH_VAR_VALUE_MAX || used + 4 + vlen != len) {
                status = CBASH_RPC_ERR_PROTO;
                break;
            }
            const void *value = vlen ? payload + used + 4 : NULL;
            uint64_t version = 0;
            status = cbash_vars_set(vars, name, value, vlen, &version);
            if (status == CBASH_VARS_OK) {
                cbr_put_le64(extra, version);
                elen = 8;
            }
            break;
        }
        case CBASH_RPC_DEL: {
            char name[CBASH_VAR_NAME_MAX + 1];
            size_t used = 0;
            if (parse_name(payload, len, name, &used) != 0 || used != len) {
                status = CBASH_RPC_ERR_PROTO;
                break;
            }
            uint64_t version = 0;
            status = cbash_vars_del(vars, name, &version);
            if (status == CBASH_VARS_OK) {
                cbr_put_le64(extra, version);
                elen = 8;
            }
            break;
        }
        case CBASH_RPC_GET: {
            char name[CBASH_VAR_NAME_MAX + 1];
            size_t used = 0;
            if (parse_name(payload, len, name, &used) != 0 || used != len) {
                status = CBASH_RPC_ERR_PROTO;
                break;
            }
            cbash_vars_entry_view_t e;
            status = cbash_vars_get(vars, name, &e);
            if (status == CBASH_VARS_OK) {
                unsigned char *buf = malloc(20 + e.value_len);
                if (!buf) { status = CBASH_VARS_ERR_NOMEM; break; }
                memset(buf, 0, 20);
                buf[0] = e.deleted ? 1 : 0;
                cbr_put_le64(buf + 4, e.version);
                cbr_put_le32(buf + 12, (uint32_t)e.value_len);
                if (e.value_len) memcpy(buf + 20, e.value, e.value_len);
                int rc = send_status(cfd, type, status, buf, 20 + (uint32_t)e.value_len);
                free(buf);
                return rc;
            }
            break;
        }
        case CBASH_RPC_LIST: {
            if (len != 0) { status = CBASH_RPC_ERR_PROTO; break; }
            unsigned char *wire = NULL;
            size_t wlen = 0;
            status = cbash_vars_serialize(vars, &wire, &wlen);
            if (status == CBASH_VARS_OK) {
                int rc = send_status(cfd, type, status, wire, (uint32_t)wlen);
                free(wire);
                return rc;
            }
            break;
        }
        case CBASH_RPC_STATUS:
            if (len != 0) { status = CBASH_RPC_ERR_PROTO; break; }
            cbr_put_le64(extra, cbash_vars_max_seen(vars));
            cbr_put_le64(extra + 8, (uint64_t)cbash_vars_count(vars));
            cbr_put_le32(extra + 16, cbash_vars_budget(vars));
            elen = 20;
            break;
        default:
            status = CBASH_RPC_ERR_PROTO;
            break;
    }
    return send_status(cfd, type, status, elen ? extra : NULL, elen);
}

static void handle_client(int cfd, cbash_vars_t *vars) {
    struct timeval tv;
    tv.tv_sec = AGENT_IO_TIMEOUT_S;
    tv.tv_usec = 0;
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    for (;;) {
        unsigned char hdr[12];
        if (read_exact(cfd, hdr, sizeof(hdr)) != 0) break;
        uint32_t magic = cbr_get_le32(hdr);
        uint16_t version = cbr_get_le16(hdr + 4);
        uint16_t type = cbr_get_le16(hdr + 6);
        uint32_t len = cbr_get_le32(hdr + 8);
        if (magic != CBASH_RPC_MAGIC || version != CBASH_RPC_VERSION ||
            len > CBASH_RPC_MAX_PAYLOAD) {
            send_status(cfd, type, CBASH_RPC_ERR_PROTO, NULL, 0);
            break;
        }
        unsigned char *payload = malloc(len ? len : 1);
        if (!payload) break;
        if (len && read_exact(cfd, payload, len) != 0) { free(payload); break; }
        int rc = handle_request(cfd, vars, type, payload, len);
        free(payload);
        if (rc != 0) break;
    }
    close(cfd);
}

static int open_listener(const char *path, const char *group_name) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) {
        logmsg("cdsm-agent: chemin de socket trop long: %s", path);
        return -1;
    }
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);

    struct stat st;
    if (lstat(path, &st) == 0) {
        int probe = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        int active = 0;
        if (probe >= 0) {
            if (connect(probe, (struct sockaddr *)&addr, sizeof(addr)) == 0) active = 1;
            close(probe);
        }
        if (active) {
            logmsg("cdsm-agent: un agent ecoute deja sur %s", path);
            return -1;
        }
        if (unlink(path) != 0) {
            logmsg("cdsm-agent: impossible de retirer le socket perime %s: %s",
                   path, strerror(errno));
            return -1;
        }
    }

    gid_t gid = (gid_t)-1;
    if (group_name) {
        struct group *g = getgrnam(group_name);
        if (!g) { logmsg("cdsm-agent: groupe introuvable: %s", group_name); return -1; }
        gid = g->gr_gid;
    }

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) { logmsg("cdsm-agent: socket: %s", strerror(errno)); return -1; }
    mode_t old = umask(0077);
    int rc = bind(fd, (struct sockaddr *)&addr, sizeof(addr));
    umask(old);
    if (rc != 0) {
        logmsg("cdsm-agent: bind %s: %s", path, strerror(errno));
        close(fd);
        return -1;
    }
    if (chmod(path, 0660) != 0) {
        logmsg("cdsm-agent: chmod %s: %s", path, strerror(errno));
        close(fd); unlink(path); return -1;
    }
    if (group_name && chown(path, (uid_t)-1, gid) != 0) {
        logmsg("cdsm-agent: chown %s groupe %s: %s", path, group_name, strerror(errno));
        close(fd); unlink(path); return -1;
    }
    if (listen(fd, 16) != 0) {
        logmsg("cdsm-agent: listen: %s", strerror(errno));
        close(fd); unlink(path); return -1;
    }
    return fd;
}

int main(int argc, char **argv) {
    const char *socket_path = NULL;
    const char *group_name = NULL;
    uint32_t budget = CBASH_DEFAULT_BUDGET;

    static const struct option opts[] = {
        { "socket", required_argument, NULL, 's' },
        { "group",  required_argument, NULL, 'g' },
        { "budget", required_argument, NULL, 'b' },
        { "help",   no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 }
    };
    int opt;
    while ((opt = getopt_long(argc, argv, "s:g:b:h", opts, NULL)) != -1) {
        switch (opt) {
            case 's': socket_path = optarg; break;
            case 'g': group_name = optarg; break;
            case 'b': {
                char *end = NULL;
                unsigned long v = strtoul(optarg, &end, 10);
                if (!end || *end != '\0' || v < 24 || v > UINT32_MAX) {
                    logmsg("cdsm-agent: budget invalide: %s", optarg);
                    return 2;
                }
                budget = (uint32_t)v;
                break;
            }
            case 'h':
                printf("usage: cdsm-agent --socket PATH [--group GROUPE] [--budget OCTETS]\n");
                return 0;
            default:
                return 2;
        }
    }
    if (!socket_path) {
        logmsg("cdsm-agent: --socket PATH est obligatoire");
        return 2;
    }

    cbash_vars_t *vars = cbash_vars_new(budget);
    if (!vars) {
        logmsg("cdsm-agent: creation de la table impossible (budget %u)", budget);
        return 1;
    }
    uint8_t origin[CBASH_ORIGIN_SIZE];
    if (random_origin(origin) != 0 ||
        cbash_vars_set_origin(vars, origin) != CBASH_VARS_OK) {
        logmsg("cdsm-agent: origine aleatoire indisponible");
        cbash_vars_free(vars);
        return 1;
    }

    int lfd = open_listener(socket_path, group_name);
    if (lfd < 0) { cbash_vars_free(vars); return 1; }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    (void)prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);

    logmsg("cdsm-agent: pret socket=%s group=%s budget=%u",
           socket_path, group_name ? group_name : "(meme uid)", budget);

    while (!stop_requested) {
        struct pollfd pfd = { .fd = lfd, .events = POLLIN, .revents = 0 };
        int pr = poll(&pfd, 1, 500);
        if (pr < 0) {
            if (errno == EINTR) continue;
            logmsg("cdsm-agent: poll: %s", strerror(errno));
            break;
        }
        if (pr == 0) continue;
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            logmsg("cdsm-agent: accept: %s", strerror(errno));
            continue;
        }
        int cfd_flags = fcntl(cfd, F_GETFD);
        if (cfd_flags >= 0) (void)fcntl(cfd, F_SETFD, cfd_flags | FD_CLOEXEC);
        if (!peer_authorized(cfd, group_name)) {
            close(cfd);
            continue;
        }
        handle_client(cfd, vars);
    }

    close(lfd);
    unlink(socket_path);
    cbash_vars_free(vars);
    logmsg("cdsm-agent: arret");
    return 0;
}
