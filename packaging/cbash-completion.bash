# cbash-completion.bash — complétion bash pour les variables partagées.
# shellcheck disable=SC2207

_cbash_var_names() {
    local cur="${COMP_WORDS[COMP_CWORD]}"
    local names
    names=$(shared_list 2>/dev/null | cut -d= -f1)
    COMPREPLY=( $(compgen -W "$names" -- "$cur") )
}

complete -F _cbash_var_names shared_get
complete -F _cbash_var_names shared_unset
