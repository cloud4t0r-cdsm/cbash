#define _POSIX_C_SOURCE 200809L
#include "cbash_vars.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>

/* Format filaire v3 :
 *   header 48 o : "CBV3" | u16 format | u16 flags | u32 budget |
 *                 u64 max_seen | u32 count | u64 reset_version |
 *                 reset_origin[16]
 *   entrée 40 o + name + value :
 *                 u8 name_len | u8 flags | u16 reserved | u32 value_len |
 *                 u64 version | origin[16] | u64 deleted_at | name | value
 * Tous les entiers sont little-endian. flags bit 0 = tombe (deleted_at > 0).
 */
#define CB_WIRE_MAGIC0 'C'
#define CB_WIRE_MAGIC1 'B'
#define CB_WIRE_MAGIC2 'V'
#define CB_WIRE_MAGIC3 '3'
#define CB_WIRE_FORMAT 3u
#define CB_HEADER_SIZE 48u
#define CB_ENTRY_FIXED 40u
#define CB_FLAG_DELETED 0x01u

typedef struct {
    char          *name;
    unsigned char *value;
    size_t         value_len;
    uint64_t       version;
    uint8_t        origin[CBASH_ORIGIN_SIZE];
    uint64_t       deleted_at;
    uint8_t        flags;
} entry_t;

struct cbash_vars {
    uint32_t  budget;
    uint64_t  max_seen;
    uint8_t   origin[CBASH_ORIGIN_SIZE];
    uint64_t  reset_version;
    uint8_t   reset_origin[CBASH_ORIGIN_SIZE];
    entry_t  *entries;
    size_t    count;
    size_t    cap;
};

static void put_le16(unsigned char *p, uint16_t v) {
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
}
static void put_le32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
    p[2] = (unsigned char)((v >> 16) & 0xFFu);
    p[3] = (unsigned char)((v >> 24) & 0xFFu);
}
static void put_le64(unsigned char *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (unsigned char)((v >> (8 * i)) & 0xFFu);
}
static uint16_t get_le16(const unsigned char *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t get_le32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t get_le64(const unsigned char *p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | (uint64_t)p[i];
    return v;
}

static int name_valid(const char *s, size_t len) {
    if (!s || len == 0 || len > CBASH_VAR_NAME_MAX) return 0;
    unsigned char c = (unsigned char)s[0];
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'))
        return 0;
    for (size_t i = 1; i < len; i++) {
        c = (unsigned char)s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_'))
            return 0;
    }
    return 1;
}

static int name_valid_str(const char *name) {
    return name ? name_valid(name, strlen(name)) : 0;
}

static void entry_clear(entry_t *e) {
    free(e->name);
    free(e->value);
    memset(e, 0, sizeof(*e));
}

static int entry_make(entry_t *e, const char *name, size_t name_len,
                      const void *value, size_t value_len,
                      uint64_t version, const uint8_t origin[CBASH_ORIGIN_SIZE],
                      uint64_t deleted_at, uint8_t flags) {
    memset(e, 0, sizeof(*e));
    e->name = malloc(name_len + 1);
    if (!e->name) return CBASH_VARS_ERR_NOMEM;
    memcpy(e->name, name, name_len);
    e->name[name_len] = '\0';
    if (value_len) {
        e->value = malloc(value_len);
        if (!e->value) { free(e->name); memset(e, 0, sizeof(*e)); return CBASH_VARS_ERR_NOMEM; }
        memcpy(e->value, value, value_len);
    }
    e->value_len = value_len;
    e->version = version;
    memcpy(e->origin, origin, CBASH_ORIGIN_SIZE);
    e->deleted_at = deleted_at;
    e->flags = flags;
    return CBASH_VARS_OK;
}

static int entry_copy(entry_t *dst, const entry_t *src) {
    return entry_make(dst, src->name, strlen(src->name),
                      src->value, src->value_len,
                      src->version, src->origin, src->deleted_at, src->flags);
}

static void entry_view(const entry_t *e, cbash_vars_entry_view_t *out) {
    out->name = e->name;
    out->value = e->value;
    out->value_len = e->value_len;
    out->version = e->version;
    memcpy(out->origin, e->origin, CBASH_ORIGIN_SIZE);
    out->deleted_at = e->deleted_at;
    out->deleted = (e->flags & CB_FLAG_DELETED) != 0;
}

static ssize_t find_index(const cbash_vars_t *v, const char *name) {
    for (size_t i = 0; i < v->count; i++) {
        if (strcmp(v->entries[i].name, name) == 0) return (ssize_t)i;
    }
    return -1;
}

static int reserve(cbash_vars_t *v, size_t need) {
    if (need <= v->cap) return CBASH_VARS_OK;
    size_t cap = v->cap ? v->cap : 8;
    while (cap < need) {
        if (cap > SIZE_MAX / 2) return CBASH_VARS_ERR_NOMEM;
        cap *= 2;
    }
    entry_t *n = realloc(v->entries, cap * sizeof(*n));
    if (!n) return CBASH_VARS_ERR_NOMEM;
    v->entries = n;
    v->cap = cap;
    return CBASH_VARS_OK;
}

static int wire_size(const cbash_vars_t *v, size_t *out) {
    uint64_t total = CB_HEADER_SIZE;
    for (size_t i = 0; i < v->count; i++) {
        total += CB_ENTRY_FIXED + strlen(v->entries[i].name) + v->entries[i].value_len;
        if (total > (uint64_t)SIZE_MAX) return CBASH_VARS_ERR_INVAL;
    }
    *out = (size_t)total;
    return CBASH_VARS_OK;
}

static int table_alloc(uint32_t budget, cbash_vars_t **out) {
    if (!out || budget < CB_HEADER_SIZE) return CBASH_VARS_ERR_INVAL;
    cbash_vars_t *v = calloc(1, sizeof(*v));
    if (!v) return CBASH_VARS_ERR_NOMEM;
    v->budget = budget;
    *out = v;
    return CBASH_VARS_OK;
}

cbash_vars_t *cbash_vars_new(uint32_t budget) {
    cbash_vars_t *v = NULL;
    if (table_alloc(budget, &v) != CBASH_VARS_OK) return NULL;
    return v;
}

void cbash_vars_free(cbash_vars_t *v) {
    if (!v) return;
    for (size_t i = 0; i < v->count; i++) entry_clear(&v->entries[i]);
    free(v->entries);
    free(v);
}

int cbash_vars_set_origin(cbash_vars_t *v, const uint8_t origin[CBASH_ORIGIN_SIZE]) {
    if (!v || !origin) return CBASH_VARS_ERR_INVAL;
    memcpy(v->origin, origin, CBASH_ORIGIN_SIZE);
    return CBASH_VARS_OK;
}

static int local_write(cbash_vars_t *v, const char *name,
                       const void *value, size_t value_len, int deleted,
                       uint64_t deleted_at, uint64_t *out_version) {
    if (!v || !name_valid_str(name)) return CBASH_VARS_ERR_INVAL;
    if (!deleted && value_len > CBASH_VAR_VALUE_MAX) return CBASH_VARS_ERR_INVAL;
    if (!deleted && value_len > 0 && !value) return CBASH_VARS_ERR_INVAL;
    if (deleted && deleted_at == 0) return CBASH_VARS_ERR_INVAL;
    if (v->max_seen == UINT64_MAX) return CBASH_VARS_ERR_INVAL;

    uint64_t version = v->max_seen + 1;
    entry_t ne;
    int rc = entry_make(&ne, name, strlen(name),
                        deleted ? NULL : value, deleted ? 0 : value_len,
                        version, v->origin, deleted ? deleted_at : 0,
                        deleted ? CB_FLAG_DELETED : 0);
    if (rc != CBASH_VARS_OK) return rc;

    ssize_t idx = find_index(v, name);
    entry_t old;
    int had_old = (idx >= 0);
    if (had_old) {
        old = v->entries[idx];
        v->entries[idx] = ne;
    } else {
        rc = reserve(v, v->count + 1);
        if (rc != CBASH_VARS_OK) { entry_clear(&ne); return rc; }
        v->entries[v->count++] = ne;
    }

    size_t sz;
    rc = wire_size(v, &sz);
    if (rc != CBASH_VARS_OK || sz > v->budget) {
        if (had_old) {
            v->entries[idx] = old;
        } else {
            v->count--;
        }
        entry_clear(&ne);
        return (rc != CBASH_VARS_OK) ? rc : CBASH_VARS_ERR_BUDGET;
    }

    if (had_old) entry_clear(&old);
    v->max_seen = version;
    if (out_version) *out_version = version;
    return CBASH_VARS_OK;
}

int cbash_vars_set(cbash_vars_t *v, const char *name,
                   const void *value, size_t value_len, uint64_t *out_version) {
    return local_write(v, name, value, value_len, 0, 0, out_version);
}

int cbash_vars_del_at(cbash_vars_t *v, const char *name, uint64_t deleted_at,
                      uint64_t *out_version) {
    return local_write(v, name, NULL, 0, 1, deleted_at, out_version);
}

int cbash_vars_del(cbash_vars_t *v, const char *name, uint64_t *out_version) {
    return cbash_vars_del_at(v, name, (uint64_t)time(NULL), out_version);
}

int cbash_vars_gc(cbash_vars_t *v, uint64_t now, uint64_t ttl, size_t *out_purged) {
    if (!v) return CBASH_VARS_ERR_INVAL;
    size_t purged = 0;
    size_t i = 0;
    while (i < v->count) {
        entry_t *e = &v->entries[i];
        if ((e->flags & CB_FLAG_DELETED) && e->deleted_at <= now &&
            (now - e->deleted_at) >= ttl) {
            entry_clear(e);
            v->entries[i] = v->entries[v->count - 1];
            memset(&v->entries[v->count - 1], 0, sizeof(entry_t));
            v->count--;
            purged++;
        } else {
            i++;
        }
    }
    if (out_purged) *out_purged = purged;
    return CBASH_VARS_OK;
}

int cbash_vars_reset(cbash_vars_t *v, uint64_t *out_version) {
    if (!v) return CBASH_VARS_ERR_INVAL;
    if (v->max_seen == UINT64_MAX) return CBASH_VARS_ERR_INVAL;
    for (size_t i = 0; i < v->count; i++) entry_clear(&v->entries[i]);
    v->count = 0;
    v->reset_version = v->max_seen + 1;
    memcpy(v->reset_origin, v->origin, CBASH_ORIGIN_SIZE);
    v->max_seen = v->reset_version;
    if (out_version) *out_version = v->reset_version;
    return CBASH_VARS_OK;
}

uint64_t cbash_vars_reset_version(const cbash_vars_t *v) {
    return v ? v->reset_version : 0;
}

int cbash_vars_get(const cbash_vars_t *v, const char *name,
                   cbash_vars_entry_view_t *out) {
    if (!v || !name || !out) return CBASH_VARS_ERR_INVAL;
    ssize_t idx = find_index(v, name);
    if (idx < 0) return CBASH_VARS_ERR_NOTFOUND;
    entry_view(&v->entries[idx], out);
    return CBASH_VARS_OK;
}

size_t cbash_vars_count(const cbash_vars_t *v) {
    return v ? v->count : 0;
}

int cbash_vars_at(const cbash_vars_t *v, size_t index,
                  cbash_vars_entry_view_t *out) {
    if (!v || !out || index >= v->count) return CBASH_VARS_ERR_INVAL;
    entry_view(&v->entries[index], out);
    return CBASH_VARS_OK;
}

uint64_t cbash_vars_max_seen(const cbash_vars_t *v) {
    return v ? v->max_seen : 0;
}

uint32_t cbash_vars_budget(const cbash_vars_t *v) {
    return v ? v->budget : 0;
}

static int entry_name_cmp(const void *a, const void *b) {
    const entry_t *const *ea = a;
    const entry_t *const *eb = b;
    return strcmp((*ea)->name, (*eb)->name);
}

int cbash_vars_serialize(const cbash_vars_t *v, unsigned char **out, size_t *out_len) {
    if (!v || !out || !out_len) return CBASH_VARS_ERR_INVAL;
    *out = NULL;
    *out_len = 0;

    size_t total;
    int rc = wire_size(v, &total);
    if (rc != CBASH_VARS_OK) return rc;
    if (total > v->budget) return CBASH_VARS_ERR_BUDGET;

    unsigned char *buf = malloc(total ? total : 1);
    if (!buf) return CBASH_VARS_ERR_NOMEM;

    entry_t const **order = NULL;
    if (v->count) {
        order = malloc(v->count * sizeof(*order));
        if (!order) { free(buf); return CBASH_VARS_ERR_NOMEM; }
        for (size_t i = 0; i < v->count; i++) order[i] = &v->entries[i];
        qsort(order, v->count, sizeof(*order), entry_name_cmp);
    }

    unsigned char *p = buf;
    buf[0] = CB_WIRE_MAGIC0; buf[1] = CB_WIRE_MAGIC1;
    buf[2] = CB_WIRE_MAGIC2; buf[3] = CB_WIRE_MAGIC3;
    put_le16(buf + 4, CB_WIRE_FORMAT);
    put_le16(buf + 6, 0);
    put_le32(buf + 8, v->budget);
    put_le64(buf + 12, v->max_seen);
    put_le32(buf + 20, (uint32_t)v->count);
    put_le64(buf + 24, v->reset_version);
    if (v->reset_version != 0)
        memcpy(buf + 32, v->reset_origin, CBASH_ORIGIN_SIZE);
    else
        memset(buf + 32, 0, CBASH_ORIGIN_SIZE);
    p = buf + CB_HEADER_SIZE;

    for (size_t i = 0; i < v->count; i++) {
        const entry_t *e = order[i];
        size_t nlen = strlen(e->name);
        p[0] = (unsigned char)nlen;
        p[1] = e->flags;
        put_le16(p + 2, 0);
        put_le32(p + 4, (uint32_t)e->value_len);
        put_le64(p + 8, e->version);
        memcpy(p + 16, e->origin, CBASH_ORIGIN_SIZE);
        put_le64(p + 32, e->deleted_at);
        p += CB_ENTRY_FIXED;
        memcpy(p, e->name, nlen);
        p += nlen;
        if (e->value_len) {
            memcpy(p, e->value, e->value_len);
            p += e->value_len;
        }
    }
    free(order);
    *out = buf;
    *out_len = total;
    return CBASH_VARS_OK;
}

int cbash_vars_deserialize(const unsigned char *buf, size_t len,
                           uint32_t expected_budget, cbash_vars_t **out) {
    if (!buf || !out || len < CB_HEADER_SIZE) return CBASH_VARS_ERR_FORMAT;
    *out = NULL;
    if (buf[0] != CB_WIRE_MAGIC0 || buf[1] != CB_WIRE_MAGIC1 ||
        buf[2] != CB_WIRE_MAGIC2 || buf[3] != CB_WIRE_MAGIC3)
        return CBASH_VARS_ERR_FORMAT;
    if (get_le16(buf + 4) != CB_WIRE_FORMAT || get_le16(buf + 6) != 0)
        return CBASH_VARS_ERR_FORMAT;
    uint32_t budget = get_le32(buf + 8);
    if (budget < CB_HEADER_SIZE || len > budget) return CBASH_VARS_ERR_FORMAT;
    if (budget != expected_budget) return CBASH_VARS_ERR_BUDGET_MISMATCH;
    uint64_t max_seen = get_le64(buf + 12);
    uint32_t count = get_le32(buf + 20);
    uint64_t reset_version = get_le64(buf + 24);
    const unsigned char *reset_origin = buf + 32;
    if (count > (len - CB_HEADER_SIZE) / CB_ENTRY_FIXED)
        return CBASH_VARS_ERR_FORMAT;
    if (reset_version > max_seen)
        return CBASH_VARS_ERR_FORMAT;
    if (reset_version == 0) {
        for (size_t i = 0; i < CBASH_ORIGIN_SIZE; i++)
            if (reset_origin[i] != 0) return CBASH_VARS_ERR_FORMAT;
    }

    cbash_vars_t *v = NULL;
    int rc = table_alloc(budget, &v);
    if (rc != CBASH_VARS_OK) return rc;
    v->max_seen = max_seen;
    v->reset_version = reset_version;
    if (reset_version != 0)
        memcpy(v->reset_origin, reset_origin, CBASH_ORIGIN_SIZE);

    size_t off = CB_HEADER_SIZE;
    for (uint32_t i = 0; i < count; i++) {
        if (off + CB_ENTRY_FIXED > len) { rc = CBASH_VARS_ERR_FORMAT; break; }
        const unsigned char *p = buf + off;
        size_t nlen = p[0];
        uint8_t flags = p[1];
        uint32_t vlen = get_le32(p + 4);
        uint64_t version = get_le64(p + 8);
        uint64_t deleted_at = get_le64(p + 32);
        off += CB_ENTRY_FIXED;
        if (flags & ~CB_FLAG_DELETED) { rc = CBASH_VARS_ERR_FORMAT; break; }
        if ((flags & CB_FLAG_DELETED) && (vlen != 0 || deleted_at == 0)) {
            rc = CBASH_VARS_ERR_FORMAT; break;
        }
        if (!(flags & CB_FLAG_DELETED) && deleted_at != 0) {
            rc = CBASH_VARS_ERR_FORMAT; break;
        }
        if (nlen == 0 || nlen > CBASH_VAR_NAME_MAX || vlen > CBASH_VAR_VALUE_MAX) {
            rc = CBASH_VARS_ERR_FORMAT; break;
        }
        if (version == 0 || version > max_seen ||
            (reset_version != 0 && version <= reset_version)) {
            rc = CBASH_VARS_ERR_FORMAT; break;
        }
        if (off + nlen > len || off + nlen + vlen > len) {
            rc = CBASH_VARS_ERR_FORMAT; break;
        }
        const char *name = (const char *)(buf + off);
        if (!name_valid(name, nlen)) { rc = CBASH_VARS_ERR_FORMAT; break; }
        char namebuf[CBASH_VAR_NAME_MAX + 1];
        memcpy(namebuf, name, nlen);
        namebuf[nlen] = '\0';
        if (find_index(v, namebuf) >= 0) { rc = CBASH_VARS_ERR_FORMAT; break; }
        const void *value = vlen ? (const void *)(buf + off + nlen) : NULL;
        if (reserve(v, v->count + 1) != CBASH_VARS_OK) { rc = CBASH_VARS_ERR_NOMEM; break; }
        rc = entry_make(&v->entries[v->count], namebuf, nlen,
                        value, vlen, version, p + 16, deleted_at, flags);
        if (rc != CBASH_VARS_OK) break;
        v->count++;
        off += nlen + vlen;
    }
    if (rc == CBASH_VARS_OK && off != len) rc = CBASH_VARS_ERR_FORMAT;
    if (rc != CBASH_VARS_OK) { cbash_vars_free(v); return rc; }
    *out = v;
    return CBASH_VARS_OK;
}

static int entry_order_cmp(const entry_t *a, const entry_t *b) {
    if (a->version != b->version)
        return (a->version < b->version) ? -1 : 1;
    return memcmp(a->origin, b->origin, CBASH_ORIGIN_SIZE);
}

static int entry_same_content(const entry_t *a, const entry_t *b) {
    return a->flags == b->flags && a->value_len == b->value_len &&
           a->deleted_at == b->deleted_at &&
           (a->value_len == 0 || memcmp(a->value, b->value, a->value_len) == 0);
}

static int table_clone(const cbash_vars_t *src, cbash_vars_t **out) {
    cbash_vars_t *v = NULL;
    int rc = table_alloc(src->budget, &v);
    if (rc != CBASH_VARS_OK) return rc;
    v->max_seen = src->max_seen;
    memcpy(v->origin, src->origin, CBASH_ORIGIN_SIZE);
    v->reset_version = src->reset_version;
    memcpy(v->reset_origin, src->reset_origin, CBASH_ORIGIN_SIZE);
    rc = reserve(v, src->count);
    if (rc != CBASH_VARS_OK) { cbash_vars_free(v); return rc; }
    for (size_t i = 0; i < src->count; i++) {
        rc = entry_copy(&v->entries[v->count], &src->entries[i]);
        if (rc != CBASH_VARS_OK) { cbash_vars_free(v); return rc; }
        v->count++;
    }
    *out = v;
    return CBASH_VARS_OK;
}

static int reset_cmp(uint64_t av, const uint8_t ao[CBASH_ORIGIN_SIZE],
                     uint64_t bv, const uint8_t bo[CBASH_ORIGIN_SIZE]) {
    if (av != bv) return (av < bv) ? -1 : 1;
    if (av == 0) return 0;
    return memcmp(ao, bo, CBASH_ORIGIN_SIZE);
}

int cbash_vars_merge_ex(cbash_vars_t *local, const unsigned char *buf, size_t len,
                        int *changed) {
    if (changed) *changed = 0;
    if (!local || !buf) return CBASH_VARS_ERR_INVAL;
    cbash_vars_t *remote = NULL;
    int rc = cbash_vars_deserialize(buf, len, local->budget, &remote);
    if (rc != CBASH_VARS_OK) return rc;

    int rcmp = reset_cmp(remote->reset_version, remote->reset_origin,
                         local->reset_version, local->reset_origin);
    if (rcmp > 0 || rcmp < 0) {
        /* Le marqueur de reset gagnant remplace la table perdante : les
           entrées de l'autre côté (écrites avant/contre le reset) sont
           ignorées. On conserve l'origine d'écriture locale et on avance
           max_seen au maximum des deux pour garder l'horloge Lamport
           strictement croissante. */
        cbash_vars_t *tmp = NULL;
        if (rcmp > 0) {
            rc = table_clone(remote, &tmp);
            if (rc != CBASH_VARS_OK) { cbash_vars_free(remote); return rc; }
            memcpy(tmp->origin, local->origin, CBASH_ORIGIN_SIZE);
            if (local->max_seen > tmp->max_seen) tmp->max_seen = local->max_seen;
        } else {
            rc = table_clone(local, &tmp);
            if (rc != CBASH_VARS_OK) { cbash_vars_free(remote); return rc; }
            if (remote->max_seen > tmp->max_seen) tmp->max_seen = remote->max_seen;
        }
        cbash_vars_t old = *local;
        *local = *tmp;
        *tmp = old;
        cbash_vars_free(tmp);
        cbash_vars_free(remote);
        if (changed) *changed = 1;
        return CBASH_VARS_OK;
    }

    cbash_vars_t *tmp = NULL;
    rc = table_clone(local, &tmp);
    if (rc != CBASH_VARS_OK) { cbash_vars_free(remote); return rc; }
    int did_change = 0;
    if (remote->max_seen > tmp->max_seen) {
        tmp->max_seen = remote->max_seen;
        did_change = 1;
    }

    for (size_t i = 0; i < remote->count; i++) {
        const entry_t *re = &remote->entries[i];
        ssize_t idx = find_index(tmp, re->name);
        if (idx < 0) {
            rc = reserve(tmp, tmp->count + 1);
            if (rc != CBASH_VARS_OK) break;
            rc = entry_copy(&tmp->entries[tmp->count], re);
            if (rc != CBASH_VARS_OK) break;
            tmp->count++;
            did_change = 1;
            continue;
        }
        entry_t *le = &tmp->entries[idx];
        int ord = entry_order_cmp(re, le);
        if (ord > 0) {
            entry_t ne;
            rc = entry_copy(&ne, re);
            if (rc != CBASH_VARS_OK) break;
            entry_clear(le);
            *le = ne;
            did_change = 1;
        } else if (ord == 0 && !entry_same_content(re, le)) {
            rc = CBASH_VARS_ERR_CONFLICT;
            break;
        }
    }

    if (rc == CBASH_VARS_OK) {
        size_t sz;
        rc = wire_size(tmp, &sz);
        if (rc == CBASH_VARS_OK && sz > tmp->budget) rc = CBASH_VARS_ERR_BUDGET;
    }
    if (rc != CBASH_VARS_OK) {
        cbash_vars_free(tmp);
        cbash_vars_free(remote);
        return rc;
    }

    cbash_vars_t old = *local;
    *local = *tmp;
    *tmp = old;
    cbash_vars_free(tmp);
    cbash_vars_free(remote);
    if (changed) *changed = did_change;
    return CBASH_VARS_OK;
}

int cbash_vars_merge(cbash_vars_t *local, const unsigned char *buf, size_t len) {
    return cbash_vars_merge_ex(local, buf, len, NULL);
}

const char *cbash_vars_strerror(int err) {
    switch (err) {
        case CBASH_VARS_OK: return "succes";
        case CBASH_VARS_ERR_INVAL: return "argument invalide";
        case CBASH_VARS_ERR_NOMEM: return "memoire insuffisante";
        case CBASH_VARS_ERR_BUDGET: return "budget de serialisation depasse";
        case CBASH_VARS_ERR_FORMAT: return "format de table invalide";
        case CBASH_VARS_ERR_BUDGET_MISMATCH: return "budget different du cluster";
        case CBASH_VARS_ERR_CONFLICT: return "conflit LWW incoherent";
        case CBASH_VARS_ERR_NOTFOUND: return "variable introuvable";
        default: return "erreur inconnue";
    }
}
