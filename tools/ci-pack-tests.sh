#!/bin/sh
# CI : archive de l'exécutable des tests construit par `make demo-test TEST_ARGS=--no-run=true`, avec ce qu'il lit à
# l'exécution sous apps/demo/ (lancé depuis ce dossier, comme `make demo-test`) : bin/ (tests, bibliothèques de jeu, de
# scènes et de vues rechargées par les tests), Generated/ (sources .cui générées), orosmo/ (moteur synchronisé : en-têtes,
# outils dont cui ; sans les archives statiques, déjà liées). Les sources (shaders/, res/, tests/) viennent du checkout du job
# qui lance les tests. tar garde les dates : rien n'est recompilé, les tests sont lancés directement (jamais par make).
# Usage : sh tools/ci-pack-tests.sh <archive.tar>
set -eu
out=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
cd "$(dirname "$0")/.."
test -x apps/demo/bin/tests/tests || { echo "ci-pack-tests: apps/demo/bin/tests/tests missing (make demo-test first)" >&2; exit 1; }
tar -cf "$out" --exclude=apps/demo/orosmo/lib --exclude=apps/demo/orosmo/vcpkg_installed \
    apps/demo/bin apps/demo/Generated apps/demo/orosmo
ls -l "$out"
