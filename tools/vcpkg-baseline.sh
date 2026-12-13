#!/bin/sh
# Affiche le commit de vcpkg épinglé par vcpkg.json (champ "builtin-baseline"), seule source de vérité : la CI
# (.github/workflows/*.yml, tools/vcpkg-bootstrap.sh) et l'installation locale (README) clonent vcpkg à ce commit.
# Usage : sh tools/vcpkg-baseline.sh
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
commit=$(sed -n 's/.*"builtin-baseline"[[:space:]]*:[[:space:]]*"\([0-9a-f]\{40\}\)".*/\1/p' "$root/vcpkg.json")
if [ -z "$commit" ]; then
    echo "vcpkg-baseline: no 40-hex builtin-baseline in $root/vcpkg.json" >&2
    exit 1
fi
echo "$commit"
