---
title: État du moteur
description: Ce qui est livré, partiel ou absent dans la version 0.9.0, par section de la checklist, avec où trouver les preuves.
sidebar:
  order: 3
---

Cette page résume l'état à la version 0.9.0 (jalon M10, éclairage avancé, après l'API simple et la `v0.8.0`). La référence est le dépôt :

- [`docs/02-CHECKLIST_FONCTIONNALITES.md`](https://github.com/TimotheSandt/Orosmo/blob/dev/docs/02-CHECKLIST_FONCTIONNALITES.md) : un identifiant par fonction, avec son critère d'acceptation ;
- [`docs/STATUS.md`](https://github.com/TimotheSandt/Orosmo/blob/dev/docs/STATUS.md) : l'état de chaque identifiant et sa preuve (fichier, symbole, test) ;
- [`docs/GAPS.md`](https://github.com/TimotheSandt/Orosmo/blob/dev/docs/GAPS.md) : ce qui manque et les limites connues.

Un identifiant n'est « Fait » que s'il a un test automatisé ou une commande de démo, et le résultat de ce test.

:::note
Lire les identifiants : `REN-…`, `RHI-…`, `PLAT-…`, `ASSET-…`, `ANIM-…`, `UI-…` et leurs semblables sont les lignes de la
checklist (`docs/02`). `Gnnn` est une limite connue dans `docs/GAPS.md`. `Ann` est une décision ou une question dans
`docs/QUESTIONS.md`. `Mn` est un jalon du plan (`docs/05`) : M8 est la scène, la simulation et la logique de jeu
rechargeable (livré en `v0.7.0`) ; M9, macOS et Metal ; M10, l'éclairage avancé ; M11, les modules et addons.
:::

## Décompte par section

169 identifiants. Les états sont Fait, Partiel et Absent, plus trois cas : Archivé (retiré du dépôt principal et conservé
sur une branche), Hors moteur (ne sera pas dans le moteur) et Incompatible (existe mais viole l'architecture).

| Section | Identifiants | Fait | Partiel | Absent | Autres |
|---|---|---|---|---|---|
| A. Noyau (`core`) | 13 | 10 | 3 | 0 | |
| B. Plateforme et entrées | 5 | 0 | 5 | 0 | |
| C. Couche graphique (RHI) | 19 | 7 | 10 | 2 | |
| D. Rendu 3D | 43 | 21 | 14 | 8 | |
| E. Rendu 2D et mélange 2D/3D | 7 | 5 | 0 | 2 | |
| F. Contenu et animation | 12 | 8 | 1 | 3 | |
| G. Terrain et monde | 14 | 0 | 0 | 0 | 9 archivés, 5 hors moteur |
| H. Scène et simulation | 6 | 4 | 0 | 0 | 2 hors moteur |
| I. Interface et langage `.cui` | 13 | 9 | 4 | 0 | |
| J. Logique de jeu rechargeable | 7 | 7 | 0 | 0 | |
| K. Voxels et ray tracing | 5 | 1 | 0 | 4 | |
| L. Outils, qualité, construction | 11 | 1 | 8 | 0 | 2 archivés |
| M. Modules et addons | 9 | 0 | 0 | 9 | |
| N. Site et déploiement | 5 | 1 | 3 | 1 | |
| Total | 169 | 74 | 48 | 29 | 11 archivés, 7 hors moteur |

## Jalons livrés

| Jalon | Contenu | Version |
|---|---|---|
| M00, audit, M0 | nettoyage du dépôt, audit, base solide (tests, sanitizers, contrôles de couches) | |
| M1, M1 bis | noyau `core`, remise en ordre des couches | |
| M2 | RHI et backend OpenGL, pipeline de shaders, couche de rendu, plateforme | |
| M3, M3 bis | interface `orosmo::ui`, cœur générique distribuable, outil `orosmo init` | `v0.3.1` (première release) |
| M4, 0.4.1 | backend Vulkan, `orosmo doctor`, support CMake | `v0.4.0`, `v0.4.1` |
| M5 | cœur du rendu : graphe de passes, forward+, ombres, HDR, post-traitements, anticrénelage, culling GPU, 2D | `v0.5.0` |
| M6 | import et export glTF 2.0, textures et KTX2, cuisson de maillages, matériaux PBR, éclairage par environnement, skinning GPU, machine à états, courbes, foules | `v0.6.0` |
| M14 | ce site | |
| SDK | installeur, outil `orosmo` (install, build, run, migrate…), moteur précompilé avec ses dépendances (`deps/`), installé une fois par machine (A76) | `v0.6.2` |
| M8 | scène (entités, sauvegarde), simulation à pas fixe rejouable et son thread, logique de jeu et vues rechargées à chaud, navigation au clavier et à la manette, outils de debug, façade `app::Application`, API de rendu et de contenus simplifiées | `v0.7.0` |
| API simple | jeux écrits en scènes avec `oro::Game` et `oro::Scene` : formes, lumières et lueur, ombres, actions, son, objets et groupes en fichiers, préparation et chargement en arrière-plan, scènes modifiées en direct, animations, calcul sur le GPU (lots API-01 à API-42) | `v0.8.0` |
| M10 | éclairage avancé : ombres des lumières ponctuelles et des projecteurs larges, pénombre variable, ombres dédiées sous toutes les lumières et ombres des foules, lumières de surface, objets lumineux qui éclairent, réflexions écran, éclairage global par sondes et sondes de reflet, éclairage précalculé (sondes cuites, lightmaps, `orosmo bake`), démo `--scene lighting` et coût GPU par passe | `v0.9.0` |

Notes détaillées de chaque jalon : `docs/releases/`. Le jalon M7 a été supprimé (le moteur reste générique) et son numéro
n'est pas réattribué.

## Ce qui marche, avec preuve

Chaque ligne cite l'identifiant de la checklist.

- Noyau : journal avec pile d'appels, tâches, allocateurs, configuration, temps à pas fixe, événements, réflexion et
  sérialisation (CORE, 10 sur 13).
- RHI : Vulkan 1.3 et OpenGL 4.3 derrière une interface commune, compute, rendu vers plusieurs cibles, dessin indirect.
- Rendu 3D : graphe de passes et plugins, forward+, ombres en cascade avec cache (qui suit la caméra, fondu entre cascades et ombres de contact : REN-08, M10 bis L11), HDR et bloom, instancing, culling CPU et GPU, LOD, transparents triés, matériaux PBR, éclairage par environnement (REN-10, REN-13) ; lumières de surface (REN-42) et objets lumineux qui éclairent (REN-43, M10).
- Rendu 2D : sprites en lots, caméra 2D, formes, texte, mélange 2D/3D.
- Contenu : glTF 2.0 en lecture et en écriture (ASSET-01), textures sRGB ou linéaires (ASSET-02), KTX2 (ASSET-03), cuisson de
  maillages (ASSET-04).
- Animation : skinning GPU (ANIM-01), clips et machine à états (ANIM-02), courbes de propriétés (ANIM-03), foules (ANIM-04).
- Interface : widgets, mise en page, vues `.cui` compilées en C++, thèmes JSON rechargés à chaud ; vues `.cui` rechargées
  en développement (UI-08), navigation au clavier et à la manette (UI-09), outils de debug et inspecteurs (UI-04, UI-10).
- Scène et simulation : entités, composants et hiérarchie (ECS-01, ECS-02), sauvegarde JSON et MessagePack (ECS-03),
  simulation à pas fixe rejouable avec thread optionnel (SIM-01).
- Logique de jeu : bibliothèque rechargée sans perte d'état, migration des composants, gestionnaires par nom, paramètres
  JSON, construction incrémentale, version finale statique (GAME-01 à GAME-07). Façade `app::Application`.
- Outillage : installeurs, `orosmo install`, `init`, `update`, `migrate`, `build`, `run`, `doctor`, paquet avec `deps/`, `engine.mk` et `OrosmoConfig.cmake` (`make e2e-init`). Windows et macOS non essayés (G216).

## Partiel

- Plateformes (PLAT-01 à 05) : manettes limitées à la navigation de l'interface (PLAT-03, G223) ; Windows et macOS sont compilés par la CI mais pas vérifiés pour le code récent ;
  `--headless` n'est vérifié que sous Linux ; pas de composition IME (G107).
- RHI : Vulkan n'est vérifié que sous Linux avec un GPU (G142) ; Metal est reconnu mais refusé.
- Rendu : anticrénelage FXAA, SMAA 1x complet (diagonales, coins, seuil prédiqué ; M10 bis L6) et TAA livrés, MSAA absent (REN-19) ; projecteurs testés comme des sphères dans les grappes du forward+ (REN-05, G166) ; variantes de matériaux sans constantes de
  spécialisation (REN-11, A71), imposteurs (REN-31) ; réflexions et éclairage global (REN-15 : réflexions écran et éclairage global par sondes du jalon M10, à valider ; limites G960 à G968) ;
  ombres avancées (REN-09 : ponctuelles, projecteurs larges et pénombre variable faits en M10, ombres d'horizon du terrain absentes) ; éclairage
  précalculé (REN-16 : sondes cuites, lightmaps et `orosmo bake` du jalon M10, à valider ; limites G970 à G1094).
- Assets : le rechargement à chaud ne concerne que les textures, pas les modèles glTF (ASSET-05, G200) ; pas d'exécutable de cuisson.
- Interface : thèmes avec des tailles encore en dur dans certains widgets (UI-07), rendu économe sans cache par couche (UI-13).
- Outils (TOOL-03, TEST, DOC-01, BLD-01, BLD-02) : le parcours est vérifié sous Linux seulement.
- Ray tracing (EXT-03, M10 bis lot L1) : structures d'accélération et ray queries matérielles dans le RHI, Vulkan seulement et
  à la demande ([RHI](/interne/rhi/#ray-queries-et-structures-daccélération)) ; le repli logiciel et le guide d'addon viendront au lot L7.

## Absent

- Rendu : occlusion ambiante, ciel, brouillard, nuages, eau, particules, décalques, réfraction, transparence indépendante de
  l'ordre (REN-14, REN-24 à REN-27, REN-33, REN-38, REN-40). Plusieurs sont prévus
  comme modules préinstallés (M13).
- 2D : cartes de tuiles, éclairage 2D (R2D-04, R2D-07).
- Contenu : import OBJ, cinématique inverse, morph targets, retargeting (ASSET-06, ANIM-05, ANIM-06).
- Backend Metal (RHI-13), transferts asynchrones (RHI-19).
- Voxels et ray tracing (EXT-01 à EXT-05) : hors du plan du moteur, sauf l'accès au ray tracing matériel dans le RHI (EXT-03,
  jalon M10 bis) ; l'auteur écrira les voxels et un rendu en ray tracing comme addons.
- Modules, addons et registre (MOD-01 à MOD-09).

Le réseau est hors périmètre pour l'instant. Un éditeur de scènes est prévu en fin de plan (jalon M16). Le son existe dans
l'API simple (fichiers WAV, MP3, FLAC et OGG, sons 3D, musique), sans ligne de la checklist et pas encore écouté en fenêtre.

## Ce site

Le site est le jalon M14 (WEB-01 Fait ; WEB-02 à WEB-04 Partiel). Il est construit en CI à chaque PR qui touche `site/` ;
rien n'est encore publié, car la publication attend un tag `v*` sur `main` et le choix d'un hébergement (G203, G204).
