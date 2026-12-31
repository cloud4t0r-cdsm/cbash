/* tests/test_client.c — tests unitaires du client RPC (libvars/client.c).
 *
 * Couvre sans agent :
 *  - cbash_rpc_connect : chemin NULL/trop long/inexistant, connexion réussie ;
 *  - chaque appel RPC (ping, set, del, get, list, status, reset, subscribe) :
 *    succès et décodage de la réponse, validation des arguments côté client,
 *    erreurs de statut renvoyées par le serveur ;
 *  - réponses malformées : magic/version/type erronés, longueur < 4 ou
 *    > MAX_PAYLOAD, corps trop court/long, fermeture sans réponse ou
 *    réponse partielle (erreur d'E/S).
 *
 * Le « serveur » est un socketpair AF_UNIX + un thread qui lit la requête et
 * renvoie une réponse scriptée : pas de fork, compatible gcov/ASan/TSan.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include "cbash_client.h"
#include "cbash_rpc.h"
#include "cbash_vars.h"

static int fails = 0;
static void ck(int cond, const char *label) {
    if (!cond) { printf("FAIL %s\n", label); fails++; }
}

/* --- faux serveur RPC ---------------------------------------------------- */
typedef struct {
    int fd;
    const unsigned char *resp;
    size_t resp_len;
    uint16_t req_type;
    uint32_t req_payload_len;
} srv_t;

static int read_all(int fd, void *buf, size_t len) {
    unsigned char *p = buf;
    size_t got = 0;
    while (got < len) {
        ssize_t r = read(fd, p + got, len - got);
        if (r == 0) return -1;
        if (r < 0) return -1;
        got += (size_t)r;
    }
    return 0;
}

static int write_all(int fd, const void *buf, size_t len) {
    const unsigned char *p = buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t w = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (w <= 0) return -1;
        sent += (size_t)w;
    }
    return 0;
}

static void *srv_thread(void *arg) {
    srv_t *s = arg;
    unsigned char hdr[12];
    if (read_all(s->fd, hdr, sizeof(hdr)) != 0) { close(s->fd); return NULL; }
    s->req_type = cbr_get_le16(hdr + 6);
    s->req_payload_len = cbr_get_le32(hdr + 8);
    unsigned char payload[4096];
    if (s->req_payload_len > 0 && s->req_payload_len <= sizeof(payload)) {
        if (read_all(s->fd, payload, s->req_payload_len) != 0) { close(s->fd); return NULL; }
    }
    if (s->resp_len > 0) (void)write_all(s->fd, s->resp, s->resp_len);
    close(s->fd);
    return NULL;
}

static unsigned char *mk_resp(uint16_t type, int32_t status, const void *body,
                              size_t blen, size_t *out_len) {
    size_t total = 4 + blen;
    unsigned char *p = malloc(12 + total);
    if (!p) { printf("FAIL malloc reponse\n"); exit(1); }
    cbr_put_le32(p, CBASH_RPC_MAGIC);
    cbr_put_le16(p + 4, CBASH_RPC_VERSION);
    cbr_put_le16(p + 6, type);
    cbr_put_le32(p + 8, (uint32_t)total);
    cbr_put_le32(p + 12, (uint32_t)status);
    if (blen) memcpy(p + 16, body, blen);
    *out_len = 12 + total;
    return p;
}

static int cfd = -1;
static srv_t srv;
static pthread_t sth;
static unsigned char *cur_resp = NULL;

static void begin_srv(unsigned char *resp, size_t rlen) {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        printf("FAIL socketpair\n"); exit(1);
    }
    cfd = sv[0];
    memset(&srv, 0, sizeof(srv));
    srv.fd = sv[1];
    srv.resp = resp;
    srv.resp_len = rlen;
    cur_resp = resp;
    if (pthread_create(&sth, NULL, srv_thread, &srv) != 0) {
        printf("FAIL pthread_create\n"); exit(1);
    }
}

static void end_srv(void) {
    pthread_join(sth, NULL);
    close(cfd);
    cfd = -1;
    free(cur_resp);
    cur_resp = NULL;
}

int main(void) {
    size_t rl = 0;
    unsigned char *r = NULL;
    int rc;

    /* ---- cbash_rpc_connect ---- */
    ck(cbash_rpc_connect(NULL) == CBASH_RPC_ERR_PROTO, "connect NULL");
    char longpath[256];
    memset(longpath, 'a', sizeof(longpath));
    longpath[sizeof(longpath) - 1] = '\0';
    ck(cbash_rpc_connect(longpath) == CBASH_RPC_ERR_PROTO, "connect chemin trop long");
    ck(cbash_rpc_connect("/tmp/cbash-test-client-inexistant.sock") == CBASH_RPC_ERR_IO,
       "connect chemin inexistant");

    const char *sockpath = "/tmp/cbash-test-client.sock";
    unlink(sockpath);
    int lfd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", sockpath);
    ck(lfd >= 0 && bind(lfd, (struct sockaddr *)&sun, sizeof(sun)) == 0 && listen(lfd, 4) == 0,
       "listener de test");
    int fd = cbash_rpc_connect(sockpath);
    ck(fd >= 0, "connect succes");
    int afd = (fd >= 0) ? accept(lfd, NULL, NULL) : -1;
    ck(afd >= 0, "accept succes");
    cbash_rpc_close(fd);
    cbash_rpc_close(-1);
    if (afd >= 0) close(afd);
    close(lfd);
    unlink(sockpath);

    /* ---- ping ---- */
    r = mk_resp(CBASH_RPC_PING, 0, NULL, 0, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_ping(cfd);
    end_srv();
    ck(rc == 0 && srv.req_type == CBASH_RPC_PING && srv.req_payload_len == 0, "ping succes");

    r = mk_resp(CBASH_RPC_PING, CBASH_VARS_ERR_INVAL, NULL, 0, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_ping(cfd);
    end_srv();
    ck(rc == CBASH_VARS_ERR_INVAL, "ping statut erreur");

    /* Réponses malformées. */
    r = mk_resp(CBASH_RPC_PING, 0, NULL, 0, &rl);
    cbr_put_le32(r, 0xDEADBEEFu);
    begin_srv(r, rl); rc = cbash_rpc_ping(cfd); end_srv();
    ck(rc == CBASH_RPC_ERR_PROTO, "reponse magic invalide");

    r = mk_resp(CBASH_RPC_PING, 0, NULL, 0, &rl);
    cbr_put_le16(r + 4, 99);
    begin_srv(r, rl); rc = cbash_rpc_ping(cfd); end_srv();
    ck(rc == CBASH_RPC_ERR_PROTO, "reponse version invalide");

    r = mk_resp(CBASH_RPC_PING, 0, NULL, 0, &rl);
    cbr_put_le16(r + 6, CBASH_RPC_SET);
    begin_srv(r, rl); rc = cbash_rpc_ping(cfd); end_srv();
    ck(rc == CBASH_RPC_ERR_PROTO, "reponse type incorrect");

    r = mk_resp(CBASH_RPC_PING, 0, NULL, 0, &rl);
    cbr_put_le32(r + 8, 2);
    begin_srv(r, rl); rc = cbash_rpc_ping(cfd); end_srv();
    ck(rc == CBASH_RPC_ERR_PROTO, "reponse total < 4");

    r = mk_resp(CBASH_RPC_PING, 0, NULL, 0, &rl);
    cbr_put_le32(r + 8, CBASH_RPC_MAX_PAYLOAD + 1u);
    begin_srv(r, rl); rc = cbash_rpc_ping(cfd); end_srv();
    ck(rc == CBASH_RPC_ERR_PROTO, "reponse total > MAX_PAYLOAD");

    begin_srv(NULL, 0);
    rc = cbash_rpc_ping(cfd);
    end_srv();
    ck(rc == CBASH_RPC_ERR_IO, "fermeture sans reponse");

    r = mk_resp(CBASH_RPC_PING, 0, NULL, 0, &rl);
    begin_srv(r, 5);
    rc = cbash_rpc_ping(cfd);
    end_srv();
    ck(rc == CBASH_RPC_ERR_IO, "reponse partielle");

    /* ---- set ---- */
    unsigned char body8[8];
    uint64_t ver = 0;
    cbr_put_le64(body8, 0x1122334455667788ULL);
    r = mk_resp(CBASH_RPC_SET, 0, body8, 8, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_set(cfd, "FOO", "bar", 3, &ver);
    end_srv();
    ck(rc == 0 && ver == 0x1122334455667788ULL, "set succes + version");
    ck(srv.req_type == CBASH_RPC_SET && srv.req_payload_len == 2 + 3 + 4 + 3,
       "set requete encodee");

    r = mk_resp(CBASH_RPC_SET, 0, body8, 8, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_set(cfd, "FOO", NULL, 0, NULL);
    end_srv();
    ck(rc == 0, "set valeur vide sans out_version");

    r = mk_resp(CBASH_RPC_SET, 0, body8, 4, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_set(cfd, "FOO", "x", 1, NULL);
    end_srv();
    ck(rc == CBASH_RPC_ERR_PROTO, "set corps de taille invalide");

    r = mk_resp(CBASH_RPC_SET, CBASH_VARS_ERR_INVAL, NULL, 0, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_set(cfd, "FOO", "x", 1, NULL);
    end_srv();
    ck(rc == CBASH_VARS_ERR_INVAL, "set statut erreur");

    ck(cbash_rpc_set(-1, NULL, "x", 1, NULL) == CBASH_RPC_ERR_PROTO, "set nom NULL");
    ck(cbash_rpc_set(-1, "", "x", 1, NULL) == CBASH_VARS_ERR_INVAL, "set nom vide");
    char longname[CBASH_VAR_NAME_MAX + 2];
    memset(longname, 'n', sizeof(longname));
    longname[sizeof(longname) - 1] = '\0';
    ck(cbash_rpc_set(-1, longname, "x", 1, NULL) == CBASH_VARS_ERR_INVAL, "set nom trop long");
    ck(cbash_rpc_set(-1, "A", NULL, 1, NULL) == CBASH_VARS_ERR_INVAL, "set valeur NULL");
    char *big = malloc(CBASH_VAR_VALUE_MAX + 1);
    if (big) {
        memset(big, 'v', CBASH_VAR_VALUE_MAX + 1);
        ck(cbash_rpc_set(-1, "A", big, CBASH_VAR_VALUE_MAX + 1, NULL) == CBASH_VARS_ERR_INVAL,
           "set valeur trop longue");
        free(big);
    }

    /* ---- del ---- */
    ver = 0;
    r = mk_resp(CBASH_RPC_DEL, 0, body8, 8, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_del(cfd, "FOO", &ver);
    end_srv();
    ck(rc == 0 && ver == 0x1122334455667788ULL, "del succes + version");

    r = mk_resp(CBASH_RPC_DEL, 0, body8, 8, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_del(cfd, "FOO", NULL);
    end_srv();
    ck(rc == 0, "del sans out_version");

    r = mk_resp(CBASH_RPC_DEL, 0, body8, 4, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_del(cfd, "FOO", NULL);
    end_srv();
    ck(rc == CBASH_RPC_ERR_PROTO, "del corps invalide");

    r = mk_resp(CBASH_RPC_DEL, CBASH_VARS_ERR_INVAL, NULL, 0, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_del(cfd, "FOO", NULL);
    end_srv();
    ck(rc == CBASH_VARS_ERR_INVAL, "del statut erreur");
    ck(cbash_rpc_del(-1, NULL, NULL) == CBASH_RPC_ERR_PROTO, "del nom NULL");

    /* ---- get ---- */
    unsigned char getbody[20 + 5];
    memset(getbody, 0, sizeof(getbody));
    getbody[0] = 0; /* non supprimée */
    cbr_put_le64(getbody + 4, 0x99);
    cbr_put_le32(getbody + 12, 5);
    memcpy(getbody + 20, "hello", 5);
    r = mk_resp(CBASH_RPC_GET, 0, getbody, sizeof(getbody), &rl);
    begin_srv(r, rl);
    int deleted = -1;
    uint64_t gv = 0;
    unsigned char *val = NULL;
    size_t vl = 0;
    rc = cbash_rpc_get(cfd, "K", &deleted, &gv, &val, &vl);
    end_srv();
    ck(rc == 0 && deleted == 0 && gv == 0x99 && vl == 5 && val &&
       memcmp(val, "hello", 5) == 0, "get succes avec valeur");
    free(val);

    /* Tombe : deleted=1, valeur vide. */
    memset(getbody, 0, sizeof(getbody));
    getbody[0] = 1;
    cbr_put_le64(getbody + 4, 7);
    r = mk_resp(CBASH_RPC_GET, 0, getbody, 20, &rl);
    begin_srv(r, rl);
    val = NULL; vl = 99; gv = 0; deleted = -1;
    rc = cbash_rpc_get(cfd, "K", &deleted, &gv, &val, &vl);
    end_srv();
    ck(rc == 0 && deleted == 1 && gv == 7 && val == NULL && vl == 0, "get tombe");

    /* Valeur présente mais *value NULL : allouée puis libérée, longueur rendue. */
    cbr_put_le32(getbody + 12, 2);
    getbody[20] = 'x'; getbody[21] = 'y';
    r = mk_resp(CBASH_RPC_GET, 0, getbody, 22, &rl);
    begin_srv(r, rl);
    vl = 0;
    rc = cbash_rpc_get(cfd, "K", NULL, NULL, NULL, &vl);
    end_srv();
    ck(rc == 0 && vl == 2, "get sans pointeurs de sortie");

    r = mk_resp(CBASH_RPC_GET, 0, getbody, 19, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_get(cfd, "K", NULL, NULL, NULL, NULL);
    end_srv();
    ck(rc == CBASH_RPC_ERR_PROTO, "get corps trop court");

    cbr_put_le32(getbody + 12, 5); /* annonce 5 octets, n'en fournit que 2 */
    r = mk_resp(CBASH_RPC_GET, 0, getbody, 22, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_get(cfd, "K", NULL, NULL, NULL, NULL);
    end_srv();
    ck(rc == CBASH_RPC_ERR_PROTO, "get valeur tronquee");

    r = mk_resp(CBASH_RPC_GET, CBASH_VARS_ERR_INVAL, NULL, 0, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_get(cfd, "K", NULL, NULL, NULL, NULL);
    end_srv();
    ck(rc == CBASH_VARS_ERR_INVAL, "get statut erreur");
    ck(cbash_rpc_get(-1, NULL, NULL, NULL, NULL, NULL) == CBASH_RPC_ERR_PROTO, "get nom NULL");

    /* ---- list ---- */
    unsigned char wire[4] = { 1, 2, 3, 4 };
    r = mk_resp(CBASH_RPC_LIST, 0, wire, 4, &rl);
    begin_srv(r, rl);
    unsigned char *w = NULL;
    size_t wl = 0;
    rc = cbash_rpc_list(cfd, &w, &wl);
    end_srv();
    ck(rc == 0 && w && wl == 4 && memcmp(w, wire, 4) == 0, "list succes");
    free(w);

    r = mk_resp(CBASH_RPC_LIST, 0, wire, 4, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_list(cfd, NULL, NULL);
    end_srv();
    ck(rc == 0, "list sans pointeurs de sortie");

    r = mk_resp(CBASH_RPC_LIST, CBASH_VARS_ERR_INVAL, NULL, 0, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_list(cfd, NULL, NULL);
    end_srv();
    ck(rc == CBASH_VARS_ERR_INVAL, "list statut erreur");

    /* ---- status ---- */
    unsigned char stbody[20];
    cbr_put_le64(stbody, 123);
    cbr_put_le64(stbody + 8, 7);
    cbr_put_le32(stbody + 16, 1048576);
    r = mk_resp(CBASH_RPC_STATUS, 0, stbody, 20, &rl);
    begin_srv(r, rl);
    uint64_t ms = 0, cnt = 0;
    uint32_t bud = 0;
    rc = cbash_rpc_status(cfd, &ms, &cnt, &bud);
    end_srv();
    ck(rc == 0 && ms == 123 && cnt == 7 && bud == 1048576, "status succes");

    r = mk_resp(CBASH_RPC_STATUS, 0, stbody, 20, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_status(cfd, NULL, NULL, NULL);
    end_srv();
    ck(rc == 0, "status sans pointeurs de sortie");

    r = mk_resp(CBASH_RPC_STATUS, 0, stbody, 19, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_status(cfd, NULL, NULL, NULL);
    end_srv();
    ck(rc == CBASH_RPC_ERR_PROTO, "status taille invalide");

    r = mk_resp(CBASH_RPC_STATUS, CBASH_VARS_ERR_INVAL, NULL, 0, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_status(cfd, NULL, NULL, NULL);
    end_srv();
    ck(rc == CBASH_VARS_ERR_INVAL, "status statut erreur");

    /* ---- reset ---- */
    ver = 0;
    r = mk_resp(CBASH_RPC_RESET, 0, body8, 8, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_reset(cfd, &ver);
    end_srv();
    ck(rc == 0 && ver == 0x1122334455667788ULL, "reset succes + version");

    r = mk_resp(CBASH_RPC_RESET, 0, body8, 8, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_reset(cfd, NULL);
    end_srv();
    ck(rc == 0, "reset sans out_version");

    r = mk_resp(CBASH_RPC_RESET, 0, body8, 4, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_reset(cfd, NULL);
    end_srv();
    ck(rc == CBASH_RPC_ERR_PROTO, "reset corps invalide");

    /* ---- subscribe ---- */
    uint64_t rev = 0;
    r = mk_resp(CBASH_RPC_SUBSCRIBE, 0, body8, 8, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_subscribe(cfd, &rev);
    end_srv();
    ck(rc == 0 && rev == 0x1122334455667788ULL, "subscribe succes + revision");

    r = mk_resp(CBASH_RPC_SUBSCRIBE, 0, body8, 8, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_subscribe(cfd, NULL);
    end_srv();
    ck(rc == 0, "subscribe sans out_revision");

    r = mk_resp(CBASH_RPC_SUBSCRIBE, 0, body8, 4, &rl);
    begin_srv(r, rl);
    rc = cbash_rpc_subscribe(cfd, NULL);
    end_srv();
    ck(rc == CBASH_RPC_ERR_PROTO, "subscribe corps invalide");

    if (fails) { printf("test_client : %d FAIL\n", fails); return 1; }
    printf("test_client : PASS\n");
    return 0;
}
