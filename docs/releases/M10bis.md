# M10 bis : finition du rendu (brouillon)

> **Brouillon** préparé par le lot L18 (2026-12-13), complété par le lot L19 et par les corrections de validation
> (2026-12-14), à finir à la fusion du jalon : version, numéros
> de PR manquants, totaux de `docs/02` et commande du clone propre. Les lignes marquées « à venir » ne sont pas faites.

Version prévue : **`v0.10.0`** (les ajouts d'API sont compatibles ; fichiers de version à mettre à jour à la fin du jalon,
comme pour `v0.9.0` ; tag et release par l'auteur). Jalon de `docs/05-PLAN_PAR_JALONS.md`, « M10 bis · Finition » (décidé par l'auteur le
2026-12-06 ; découpage et choix techniques : A139, réponses du 2026-12-11). Développé sur `milestone/M10bis`, un lot par PR,
depuis `milestone/M10`. Aucun module neuf ; aucune dépendance neuve (FSR1 est du code porté, licence MIT,
`THIRD_PARTY_NOTICES.md`).

**Règle 2** : comme dans M10, chaque effet est **éteint par défaut**. Un programme qui ne l'active pas garde la même image ;
la seule image de référence qui change est celle de la scène `lighting` de la démo, où le lot L18 pose une boule de verre
(A153 point 6).

## Ce qui change

| Lot | PR | Sujet | Changement |
| --- | --- | --- | --- |
| L1 | #96 | Ray tracing matériel (EXT-03a) | *ray queries* sous Vulkan : structures d'accélération (BLAS, TLAS) dans le RHI, demandées à la création (`DeviceDesc::enableRayQuery`, `Capabilities::rayQuery`) |
| L2 | #101 | Profondeur de champ, flou de mouvement (REN-20a) | lentille mince physique et flou par objet ; `rd::addCameraEffects`, `focusDistance`, `aperture` |
| L3 | #97 | Matériaux glTF avancés en données (REN-12a) | *clearcoat*, *sheen*, *transmission*, *volume*, *ior*, parallaxe : lus, exportés, compilés dans les `.asset` |
| L4, L4b | #102, #118 | Résolution dynamique, FSR1 (REN-20b) | échelle de rendu pilotée par le temps GPU ; AMD FSR1 (EASU + RCAS) porté du code d'AMD |
| L5 | #125 | Transparence indépendante de l'ordre (REN-40) | *weighted blended OIT*, éteint par défaut (`setTransparencyMode`) |
| L6 | #100 | Petits restes du rendu (REN-19, REN-05) | SMAA complet (diagonales, coins, seuil par la profondeur), tri en cône des projecteurs |
| L7 | #124 | Tracé de rayons logiciel (EXT-03b) | BVH partagée avec les lightmaps, `ray_query.glsl` matériel ou logiciel, `RayTracingScene` pour les addons |
| L8 | #132 | Vernis, tissu, parallaxe (REN-12b) | rendu du *clearcoat*, du *sheen* et du *parallax occlusion mapping* |
| L9 | #150 | Transmission et volume (REN-12c, REN-38) | le verre : réfraction en espace écran, absorption (Beer-Lambert), verre dépoli ; PBR transparents dans l'OIT |
| L10 | #138 | Instances (REN-21, REN-35, REN-41) | AOV et vecteurs de mouvement des objets instanciés, GI et *forward+* sur eux, vues de debug |
| L11 | #135 | Ombres restantes (REN-08) | fondu entre cascades, ombres de contact, cache des cascades qui suit la caméra |
| L12 | #148 | Éclairage global à plusieurs grilles (REN-15, REN-16) | 8 volumes de sondes, 4 cascades autour de la caméra, fichier précalculé à plusieurs volumes |
| L13 | #126 | TAAU (REN-20c) | mise à l'échelle temporelle maison, historique à la taille de l'écran |
| L14 | #152 | Lightmaps sur le GPU (REN-16, EXT-03) | traceur GPU des lightmaps (matériel ou logiciel), mêmes chemins que le processeur ; `--lightmapper gpu` |
| L15 | #153 | Performance | mémoire du GPU par catégorie, draw calls comptés, rapport `--perf-report`, budgets à 1080p (`docs/PERF_BUDGETS.md`) |
| L16 | #151 | Nettoyage | avertissements de clang, code mort, dernier `TODO`, tri de `docs/GAPS.md` |
| L17 | #154 | Documentation | pages relues contre le code, quatre schémas SVG, démarrage rapide vérifié, limites justifiées (A139 Q17 à Q20) |
| L18 | #157 | Emballage de la démo, suites d'A153 et A158 | **démo à télécharger** (Linux x64, Windows x64, non signée) produite par la CI de release (`make demo-package`) ; `orosmo build --name` (nom du jeu resté au modèle) ; binaire `apps/demo/bin/release/Orosmo` dans tout clone ; boule de verre dans la scène `lighting` ; site publié par Cloudflare Pages (WEB-04 Fait) |
| L19 | #158 | Passe de confirmation (`docs/04`) | checklist relue contre le code (aucune ligne Fait sans preuve ; états RHI périmés réaudités, A139 Q24), suite complète et démo relancées (validation à 0), preuves périmées corrigées, 30 changements d'état proposés (A162) |
| L20 | #156 | Suites des réponses de l'auteur | « receveur de transparents » dans `RenderFeature` (A153 point 4), `Entity::setTransmission` / `setVolume` et texture de transmission dans l'API simple (A153 point 5), `Game::setLightmapper`, pic du total de la mémoire (A157) |
| L21 | #155 | CI | job `linux-clang` sur les pushes vers `dev` (A156) et suites de CI |

Détail et preuves de chaque lot : `docs/STATUS.md`, sections « M10 bis lot … » ; pages du journal :
`site/src/content/journal/m10bis/`.

## Corrections après la validation (2026-12-13 et 2026-12-14)

L'auteur a validé le jalon dans `dev` (PR #159) et répondu aux questions A157 point 7, A159 à A162. Chaque réponse qui
demandait un changement a donné une PR `fix/M10bis-*` vers `dev`. Détail et preuves : `docs/STATUS.md`, section « M10 bis,
corrections de validation (2026-12-13 et 2026-12-14) » ; journal : `/journal/m10bis/corrections-validation/`.

| PR | Sujet | Changement |
| --- | --- | --- |
| #161 | `orosmo init -C` (A161 point 4) | `orosmo init [nom] -C <dossier>` crée le projet ailleurs que dans le dossier courant |
| #162 | CI (A160, A162 points 22 et 28) | `linux-clang` bloquant, clang 19 d'Ubuntu, bibliothèque de `<stacktrace>` choisie d'après la libstdc++, contrôle du formatage (consultatif), image de référence et parité Vulkan bloquantes en CI |
| #163 | Rapport de performance (A157 point 7) | `Game::setPerfReport`, `setPerfWarmupFrames` dans l'API simple |
| #164 | Thèmes (UI-07) | dernières constantes d'apparence lues dans le thème (`Theme::numberToken`) |
| #165 | Copie de texture (RHI-05) | `CommandEncoder::copyTexture` sous OpenGL et Vulkan |
| #166 | Navigation (UI-09) | une `ScrollView` défile vers le widget qui prend le focus |
| #167 | LOD animé (ANIM-07) | niveaux de détail des modèles animés et des foules, sans perdre l'animation |
| #168 | Éclairage cuit (REN-16) | une cuisson faite sur les sources est lue depuis les `.asset` de la version finale (G1090) |
| #169 | Objets lumineux (REN-43) | vérification : l'ombre d'un objet lumineux reçoit sa lumière ; un test de plus, aucun changement du moteur |
| #170 | Plantage Vulkan (G1295, G1296) | la GI éteinte pendant le jeu (`--scene lighting`, touche 6) ne fait plus échouer l'image ; OpenGL vérifie les liaisons comme Vulkan |
| #171 | Dossiers (A162 point 23) | dossiers en snake_case (`src/third_party/`, dossiers de la démo) |
| #172 | Vulkan (G1294) | disposition de repos d'une profondeur seulement échantillonnée |
| #173 | Démo | caméra libre dans `--scene lighting` |
| #174 | Réflexions écran (REN-15) | SSR sans marches ni reflets faux (Hi-Z min-max, épaisseur, cône) |
| #175 | CI Windows | tests compilables par GCC 16.2 (MinGW) |
| #176 | Vues de debug (REN-35) | `--debug-view cascades` et `clusters` |
| #177 | Effets de caméra (REN-20) | profondeur de champ, flou de mouvement, résolution dynamique et mise à l'échelle dans l'API simple et en options |
| #178 | Décisions de l'auteur | `docs/02`, `docs/03` §8.4 et §8.5, `docs/05` (documentation seule) |
| #179 | Tests et références (REN-21, RHI-15) | AOV lus au pixel, MRT à 8 cibles sous chaque backend, trois références de plus dans `make demo-capture` |
| #180 | CI | contrôles requis Windows et macOS sur une PR de documentation seule (G1303) |
| #182 | Panneau de `--scene lighting` | FPS, temps CPU et GPU par passe, limite (GPU, vsync ou CPU), dessins, lumières et GI ; Ctrl+F change le niveau |
| #183 | Bloom et tonemapping (G1304) | recréés avant de retirer les anciens : un échec ne les perd plus, et ils restent les derniers du graphe |
| #184 | États de `docs/02` (A163, A164) | WEB-03 et RHI-14 Fait ; REN-35 et UI-09 « Fait, limite justifiée » |
| #185 | Formatage (G1260, A164 point 3) | arbre reformaté par clang-format 19.1.1 (un commit, 427 fichiers) ; job « Format » bloquant sur tous les fichiers |
| #186 | Performances de `--scene lighting` (G1306, G1307) | passe de scène trois fois moins chère, validation de synchronisation coupée en fenêtre, touche 8 : résolution dynamique |
| #189 | Coût par effet de `--scene lighting` (G1308 à G1311) | lampes éloignées en sept points, `lighting_costs.py --isolated`, `--glass on` ou `off`, résolution dynamique allumée d'office en fenêtre |
| #191 | Éclairage global à demi-résolution (G1312) | un pixel sur quatre avant la scène, agrandi en suivant les surfaces ; lots d'instances dans la pré-passe de profondeur |
| #192 | Ombres à demi-résolution (G1314) | un pixel sur quatre, bords nets calculés en entier ; `setShadowHalfResolution`, `--half-shadows` ; bords rapides en option (G1315, `setHalfResolutionEdges`) |

## Performances (2026-12-21 au 2026-12-23)

L'auteur a demandé de mesurer chaque effet, de tous les optimiser, puis de travailler leurs combinaisons. Scène `lighting`, en fenêtre : 63 → 160 images
par seconde. Mesures : page du site « Coût des effets », `docs/PERF_BUDGETS.md`. Réglages changés par défaut : « Changements à connaître ».

| PR | Sujet | Changement |
| --- | --- | --- |
| #191 à #193 | Demi-résolution | éclairage global et ombres calculés pour un pixel sur quatre, puis agrandis en suivant les surfaces |
| #194 | Lampes de surface | un objet lumineux est une lumière au lieu de six ; calcul exact seulement de près |
| #195 | Processeur | liaisons gardées d'une image à l'autre, plus de textes d'erreur fabriqués pour rien |
| #196 | Réflexions écran | seules les zones qui reflètent sont calculées |
| #197 | Fin d'image | plus de recopie entre effets ; copie de la scène limitée au verre |
| #198 | Éclairage global | 14 captures de sondes au lieu de 72 après un changement |
| #199 | Ombres | une seule boucle de lecture ; les vues inchangées sont gardées |
| #200, #202 | Lampes et ombres | lampes de surface à demi-résolution ; une lampe à ombre ne ralentit plus les autres |
| #201 | Verre et réflexions | verre trois fois moins cher ; deux images de travail au lieu de quatre |
| #203 | Lumières ponctuelles | programmes sans le calcul des lampes de surface quand la scène n'en a pas |
| #204 | Optique | profondeur de champ et flou limités à ce qui est flou ; exposition sur un échantillon de pixels |
| #205 | Ombres de contact | cherchées seulement là où un contact est possible |
| #206 | Anticrénelage | TAA, TAAU, SMAA et FXAA écrits droit dans l'image affichée |
| #207 | Modèles | copies d'un modèle partagées ; dessins identiques regroupés ; plans à relief indexés |
| #208 | Effets d'image | FSR 1 deux fois moins cher ; graphe gardé avec le TAA |
| #209 | Beaucoup d'objets | boîte des personnages animés connue du renderer ; rejet hors champ |
| #210 | Beaucoup de lumières | ponctuelles et projecteurs à demi-résolution ; bords calculés une fois |
| #211 | Choix de l'auteur (A165) | réglages allumés par défaut ; réflexions sans colonnes manquantes |

## Captures

Images avant / après de chaque lot, à la même caméra : journal du site (`/journal/m10bis/`), fichiers dans
`site/src/assets/journal/m10bis/`. La scène `lighting` avec sa boule de verre : `l18-verre-avant.webp`,
`l18-verre-apres.webp` (Vulkan, 1280 × 720).

## Changements à connaître (par rapport à `v0.9.0`)

- **Démo** : son binaire release s'appelle `apps/demo/bin/release/Orosmo` dans tout clone (le `Makefile` racine passe
  `PROJECT_NAME=Orosmo` ; `apps/demo/config.mk` reste le modèle d'`orosmo init`) ; `make release` ne joue plus ses scènes
  et ne lance plus `--check-preload` (G1219). La scène `lighting` lit un fichier d'objet (`apps/demo/assets/verre.object.json`) :
  ses captures et ses coûts changent (passes `transmission.copy` et `transmission`).
- **`orosmo build` / `orosmo run`** : un projet dont `config.mk` garde `{{PROJECT_NAME}}` reçoit d'abord un nom (invite dans
  un terminal, `--name <nom>` sinon) ; aucun changement pour un projet créé par `orosmo init`.
- **Release** : deux fichiers de plus, `orosmo-demo-linux-x64.tar.gz` et `orosmo-demo-windows-x64.zip` ; la release attend
  l'essai de l'archive Linux sur une machine neuve (job `fresh-demo-linux` de `build-engine.yml`).
- **Site** : publié par Cloudflare Pages à chaque fusion dans `main` (plus d'image GHCR, A74 remplacée).
- **Dossiers renommés** (#171) : `src/ThirdParty/` devient `src/third_party/` ; dans la démo, `Scene/`, `Sim/`, `UI/`,
  `UI/Views/` et `Game/` deviennent `scene/`, `sim/`, `ui/`, `ui/views/` et `demo_game/`. Un projet qui inclut ces chemins
  doit les suivre.
- **Éclairage cuit** (#168) : un `.oglight` cuit avant ce correctif avec un modèle décrit par un fichier d'objet est refusé
  une fois (un avertissement) : le recuire.
- **OpenGL** (#170) : un dessin ou un calcul dont le programme lit une liaison qu'aucun groupe lié ne fournit est refusé, avec
  le message de Vulkan. Avant, OpenGL lisait sans rien dire ce qui restait lié.
- **LOD animé** (#167) : un niveau de détail sans le clip joué joue maintenant celui du modèle, au lieu de rester au repos.
- **Formatage** (#162, #185) : tout `include/`, `src/` et `tests/` est formaté par clang-format 19.1.1 ; le job « Format » de la CI
  vérifie tous les fichiers et bloque. Une branche ouverte qui touche du C++ passe `git clang-format --binary clang-format-19
  origin/dev` après avoir fusionné `dev`.
- **Réglages par défaut** (A165) : les lumières sans ombre sont à demi-résolution dans l'API simple dès qu'elles sont assez nombreuses. Une
  application qui dessine la même image avec deux `LightManager` doit l'éteindre (`Game::setAreaLightHalfResolution(false)`) : `endFrame` le
  refuse sinon. Le TAA lit la profondeur de la scène (`TaaSettings::sceneDepth`) et ne demande plus l'AOV `kLinearDepth` ; `stableClip` et
  `SmaaSettings::onOutput` sont allumés. L'image de ces effets change un peu.
- RHI, renderer, API simple : ajouts seulement (détail par lot dans `docs/STATUS.md` ; questions A139 à A162).

## Identifiants

Après les corrections de validation et les décisions de l'auteur (#178, A162, A163, A164) : **Fait 105, Partiel 19, Absent 33** sur
157 lignes suivies. WEB-03 et RHI-14 passent à Fait (critères amendés, A163 et A164) ; REN-35 et UI-09 à « Fait, limite justifiée ». Passent à Fait par les corrections : RHI-05, REN-35, UI-07, REN-20 et REN-21 (limites justifiées) et la
nouvelle ligne ANIM-07 ; RHI-15 passe à « Fait (OpenGL et Vulkan) ». REN-15, REN-16 et REN-43 attendent l'essai de l'auteur.

Au lot L19 (`site/scripts/etat.mjs`) : **Fait 84, Partiel 39, Absent 33**, inchangés : la passe de confirmation ne change aucun état
sans l'auteur et propose ses changements en A162 (RHI-01, RHI-05, RHI-07 à Fait, limites justifiées du rendu, etc.). Au lot L18 : **Fait 84, Partiel 39, Absent 33**
sur 156 lignes suivies (WEB-04 passe à Fait, A158 point 4) ; avant le jalon (`v0.9.0`) : Fait 70, Partiel 48, Absent 32 sur
150 lignes.

## Commande de démo

```bash
make all-debug
apps/demo/bin/debug/main --scene lighting                  # touches 1 à 7 : un effet chacun ; boule de verre sur un socle
apps/demo/bin/debug/main --aa smaa --upscale fsr1 --render-scale 0.67
apps/demo/bin/debug/main --upscale taau --render-scale 0.5
make demo-package                                          # dist/orosmo-demo-<plateforme>.tar.gz : la démo à télécharger
```

## Tests

À remplir à la fin du jalon (`docs/releases/M10bis-MR.md` : clone propre et CI).

Après les corrections (détail : `docs/STATUS.md`, « M10 bis, corrections de validation … ») : `dev` à `b782291c` (même code que
`f9695768`, où le compte a été fait) compte **1712 cas** (`apps/demo/bin/tests/tests -ltc --no-skip` ; 1704 sans `--no-skip`, qui écarte les cas marqués `skip`), dont ceux de #167 et #170. Chaque PR donne ses cas et
leur résultat ; la suite complète, ASan + UBSan, Windows et macOS sont vérifiés par la CI de chaque PR.

Au lot L19 (détail : `docs/STATUS.md`, « M10 bis lot L19 ») : suite doctest complète **1631 / 1631 cas, 2 932 866 assertions**
(avant L20), puis les 9 cas de L20 sur l'état final (1640 cas) ; démo debug, OpenGL et Vulkan, six scènes et 17 cas de parité :
0 message de validation ; `make check` 6 / 6 ; ASan + UBSan, TSan, Windows et macOS verts à la CI de la PR #156.

Au lot L18 (détail : `docs/STATUS.md`, « M10 bis lot L18 ») : `make demo-package` donne `orosmo-demo-linux-x64.tar.gz`
(13,9 Mo ; `libc` et `libm` seulement), décompressée dans un dossier vide et lancée d'ailleurs sous OpenGL et Vulkan (Intel Arc,
puis lavapipe 25.2.8) ; tests de la scène `lighting` 2 / 2 ; validation Vulkan à 0 message.

## Non fait, limites et bugs connus (au lot L18)

- **Démo à télécharger** : pas d'archive macOS (G1235) ; archive Windows construite par la CI, jamais lancée (G1236) ;
  Linux : glibc 2.38 ou plus récente (G1237) ; liens « dernière release » valables à partir de la première release qui
  porte l'archive (G1238) ; essai Vulkan de l'archive non bloquant (G1239).
- **Non prouvé** : un seul GPU (Intel Arc, Mesa) et Mesa 25.2.8 de la CI ; Windows et macOS par la CI seulement.
- **Corrections de validation** : LOD animé sans fondu
  (G1265 à G1267) ; cuisson et `.asset` (G1273, G1274) ; défilement au focus vertical seulement (G1277) ; `-C` sans `~`
  (G1280) ; effets de caméra (G1283 à G1287) ; vues de debug sans les foules (G1288) ; copie de texture (G1293) ; réflexions
  écran (G1298 à G1300). Bloom et tonemapping recréés avant d'être retirés (G1304, corrigé).
- Liste complète : `docs/GAPS.md`, sections « Ajouts de M10 bis lot … » (G1015 à G1244) et sections des corrections
  (G1250 à G1304).

## Questions à l'auteur

- **A161** (L18) : emballage de la démo, `orosmo build --name`, critères de WEB-02 et WEB-03.
- **A159** (L20) : noms et détails du verre de l'API simple et du receveur de transparents.
- **A162** (L19) : 30 changements d'état ou de critère proposés par la passe de confirmation, `docs/03` §8.4 et §8.5, images
  de référence. Réponses de l'auteur le 2026-12-13, appliquées par les corrections ci-dessus.
- **A163, A164** : réponses de l'auteur du 2026-12-14 (WEB-03 et RHI-14 Fait, critères amendés ; REN-35 et UI-09 « Fait,
  limite justifiée » ; G1304 corrigé ; reformatage de l'arbre en un commit puis contrôle bloquant ; clang-tidy indicatif plus tard).
- **Encore ouverte** : essai de REN-15, REN-16 et REN-43 par l'auteur.
