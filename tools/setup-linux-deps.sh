#!/bin/sh
# Relie les paquets système (apt) au dossier de dépendances lu par les Makefiles : vcpkg_installed/<triplet>/.
#
# Installation complète sous Linux (Ubuntu/Debian), deux commandes :
#   sudo apt install build-essential cmake cargo python3 libstb-dev libshaderc-dev glslc \
#        doctest-dev libfreetype-dev libvulkan-dev vulkan-validationlayers libgl-dev libx11-dev \
#        autoconf autoconf-archive automake libtool pkg-config libwayland-dev libxkbcommon-dev wayland-protocols \
#        libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
#   ~/vcpkg/vcpkg install            # à la racine du dépôt : lit vcpkg.json (sous Linux : glad, glm, msdfgen, GLFW...)
# Le reste est automatique : `make` lance ce script quand le dossier n'est pas encore relié.
#
# vcpkg.json marque stb, freetype, vulkan, shaderc et doctest `"platform": "!linux"` : sous Linux ils viennent
# d'apt, sous Windows/macOS de vcpkg. GLFW vient de vcpkg partout (3.4 et plus, Wayland natif sous Linux : QUESTIONS A67) ;
# glm aussi depuis le 2026-12-11 (même version, 1.0.3, sur toutes les plateformes : G892 ; plus libglm-dev d'apt) ;
# les paquets apt de développement Wayland et X11 ci-dessus servent à le compiler. Ce script ajoute (liens symboliques, rien n'est copié) les paquets apt à
# vcpkg_installed/<triplet>/, sans toucher à ce que vcpkg y a installé.
#
# Repli (ancienne installation « classique » dans $VCPKG_ROOT/installed) : si vcpkg_installed/ ne contient pas glad,
# les paquets glad/msdfgen y sont repris depuis $VCPKG_ROOT/installed/<triplet>.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
VCPKG_ROOT=${VCPKG_ROOT:-$HOME/vcpkg}
TRIPLET=${TRIPLET:-x64-linux}
DEST=${1:-$ROOT/vcpkg_installed/$TRIPLET}
SYSLIB=/usr/lib/$(gcc -dumpmachine)
link() { ln -sfn "$1" "$2/$(basename "$1")"; }

# 1. glad et msdfgen : installés par `vcpkg install` (mode manifeste) ou, à défaut, repris d'une installation classique.
if [ -d "$DEST/include/glad" ] && [ ! -L "$DEST/include/glad" ] && [ -d "$DEST/include/msdfgen" ]; then
    echo "vcpkg (manifeste) : $DEST"
else
    SRC=$VCPKG_ROOT/installed/$TRIPLET
    [ -d "$SRC/include/glad" ] && [ -d "$SRC/include/msdfgen" ] || {
        echo "glad et msdfgen introuvables : lancer 'vcpkg install' à la racine du dépôt ($ROOT) pour installer vcpkg.json" >&2
        exit 1; }
    echo "vcpkg (installation classique $SRC) : repli"
    rm -rf "$DEST"; mkdir -p "$DEST/include" "$DEST/lib"
    for p in "$SRC"/include/*; do link "$p" "$DEST/include"; done
    for p in "$SRC"/lib/*.a; do link "$p" "$DEST/lib"; done
fi

# 2. Paquets apt.
DOCTEST_INC=${DOCTEST_INCLUDE_DIR:-/usr/include/doctest}
[ -f "$DEST/include/GLFW/glfw3.h" ] && [ ! -L "$DEST/include/GLFW" ] && [ -f "$DEST/lib/libglfw3.a" ] || {
    echo "GLFW (vcpkg) introuvable : lancer 'vcpkg install' à la racine du dépôt ($ROOT)" >&2; exit 1; }
# glm vient de vcpkg (avant le 2026-12-11 : lien vers /usr/include/glm d'apt). L'ancien lien est retiré : vcpkg ne peut pas
# installer glm à travers lui (il écrirait dans /usr/include/glm), et il masquerait la version de vcpkg.
if [ -L "$DEST/include/glm" ]; then
    rm -f "$DEST/include/glm" "$DEST/.apt-linked"
    echo "ancien lien include/glm vers apt retiré : $DEST/include/glm" >&2
fi
[ -f "$DEST/include/glm/glm.hpp" ] || {
    rm -f "$DEST/.apt-linked"
    # `vcpkg install` lancé alors que l'ancien lien était en place : il n'a pas pu écrire glm (dossier de root) mais l'a noté comme
    # installé ; le relancer ne fait rien.
    if ls "$(dirname "$DEST")"/vcpkg/info/glm_*_"$TRIPLET".list >/dev/null 2>&1; then
        echo "glm (vcpkg) introuvable, mais noté comme installé : supprimer $(dirname "$DEST") (dossier généré)," \
             "relancer '$VCPKG_ROOT/vcpkg install' à la racine du dépôt ($ROOT), puis make" >&2
    else
        echo "glm (vcpkg) introuvable : lancer '$VCPKG_ROOT/vcpkg install' à la racine du dépôt ($ROOT), puis make" >&2
    fi
    exit 1; }
for f in /usr/include/stb/stb_image.h /usr/include/shaderc/shaderc.hpp /usr/include/freetype2/ft2build.h \
         "$DOCTEST_INC/doctest.h" "$SYSLIB/libshaderc.so"; do
    [ -e "$f" ] || { echo "manquant : $f (paquets apt : voir l'en-tête de ce script)" >&2; exit 1; }
done
mkdir -p "$DEST/include" "$DEST/lib"
for p in /usr/include/shaderc "$DOCTEST_INC"; do link "$p" "$DEST/include"; done
for p in /usr/include/stb/*.h /usr/include/freetype2/*; do link "$p" "$DEST/include"; done   # stb_image.h, ft2build.h, freetype/
for l in libshaderc.so libglslang.a libSPIRV.a libSPIRV-Tools.a libSPIRV-Tools-opt.a; do
    [ -e "$SYSLIB/$l" ] && link "$SYSLIB/$l" "$DEST/lib"
done
# Dans la liste de liens Linux (tools/engine-sdk/engine.mk) ; inclus dans libshaderc.so avec les paquets apt.
[ -e "$DEST/lib/libshaderc_util.a" ] || ar rcs "$DEST/lib/libshaderc_util.a"
touch "$DEST/.apt-linked"
echo "OK : $DEST"
