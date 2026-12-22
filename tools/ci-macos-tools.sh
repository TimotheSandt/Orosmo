#!/bin/sh
# CI : outils de compilation sur les runners macOS (ci.yml, cache-warmup.yml, build-engine.yml), arm64 et Intel.
#
# Usage : sh tools/ci-macos-tools.sh [--ccache]
#
# Homebrew ne construit plus de bouteilles (bottles) pour macOS Intel x86_64 depuis septembre 2026 : sur `macos-15-intel`,
# `brew install ninja cmake zip ccache` recompilait cmake (mise à jour) et les 15 dépendances de ccache depuis les sources
# et dépassait les 100 minutes du job (G1252). On garde donc les outils déjà présents sur l'image (ninja, cmake, zip
# du système) et on n'appelle brew que pour un outil absent. ccache vient du binaire universel (x86_64 + arm64) publié
# par le projet ccache, version et somme SHA-256 épinglées ci-dessous.
#
# Avec --ccache, le script crée aussi les lanceurs (liens cc, c++, clang, clang++, gcc, g++ vers ccache) dans
# $HOME/ccache-wrappers, qui remplace le libexec de Homebrew : les workflows mettent ce dossier en tête du PATH pour que
# les recettes du moteur ($(CC), $(CXX)) passent par ccache sans toucher aux Makefiles.
set -eu

CCACHE_VERSION=4.14.4
CCACHE_SHA256=de1429cbcd37d761c5b01153aa99f6f7df7b9a6796d0bd6661bea72782954c72

export HOMEBREW_NO_AUTO_UPDATE=1
export HOMEBREW_NO_INSTALLED_DEPENDENTS_CHECK=1

for tool in ninja cmake zip; do
    if command -v "$tool" >/dev/null 2>&1; then
        echo "$tool : déjà présent ($(command -v "$tool"))"
    else
        brew install "$tool"
    fi
done

if [ "${1:-}" = "--ccache" ] && ! command -v ccache >/dev/null 2>&1; then
    dir=$(mktemp -d)
    archive="$dir/ccache.tar.gz"
    curl -fsSL --retry 3 -o "$archive" \
        "https://github.com/ccache/ccache/releases/download/v$CCACHE_VERSION/ccache-$CCACHE_VERSION-darwin.tar.gz"
    echo "$CCACHE_SHA256  $archive" | shasum -a 256 -c -
    tar -xzf "$archive" -C "$dir"
    sudo mkdir -p /usr/local/bin
    sudo install -m 0755 "$dir/ccache-$CCACHE_VERSION-darwin/ccache" /usr/local/bin/ccache
    rm -rf "$dir"
fi

if [ "${1:-}" = "--ccache" ]; then
    ccache_bin=$(command -v ccache)
    wrappers="$HOME/ccache-wrappers"
    mkdir -p "$wrappers"
    for compiler in cc c++ clang clang++ gcc g++; do
        ln -sf "$ccache_bin" "$wrappers/$compiler"
    done
    ccache --version | head -n 1
    echo "lanceurs ccache : $wrappers"
fi
cmake --version | head -n 1
ninja --version
