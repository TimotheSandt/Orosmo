#!/bin/sh
# Met vcpkg au commit épinglé par vcpkg.json (builtin-baseline, tools/vcpkg-baseline.sh), puis construit l'outil vcpkg.
# Usage : sh tools/vcpkg-bootstrap.sh [dossier]      (par défaut : $VCPKG_ROOT, sinon ~/vcpkg)
#
# - dossier absent ou vide : clone superficiel du seul commit épinglé (quelques secondes ; vcpkg lit la baseline dans ce
#   commit, l'historique n'est pas nécessaire) ;
# - clone existant (complet ou superficiel) : récupère le commit s'il manque, puis le sort (HEAD détachée). Un clone
#   complet le reste (pas de --depth).
# Même chemin en CI (Linux, macOS, MSYS2 sous Windows) et en local : les empreintes ABI des paquets, donc les archives
# du cache binaire de vcpkg, ne changent qu'avec la baseline.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
commit=$(sh "$here/vcpkg-baseline.sh")
root=${1:-${VCPKG_ROOT:-$HOME/vcpkg}}
url=https://github.com/microsoft/vcpkg.git

if [ ! -d "$root/.git" ]; then
    if [ -d "$root" ] && [ -n "$(ls -A "$root" 2>/dev/null)" ]; then
        echo "vcpkg-bootstrap: $root exists, is not empty and is not a git clone" >&2
        exit 1
    fi
    mkdir -p "$root"
    git -C "$root" init -q
    git -C "$root" remote add origin "$url"
fi
if ! git -C "$root" cat-file -e "$commit^{commit}" 2>/dev/null; then
    if [ "$(git -C "$root" rev-parse --is-shallow-repository)" = true ] || ! git -C "$root" rev-parse -q --verify HEAD >/dev/null; then
        git -C "$root" fetch -q --depth=1 origin "$commit"
    else
        git -C "$root" fetch -q origin
    fi
fi
git -C "$root" -c advice.detachedHead=false checkout -q "$commit"
echo "vcpkg $commit in $root"
"$root/bootstrap-vcpkg.sh" -disableMetrics
