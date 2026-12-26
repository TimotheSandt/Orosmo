#!/bin/sh
# Formate include/, src/, tests/ et modules/ avec clang-format (équivalent POSIX de format_sources.ps1), ou vérifie le formatage.
#
# Usage :
#   sh tools/format_sources.sh [clang-format]
#       formate tous les fichiers C++ de include/, src/ et tests/ (écrit les fichiers).
#   sh tools/format_sources.sh --check [--clang-format <exe>] [--base <rev>] [fichier...]
#       vérifie sans rien écrire (clang-format --dry-run --Werror) : code 0 si tout est formaté, 1 sinon, 2 si l'outil manque
#       ou si un argument est faux. Sans fichier : tous ceux de include/, src/ et tests/ (avec --base : ceux qui ont changé
#       depuis <rev>). Avec --base <rev>, seules les lignes changées depuis <rev> (git diff -U0) sont vérifiées : un fichier
#       ancien jamais formaté ne fait pas échouer une modification d'une ligne. La CI (job « Format ») vérifie tous les
#       fichiers, sans --base, depuis le reformatage de l'arbre (G1260).
#       Seuls les fichiers .h, .hpp, .c et .cpp de include/, src/ et tests/ sont pris, comme pour le formatage.
# L'exécutable vient de --clang-format (ou de l'argument du formatage), sinon de CLANG_FORMAT, sinon « clang-format ».
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
CF=${CLANG_FORMAT:-clang-format}
CHECK=0
BASE=
if [ "${1:-}" = --check ]; then
    CHECK=1
    shift
    while [ $# -gt 0 ]; do
        case "$1" in
            --clang-format)
                [ $# -ge 2 ] || { echo "format_sources.sh : --clang-format demande un exécutable" >&2; exit 2; }
                CF=$2; shift 2 ;;
            --base)
                [ $# -ge 2 ] || { echo "format_sources.sh : --base demande une révision git" >&2; exit 2; }
                BASE=$2; shift 2 ;;
            --) shift; break ;;
            -*) echo "format_sources.sh : option inconnue : $1" >&2; exit 2 ;;
            *) break ;;
        esac
    done
elif [ $# -gt 0 ]; then
    CF=$1
fi

if ! command -v "$CF" >/dev/null 2>&1; then
    echo "format_sources.sh : clang-format introuvable (« $CF ») : installez-le (Ubuntu : apt install clang-format-19)," \
         "ou donnez-le par --clang-format <exe> ou CLANG_FORMAT=<exe>" >&2
    exit 2
fi

if [ "$CHECK" -eq 0 ]; then
    for d in include src tests modules; do
        [ -d "$ROOT/$d" ] || continue
        find "$ROOT/$d" -type f \( -name '*.h' -o -name '*.hpp' -o -name '*.c' -o -name '*.cpp' \) -exec "$CF" -i {} +
    done
    exit 0
fi

# Chemins relatifs à la racine du dépôt, à partir d'ici (les fichiers donnés relatifs au dossier courant y sont ramenés).
CWD=$(pwd)
cd "$ROOT"
if [ -n "$BASE" ] && ! git rev-parse --verify -q "$BASE^{commit}" >/dev/null; then
    echo "format_sources.sh : révision inconnue : $BASE" >&2
    exit 2
fi

list=$(mktemp)
trap 'rm -f "$list"' EXIT
if [ $# -gt 0 ]; then
    for f in "$@"; do
        case "$f" in /*) ;; *) f="$CWD/$f" ;; esac
        if d=$(cd "$(dirname "$f")" 2>/dev/null && pwd); then f="$d/$(basename "$f")"; fi   # sans « .. »
        case "$f" in "$ROOT"/*) f=${f#"$ROOT"/} ;; esac
        printf '%s\n' "$f"
    done > "$list"
elif [ -n "$BASE" ]; then
    git -c core.quotePath=false diff --name-only --diff-filter=ACMR "$BASE" -- include src tests modules > "$list"
else
    find include src tests modules -type f 2>/dev/null > "$list" || true
fi

checked=0
failed=0
while IFS= read -r f; do
    case "$f" in
        include/*|src/*|tests/*|modules/*) ;;
        *) continue ;;
    esac
    case "$f" in
        *.h|*.hpp|*.c|*.cpp) ;;
        *) continue ;;
    esac
    [ -f "$f" ] || continue          # fichier supprimé ou absent : rien à vérifier
    if [ -n "$BASE" ]; then
        # Lignes ajoutées ou changées depuis BASE : en-têtes « @@ -a,b +c,d @@ » de git diff -U0 (d absent = 1 ; d = 0 :
        # suppression seule, rien à vérifier).
        lines=$(git -c core.quotePath=false diff -U0 --no-color --no-ext-diff "$BASE" -- "$f" | awk '
            /^@@ / {
                n = split($3, r, ","); start = substr(r[1], 2) + 0; count = (n < 2) ? 1 : r[2] + 0
                if (count > 0) printf "--lines=%d:%d\n", start, start + count - 1
            }')
        [ -n "$lines" ] || continue
        # Un --lines=a:b par ligne, sans espace : le découpage du shell est voulu.
        # shellcheck disable=SC2086
        if ! "$CF" --dry-run --Werror $lines "$f"; then failed=$((failed + 1)); fi
    else
        if ! "$CF" --dry-run --Werror "$f"; then failed=$((failed + 1)); fi
    fi
    checked=$((checked + 1))
done < "$list"

if [ "$failed" -gt 0 ]; then
    if [ -n "$BASE" ]; then
        echo "format_sources.sh : $failed fichier(s) sur $checked mal formaté(s) dans les lignes changées depuis $BASE ;" \
             "corriger ces lignes seulement : git clang-format --binary $CF $BASE" >&2
    else
        echo "format_sources.sh : $failed fichier(s) sur $checked mal formaté(s) ; corriger : $CF -i <fichier>" >&2
    fi
    exit 1
fi
echo "format_sources.sh : $checked fichier(s) vérifié(s), formatage correct${BASE:+ (lignes changées depuis $BASE)}"
