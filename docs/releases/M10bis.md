# M10 bis : finition du rendu (brouillon)

> **Brouillon** préparé par le lot L18 (2026-12-13), à compléter par le lot L19 et à la fusion du jalon : version, numéros
> de PR manquants, totaux de `docs/02` et commande du clone propre. Les lignes marquées « à venir » ne sont pas faites.

Version : **à décider** (proposition : `v0.10.0`, les ajouts d'API étant compatibles ; fichiers de version à mettre à jour à
la fin du jalon, comme pour `v0.9.0`). Jalon de `docs/05-PLAN_PAR_JALONS.md`, « M10 bis · Finition » (décidé par l'auteur le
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
| L20 | #156 | Suites des réponses de l'auteur | « receveur de transparents » dans `RenderFeature` (A153 point 4), `Entity::setTransmission` / `setVolume` et texture de transmission dans l'API simple (A153 point 5), `Game::setLightmapper`, pic du total de la mémoire (A157) |
| L21 | #155 | CI | job `linux-clang` sur les pushes vers `dev` (A156) et suites de CI |
| L19 | en relecture | Passe de confirmation (`docs/04`) | checklist relue contre le code (aucune ligne Fait sans preuve ; états RHI périmés réaudités, A139 Q24), suite complète et démo relancées (validation à 0), preuves périmées corrigées, 30 changements d'état proposés (A162) ; restent le clone propre et la PR `milestone/M10bis` → `dev` |

Détail et preuves de chaque lot : `docs/STATUS.md`, sections « M10 bis lot … » ; pages du journal :
`site/src/content/journal/m10bis/`.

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
- RHI, renderer, API simple : ajouts seulement (détail par lot dans `docs/STATUS.md` ; questions A139 à A161).

## Identifiants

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
- Liste complète : `docs/GAPS.md`, sections « Ajouts de M10 bis lot … » (G1015 à G1244).

## Questions à l'auteur

- **A161** (L18) : emballage de la démo, `orosmo build --name`, critères de WEB-02 et WEB-03.
- **A159** (L20) : noms et détails du verre de l'API simple et du receveur de transparents.
- **A162** (L19) : 30 changements d'état ou de critère proposés par la passe de confirmation, `docs/03` §8.4 et §8.5, images de référence.
