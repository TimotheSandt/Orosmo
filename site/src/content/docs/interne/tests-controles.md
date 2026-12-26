---
title: "Tests, contrôles et images de référence"
description: "Lancer les tests (unitaires et GPU), les sanitizers et les contrôles du dépôt, produire et comparer des images de référence, et ce que fait la CI."
sidebar:
  order: 8
---

Une modification est terminée quand la compilation passe sans avertissement (`-Werror`), que les tests et les sanitizers
sont verts, que les couches de validation graphique ne signalent rien et que `make check` passe. Cette page donne les
commandes de chaque étape.

## Tests

Les tests utilisent [doctest](https://github.com/doctest/doctest) et sont rangés par module dans `tests/<module>/`
(`tests/core/`, `tests/rhi/`, `tests/renderer/`, `tests/ui/`...). Ils sont compilés dans un seul exécutable, avec les
archives release du moteur.

| Commande | Effet |
| --- | --- |
| `make demo-test` | Tous les tests. |
| `make demo-test-unit` | Seulement ceux qui n'ont besoin ni de GPU ni de fenêtre. |
| `make demo-test-gpu` | Seulement l'intégration graphique (suites de `GPU_TEST_SUITES`). |
| `make demo-test SANITIZE=address,undefined` | Sous ASan et UBSan ; partir d'un arbre propre (`make fclean`). |
| `make cui-test` | Compilateur `.cui` : `cargo test`, entrées invalides, erreurs C++ ramenées au `.cui`. Les tests de l'outil `orosmo` (`cargo test -p orosmo`) en font partie, dont ceux de `orosmo bake` avec un faux jeu (Unix). |
| `make e2e-bake` | M10 L7b : `orosmo bake` de bout en bout sur `tools/e2e/bake/` (projet `--simple` à trois scènes, `tools/e2e_bake.py`) : deux fichiers cuits, mêmes octets au second bake, scène inconnue et scène sans fichier refusées. `make e2e-bake-build` (sous le verrou de compilation), puis `make e2e-bake-run` ; `make e2e-init` fait la même vérification en OpenGL. |
| `make addon-cost` | M11 L8 : le bloom du moteur recopié dans un addon (`tools/addon_cost.py`, projet `build/addon-cost/projet`) ; image, instructions et temps comparés. Demande un GPU que rien d'autre n'occupe ; environ deux minutes après la construction. `ADDON_COST_ARGS="--api vulkan --runs 8"` |
| `python3 -m unittest discover -s tests/tools` | Outils Python (`compare_png.py`, barre de progression...). |

Les suites GPU sont listées dans `GPU_TEST_SUITES` du `Makefile` : `rhi/opengl*`, `rhi/vulkan*`, `rhi/backend*`,
`renderer/*`, `platform/window`, `ui/render`, `app/application-gpu`, `anim/animated-model`, `anim/crowd`, `assets/texture`
et toute suite qui finit par `/gpu`. Une nouvelle suite qui ouvre un périphérique doit y être ajoutée ; dans une suite qui
n'a pas besoin de GPU, un cas qui en ouvre un passe dans `<suite>/gpu` par `TEST_CASE("…" * doctest::test_suite("<suite>/gpu"))`.
`make demo-test-unit` pose `ENGINE_TEST_NO_GPU=1` : les aides de test qui créent un périphérique y échouent
(un appel direct à `rhi::createDevice` n'est pas gardé).

Les options de doctest passent par `TEST_ARGS`, par exemple pour lancer une seule suite :

```bash
make demo-test TEST_ARGS='--test-suite=core/config'
```

| Variable | Effet |
| --- | --- |
| `ENGINE_TEST_BACKENDS=opengl,vulkan` | Backends testés par les suites communes ; sans elle, tous ceux qui sont compilés. |
| `ENGINE_TEST_REQUIRE_GPU=1` | Un test GPU sans pilote échoue au lieu d'être sauté (utilisé en CI). |
| `ENGINE_TEST_NO_GPU=1` | Une aide de test qui crée un périphérique échoue (posée par `make demo-test-unit`). |
| `LIBGL_ALWAYS_SOFTWARE=1` | Force le rendu logiciel de Mesa (llvmpipe), comme en CI. |
| `OROSMO_TEST_FAST=1` | Les cas qui ne font que mesurer un coût (temps GPU affichés, sans seuil) prennent moins d'images ; ce qu'ils vérifient ne change pas (posée en CI). |

Sous Linux sans affichage, les tests GPU tournent sous Xvfb :

```bash
LIBGL_ALWAYS_SOFTWARE=1 ENGINE_TEST_REQUIRE_GPU=1 xvfb-run -a -s "-screen 0 1280x720x24" make demo-test
```

### Écrire un test

Un test vérifie un comportement observable et, pour le GPU, finit par `CHECK(device->validationErrorCount() == 0)`. Les
aides de `tests/support/` évitent les comportements indéfinis sur un `Result` :

```cpp
#include "support/result_support.hpp"

auto r = config.parseArgs({"--window.width", "wide"});
CHECK((tests::errorOf(r) == ErrorCode::kParse));        // échoue proprement si r est un succès
auto value = tests::valueOf(config.get<int>("window.width"));   // REQUIRE avec le message d'erreur
```

Un test GPU propre à un backend se saute si le backend n'est pas compilé ou n'a pas de pilote
(voir [Ajouter un backend](/interne/ajouter-un-backend/#tester)). Une capacité optionnelle absente (calcul, minuteries)
saute aussi le test qui en dépend, en le disant.

## Contrôles du dépôt

```bash
make check
```

Lance `check-repo` (binaires suivis, collisions de casse, CRLF, marqueurs de conflit de fusion), `check-layers` (dépendances entre couches), `check-api`
(isolation des API graphiques) et `check-headers` (chaque en-tête public se compile seul). Détail :
[Couches et modules](/interne/couches/#contrôles-automatiques).

Formatage : `sh tools/format_sources.sh` formate tout `include/`, `src/` et `tests/` (clang-format requis) ;
`sh tools/format_sources.sh --check [--base <rev>] [fichiers]` vérifie sans rien écrire (code 1 si un fichier est à formater,
2 si clang-format manque). Tout l'arbre est formaté par clang-format 19.1.1 depuis le reformatage de M10 bis (G1260) : la CI
vérifie tous les fichiers et bloque la PR si l'un d'eux ne l'est pas. Prenez la même version majeure (19 ; Ubuntu 24.04 :
`apt install clang-format-19`), une autre version peut formater autrement. Avec `--base <rev>`, seules les lignes changées
depuis `<rev>` comptent ; pour formater seulement ces lignes : `git clang-format --binary clang-format-19 <rev>`.

## Images de référence

La démo sait capturer ses images sans intervention : `scene.png` (la scène 3D) et `ui.png` (l'image finale avec
l'interface).

```bash
apps/demo/bin/debug/main --api opengl --headless --capture /tmp/out --capture-frames 5
python3 tools/compare_png.py docs/BASELINE/reference/scene-opengl-demo-1280x720.png /tmp/out/scene.png \
    --tolerance 8 --max-diff-percent 2 --diff-out /tmp/out/diff.png
```

| Option de `compare_png.py` | Défaut | Effet |
| --- | --- | --- |
| `--tolerance T` | 0 | Écart maximal par canal (0-255) ; un pixel diffère si un canal dépasse `T`. |
| `--max-diff-pixels N` | 0 | Nombre de pixels différents toléré. |
| `--max-diff-percent P` | — | Même limite, en pourcentage. |
| `--diff-out FICHIER` | — | Image des écarts : noir = identique, rouge = écart amplifié. |

Le script sort avec 1 si les tailles diffèrent ou si la limite est dépassée (ligne `DIFFERENT`), 0 sinon. Les références
sont dans `docs/BASELINE/reference/` (scène de la démo, ombres, post-traitements, scène mixte, éclairage avancé). La tolérance 8 / 2 % est
celle de llvmpipe contre un GPU matériel. En CI (tâche « Linux x64 (build, checks, capture) »), la comparaison de
`scene-opengl-demo` est bloquante, comme celles de `make demo-capture`.

| Commande | Effet |
| --- | --- |
| `make demo-capture` | Captures sans fenêtre de la démo (HUD, chaque onglet, thèmes, menus, post-traitements, scène animée) ; compare les ombres, la scène mixte, l'éclairage avancé (`--scene lighting`), les post-traitements, l'ombre tramée et l'anneau de focus à leurs références. |
| `make demo-vulkan-check` | `tools/demo_parity.py` : chaque cas en OpenGL puis en Vulkan, `scene.png` et `ui.png` comparés, et 0 message de validation Vulkan exigé. `FULL=1` ajoute les cas de `demo-capture`. |

Les mesures de performance comparées se font avec `tools/perf_compare.py` ([Mesurer](/guides/noyau/profilage/)). Le coût GPU de
chaque effet de M10 se mesure avec `tools/lighting_costs.py` (M10 L9) : la scène `--scene lighting` de la démo, avec tous les
effets puis sans chacun, sous Vulkan et OpenGL, médiane de plusieurs exécutions, deux tableaux Markdown par backend
(`--baked` ajoute l'éclairage précalculé ; tests de l'analyse : `tests/tools/test_lighting_costs.py`). Le test
`tests/apps/demo_lighting_scene_tests.cpp` (suite `apps/demo-lighting/gpu`) vérifie que chaque effet éteint change l'image
ou retire sa passe.

## Intégration continue

`.github/workflows/ci.yml` à chaque PR et à chaque poussée sur `dev`. Une PR (ou une poussée) qui ne change que `site/`, le
Markdown de `docs/` (hors `docs/BASELINE/`) ou le Markdown de la racine ne lance que les contrôles du dépôt (tâche « Docs only ») :

| Tâche | Contenu |
| --- | --- |
| Format (clang-format 19) | clang-format 19 (paquet d'Ubuntu 24.04, 19.1.1) sur tous les fichiers C++ de `include/`, `src/` et `tests/` : `sh tools/format_sources.sh --check --clang-format clang-format-19`. Bloquant depuis le reformatage de l'arbre (G1260, A164 point 3) : un fichier mal formaté fait échouer le run ; pas encore un contrôle requis des règles de branche. Sauté pour un changement de documentation seule. |
| Linux x64 (build, checks, capture) | `make check`, build debug `-Werror`, `make cui-test`, capture et comparaison à la référence, capture sans fenêtre identique à la capture fenêtrée, tests Python, `make demo-capture`, `make demo-vulkan-check` (parité Vulkan / OpenGL, validation Vulkan à zéro message), `make e2e-init` (paquet avec `deps/` extrait en lecture seule, `orosmo init`, compilation sans vcpkg, lancement). |
| Linux x64 (tests build), puis (tests, …) | L'exécutable des tests (release) est compilé **une fois**, publié en artefact, puis lancé en cinq parties parallèles (Mesa llvmpipe et lavapipe sous Xvfb) ; la tâche « Linux x64 (build, tests, checks, capture) » n'est verte que si tout l'est. |
| Linux x64 ASan + UBSan | Même schéma : une compilation sous sanitizers, les mêmes cinq parties ; « Linux x64 (ASan + UBSan tests) » agrège. |
| Linux x64 TSan | `make demo-test-unit SANITIZE=thread`. |
| Linux arm64 | Build debug et `make demo-test`, d'un seul tenant (~35 min) : sur les PR vers `dev` ou `main`, les poussées sur `dev` et à la demande seulement (pas sur les PR vers un jalon). Contrôle requis de `main` : une PR vers `main` l'exécute (sauf contenu déjà validé par un push `dev` ou docs seules ; après un changement de base, fermer puis rouvrir la PR). |
| Windows x64 (MinGW), macOS arm64 | Build debug et `make demo-test` par vcpkg, `make e2e-init` sans lancement graphique (`E2E_RUN_GRAPHICS=0`) ; bloquants. Sans `ENGINE_TEST_REQUIRE_GPU`, un test GPU sans pilote y est sauté. |
| macOS x64 (Intel) | Comme macOS arm64, sur les poussées sur `dev` et à la demande seulement (pas sur les PR) ; `main` est couvert par `build-engine.yml`. |
| Linux x64 clang 19 | Build debug et compilation des tests (release, sans les lancer) avec clang 19 du paquet d'Ubuntu 24.04 (`clang-19`), `-Werror` : le code propre à Linux, que macOS ne compile pas, passe aussi par clang. Poussées sur `dev` et à la demande seulement, jamais sur les PR ; bloquant (un échec rend le run rouge) depuis ses premiers passages verts, mais pas un contrôle requis. |

Les cinq parties sont décrites une seule fois dans `.github/test-parts.json` (filtres doctest `--test-suite`, `--test-case` et
leurs `-exclude`) : `renderer/*` en deux, les autres suites, puis `app/simple/gpu` en deux. Avant de publier l'exécutable,
`tools/check_test_parts.py` liste les cas avec les filtres de chaque partie et échoue si un cas n'est dans aucune partie ou dans
deux : une nouvelle suite ne peut pas être oubliée.

### Rapports de performance

`.github/workflows/perf.yml`, à chaque poussée sur `dev` et sur `main` et à la demande (jamais sur une PR ; pas pour une poussée
qui ne change que le site ou du Markdown) : build release, puis `tools/ci-perf-reports.sh` écrit le rapport `--perf-report` de
six configurations de la démo (`default` sans interface et avec le HUD, `mixed`, `valley`, `anim`, `lighting`), sous OpenGL
(llvmpipe) et Vulkan (lavapipe), sans fenêtre, en 1280 × 720. Les tableaux de `tools/perf_report.py` s'affichent sur la page du
run ; les JSON sont dans l'artefact `perf-reports-linux-x64-mesa` (90 jours). **Aucun seuil** : la tâche n'échoue que si la démo
plante ou n'écrit pas son rapport. Les temps viennent du processeur du runner, qui change d'un run à l'autre : on les compare
entre runs de ce workflow, à processeur égal, jamais avec les budgets mesurés sur un vrai GPU (`docs/PERF_BUDGETS.md`, section
« Rapports de la CI »). En local : `make all-release && sh tools/ci-perf-reports.sh build/perf-reports`.

### Caches

- **vcpkg épinglé** : `vcpkg.json` porte `builtin-baseline` ; la CI et l'installation locale clonent vcpkg à ce commit
  (`tools/vcpkg-bootstrap.sh`). Les archives binaires de vcpkg ont une entrée par triplet et par version des dépendances.
- **ccache** : une entrée par job et par branche (`.github/actions/ccache-save` remplace l'entrée de la branche à chaque run).
- **Préchauffage** (`cache-warmup.yml`) : à chaque poussée sur un jalon (`milestone/**`), les dépendances puis la compilation
  seule de chaque job, pour que la première CI d'une PR vers ce jalon trouve vcpkg et ccache ; sur `dev`, les dépendances.
- **Nettoyage** (`cache-cleanup.yml`) : les entrées d'une PR à sa fermeture ; chaque jour, celles des PR fermées, des branches
  supprimées et des anciennes clés ; le budget restant (10 Go au plus pour le dépôt) est affiché par branche.

Les pilotes logiciels de la CI n'ont pas toutes les capacités d'un GPU : un test qui ne passe qu'en CI se reproduit avec la
même version de Mesa et `LIBGL_ALWAYS_SOFTWARE=1`. Le GPU, le pilote et les mesures de référence sont notés dans
`docs/BASELINE/`.

## Limites

- La comparaison OpenGL/Vulkan est automatisée (`make demo-vulkan-check`, lancée par la CI Linux), mais une seule référence
  OpenGL sert aux deux backends et la comparaison ne fait pas partie de `make demo-test`.
- Les tests graphiques et les captures ne tournent en CI que sous Linux.
- Metal n'est pas testé (backend absent).

## Voir aussi

- [Ajouter un backend](/interne/ajouter-un-backend/)
- [Couches et modules](/interne/couches/)
- [Make, engine.mk et CMake](/reference/construction/)
