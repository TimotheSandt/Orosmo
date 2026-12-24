# M10 bis : finition du rendu (`dev` → `main`, `v0.10.0`)

## Résumé

Jalon M10 bis de `docs/05`, développé sur `milestone/M10bis` un lot par PR (#96 à #158), fusionné dans `dev` par la PR #159, corrigé
après l'essai de l'auteur (#161 à #185), puis accéléré (#186 à #212) ; `make run` transmet ses options (#214). Le rendu gagne le verre, le vernis, le tissu et le relief, la
profondeur de champ, le flou de mouvement, la résolution dynamique, FSR1, le TAAU, le SMAA complet, la transparence indépendante de
l'ordre, plusieurs grilles de sondes, les lightmaps tracées sur le GPU et l'accès au ray tracing matériel depuis le RHI. Une image de
jeu complète demande trois fois moins de temps GPU qu'avant le travail de performance. Notes complètes : `docs/releases/M10bis.md`.

## Contenu

- **Matériaux** : transmission, volume, indice de réfraction, vernis, tissu, relief simulé, lus dans les fichiers glTF et `*.object.json`
  (L3, L8, L9) ; verre dans l'API simple (L20).
- **Image** : profondeur de champ et flou de mouvement (L2), résolution dynamique (L4), FSR1 (L4b), TAAU (L13), SMAA complet (L6),
  transparence indépendante de l'ordre (L5) ; dans l'API simple aussi (#177).
- **Éclairage** : jusqu'à 8 volumes et 4 cascades de sondes (L12), fondu des cascades et ombres de contact (L11), lightmaps sur le GPU
  (L14), réflexions écran sans traînées (#174, #211).
- **Ray tracing** : *ray queries* sous Vulkan dans le RHI (L1), tracé logiciel de repli (L7) ; aucun effet du moteur ne s'en sert, sauf le
  traceur de lightmaps.
- **Modèles** : LOD des modèles animés et des foules (#167) ; copies partagées et dessins identiques regroupés (#207).
- **Performances** : `--perf-report`, `Game::setPerfReport`, page du site « Coût des effets », `docs/PERF_BUDGETS.md`.
- **Outils et CI** : démo à télécharger (Linux x64, Windows x64), `orosmo init -C`, `orosmo build --name`, clang et formatage bloquants.

| Image entière, temps GPU (Intel Arc, 1430 × 1683, Vulkan, release) | `dev` après #192 | Maintenant |
| --- | ---: | ---: |
| Image de jeu complète | 23,02 ms | 7,91 ms |
| 100 lumières ponctuelles, éclairage global, ombres | 29,86 ms | 4,29 ms |
| 1000 personnages, éclairage global, ombres | 38,14 ms | 5,31 ms |

## Identifiants

`docs/02` (157 lignes suivies) : **Fait 105, Partiel 19, Absent 33** (`v0.9.0` : 70, 48, 32 sur 150). REN-15 et REN-16
(**Partiel**) et REN-43 attendent la confirmation de l'essai de l'auteur (A166).

## Changements à connaître

- **Réglages par défaut** (A165) : dans l'API simple, les lumières sans ombre sont calculées à demi-résolution quand elles sont
  nombreuses ; le TAA lit la profondeur de la scène ; `stableClip` et `SmaaSettings::onOutput` allumés. L'image de ces effets change un peu.
- **Dossiers renommés** (#171) : `src/ThirdParty/` devient `src/third_party/` ; dossiers de la démo en snake_case.
- **Éclairage cuit** (#168) : un `.oglight` cuit avant avec un modèle décrit par un fichier d'objet est à recuire.
- **OpenGL** (#170) : un dessin dont une liaison manque est refusé, comme sous Vulkan.
- **Release** : deux archives de plus (la démo) ; la release attend l'essai de l'archive Linux sur une machine neuve.

## Commande de démo

```bash
make all-debug
make run ARGS="--scene lighting"                                  # touches 1 à 7 : un effet chacun ; 8 : résolution dynamique
apps/demo/bin/debug/main --upscale taau --render-scale 0.5
make all-release && apps/demo/bin/release/Orosmo --scene lighting # vitesse réelle
```

## Tests

Linux x64, Pop!_OS 24.04 (base Ubuntu 24.04), g++ 13.3, Intel Arc intégré (Mesa 26.1.6), OpenGL 4.6 et Vulkan, depuis un **clone propre** de
`docs/M10bis-release` (`e763fc71` : `dev` à `cdccd2b1` plus la version 0.10.0 ; les commits suivants ne touchent que la documentation, le
site et des règles de Makefile, #214), vcpkg épinglé :

| Contrôle | Résultat |
| --- | --- |
| `make all-debug`, `make all-release` | OK, **0 avertissement** (`-Wpedantic -Werror`) |
| Suites sans GPU (`make demo-test-unit`) | **843 / 843 cas**, 808 377 assertions |
| Suites graphiques (`make demo-test-gpu`) | **942 / 942 cas**, 2 163 233 assertions ; les 23 cas « GPU lightmapper » et « GPU cost » laissés à la CI |
| `make demo-vulkan-check` | OK : Vulkan égal à OpenGL dans la tolérance, validation Vulkan à 0 message |
| `make check` | OK (couches, isolation des API, 194 en-têtes autonomes, calcul déterministe, jeu statique) |
| `make cui-test` | OK (18 cas d'erreur, 0 échec) |
| `python3 -m unittest discover -s tests/tools` | 68 tests OK |
| `make e2e-init E2E_RELOAD_MAX=60` | OK (paquet, `orosmo init`, build, cuisson, CMake) ; logique de jeu rechargée en 1,92 s |
| `make e2e-init` (limite 5 s) | **échoue** : projet `--simple` rechargé en 6,55 s, puis 6,47 s (G1497) |

Le rechargement d'un projet `--simple` dépassait déjà 5 s à la version 0.9.0 sur cette machine. Compiler `<orosmo/orosmo.hpp>` seul prend
3,9 s contre 3,4 à 3,5 s avec les en-têtes de `v0.9.0`, mesurés à la suite : une partie vient du jalon, le reste de la machine (G1497).

CI de `dev` après #214 (`eaaeee0c`, run `51578570001`, même code moteur) : verte. Suite complète, ASan + UBSan et TSan sous Linux x64 ;
build avec Clang 19 ; build et tests sous Linux arm64, Windows (MinGW), macOS arm64 et x64 ; formatage.

## Non prouvé

Un seul GPU (Intel Arc, Mesa) et Mesa 25.2.8 en CI ; Windows et macOS par la CI seulement ; archive Windows de la démo construite,
jamais lancée (G1236) ; pas d'archive macOS (G1235) ; TAAU jugé sur des images, pas en jeu. Liste complète : `docs/GAPS.md`, G1015 à G1496.

## À décider

- **G1497** : alléger l'en-tête de l'API simple pour revenir sous 5 s, ou relever la limite.
- **REN-15, REN-16, REN-43** : essai de l'auteur à confirmer (commandes dans `docs/QUESTIONS.md`, A166).
- Ajouter ou non le job « Format » aux contrôles requis du ruleset.

🤖 Generated with [Claude Code](https://claude.com/claude-code)
