# cbash.bash — chargement des builtins cbash dans bash.
#
# À sourcer depuis ~/.bashrc :
#   . /usr/local/share/cbash/cbash.bash
#
# CBASH_BUILTIN peut pointer vers sharedvars.so (défaut : chemin d'installation).
# CBASH_SOCKET doit pointer vers le socket de l'agent (ou être fourni par
# l'environnement). PROMPT_COMMAND est complété par shared_sync pour appliquer
# les changements distants entre deux commandes.

_cbash_builtin="${CBASH_BUILTIN:-/usr/local/lib/cbash/sharedvars.so}"

if [ -r "$_cbash_builtin" ]; then
    for _cbash_b in shared_export shared_sync shared_get shared_unset \
                   shared_status shared_list; do
        enable -f "$_cbash_builtin" "$_cbash_b" 2>/dev/null || true
    done
    case ";${PROMPT_COMMAND-};" in
        *";shared_sync;"*) ;;
        *) PROMPT_COMMAND="shared_sync${PROMPT_COMMAND:+;$PROMPT_COMMAND}" ;;
    esac
fi

unset _cbash_builtin _cbash_b
