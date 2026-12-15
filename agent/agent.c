#define _GNU_SOURCE
#include "cbash_vars.h"
#include "cbash_rpc.h"
#include "libcdsm.h"
#include "cdsm_common.h"

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <grp.h>
#include <poll.h>
#include <pthread.h>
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
#include <time.h>
#include <unistd.h>

#define AGENT_IO_TIMEOUT_S 2

static volatile sig_atomic_t stop_requested = 0;

typedef struct agent_state agent_state_t;
typedef struct subscriber subscriber_t;

struct subscriber {
    int fd;
    int pipe_r;
    int pipe_w;
    int active;
    int done;
    uint64_t initial_rev;
    pthread_t tid;
    agent_state_t *st;
    subscriber_t *next;
};

struct agent_state {
    cbash_vars_t *vars;
    pthread_mutex_t lock;      /* ordre : lock SHM libcdsm -> lock vars */
    cdsm_shm_info_t *inst;     /* NULL = mode standalone M0 (sans réseau) */
    uint64_t revision;
    pthread_mutex_t subs_lock;
    subscriber_t *subs;
};

static void on_signal(int sig) {
    (void)sig;
    stop_requested = 1;
}

static uint64_t mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000);
}

static unsigned env_uint(const char *name, unsigned def, unsigned max) {
    const char *v = getenv(name);
    if (!v || !*v) return def;
    char *end = NULL;
    unsigned long n = strtoul(v, &end, 10);
    if (!end || *end != '\0' || n > max) return def;
    return (unsigned)n;
}

/* Socket fournie par systemd (socket activation) : LISTEN_PID == nous et
   LISTEN_FDS >= 1, premier fd = 3. Retourne -1 si absent. */
static int systemd_listen_fd(void) {
    const char *lp = getenv("LISTEN_PID");
    const char *lf = getenv("LISTEN_FDS");
    if (!lp || !lf) return -1;
    char *end = NULL;
    unsigned long pid = strtoul(lp, &end, 10);
    if (!end || *end != '\0' || pid != (unsigned long)getpid()) return -1;
    end = NULL;
    unsigned long n = strtoul(lf, &end, 10);
    if (!end || *end != '\0' || n < 1) return -1;
    int fd = 3;
    int accepting = 0;
    socklen_t l = sizeof(accepting);
    if (getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &accepting, &l) != 0 || !accepting)
        return -1;
    return fd;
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

/* Écrit la table dans le segment, layout agent :
 *   [u32 wire_len LE][wire libvars][zeros jusqu'a shm_size]
 * Appelé avec le verrou SHM (si transport) ET st->lock détenus. */
static int sync_shm_locked(agent_state_t *st) {
    if (!st->inst) return CBASH_VARS_OK;
    unsigned char *wire = NULL;
    size_t wlen = 0;
    int rc = cbash_vars_serialize(st->vars, &wire, &wlen);
    if (rc != CBASH_VARS_OK) return rc;
    size_t cap = st->inst->shm_size;
    if (cap < 4 || wlen > cap - 4 || wlen > UINT32_MAX) {
        free(wire);
        return CBASH_VARS_ERR_BUDGET;
    }
    unsigned char *dst = st->inst->shm_ptr;
    cbr_put_le32(dst, (uint32_t)wlen);
    memcpy(dst + 4, wire, wlen);
    if (4 + wlen < cap) memset(dst + 4 + wlen, 0, cap - 4 - wlen);
    free(wire);
    return CBASH_VARS_OK;
}

static void agent_notify_subscribers(agent_state_t *st);

/* Hook appelé par libcdsm SOUS cdsm_shm_lock : fusionne la table distante
   (wire libvars précédé de sa longueur) et réécrit le segment. */
static int agent_merge_cb(void *ctx, const unsigned char *remote, size_t remote_len) {
    agent_state_t *st = ctx;
    if (!st || !remote || remote_len < 4) return CBASH_RPC_ERR_PROTO;
    uint32_t wlen = cbr_get_le32(remote);
    if ((size_t)wlen > remote_len - 4) return CBASH_RPC_ERR_PROTO;

    pthread_mutex_lock(&st->lock);
    int changed = 0;
    int rc = cbash_vars_merge_ex(st->vars, remote + 4, wlen, &changed);
    int notify = 0;
    if (rc == CBASH_VARS_OK) {
        int wrc = sync_shm_locked(st);
        if (wrc != CBASH_VARS_OK) {
            logmsg("cdsm-agent: ecriture SHM apres merge impossible: %s",
                   cbash_vars_strerror(wrc));
            rc = wrc;
        } else if (changed) {
            st->revision++;
            notify = 1;
        }
    }
    pthread_mutex_unlock(&st->lock);
    if (notify) agent_notify_subscribers(st);
    return (rc == CBASH_VARS_OK) ? changed : rc;
}

/* Verrouillage ordonné des écritures locales : SHM puis vars. */
static int local_write_begin(agent_state_t *st) {
    if (st->inst && cdsm_shm_lock(st->inst) != 0) return CBASH_RPC_ERR_IO;
    pthread_mutex_lock(&st->lock);
    return CBASH_VARS_OK;
}

static void local_write_end(agent_state_t *st) {
    pthread_mutex_unlock(&st->lock);
    if (st->inst) cdsm_shm_unlock(st->inst);
}

/* GC periodique des tombes (TTL configure par CBASH_TOMBSTONE_TTL_S). */
static void agent_gc_run(agent_state_t *st, uint64_t ttl, uint64_t now) {
    int lrc = local_write_begin(st);
    if (lrc != CBASH_VARS_OK) return;
    size_t purged = 0;
    int rc = cbash_vars_gc(st->vars, now, ttl, &purged);
    int notify = 0;
    if (rc == CBASH_VARS_OK && purged > 0) {
        int wrc = sync_shm_locked(st);
        if (wrc != CBASH_VARS_OK) {
            logmsg("cdsm-agent: ecriture SHM apres GC impossible: %s",
                   cbash_vars_strerror(wrc));
        } else {
            st->revision++;
            notify = 1;
            logmsg("cdsm-agent: GC tombes: %zu entree(s) purgees", purged);
        }
    }
    local_write_end(st);
    if (notify) agent_notify_subscribers(st);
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

/* ---- Abonnements persistants SUBSCRIBE/NOTIFY ----------------------- */

static void agent_notify_subscribers(agent_state_t *st) {
    if (!st) return;
    const char wake = 1;
    pthread_mutex_lock(&st->subs_lock);
    for (subscriber_t *sub = st->subs; sub; sub = sub->next) {
        if (sub->active && sub->pipe_w >= 0) {
            ssize_t r = write(sub->pipe_w, &wake, 1);
            (void)r;
        }
    }
    pthread_mutex_unlock(&st->subs_lock);
}

static void *subscriber_thread(void *arg) {
    subscriber_t *sub = arg;
    agent_state_t *st = sub->st;
    unsigned char hdr[12];
    if (read_exact(sub->fd, hdr, sizeof(hdr)) != 0 ||
        cbr_get_le32(hdr) != CBASH_RPC_MAGIC ||
        cbr_get_le16(hdr + 4) != CBASH_RPC_VERSION ||
        cbr_get_le16(hdr + 6) != CBASH_RPC_SUBSCRIBE ||
        cbr_get_le32(hdr + 8) != 0) {
        send_status(sub->fd, CBASH_RPC_SUBSCRIBE, CBASH_RPC_ERR_PROTO, NULL, 0);
        goto out;
    }
    unsigned char revbuf[8];
    cbr_put_le64(revbuf, sub->initial_rev);
    if (send_status(sub->fd, CBASH_RPC_SUBSCRIBE, CBASH_VARS_OK, revbuf, 8) != 0)
        goto out;

    for (;;) {
        if (stop_requested) break;
        struct pollfd pfds[2] = {
            { .fd = sub->fd, .events = POLLIN, .revents = 0 },
            { .fd = sub->pipe_r, .events = POLLIN, .revents = 0 },
        };
        int pr = poll(pfds, 2, 500);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (stop_requested) break;
        if (pfds[1].revents & POLLIN) {
            char drain[64];
            while (read(sub->pipe_r, drain, sizeof(drain)) > 0) { }
            uint64_t rev;
            pthread_mutex_lock(&st->lock);
            rev = st->revision;
            pthread_mutex_unlock(&st->lock);
            cbr_put_le64(revbuf, rev);
            if (send_status(sub->fd, CBASH_RPC_NOTIFY, CBASH_VARS_OK, revbuf, 8) != 0)
                break;
        }
        if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) {
            char extra[32];
            ssize_t n = recv(sub->fd, extra, sizeof(extra), 0);
            if (n <= 0) break;
            break; /* aucun autre trafic attendu sur une connexion abonnee */
        }
    }
out:
    pthread_mutex_lock(&st->subs_lock);
    sub->active = 0;
    sub->done = 1;
    if (sub->fd >= 0) { close(sub->fd); sub->fd = -1; }
    if (sub->pipe_r >= 0) { close(sub->pipe_r); sub->pipe_r = -1; }
    if (sub->pipe_w >= 0) { close(sub->pipe_w); sub->pipe_w = -1; }
    pthread_mutex_unlock(&st->subs_lock);
    return NULL;
}

static int agent_start_subscriber(agent_state_t *st, int cfd) {
    subscriber_t *sub = calloc(1, sizeof(*sub));
    if (!sub) return -1;
    int pfd[2];
    if (pipe(pfd) != 0) { free(sub); return -1; }
    (void)fcntl(pfd[0], F_SETFL, O_NONBLOCK);
    (void)fcntl(pfd[1], F_SETFL, O_NONBLOCK);
    sub->fd = cfd;
    sub->pipe_r = pfd[0];
    sub->pipe_w = pfd[1];
    sub->st = st;
    sub->active = 1;
    pthread_mutex_lock(&st->lock);
    sub->initial_rev = st->revision;
    pthread_mutex_lock(&st->subs_lock);
    sub->next = st->subs;
    st->subs = sub;
    pthread_mutex_unlock(&st->subs_lock);
    if (pthread_create(&sub->tid, NULL, subscriber_thread, sub) != 0) {
        pthread_mutex_lock(&st->subs_lock);
        st->subs = sub->next;
        pthread_mutex_unlock(&st->subs_lock);
        pthread_mutex_unlock(&st->lock);
        close(sub->fd); close(sub->pipe_r); close(sub->pipe_w);
        free(sub);
        return -1;
    }
    pthread_mutex_unlock(&st->lock);
    return 0;
}

static void agent_reap_subscribers(agent_state_t *st) {
    subscriber_t *done_list = NULL;
    pthread_mutex_lock(&st->subs_lock);
    subscriber_t **pp = &st->subs;
    while (*pp) {
        if ((*pp)->done) {
            subscriber_t *n = *pp;
            *pp = n->next;
            n->next = done_list;
            done_list = n;
        } else {
            pp = &(*pp)->next;
        }
    }
    pthread_mutex_unlock(&st->subs_lock);
    while (done_list) {
        subscriber_t *n = done_list;
        done_list = n->next;
        pthread_join(n->tid, NULL);
        free(n);
    }
}

static void agent_stop_subscribers(agent_state_t *st) {
    const char wake = 1;
    pthread_mutex_lock(&st->subs_lock);
    for (subscriber_t *sub = st->subs; sub; sub = sub->next) {
        if (sub->active && sub->pipe_w >= 0) {
            ssize_t r = write(sub->pipe_w, &wake, 1);
            (void)r;
        }
    }
    pthread_mutex_unlock(&st->subs_lock);
    while (st->subs) {
        subscriber_t *n = st->subs;
        st->subs = n->next;
        pthread_join(n->tid, NULL);
        free(n);
    }
}

static int peek_request_type(int cfd, uint16_t *type, uint32_t *len) {
    struct timeval tv = { .tv_sec = AGENT_IO_TIMEOUT_S, .tv_usec = 0 };
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    unsigned char hdr[12];
    ssize_t n = recv(cfd, hdr, sizeof(hdr), MSG_PEEK | MSG_WAITALL);
    if (n != (ssize_t)sizeof(hdr)) return -1;
    if (cbr_get_le32(hdr) != CBASH_RPC_MAGIC ||
        cbr_get_le16(hdr + 4) != CBASH_RPC_VERSION) return -1;
    *type = cbr_get_le16(hdr + 6);
    *len = cbr_get_le32(hdr + 8);
    return 0;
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

static int handle_request(int cfd, agent_state_t *st,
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
            int lrc = local_write_begin(st);
            if (lrc != CBASH_VARS_OK) { status = lrc; break; }
            status = cbash_vars_set(st->vars, name, value, vlen, &version);
            int notify = 0;
            if (status == CBASH_VARS_OK) {
                int wrc = sync_shm_locked(st);
                if (wrc != CBASH_VARS_OK) {
                    logmsg("cdsm-agent: ecriture SHM apres SET impossible: %s",
                           cbash_vars_strerror(wrc));
                    status = wrc;
                } else {
                    st->revision++;
                    notify = 1;
                }
            }
            local_write_end(st);
            if (notify) agent_notify_subscribers(st);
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
            int lrc = local_write_begin(st);
            if (lrc != CBASH_VARS_OK) { status = lrc; break; }
            status = cbash_vars_del(st->vars, name, &version);
            int notify = 0;
            if (status == CBASH_VARS_OK) {
                int wrc = sync_shm_locked(st);
                if (wrc != CBASH_VARS_OK) {
                    logmsg("cdsm-agent: ecriture SHM apres DEL impossible: %s",
                           cbash_vars_strerror(wrc));
                    status = wrc;
                } else {
                    st->revision++;
                    notify = 1;
                }
            }
            local_write_end(st);
            if (notify) agent_notify_subscribers(st);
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
            unsigned char *buf = NULL;
            pthread_mutex_lock(&st->lock);
            cbash_vars_entry_view_t e;
            status = cbash_vars_get(st->vars, name, &e);
            if (status == CBASH_VARS_OK) {
                buf = malloc(20 + e.value_len);
                if (!buf) {
                    status = CBASH_VARS_ERR_NOMEM;
                } else {
                    memset(buf, 0, 20);
                    buf[0] = e.deleted ? 1 : 0;
                    cbr_put_le64(buf + 4, e.version);
                    cbr_put_le32(buf + 12, (uint32_t)e.value_len);
                    if (e.value_len) memcpy(buf + 20, e.value, e.value_len);
                }
            }
            pthread_mutex_unlock(&st->lock);
            if (status == CBASH_VARS_OK) {
                int rc = send_status(cfd, type, status, buf, 20 + (uint32_t)e.value_len);
                free(buf);
                return rc;
            }
            free(buf);
            break;
        }
        case CBASH_RPC_RESET: {
            if (len != 0) { status = CBASH_RPC_ERR_PROTO; break; }
            uint64_t version = 0;
            int lrc = local_write_begin(st);
            if (lrc != CBASH_VARS_OK) { status = lrc; break; }
            status = cbash_vars_reset(st->vars, &version);
            int notify = 0;
            if (status == CBASH_VARS_OK) {
                int wrc = sync_shm_locked(st);
                if (wrc != CBASH_VARS_OK) {
                    logmsg("cdsm-agent: ecriture SHM apres RESET impossible: %s",
                           cbash_vars_strerror(wrc));
                    status = wrc;
                } else {
                    st->revision++;
                    notify = 1;
                }
            }
            local_write_end(st);
            if (notify) agent_notify_subscribers(st);
            if (status == CBASH_VARS_OK) {
                cbr_put_le64(extra, version);
                elen = 8;
            }
            break;
        }
        case CBASH_RPC_LIST: {
            if (len != 0) { status = CBASH_RPC_ERR_PROTO; break; }
            unsigned char *wire = NULL;
            size_t wlen = 0;
            pthread_mutex_lock(&st->lock);
            status = cbash_vars_serialize(st->vars, &wire, &wlen);
            pthread_mutex_unlock(&st->lock);
            if (status == CBASH_VARS_OK) {
                int rc = send_status(cfd, type, status, wire, (uint32_t)wlen);
                free(wire);
                return rc;
            }
            break;
        }
        case CBASH_RPC_STATUS: {
            if (len != 0) { status = CBASH_RPC_ERR_PROTO; break; }
            pthread_mutex_lock(&st->lock);
            uint64_t max_seen = cbash_vars_max_seen(st->vars);
            uint64_t count = (uint64_t)cbash_vars_count(st->vars);
            uint32_t budget = cbash_vars_budget(st->vars);
            pthread_mutex_unlock(&st->lock);
            cbr_put_le64(extra, max_seen);
            cbr_put_le64(extra + 8, count);
            cbr_put_le32(extra + 16, budget);
            elen = 20;
            break;
        }
        default:
            status = CBASH_RPC_ERR_PROTO;
            break;
    }
    return send_status(cfd, type, status, elen ? extra : NULL, elen);
}

static void handle_client(int cfd, agent_state_t *st) {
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
        int rc = handle_request(cfd, st, type, payload, len);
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

static void usage(void) {
    printf("usage: cdsm-agent --socket PATH [--group GROUPE] [--budget OCTETS]\n"
           "                   [--token TOKEN --cidr CIDR --port PORT]\n");
}

int main(int argc, char **argv) {
    const char *socket_path = NULL;
    const char *group_name = NULL;
    const char *token_arg = NULL;
    const char *cidr_arg = NULL;
    int port_arg = 0;
    int have_port = 0;
    int budget_set = 0;
    uint32_t budget = CBASH_DEFAULT_BUDGET;

    static const struct option opts[] = {
        { "socket", required_argument, NULL, 's' },
        { "group",  required_argument, NULL, 'g' },
        { "budget", required_argument, NULL, 'b' },
        { "token",  required_argument, NULL, 't' },
        { "cidr",   required_argument, NULL, 'c' },
        { "port",   required_argument, NULL, 'p' },
        { "help",   no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 }
    };
    int opt;
    while ((opt = getopt_long(argc, argv, "s:g:b:t:c:p:h", opts, NULL)) != -1) {
        switch (opt) {
            case 's': socket_path = optarg; break;
            case 'g': group_name = optarg; break;
            case 't': token_arg = optarg; break;
            case 'c': cidr_arg = optarg; break;
            case 'p': {
                char *end = NULL;
                long v = strtol(optarg, &end, 10);
                if (!end || *end != '\0' || v < 1 || v > 65533) {
                    logmsg("cdsm-agent: port invalide: %s", optarg);
                    return 2;
                }
                port_arg = (int)v;
                have_port = 1;
                break;
            }
            case 'b': {
                char *end = NULL;
                unsigned long v = strtoul(optarg, &end, 10);
                if (!end || *end != '\0' || v < 48 || v > UINT32_MAX) {
                    logmsg("cdsm-agent: budget invalide: %s", optarg);
                    return 2;
                }
                budget = (uint32_t)v;
                budget_set = 1;
                break;
            }
            case 'h':
                usage();
                return 0;
            default:
                return 2;
        }
    }
    if (!socket_path) socket_path = getenv("CBASH_SOCKET");
    if (!group_name) group_name = getenv("CBASH_GROUP");
    if (!token_arg) token_arg = getenv("CBASH_TOKEN");
    if (!cidr_arg) cidr_arg = getenv("CBASH_CIDR");
    if (!have_port) {
        const char *pe = getenv("CBASH_PORT");
        if (pe && *pe) {
            char *end = NULL;
            long v = strtol(pe, &end, 10);
            if (!end || *end != '\0' || v < 1 || v > 65533) {
                logmsg("cdsm-agent: CBASH_PORT invalide: %s", pe);
                return 2;
            }
            port_arg = (int)v;
            have_port = 1;
        }
    }
    if (!budget_set) {
        const char *be = getenv("CBASH_BUDGET");
        if (be && *be) {
            char *end = NULL;
            unsigned long v = strtoul(be, &end, 10);
            if (!end || *end != '\0' || v < 48 || v > UINT32_MAX) {
                logmsg("cdsm-agent: CBASH_BUDGET invalide: %s", be);
                return 2;
            }
            budget = (uint32_t)v;
        }
    }
    unsigned gc_interval = env_uint("CBASH_GC_INTERVAL_S", 60u, 86400u);
    uint64_t gc_ttl = (uint64_t)env_uint("CBASH_TOMBSTONE_TTL_S", 604800u, UINT32_MAX);
    time_t next_gc = time(NULL) + (time_t)gc_interval;

    int inherited_fd = systemd_listen_fd();
    if (!socket_path && inherited_fd < 0) {
        logmsg("cdsm-agent: --socket PATH est obligatoire (ou socket systemd active)");
        return 2;
    }
    int want_transport = (token_arg != NULL) || (cidr_arg != NULL) || have_port;
    if (want_transport && (!token_arg || !cidr_arg || !have_port)) {
        logmsg("cdsm-agent: --token, --cidr et --port doivent etre fournis ensemble");
        return 2;
    }
    if (budget > UINT32_MAX - 4) {
        logmsg("cdsm-agent: budget trop grand");
        return 2;
    }

    agent_state_t st;
    memset(&st, 0, sizeof(st));
    if (pthread_mutex_init(&st.lock, NULL) != 0) {
        logmsg("cdsm-agent: pthread_mutex_init impossible");
        return 1;
    }
    if (pthread_mutex_init(&st.subs_lock, NULL) != 0) {
        logmsg("cdsm-agent: pthread_mutex_init subs impossible");
        pthread_mutex_destroy(&st.lock);
        return 1;
    }
    st.vars = cbash_vars_new(budget);
    if (!st.vars) {
        logmsg("cdsm-agent: creation de la table impossible (budget %u)", budget);
        pthread_mutex_destroy(&st.lock);
        return 1;
    }
    uint8_t origin[CBASH_ORIGIN_SIZE];
    if (random_origin(origin) != 0 ||
        cbash_vars_set_origin(st.vars, origin) != CBASH_VARS_OK) {
        logmsg("cdsm-agent: origine aleatoire indisponible");
        cbash_vars_free(st.vars);
        pthread_mutex_destroy(&st.lock);
        return 1;
    }

    if (want_transport) {
        size_t shm_size = (size_t)budget + 4;
        st.inst = cdsm_init(token_arg, cidr_arg, port_arg, shm_size);
        if (!st.inst) {
            logmsg("cdsm-agent: cdsm_init a echoue (token/cidr/port/shm_size)");
            cbash_vars_free(st.vars);
            pthread_mutex_destroy(&st.lock);
            return 1;
        }
        if (cdsm_set_merge_fn(st.inst, agent_merge_cb, &st) != 0) {
            logmsg("cdsm-agent: installation du hook de merge impossible");
            cdsm_cleanup(st.inst);
            cbash_vars_free(st.vars);
            pthread_mutex_destroy(&st.lock);
            return 1;
        }
        /* État éventuellement reçu pendant cdsm_init (avant installation du
           hook) : le relire sous verrou et le fusionner dans la table. */
        if (cdsm_shm_lock(st.inst) == 0) {
            pthread_mutex_lock(&st.lock);
            const unsigned char *seg = st.inst->shm_ptr;
            size_t cap = st.inst->shm_size;
            if (cap >= 4) {
                uint32_t wlen = cbr_get_le32(seg);
                if (wlen > 0 && (size_t)wlen <= cap - 4) {
                    int mrc = cbash_vars_merge(st.vars, seg + 4, wlen);
                    if (mrc != CBASH_VARS_OK)
                        logmsg("cdsm-agent: contenu SHM initial ignore: %s",
                               cbash_vars_strerror(mrc));
                }
            }
            (void)sync_shm_locked(&st);
            pthread_mutex_unlock(&st.lock);
            cdsm_shm_unlock(st.inst);
        } else {
            logmsg("cdsm-agent: verrou SHM indisponible au demarrage");
        }

        /* M2 : barrière de synchronisation initiale. Après un redémarrage,
           la table repart vide (max_seen=0) ; une écriture RPC immédiate
           recevrait des versions 1 et perdrait au merge face aux versions
           déjà présentes dans le cluster. On attend le premier snapshot si
           des pairs existent, avec un timeout borné (un cluster vide ou un
           pair injoignable ne doit pas bloquer le démarrage). */
        unsigned sync_ms = env_uint("CDSM_AGENT_SYNC_TIMEOUT_MS", 5000u, 60000u);
        uint64_t deadline = mono_ms() + sync_ms;
        for (;;) {
            int initialized;
            pthread_mutex_lock(&st.inst->lock);
            initialized = st.inst->shm_initialized;
            pthread_mutex_unlock(&st.inst->lock);
            CDSM_GLOBALS_RDLOCK();
            int peers = cdsm_peer_count;
            CDSM_GLOBALS_RDUNLOCK();
            if (initialized || peers <= 1) break;
            if (mono_ms() >= deadline) {
                logmsg("cdsm-agent: aucun snapshot initial apres %u ms (pairs=%d) — "
                       "les ecritures locales immediates peuvent perdre au merge",
                       sync_ms, peers);
                break;
            }
            usleep(100000);
        }
    }

    int lfd;
    if (inherited_fd >= 0) {
        lfd = inherited_fd;
        logmsg("cdsm-agent: socket active par systemd (fd=%d)", lfd);
    } else {
        lfd = open_listener(socket_path, group_name);
    }
    if (lfd < 0) {
        if (st.inst) cdsm_cleanup(st.inst);
        cbash_vars_free(st.vars);
        pthread_mutex_destroy(&st.lock);
        return 1;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    (void)prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);

    logmsg("cdsm-agent: pret socket=%s group=%s budget=%u transport=%s gc_interval=%us tombe_ttl=%llus",
           socket_path ? socket_path : "(systemd)",
           group_name ? group_name : "(meme uid)", budget,
           want_transport ? "actif" : "inactif",
           gc_interval, (unsigned long long)gc_ttl);

    while (!stop_requested) {
        struct pollfd pfd = { .fd = lfd, .events = POLLIN, .revents = 0 };
        int pr = poll(&pfd, 1, 500);
        if (pr < 0) {
            if (errno == EINTR) continue;
            logmsg("cdsm-agent: poll: %s", strerror(errno));
            break;
        }
        if (pr == 0) {
            if (gc_interval > 0) {
                time_t now = time(NULL);
                if (now >= next_gc) {
                    agent_gc_run(&st, gc_ttl, (uint64_t)now);
                    next_gc = now + (time_t)gc_interval;
                }
            }
            continue;
        }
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
        uint16_t first_type = 0;
        uint32_t first_len = 0;
        if (peek_request_type(cfd, &first_type, &first_len) == 0 &&
            first_type == CBASH_RPC_SUBSCRIBE && first_len == 0) {
            if (agent_start_subscriber(&st, cfd) != 0) close(cfd);
        } else {
            handle_client(cfd, &st);
        }
        agent_reap_subscribers(&st);
        if (gc_interval > 0) {
            time_t now = time(NULL);
            if (now >= next_gc) {
                agent_gc_run(&st, gc_ttl, (uint64_t)now);
                next_gc = now + (time_t)gc_interval;
            }
        }
    }

    close(lfd);
    if (inherited_fd < 0 && socket_path) unlink(socket_path);
    if (st.inst) cdsm_cleanup(st.inst);
    agent_stop_subscribers(&st);
    cbash_vars_free(st.vars);
    pthread_mutex_destroy(&st.subs_lock);
    pthread_mutex_destroy(&st.lock);
    logmsg("cdsm-agent: arret");
    return 0;
}
