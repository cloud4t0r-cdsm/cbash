/* test_vars — oracles M0 de libvars (table TLV + merge LWW). */
#include "cbash_vars.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int fails = 0;
static int checks = 0;

static void ck(int cond, const char *label) {
    checks++;
    if (!cond) { printf("FAIL: %s\n", label); fails++; }
}

static void set_origin(cbash_vars_t *v, unsigned char b) {
    uint8_t o[CBASH_ORIGIN_SIZE];
    memset(o, b, sizeof(o));
    ck(cbash_vars_set_origin(v, o) == CBASH_VARS_OK, "set_origin");
}

static void wire(const cbash_vars_t *v, unsigned char **buf, size_t *len) {
    *buf = NULL; *len = 0;
    ck(cbash_vars_serialize(v, buf, len) == CBASH_VARS_OK, "serialize");
}

static void expect_value(const cbash_vars_t *v, const char *name,
                         const void *want, size_t want_len, int want_deleted) {
    cbash_vars_entry_view_t e;
    int rc = cbash_vars_get(v, name, &e);
    if (rc != CBASH_VARS_OK) { printf("FAIL: get %s rc=%d\n", name, rc); fails++; return; }
    checks++;
    if (e.deleted != want_deleted || e.value_len != want_len ||
        (want_len && memcmp(e.value, want, want_len) != 0)) {
        printf("FAIL: valeur de %s (deleted=%d len=%zu attendu deleted=%d len=%zu)\n",
               name, e.deleted, e.value_len, want_deleted, want_len);
        fails++;
    }
}

static void test_basics(void) {
    cbash_vars_t *v = cbash_vars_new(4096);
    ck(v != NULL, "new");
    set_origin(v, 0x11);
    uint64_t ver = 0;
    ck(cbash_vars_set(v, "A", "one", 3, &ver) == CBASH_VARS_OK && ver == 1, "set A v1");
    expect_value(v, "A", "one", 3, 0);
    ck(cbash_vars_max_seen(v) == 1, "max_seen=1");
    ck(cbash_vars_set(v, "B", "two", 3, &ver) == CBASH_VARS_OK && ver == 2, "set B v2");
    ck(cbash_vars_del(v, "A", &ver) == CBASH_VARS_OK && ver == 3, "del A v3");
    expect_value(v, "A", NULL, 0, 1);
    ck(cbash_vars_count(v) == 2, "count=2 tombes comprises");
    cbash_vars_entry_view_t e;
    ck(cbash_vars_get(v, "absent", &e) == CBASH_VARS_ERR_NOTFOUND, "get absent");

    ck(cbash_vars_set(v, "", "x", 1, NULL) == CBASH_VARS_ERR_INVAL, "nom vide");
    ck(cbash_vars_set(v, "1abc", "x", 1, NULL) == CBASH_VARS_ERR_INVAL, "nom chiffre");
    ck(cbash_vars_set(v, "a-b", "x", 1, NULL) == CBASH_VARS_ERR_INVAL, "nom tiret");
    char longname[CBASH_VAR_NAME_MAX + 2];
    memset(longname, 'a', sizeof(longname) - 1);
    longname[sizeof(longname) - 1] = '\0';
    ck(cbash_vars_set(v, longname, "x", 1, NULL) == CBASH_VARS_ERR_INVAL, "nom trop long");

    unsigned char big[CBASH_VAR_VALUE_MAX + 1];
    memset(big, 0x5a, sizeof(big));
    ck(cbash_vars_set(v, "BIG", big, sizeof(big), NULL) == CBASH_VARS_ERR_INVAL,
       "valeur trop grande");
    cbash_vars_free(v);
}

static void test_roundtrip(void) {
    cbash_vars_t *v = cbash_vars_new(4096);
    set_origin(v, 0x22);
    static const unsigned char bin[] = { 0x00, 0x01, 0x00, 0xfe, 0xff };
    ck(cbash_vars_set(v, "BIN", bin, sizeof(bin), NULL) == CBASH_VARS_OK, "set bin");
    ck(cbash_vars_set(v, "TXT", "hello", 5, NULL) == CBASH_VARS_OK, "set txt");
    ck(cbash_vars_del(v, "GONE", NULL) == CBASH_VARS_OK, "del gone");

    unsigned char *b1; size_t l1;
    wire(v, &b1, &l1);
    cbash_vars_t *r = NULL;
    ck(cbash_vars_deserialize(b1, l1, cbash_vars_budget(v), &r) == CBASH_VARS_OK,
       "deserialize");
    expect_value(r, "BIN", bin, sizeof(bin), 0);
    expect_value(r, "TXT", "hello", 5, 0);
    expect_value(r, "GONE", NULL, 0, 1);
    ck(cbash_vars_max_seen(r) == cbash_vars_max_seen(v), "max_seen roundtrip");

    unsigned char *b2; size_t l2;
    wire(r, &b2, &l2);
    ck(l1 == l2 && memcmp(b1, b2, l1) == 0, "wire stable apres roundtrip");
    cbash_vars_free(r);
    r = NULL;
    ck(cbash_vars_deserialize(b1, l1, cbash_vars_budget(v) + 1, &r) ==
       CBASH_VARS_ERR_BUDGET_MISMATCH, "budget mismatch deserialize");

    free(b1); free(b2); cbash_vars_free(r); cbash_vars_free(v);
}

static void test_budget(void) {
    /* 48 (header v3) + 40 (entrée) + 1 (nom "A") + 3 = 92. */
    cbash_vars_t *v = cbash_vars_new(92);
    set_origin(v, 0x33);
    ck(cbash_vars_set(v, "A", "abc", 3, NULL) == CBASH_VARS_OK, "budget exact");
    unsigned char *b; size_t l;
    wire(v, &b, &l);
    ck(l == 92, "taille wire exacte");
    free(b);
    ck(cbash_vars_set(v, "B", "x", 1, NULL) == CBASH_VARS_ERR_BUDGET, "budget depasse");
    ck(cbash_vars_count(v) == 1, "table inchangee apres ENOSPC");
    expect_value(v, "A", "abc", 3, 0);

    /* Remplacement qui déborde : rollback de l'ancienne valeur. */
    ck(cbash_vars_set(v, "A", "abcdefgh", 8, NULL) == CBASH_VARS_ERR_BUDGET,
       "remplacement ENOSPC");
    expect_value(v, "A", "abc", 3, 0);
    cbash_vars_free(v);
}

static void merge_wire(cbash_vars_t *dst, const cbash_vars_t *src, uint32_t budget) {
    (void)budget;
    unsigned char *b; size_t l;
    wire(src, &b, &l);
    int rc = cbash_vars_merge(dst, b, l);
    if (rc != CBASH_VARS_OK) {
        printf("FAIL: merge rc=%d (%s)\n", rc, cbash_vars_strerror(rc));
        fails++;
    }
    free(b);
}

static void test_concurrent_keys(void) {
    cbash_vars_t *a = cbash_vars_new(4096);
    cbash_vars_t *b = cbash_vars_new(4096);
    set_origin(a, 0x22);
    set_origin(b, 0x11);
    ck(cbash_vars_set(a, "X", "left", 4, NULL) == CBASH_VARS_OK, "A set X");
    ck(cbash_vars_set(b, "Y", "right", 5, NULL) == CBASH_VARS_OK, "B set Y");
    merge_wire(a, b, 4096);
    merge_wire(b, a, 4096);
    expect_value(a, "X", "left", 4, 0);
    expect_value(a, "Y", "right", 5, 0);
    unsigned char *ba; size_t la; unsigned char *bb; size_t lb;
    wire(a, &ba, &la); wire(b, &bb, &lb);
    ck(la == lb && memcmp(ba, bb, la) == 0, "convergence cles differentes");
    free(ba); free(bb);
    cbash_vars_free(a); cbash_vars_free(b);
}

static void test_same_key_lww(void) {
    cbash_vars_t *a = cbash_vars_new(4096);
    cbash_vars_t *b = cbash_vars_new(4096);
    set_origin(a, 0x22);
    set_origin(b, 0x11);
    ck(cbash_vars_set(a, "X", "A", 1, NULL) == CBASH_VARS_OK, "A set X");
    ck(cbash_vars_set(b, "X", "B", 1, NULL) == CBASH_VARS_OK, "B set X");
    merge_wire(a, b, 4096);
    merge_wire(b, a, 4096);
    expect_value(a, "X", "A", 1, 0);   /* origine 0x22 > 0x11 */
    expect_value(b, "X", "A", 1, 0);

    /* Écriture postérieure : version 2 gagne. */
    ck(cbash_vars_set(b, "X", "B2", 2, NULL) == CBASH_VARS_OK, "B set X v2");
    merge_wire(a, b, 4096);
    expect_value(a, "X", "B2", 2, 0);

    /* Tombstone puis résurrection. */
    ck(cbash_vars_del(a, "X", NULL) == CBASH_VARS_OK, "A del X v3");
    merge_wire(b, a, 4096);
    expect_value(b, "X", NULL, 0, 1);
    ck(cbash_vars_set(b, "X", "again", 5, NULL) == CBASH_VARS_OK, "B set X v4");
    merge_wire(a, b, 4096);
    expect_value(a, "X", "again", 5, 0);

    cbash_vars_free(a); cbash_vars_free(b);
}

static int perm_next(int *p, int n) {
    int i = n - 2;
    while (i >= 0 && p[i] > p[i + 1]) i--;
    if (i < 0) return 0;
    int j = n - 1;
    while (p[j] < p[i]) j--;
    int t = p[i]; p[i] = p[j]; p[j] = t;
    for (int l = i + 1, r = n - 1; l < r; l++, r--) {
        t = p[l]; p[l] = p[r]; p[r] = t;
    }
    return 1;
}

static void test_order_independence(void) {
    enum { N = 4, BUDGET = 4096 };
    cbash_vars_t *src[N];
    unsigned char *snap[N]; size_t slen[N];
    const char *names[N] = { "K0", "K1", "K2", "K3" };
    const char *vals[N]  = { "v0", "v1", "v2", "v3" };
    for (int i = 0; i < N; i++) {
        src[i] = cbash_vars_new(BUDGET);
        set_origin(src[i], (unsigned char)(0x10 + i));
        ck(cbash_vars_set(src[i], names[i], vals[i], strlen(vals[i]), NULL) ==
           CBASH_VARS_OK, "ordre: set source");
        wire(src[i], &snap[i], &slen[i]);
    }

    unsigned char *ref = NULL; size_t reflen = 0;
    int p[N] = { 0, 1, 2, 3 };
    int permcount = 0;
    do {
        cbash_vars_t *dst = cbash_vars_new(BUDGET);
        for (int i = 0; i < N; i++) {
            int rc = cbash_vars_merge(dst, snap[p[i]], slen[p[i]]);
            if (rc != CBASH_VARS_OK) {
                printf("FAIL: merge ordre %d rc=%d\n", p[i], rc); fails++; break;
            }
        }
        for (int i = 0; i < N; i++) expect_value(dst, names[i], vals[i], strlen(vals[i]), 0);
        unsigned char *w; size_t wl; wire(dst, &w, &wl);
        if (!ref) { ref = w; reflen = wl; }
        else { ck(wl == reflen && memcmp(w, ref, wl) == 0, "ordre: wire identique"); free(w); }
        /* idempotence du dernier merge */
        for (int i = 0; i < N; i++)
            ck(cbash_vars_merge(dst, snap[p[i]], slen[p[i]]) == CBASH_VARS_OK, "merge idempotent");
        cbash_vars_free(dst);
        permcount++;
    } while (perm_next(p, N));
    ck(permcount == 24, "24 permutations testees");
    free(ref);
    for (int i = 0; i < N; i++) { free(snap[i]); cbash_vars_free(src[i]); }
}

static void expect_format_error(cbash_vars_t *dst, unsigned char *buf, size_t len,
                                const char *label) {
    unsigned char *before; size_t beforelen;
    wire(dst, &before, &beforelen);
    int rc = cbash_vars_merge(dst, buf, len);
    ck(rc == CBASH_VARS_ERR_FORMAT, label);
    unsigned char *after; size_t afterlen;
    wire(dst, &after, &afterlen);
    ck(beforelen == afterlen && memcmp(before, after, beforelen) == 0,
       "merge invalide laisse la table inchangee");
    free(before); free(after);
}

static void test_malformed(void) {
    cbash_vars_t *v = cbash_vars_new(4096);
    cbash_vars_t *dst = cbash_vars_new(4096);
    set_origin(v, 0x44);
    ck(cbash_vars_set(v, "A", "a", 1, NULL) == CBASH_VARS_OK, "malformed: A");
    ck(cbash_vars_set(v, "B", "b", 1, NULL) == CBASH_VARS_OK, "malformed: B");
    unsigned char *buf; size_t len;
    wire(v, &buf, &len);

    unsigned char *tmp = malloc(len + 1);
    memcpy(tmp, buf, len);
    tmp[0] = 'X';
    expect_format_error(dst, tmp, len, "magic invalide");
    memcpy(tmp, buf, len);
    expect_format_error(dst, tmp, len - 1, "tronque");
    tmp[len] = 0;
    expect_format_error(dst, tmp, len + 1, "octet final en trop");

    /* count trop grand */
    memcpy(tmp, buf, len);
    tmp[20] = 0xff; tmp[21] = 0xff; tmp[22] = 0xff; tmp[23] = 0x7f;
    expect_format_error(dst, tmp, len, "count incoherent");

    /* reset_version > max_seen */
    memcpy(tmp, buf, len);
    tmp[24] = 0x03; /* max_seen vaut 2 */
    expect_format_error(dst, tmp, len, "reset_version > max_seen");

    /* reset_version nulle avec origine non nulle */
    memcpy(tmp, buf, len);
    tmp[32] = 0x01;
    expect_format_error(dst, tmp, len, "reset zero avec origine");

    /* version 0 sur la premiere entree */
    memcpy(tmp, buf, len);
    memset(tmp + 48 + 8, 0, 8);
    expect_format_error(dst, tmp, len, "version nulle");

    /* version > max_seen */
    memcpy(tmp, buf, len);
    tmp[48 + 8] = 0xff; /* max_seen vaut 2, entree 1 */
    expect_format_error(dst, tmp, len, "version > max_seen");

    /* duplicate name : la 2e entree est triee apres la 1re (A puis B) */
    memcpy(tmp, buf, len);
    size_t second_name = 48 + (40 + 1 + 1) + 40; /* header + 1re entree + fixed */
    tmp[second_name] = 'A';
    expect_format_error(dst, tmp, len, "nom duplique");

    /* tombe avec valeur */
    memcpy(tmp, buf, len);
    tmp[48 + 1] |= 0x01; /* flags de la 1re entree */
    expect_format_error(dst, tmp, len, "tombe avec valeur");

    /* entree vivante avec deleted_at non nul */
    memcpy(tmp, buf, len);
    tmp[48 + 32] = 0x01;
    expect_format_error(dst, tmp, len, "vivante avec deleted_at");

    free(tmp); free(buf);
    cbash_vars_free(v); cbash_vars_free(dst);
}

static void test_merge_budget_atomic(void) {
    /* Chaque table tient dans 110 o (90), mais l'union (132) non. */
    cbash_vars_t *a = cbash_vars_new(110);
    cbash_vars_t *b = cbash_vars_new(110);
    set_origin(a, 0x66);
    set_origin(b, 0x77);
    ck(cbash_vars_set(a, "A", "a", 1, NULL) == CBASH_VARS_OK, "merge budget: A");
    ck(cbash_vars_set(b, "B", "b", 1, NULL) == CBASH_VARS_OK, "merge budget: B");
    unsigned char *before; size_t beforelen;
    wire(a, &before, &beforelen);
    unsigned char *sb; size_t slb;
    wire(b, &sb, &slb);
    ck(cbash_vars_merge(a, sb, slb) == CBASH_VARS_ERR_BUDGET, "merge union > budget");
    unsigned char *after; size_t afterlen;
    wire(a, &after, &afterlen);
    ck(beforelen == afterlen && memcmp(before, after, beforelen) == 0,
       "merge budget: table locale inchangee");
    free(before); free(after); free(sb);
    cbash_vars_free(a); cbash_vars_free(b);
}

static void test_merge_budget_mismatch(void) {
    cbash_vars_t *v = cbash_vars_new(4096);
    cbash_vars_t *dst = cbash_vars_new(2048);
    set_origin(v, 0x55);
    ck(cbash_vars_set(v, "X", "1", 1, NULL) == CBASH_VARS_OK, "mismatch set");
    unsigned char *b; size_t l; wire(v, &b, &l);
    ck(cbash_vars_merge(dst, b, l) == CBASH_VARS_ERR_BUDGET_MISMATCH, "merge budget mismatch");
    ck(cbash_vars_count(dst) == 0, "dst inchangee");
    free(b);
    cbash_vars_free(v); cbash_vars_free(dst);
}

static void test_gc(void) {
    cbash_vars_t *v = cbash_vars_new(4096);
    set_origin(v, 0x55);
    ck(cbash_vars_set(v, "LIVE", "x", 1, NULL) == CBASH_VARS_OK, "gc: set LIVE");
    ck(cbash_vars_set(v, "B", "b", 1, NULL) == CBASH_VARS_OK, "gc: set B");
    ck(cbash_vars_set(v, "C", "c", 1, NULL) == CBASH_VARS_OK, "gc: set C");
    uint64_t ver = 0;
    ck(cbash_vars_del_at(v, "B", 1000, &ver) == CBASH_VARS_OK, "gc: del B at 1000");
    ck(cbash_vars_del_at(v, "C", 1500, &ver) == CBASH_VARS_OK, "gc: del C at 1500");
    ck(cbash_vars_del_at(v, "Z", 0, &ver) == CBASH_VARS_ERR_INVAL,
       "gc: tombe timestamp 0 refusee");
    size_t purged = 99;
    ck(cbash_vars_gc(v, 1999, 1000, &purged) == CBASH_VARS_OK && purged == 0,
       "gc: tombe fraiche conservee");
    cbash_vars_entry_view_t e;
    ck(cbash_vars_get(v, "B", &e) == CBASH_VARS_OK && e.deleted &&
       e.deleted_at == 1000, "gc: deleted_at visible");
    ck(cbash_vars_gc(v, 2000, 1000, &purged) == CBASH_VARS_OK && purged == 1,
       "gc: tombe B purgee a l'echeance");
    ck(cbash_vars_get(v, "B", &e) == CBASH_VARS_ERR_NOTFOUND, "gc: B absente");
    ck(cbash_vars_gc(v, 2500, 1000, &purged) == CBASH_VARS_OK && purged == 1,
       "gc: tombe C purgee");
    expect_value(v, "LIVE", "x", 1, 0);
    ck(cbash_vars_get(v, "LIVE", &e) == CBASH_VARS_OK && e.deleted_at == 0,
       "gc: vivante conservee sans timestamp");
    ck(cbash_vars_count(v) == 1, "gc: seule la vivante reste");
    ck(cbash_vars_max_seen(v) == 5, "gc: max_seen inchange");
    unsigned char *b; size_t l;
    wire(v, &b, &l);
    cbash_vars_t *r = NULL;
    ck(cbash_vars_deserialize(b, l, 4096, &r) == CBASH_VARS_OK,
       "gc: wire valide apres purge");
    free(b);
    cbash_vars_free(r);
    cbash_vars_free(v);
}

static void test_reset(void) {
    cbash_vars_t *a = cbash_vars_new(4096);
    cbash_vars_t *b = cbash_vars_new(4096);
    set_origin(a, 0x22);
    set_origin(b, 0x11);
    ck(cbash_vars_set(a, "K", "oldA", 4, NULL) == CBASH_VARS_OK, "reset: A set K");
    ck(cbash_vars_set(b, "K", "oldB", 4, NULL) == CBASH_VARS_OK, "reset: B set K");
    ck(cbash_vars_del(b, "T", NULL) == CBASH_VARS_OK, "reset: B tombe T");
    uint64_t rv = 0;
    ck(cbash_vars_reset(a, &rv) == CBASH_VARS_OK && rv == 2, "reset: A reset v2");
    ck(cbash_vars_count(a) == 0 && cbash_vars_reset_version(a) == 2,
       "reset: table vide et marqueur v2");
    ck(cbash_vars_set(a, "AFTER", "ok", 2, NULL) == CBASH_VARS_OK, "reset: ecriture apres reset");
    cbash_vars_entry_view_t e;
    ck(cbash_vars_get(a, "K", &e) == CBASH_VARS_ERR_NOTFOUND, "reset: K efface");
    ck(cbash_vars_get(a, "T", &e) == CBASH_VARS_ERR_NOTFOUND, "reset: tombe T effacee");

    /* Le reset local gagne contre les anciennes entrees du pair. */
    merge_wire(a, b, 4096);
    expect_value(a, "AFTER", "ok", 2, 0);
    ck(cbash_vars_get(a, "K", &e) == CBASH_VARS_ERR_NOTFOUND,
       "reset: vieille valeur distante ignoree");
    ck(cbash_vars_get(a, "T", &e) == CBASH_VARS_ERR_NOTFOUND,
       "reset: vieille tombe distante ignoree");

    /* Le pair en retard adopte le reset et repart de la table gagnante. */
    merge_wire(b, a, 4096);
    expect_value(b, "AFTER", "ok", 2, 0);
    ck(cbash_vars_get(b, "K", &e) == CBASH_VARS_ERR_NOTFOUND,
       "reset: pair remplace sa table");
    ck(cbash_vars_get(b, "T", &e) == CBASH_VARS_ERR_NOTFOUND,
       "reset: pair perd sa tombe");
    ck(cbash_vars_reset_version(b) == 2, "reset: marqueur propage");
    cbash_vars_free(a); cbash_vars_free(b);

    /* Resets concurrents : (version, origine) departage de facon deterministe. */
    a = cbash_vars_new(4096);
    b = cbash_vars_new(4096);
    set_origin(a, 0x22);
    set_origin(b, 0x11);
    ck(cbash_vars_reset(a, &rv) == CBASH_VARS_OK && rv == 1, "reset concurrent: A");
    ck(cbash_vars_reset(b, &rv) == CBASH_VARS_OK && rv == 1, "reset concurrent: B");
    merge_wire(a, b, 4096);
    merge_wire(b, a, 4096);
    ck(cbash_vars_reset_version(a) == 1 && cbash_vars_reset_version(b) == 1,
       "reset concurrent: version identique");
    unsigned char *ba; size_t la; unsigned char *bb; size_t lb;
    wire(a, &ba, &la); wire(b, &bb, &lb);
    ck(la == lb && memcmp(ba, bb, la) == 0, "reset concurrent: convergence");
    free(ba); free(bb);
    cbash_vars_free(a); cbash_vars_free(b);
}

int main(void) {
    test_basics();
    test_roundtrip();
    test_budget();
    test_concurrent_keys();
    test_same_key_lww();
    test_order_independence();
    test_malformed();
    test_merge_budget_atomic();
    test_merge_budget_mismatch();
    test_gc();
    test_reset();
    if (fails) {
        printf("test_vars : %d FAIL / %d assertions\n", fails, checks);
        return 1;
    }
    printf("test_vars : PASS (%d assertions)\n", checks);
    return 0;
}
