/* sharedvars.so — builtin du shell patché cbash.
 *
 * Le shell cbash charge automatiquement ce module ; les affectations des
 * variables marquées `declare -C` et les `unset` sont propagées à l'agent,
 * et la table distante est resynchronisée automatiquement avant chaque
 * commande/prompt. Aucune commande de synchronisation ou de lecture n'est
 * exposée à l'utilisateur.
 *
 * Commandes d'administration :
 *   shared_export NAME=VALUE   écrit dans l'agent et marque la variable locale
 *                              cluster + exportée
 *   shared_unset NAME          écrit une tombe LWW et retire la variable locale
 *   shared_status              compteurs/état de l'agent
 *   shared_list                variables non supprimées de l'agent
 *   shared_reset --yes         efface le cluster (marqueur de reset LWW)
 *
 * Le socket de l'agent est lu dans CBASH_SOCKET.
 */
#include "config.h"   /* en-tête bash : définit _GNU_SOURCE avant les libc */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <setjmp.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>

#include "cbash_client.h"
#include "cbash_rpc.h"
#include "cbash_vars.h"

#include "builtins.h"
#include "shell.h"
#include "variables.h"
#include "builtins/common.h"

/* En-têtes bash 5.3.15 non patchés (build RPM/Makefile) : ce module est
   destiné exclusivement au shell cbash patché, qui exporte ces symboles et
   utilise l'attribut att_cluster. */
#ifndef CBASH_CLUSTER_ATTR
#  define CBASH_CLUSTER_ATTR 1
#  define att_cluster 0x0400000
#  define cluster_p(var) (((var)->attributes) & att_cluster)
#  define CBASH_VAR_SET 1
#  define CBASH_VAR_UNSET 2
typedef void (*cbash_var_hook_t)(int kind, const char *name, const char *value);
typedef void (*cbash_prompt_hook_t)(void);
extern void cbash_set_var_hook(cbash_var_hook_t fn);
extern void cbash_set_prompt_hook(cbash_prompt_hook_t fn);
#endif

#define CBASH_CONFIG_DIR "/etc/cbash"
#define CBASH_RUN_DIR "/run/cbash"
#define CBASH_MAX_CLUSTERS 64

/* Liste les fichiers /etc/cbash/<cluster>.env (hors dotfiles).
 * Retourne le nombre de clusters, ou -1 si le repertoire est illisible. */
static int cbash_collect_clusters(char names[][NAME_MAX + 1], int max)
{
    DIR *dir = opendir(CBASH_CONFIG_DIR);
    if (!dir)
        return -1;
    int count = 0;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        const char *n = de->d_name;
        if (n[0] == '.')
            continue;
        size_t len = strlen(n);
        if (len <= 4 || strcmp(n + len - 4, ".env") != 0)
            continue;
        char path[PATH_MAX];
        int r = snprintf(path, sizeof(path), "%s/%s", CBASH_CONFIG_DIR, n);
        if (r < 0 || (size_t)r >= sizeof(path))
            continue;
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
            continue;
        size_t clen = len - 4;
        if (clen > NAME_MAX)
            clen = NAME_MAX;
        if (count < max) {
            memcpy(names[count], n, clen);
            names[count][clen] = '\0';
        }
        count++;
    }
    closedir(dir);
    return count;
}

static int cbash_cluster_cmp(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

static void cbash_report_missing_socket(void)
{
    char names[CBASH_MAX_CLUSTERS][NAME_MAX + 1];
    int n = cbash_collect_clusters(names, CBASH_MAX_CLUSTERS);
    if (n > 0) {
        int shown = n < CBASH_MAX_CLUSTERS ? n : CBASH_MAX_CLUSTERS;
        qsort(names, (size_t)shown, sizeof(names[0]), cbash_cluster_cmp);
        fprintf(stderr, "sharedvars: CBASH_SOCKET non defini — clusters disponibles dans %s :",
                CBASH_CONFIG_DIR);
        int i;
        for (i = 0; i < shown; i++)
            fprintf(stderr, "%s %s", i == 0 ? "" : ",", names[i]);
        if (n > shown)
            fprintf(stderr, ", ...");
        fputc('\n', stderr);
        fprintf(stderr, "sharedvars: definir CBASH_SOCKET=%s/<cluster>.sock "
                        "(ex. export CBASH_SOCKET=%s/%s.sock) puis relancer cbash\n",
                CBASH_RUN_DIR, CBASH_RUN_DIR, names[0]);
    } else if (n == 0) {
        fprintf(stderr, "sharedvars: CBASH_SOCKET non defini — aucun cluster configure dans %s\n",
                CBASH_CONFIG_DIR);
        fprintf(stderr, "sharedvars: definir CBASH_SOCKET=%s/<cluster>.sock\n",
                CBASH_RUN_DIR);
    } else {
        fprintf(stderr, "sharedvars: CBASH_SOCKET non defini — impossible de lister %s "
                        "(permissions ?)\n", CBASH_CONFIG_DIR);
        fprintf(stderr, "sharedvars: definir CBASH_SOCKET=%s/<cluster>.sock\n",
                CBASH_RUN_DIR);
    }
}

/* Si CBASH_SOCKET n'est pas defini et qu'il existe exactement un fichier
 * /etc/cbash/<cluster>.env, selectionne automatiquement le socket du cluster. */
static void cbash_init_default_socket(void)
{
    const char *p = getenv("CBASH_SOCKET");
    if (p && *p)
        return;
    char names[CBASH_MAX_CLUSTERS][NAME_MAX + 1];
    int n = cbash_collect_clusters(names, CBASH_MAX_CLUSTERS);
    if (n != 1)
        return;
    char path[PATH_MAX];
    int r = snprintf(path, sizeof(path), "%s/%s.sock", CBASH_RUN_DIR, names[0]);
    if (r < 0 || (size_t)r >= sizeof(path))
        return;
    if (setenv("CBASH_SOCKET", path, 1) != 0)
        return;
    SHELL_VAR *v = bind_variable("CBASH_SOCKET", path, 0);
    if (v)
        set_auto_export(v);
}

static const char *agent_socket(void) {
    const char *p = getenv("CBASH_SOCKET");
    return (p && *p) ? p : NULL;
}

static int applying_remote = 0;

#ifdef CBASH_CLUSTER_ATTR
static int do_sync(int quiet);
static int do_sync_if_needed(int quiet);

/* Etat de l'abonnement persistant SUBSCRIBE/NOTIFY (par processus shell). */
static int sub_fd = -1;
static pid_t sub_pid = 0;
static unsigned char sub_buf[64];
static size_t sub_len = 0;
static uint64_t sub_last_rev = 0;
static uint64_t sub_applied_rev = 0;
static int sub_synced = 0;
static int sub_dirty = 1;

static void sub_close(void) {
    if (sub_fd >= 0) close(sub_fd);
    sub_fd = -1;
    sub_pid = 0;
    sub_len = 0;
}

static int sub_ensure(void) {
    /* Apres fork d'un sous-shell, ne pas partager le fd avec le parent. */
    if (sub_fd >= 0 && sub_pid != getpid()) {
        sub_close();
        sub_dirty = 1;
    }
    if (sub_fd >= 0) return 0;
    const char *sock = agent_socket();
    if (!sock) return -1;
    int fd = cbash_rpc_connect(sock);
    if (fd < 0) return -1;
    uint64_t rev = 0;
    if (cbash_rpc_subscribe(fd, &rev) != 0) {
        cbash_rpc_close(fd);
        return -1;
    }
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    sub_fd = fd;
    sub_pid = getpid();
    sub_len = 0;
    sub_last_rev = rev;
    if (!sub_synced || rev != sub_applied_rev) sub_dirty = 1;
    return 0;
}

/* Lit les trames NOTIFY disponibles sans bloquer. Retourne 1 si au moins une
   notification a ete traitee, 0 sinon. */
static int sub_drain(void) {
    if (sub_fd < 0) return 0;
    int got = 0;
    for (;;) {
        if (sub_len >= sizeof(sub_buf)) { sub_close(); sub_dirty = 1; return got; }
        ssize_t n = recv(sub_fd, sub_buf + sub_len, sizeof(sub_buf) - sub_len,
                         MSG_DONTWAIT);
        if (n > 0) {
            sub_len += (size_t)n;
        } else if (n == 0) {
            sub_close(); sub_dirty = 1; return got;
        } else {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            sub_close(); sub_dirty = 1; return got;
        }
        while (sub_len >= 24) {
            if (cbr_get_le32(sub_buf) != CBASH_RPC_MAGIC ||
                cbr_get_le16(sub_buf + 4) != CBASH_RPC_VERSION ||
                cbr_get_le16(sub_buf + 6) != CBASH_RPC_NOTIFY ||
                cbr_get_le32(sub_buf + 8) != 12) {
                sub_close(); sub_dirty = 1; return got;
            }
            int32_t status = (int32_t)cbr_get_le32(sub_buf + 12);
            uint64_t rev = cbr_get_le64(sub_buf + 16);
            memmove(sub_buf, sub_buf + 24, sub_len - 24);
            sub_len -= 24;
            if (status == 0) {
                sub_last_rev = rev;
                sub_dirty = 1;
                got++;
            }
        }
    }
    return got;
}

/* Hook appelé par le bash patché pour toute affectation/unset d'une variable
   portant l'attribut cluster (declare -C). */
static void sharedvars_var_hook(int kind, const char *name, const char *value) {
    if (applying_remote) return;
    const char *sock = agent_socket();
    if (!sock) {
        cbash_report_missing_socket();
        return;
    }
    if (!name) return;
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
    (void)do_sync_if_needed(1);
}

extern void cbash_set_var_hook(cbash_var_hook_t fn);
extern void cbash_set_prompt_hook(cbash_prompt_hook_t fn);
__attribute__((constructor))
static void sharedvars_install_hook(void) {
    cbash_init_default_socket();
    cbash_set_var_hook(sharedvars_var_hook);
    cbash_set_prompt_hook(sharedvars_prompt_hook);
}
#endif

static int apply_local(const char *name, const char *value) {
    applying_remote++;
    /* Cast pour les en-têtes bash plus anciens (ex. bash-builtins 5.1 Debian)
       qui déclarent la valeur en char * ; bash 5.3 accepte const char *. */
    SHELL_VAR *v = bind_variable(name, (char *)value, 0);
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
        cbash_report_missing_socket();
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

int shared_unset_builtin(WORD_LIST *list) {
    if (!list || list->next || !list->word->word) {
        builtin_error("usage: shared_unset NAME");
        return EXECUTION_FAILURE;
    }
    const char *sock = agent_socket();
    if (!sock) {
        cbash_report_missing_socket();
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
        cbash_report_missing_socket();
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
        cbash_report_missing_socket();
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
        if (!quiet) cbash_report_missing_socket();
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
        if (!quiet) builtin_error("sync cbash: statut agent: %s", cbash_vars_strerror(st));
        cbash_rpc_close(fd);
        return EXECUTION_FAILURE;
    }
    unsigned char *wire = NULL;
    size_t wlen = 0;
    st = cbash_rpc_list(fd, &wire, &wlen);
    cbash_rpc_close(fd);
    if (st != 0) {
        if (!quiet) builtin_error("sync cbash: liste agent: %s", cbash_vars_strerror(st));
        free(wire);
        return EXECUTION_FAILURE;
    }
    cbash_vars_t *remote = NULL;
    st = cbash_vars_deserialize(wire, wlen, budget, &remote);
    free(wire);
    if (st != 0) {
        if (!quiet) builtin_error("sync cbash: table invalide: %s", cbash_vars_strerror(st));
        return EXECUTION_FAILURE;
    }

    int rc = EXECUTION_SUCCESS;
    applying_remote++;
    for (size_t i = 0; i < cbash_vars_count(remote); i++) {
        cbash_vars_entry_view_t e;
        if (cbash_vars_at(remote, i, &e) != 0) continue;
        if (e.deleted) {
            /* Tombe distante : retirer la copie locale si elle est cluster. */
            SHELL_VAR *v = find_variable(e.name);
            if (v && cluster_p(v) && unbind_variable(e.name) != 0)
                rc = EXECUTION_FAILURE;
            continue;
        }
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

    /* Retire les variables locales C absentes de la table de l'agent
       (apres un reset distant, ou copie orpheline). */
    SHELL_VAR **local_vars = all_visible_variables();
    if (local_vars) {
        for (size_t i = 0; local_vars[i]; i++) {
            SHELL_VAR *lv = local_vars[i];
            if (!cluster_p(lv)) continue;
            const char *lname = name_cell(lv);
            if (!lname) continue;
            int present = 0;
            for (size_t j = 0; j < cbash_vars_count(remote); j++) {
                cbash_vars_entry_view_t re;
                if (cbash_vars_at(remote, j, &re) == 0 && !re.deleted &&
                    strcmp(re.name, lname) == 0) {
                    present = 1;
                    break;
                }
            }
            if (!present) {
                char *dup = strdup(lname);
                if (dup) {
                    if (unbind_variable(dup) != 0) rc = EXECUTION_FAILURE;
                    free(dup);
                }
            }
        }
        free(local_vars);
    }
    applying_remote--;
    maybe_make_export_env();
    cbash_vars_free(remote);
    return rc;
}

static int do_sync_if_needed(int quiet) {
    if (!agent_socket()) {
        if (!quiet) cbash_report_missing_socket();
        return EXECUTION_FAILURE;
    }
    if (sub_ensure() != 0) {
        /* Repli sur un pull complet si l'abonnement echoue. */
        int rc = do_sync(quiet);
        if (rc == EXECUTION_SUCCESS) {
            sub_synced = 1;
            sub_dirty = 0;
        }
        return rc;
    }
    (void)sub_drain();
    if (sub_synced && !sub_dirty) return EXECUTION_SUCCESS;
    int rc = do_sync(quiet);
    if (rc == EXECUTION_SUCCESS) {
        sub_synced = 1;
        sub_dirty = 0;
        sub_applied_rev = sub_last_rev;
    } else {
        sub_dirty = 1;
        sub_close();
    }
    return rc;
}

/* Efface toutes les variables du cluster (marqueur de reset LWW). */
int shared_reset_builtin(WORD_LIST *list) {
    if (!list || list->next || !list->word || !list->word->word ||
        strcmp(list->word->word, "--yes") != 0) {
        builtin_error("usage: shared_reset --yes (efface toutes les variables du cluster)");
        return EXECUTION_FAILURE;
    }
    const char *sock = agent_socket();
    if (!sock) {
        cbash_report_missing_socket();
        return EXECUTION_FAILURE;
    }
    int fd = cbash_rpc_connect(sock);
    if (fd < 0) {
        builtin_error("connexion a l'agent impossible sur %s", sock);
        return EXECUTION_FAILURE;
    }
    uint64_t version = 0;
    int st = cbash_rpc_reset(fd, &version);
    cbash_rpc_close(fd);
    if (st != 0) {
        builtin_error("shared_reset: %s", cbash_vars_strerror(st));
        return EXECUTION_FAILURE;
    }
    (void)do_sync(1);
    maybe_make_export_env();
    return EXECUTION_SUCCESS;
}

static char *shared_export_doc[] = {
    "Ecrit NAME=VALUE dans l'agent cbash et marque la variable locale",
    "cluster (-C) et exportee (-x).",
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

static char *shared_reset_doc[] = {
    "Efface toutes les variables du cluster (marqueur de reset LWW).",
    "Usage: shared_reset --yes",
    NULL
};
struct builtin shared_reset_struct = {
    "shared_reset", shared_reset_builtin, BUILTIN_ENABLED,
    shared_reset_doc, "shared_reset --yes", NULL
};
