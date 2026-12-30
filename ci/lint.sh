#!/bin/sh
# ci/lint.sh — analyse statique legere (shellcheck + syntaxe Python).
#
# Oracle : shellcheck au niveau warning sur tous les scripts shell versionnes,
# et ast.parse sur les scripts Python. Pas de dependance reseau : shellcheck
# doit etre installe dans l'image (ou par le job CI).
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

if ! command -v shellcheck >/dev/null 2>&1; then
    echo "shellcheck absent : l'installer (dnf install shellcheck / apt-get install shellcheck)." >&2
    exit 1
fi

if git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    SCRIPTS=$(git ls-files -- '*.sh')
else
    SCRIPTS=$(find . -name '*.sh' -not -path './build*/*' -not -path './.git/*' | sort)
fi

echo "shellcheck:"
# shellcheck disable=SC2086
shellcheck -S warning -x $SCRIPTS
echo "shellcheck: OK"

PYFILES=$(find . -name '*.py' -not -path './build*/*' -not -path './.git/*' | sort)
if [ -n "$PYFILES" ]; then
    echo "python (syntaxe):"
    for f in $PYFILES; do
        python3 -c 'import ast, sys; ast.parse(open(sys.argv[1], encoding="utf-8").read(), filename=sys.argv[1])' "$f"
        echo "  OK $f"
    done
fi
echo "lint: OK"
