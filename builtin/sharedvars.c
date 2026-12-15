/* sharedvars.so — builtin bash chargeable pour cbash (M0).
 *
 * Commandes :
 *   shared_export NAME=VALUE   écrit dans l'agent et crée la variable locale
 *                              (attribut exporté)
 *   shared_sync                relit la table de l'agent et applique les
 *                              variables non supprimées
 *
 * Le socket de l'agent est lu dans CBASH_SOCKET (mode développement ; le
 * service systemd fournira le chemin en production).
 */
#include "config.h"   /* en-tête bash : définit _GNU_SOURCE avant les libc */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <setjmp.h>

#include "cbash_client.h"
#include "cbash_rpc.h"
#include "cbash_vars.h"

#include "builtins.h"
#include "shell.h"
#include "variables.h"
#include "builtins/common.h"

static const char *agent_socket(void) {
    const char *p = getenv("CBASH_SOCKET");
    return (p && *p) ? p : NULL;
}

static int applying_remote = 0;

#ifdef CBASH_CLUSTER_ATTR
static int do_sync(int quiet);

/* Hook appelé par le bash patché pour toute affectation/unset d'une variable
   portant l'attribut cluster (declare -C). */
static void sharedvars_var_hook(int kind, const char *name, const char *value) {
    if (applying_remote) return;
    const char *sock = agent_socket();
    if (!sock || !name) return;
    int fd = cbash_rpc_connect(sock);
    if (fd < 0) {
        fprintf(stderr, "sharedvars: agent injoignable sur %s\n", sock);
        return;
    }
    int st;
    if (kind == CBASH_VAR_SET)
        st = cbash_rpc_set(fd, name, value ? value : "",
                           value ? strlen(value) : 0, NULL);
    else
        st = cbash_rpc_del(fd, name, NULL);
    if (st != 0)
        fprintf(stderr, "sharedvars: %s %s: %s\n", name,
                kind == CBASH_VAR_SET ? "SET" : "UNSET",
                cbash_vars_strerror(st));
    cbash_rpc_close(fd);
}

static void sharedvars_prompt_hook(void) {
    if (!agent_socket()) return;
    (void)do_sync(1);
}

extern void cbash_set_var_hook(cbash_var_hook_t fn);
extern void cbash_set_prompt_hook(cbash_prompt_hook_t fn);
__attribute__((constructor))
static void sharedvars_install_hook(void) {
    cbash_set_var_hook(sharedvars_var_hook);
    cbash_set_prompt_hook(sharedvars_prompt_hook);
}
#endif

static int apply_local(const char *name, const char *value) {
    applying_remote++;
    SHELL_VAR *v = bind_variable(name, value, 0);
    if (!v) {
        applying_remote--;
        builtin_error("impossible de definir la variable locale %s", name);
        return EXECUTION_FAILURE;
    }
    set_auto_export(v);
#ifdef CBASH_CLUSTER_ATTR
    /* Marquée APRÈS le bind initial : l'appel initial à shared_export ne
       déclenche pas le hook (sinon double SET). Les affectations ultérieures
       FOO=... passent par le hook du bash patché. */
    VSETATTR(v, att_cluster);
#endif
    applying_remote--;
    return EXECUTION_SUCCESS;
}

int shared_export_builtin(WORD_LIST *list) {
    if (!list) {
        builtin_error("usage: shared_export NAME=VALUE ...");
        return EXECUTION_FAILURE;
    }
    const char *sock = agent_socket();
    if (!sock) {
        builtin_error("CBASH_SOCKET non defini (agent cdsm-agent non configure)");
        return EXECUTION_FAILURE;
    }
    int fd = cbash_rpc_connect(sock);
    if (fd < 0) {
        builtin_error("connexion a l'agent impossible sur %s", sock);
        return EXECUTION_FAILURE;
    }

    int rc = EXECUTION_SUCCESS;
    for (WORD_LIST *w = list; w; w = w->next) {
        char *arg = w->word->word;
        if (!arg) { rc = EXECUTION_FAILURE; continue; }
        char *eq = strchr(arg, '=');
        if (!eq || eq == arg) {
            builtin_error("shared_export: attendu NAME=VALUE, recu '%s'", arg);
            rc = EXECUTION_FAILURE;
            continue;
        }
        char *name = strndup(arg, (size_t)(eq - arg));
        if (!name) { rc = EXECUTION_FAILURE; continue; }
        uint64_t version = 0;
        int st = cbash_rpc_set(fd, name, eq + 1, strlen(eq + 1), &version);
        if (st != 0) {
            builtin_error("shared_export %s: %s", name, cbash_vars_strerror(st));
            free(name);
            rc = EXECUTION_FAILURE;
            continue;
        }
        if (apply_local(name, eq + 1) != EXECUTION_SUCCESS) rc = EXECUTION_FAILURE;
        free(name);
    }
    maybe_make_export_env();
    cbash_rpc_close(fd);
    return rc;
}

int shared_get_builtin(WORD_LIST *list) {
    if (!list || list->next || !list->word->word) {
        builtin_error("usage: shared_get NAME");
        return EXECUTION_FAILURE;
    }
    const char *sock = agent_socket();
    if (!sock) {
        builtin_error("CBASH_SOCKET non defini (agent cdsm-agent non configure)");
        return EXECUTION_FAILURE;
    }
    int fd = cbash_rpc_connect(sock);
    if (fd < 0) {
        builtin_error("connexion a l'agent impossible sur %s", sock);
        return EXECUTION_FAILURE;
    }
    int deleted = 0;
    uint64_t version = 0;
    unsigned char *value = NULL;
    size_t vlen = 0;
    int st = cbash_rpc_get(fd, list->word->word, &deleted, &version, &value, &vlen);
    cbash_rpc_close(fd);
    if (st != 0) {
        builtin_error("shared_get %s: %s", list->word->word, cbash_vars_strerror(st));
        return EXECUTION_FAILURE;
    }
    if (deleted) {
        builtin_error("shared_get %s: variable supprimee (version %llu)",
                      list->word->word, (unsigned long long)version);
        free(value);
        return EXECUTION_FAILURE;
    }
    if (vlen) fwrite(value, 1, vlen, stdout);
    fputc('\n', stdout);
    free(value);
    return EXECUTION_SUCCESS;
}

int shared_unset_builtin(WORD_LIST *list) {
    if (!list || list->next || !list->word->word) {
        builtin_error("usage: shared_unset NAME");
        return EXECUTION_FAILURE;
    }
    const char *sock = agent_socket();
    if (!sock) {
        builtin_error("CBASH_SOCKET non defini (agent cdsm-agent non configure)");
        return EXECUTION_FAILURE;
    }
    int fd = cbash_rpc_connect(sock);
    if (fd < 0) {
        builtin_error("connexion a l'agent impossible sur %s", sock);
        return EXECUTION_FAILURE;
    }
    uint64_t version = 0;
    int st = cbash_rpc_del(fd, list->word->word, &version);
    cbash_rpc_close(fd);
    if (st != 0) {
        builtin_error("shared_unset %s: %s", list->word->word, cbash_vars_strerror(st));
        return EXECUTION_FAILURE;
    }
#ifdef CBASH_CLUSTER_ATTR
    {
        SHELL_VAR *v = find_variable(list->word->word);
        if (v) VUNSETATTR(v, att_cluster); /* évite un second DEL via hook */
    }
#endif
    (void)unbind_variable(list->word->word);
    maybe_make_export_env();
    return EXECUTION_SUCCESS;
}

int shared_status_builtin(WORD_LIST *list) {
    if (list) {
        builtin_error("usage: shared_status");
        return EXECUTION_FAILURE;
    }
    const char *sock = agent_socket();
    if (!sock) {
        builtin_error("CBASH_SOCKET non defini (agent cdsm-agent non configure)");
        return EXECUTION_FAILURE;
    }
    int fd = cbash_rpc_connect(sock);
    if (fd < 0) {
        builtin_error("connexion a l'agent impossible sur %s", sock);
        return EXECUTION_FAILURE;
    }
    uint64_t max_seen = 0, count = 0;
    uint32_t budget = 0;
    int st = cbash_rpc_status(fd, &max_seen, &count, &budget);
    cbash_rpc_close(fd);
    if (st != 0) {
        builtin_error("shared_status: %s", cbash_vars_strerror(st));
        return EXECUTION_FAILURE;
    }
    printf("max_seen=%llu count=%llu budget=%u\n",
           (unsigned long long)max_seen, (unsigned long long)count, budget);
    return EXECUTION_SUCCESS;
}

int shared_list_builtin(WORD_LIST *list) {
    if (list) {
        builtin_error("usage: shared_list");
        return EXECUTION_FAILURE;
    }
    const char *sock = agent_socket();
    if (!sock) {
        builtin_error("CBASH_SOCKET non defini (agent cdsm-agent non configure)");
        return EXECUTION_FAILURE;
    }
    int fd = cbash_rpc_connect(sock);
    if (fd < 0) {
        builtin_error("connexion a l'agent impossible sur %s", sock);
        return EXECUTION_FAILURE;
    }
    uint32_t budget = 0;
    int st = cbash_rpc_status(fd, NULL, NULL, &budget);
    unsigned char *wire = NULL;
    size_t wlen = 0;
    if (st == 0) st = cbash_rpc_list(fd, &wire, &wlen);
    cbash_rpc_close(fd);
    if (st != 0) {
        builtin_error("shared_list: %s", cbash_vars_strerror(st));
        free(wire);
        return EXECUTION_FAILURE;
    }
    cbash_vars_t *remote = NULL;
    st = cbash_vars_deserialize(wire, wlen, budget, &remote);
    free(wire);
    if (st != 0) {
        builtin_error("shared_list: table invalide: %s", cbash_vars_strerror(st));
        return EXECUTION_FAILURE;
    }
    for (size_t i = 0; i < cbash_vars_count(remote); i++) {
        cbash_vars_entry_view_t e;
        if (cbash_vars_at(remote, i, &e) != 0 || e.deleted) continue;
        fputs(e.name, stdout);
        fputc('=', stdout);
        if (e.value_len) fwrite(e.value, 1, e.value_len, stdout);
        fputc('\n', stdout);
    }
    cbash_vars_free(remote);
    return EXECUTION_SUCCESS;
}

static int do_sync(int quiet) {
    const char *sock = agent_socket();
    if (!sock) {
        if (!quiet) builtin_error("CBASH_SOCKET non defini (agent cdsm-agent non configure)");
        return EXECUTION_FAILURE;
    }
    int fd = cbash_rpc_connect(sock);
    if (fd < 0) {
        if (!quiet) builtin_error("connexion a l'agent impossible sur %s", sock);
        return EXECUTION_FAILURE;
    }
    uint32_t budget = 0;
    int st = cbash_rpc_status(fd, NULL, NULL, &budget);
    if (st != 0) {
        if (!quiet) builtin_error("shared_sync: statut agent: %s", cbash_vars_strerror(st));
        cbash_rpc_close(fd);
        return EXECUTION_FAILURE;
    }
    unsigned char *wire = NULL;
    size_t wlen = 0;
    st = cbash_rpc_list(fd, &wire, &wlen);
    cbash_rpc_close(fd);
    if (st != 0) {
        if (!quiet) builtin_error("shared_sync: liste agent: %s", cbash_vars_strerror(st));
        free(wire);
        return EXECUTION_FAILURE;
    }
    cbash_vars_t *remote = NULL;
    st = cbash_vars_deserialize(wire, wlen, budget, &remote);
    free(wire);
    if (st != 0) {
        if (!quiet) builtin_error("shared_sync: table invalide: %s", cbash_vars_strerror(st));
        return EXECUTION_FAILURE;
    }

    int rc = EXECUTION_SUCCESS;
    applying_remote++;
    for (size_t i = 0; i < cbash_vars_count(remote); i++) {
        cbash_vars_entry_view_t e;
        if (cbash_vars_at(remote, i, &e) != 0) continue;
        if (e.deleted) continue;   /* M0 : pas de désabonnement local */
        if (e.value_len > 0) {
            char *val = malloc(e.value_len + 1);
            if (!val) { rc = EXECUTION_FAILURE; continue; }
            memcpy(val, e.value, e.value_len);
            val[e.value_len] = '\0';
            if (apply_local(e.name, val) != EXECUTION_SUCCESS) rc = EXECUTION_FAILURE;
            free(val);
        } else {
            if (apply_local(e.name, "") != EXECUTION_SUCCESS) rc = EXECUTION_FAILURE;
        }
    }
    applying_remote--;
    maybe_make_export_env();
    cbash_vars_free(remote);
    return rc;
}

int shared_sync_builtin(WORD_LIST *list) {
    if (list) {
        builtin_error("usage: shared_sync");
        return EXECUTION_FAILURE;
    }
    return do_sync(0);
}

static char *shared_export_doc[] = {
    "Ecrit NAME=VALUE dans l'agent cbash et cree la variable shell locale",
    "avec l'attribut exporte.",
    NULL
};
struct builtin shared_export_struct = {
    "shared_export",
    shared_export_builtin,
    BUILTIN_ENABLED,
    shared_export_doc,
    "shared_export NAME=VALUE ...",
    NULL
};

static char *shared_sync_doc[] = {
    "Relit la table de l'agent cbash et applique les variables non supprimees.",
    NULL
};
struct builtin shared_sync_struct = {
    "shared_sync",
    shared_sync_builtin,
    BUILTIN_ENABLED,
    shared_sync_doc,
    "shared_sync",
    NULL
};

static char *shared_get_doc[] = {
    "Affiche la valeur partagee NAME sur la sortie standard.",
    NULL
};
struct builtin shared_get_struct = {
    "shared_get", shared_get_builtin, BUILTIN_ENABLED,
    shared_get_doc, "shared_get NAME", NULL
};

static char *shared_unset_doc[] = {
    "Supprime NAME du cluster et localement (tombe LWW).",
    NULL
};
struct builtin shared_unset_struct = {
    "shared_unset", shared_unset_builtin, BUILTIN_ENABLED,
    shared_unset_doc, "shared_unset NAME", NULL
};

static char *shared_status_doc[] = {
    "Affiche max_seen, le nombre d'entrees et le budget de l'agent.",
    NULL
};
struct builtin shared_status_struct = {
    "shared_status", shared_status_builtin, BUILTIN_ENABLED,
    shared_status_doc, "shared_status", NULL
};

static char *shared_list_doc[] = {
    "Affiche les variables partagees non supprimees (NAME=VALUE).",
    NULL
};
struct builtin shared_list_struct = {
    "shared_list", shared_list_builtin, BUILTIN_ENABLED,
    shared_list_doc, "shared_list", NULL
};
