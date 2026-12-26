---
title: État du moteur
description: Ce qui est livré, partiel ou absent, par section de la checklist, avec où trouver les preuves.
sidebar:
  order: 3
---

Cette page résume l'état du moteur à la version 0.11.0 (jalon M11, modules et addons). La passe de confirmation de M10 bis
(lot L19, 2026-12-13) a relu chaque ligne contre le code, et celle de M11 les lignes des modules : aucune ligne « Fait » sans preuve. Les réponses de l'auteur
(A162 à A164) sont appliquées ; les réflexions et l'éclairage global (REN-15), l'éclairage précalculé (REN-16) et les objets
lumineux (REN-43) attendent encore son essai. La référence est le dépôt :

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

177 identifiants. Les états sont Fait, Partiel et Absent, plus trois cas : Archivé (retiré du dépôt principal et conservé
sur une branche), Hors moteur (ne sera pas dans le moteur) et Incompatible (existe mais viole l'architecture). Une ligne
« Fait, limite justifiée » compte comme Fait : une partie du critère est écartée exprès, avec sa raison et son renvoi à
`docs/GAPS.md` (voir [Limites justifiées](#limites-justifiées)).

| Section | Identifiants | Fait | Partiel | Absent | Autres |
|---|---|---|---|---|---|
| A. Noyau (`core`) | 13 | 10 | 3 | 0 | |
| B. Plateforme et entrées | 5 | 0 | 5 | 0 | |
| C. Couche graphique (RHI) | 19 | 13 | 4 | 2 | |
| D. Rendu 3D | 48 | 34 | 2 | 12 | |
| E. Rendu 2D et mélange 2D/3D | 7 | 5 | 0 | 2 | |
| F. Contenu et animation | 13 | 9 | 1 | 3 | |
| G. Terrain et monde | 14 | 0 | 0 | 0 | 9 archivés, 5 hors moteur |
| H. Scène et simulation | 6 | 4 | 0 | 0 | 2 hors moteur |
| I. Interface et langage `.cui` | 13 | 12 | 1 | 0 | |
| J. Logique de jeu rechargeable | 7 | 7 | 0 | 0 | |
| K. Voxels et ray tracing | 5 | 1 | 0 | 4 | |
| L. Outils, qualité, construction | 11 | 6 | 3 | 0 | 2 archivés |
| M. Modules et addons | 11 | 7 | 0 | 4 | |
| N. Site et déploiement | 5 | 4 | 0 | 1 | |
| Total | 177 | 112 | 19 | 28 | 11 archivés, 7 hors moteur |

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
| M10 bis | finition du rendu : ray tracing matériel accessible depuis le RHI, verre, vernis, tissu et relief, profondeur de champ, flou de mouvement, résolution dynamique, FSR1, TAAU, SMAA complet, transparence indépendante de l'ordre, plusieurs grilles de sondes, lightmaps sur le GPU, LOD animé, démo à télécharger ; [coût de chaque effet](/guides/rendu-3d/cout-des-effets/) mesuré et réduit | `v0.10.0` |
| M11 | modules et addons : `module.json`, `orosmo addon add`, `update`, `remove`, `pack`, compilation et branchement automatiques, module `film-grain`, modèles de départ `minimal`, `starter`, `demo` et les vôtres, [guide d'un addon de rendu](/guides/avance/addon-de-rendu/) | `v0.11.0` |

Notes détaillées de chaque jalon : `docs/releases/`. Le jalon M7 a été supprimé (le moteur reste générique) et son numéro
n'est pas réattribué.

## Ce qui marche, avec preuve

Chaque ligne cite l'identifiant de la checklist.

- Noyau : journal avec pile d'appels, tâches, allocateurs, configuration, temps à pas fixe, événements, réflexion et
  sérialisation (CORE, 10 sur 13).
- RHI : Vulkan 1.3 et OpenGL 4.3 derrière une interface commune, compute, rendu vers plusieurs cibles (jusqu'à 8, OpenGL et Vulkan : RHI-15), copie de texture à texture (RHI-05), dessin indirect.
- Rendu 3D : graphe de passes et plugins, forward+, ombres en cascade avec cache (qui suit la caméra, fondu entre cascades et ombres de contact : REN-08, M10 bis L11), ombres des ponctuelles et pénombre variable (REN-09), HDR et bloom, anticrénelage FXAA, SMAA complet et TAA (REN-19), instancing, culling CPU et GPU, LOD (REN-31), transparents triés ou indépendants de l'ordre (REN-40), verre qui réfracte (REN-38), matériaux PBR avec vernis, tissu, transmission et parallaxe (REN-10, REN-12), variantes de matériaux (REN-11), éclairage par environnement (REN-13) ; lumières de surface (REN-42) et objets lumineux qui éclairent (REN-43, M10) ; profondeur de champ, flou de mouvement, résolution dynamique et mise à l'échelle FSR1 ou TAAU, aussi dans l'API simple (REN-20) ; sorties auxiliaires (AOV) lues au pixel (REN-21) ; vues de debug, dont cascades et lumières par cluster (REN-35).
- Rendu 2D : sprites en lots, caméra 2D, formes, texte, mélange 2D/3D.
- Contenu : glTF 2.0 en lecture et en écriture (ASSET-01), textures sRGB ou linéaires (ASSET-02), KTX2 (ASSET-03), cuisson de
  maillages (ASSET-04).
- Animation : skinning GPU (ANIM-01), clips et machine à états (ANIM-02), courbes de propriétés (ANIM-03), foules (ANIM-04), niveaux de détail des modèles animés et des foules (ANIM-07).
- Interface : widgets, mise en page, vues `.cui` compilées en C++, thèmes JSON rechargés à chaud ; les constantes d'apparence de G111 sont lues dans le thème (UI-07), quelques proportions fixes restent (G1282) ; vues `.cui` rechargées
  en développement (UI-08), navigation au clavier et à la manette, la vue défile vers le widget qui prend le focus (UI-09), outils de debug et inspecteurs (UI-04, UI-10).
- Scène et simulation : entités, composants et hiérarchie (ECS-01, ECS-02), sauvegarde JSON et MessagePack (ECS-03),
  simulation à pas fixe rejouable avec thread optionnel (SIM-01).
- Logique de jeu : bibliothèque rechargée sans perte d'état, migration des composants, gestionnaires par nom, paramètres
  JSON, construction incrémentale, version finale statique (GAME-01 à GAME-07). Façade `app::Application`.
- Outillage : installeurs, `orosmo install`, `init`, `update`, `migrate`, `build`, `run`, `doctor`, paquet avec `deps/`, `engine.mk` et `OrosmoConfig.cmake` (`make e2e-init`). Windows et macOS non essayés (G216).
- Modules et addons : [format d'un module](/reference/manifeste-module/), installation, compilation avec le jeu, branchement au démarrage, mise à jour (MOD-01 à MOD-04), modèles de départ (MOD-09), même vitesse que le moteur (MOD-10, [mesurée](/journal/m11/l8-vitesse/)), [guide d'un addon de rendu](/guides/avance/addon-de-rendu/) (MOD-11).

## Partiel

- Plateformes (PLAT-01 à 05) : manettes limitées à la navigation de l'interface (PLAT-03, G223) ; Windows et macOS sont compilés par la CI mais pas vérifiés pour le code récent ;
  `--headless` n'est vérifié que sous Linux ; pas de composition IME (G107).
- RHI : Vulkan n'est vérifié que sous Linux avec un GPU (G142) ; Metal est reconnu mais refusé.
- Rendu : réflexions et éclairage global (REN-15 : réflexions écran, sondes du jalon M10, grilles multiples de M10 bis ;
  limites G960 à G968) ; éclairage précalculé (REN-16 : sondes cuites, lightmaps et `orosmo bake` du jalon M10, tracé sur
  GPU de M10 bis ; limites G970 à G1094). Les défauts trouvés à la validation sont corrigés (#168, #170, #174) ; l'essai de
  l'auteur reste attendu avant de les passer à Fait.
- Assets : le rechargement à chaud ne concerne que les textures, pas les modèles glTF (ASSET-05, G200) ; pas d'exécutable de cuisson.
- Interface : rendu économe sans cache par couche (UI-13).
- Outils : build multiplateforme vérifié sous Linux seulement (BLD-01) ; clang-tidy absent (job indicatif prévu, TEST-02, G1190) ; le formatage est contrôlé en CI sur tout l'arbre, bloquant (G1260 corrigé) ; flux de branches : les agents utilisent le compte de l'auteur, des commits d'avant M00 hors format (GIT-01).

## Absent

- Rendu : occlusion ambiante, textures de bruit en compute, ciel, brouillard, nuages, eau, particules, décalques (REN-14,
  REN-23 à REN-27, REN-33). Ils sont prévus comme modules préinstallés (M13).
- 2D : cartes de tuiles, éclairage 2D (R2D-04, R2D-07).
- Contenu : import OBJ, cinématique inverse, morph targets, retargeting (ASSET-06, ANIM-05, ANIM-06).
- Backend Metal (RHI-13), transferts asynchrones (RHI-19).
- Voxels et ray tracing (EXT-01, EXT-02, EXT-04, EXT-05) : hors du plan du moteur ; l'auteur écrira les voxels et un rendu
  en ray tracing comme addons. L'accès au ray tracing est fait (EXT-03, M10 bis L1 et L7) : structures d'accélération et ray
  queries matérielles sous Vulkan, tracé logiciel en compute ailleurs
  ([RHI](/interne/rhi/#ray-queries-et-structures-daccélération), [Tracé de rayons](/guides/avance/trace-de-rayons/)).
- Registre d'addons (MOD-05 à MOD-08).

Le réseau est hors périmètre pour l'instant. Un éditeur de scènes est prévu en fin de plan (jalon M16). Le son existe dans
l'API simple (fichiers WAV, MP3, FLAC et OGG, sons 3D, musique), sans ligne de la checklist et pas encore écouté en fenêtre.

## Limites justifiées

Ces lignes sont « Fait » : la partie écartée l'est sur décision de l'auteur (A139, questions 17, 19 et 20 ; A158 ; A162 ; A164), avec sa raison.
Quand une partie écartée a sa propre ligne (Absent, priorité P3, « plus tard »), elle est donnée dans la dernière colonne, à reprendre si un jeu en a besoin.

| Identifiant | Partie écartée | Raison | Renvoi | Ligne pour plus tard |
|---|---|---|---|---|
| RHI-08 | cadence du vsync mesurée par un test ; fenêtre minimisée sous Xvfb ; scintillement du dessin direct sous Vulkan sans vsync à très haute cadence | passes, redimensionnement et vsync réglable sont testés sous OpenGL et Vulkan ; le reste dépend de l'écran ou du serveur d'affichage | G73, G74, G182, G193 | — |
| RHI-11 | noms de debug relus par un test ou vus dans RenderDoc | les minuteries GPU par passe sont testées ; les noms sont posés par les deux backends | G69 | — |
| REN-09 | ombres d'horizon | elles ne servent qu'un terrain ombré, et le moteur n'a plus de terrain (code procédural archivé, A37) | G953 | REN-44 |
| REN-19 | MSAA | le TAA et le SMAA couvrent l'anticrénelage ; le RHI n'a pas de nombre d'échantillons | G159 | REN-45 |
| REN-20 | FSR1 16 bits et en compute, TAAU avant le tonemapping, flou de caméra du ciel et des foules, réglages fins dans l'API simple | les trois effets du critère sont livrés et testés, aussi dans l'API simple et la démo | G1080, G1081, G1116, G1117, G1030, G1031, G1034, G1140, G1283 à G1287 | — |
| REN-21 | règle MSAA exercée ; AOV des foules | pas de MSAA (REN-19) ; les foules n'écrivent pas encore d'AOV | G159, G1140 | REN-45 |
| REN-31 | imposteurs automatiques | ils servent la végétation lointaine, que le moteur ne place pas (hors moteur, A39) ; un addon peut les ajouter | G167 | REN-46 |
| REN-36 | écritures non latines, mise en forme complexe | hors du critère ; elles demanderaient HarfBuzz | G106 | REN-47 |
| REN-35 | vues `cascades` et `clusters` sur les foules et les matériaux PBR (`mesh_pbr.frag`) | les vues du critère (et `motion`, `uv2`) sont livrées et testées ; `cascades` et `clusters` le sont sur les maillages dessinés par `mesh.frag`, sous OpenGL et Vulkan | G1288 | — |
| REN-37 | alpha-to-coverage (`kMaskA2C` rend comme `kMask`) | il demande le MSAA | G159 | REN-45 |
| REN-37 | réfraction de `kTransmission` hors d'un matériau PBR (rendu comme `kBlend`) | le verre passe par les matériaux PBR (glTF, `*.object.json`), l'API simple n'expose pas `BlendMode` pour les formes | G171 | REN-48 |
| UI-09 | défilement au focus horizontal ; écart de l'anneau de focus ; rectangles découpés pour `moveFocus` | clavier, manette, focus visible et ordre de tabulation sont livrés et testés | G1277 | — |
| TOOL-03 | `ui.png` reproductible quand il affiche les mesures | les mesures changent d'une image à l'autre ; `scene.png` et les onglets de l'interface sont comparés | G31 | — |
| TEST-03 | MSVC | MinGW est la chaîne Windows ; les empreintes sont figées sur Linux, Windows (MinGW) et macOS | G280 | — |

Quatre critères sont amendés : REN-11 accepte les définitions de préprocesseur à la place des constantes de spécialisation
(G196), REN-22 ne demande plus l'atmosphère, qui viendra avec son module (REN-24, G168), RHI-14 prend les références OpenGL
et compare Vulkan à OpenGL (`docs/03` §8.5, A164), WEB-03 construit l'image sur chaque PR qui peut la changer (A163).

## Ce site

Le site est le jalon M14 (WEB-01 à WEB-04 Fait). Il est construit en CI à chaque PR qui touche
`site/`, sans rien publier ; chaque fusion dans `main` est publiée par Cloudflare Pages, côté Cloudflare
(`.github/workflows/site.yml`, `site/astro.config.mjs`, [procédure](https://github.com/TimotheSandt/Orosmo/blob/dev/docs/DEPLOIEMENT_SITE.md)).
L'ancienne voie, une image Docker poussée sur GHCR à chaque tag, n'est plus utilisée (A74 remplacée, G203 et G204 fermés).
