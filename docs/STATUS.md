# STATUS

Mis à jour pour la fin du jalon M11 (`v0.11.0` préparée sur `milestone/M11`, 2026-12-24), pour la fin du jalon M10 bis (`v0.10.0` préparée, 2026-12-24), pour les corrections de validation de M10 bis (2026-12-14, section « M10 bis, corrections de validation (2026-12-13 et 2026-12-14) »), pour la passe de confirmation de M10 bis (lot L19, 2026-12-13, section « M10 bis lot L19 »), pour la fin du jalon M10 (éclairage avancé, `milestone/M10` fusionné dans `dev` par la PR #142, `v0.9.0` préparée, 2026-12-11), pour le site du jalon M15 (vitrine « Argile », 2026-12-04, `feat/M15-site`, mis à jour depuis `dev` le 2026-12-08), pour la fin du jalon API simple (fusionné dans `main` par la PR #74, `v0.8.0` préparée, 2026-12-08), après la fin de M8 (`v0.7.0`, 2026-11-29), après la distribution du SDK (`v0.6.2`, A76, 2026-11-25), après le jalon M14 (site vitrine et wiki, 2026-11-24, intégré à `dev` le 2026-11-25), après M6 (`v0.6.0`, 2026-11-24), après M5 (`v0.5.0`, 2026-11-22), après la `v0.4.1` (2026-11-21), après la fin de M4, après M3 (2026-11-19) et le nettoyage « Orosmo » (2026-11-20). États détaillés et preuves de l'audit : [AUDIT_REPORT.md](AUDIT_REPORT.md) (instantané du 2026-11-17, non régénéré). Liste de travail : [GAPS.md](GAPS.md).

## Jalons

| Jalon | État | Preuve |
| --- | --- | --- |
| M00 Nettoyage du projet et du dépôt | Fait | `docs/releases/M00.md` : clone propre de `dev`, build et 102 tests verts, journal de démarrage identique à la référence, `tools/check-repo.sh` OK |
| Audit | Fait | `docs/AUDIT_REPORT.md` (152 identifiants, preuve par ligne), `PORTABILITY_REPORT.md`, `UI_LANGUAGE_AUDIT.md` (compilateur exécuté sur 5 entrées) |
| **M0 Audit et base solide** | **Livré côté code ; CI jamais observée sur GitHub** | `docs/releases/M0.md` : clone propre de `dev`, build sans avertissement, 118 cas doctest verts, ASan+UBSan propres, contrôles, capture identique à la référence |
| **M1 Noyau** | **Livré côté code ; CI Windows/macOS à observer au push** | `docs/releases/M1.md` : module `core` (13 fichiers), 208 cas doctest verts (90 de plus qu'en M0), ASan+UBSan propres (208 cas), capture identique à la référence (écart max 0/255), `make core-demo` |
| **M1 bis Remise en ordre des couches** | **Livré côté code ; Windows/macOS à observer à la CI** | `docs/releases/M1bis.md` : `check_layers.py --strict` : 0 violation (5 avant), `check_headers.py --strict` : 0 (1 avant), `<windows.h>` et `getenv` hors de `core`, G12 et G13 traités, 224 cas doctest verts (10 de plus qu'en M1), ASan+UBSan propres, capture identique à la référence (écart max 0/255) |
| **M2 lot A : interface RHI et backend OpenGL** | **Lot A livré côté code ; M2 en cours (lots B et C à faire)** | `docs/releases/M2-lotA.md` : `include/orosmo/rhi/` + `src/rhi/opengl/`, 256 cas doctest verts (32 de plus), ASan+UBSan propres, `make rhi-demo` (calcul + MRT + instanciation, 0 message de validation) ; Windows/macOS : tests GPU non exécutés (G67) |
| **M2 lot B1 + B2 : pipeline de shaders, fenêtre du RHI** | **B1 et B2 livrés côté code ; B3 à B6 et lot C à faire** | `docs/releases/M2-B2.md` : `include/orosmo/rhi/shader_compiler.hpp`, adoption d'une fenêtre par le périphérique OpenGL ; 269 cas doctest verts (+13), ASan+UBSan propres, capture de référence identique ; plan : `docs/05` (tableau des sous-lots) |
| **M2 lot B3 : couche de ressources `orosmo::renderer`** | **B3 livré côté code ; B4 à B6 et lot C à faire** | `docs/releases/M2-B3.md` : `GpuBuffer`, `Texture`, `RenderTarget`, `ShaderLibrary`, `PipelineCache`, `Image`, `GpuTimer` sur le RHI ; 280 cas doctest verts (+11), ASan+UBSan propres, capture de référence identique (code hérité non touché) |
| **M2 lot B4 : couche de scène `orosmo::renderer`** | **B4 livré côté code ; B5, B6 et lot C à faire** | `docs/releases/M2-B4.md` : `Camera`, `LightManager`, `Mesh`, `SceneRenderer`, shaders `shaders/rhi/` ; la scène de terrain graine 1 rendue par la nouvelle couche est **identique pixel pour pixel** à l'image de référence du rendu hérité (tolérance 0, Intel Arc) ; 290 cas doctest verts (+10) |
| **M2 lot B5 : dessin 2D et interface par listes de dessin** | **B5 livré côté code ; B6 et lot C à faire** | `docs/releases/M2-B5.md` : `DrawList`, `CanvasRenderer`, `UI::Manager::Collect` ; **`ui.png` de l'ancien rendu (scène + panneau + boîtes + texte figé) reproduit sans aucun pixel d'écart** ; 304 cas doctest verts (+14) |
| **M2 lot B6 : bascule de la démo, retrait de l'ancien rendu, isolation bloquante** | **Lot B livré côté code ; lot C à faire** | `docs/releases/M2-B6.md` : la démo présente via le RHI (`scene.png` identique à la référence, écart max 0/255) ; `IGraphicsDevice`, backends OpenGL/Vulkan/Metal et façades supprimés (−16 800 lignes, étiquette `archive/pre-M2-B6-legacy-graphics`) ; `check_api_isolation.py --graphics-only --strict` : **0 infraction** ; 259 cas doctest verts |
| **M2 lot C : plateforme (fenêtre, entrées, mode sans fenêtre), isolation totale** | **Lot C livré côté code ; M2 terminé côté code, à proposer à `main`** | `docs/releases/M2.md` : `Window` et `InputManager` dans `src/platform/` avec GLFW caché (poignée `void *`), DPI (`GetContentScale`, tampon en pixels réels), molette (le `TODO` disparaît), `--headless`, `--vsync` ; `check_api_isolation.py --strict` **sans baseline : 0 infraction** (GLFW et `<windows.h>` compris) ; capture sans fenêtre **identique** à la référence ; 264 cas doctest verts |
| **M3 Premier générateur de terrain et interface de base (lots A à F)** | **Fait : fusionné dans `main` (PR #8, 2026-11-21 ; pas de release, décision de l'auteur : la première release publiée est M3 bis, v0.3.1)** | `docs/releases/M3.md` : module `orosmo::world` (bruit déterministe CPU et GPU, tuiles, niveaux de détail cousus, streaming, export, lancer de rayon), repère Vulkan du RHI et reverse-Z, dessin de debug, rendu du terrain, module `orosmo::ui` (widgets, mise en page, thèmes JSON, paramètres réfléchis), compilateur du langage vers `orosmo::ui`, `terrain-gen`, visualiseur, paquet et `orosmo init` vérifiés de bout en bout ; 386 cas doctest verts depuis un clone propre, ASan + UBSan propres, `make check`, `cui-test`, `terrain-gen-check`, `viewer-capture`, `e2e-init` verts (Linux) |
| **Nettoyage « Orosmo » (après la revue de M3)** | **Fait, dans `dev`** | `docs/releases/M3.md` § Nettoyage : modules hérités `Utilities`, `Profiler`, `Benchmark`, `Noise`, `Graphics`, `UI` retirés ou déplacés dans `orosmo::core` / la démo ; démo sur `orosmo::world` et `orosmo::ui` ; 404 cas doctest verts, ASan + UBSan propres, `make check`, `cui-test`, `terrain-gen-check`, `e2e-init` verts ; capture de la démo identique à la nouvelle référence (0 pixel d'écart, llvmpipe) |
| **M3 bis : release cœur générique (A34), jalon M11, affichage de la compilation** | **Livré côté code, dans `dev` ; à proposer à `main`** | `docs/releases/M3bis.md` : `world`, `TerrainRenderer`, shaders `terrain.*` et exemples terrain exclus de `dist/orosmo-pkg-*.zip` (gardés dans le dépôt via `ENGINE_EXTRA_MODULES`), `make e2e-init` le vérifie ; modèle `orosmo init` et `apps/minimal` génériques ; jalon **M11** (`MOD-01..04`) ; barre de progression de `make` (`tools/build_progress.py`, 5 tests Python) ; `sync-demo` sans recopie des dates |
| **M4 Backend Vulkan** | **Fusionné dans `main` (PR #10, `v0.4.0`)** | `docs/releases/M4.md` : backend `src/rhi/vulkan/` (volk, VMA, Vulkan 1.3, barrières déduites, cache de pipelines sur disque), `--backend` avec repli sur OpenGL, tests communs aux deux backends, `make demo-vulkan-check` (15 captures OpenGL/Vulkan dans la tolérance, `scene.png` identique bit à bit, validation à 0 message), `docs/PERF_OPENGL_VS_VULKAN.md`, `docs/ADD_A_BACKEND.md` ; démo unique sans procédural (A37), API de `platform` renommée (A31). Preuves chiffrées : clone propre de `dev` : 413 / 413 cas (13 521 assertions), 125 / 125 en Vulkan (suites GPU), ASan + UBSan propres, `make check`, `make demo-vulkan-check`, `make e2e-init`, `make cui-test`, `make demo-capture` verts. CI de la PR #10 verte sur Linux x64, ASan, arm64, macOS ; Windows corrigé (motif `grep` de `e2e-init`) |
| **v0.4.1 Outillage DX et SDK** | **Livré côté code ; à proposer à `main`** | `docs/releases/M4-1.md` : `orosmo doctor`, `compile_commands.json`, support CMake optionnel (`OrosmoConfig.cmake`), empreinte du compilateur `cui` dans le cache (G113). Clone de la branche : `make check`, 422 / 422 cas (13 586 assertions), `cui-test`, `demo-capture`, `demo-vulkan-check`, `e2e-init` (doctor, Make, CMake, compile_commands), 14 tests Python verts |
| **M6 Assets, matériaux et animation** | **Livré côté code, sur `milestone/M6` ; à proposer à `main`** | `docs/releases/M6.md` : modules `assets` et `anim`, import et export glTF 2.0 (cgltf), textures sRGB ou linéaires, KTX2 (BC7, ASTC, Basis), cuisson de maillages (meshoptimizer, LOD, `.omesh`), rechargement à chaud des textures, matériaux PBR avec variantes et instances, IBL (harmoniques sphériques, cube préfiltré, sondes), skinning GPU, clips, machine à états, courbes, foules instanciées (1000 agents, un draw call par primitive) ; RHI : formats compressés `kBC7*` et `kASTC4x4*`. Linux x64, g++ 13.3, Mesa 26.1.6, Intel Arc, clone propre (`b54f89d`) : `make all-debug` sans avertissement ; `make demo-test` **679 cas** (678 verts, 1 ignoré, 1 rouge : le cas de fenêtre `PLAT-01` connu instable, suite relancée seule 6 / 6) ; ASan + UBSan : même résultat, aucun signalement ASan, **3 messages UBSan** de `platform/window.hpp:34` (booléen non initialisé, code non touché par M6), **corrigé** par `fix/M6-window-params` (G201) : ASan + UBSan relancés, 0 message, 679 / 680 (1 rouge : cas de fenêtre instable) ; `make demo-test` 680 / 680 ; `make check`, `make demo-capture`, `make demo-vulkan-check` (validation à 0), `make cui-test`, tests Python verts ; démo `--scene anim` : captures `anim/scene` et `anim/ui` identiques OpenGL / Vulkan à 2/255. 10 identifiants passent à Fait, 2 à Partiel (REN-11, ASSET-05) (G195 à G201, A70 à A72) |
| **M5 Cœur du rendu** | **Livré côté code, sur `milestone/M5` ; à proposer à `main`** | `docs/releases/M5.md` : graphe de passes et plugins, `FrameData`, forward+ clusterisé, ombres en cascade avec cache, HDR et post-traitements, anticrénelage (FXAA, SMAA 1x, TAA), AOV à la demande, instancing, culling CPU et GPU (Hi-Z, multi-draw indirect), LOD, transparents triés, modes de fusion, batch 2D, mélange 2D/3D, interface économe, roue de couleur ; RHI : ajouts `Capabilities::drawIndirectFirstInstance` et `CommandEncoder::id()` (revue). Linux x64, g++ 13.3, Mesa, Intel Arc : `make demo-test` **545 / 545**, suites GPU en Vulkan **229 / 229** (316 cas hors GPU ignorés), `make check`, `make demo-vulkan-check` (validation à 0 message), `make demo-capture` verts ; ASan + UBSan : 545 / 545 sans signalement ; clone propre (`df005c7`) : tout vert. Après la revue de la PR #12 (`9423484`) : `make demo-test` **582 / 582**, GPU Vulkan **244 / 244**, GPU sur rasteriseurs logiciels **244 / 244**, `make check`, `make demo-capture`, `make demo-vulkan-check` verts. Après les optimisations (A61) : `make demo-test` **611 / 611**, GPU Vulkan **265 / 265**, GPU logiciel **265 / 265**, tout vert ; Vulkan par défaut ; 0,49 → 0,26 ms par image (Vulkan, release). 17 identifiants passent à Fait, 5 d'Absent à Partiel (G151 à G188) |
| **M14 Site vitrine et wiki** | **Livré côté code, sur `milestone/M14` ; rien n'est publié (publication après M6, au premier tag `v*` sur `main`)** | `docs/releases/M14.md` : `site/` (Astro 7 + Starlight ; **après la refonte : 64 pages**, couvrant M6 ; première livraison : 16 pages), `npm ci && npm run build && npm run check-links && npm run check-anchors` (après la refonte : 5375 liens internes, 1659 ancres, 0 cassé ; première livraison : 470 liens), `docker build` + `docker run` + `curl` (200, santé `healthy`), `.github/workflows/site.yml` (actionlint 0 erreur, jamais exécuté sur GitHub), `docs/DEPLOIEMENT_SITE.md` ; hébergement proposé en A74 |
| **M8 Interface avancée, scène, simulation, logique rechargeable** | **Fusionné dans `main` (PR #37), publié en `v0.7.0` (2026-11-29)** | `docs/releases/M8.md`, `docs/releases/M8-MR.md` : modules `scene`, `sim`, `app` ; clone propre (`8b255e6`) : `make all-debug` sans avertissement, `make demo-test` **924 / 924**, `make check`, `make e2e-init` (logique rechargée en 1,80 s sans perte d'état, `.cui` → vue recréée en 2,65 s), démo OpenGL et Vulkan sans message de validation, `--sim-agents 500 --seed 42` : même empreinte deux fois ; ASan + UBSan et TSan : voir « M8 lot L15 ». Totaux `docs/02` : Fait 68, Partiel 45, Absent 35 |
| **API simple** (jeux en scènes, `oro::` ; A100, hors des jalons de `docs/05`) | **Fusionné dans `main` (PR #74, 2026-12-08) ; `v0.8.0` préparée, tag et release par l'auteur** ; aucun son écouté, aucun essai en fenêtre | `docs/releases/API.md`, `docs/releases/API-MR.md` |
| **M10 Éclairage avancé** | **Livré côté code sur `milestone/M10` (lots L1 à L9, PR #81 à #141), fusionné dans `dev` (PR #142, 2026-12-11), correctifs #143 et #144 ; publié en `v0.9.0` (2026-12-13)** ; REN-15, REN-16 et REN-43 à valider par l'auteur (A166) | `docs/releases/M10.md`, `docs/releases/M10-MR.md` ; sections « M10 lot … » ci-dessous ; en fin de M10 : REN-42 Fait, REN-43 Fait (pas encore essayé par l'auteur à ce moment), REN-09, REN-15, REN-16 Partiel (REN-09 passe à « Fait, limite justifiée » en M10 bis L17) |
| **M10 bis Finition** | **Tous les lots fusionnés dans `milestone/M10bis`** (L1 à L21 et L4b, PR #96 à #158), jalon fusionné dans `dev` (PR #159) et validé par l'auteur ; corrections de validation (PR #161 à #185, A157 point 7, A159 à A164) et performances (PR #186 à #212, A165) dans `dev` ; `v0.10.0` préparée, tag et release par l'auteur | Sections « M10 bis, corrections de validation … » et « M10 bis lot … » ci-dessous ; `docs/releases/M10bis.md`, `docs/releases/M10bis-MR.md` ; totaux de `docs/02` : Fait 105, Partiel 19, Absent 33 (au lot L19 : Fait 84, Partiel 39, Absent 33) |
| **M11 Modules et addons** | **Livré côté code sur `milestone/M11`** (L1 à L11, PR #215 à #227), `v0.11.0` préparée ; à fusionner dans `dev` après la publication de `v0.10.0`, puis à essayer par l'auteur : lots L1 (format de `module.json`), L2 (installation), L3 (compilation avec le jeu), L4 (branchement au démarrage), L5 (empaquetage), L6 (adresses et mises à jour), L7 (module pilote), L8 (vitesse mesurée), L9 (modèles de départ) et L10 (guide d'un addon de rendu) ; A167 décidée | `docs/releases/M11.md`, `docs/releases/M11-MR.md` ; sections « M11 lot … » ci-dessous ; totaux de `docs/02` : Fait 112, Partiel 19, Absent 28 |
| **M15 Façade du projet** | **Site livré côté code, sur `feat/M15-site` (A114 : décisions par défaut à confirmer) ; documentation habillée et séparée, contenu non simplifié (G740) ; à relire par l'auteur** | Section « M15 : site vitrine et documentation » ci-dessous ; `docs/releases/M15.md` (brouillon) : vitrine Argile (5 pages), doc Starlight en `/docs/`, `npm run build` (81 pages, aucun avertissement), `check-links` 8785, `check-anchors` 2497, `check-etat`, `check-extraits` (99 lignes, 62 noms), image Docker |
| **SDK (`v0.6.2`, A76)** | **Livré côté code, dans `dev` ; revue CodeRabbit de la PR #15 traitée sur `fix/SDK-review1` ; Windows et macOS non essayés (G216)** | `docs/releases/v0.6.2.md` : paquet avec `deps/`, outil `orosmo` (`tools/engine-init-rs/src/`), gabarit à `OROSMO_VERSION` (`apps/demo/Makefile`), `Generated/` dans le projet. **État final (2026-11-26, `fix/SDK-review1`)** : `cargo test` 28 + 16 verts sans avertissement ; `make e2e-init` **vert** de bout en bout (G220 corrigé : `doctor` 13 ok, 0 erreur ; 2e build `orosmo build --json` sur moteur en lecture seule) ; `orosmo migrate` essayé à la main (échec annulé, succès) ; `make demo-test-unit` 426 / 426 ; `make check` OK. *Historique (2026-11-25, `788c332`)* : `e2e-init` rouge à `doctor` (G220), 14 tests `cargo` |

## M12 lot L2b : confiance et clés d'auteur (`feat/M12-L2b-confiance`, MOD-05, MOD-07, A172)

Branche `feat/M12-L2b-confiance` (2026-12-30), vers `milestone/M12`. Rien ne change dans le moteur ; un registre sans `trust.json` marche comme avant.
- **Mentions** : `trust.json` signé par la clé du registre (`index.rs` `parse_trust`, `Trust::level`) ; `verified` ou `trusted author` dans
  `add`, `search`, `info` ; pour une version que personne n'a vérifiée, un avertissement à l'installation.
- **Clé du serveur** : donnée par `trust.json`, elle signe l'index ; remplacée, la série repart (`registry.rs` `check_serial`).
- **Clé d'auteur** : `orosmo addon key`, signature dans l'archive (`author.rs`), gardée dans `orosmo.lock` et exigée à la mise à jour, sauf
  `--force` ou version vérifiée par le registre (`addon_set.rs`).
- **Tags** (lot L2c, `feat/M12-L2c-tags`) : clé `tags` de l'index, lue par `search` et `info`.
- **Vérifié** (Linux) : `cargo test --manifest-path tools/Cargo.toml -p orosmo` 125 / 125 (8 nouveaux : mentions, serveur piraté, changement d'auteur, clé,
  dépendance ajoutée, séries, tags).

## M12 lot L2 : installer par nom, changer de domaine (`feat/M12-L2-par-nom`, MOD-07, A171)

Branche `feat/M12-L2-par-nom` (2026-12-30), vers `milestone/M12`. MOD-07 passe à Partiel. Rien ne change dans le moteur.
- **Par nom** : `resolve.rs`, `orosmo addon search / info / add <nom>[@version]`, `--registry <nom|adresse>`, `update` ; versions et dépendances choisies ensemble.
- **Registre officiel** : connu d'office et préféré (`registry.rs` `with_official`), retirable ; plusieurs registres à côté. Son adresse vient de deux variables de compilation
  (`OROSMO_REGISTRY`, `OROSMO_REGISTRY_KEY`), à remplir (G1525).
- **Changement de domaine** : `moved_to` dans l'index signé ; `registry.rs` `open` lit les deux adresses et oublie l'ancienne après 30 jours de bon
  fonctionnement de la nouvelle, ou 7 jours de silence.
- **Vérifié** (Linux) : `cargo test --manifest-path tools/Cargo.toml -p orosmo` 115 / 115 (17 nouveaux) ; à la main, `film-grain` cherché, installé, mis à jour et
  retiré depuis un registre signé par OpenSSL. Le changement de domaine n'est essayé que par les tests, avec des adresses simulées.

## M12 lot L1 : index et registres (`feat/M12-L1-index`, MOD-05)

Branche `feat/M12-L1-index` (2026-12-29), vers `milestone/M12`. MOD-05 passe à Partiel. Rien ne change dans le moteur ni dans un projet.
- **Index** : `tools/engine-init-rs/src/index.rs`, lecture stricte d'`index.json`, signature Ed25519 vérifiée avant la lecture, archives comparées à leur
  taille et à leur empreinte.
- **Registres** : `registry.rs`, `orosmo registry add / list / remove / default / check`, `$OROSMO_HOME/registries.json`, série qui ne recule pas
  (sauf si le registre est retiré puis ajouté, G1521, ou si le fichier ne peut pas être écrit : un avertissement le dit).
- **Vérifié** (Linux) : `cargo test --manifest-path tools/Cargo.toml -p orosmo` 98 / 98 (17 nouveaux) ; à la main, un registre local signé par OpenSSL
  avec `film-grain` : accepté, puis refusé après un mot changé dans l'index. Aucun registre en `https` essayé (G1522).
- **Doc** : `docs/ADDON_REGISTRY.md`.

## M12 : registre d'addons et gestionnaire (`milestone/M12`, A168)

Branche `docs/M12-plan` (2026-12-29), vers `milestone/M12` (depuis `dev` à `5dd4fb0b`). **Plan et propositions seulement : aucun code.**
- **Découpage** : sept lots, `docs/05` « Découpage de M12 en lots ». MOD-05 à MOD-08 restent Absent.
- **Choix** : `docs/QUESTIONS.md`, A168, huit points avec une recommandation chacun (forme du registre, format de l'index, signature, choix des versions,
  publication, registres multiples, gestionnaire, hébergement officiel). Seul le point 8 attend une action de l'auteur (dépôt et clé), au dernier lot.
- **Ce qui existe déjà** (M11) : `ureq` en `https` seulement, `semver`, `ring` (SHA-256, et Ed25519 pour la signature), `orosmo.lock`, `addon pack`,
  `add` depuis une adresse avec `--sha256`.

## M11 : l'API simple dans un addon (`feat/M11-addon-simple-api`, MOD-01, A169)

Branche `feat/M11-addon-simple-api` (2026-12-30), vers `dev`, pendant la validation de M11 : demande de l'auteur, pour que la 0.11.0 l'ait. Rien ne change pour un jeu ou un addon existant.
- **API** : `ModuleContext::addMonitor<M>()` (`include/orosmo/app/module.hpp`, défini dans `simple.hpp`) ; `Game::startAddonMonitors` (`src/app/simple.cpp`),
  `Application::modules()`.
- **Vérifié** (Linux, OpenGL et Vulkan) : `tests/app/addon_monitor_tests.cpp` (4 cas) et un cas de `simple_reload_tests.cpp` ; un addon d'essai installé
  dans un projet. Totaux de `docs/02` inchangés.
- **Limite** : G1523.

Même branche, **demande de ray tracing matériel** (A170, EXT-03) : l'accès seulement, aucun effet.
- **API** : `ApplicationSettings::hardwareRayTracing`, `oro::Game::enableHardwareRayTracing`, clé `deviceFeatures` de `module.json` (`manifest.rs`, écrite
  dans `addons.cpp` par `addon_set.rs`, lue par `ModuleEntry::rayQuery`).
- **Vérifié** (Linux) : `tests/app/module_tests.cpp` (2 cas A170 : qui demande, et le chemin pris sur OpenGL et Vulkan), `cargo test -p orosmo`.

## M11 lot L11 : passe de confirmation, version 0.11.0 (`docs/M11-release`)

Branche `docs/M11-release` (2026-12-24), vers `milestone/M11`.

- **Confirmation** : les sept lignes MOD-01 à MOD-04 et MOD-09 à MOD-11 relues contre le code ; fichiers, symboles et tests cités existent. MOD-05 à MOD-08
  (registre) sont pour M12.
- **Version 0.11.0** : `mk/config.mk`, `vcpkg.json`, `tools/cui-rs/Cargo.toml`, `tools/engine-init-rs/Cargo.toml`, `tools/Cargo.lock`,
  `tools/vscode-cui/package.json`, pages du site. `film-grain` et `render-addon` demandent `^0.11` : ils emploient des fonctions neuves de cette version.
- **Notes** : `docs/releases/M11.md`, `docs/releases/M11-MR.md`.
- **Clone propre** : 0 avertissement ; 843 cas sans GPU et 951 cas graphiques réussis ; parité OpenGL et Vulkan ; `make e2e-init` avec une limite de 60 s
  (6,8 s pour recharger un projet `--simple`, G1497) ; `make addon-cost` mesuré une seconde fois, dans le bruit.

## M11 lot L10 : guide d'un addon de rendu (`feat/M11-L10-guide`, MOD-11)

Branche `feat/M11-L10-guide` (2026-12-24), vers `milestone/M11`. Aucun changement du moteur : un guide et son exemple.

| Élément | État | Preuve |
| --- | --- | --- |
| Guide « Écrire un addon de rendu » | Fait | `site/src/content/docs/guides/avance/addon-de-rendu.mdx` : un monde de voxels étape par étape (génération, tampons, culling, dessin, éclairage, ombres), règles de vitesse, coût mesuré ; rien de voxel n'est implémenté |
| Exemple livré avec le moteur | Fait | `tools/engine-sdk/examples/render-addon` (addon `block-field`), copié dans le paquet (`mk/engine.mk` `dist`) |
| Exemple construit et lancé | Fait | `make e2e-init` : installé depuis le paquet, image changée et identique d'un lancement à l'autre (OpenGL) |
| Extraits du guide à jour | Fait | `npm run check-extraits` : chaque ligne des blocs du guide existe dans l'exemple |

- **Vérifié à la main** : debug avec validations, OpenGL et Vulkan, ombres, éclairage global et TAAU : aucun message ; images des deux API égales à 10 pixels
  près sur 921 600. Mesuré : un million de colonnes, 0,34 ms de processeur par image (Intel Arc, Vulkan, 1920×1080).
- **Limite** : G1511. MOD-11 passe à Fait. Totaux de `docs/02` : Fait 112, Partiel 19, Absent 28.

## M11 lot L8 : aussi rapide que le moteur (`feat/M11-L8-vitesse`, MOD-10)

Branche `feat/M11-L8-vitesse` (2026-12-24), vers `milestone/M11`. Aucun changement du moteur : une mesure et un test.

| Élément | État | Preuve |
| --- | --- | --- |
| Le même effet dans le moteur et en addon | Fait | `make addon-cost` : `tools/addon_cost.py` recopie `src/renderer/post/bloom.cpp`, sa déclaration et ses shaders dans un addon ; `tools/e2e/addon/speed` (module et jeu de mesure) |
| Même image, mêmes instructions | Fait | octets de `scene.png` égaux ; `objdump` : 15 fonctions sur 15 identiques (`create`, qui charge les shaders d'ailleurs, à part) |
| Même temps | Fait | tableau de `docs/MODULES_AND_ADDONS.md`, « Vitesse » : tous les écarts dans le bruit, OpenGL et Vulkan |
| Appels par image, jamais par objet | Fait | `tests/app/module_tests.cpp` : 4 images, 4 appels de chaque rappel et de chaque passe, avec 1 puis 100 objets |

- **Tests** : `M11*` : 9 cas, 334 vérifications ; `tests/tools/test_addon_cost.py` : 6 cas, dont la copie du bloom actuel du moteur.
- **Revue de #225**, sur les lots déjà fusionnés : rappels des modules libérés avant le périphérique, `setView` trop tôt refusé, `SceneRenderer::findFeature`,
  retour arrière complet d'`orosmo addon` (verrou compris), modules du moteur mis à jour ensemble, `ENGINE_DIR` suivi ; 81 tests de l'outil.
- **Limite** : G1510. MOD-10 passe à Fait. Totaux de `docs/02` : Fait 111, Partiel 19, Absent 29.

## M11 lot L6 : adresses, mises à jour, paquets vcpkg (`feat/M11-L6-internet`, MOD-03)

Branche `feat/M11-L6-internet` (2026-12-24), vers `milestone/M11`. Aucun changement du moteur.

| Élément | État | Preuve |
| --- | --- | --- |
| `orosmo addon add https://… [--sha256 …]` | Fait | `tools/engine-init-rs/src/addon_set.rs` (`Source`, `check_url`), `main.rs` (`download_module`) : `https` seulement, sans mot de passe, taille bornée |
| `orosmo addon update [nom…]` | Fait | `update` : à l'adresse ou au moteur du projet ; fichiers identiques non réécrits |
| Paquets vcpkg d'un addon | Fait | `missing_packages`, `make add-dep` ; un paquet avec des fonctions est écrit en objet dans `vcpkg.json` |
| Archive bornée (G1501) | Fait | `install.rs` (`Limits`, `MODULE_LIMITS`) |

- **Tests** : `cargo test --manifest-path tools/Cargo.toml -p orosmo` : 79 cas, dont 4 nouveaux (adresse et mise à jour, empreinte, paquets, archive
  piégée). `make add-dep` essayé à la main avec un faux `vcpkg`, avec `jq` puis avec Python.
- **Limites** : G1508, G1509. MOD-03 passe à Fait. Totaux de `docs/02` : Fait 110, Partiel 19, Absent 30.

## M11 lot L7 : module pilote (`feat/M11-L7-pilote`, MOD-04, MOD-02)

Branche `feat/M11-L7-pilote` (2026-12-24), vers `milestone/M11`. Aucun changement du code du moteur ; un projet neuf reste générique.

| Élément | État | Preuve |
| --- | --- | --- |
| `modules/film-grain` | Fait | grain de film : `src/film_grain.cpp` (plugin `PostEffect`, composant `film_grain.FilmGrain`), shader, texture écrite par `tools/film_grain_texture.py` ; README |
| Preuve de bout en bout | Fait | `make e2e-init` : projet sans module, puis avec, image changée et déterministe ; mêmes empreintes par nom et par archive |
| Modules du dépôt vérifiés | Fait | `the_modules_of_the_repository_are_ready_to_ship` (`cargo test -p orosmo`) : valides, et acceptent la version du moteur ; formatés comme le reste (`tools/format_sources.sh`) |

- **Essai local** (Intel Arc, Mesa 26.1.6) : OpenGL et Vulkan donnent la même image à l'octet avec le module, et deux lancements aussi ; aucun
  message de validation.
- Totaux de `docs/02` : Fait 109, Partiel 20, Absent 30.

## M11 lot L5 : empaqueter un module, modules du moteur (`feat/M11-L5-paquet`, MOD-02)

Branche `feat/M11-L5-paquet` (2026-12-24), vers `milestone/M11`. Aucun changement du moteur.

| Élément | État | Preuve |
| --- | --- | --- |
| `orosmo addon pack [dossier] [-o dossier]` | Fait | `tools/engine-init-rs/src/addon_set.rs` (`pack`) : fichiers du module, mêmes octets à chaque fois |
| Modules livrés avec le moteur | Mécanisme fait, aucun module encore | `modules/` copié par `mk/engine.mk` (`dist`) ; `orosmo addon add <nom>`, `list --available` ; `orosmo update` les fait suivre |
| Installation et retrait tout ou rien | Fait | `commit`, `Swap` : une panne remet les dossiers et le verrou comme avant (revue de #219) |
| Changements à la main protégés | Fait | `inventory`, `fingerprint` : fichier ajouté, dépôt git ou manifeste effacé compris (revue de #219) |

- **Tests** : `cargo test --manifest-path tools/Cargo.toml -p orosmo` : 74 cas, dont 4 nouveaux.
- Totaux de `docs/02` : Fait 107, Partiel 21, Absent 31.

## M11 lot L4 : points d'accroche (`feat/M11-L4-accroche`, MOD-01)

Branche `feat/M11-L4-accroche` (2026-12-24), vers `milestone/M11`. Sans addon, aucun changement d'image ni de comportement.

| Élément | État | Preuve |
| --- | --- | --- |
| Fonction d'entrée appelée au démarrage | Fait | `include/orosmo/app/module.hpp`, `src/app/module.cpp`, `Application::startProjectModules` (`src/app/application.cpp`) ; liste écrite par `orosmo addon` dans `addons/addons.cpp` |
| Démarrage à la main | Fait | `ApplicationSettings::manualModules`, `Application::startModule`, `moduleStarted` |
| Rappels à côté de ceux du programme | Fait | `ModuleContext::onUpdate`, `onRender`, `onExit` |
| Effet avant le bloom et le tonemapping | Fait | `Application::addSceneFeature` |
| Shaders d'un addon qui incluent ceux du moteur | Fait | `ShaderLibraryConfig::includeRoots` de l'application : `shader/rhi` et `shader/include`, après le dossier du fichier |

- **Tests** : `cd apps/demo && ./bin/tests/tests -tc="M11*"` : 5 cas, OpenGL et Vulkan (ordre et rappels, démarrage à la main, capacité absente et
  erreurs, fichiers et shaders, place de l'effet) ; `cargo test -p orosmo` : 70 cas ; `make e2e-init` vérifie que l'addon `tint` démarre.
- **Limites** : G1506, G1507. MOD-01 passe à Fait. Totaux de `docs/02` : Fait 107, Partiel 20, Absent 32.

## M11 lot L3 : compiler les addons avec le jeu (`feat/M11-L3-build`, MOD-03)

Branche `feat/M11-L3-build` (2026-12-24), vers `milestone/M11`. Aucun changement du moteur : règles de construction et outil seulement.

| Élément | État | Preuve |
| --- | --- | --- |
| Sources, archives, en-têtes | Fait | `tools/engine-sdk/engine.mk` (« Addons of the project ») ; `apps/demo/Makefile`, modèle des projets, lie `ENGINE_ADDON_OBJS` et `ENGINE_ADDON_LIBS` |
| Shaders et ressources | Fait | `engine_copy_addons` : `bin/<type>/res/addons/<nom>/shader` et `res/` |
| `addons/addons.mk` | Fait | `addon_set.rs` (`make_text`, `refresh_make`) : écrit par `add`, `remove`, `sync`, relu avant `orosmo build` et `run` ; écart signalé par `make` |
| `compile_commands.json` | Fait | `tools/gen_compile_commands.py` (`read_addons`) |

- **Tests** : `cargo test --manifest-path tools/Cargo.toml -p orosmo` : 69 cas ; `python3 -m unittest discover -s tests/tools` : 70 ; `make e2e-init`
  construit un jeu avec deux addons (`tools/e2e/addon`), en debug et en release, puis les retire.
- **Essai local** : installation et construction debug et release de ces deux addons, programme et bibliothèque de jeu lancés. L'essai complet
  avec le retrait est fait par la CI.
- **Limites** : G1503, G1504.

## M11 lot L2 : installer un addon (`feat/M11-L2-installer`, MOD-03)

Branche `feat/M11-L2-installer` (2026-12-24), vers `milestone/M11`. Aucun changement du moteur ; un addon installé n'est pas encore compilé (L3).

| Élément | État | Preuve |
| --- | --- | --- |
| `orosmo addon add <dossier\|archive>…` | Fait | `tools/engine-init-rs/src/addon_set.rs` (`add`) : tout ou rien, fichiers du module seulement, version du moteur, dépendances, conflits et plateforme vérifiés, `--force` |
| `orosmo addon list [--json]`, `remove` | Fait | addon modifié ou ajouté à la main signalé ; `remove` refuse si un autre en dépend |
| `orosmo.lock`, `orosmo addon sync` | Fait | `fingerprint` (fins de ligne ignorées), `read_lock`, `write_lock`, `sync` ; aucun chemin de la machine dans le verrou |

- **Tests** : `cargo test --manifest-path tools/Cargo.toml -p orosmo` : 68 cas, dont 4 nouveaux (vie d'un addon, archives, dépendances et refus,
  changements à la main).
- **Limites** : G1501, G1502. Totaux de `docs/02` : Fait 106, Partiel 21, Absent 32.

## M11 lot L9 : modèles de départ (`feat/M11-L9-modeles`, MOD-09)

Branche `feat/M11-L9-modeles` (2026-12-24), vers `milestone/M11`. Aucun changement du moteur.

| Élément | État | Preuve |
| --- | --- | --- |
| `orosmo init --template minimal\|starter\|simple\|demo` | Fait | `tools/engine-init-rs/src/template.rs` (`resolve`, `create_demo`), `tools/engine-sdk/template-minimal/` ; un modèle inconnu est refusé avant de créer ou de télécharger quoi que ce soit |
| Projet enregistré : `orosmo template add`, `remove`, `list` | Fait | `create_from_user` : sorties de compilation écartées, nom et version du moteur mis dans `config.mk`, jamais par-dessus un fichier existant |
| Modèle par défaut : `orosmo template set-default` | Fait | `$OROSMO_HOME/templates/default` ; retiré avec son modèle |

- **Choix** : `demo` est l'exemple complet du moteur **du projet** (`examples/complet`), pas `apps/demo`, qui a besoin des règles de construction du
  dépôt. Un projet enregistré garde sa version du moteur : c'est avec elle qu'il se construit.
- **Tests** : `cargo test --manifest-path tools/Cargo.toml -p orosmo` : 64 cas, dont 5 nouveaux ; `make e2e-init` construit `demo`, `minimal`, puis un
  projet parti d'un modèle enregistré.
- **Limite** : G1505. Totaux de `docs/02` : Fait 106, Partiel 20, Absent 33.

## M11 lot L1 : format de `module.json` et vérification (`feat/M11-L1-manifeste`, MOD-01)

Branche `feat/M11-L1-manifeste` (2026-12-24), vers `milestone/M11`. Découpage du jalon : `docs/05` ; questions : A167.

| Élément | État | Preuve |
| --- | --- | --- |
| Format, `schema` 1 | Fait | `docs/MODULES_AND_ADDONS.md` ; `tools/engine-init-rs/src/manifest.rs` (`parse`) : toutes les erreurs d'un coup, clé inconnue refusée avec la plus proche |
| Manifeste comparé aux fichiers | Fait | `check_files` : dossiers absents ou vides, liens symboliques, noms que `make` découperait, noms égaux à la casse près |
| `orosmo addon check [dossier] [--json]` | Fait | `tools/engine-init-rs/src/addon.rs` ; code 0 ou 1 |
| Points d'accroche (`entry`, `provides`) | Déclarés seulement | branchés au lot L4, après A167 point 3 |

- **Tests** : `cargo test --manifest-path tools/Cargo.toml -p orosmo` (aussi dans `make cui-test`) : 59 cas, dont 12 pour le manifeste et 2 pour la
  commande ; les exemples de la documentation sont relus par un test.
- **Dépendance** : crate `semver` 1 (versions et contraintes, règles de Cargo ; MIT ou Apache-2.0, sans dépendance), dans l'outil seulement.
- **Limite** : G1500. Totaux de `docs/02` : Fait 105, Partiel 20, Absent 34 sur 159 lignes suivies (177 identifiants, avec MOD-10 et MOD-11).

## M10 bis, fin du jalon : version 0.10.0 (`docs/M10bis-release`, A166)

Branche `docs/M10bis-release` (2026-12-24), depuis `dev` (`cdccd2b1`). Aucun changement du moteur.
- **REN-15, REN-16 et REN-43** : états gardés. L'essai de l'auteur du 2026-12-24 a pu porter sur la scène par défaut, `make run` ignorant
  `ARGS` jusqu'à #214 ; il est à confirmer (A166).
- **Version 0.10.0** : `mk/config.mk`, `vcpkg.json`, `tools/cui-rs/Cargo.toml`, `tools/engine-init-rs/Cargo.toml`, `tools/Cargo.lock`,
  `tools/vscode-cui/package.json`, pages du site.
- **Notes** : `docs/releases/M10bis.md`, `docs/releases/M10bis-MR.md` (vérification depuis un clone propre). Journal du jalon conclu.
- Totaux (`node site/scripts/etat.mjs`) : **Fait 105, Partiel 19, Absent 33** sur 157 lignes suivies (175 identifiants).

## M10 bis, performances : réglages choisis par l'auteur (`fix/M10bis-perf-defauts`, A165)

Branche `fix/M10bis-perf-defauts` (2026-12-23), sur `fix/M10bis-perf4-eclairage`. L'état des identifiants de `docs/02` ne change pas.
- **Par défaut maintenant** : lumières sans ombre à demi-résolution dans l'API simple (G1380, G1470) ; TAA sur la profondeur de la scène (G1436) ;
  `stableClip` pour le TAA et le TAAU (G1495) ; SMAA qui corrige l'image finale sur place (G1491). Démo : `--taa-scene-depth`, `--taa-stable-clip`,
  `--smaa-on-output`, `--half-area-lights`, avec `off` pour l'ancien réglage.
- **Réflexions écran** (G1354) : marche corrigée, moins de colonnes sans reflet le long des arêtes.
- **Debug en fenêtre** (G1374) : contrôle Vulkan des accès entre fils coupé (`DeviceDesc::threadValidation`).
- **Tests** : `cd apps/demo && ./bin/tests/tests -tc="*TAA*,*SMAA*,SSR*,*G1380*,*launch options*"`. Démo : `make run ARGS="--scene lighting"`.

## M10 bis, performances : beaucoup de lumières avec d'autres effets (`fix/M10bis-perf4-eclairage`, G1470 à G1473)

Branche `fix/M10bis-perf4-eclairage` (2026-12-23), sur `fix/M10bis-perf4-base`. L'état des identifiants de `docs/02` ne change pas.
- **Ponctuelles et projecteurs sans ombre à demi-résolution** (G1470) : même réglage que les lampes de surface (`SceneRenderer::setHalfAreaLights`,
  `Game::setAreaLightHalfResolution`) ; passe « area.half ».
- **Bords des objets** (G1471) : les pixels auxiliaires des triangles ne font plus le calcul entier (`orosmoHalfHelper`) ; à partir de 32 lampes
  de surface, passe « area.edges » (`area_edges.comp`).
- **Verre** (G1472) et **lumières testées par quatre** (G1473, `GpuLightGroup`).
- **Mesuré** : `docs/PERF_BUDGETS.md`, « Beaucoup de lumières avec d'autres effets ».
- **Image** : dans le banc, 21 pixels sur 2,4 millions à plus de 1/255 au pire, 3 au plus (100 objets lumineux et 100 miroirs) ; un pixel à 5/255 avec
  100 lampes et 100 miroirs ; 1/255 au plus avec 100 ponctuelles.
- **Tests** : « G1470 packLights… », « G1470 half resolution also holds… » (`tests/renderer/area_light_tests.cpp`), `half_lighting_tests.cpp`,
  OpenGL et Vulkan. Commande : `cd apps/demo && ./bin/tests/tests -tc="*G1470*"`. Démo : `make run ARGS="--scene lighting"`.

## M10 bis, performances : effets d'image ensemble (`fix/M10bis-perf4-image`, G1490 à G1496)

Branche `fix/M10bis-perf4-image` (2026-12-23), depuis `fix/M10bis-perf4-base`. L'état des identifiants de `docs/02` ne change pas.
- **FSR 1** (G1494) : EASU s'arrête après quatre texels quand ils sont presque égaux (murs, ciel, dégradés doux). Moitié moins cher dans le banc et la cour.
- **SMAA** (G1491), `SmaaSettings::onOutput` : l'effet d'avant écrit la sortie, le SMAA y corrige les seuls carrés qui
  ont un contour (`RenderFeature::refinesOutput`, `leavesOutput`).
- **TAA** : graphe de passes gardé d'une image à l'autre (G1490, `RenderFeature::refreshPasses`) ; enregistré en dernier, il écrit la sortie
  lui-même (G1492, Vulkan).
- **`stableClip`** (G1495) : `TaaSettings::stableClip`, `TaauSettings::stableClip` : contours plus proches d'une image de
  référence, et passe moins chère : TAA −17 % dans le banc, −7 % dans la vallée ; TAAU −23 et −11 %. Des pixels de contours changent.
- **Mesuré** (`docs/PERF_BUDGETS.md`) : FSR 1 0,99 → 0,49 ms ; SMAA avec `onOutput`, total de l'image −8 à −11 % ; processeur, tous les effets ensemble, −14 % d'instructions.
- **Image** : TAA et TAAU sans `stableClip` identiques à l'octet, FSR 1 et TAA en dernier à 1/255 au plus ; SMAA avec `onOutput`, un contour au seuil bascule (72 pixels).
- **Tests** : « G1491 », « G1492 » (avec G1490) dans `tests/renderer/antialiasing_tests.cpp`, « G1494 », « G1495 » dans `uniform_area_tests.cpp`,
  OpenGL et Vulkan. Commande : `cd apps/demo && ./bin/tests/tests -tc="G149*"`. Démo : `make run ARGS="--scene valley --post hdr --upscale taau --render-scale 0.67"`.

## M10 bis, performances : anticrénelage et mise à l'échelle (`fix/M10bis-perf3-temporel`, G1430 à G1436)

Branche `fix/M10bis-perf3-temporel` (2026-12-23), depuis `dev`. L'état des identifiants de `docs/02` ne change pas.
- **TAA** (G1430) : l'historique devient la couleur de scène, sans copie (`RenderFeature::sceneColorUse`, `RenderGraphBuilder::handOffSceneColor`) ;
  information sur 8 octets au lieu de 16 ; `taa_resolve.frag` allégé, mêmes étapes, même image.
- **Option** (G1436, éteinte) : `TaaSettings::sceneDepth`, `--taa-scene-depth on` : profondeur de la scène au lieu d'un AOV ; l'image change dans une foule.
- **TAAU** (G1431) : SIMD16 au lieu de SIMD8 sur Intel, sortie écrite par la passe de résolution.
- **FSR 1** (G1432) : EASU en SIMD16, mêmes texels.
- **FXAA et SMAA** (G1433) : derniers effets de l'image, ils écrivent droit dans la sortie ; graphe gardé d'une image à l'autre.
- **SMAA** (G1434) : poids et mélange seulement dans les carrés qui ont un contour (`smaa_tiles.*`).
- **Mesuré** (`docs/PERF_BUDGETS.md`) : TAA 1,29 → 1,05 ms et plus de copie ; passe du TAAU × 0,61 ; SMAA 0,59 → 0,46 ms ; démo avec post-traitement −0,2 ms (plus de copie finale).
- **Image** : SMAA, FXAA et FSR 1 identiques à l'octet ; TAA identique dans une scène fixe, un pixel à 2/255 dans une foule animée ; TAAU, quelques pixels isolés.
- **Tests** : « G1430 », « G1433 », « G1434 », « G1436 » (`tests/renderer/antialiasing_tests.cpp`, `camera_effects_tests.cpp`), « G1431 » (`taau_tests.cpp`), OpenGL et Vulkan. Commande :
  `cd apps/demo && ./bin/tests/tests -tc="G143*"`. Démo : `make run ARGS="--post full --aa taa"`.

## M10 bis, performances : ombres de contact et lumières à ombre (`fix/M10bis-perf3-ombres`, G1450, G1451, G1453)

Branche `fix/M10bis-perf3-ombres` (2026-12-23), vers `dev`.
- **Ombres de contact** (G1450) : avec les ombres à demi-résolution, marche faite avant la scène dans la profondeur de la pré-passe, seulement
  dans les carrés de 16 × 16 pixels où quelque chose dépasse sur le chemin des rayons (`shadow_contact_tiles.comp`,
  `shadow_contact_reach.comp`, `shadow_contact.comp`) ; le matériau lit un bit par pixel (`OROSMO_CONTACT_MASK`). Plus de recopie de la
  profondeur ni de retard d'une image. Repli automatique quand un dessin opaque manque à la pré-passe (`RenderFeature::observePrepass`).
- **Lampes à ombre** : « shadow.half » s'arrête à la portée et au cône de la lumière (G1451) ; ses vues ne dessinent que les objets à sa
  portée (`ShadowFeature`, G1453).
- **Mesuré** : `docs/PERF_BUDGETS.md`, « Ombres de contact et lumières à ombre ».
- **Image** : identique à l'octet dans le banc (Vulkan et OpenGL, verre et objets mélangés compris), sauf avec le TAA (117 pixels sur 800 000
  au-delà d'un niveau, 14/255 au plus) ; dans le test, 0 à 2 pixels sur 77 760 par vue.
- **Tests** : « G1450 contact shadows before the scene… » (cinq caméras, dont une orthographique, comparées à l'ancienne marche ; aucun retard ;
  repli), « G1450 …, with a glass and a blended object… » (`simple_light_tests.cpp`) et « G1453 a local light draws only the casters it can light… », OpenGL et Vulkan.

## M10 bis, performances : boucle des lumières, lampes de surface en forward+ (`fix/M10bis-perf3-lampes`, G1420 à G1423)

Branche `fix/M10bis-perf3-lampes` (2026-12-23), sur `dev` (#202).
- **Programmes sans lumières de surface** (G1420) : tant que la scène n'en a pas, leur calcul n'est plus dans `mesh.frag`, `mesh_pbr.frag` ni
  le programme des foules (`OROSMO_NO_AREA_LIGHTS`, `LightManager::hadAreaLight`, `SceneRenderer::keepAreaLights`).
- **Boucle des lumières** (G1421) : portée vérifiée sur les 32 premiers octets d'une lumière (`GpuLight::reach`), Phong en produits scalaires
  (`lightFalloff`, `phongLobes` dans `shaders/include/orosmo/lights.glsl`).
- **Seuil de la tuile des lampes** (G1422) : `SceneRenderer::setHalfAreaMinimum`, 10 lampes, 3 avec une autre demi-résolution, le
  double en forward+.
- **Forward+** (G1423) : listes des clusters rangées, boucle à part et tuile pour les lampes de surface.
- **Mesuré** (`docs/PERF_BUDGETS.md`, « Boucle des lumières »), 1430 × 1683, Vulkan : 100 lumières ponctuelles
  17,5 → 5,1 ms par image (forward+ 6,7 → 3,2) ; 100 lampes de surface en forward+ 11,7 → 5,6 ; une seule lampe 1,9 → 1,3 ; vallée et foule
  revenues à leur temps d'avant le 2026-12-22.
- **Image** : 1/255 d'écart au plus dans la scène `lighting` et avec 100 lumières ponctuelles.
- **Tests** : « G1420 » à « G1423 » (`tests/renderer/area_light_tests.cpp`), `lights.glsl` (`forward_plus_tests.cpp`), foule avec et sans lampe
  (`tests/anim/crowd_tests.cpp`), Vulkan et OpenGL. Commande : `cd apps/demo && ./bin/tests/tests -tc="*G142*,*lights.glsl*,*one crowd agent*"`.
  Démo : `make run ARGS="--lights 100"`.

## M10 bis, performances : beaucoup d'objets avec les ombres et l'éclairage global (`fix/M10bis-perf4-geometrie`, G1480 à G1485)

Branche `fix/M10bis-perf4-geometrie` (2026-12-23), sur `fix/M10bis-perf4-base` (#205, #206 et #207).
- **Boîte des personnages animés** (G1480) : `Mesh::vertexBounds`, `setDeformedBounds`, calculée d'après la pose par `renderer::SkinnedGeometry`.
- **Captures des sondes** (G1481, G1485) : `captureFaceMask` écarte d'une face ce qui ne peut y écrire aucun texel ; dessins rangés par état
  (`StateOrder`), matrices lues en table (`FrameResources::modelTable`) ; portée d'une lumière vérifiée d'abord.
- **Vues d'ombre** (G1482) : casters préparés une fois par image, matrice par instance (`OROSMO_SHADOW_MERGED`), rien de relié entre deux.
- **Rejet hors champ** (G1483) : `SceneRenderer::setFrustumCulling` (allumé), `culledDrawCount`.
- **Foule dans la pré-passe** (G1484) : option éteinte, `CrowdRenderer::setDepthPrepass`, `SceneRenderSystem::setCrowdDepthPrepass`.
- **Mesuré** (`docs/PERF_BUDGETS.md`, « Beaucoup d'objets avec les ombres et l'éclairage global ») : 1000 personnages avec ombres et éclairage
  global : GPU 22,5 → 6,9 ms, processeur 110 → 8,7 ms ; 100 personnages : 6,2 → 5,0 et 14,9 → 3,1. Avec les ombres seules : 5,5 → 5,2 et
  14,8 → 6,6. Sans ombres ni éclairage global, et dans l'image complète : rien de changé.
- **Image** : identique à l'octet sur le GPU (Vulkan, 10 configurations du banc et la scène `lighting`) ; en pilotes logiciels, six configurations en Vulkan et en OpenGL,
  validation 0 message : identique, sauf une à 1/255.
- **Tests** : « G1480 » (`tests/anim/model_copies_tests.cpp`), « G1481 » (`probe_volume_tests.cpp`), « GI captures… » (`gi_tests.cpp`), « G1482 »
  (`shadow_tests.cpp`), « G1483 » (`scene_tests.cpp`), « G1484 » (`crowd_tests.cpp`), Vulkan et OpenGL. Commande :
  `cd apps/demo && ./bin/tests/tests -tc="*G148*,GI captures*"`.

## M10 bis, performances : copies de modèles et dessins regroupés (`fix/M10bis-perf3-modeles`, G1460 à G1467)

Branche `fix/M10bis-perf3-modeles` (2026-12-23), depuis `dev`.
- **Copies d'un modèle** (G1460, G1461) : un programme de skinning pour tous ; données du fichier, tampons et groupes des matériaux
  communs (`assets::GeometryCache`, `ModelLoader::loadShared`, `renderer::PbrMaterialPool`) ; sommets déformés dans un tampon commun
  (`renderer::SkinnedGeometry`), un envoi et un dispatch pour toutes (`AnimatedModel::dispatchAll`).
- **Dessins regroupés** (G1462, G1464) : `SceneRenderer::setDrawMerging` (allumé), `scene_renderer_merge.cpp`, `OROSMO_DRAW_TABLE` ;
  `renderer::MeshPool` pour les formes. `Mesh::vertexOffset()` est à donner à tout `drawIndexed`.
- **Plans à relief** (G1463), **transparents** (G1465), **foule** (G1466).
- **Mesuré** (`docs/PERF_BUDGETS.md`) : 1000 personnages : processeur 22,6 → 3,0 ms, GPU 4,4 → 1,8 ; 1000 modèles PBR : 11,2 → 1,0 et 4,0 → 1,8 ; 64 plans à
  relief : GPU 13,4 → 5,3 ; une copie de plus au chargement : 80 à 90 ms → moins de 0,1 ms. Rien de mesurable sur le temps des
  transparents.
- **Image** : identique à l'octet sur le GPU (Vulkan, 10 configurations) et en pilotes logiciels (6 configurations par API, validation : 0
  message) ; avec des lampes de surface, 1/255 au plus, venu de G1420 à G1423.
- **Tests** : `tests/anim/model_copies_tests.cpp`, `tests/renderer/mesh_pool_tests.cpp`, « G1463 heightPlane… »
  (`simple_compute_tests.cpp`), Vulkan et OpenGL. Commande : `cd apps/demo && ./bin/tests/tests -tc="*G146*"`.

## M10 bis, performances : lampes, ombres et shader de scène ensemble (`fix/M10bis-perf2-lumiere`, G1380, G1400)

Branche `fix/M10bis-perf2-lumiere` (2026-12-22), sur `fix/M10bis-perf-ombres`.
- **Lumières de surface à demi-résolution** (G1380, éteintes par défaut dans le moteur, allumées dans la scène `lighting`) :
  `SceneRenderer::setHalfAreaLights`, `Game::setAreaLightHalfResolution`, `--half-area-lights` ; passe « area.half » (`area_half.comp`), lue par `mesh.frag`
  (`area_upsample.glsl`). Seulement celles qui n'ont pas d'ombre.
- **Lampes ombrées** (G1400) : `packLights` les range avant les autres (`GpuLightHeader::firstUnshadowedArea`) ; une seule ombrée ne ramène
  plus toutes les lampes dans la boucle commune. `LightManager::setRealtimeShadows`, `--area-shadows on` dans la démo.
- **Mesuré** (`docs/PERF_BUDGETS.md`), scène `lighting`, 1430 × 1683, Vulkan : total des passes 8,5 → 7,0 ms, en fenêtre 126 à 128 → 163 à 164
  images par seconde, option allumée. Éteinte : image identique à l'octet, même temps.
- **Image**, option allumée : 10 pixels sur 2,4 millions au-delà d'un niveau, 2/255 au plus, Vulkan et OpenGL.
- **Tests** : « G1400 packLights » (`area_light_tests.cpp`), « G1400 a shadowed area light… » et « G1380 setAreaLightHalfResolution… »
  (`simple_light_tests.cpp`), « G1380 half-resolution area lights » (`gi_tests.cpp`), Vulkan et OpenGL.

## M10 bis, performances : lecture des ombres (`fix/M10bis-perf-ombres`, G1316, G1317)

Branche `fix/M10bis-perf-ombres` (2026-12-22), vers `dev`.
- **Shader** : une boucle sur les vues et un filtre pour toutes les ombres (`orosmoSlotShadow`, `shaders/rhi/shadow_receiver.glsl`) ; à
  demi-résolution, les bords calculés en entier le sont avant l'éclairage (`orosmoHalfShadowPrepare`).
- **Moteur** : `packShadowReceiver` écrit le bloc du GPU (`ShadowReceiverData`) depuis `ShadowGpuData`, inchangé ;
  `ShadowSettings::keepUnchangedViews` (faux ; vrai dans l'API simple), `Mesh::vertexRevision`.
- **Mesuré** (`docs/PERF_BUDGETS.md`) : total GPU de `--scene lighting` −9 % sous Vulkan ; « shadow.half » 1,33 → 0,60 ms.
- **Image** : 81 pixels sur 2,4 millions au-delà d'un niveau, 12/255 au plus ; `default`, `valley`, `mixed`, `anim` : 1/255 au plus,
  OpenGL et Vulkan.
- **Tests** : « G1316 packShadowReceiver » (sans GPU : projections, pénombre, volumes des ombres dédiées), « G1317 keepUnchangedViews »,
  « G1312 setShadowHalfResolution » (l'atlas gardé, puis redessiné avant la demi-résolution).

## M10 bis, performances : sondes de l'éclairage global (`fix/M10bis-perf-gi`, G1330 à G1332)

Branche `fix/M10bis-perf-gi` (2026-12-22).
- **Convergence** (G1330) : 14 captures par sonde après un changement au lieu de 72, 8 pour une grille neuve ; `--scene lighting` au repos
  après 432 images au lieu de 3 890, image à 1/255 près sous Vulkan et OpenGL. Lampe et néon éteints d'un coup : écart moyen à l'image finale
  2,35 → 2,27 après 60 images, 0,76 → 0 après 756.
- **Mesuré** (`docs/PERF_BUDGETS.md`) : `gi.half` 0,62 → 0,37 ms, `gi.project` 0,43 → 0,10 ms, `gi.reflection.filter` 0,48 → 0,35 ms et une
  image sur huit seulement.
- **Tests** : cas « G1330 » (fondu, sondes neuves) et « GI G1330 convergence » (nombre de captures, écart à 40 captures sans mémoire,
  cadence des reflets, bordures de l'atlas) ; cas GI verts sur Intel Arc et sur Mesa 25.2.8 (llvmpipe, lavapipe), Vulkan et OpenGL.

## M10 bis, performances : post-traitements, copies et transmission (`fix/M10bis-perf-post`, G1340 à G1346)

| Fonction | État | Preuve |
| --- | --- | --- |
| Post-traitements sans recopie (G1341, G1343, G1344) | Fait | `RenderGraphBuilder::nextSceneColor` / `replaceSceneColor`, `RenderFeature::acceptsSceneAddition`, `canPresentScene`, `presentScene` ; `TonemapFeature` ; cas « G1341 », « G1343 », « G1344 » de `tests/renderer/post_effects_tests.cpp` (OpenGL et Vulkan, 1/255 d'écart au plus) |
| Copie de la scène limitée au verre (G1340) | Fait | `transmissionReadRect`, `SceneRenderer::transmissionCopyArea` ; cas « G1340 » de `tests/renderer/transmission_tests.cpp` |
| Barrières Vulkan par nature de ressource (G1342) | Fait | `imageBarrier`, `accessesOf` (`src/rhi/vulkan/vk_sync.hpp`) ; suites `rhi*` avec la validation de synchronisation, 0 message |
| Image droit dans la fenêtre (G1346) | Fait ; pas de test automatique (il faut une fenêtre) | `ApplicationSettings::readableOutput` ; `apps/demo/bin/release/Orosmo --scene lighting --vsync off` |

Mesures : `docs/PERF_BUDGETS.md`, « Post-traitements, copies et transmission ».

## M10 bis, performances : réflexions écran (`fix/M10bis-perf-ssr`, G1350 à G1354)

Branche `fix/M10bis-perf-ssr` (2026-12-22), vers `dev`. L'état des identifiants de `docs/02` ne change pas (REN-15 attend toujours l'essai de
l'auteur).
- **Changé** : seuls les carrés de l'image où quelque chose reflète sont parcourus, pyramide en deux dispatchs, boucle de marche sans
  division (`src/renderer/post/ssr.cpp`, `shaders/rhi/post/ssr*.{comp,frag,vert,glsl}`).
- **Mesuré** (`docs/PERF_BUDGETS.md`) : réflexions 3,69 → 1,91 ms sous Vulkan (−45 % rapporté à la passe `scene`), somme des passes −7 % ;
  OpenGL, environ un tiers de moins sur les réflexions.
- **Image** : 65 pixels sur 2,4 millions au-delà d'un niveau, 9 au-delà de 8, 16/255 au plus, isolés au bord des reflets (arrondi de rayons rasants).
- **Option éteinte** : `SsrSettings::guideSpacing` (G1353), à décider par l'auteur.
- **Tests** : suites `renderer/ssr` et `renderer/ssr/gpu` (14 cas, OpenGL et Vulkan) ; nouveaux : « SSR Hi-Z skips nothing it should hit »,
  « SSR guide rays » (deux cas), « SSR Hi-Z and linear give the same picture on an odd-sized target ».
  Commande : `cd apps/demo && ./bin/tests/tests -ts="renderer/ssr*"`. Démo : `make run ARGS="--scene lighting"` (touche 3).

## M10 bis, performances : profondeur de champ, exposition, flou de mouvement (`fix/M10bis-perf3-optique`, G1440 à G1447)

Branche `fix/M10bis-perf3-optique` (2026-12-23). L'état des identifiants de `docs/02` ne change pas.
- **Exposition automatique** (G1440, `histogramStep`, `histogram.comp`) : un pixel lu par carré, au moins 256 par côté de l'image.
- **Profondeur de champ** (G1441, `dof_squares.vert`, `dof_dilate.frag`) : seuls les carrés flous sont dessinés, une zone de couleur unie n'est
  pas échantillonnée, la composition se mélange sur place à la scène.
- **Étalonnage et vignettage** (G1442, `RenderFeature::pixelStage`, `takesPixelStages`, `RenderGraphBuilder::pixelStages`) : appliqués dans la
  passe du tonemapping quand ils le suivent.
- **Flou de mouvement** (G1444, `motion_blur_squares.vert`) : caméra immobile, seuls les carrés où un objet bouge sont reconstruits ;
  caméra qui bouge, une lecture par échantillon au lieu de trois quand tout le voisinage bouge ensemble (G1447).
- **Processeur** : exposition automatique, profondeur de champ et flou de mouvement gardent le graphe de passes d'une image à l'autre
  (`declareSignature`, reste de G340).
- **Mesuré** (`docs/PERF_BUDGETS.md`) : profondeur de champ 1,62 → 0,81 ms, exposition 1,35 → 0,07 ms, flou de mouvement 0,33 → 0,14 ms (caméra
  qui tourne : 1,76 → 1,08), étalonnage et vignettage 0,39 → 0,06 ms ; les cinq ensemble, avec le bloom, 5,15 → 2,42 ms.
- **Image** : 1/255 d'écart au plus avec la version d'avant, sur toutes les configurations comparées.
- **Tests** : cas « G1440 », « G1441 », « G1442 », « G1444 » (`tests/renderer/post_effects_tests.cpp`, `camera_effects_tests.cpp`),
  OpenGL et Vulkan. Commande : `cd apps/demo && ./bin/tests/tests -tc="*G1440*,*G1441*,*G1442*,*G1444*"`.
  Démo : `make run ARGS="--post full --dof 8,1.4,85 --motion-blur 0.5"`.

## M10 bis, performances : cibles de la scène, verre et réflexions (`fix/M10bis-perf2-image`, G1381, G1410 à G1417)

Branche `fix/M10bis-perf2-image` (2026-12-22), sur la pile des six branches de performance. L'état des identifiants de `docs/02` ne change pas.
- **Réflexions écran** (G1410, G1411) : deux AOV au lieu de quatre (normales, `Aov::kReflectance`), profondeur de la scène lue directement
  (`RenderFeature::samplesSceneDepth`, `ssrDepthTerms`) ; la scène écrit 16 octets par pixel au lieu de 22, dans trois cibles au lieu de cinq.
- **Marche des réflexions** (G1417) : deux boucles au lieu d'une dans `ssr.frag`, mêmes cases dans le même ordre.
- **Pré-passe** (G1381) : elle n'efface plus les cibles qu'elle n'écrit pas.
- **Verre** (G1413, variante `OROSMO_PBR_TRANSMISSION` de `mesh_pbr.frag`) : ni demi-résolution, ni ombre d'une lumière négligeable, ni sondes
  ni lampes hors du reflet quand il ne diffuse rien.
- **Mesuré** (`docs/PERF_BUDGETS.md`) : total GPU de l'image × 0,941 sous Vulkan (6,94 → 6,5 ms), × 0,920 sous OpenGL ; `transmission` × 0,36, pré-passe
  × 0,80, `post.ssr.trace` × 0,92.
- **Image** : 1/255 d'écart au plus, aucun pixel au-delà.
- **Essayé, non gardé** : normales de la pré-passe gardées par la scène (G1412), bloom en neuf lectures (G1414 : image changée).
- **Tests** : cas « G1410 », « G1411 », « G1413 » (`tests/renderer/aov_tests.cpp`, `ssr_tests.cpp`, `transmission_tests.cpp`), OpenGL et
  Vulkan. Commande : `cd apps/demo && ./bin/tests/tests -tc="*G1410*,*G1411*,*G1413*"`. Démo : `make run ARGS="--scene lighting"`.

## M10 bis, performances : travail du processeur (`fix/M10bis-perf-cpu`, G1370 à G1374)

Branche `fix/M10bis-perf-cpu` (2026-12-22). Demande de l'auteur : chercher tous les gains possibles, partie par partie.
- **Encodeurs** (`src/rhi/lazy_message.hpp`, `vk_encoder.cpp`, `gl_encoder.cpp`) : texte d'erreur composé seulement en cas d'échec, liaisons
  déjà enregistrées non répétées (`src/rhi/vulkan/README.md`, « Liaisons déjà enregistrées »).
- **Captures de sondes** (`GiFeature::recordCapture`, `gi_sky.*`) : chaque face n'enregistre que les dessins qu'elle voit, un ciel par atlas.
- **Renderer** : `BindGroupCache`, `PostEffect::declareSignature` (graphe gardé avec les post-traitements, G340 en partie),
  `PipelineCache` et AOV sans allocation ; pilote moins interrogé ; texte mesuré une fois dans l'interface.
- **Mesuré** (`docs/PERF_BUDGETS.md`) : 25,1 → 1,7 million d'instructions et 6 598 → 1 820 appels Vulkan par image en release, 74,4 → 16,4
  millions en debug avec la validation. Image identique à l'octet.
- **Tests** : « bindings follow each draw… », « GI captures: each face records only the draws it can see… », « post effects keep the
  graph… », « BindGroupCache… », sur OpenGL et Vulkan. Proposé, non fait : G1374.

## M10 bis, performances : lumières de surface et objets lumineux (`fix/M10bis-perf-lampes`, G1361 à G1365)

Branche `fix/M10bis-perf-lampes` (2026-12-22), depuis `dev`.
- **Pavé en une lumière** (G1361) : les six rectangles d'un cube qui luit sont réunis à l'envoi (`packLights`, `boxLightFromFaces`,
  `light.cpp`) ; portée calculée sur le processeur, lumières vides sautées (`GpuLight::next`).
- **Calcul de loin** (G1363) : développement au second ordre (`areaLightFar`, `area_lights.glsl`), polygone exact de près ; matrice du lobe
  de `mesh.frag` en polynôme (G1362).
- **Boucle à part** (G1364) : `OROSMO_AREA_LIGHTS_APART`, pour les lumières de surface sans ombre (G1400).
- **Mesuré** (`docs/PERF_BUDGETS.md`), scène `lighting`, 1430 × 1683, pleine résolution : temps GPU de l'image −21 %
  sous Vulkan, −18 % sous OpenGL ; passe de scène 5,9 → 3,2 ms, total 15,3 → 12,4 ms (Vulkan, machine calme).
- **Image** : 12 pixels sur 2,4 millions changent de plus de 1/255, dont 4 de plus de 8 (34 au plus), au bord de la boule de verre, où
  Vulkan et OpenGL différaient déjà autant avant ce changement.
- **Tests** : cas « G1361 », « G1363 » (`tests/renderer/area_light_tests.cpp`), « G1364 » (`tests/app/simple_light_tests.cpp`), Vulkan et
  OpenGL. Démo : `apps/demo/bin/release/Orosmo --scene lighting`.

## M10 bis, performances : ombres à demi-résolution (`feat/M10bis-ombres-demi`, G1314)

Branche `feat/M10bis-ombres-demi` (2026-12-21), PR #192 vers `dev`, construite sur la PR #191 (à fusionner avant).
- **Ombres** : `ShadowSettings::halfResolution` (faux par défaut), passe « shadow.half », `Game::setShadowHalfResolution`,
  `--half-shadows on|off` dans la démo (allumé).
- **Mesuré** (`docs/PERF_BUDGETS.md`) : 18,6 → 16,2 ms de GPU sous Vulkan (20,6 sans aucune demi-résolution) ; en fenêtre, 42 → 48 images par
  seconde en pleine résolution.
- **Image** : 0,04 % des pixels au-delà de 8 niveaux, 30/255 au plus, dans les pénombres.
- **Bords au choix** (G1315, demande de l'auteur) : `setHalfResolutionEdges`, `--half-exact-edges on|off` ; rapides : 17,9 → 16,9 ms.
- **Tests** : cas « G1312 setShadowHalfResolution » (cinq lumières ombrées, forme qui ne reçoit pas d'ombre, ombres de contact, éteint :
  image d'avant à l'octet).

## M10 bis, performances : éclairage global à demi-résolution (`feat/M10bis-gi-demi`, G1312, G1313)

Branche `feat/M10bis-gi-demi` (2026-12-21), PR #191 vers `dev`. Accord de l'auteur après l'essai de G1311.
- **Moteur** : `HalfLighting`, passe « half.guide », `RenderFeature::halfLightingTiles` et `declareHalfLighting` ; lots d'instances dans la
  pré-passe de profondeur (`drawCustom` avec un second rappel, `SceneDrawInfo::prepassFlag`).
- **Éclairage global** : `GiSettings::halfResolution` (faux par défaut), `Game::setGlobalIlluminationHalfResolution`, `--half-gi on|off` dans la
  démo (allumé).
- **Image** : 9 pixels sur 2,4 millions au-delà d'un niveau dans la scène `lighting` (2/255 au plus), OpenGL et Vulkan.
- **Mesuré** (`docs/PERF_BUDGETS.md`) : 20,6 → 18,6 ms de GPU sous Vulkan, 25,0 → 24,2 sous OpenGL ; en fenêtre, 39 → 42 images par seconde.
- **Tests** : cas « G1312 » (tuiles, boîte de Cornell, API simple). Limite : G1313.

## M10 bis, correction : coût par effet de `--scene lighting` (`fix/M10bis-perf-analyse`, G1308 à G1311)

Branche `fix/M10bis-perf-analyse` (2026-12-21), PR #189 vers `dev`. Demande de l'auteur : un tableau effet par effet, puis le plus de gains
possible (25 FPS en release dans sa fenêtre).
- **Mesure** : `tools/lighting_costs.py --isolated` (chaque effet seul), option `--glass on|off` de la démo.
- **Shaders** : lampes éloignées en sept points (`ltcFar`), grille de sondes lue une fois, pyramide de la SSR à partir du niveau 1.
- **Démo** : résolution dynamique allumée d'office en fenêtre (touche 8) ; jamais pour les captures ni les mesures.
- **Mesuré** (`docs/PERF_BUDGETS.md`) : tout allumé, 19,8 → 18,1 ms de GPU ; en fenêtre 1430 × 1683, 36 → 39 à 43 images par
  seconde en pleine résolution, 71 à 74 avec la résolution dynamique. Image : 1/255 d'écart au plus.
- Limite : G1311 (shader de scène en SIMD8 seulement).

## M10 bis, correction : performances de `--scene lighting` (`fix/M10bis-perf-lighting`, G1306, G1307)

Branche `fix/M10bis-perf-lighting` (2026-12-15), PR #186 vers `dev`. Demande de l'auteur : 16 FPS avec tous les effets, 50 sans.
- **Shaders** (`area_lights.glsl`, `mesh.frag`, `mesh_pbr.frag`, `shadow_receiver.glsl`) : LTC sans `acos` ni tableau de sommets,
  ombre non lue quand la lumière n'apporte rien, disque de Vogel par rotations. Signatures publiques inchangées.
- **`DeviceDesc::syncValidation`, `ApplicationSettings::syncValidation`** (vrais par défaut) : la démo les coupe en fenêtre, les
  garde sans fenêtre. `ENGINE_VULKAN_SYNC_VALIDATION` l'emporte.
- **Démo `lighting`** : passe de profondeur préalable (REN-04), touche 8 et `--dynamic-resolution` (REN-20, FSR 1).
- **Mesuré** (`docs/PERF_BUDGETS.md`) : passe de scène 35,6 → 10,8 ms (Vulkan) et 38,2 → 12,3 ms (OpenGL) en 1080p ; en fenêtre
  1430 × 1683, debug sans vsync, 16 à 19 → 34 à 39 FPS ; release avec résolution dynamique, 60 FPS.
- **Vérifié ici** (g++ 13.3) : `make all-debug` et `make all-release` sans avertissement ; `make check` vert ; formatage correct ;
  `make demo-capture` et `make demo-vulkan-check` dans la tolérance, validation silencieuse ; cas ciblés (lumières de surface,
  ombres, forward+, `lighting`, options de lancement) verts. Suite complète et ASan : CI.
- Limites : G1306 (sous 60 FPS sans la résolution dynamique ; GPU du portable bridé par sa limite de puissance).

## M10 bis, correction : reformatage de l'arbre et contrôle du formatage bloquant (`chore/M10bis-format`, G1260)

Branche `chore/M10bis-format` (2026-12-15), PR #185 vers `dev`. Décision de l'auteur : A164 point 3 (2026-12-14).
- **Un seul commit de reformatage**, `7023c8f7` « style(G1260) » : `sh tools/format_sources.sh` avec clang-format 19.1.1 (la
  version du paquet Ubuntu 24.04 de la CI ; `.clang-format` inchangé) sur `include/`, `src/` et `tests/` : 427 fichiers,
  +11 080 / −7 602 lignes. Hors espaces (fichiers comparés avant et après, espaces et `//` retirés) : commentaires rewrappés,
  `using` triés, chaînes coupées en littéraux concaténés, continuations de macros ; aucun changement de sens.
- `.git-blame-ignore-revs` : liste ce commit ; `git blame` le saute (GitHub le lit seul ; en local :
  `git config blame.ignoreRevsFile .git-blame-ignore-revs`).
- **Job « Format (clang-format 19) » bloquant** (`.github/workflows/ci.yml`) : tous les fichiers, sans `--base`, plus de
  `continue-on-error`. Pas un contrôle requis du ruleset `28281870` : à décider par l'auteur.
- `tests/apps/demo_lighting_scene_tests.cpp` : le cas du panneau de `--scene lighting` rend le commutateur global des minuteries
  GPU par une garde, même si un `REQUIRE` échoue (revue Revuo de #184).
- Documentation : `docs/02` TEST-02 (reste Partiel : clang-tidy), GAPS G1260 corrigé, `README.md`, site (tests et contrôles,
  contribuer, état), brouillon `docs/releases/M10bis.md`, journal.
- **Vérifié ici** (g++ 13.3) : `sh tools/format_sources.sh --check --clang-format <19.1.1>` : « 608 fichier(s) vérifié(s),
  formatage correct » ; `make all-debug` sans avertissement ; `make check` vert ; `-ts="apps/demo-lighting*"` : 12 cas, 1918
  assertions, verts ; suite complète : jobs de tests de la CI de la PR #185.

## M10 bis, réponses de l'auteur du 2026-12-14 (A163, A164) : états de `docs/02`

Branche `docs/M10bis-reponses-2026-12-14`, documentation seulement. Réponses de l'auteur aux questions ouvertes du brouillon
`v0.10.0` (`docs/QUESTIONS.md`, A163 et A164) :
- **WEB-03 → Fait** : critère lu comme « chaque PR qui peut changer l'image » (A163) ; le filtre de chemins de `site.yml` reste.
- **RHI-14 → Fait** : critère amendé comme `docs/03` §8.5 (références OpenGL, Vulkan comparé à OpenGL) ; limite G1246. Résultat vérifié : `make demo-vulkan-check` vert en CI de `dev` (run `49440809912`, `2da8b5fb`, 2026-12-15, même code que cette PR : 7 configurations, 14 comparaisons « OK », dont 13 à 0,28 % ou moins et `hud/ui` à 2,63 % ; validation Vulkan silencieuse)
  (`valley` et `valley-dusk` sans référence).
- **REN-35 et UI-09 → « Fait, limite justifiée »** (G1288, G1277). Le tableau « Limites justifiées » du site reçoit aussi
  RHI-08, RHI-11, TOOL-03 et TEST-03, déjà dans cet état.
- TEST-02 reste Partiel : clang-tidy gardé dans le critère, job indicatif plus tard ; reformatage de l'arbre décidé (un commit,
  puis contrôle bloquant, G1260), fait en dernier.
- G1304 : corrigé par `fix/M10bis-bloom-recreate` (#183). REN-15, REN-16 et REN-43 : états gardés jusqu'à l'essai de l'auteur.
- Totaux (`node site/scripts/etat.mjs`) : **Fait 105, Partiel 19, Absent 33** sur 157 lignes suivies (175 identifiants).
- Compte des cas : sur `b782291c`, `apps/demo/bin/tests/tests -ltc --no-skip | tail -1` donne **1712** ; sans `--no-skip`,
  `-ltc` écarte les 8 cas marqués `skip` et donne 1704 (les deux chiffres cités plus bas sont ceux de `--no-skip`).

## M10 bis, correction : bloom et tonemapping recréés sans être perdus (`fix/M10bis-bloom-recreate`, G1304, 2026-12-14)

Décision de l'auteur du 2026-12-14 (corriger G1304 avant `v0.10.0`). `reappendBloomAndTonemap` (`src/app/application.cpp`)
crée les deux nouveaux effets, réglages et état recopiés, avant de retirer les anciens : un échec de création laisse tout en
place. Même schéma que `reappendCameraEffects` (#177). Test « G1304 bloom and tonemapping redone after the reflections added
later : same picture, still last in the graph » (`tests/app/simple_light_tests.cpp`, OpenGL et Vulkan). Résultat (2026-12-14,
Intel Arc, Mesa 26.1.6) : `-tc="*G1304*,API-40*,*REN-20*,M10-L3*"` : 52 cas, 22 179 assertions, verts. Limite : le chemin
d'échec n'a pas de test (pas de point d'injection, G1304).

## M10 bis, correction : panneau de performances de `--scene lighting` (`fix/M10bis-lighting-hud`, 2026-12-14)

Demande de l'auteur (« pourquoi si peu de FPS ; ajoute la vue des FPS et toutes les données sur la scène lighting »).

- **Fait** : la scène montre le panneau de performances de la démo (`cui::PerformanceView`, thème `themes/hud.json`) en
  fenêtre : `--hud` (niveau de départ), `Ctrl+F` (niveau suivant), `--ui off` (aucun panneau). Lignes propres à la scène
  (`demo::writeLightingHudText`, `demo::frameLimitText`, `apps/demo/src/scene/lighting_scene.cpp`) : mise à jour et dessin
  (`FrameStats`, attente comprise), somme et détail des passes GPU (les plus chères d'abord), limite estimée (GPU, vsync ou
  CPU), build (debug : validation graphique demandée), appels de dessin, lumières, état de l'éclairage global (`GiStats`), effets.
  Minuteries GPU selon `--gpu-timings` (`auto` : niveaux full et graph). Pas de panneau en capture, cuisson ou
  `--perf-report` : `settings.ui` reste faux, images et mesures inchangées. La dernière ligne de la vue vient de
  `PerformanceStats::hint` (la cour garde « Esc: Open UI   Ctrl+F: HUD level »).
- **Diagnostic des FPS** (Intel Arc, Mesa 26.1.6, 1280 × 720, `--perf-report` de 600 images, 450 mesurées) : debug Vulkan
  54,9 ms (18 FPS, travail CPU 54 ms : couches de validation) ; même binaire, validation coupée
  (`VK_LOADER_LAYERS_DISABLE=VK_LAYER_KHRONOS_validation`) 16,4 ms ; release Vulkan 16,5 ms (61 FPS, CPU 4,6 ms, passe
  `scene` 10,5 ms) ; release OpenGL 19,5 ms (51 FPS). La vsync, allumée par défaut, plafonne vers 30 FPS sur ce bureau
  (COSMIC, Wayland).
- **Tests** (2026-12-14, Intel Arc, Mesa 26.1.6, OpenGL et Vulkan) : « M10bis lighting HUD: the frame limit names the GPU,
  vsync or the CPU… », « M10bis lighting HUD: the scene's own lines replace the demo's… », « M10bis lighting HUD: the
  performance panel is shown with the scene's measures, and Ctrl+F changes its level » ; suites `apps/demo-lighting*` :
  12 cas verts ; `demo_performance_tests.cpp` : 7 cas verts ; `make demo-test-unit` : 839 cas verts ; `make check` vert ;
  capture `lighting` comparée à `scene-opengl-lighting-1280x720.png` : 0,1998 % (inchangé).
- **Limite** : attente (vsync, GPU) non séparée du travail CPU (G1305) ; `--fps-limit` reste refusé par la scène (G1125).
- Démo : `apps/demo/bin/release/Orosmo --scene lighting --vsync off` (`make all-release`).

## M10 bis, corrections de validation (2026-12-13 et 2026-12-14) : les PR `fix/M10bis-*` et les états de `docs/02`

Branche `docs/M10bis-etats-corrections` (depuis `dev` à `67302f64`), 2026-12-14. Lot de documentation seulement (« lot des
états ») : après la validation de M10 bis par l'auteur, ses réponses (A157 point 7, A159 à A162, `docs/QUESTIONS.md`) ont
donné des PR de correction vers `dev`. Ce lot reporte leurs effets dans `docs/02` (états et preuves), cette page, le
brouillon `docs/releases/M10bis.md`, `docs/GAPS.md` (G1304) et le site (page « État du moteur », journal). Aucun code ne
change. Les PR #161 à #180 sont toutes fusionnées dans `dev`, qui est à `b782291c` (fusion de #178, la dernière, le 2026-12-14) ; c'est l'état qui fait foi ci-dessous.

| PR | Branche | Correction | Preuve donnée par la PR (tests, résultat) |
| --- | --- | --- | --- |
| #161 | `fix/M10bis-init-path` | `orosmo init [nom] -C <dossier>` (A161 point 4) ; sans `-C`, rien ne change | `cargo test -p orosmo` : 43 cas, 0 échec (dont `init_uses_the_directory_given_by_c`) ; G1280 |
| #162 | `fix/M10bis-ci` | CI : `linux-clang` bloquant, clang 19 du paquet d'Ubuntu, bibliothèque de `<stacktrace>` choisie d'après la libstdc++ (`_GLIBCXX_RELEASE`, `tools/engine-sdk/engine.mk`, `OrosmoConfig.cmake`), `sh tools/format_sources.sh --check [--base <rev>]` et job « Format » **consultatif**, comparaison à `scene-opengl-demo` bloquante, `make demo-vulkan-check` en CI (A160 points 6 à 8, A162 points 22 et 28 b, c) | `make all-debug` sans avertissement (g++ 13.3 → `-lstdc++_libbacktrace`), `make check` OK ; jobs de la CI de la PR ; G1230, G1260, G143 |
| #163 | `fix/M10bis-perf-report-game` | `oro::Game::setPerfReport` / `perfReport`, `setPerfWarmupFrames` / `perfWarmupFrames` (A157 point 7) | `tests/app/simple_perf_report_tests.cpp` : cas « M10bis perf report Game… », verts (dont le rapport écrit après 6 images sans fenêtre) ; G1281 |
| #164 | `fix/M10bis-theme-constants` | `Theme::numberToken` ; `textField.minChars`, `plot.width`, `plot.height`, `scroll.stepLines`, `tooltip.offsetX`, `tooltip.offsetY` lus dans le thème (UI-07, A162 point 17) | suites `ui/theme`, `ui/widgets`, `ui/layout`, `ui/controls` : 48 cas, 708 assertions, verts ; rendu inchangé ; G111 fermé, G1282 |
| #165 | `fix/M10bis-texture-copy` | `CommandEncoder::copyTexture` (OpenGL `glCopyImageSubData`, Vulkan `vkCmdCopyImage`), `TextureToTextureCopy`, `textureCopyCompatible` (RHI-05, A162 point 2) | `tests/rhi/rhi_device_tests.cpp` : 3 cas « copyTexture: … », 232 assertions, OpenGL et Vulkan, validation à 0 ; G1250 fermé, G1293 |
| #166 | `fix/M10bis-ui-scroll-focus` | les `ScrollView` défilent du minimum vers le widget qui prend le focus au clavier ou à la manette (`Ui::scrollIntoView`, UI-09, A162 point 18) | `tests/ui/navigation_tests.cpp` : 3 cas « UI-09 … ScrollView … » ; `tests/ui/*` 148 cas, 7256 assertions, verts ; G222 fermé, G1277 |
| #167 | `fix/M10bis-anim-lod` | LOD des modèles animés et des foules : `AnimatedModel::useClipsOf`, `Clip::stretched`, `Clip::remapped`, `Entity::setLod` d'un modèle animé, `SceneRenderSystem::setCrowdLod` (ANIM-07, nouvelle ligne, A162 point 25) | `tests/anim/animated_lod_tests.cpp`, `tests/app/simple_animation_lod_tests.cpp`, `tests/app/crowd_lod_tests.cpp`, OpenGL et Vulkan, validation à 0 ; G1216 fermé, G1265 à G1267 |
| #168 | `fix/M10bis-bake-assets` | l'empreinte d'une cuisson vient des sources, gardée dans le `.asset` (`assets::MeshPrimitive::sourceFingerprint`, `LightmapContributor::fingerprint`) : une cuisson faite en debug est lue par la version finale (REN-16, A162 point 9) | cas « M10bis-G1090 … » (`tests/app/simple_lightmap_model_tests.cpp`, OpenGL et Vulkan ; `tests/assets/object_asset_tests.cpp`) : 2 cas, 247 assertions, le premier échouait avant ; G1090 fermé, G1273, G1274 |
| #169 | `fix/M10bis-emissive-shadow` | vérification : l'ombre du soleil d'un objet lumineux reçoit bien sa lumière (rendu juste, aucun changement du moteur ; REN-43) | cas « REN-43 a glowing cube lights the floor in its own sun shadow… » (`tests/app/simple_glow_light_tests.cpp`, OpenGL et Vulkan), 74 assertions ; G1301 |
| #170 | `fix/M10bis-lighting-toggle-gi` | plantage Vulkan en éteignant la GI de `--scene lighting` (touche 6) : `Application::followSceneDefines` refait les programmes imposés ; OpenGL refuse maintenant comme Vulkan un dessin dont le programme lit une liaison absente (G1295, G1296) | `tests/apps/demo_lighting_scene_tests.cpp` (touches de l'auteur, chaque effet éteint puis rallumé), `tests/app/simple_gi_tests.cpp`, `tests/rhi/rhi_device_tests.cpp` (G1296), OpenGL et Vulkan ; ces cas échouaient avant |
| #171 | `fix/M10bis-dossiers` | dossiers en snake_case : `src/third_party/`, démo `scene/`, `sim/`, `ui/`, `ui/views/`, `demo_game/` (A162 point 23 ; `git mv` dans un commit à part) | suite complète : 1640 cas, un échec de mesure de temps vert relancé seul ; `make check`, `make cui-test` OK ; Windows et macOS par la CI |
| #172 | `fix/M10bis-vk-depth-layout` | Vulkan : une profondeur `kSampled` sans `kRenderTarget` repose en `SHADER_READ_ONLY_OPTIMAL` (`restLayoutFor`, G1294, trouvé par #165) | cas « a depth texture with kSampled only is uploaded, read back and sampled at rest (G1294) » : 5 messages VUID avant, validation à 0 après ; G1294 fermé |
| #173 | `fix/M10bis-lighting-camera` | caméra libre dans `--scene lighting` (ZQSD, souris, `R` remet la vue) | cas « M10bis-G1297 lighting scene: without input the camera keeps its start view » (OpenGL et Vulkan) ; captures inchangées ; G1297 |
| #174 | `fix/M10bis-ssr-quality` | réflexions écran sans marches ni reflets faux : pyramide Hi-Z la plus lointaine, confiance selon l'épaisseur, cône du reflet, fondu des rayons vers la caméra (REN-15) | `renderer/ssr*` : 10 cas, 647 assertions, OpenGL et Vulkan ; « SSR Hi-Z behind an occluder… » : 21 rayons sur 21 contre 0 avant ; pyramide et marche +0,28 ms (Vulkan, 1,27 → 1,55) et +0,15 ms (OpenGL, 1,74 → 1,89), médiane de trois `--perf-report` ; G1298 à G1300 |
| #175 | `fix/M10bis-mingw-gcc16` | `tests/assets/object_asset_tests.cpp` compilable par GCC 16.2 (MinGW, `-Werror=nonnull`) et sous ASan (GCC 13) | jobs Windows MinGW et ASan + UBSan de la PR |
| #176 | `fix/M10bis-debug-views` | vues de debug `cascades` et `clusters` (`DebugView::kCascades`, `kClusters`, démo `--debug-view`, REN-35, A162 point 12) | cas « REN-35 (G1043): cascade debug view… » (86 assertions) et « REN-35 (G1043): cluster debug view… » (66), OpenGL et Vulkan ; G170 et G1043 fermés, G1288 |
| #177 | `fix/M10bis-camera-effects-api` | profondeur de champ (*depth of field*), flou de mouvement (*motion blur*), résolution dynamique et mise à l'échelle dans l'API simple (`Game::setDepthOfField`, `setMotionBlur`, `setDynamicResolution`, `setUpscaler`), dans `Application` et en options (REN-20, A162 point 10) | `tests/app/simple_camera_effects_tests.cpp` (7 cas « REN-20 … » ; image identique à l'octet une fois l'effet éteint), `tests/demo/launch_options_tests.cpp` ; démo par défaut identique à l'octet ; G1033, G1053, G1115 fermés, G1283 à G1287 |
| #178 | `fix/M10bis-decisions-doc` | documentation : réponses de l'auteur sous A157, A159 à A162 ; 14 lignes de `docs/02` passent à Fait ; `docs/03` §8.4 et §8.5 ; REN-38 retiré de M13 | section « M10 bis, corrections de validation (2026-12-13) : décisions appliquées » ; `npm run check-etat` |
| #179 | `fix/M10bis-tests-refs` | AOV lus au pixel (REN-21), MRT à 8 cibles sous chaque backend (RHI-15), références `scene-opengl-demo-shadows`, `scene-opengl-mixed`, `scene-opengl-lighting` dans `make demo-capture`, `ui-opengl-mixed` orpheline retirée (A162 points 4, 11, 29, 30) | 2 cas neufs, 190 assertions, OpenGL et Vulkan ; `make demo-capture` : 9 comparaisons vertes (Mesa 26.1.6) ; G1215 et G1245 fermés, G1246 en partie |
| #180 | `fix/M10bis-ci-docs-only` | CI : les contrôles requis Windows et macOS existent aussi sur une PR de documentation seule (job `docs-only-platforms`) | YAML valide ; preuve attendue sur #178 ; G1303 |

**États de `docs/02`** (preuves sur chaque ligne : fichier, symbole, test) :
- Passent à **Fait** : RHI-05 (copie de texture à texture), REN-35 (vues `cascades` et `clusters`), UI-07 (jetons de thème) ;
  UI-09 était déjà Fait avec limites, sa limite G222 est levée.
- Passent à **Fait, limite justifiée** (A162 points 10 et 11, accord de l'auteur) : REN-20 (restes G1080, G1081, G1116,
  G1117, G1030, G1031, G1034, G1140, G1283 à G1287) et REN-21 (MSAA G159, foules G1140).
- RHI-15 : « Fait (OpenGL) » → **« Fait (OpenGL et Vulkan) »** (cas de 8 cibles sous `FOR_EACH_BACKEND`).
- **Nouvelle ligne ANIM-07** (LOD des modèles animés, P2) : **Fait** (`fix/M10bis-anim-lod`).
- **Preuve à jour, état gardé** : REN-15, REN-16 et REN-43 (l'auteur teste après, A162 points 8, 9 et 14), RHI-14
  (Partiel : une référence par backend reste le critère, alors que `docs/03` §8.5 compare Vulkan à OpenGL ; `valley` sans
  référence, G1246 ; puis Fait, critère amendé : A164 point 4, section du 2026-12-14 plus haut), TEST-02 (Partiel : clang-tidy absent, formatage indicatif, G1190, G1260).
- Totaux (`site/scripts/etat.mjs`, avec les décisions de #178) : Fait 103, Partiel 21, Absent 33 à ce moment (puis **105 / 19 / 33** avec A163 et A164, section du dessus) sur 157 lignes suivies (175 identifiants, dont 18 archivés ou hors moteur) ;
  sans #178, les corrections seules donnaient Fait 90, Partiel 34, Absent 33.

**Tests** : `apps/demo/bin/tests/tests -ltc --no-skip | tail -1` donne **1712 cas** sur `dev` à `b782291c` (compté sur `f9695768`, qui a
le même code : `git diff --stat f9695768 b782291c -- src include tests apps shaders mk Makefile tools` est vide) ; 1675 sur `dev` à `67302f64`, avant #167 et #170. La suite
complète et ASan + UBSan sont laissés à la CI de chaque PR (résultats dans la colonne de droite).

**Vérifications de ce lot** : `make check` et `sh tools/check-repo.sh` OK ; aucun marqueur de conflit ;
`node site/scripts/etat.mjs --check` à jour ; site : `npm run build` (154 pages), `check-links` (17 684 liens), `check-anchors` (3 309 ancres), `check-extraits` OK.

**Nouvelle limite** : G1304 (`reappendBloomAndTonemap` retire le bloom et le tonemapping avant de les recréer ; même défaut
que celui corrigé par #177 pour la profondeur de champ et le flou de mouvement).

## M10 bis, corrections de validation (2026-12-13) : décisions appliquées (A157.7, A159 à A162)

Branche `fix/M10bis-decisions-doc` (depuis `fix/M10bis-dossiers`), 2026-12-13. Lot de documentation seulement :
application des réponses de l'auteur du 2026-12-13 (commit `fb59a6b2` dans `docs/QUESTIONS.md`), puis changements
d'état de `docs/02`, réécriture de `docs/03` §8.4 et §8.5 et retrait de REN-38 de M13. Aucun code, aucun
comportement ni aucune image ne change.

- `docs/02` : **13 lignes passent à Fait** (RHI-01, RHI-07, RHI-08, RHI-11, REN-41, UI-01, UI-02, TOOL-03, BLD-02, TEST-01, TEST-03, DOC-01, WEB-02 ; WEB-03 reste Partiel en attente de A163 ; critères amendés pour UI-01, TEST-01 et WEB-03 ; preuve de BLD-02 : runs `49146798009` de `ci.yml` et `49146798141` de `perf.yml` verts sur `dev`, commit `5912c756`), **RHI-09 et RHI-17** passent à « Fait (OpenGL et Vulkan) », **raisons écrites** sur les Partiel gardés (RHI-10, RHI-12, RHI-16, CORE-02, CORE-05, CORE-13, PLAT-02, GIT-01), critère de REPO-01 aligné sur `src/third_party/`, jalon d'UI-13 redécidé (après M10 bis, si une mesure le demande), TEST-02 reste Partiel (clang-tidy absent ; formatage contrôlé en CI par le job `format` de `fix/M10bis-ci`, PR #162, mais consultatif, G1260). Les lignes qui attendent un lot ou l'essai de l'auteur ne bougent pas (RHI-05, RHI-15, REN-15, REN-16, REN-20, REN-21, REN-35, REN-43, UI-07, UI-09).
- `docs/03` : §8.4 réécrit (empreintes figées dans des tests sur chaque plateforme de la CI, plus `make check-determinism` ; G1247 fermé) ; §8.5 réécrit (références OpenGL versionnées, Vulkan comparé à OpenGL par la parité ; G1248 (a) traité ; comparaison à `scene-opengl-demo` et parité Vulkan (`make demo-vulkan-check`) : étapes bloquantes du job `linux` depuis `fix/M10bis-ci`, PR #162, ce job étant sauté pour un changement de documentation seule) ; §8.4 précise que `tests/sim/simulation_thread_tests.cpp` compare à une référence recalculée sur la même plateforme, sans empreinte figée.
- `docs/05` : REN-38 retiré de M13 (fait en M10 bis L9, A139 Q2) ; même correction dans la table de rattachement de `docs/GAPS.md`.
- `docs/GAPS.md` : G1247 fermé, G1244 en partie (reste A163 pour WEB-03) ; G1248 (a) et G165 mis à jour ; ligne REN-38 marquée Traité.
- Totaux de `docs/02` : **Fait 84 → 97, Partiel 39 → 26, Absent 33** (WEB-03 reste Partiel en attente de A163, revue de #178) (156 lignes suivies) ; `site/src/data/etat.json` régénéré.
- Revue de la PR #178 (2026-12-14) : résultats vérifiés ajoutés aux lignes Fait qui n'en citaient pas (RHI-07, RHI-08, RHI-09, RHI-11, RHI-17, REN-41, UI-01 : tests ciblés sur `f9695768`, OpenGL et Vulkan, validation à 0 ; TOOL-03 : `make demo-capture` vert, 9 comparaisons ; DOC-01 : README de chaque dossier de `src/`, `make check`, `check-repo`, build et liens du site) ; TEST-02 dit que le contrôle du formatage existe mais est consultatif (G1260) ; `docs/03` §8.4 et TEST-03 disent que `tests/sim/simulation_thread_tests.cpp` compare à une référence recalculée sur la même plateforme ; WEB-03 décrit le filtre de chemins de `site.yml` (question A163).

## M10 bis lot L19 : passe de confirmation de `docs/04` (A139 Q24 ; G1245 à G1251, A162)

Branche `docs/M10bis-L19-confirmation` (depuis `milestone/M10bis`), 2026-12-13. Linux x64 (Pop!_OS 24.04), g++ 13.3,
Intel Arc (Mesa 26.1.6, Vulkan 1.4, OpenGL 4.6), `vulkan-validationlayers` 1.3.275. Passe courte de `docs/04`
(« Confirmation de la couverture ») : relire chaque ligne de `docs/02` contre le code, relancer tests et démo, chercher les
marqueurs, vérifier `docs/03` §8. La relecture et la suite complète ont été faites sur `a4827dd8` (avant la fusion de L20,
PR #156) ; les lignes touchées par L20 ont été revues sur `d9454cc6` et ses 9 cas relancés. Lot de documentation : trois
commentaires de code corrigés, aucun changement de comportement ni d'image. **Aucun état de `docs/02` ne change** :
les propositions sont dans A162. Identifiants de `docs/02` : aucun ne change d'état ; preuves corrigées (liste ci-dessous).

### Résumé en dix lignes (étape 5 de `docs/04`)

1. Livré et prouvé : 84 lignes Fait de `docs/02` sur 156 suivies (39 Partiel, 33 Absent) ; chacune a retrouvé son fichier, son symbole et son test : **aucune rétrogradation**.
2. Tests : suite doctest complète **1631 / 1631 cas, 2 932 866 assertions, 0 échec** (8 ignorés voulus) sur `a4827dd8` ; après L20 : 1640 cas, les 9 de L20 relancés **9 / 9** (1 084 assertions).
3. Démo debug, OpenGL et Vulkan, six scènes (défaut, `lighting`, `mixed`, `valley`, `valley-dusk`, `anim`) et 17 cas de `demo_parity --full` : **0 message de validation Vulkan, 0 erreur `GL_KHR_debug`**.
4. `make check` : **6 / 6** (couches 0 violation sur 422 fichiers, isolation 0 sur 388, 188 en-têtes autonomes, déterminisme, jeu sans état) ; `docs/03` §8.1 à §8.3 automatiques et conformes.
5. ASan + UBSan **laissés à la CI** (un arbre propre est nécessaire, `make fclean` exclu ici) : verts, avec TSan, Windows MinGW et macOS arm64, au run `49086158958` de la PR #156.
6. Pas à la lettre : §8.4 (empreintes figées dans les tests au lieu d'une référence versionnée, G1247) et §8.5 (références OpenGL seulement ; en CI, six comparaisons de `make demo-capture` bloquantes mais `scene-opengl-demo` non bloquante, parité Vulkan hors CI, G1248).
7. Images : 6 / 6 références de `make demo-capture` dans la tolérance ; `ui-opengl-mixed` orpheline et périmée (15 %, G1245) ; aucune référence pour `lighting` et `valley` (G1246).
8. Preuves périmées corrigées dans 23 lignes de `docs/02` ; 7 lignes de GAPS de M0 rafraîchies ; 0 `TODO` / `FIXME` / `stub` ; 1 marqueur hors GAPS (G1249).
9. Pas livré, par vrai manque : Metal (M9), REN-35 (vues cascades et clusters), UI-13 (cache par couche), ASSET-05 (modèles), RHI-19, PLAT-03 et PLAT-05 (IME), clang-tidy en CI.
10. Pas tranché : 30 changements d'état ou de critère proposés (A162), dont RHI-01, RHI-05, RHI-07 à passer à Fait et REN-15, REN-16, REN-20 à valider : la checklist garde ses états jusqu'à la réponse de l'auteur.

| Fonction | État | Preuve |
| --- | --- | --- |
| Étape 1 : tests et démo relancés | Fait | Sur `a4827dd8` (`= origin/milestone/M10bis` avant L20) : `flock … make -j14 all-debug` (0 avertissement, `-Werror`), `make -j14 demo-test TEST_ARGS=--no-run=true` (0 avertissement), `nice -n 10 apps/demo/bin/tests/tests` sans filtre : **1631 / 1631 cas, 2 932 866 / 2 932 866 assertions**, 8 ignorés voulus (`doctest::skip` : mesure de coût et images du journal), `[doctest] Status: SUCCESS!` (78 min, machine chargée). `make cui-test` : `cargo test` 18 + 42, 18 cas d'erreurs `.cui` ; `python3 -m unittest discover -s tests/tools` : 66 tests OK. Sur `d9454cc6` (après L20) : binaire de tests reconstruit sous verrou (0 avertissement, 3 min 52 s), `-ltc` : **1640 cas** ; `-tc="M10bis-L20*"` : **9 / 9 cas, 1 084 assertions** (2 min 28 s). Après les commentaires du lot : `make -j14 all-debug` 0 avertissement |
| Couches de validation sur la démo | Fait | `apps/demo/bin/debug/main --api vulkan\|opengl --headless [--scene s] --capture …` pour défaut, `lighting`, `mixed`, `valley`, `valley-dusk`, `anim` : sous Vulkan, « Vulkan validation: 0 error/warning message(s) » à chaque fois ; sous OpenGL (contexte de debug), 0 erreur (un message informatif de performance `glBufferSubData` dans `lighting`) ; 0 `[WARNING]`, 0 `[ERROR]`. `python3 tools/demo_parity.py --full` (= `make demo-vulkan-check FULL=1`) : 17 cas, validation silencieuse, `scene.png` 0 pixel au-delà de 8/255, `ui.png` dans les budgets (6,6 % pour `hud`). Parité OpenGL / Vulkan des six scènes : 0 à 3 pixels |
| Images de référence | Fait en partie (G1245, G1246, G1248) | `make demo-capture` : les 6 comparaisons de la cible passent (`post-hdr`, `post-bloom`, `post-full`, `mixed-post-full` à 0 pixel ; `mixed-shadow-dithered` 852 pixels, 0,09 % ; `ui-opengl-controls-focus` 0). À la main : `scene-opengl-demo` 860 pixels (0,09 %, G162), `scene-opengl-demo-shadows` 921, `scene-opengl-mixed` 2 197 : dans la tolérance ; `ui-opengl-mixed` **15,06 %** : orpheline et périmée (G1245) |
| Étape 2 : preuves des lignes Fait | Fait | 174 identifiants relus, dont les 156 suivis (rapports par section, fichiers, symboles et `TEST_CASE` cherchés un à un). Aucune ligne Fait sans preuve. Corrigées dans `docs/02` (preuve seulement, état inchangé) : **CORE-01** (`include/orosmo/core/log.hpp`, `tests/core/log_tests.cpp`, 8 cas ; l'ancien `Logger.h` cité par « M1 »), **CORE-04** (`make core-demo` retirée en M4), **RHI-02** (`parity_tests.cpp` et `scene-opengl-seed1` supprimés), **RHI-03** (125 cas = compte de M4), **RHI-09**, **RHI-15**, **RHI-17**, **RHI-18** (cas déplacés de `opengl_device_tests.cpp` vers `rhi_device_tests.cpp`, `FOR_EACH_BACKEND` ; `rayQuery` depuis EXT-03), **RHI-14** (7 et 17 configurations de `demo_parity.py`, plus « 15 captures, une seule scène »), **REN-15** (A154 accepté le 2026-12-12 ; `ssr.hpp`, `gi_feature.hpp`), **REN-19** (« bilinéaire seulement » contredisait FSR1 et TAAU ; `antialiasing.hpp`), **REN-20** (étiquette L2, L4, L4b, L13), **REN-31** (cas « LOD cross-fade… » dans `instancing_tests.cpp`), **REN-37** (renvoi G159), **REN-41** (manque G1102 de `TransparentFeature`, vérifié après L20), **R2D-06** (fichiers et symboles), **ASSET-04** (exécutable `orosmo-assets` existe), **ASSET-05** (démo branchée), **ANIM-03** (`Curve<T>`, `PropertyAnimation`), **SIM-01** (G300 à G307), **UI-13** (6 cas ; report M6 puis M10), **WEB-01** (153 pages, 17 492 liens), **WEB-02** (`site/src/pages/index.astro`, `histoire.astro`). `docs/STATUS.md` : note sur les sections historiques, nom de suite `apps/demo`, ligne M10 |
| Étape 3 : marqueurs | Fait | `grep -rEn 'TODO\|FIXME\|XXX\|HACK'` dans `include`, `src`, `shaders`, `tools`, `apps` : 0 ; `stub`, `not implemented` : 0 ; « non implémenté » : 2, descriptifs de RHI-18 (`capabilities.hpp`, `vk_device.cpp`). « pas encore » : marqueurs de fonction tous dans GAPS sauf `apps/demo/src/UI/performance_stats.hpp` (mémoire GPU jamais affichée : G1249). Commentaires périmés corrigés (commentaires seuls) : `performance_stats.hpp` (le RHI expose `memoryStats()` depuis L15), `tools/ci-perf-reports.sh` (G1213 fermé en L18), `include/orosmo/renderer/lod.hpp` (imposteurs : limite justifiée G167, REN-46) |
| Étape 4 : `docs/03` §8 | Fait en partie (G1247, G1248) | `flock … make check` : `check-repo` OK, `check_layers` 422 fichiers 0 violation, `check_api_isolation` 388 fichiers 0 infraction, `check_headers` 188 en-têtes 0 non autonome, `check_deterministic_math` OK, `check_game_static` OK ; mêmes scripts en CI. §8.4 : tenu par des empreintes figées dans les tests (`valley_layout_tests.cpp`, `agent_simulation_tests.cpp`, `lightmap_*_tests.cpp`) lancés sous Linux, Windows et macOS (`simulation_thread_tests.cpp` : référence mono-thread recalculée sur la même plateforme, sans empreinte figée), et `check-determinism` ; pas de référence versionnée lue par un script (G1247). §8.5 : références OpenGL seulement, Vulkan par parité, six comparaisons de `make demo-capture` bloquantes dans le job `linux` mais comparaison séparée de `scene-opengl-demo` en `continue-on-error`, `demo-vulkan-check` hors CI (G143, G1248). Reformulations proposées : A162 points 27 et 28. *(État au 2026-12-13, passe L19, avant `fix/M10bis-ci` : depuis #162, ces deux étapes sont bloquantes dans le job `linux` et §8.4, §8.5 sont reformulés, voir « Corrections après validation » plus haut et G1248.)* |
| GAPS | Fait | 7 lignes des tableaux P0 et P1, restées à M0, rafraîchies avec la convention de L16 (« En partie traité » ou « Traité (vérifié en M10 bis L19) », puis « Avant : ») : TOOL-03 (`SavePng` disparu, reste G31), BLD-01 (`builtin-baseline` posé, CMake, CI Windows et macOS), BLD-02 (la CI tourne et passe sur GitHub), TEST-02 (sanitizers en CI ; restent clang-tidy et formatage), TEST-03 (empreintes sur trois systèmes ; MSVC : G280), DOC-01 (Traité), CORE-05 (Vulkan réel, reste G54). Nouveaux : G1245 à G1251 |
| Question A162 | Fait | 30 points : changements d'état (RHI-01, RHI-05, RHI-07, RHI-08, RHI-11 ; étendue « OpenGL et Vulkan » de RHI-09, RHI-15, RHI-17 ; REN-15, REN-16, REN-20, REN-21, REN-41 ; UI-01, UI-02, UI-09 ; TOOL-03, DOC-01, TEST-01, TEST-03), raisons à écrire sur les Partiel nus, critères à amender (UI-01, TEST-01, REPO-01), ligne neuve pour G1216, REN-38 à retirer de M13 dans `docs/05`, `docs/03` §8.4 et §8.5 (règle 7), références d'images. Rien n'est appliqué |
| Site | Fait | Journal `site/src/content/journal/m10bis/l19-confirmation.mdx` (pas d'image : lot de documentation) ; `index.mdx` (ligne L19, L20 fusionné, compte des lots) ; page L20 `etat: fusionné` ; `projet/etat.md` (une phrase sur la passe ; totaux inchangés). Dans `site/` : `npm run build` **153 pages** sans avertissement ; `check-links` **17 492** liens internes, aucun cassé ; `check-anchors` **3 271**, aucun cassé ; `check-etat` à jour (84 / 39 / 33) ; `check-extraits` 14 blocs, 99 lignes, 62 noms |

Totaux de `docs/02` : **Fait 84, Partiel 39, Absent 33** sur 156 lignes suivies (inchangés ; A162 propose des changements).

## M10 bis lot L18 : emballage de la démo, suites d'A153 et A158 (A139 Q22 ; G1235 à G1244, A161)

Branche `feat/M10bis-L18-emballage-demo` (depuis `docs/M10bis-L17-documentation`), 2026-12-13. Linux x64 (Pop!_OS 24.04),
g++ 13.3, Mesa 26.1.6, Intel Arc ; Mesa 25.2.8 de la CI (llvmpipe, lavapipe). Choix et propositions : A161.

| Fonction | État | Preuve |
| --- | --- | --- |
| Démo à télécharger (A139 Q22) | Fait (Linux x64) ; Windows x64 construite par la CI, jamais lancée (G1236) ; pas de macOS (G1235) | `make demo-package` (cible du `Makefile` racine) : démo release construite comme un projet d'utilisateur, contre le paquet du moteur (`dist/orosmo-pkg-linux-x64.zip` : bibliothèques tierces statiques de `deps/`), `-static-libstdc++ -static-libgcc` ; archive `dist/orosmo-demo-linux-x64.tar.gz` : **13 935 100 octets** (33 Mo décompressée) : `Orosmo`, `res/` (shaders, police, thèmes), `assets/verre.asset`, `README.md` (modèle `apps/demo/package/README.md` : lancer, `--api`, `--ui`, `--scene`, touches, pilotes), `LICENSE`, `THIRD_PARTY_NOTICES.md`, `licenses/`. 42 s avec le paquet déjà construit. `ldd` : `libc.so.6` et `libm.so.6` seulement (contrôle bloquant dans la cible) ; `objdump -T` : `GLIBC_2.38` au plus (G1237). Archive décompressée dans un dossier vide du scratchpad, lancée depuis un autre dossier : `--headless --capture` scène par défaut et `--scene lighting`, OpenGL et Vulkan (`--strict-backend`) : code 0, captures écrites ; `scene.png` OpenGL et Vulkan identiques (0/255) ; scène `lighting` du programme emballé identique à celle de la démo debug (0/255). Avec l'environnement Mesa 25.2.8 de la CI : Vulkan sur lavapipe 25.2.8 (pilote `104865800`) et OpenGL sur llvmpipe (celui du système, Mesa 26.1.6 : l'environnement ne remplace que l'ICD Vulkan), mêmes quatre lancements : code 0, captures écrites, verre visible. CI : `build-engine.yml` construit `orosmo-demo-linux-x64.tar.gz` et `orosmo-demo-windows-x64.zip` (artefacts `demo-*`, comptés par le job `reuse`), job `fresh-demo-linux` (archive décompressée et lancée dans un `ubuntu:24.04` neuf sous Xvfb, OpenGL bloquant, Vulkan non bloquant, G1239) dont dépend la release ; jamais exécuté sur GitHub (YAML relu par `python3 -c 'import yaml'`) |
| Nom de la démo dans un clone (A158 point 3a, G1213, G1219) | Fait | `Makefile` racine : `DEMO_NAME := Orosmo`, `DEMO_ARGS` passe `PROJECT_NAME=$(DEMO_NAME) SIMPLE_GAME=` ; `apps/demo/config.mk` reste le modèle. Clone local propre du lot (sans `config.local.mk`), `make -j14 all-release` (164 s, code 0) écrit **`apps/demo/bin/release/Orosmo`** (et `assets/`, `res/` à côté), sans le message « preload: … --check-preload failed » ; le programme lancé sans fenêtre (`--scene lighting`) : code 0, capture écrite ; `lighting_costs.default_binary()` du clone donne ce chemin. `tools/lighting_costs.py` et `tools/perf_compare.py` prennent `apps/demo/bin/release/Orosmo` (test `test_default_binary_is_the_name_the_root_makefile_gives_the_demo`) ; `python3 -m unittest discover -s tests/tools` : 65 tests verts |
| `orosmo build` et un nom resté au modèle (A158 point 3b) | Fait | `tools/engine-init-rs/src/main.rs` : `ensure_project_name` (appelée par `cmd_build` et `cmd_run`), `choose_game_name`, `apply_project_name` (fonction `render` d'`orosmo init` : `{{PROJECT_NAME}}`, `{{PROJECT_NAME_LOWER}}`) ; invite sur stderr si stdin est un terminal, `--name <nom>` sinon, erreur claire hors terminal ; démo du dépôt refusée (son nom vient du `Makefile` racine). `cargo test -p orosmo --release` : **42 verts** (nouveau : `build_asks_the_game_name_when_config_mk_keeps_the_template`) ; Essai à la main (projet `orosmo init --simple` remis au modèle, outil du paquet) : hors terminal, erreur claire et code 1 ; `--name Essai` : `PROJECT_NAME ?= Essai`, `PACKAGE ?= essai`, construit ; invite dans un pseudo-terminal (`script`) : nom pris, `config.mk` réécrit. `make e2e-init` : vert avec `E2E_RELOAD_MAX=10` (166 s) ; avec la limite par défaut de 5 s, l'étape `e2e_simple_reload` dépasse (6,35 s, trois essais, construction de la bibliothèque de jeu 4,9 s ; sans lien avec le lot, qui ne touche ni au moteur ni au modèle ; la CI passe `E2E_RELOAD_MAX=60`). Limites : G1240 |
| Verre dans la démo (A153 point 6) | Fait | `apps/demo/assets/verre.object.json` (sphère, transmission 1, ior 1,5, volume teinté), posé sur un socle par `LightingScene::start` (`apps/demo/src/Scene/lighting_scene.cpp`), hors de la cuisson ; `Game::setLearnPreload(false)` pour la démo. Captures 1280 × 720 de la démo debug : Vulkan et OpenGL à 3/255 au plus (14 pixels) ; validation Vulkan : **0 message**. Tests `M10-L9 lighting scene*` (passes `transmission.copy` et `transmission` en plus) : 2 / 2, 1032 assertions, sur Intel Arc et sous Mesa 25.2.8. Aucune image de référence à refaire : la scène `lighting` n'a pas de référence dans `docs/BASELINE/` et `make demo-capture` ne la capture pas. Images du journal : `site/src/assets/journal/m10bis/l18-verre-avant.webp`, `l18-verre-apres.webp`. Limites : G1241, G1242 |
| Site publié (A158 point 4) | Fait | `docs/DEPLOIEMENT_SITE.md` réécrit (Cloudflare Pages suit `main` ; `site.yml` ne vérifie que les PR) ; WEB-04 « Publication à chaque fusion dans `main` » Fait (`curl -sI https://orosmo.gasshog.fr/` → `HTTP/2 200`, `server: cloudflare`, `/docs/` → 200, 2026-12-13) ; G203, G204, G1214 fermés ; A74 marquée remplacée ; WEB-03 reste Partiel (pas de registre, A161 point 5). Aucun réglage de Cloudflare ni de GitHub touché |
| Documentation | Fait | `README.md` (« Essayer la démo »), pages `demarrer/demo.md` (« Télécharger la démo »), `installation.astro`, `reference/commande-orosmo.md` (`--name`), `reference/options-demo.md`, `guides/noyau/rapport-de-performance.md`, `guides/rendu-3d/eclairage-avance.md` ; journal `site/src/content/journal/m10bis/l18-emballage-demo.mdx` ; brouillon `docs/releases/M10bis.md` |
| Contrôles | Fait | `make check` : OK. Site (`cd site`) : `npx astro build` construit **150 pages** sans avertissement ; `check-links` **16 982** liens internes, aucun cassé ; `check-anchors` **3 250**, aucun cassé ; `check-etat` à jour (84 / 39 / 33) ; `check-extraits` 14 blocs, 99 lignes, 62 noms |

Totaux de `docs/02` : **Fait 84, Partiel 39, Absent 33** (avant le lot : 83 / 40 / 33 ; WEB-04 passe à Fait).

## M10 bis lot L17 : revue de la documentation, schémas SVG, démarrage rapide, limites justifiées (A139 Q17, Q19, Q20, Q23, Q25 ; G1210 à G1219, A158)

Branche `docs/M10bis-L17-documentation` (depuis `milestone/M10bis` à `5efab4fe`), 2026-12-12. Linux x64 (Pop!_OS 24.04),
g++ 13.3, Mesa 26.1.6, Intel Arc. Lot de documentation : aucun changement de code, de comportement ni d'image. Choix et
propositions : A158.

| Fonction | État | Preuve |
| --- | --- | --- |
| Limites justifiées (A139 Q17, Q20) | Fait | `docs/02` : définition de « limite justifiée » dans « États » (compte comme Fait, raison et renvoi GAPS sur la ligne) ; **REN-09** (ombres d'horizon, G953), **REN-19** (pas de MSAA, TAA et SMAA couvrent l'anticrénelage, G159), **REN-31** (imposteurs, G167), **REN-36** (écritures non latines, G106 ; preuves mises à jour : `TextRenderer::setDrawListSink`, `tests/ui/text_tests.cpp`, `tests/ui/ui_render_tests.cpp`, l'ancien `tests/renderer/parity_tests.cpp` n'existant plus) passent à « Fait, limite justifiée » ; **REN-37** passe aussi à « Fait, limite justifiée » (A2C, et `kTransmission` hors `PbrMaterial`, G171, G1217, A158 point 2). Chaque partie écartée a sa ligne P3 Absent pour plus tard (A158 point 1) : REN-44 (ombres d'horizon), REN-45 (MSAA et A2C), REN-46 (imposteurs), REN-47 (écritures non latines), REN-48 (transmission hors PBR) ; totaux 83 Fait, 40 Partiel, 33 Absent sur 156 lignes. Notes dans G106, G159, G167, G171, G953. Page « État du moteur » : section « Limites justifiées » ; guides `anticrenelage.md`, `lod.md`, `transparence.md` |
| Critères amendés (A139 Q19) | Fait | **REN-11** : définitions de préprocesseur acceptées à la place des constantes de spécialisation (G196) ; **REN-22** : atmosphère retirée du critère (G168), REN-22 passe à Fait ; A56 marquée résolue |
| Totaux de `docs/02` | Fait | `npm --prefix site run -s etat` : **Fait 83, Partiel 40, Absent 33** sur 156 lignes suivies (avant : 76 / 47 / 28, 151 lignes ; REN-37 passe à Fait et REN-44 à REN-48 sont ajoutées, A158 points 1 et 2) ; `site/src/data/etat.json`, tableau par section de `projet/etat.md` (D : 48 lignes, 30 / 6 / 12) |
| `CLAUDE.md` (A139 Q25) | Fait | Ligne de `make demo-test` seule : « 413 cas » devient « tous les cas (1631 le 2026-12-12 ; compte : `apps/demo/bin/tests/tests -ltc \| tail -1`) » ; `make -j14 demo-test TEST_ARGS="-ltc"` liste **1631** cas. Rien d'autre ne change dans le fichier |
| Schémas SVG (A139 Q23) | Fait | `site/src/assets/schemas/couches.svg`, `image.svg`, `cuisson.svg`, `rhi.svg`, faits à la main (pas de Mermaid), couleurs et polices de la charte Argile, thèmes clair et sombre (`site/src/components/doc/Schema.astro`, règles dans `site/CHARTE.md`) ; placés dans `interne/couches`, `interne/renderer`, `interne/rhi`, `guides/rendu-3d/eclairage-precalcule` (passées en `.mdx` par `git mv` seul), liés depuis `docs/03` §1, `docs/RHI.md`, `src/renderer/README.md`. Noms de passes de `image.svg` relevés par `--perf-report` de la démo release (Vulkan) et dans le code. Vérifiés à l'œil en clair et en sombre (Chrome sans fenêtre). Limites : G1210 |
| Démarrage rapide | Fait (Linux seulement, G1211) | `site/src/content/docs/demarrer/demarrage-rapide.mdx`, chaque commande lancée dans un dossier vide du scratchpad (script `verifier-guide.sh`) : 27 paquets apt présents (`apt-cache policy`, rien d'installé ; `git` ajouté à la revue de #154 et vérifié de même) ; `git ls-remote` de l'adresse GitHub : code 0 ; clone ; `sh tools/vcpkg-bootstrap.sh` (4 s) ; `vcpkg install` (12 s, cache) ; `make -j14 all-debug` (267 s, code 0) ; démo sans fenêtre OpenGL (`scene.png`, `ui.png`) et Vulkan strict (**validation : 0 message**) ; `make -j14 engine-tool` (182 s) ; `orosmo install --package dist/orosmo-pkg-linux-x64.zip` (« Engine 0.9.0 installed ») ; `orosmo doctor` (**10 ok, 0 warning, 0 error**) ; `orosmo init monjeu --simple` ; `orosmo build` (8,2 s) ; `orosmo run` sans fenêtre ; scène `hello` de la page compilée (7,0 s) et lancée en OpenGL et Vulkan (validation : 0 message), capture `site/src/assets/captures/demarrage-hello.webp` (WebP sans perte, 2,5 Ko). Liens depuis l'accueil de la documentation et `premier-projet` |
| Revue des pages contre le code | Fait en partie (G1218) | Vérifié par programme : 58 options de `--help` de la démo, options de l'API simple, sous-commandes `orosmo`, cibles `make`, en-têtes, symboles `X::y`. Corrigé : `AnimScene::buildModels` (n'existe plus, guide glTF) ; « Manque » de REN-20 (instances avec mouvement depuis L10) et REN-21 (rugosité, métal, émission écrits par `mesh_pbr.frag` et `mesh.frag`, G1215) ; LOD animé annoncé « avec M8 » (G1216) ; binaire release de la démo nommé `{{PROJECT_NAME}}` dans un clone propre (rapport de performance, options de la démo, `docs/PERF_OPENGL_VS_VULKAN.md` ; G1213, G1219) ; déploiement du site par Cloudflare Pages (page d'état, note dans `docs/DEPLOIEMENT_SITE.md` ; G1214) ; la page d'état ne parle plus de lots à venir déjà faits |
| Journal | Fait | `site/src/content/journal/m10bis/l17-documentation.mdx` (deux schémas) ; `m10bis/index.mdx` : ligne L17 « en relecture », L15 « (PR #153, fusionné) » dans le tableau et la liste, page L15 `etat: fusionné`, dix-sept lots fusionnés |
| Contrôles | Fait | `make check` : OK (couches 0 violation, isolation 0, en-têtes 0). Dans `site/` : `npm run -s build` construit **149 pages** ; `check-links` **16 809** liens internes, aucun cassé ; `check-anchors` **3 239**, aucun cassé ; `check-etat` à jour (83 / 40 / 33) ; `check-extraits` 14 blocs, 99 lignes, 62 noms vérifiés |

Totaux de `docs/02` : **Fait 83, Partiel 40, Absent 33** sur 156 lignes (avant le lot : 76 / 47 / 28 sur 151).

## M10 bis lot L21 : CI, job clang et rapports de performance (G1230 à G1234, A160)

Branche `feat/M10bis-L21-ci-clang-perf` (depuis `milestone/M10bis` à `5efab4fe`), 2026-12-12. Linux x64, g++ 13.3, Mesa 25.2.8
de la CI (llvmpipe, lavapipe) pour les rapports. Décisions de l'auteur du 2026-12-12 : A156 point 1, A157 point 9 ; choix de
mise en place en A160 (à confirmer). Aucun job existant ne change ; rien n'est poussé ni exécuté sur GitHub depuis le lot.
Identifiants de `docs/02` : aucun ne change d'état.

| Fonction | État | Preuve |
| --- | --- | --- |
| Job `linux-clang` (clang 19, `-Werror`) | Partiel (jamais exécuté : G1230) | `.github/workflows/ci.yml`, job `linux-clang` (« Linux x64 clang 19 (build, tests build) ») : clang 19 d'apt.llvm.org (clé vérifiée contre l'empreinte épinglée `6084F3CF…AF4F7421`, vue ici en téléchargeant la clé : une seule clé, même empreinte), `make all-debug` puis `make demo-test TEST_ARGS=--no-run=true` avec `CXX=clang++-19 CC=clang-19`, ccache `ccache-linux-clang` par liens en tête du PATH ; `if: github.event_name != 'pull_request'` (push `dev`, manuel) plus `skip` et docs seules, `continue-on-error: true`, absent de `linux-ok` et des rulesets. Vérifié : `yaml.safe_load`, `bash -n` de chaque bloc `run`, chaque `steps.<id>` cité existe (`actionlint` absent ici). clang 19 non installé ici (pas de droits d'administrateur) |
| Rapports de performance en CI | Fait en local, jamais exécuté sur GitHub (G1231) | `.github/workflows/perf.yml` (push `dev` et `main`, manuel ; `paths-ignore` du site et du Markdown) : `make all-release`, `tools/ci-perf-reports.sh perf-reports` sous `xvfb-run` et `LIBGL_ALWAYS_SOFTWARE=1`, résumé dans `$GITHUB_STEP_SUMMARY`, artefact `perf-reports-linux-x64-mesa` (90 jours), ccache `ccache-linux-x64-perf` (repli sur `ccache-linux-x64-tests`). Local, même script, Mesa 25.2.8, `LP_NUM_THREADS=4`, `make all-release` d'un arbre sans `config.local.mk` (binaire `apps/demo/bin/release/{{PROJECT_NAME}}`, G1233) : **12 / 12 rapports** (six configurations × OpenGL et Vulkan, 1280 × 720, 120 images, 24 pour `lighting`) en 3 min 13 s, pilotes lus dans les rapports « 4.5 (Core Profile) Mesa 25.2.8 » et « Vulkan 1.4.318 (driver 104865800) » (25.2.8), `summary.md` écrit ; API inconnue : code 1, les autres mesurées ; scène inconnue : code 2 ; binaire absent : message et code 1 |
| Résumé : configurations nommées | Fait | `tools/perf_report.py` `labels` : « default (ui=hud) » et « default (ui=off) » au lieu de deux « default » ; cas `test_configurations_of_one_scene_are_named_by_their_differing_options` ; `python3 -m unittest tests/tools/test_perf_report.py` 6 tests OK |
| Documentation | Fait | `docs/PERF_BUDGETS.md` « Rapports de la CI » (où trouver l'artefact, lecture, commande locale) ; site : page interne de la CI et journal `site/src/content/journal/m10bis/l21-ci-clang-perf.mdx` ; GAPS G1190 complété, G1230 à G1234 ; A160 |
| Tests et contrôles | Fait | `make check` vert (dépôt, 0 violation de couche, 0 infraction d'isolation, 188 en-têtes autonomes, maths déterministes, jeu sans état) ; `python3 -m unittest discover -s tests/tools` 69 / 69 ; `make -j14 all-release` sans avertissement (`-Werror`) ; aucun code C++ changé |

## M10 bis lot L20 : réponses de l'auteur sur l'API (verre et lightmapper de l'API simple, pic de la mémoire, receveur de transparents ; G1220 à G1229, A159)

Branche `feat/M10bis-L20-reponses-api` (depuis `milestone/M10bis` à `5efab4fe`), 2026-12-12. Linux x64, g++ 13.3, Intel Arc
(Mesa 26.1.6) et Mesa 25.2.8 de la CI (llvmpipe, lavapipe). Applique les réponses du 2026-12-12 : A153 points 4 et 5, A155
point 6, A156 point 2, A157 point 1 ; noms et détails choisis ici, à confirmer (A159). Identifiants de `docs/02` : aucun ne
change d'état (REN-12, REN-16 et REN-40 complétés).

| Fonction | État | Preuve |
| --- | --- | --- |
| Receveur de transparents (A153 point 4) | Fait | `include/orosmo/renderer/render_feature.hpp` `RenderFeature::receivesTransparents()` (faux par défaut), `receiveTransparent(SceneRenderer &, Mesh &, BlendMode)` (défaut : `kUnsupported`) ; `TransparentFeature` l'implémente par `submit` ; `SceneRenderer::drawMesh` sans `dynamic_cast` ni `#include` de `transparent_feature.hpp`. Cas « M10bis-L20 transparent receiver: the first feature that receives transparents gets the PBR blended meshes… » (OpenGL et Vulkan : un plugin du test reçoit le maillage à la place de `TransparentFeature` quand il est enregistré avant ; dépôt par l'interface = `submit` direct, mêmes octets) ; « M10bis-L9 PBR blended materials go through the weighted blended OIT… » inchangé (écart 0/255) |
| Verre de l'API simple (A153 point 5) | Fait | `include/orosmo/app/simple.hpp` `Entity::setTransmission(factor, ior = 1.5f)`, `Entity::setVolume(thickness, attenuationColor = {1, 1, 1}, attenuationDistance = 0)`, `Entity::setTransmissionTexture(path)` et les mêmes sur `Scene` ; `src/app/simple.cpp` `Scene::applyGlass` ; `anim::AnimatedModel::setMaterial` / `addTexture` ; `assets::RenderModel::setMaterial` ; `Game::followShownMaterial` (`simple_compute.cpp`). Cas « M10bis-L20 Entity::setTransmission, setVolume and setTransmissionTexture… » (OpenGL et Vulkan, Intel Arc et Mesa 25.2.8) : sphère réglée par l'API = fichier d'objet (écart 0/255, verre clair et teinté), masque blanc = sans masque (0), masque noir = opaque (écart au verre 247), masque retiré (0), modèle glTF = son fichier d'objet de verre (0), refus comptés au journal (autre scène, NaN, fichier absent) ; images du journal : cas « M10bis-L20 pictures of the glass of the simple API… » (`OROSMO_TEST_DUMP`) |
| `Game::setLightmapper` (A155 point 6) | Fait | `enum class oro::Lightmapper { Cpu, Gpu, Auto }`, `Game::setLightmapper`, `Game::lightmapper()` ; `enableBakedLighting` garde le choix. Cas « M10bis-L20 Game::setLightmapper (A155 point 6)… » (sans GPU) |
| Lecteurs gardés (A156 point 2) | Fait | `SceneRenderSystem::emissiveLightBudget`, `Application::simulationPaused` : cas « M10bis-L20 readers of two settings (A156 point 2)… » ; rien n'est retiré |
| Pic du total de la mémoire (A157 point 1) | Fait (Vulkan, OpenGL ; Metal par MoltenVK, natif absent : G1226) | `include/orosmo/rhi/device.hpp` `MemoryStats::peakTotalBytes` ; `src/rhi/memory_ledger.hpp` (`total_`, `totalPeak_`, suivis dans `add` / `remove`) ; `src/renderer/perf_report.cpp` (`memory.peakTotalBytes` après `allocations`, `version` 1) ; `tools/perf_report.py` (colonne « Pic (Mio) », « — » pour un rapport sans la clé). Cas « M10bis-L20 peak of the total: the highest total reached, not the sum of the category peaks… » (OpenGL : pic 69 632 o, somme des pics 86 016 o ; Vulkan 69 648 / 86 096 o sur Intel Arc), « M10bis-L20 perf report JSON: the peak of the total memory is written after the total, the format version stays 1 » ; `tests/tools/test_perf_report.py` `test_peak_of_the_total_is_shown_and_older_reports_show_a_dash` |
| Tests et contrôles | Fait | construction `make -j14 demo-test TEST_ARGS=--no-run=true` sans avertissement (`-Werror`) ; Intel Arc : `-tc="M10bis-L20*"` **7 / 7 cas, 662 assertions** ; images du journal 1 / 1 cas (82 assertions) ; voisins `-tc="M10bis-L9*,M10bis-L15*,M10bis-L14 lightmapper*,M10-L7c7*,M10bis-L5*,M10bis-L8*,API-*lightmap*,*enableBakedLighting*"` **50 / 50 cas, 4 919 assertions** ; suites `renderer/oit*,renderer/transmission*,renderer/transparency*,assets/pbr*,rhi/backend/memory*` **31 / 31 cas, 6 502 assertions**. **Mesa 25.2.8** : `-tc="M10bis-L20*,M10bis-L9 PBR blended*"` **8 / 8 cas, 776 assertions** (le plus long 47 s, le verre de l'API). Chaque commit de code vérifié seul (`g++ -fsyntax-only` des fichiers touchés, drapeaux du moteur) ; `make check` vert ; `python3 -m unittest discover -s tests/tools` 69 tests OK. Formatage : `clang-format` absent de la machine, celui de VS Code (23.1.1) appliqué aux seules lignes du lot (le dépôt n'est pas formaté par cette version) |
| Revue de la PR #156 (CodeRabbit) | Fait | `AnimatedModel::setMaterial` refuse un indice de texture sous -1 (a) ; seules les textures du matériau posé sont notées à jour (`applyMaterial`, b) ; `AnimatedModel::addTexture` rend la texture d'un fichier déjà ajouté (c) ; `Scene::applyGlass` : masque lu avant tout changement, tous les matériaux du modèle et de ses niveaux préparés puis posés ensemble (`AnimatedModel::prepareMaterial` / `applyMaterial`, `RenderModel::prepareMaterial` / `applyMaterial`, e), retrait du masque sans toucher au facteur, facteur gardé après `setTransmission(0)` (`Owned::transmissionSet`, d). Cas « M10bis-L20 AnimatedModel::setMaterial (review of #156)… » et « M10bis-L20 glass of the simple API (review of #156)… » ; Intel Arc : `M10bis-L20*,M10bis-L9*,M10bis-L8*,API-13*,API-40*glow*` 40 / 40 cas, 4 918 assertions ; suites `anim/animated-model*,assets/render-model*,renderer/transmission*,renderer/oit*` 30 / 30 cas, 4 523 assertions ; Mesa 25.2.8 : `M10bis-L20*` 9 / 9 cas, 1 069 assertions ; `make check` vert ; site : build, liens, ancres, état, extraits verts |
| Documentation | Fait | `docs/GAPS.md` (G1220 à G1229 ; G1101, G1167, G1189, G1192 mis à jour), `docs/QUESTIONS.md` (A159), `docs/02` (REN-12, REN-16, REN-40), `docs/PERF_BUDGETS.md`, `docs/ADD_A_BACKEND.md`, `src/renderer/README.md`, `src/rhi/README.md`, `src/app/README.md`, `src/assets/README.md`, `src/anim/README.md` ; site : `guides/application/api-simple.mdx` (section « Verre : transmission et volume »), `reference/api-simple.md`, `guides/rendu-3d/transparence.md`, `guides/rendu-3d/eclairage-precalcule.md`, `guides/noyau/rapport-de-performance.md`, journal `journal/m10bis/l20-reponses-api.mdx` (quatre images Vulkan 384 × 384) et `index.mdx`. Contrôles du site : `astro build` (148 pages), `check-links` (16 617 liens, aucun cassé), `check-anchors` (3 218, aucun cassé), `check-etat` (à jour : Fait 76, Partiel 47, Absent 28), `check-extraits` (14 blocs, 99 lignes, 62 noms) |

## M10 bis lot L15 : passe de performance (mémoire du RHI, rapport `--perf-report`, budgets ; G962, G1200 à G1209, A157)

Branche `feat/M10bis-L15-performance` (depuis `milestone/M10bis` à `ef54593a`), 2026-12-12. Linux x64, g++ 13.3, Mesa 26.1.6,
Intel Arc (MTL, Xe KMD ; OpenGL 4.6 Iris, Vulkan 1.4 ANV), **au repos** pour les mesures (charge 3,5 à 6,7 sur 9 cœurs, programme
mesuré compris ; ni compilation ni serveur d'IA) ; Mesa 25.2.8 de la CI (llvmpipe, lavapipe) pour les cas GPU. Ajouts
d'interface proposés en A157 (à confirmer). Identifiants de `docs/02` : CORE-05 (profilage) reste Partiel (pas d'export Tracy) ;
aucun autre ne change d'état.

| Fonction | État | Preuve |
| --- | --- | --- |
| Mémoire du RHI par catégorie | Fait | `include/orosmo/rhi/device.hpp` : `Device::memoryStats()`, `MemoryStats` (`operator[]`, `totalBytes`, `totalAllocations`), `MemoryCategory` (`buffer`, `texture`, `renderTarget`, `staging`, `accelerationStructure`, `toString`), `MemoryCategoryStats` (octets, allocations, pic), `MemoryHeapBudget` ; `types.hpp` `textureBytes` ; interne `src/rhi/memory_ledger.hpp` (`detail::MemoryLedger`, atomiques). Vulkan : taille VMA (`vk_device.cpp` `trackAllocation` / `untrackAllocation`, `vk_resources.cpp`, `vk_acceleration.cpp`, transferts `makeStaging` / `destroyStaging`) ; OpenGL : taille demandée (`gl_device.cpp`, backbuffer suivi au `resize`). Cas « M10bis-L15 memory accounting: buffers, textures and render targets counted by category, back to the empty device once destroyed and released » et « … follows the offscreen backbuffer through a resize » (OpenGL et Vulkan) ; « textureBytes counts every mip level… », « memory categories have stable names… » (sans GPU) |
| Budgets du pilote (règle 11) | Fait (Vulkan) ; Absent (OpenGL, G1203) | `Capabilities::memoryBudget` ; `VK_EXT_memory_budget` activée quand le pilote l'a, `VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT`, `vmaGetHeapBudgets` → `MemoryStats::heaps` ; cas « M10bis-L15 memory budgets: heaps are read from the driver only when Capabilities::memoryBudget says so » (Intel Arc : un tas de 23,1 Gio, budget 18 Gio ; lavapipe : avec budget aussi ; OpenGL : vide) |
| Draw calls et dispatches comptés | Fait | `CommandEncoder::counters()`, `countDraws` / `countDispatch` (appelés par `gl_encoder.cpp` et `vk_encoder.cpp`), `DeviceStats::drawCalls` / `dispatches` ajoutés au `submit` ; cas « M10bis-L15 command counters: draws (indirect ones count their commands) and dispatches added by submit » ; règle de compte : G1202 |
| Rapport de performance | Fait | `include/orosmo/renderer/perf_report.hpp`, `src/renderer/perf_report.cpp` (`PerfRecorder`, `PerfReport`, `toJson`, `checkPerfReportPath`, `writePerfReport`) ; `Profiler::SampleCount` / `RecentSamples` (mesures GPU par image) ; `RenderGraph::lastPassTimings` (CPU par passe). JSON (choix : A157 point 6), clés dans un ordre fixe, valeurs au dix-millième. Cas « M10bis-L15 perfStatistic… », « perf report JSON: fixed keys in a fixed order; two runs differ only by their measured values », « perf report file: an invalid path is refused before anything is measured, a valid one is written », « PerfRecorder: passes of a real graph, CPU and GPU times, draws per frame, warm-up frames left out » (OpenGL et Vulkan) ; `tools/perf_report.py` (tableaux Markdown) et `tests/tools/test_perf_report.py` (4 tests) |
| `--perf-report` dans la démo et le jeu | Fait | démo : `--perf-report <fichier>`, `--perf-frames N` (600, de 8 à 100 000 ; premier quart non mesuré), minuteries GPU allumées, refus avec `--capture`, `--bake-lighting`, `--sim-agents`, chemin vérifié avant la première image (`apps/demo/src/launch_options.cpp`, `main.cpp`, `Game::setPerfReport`, `LightingRun::perfReport`) ; cas « M10bis-L15 launch options: --perf-report and --perf-frames, GPU timers on, refused combinations ». Jeu : `ApplicationSettings::perfReport` (`parseArguments` `--perf-report`), `perfWarmupFrames`, `perfScene`, `perfOptions`, `Application::writePerfReport`. Essai : `--perf-report /nonexistent/x.json` → code 1 et « --perf-report: the folder /nonexistent does not exist » |
| Budgets par scène et par effet | Mesuré | `docs/PERF_BUDGETS.md` : 6 scènes de la démo et 16 effets de la cour en 1920 × 1080 sans fenêtre (vsync impossible par construction), 600 images, médiane de 3 lancements entrelacés, OpenGL et Vulkan ; effets de la scène `lighting` (`tools/lighting_costs.py --size 1920x1080 --runs 3`) ; 15 cas de coût relancés au repos ; commande, date, commit, charge pour chaque série. Aucun test n'échoue sur un temps (A139 Q21) |
| Gain : barrières OpenGL (G962) | Fait | `gl_encoder.cpp` `beforeDraw` (`storageWriteInPass_`), `gl_device.cpp` `glslMayWriteStorage`, `PipelineRes::writesStorage`, `shaders/rhi/light_block.glsl` (`readonly`) ; cas « M10bis-L15 glslMayWriteStorage: read-only blocks and images are reads, anything else or any doubt is a write ». Scène `lighting` 1080p, OpenGL : `gi.capture` **16,24 → 0,67 ms**, `gi.reflection.capture` 3,66 → 0,53 ms, image **50,0 → 30,5 ms** (20 → 33 images/s) ; Vulkan inchangé (29,0 / 28,9 ms) ; cour OpenGL : passe de scène 0,32 → 0,27 ms, `valley` 1,57 → 1,45 ms. `python3 tools/lighting_costs.py --runs 3 --frames 240 --size 1920x1080` (médiane des images) : total « tout allumé » OpenGL **49,58 → 30,56 ms**, coût de l'éclairage global 25,03 → 5,99 ms (Vulkan 28,31 / 28,68 et 3,81 / 4,16 ms). Cas « GI GPU cost » OpenGL : captures 5,51 → **0,20 ms** ; « GI M10-L6b GPU cost » : phase 10,1 → **1,53 ms** par image ; « REN-40 GPU cost » OpenGL 0,44 / 0,55 / 0,79 → 0,35 / 0,44 / 0,62 ms ; cas PCSS, ombres dédiées, L8, L9, L11 et SSR inchangés. **30 captures identiques à l'octet** avant et après (5 scènes et effets, deux API) |
| API-27 au repos | Mesuré | `-tc="API-27 a heavy scene*"` cinq fois (binaire release des tests, charge 3,7 à 5,7) : changement préparé OpenGL 361, 374, 394, 423, 497 ms ; Vulkan 223, 226, 235, 237, 245 ms ; sans préparation OpenGL 892 à 2 356, Vulkan 749 à 1 984 ms ; un passage sur cinq échoue (497 > 453 ms, moitié du changement sans préparation). Ni « environ 1 000 ms » (machine chargée) ni « 177 à 300 ms » (G1155) : G1208 |
| Coût des compteurs | Mesuré, nul au bruit près | binaire de base (`ef54593a`) et binaire du lot sans `--perf-report`, `--headless --size 1920x1080 --capture-frames 1000`, six passages entrelacés : image médiane `default --shadows on` OpenGL 2,21 / 2,14 ms, Vulkan 1,51 / 1,40 ms ; `mixed` OpenGL 0,79 / 0,80 ms, Vulkan 0,434 / 0,434 ms. Écarts dans le bruit ; `workMedianMs` bimodal (0,12 ou 0,30 ms) sur les deux binaires, selon le cœur ; passage épinglé (`taskset`) impossible, les cœurs n'étant plus en ligne (G1204) |
| Image inchangée | Fait | `scene.png` de 30 captures de la démo release (`--headless --capture`, 1280 × 720 : cour avec HUD, ombres, widgets, `mixed`, `anim`, `valley`, post complet + TAA, TAAU 0,67, FSR1 0,67, `lighting` 10 et 120 images, `lighting` avec volumes et cascades de GI, forward+ 64 lumières, 10 000 instances GPU-driven, post complet ; OpenGL et Vulkan) : **identiques à l'octet** entre `ef54593a` et le lot (20 captures), puis entre le lot sans et avec la correction des barrières (30 captures). `ui.png` n'est pas comparé (change d'un lancement à l'autre avec le même binaire, G31) |
| Tests et contrôles | Fait | construction `make -j14 demo-test TEST_ARGS=--no-run=true` et `make -j14 all-release` sans avertissement (`-Werror`) ; Intel Arc : `-tc="M10bis-L15*"` **12 / 12 cas, 545 assertions** ; suites `rhi/opengl*,rhi/backend*,rhi/glsl-storage,renderer/gi*,renderer/oit*,renderer/gpu-driven*,renderer/forward-plus*` 120 / 120 cas hors le nouveau (1 753 103 assertions, validation à 0), puis le nouveau vert après correction ; `*launch options*,parseArguments*,*Profiler*,RenderGraph*,*gpuTimings*,*memory*` 62 / 62 cas, 1 323 assertions (Mesa 25.2.8). **Mesa 25.2.8** (llvmpipe, lavapipe) : `-tc="M10bis-L15*"` **12 / 12 cas, 545 assertions**, le plus long 2,02 s (PerfRecorder ; compteurs de commandes 1,12 s, les autres sous 0,05 s) ; suites `rhi/opengl*,rhi/backend*,rhi/glsl-storage,renderer/oit*,renderer/forward-plus*,renderer/gi*` avec le code final **114 / 114 cas, 1 748 392 assertions** (cas existants les plus longs : « GI M10-L6b on change… » 114,5 s et « GI M10-L6b GPU cost » 69,6 s, sous `nice` avec 3 cœurs en ligne, llvmpipe étant limité par le processeur) ; Intel Arc, binaire final : `-tc="M10bis-L15*"` 12 / 12 cas, 545 assertions (PerfRecorder 2,62 s, compteurs 1,64 s) ; `gl_device.cpp`, `gl_encoder.cpp`, `glsl_storage_scan_tests.cpp` recompilés avec les drapeaux ASan après la correction ; fichiers touchés compilés un par un avec les drapeaux ASan de la CI (`-O3 -Werror -fsanitize=address,undefined -fno-omit-frame-pointer`) : 11 du moteur, 7 de la démo et des tests, sans erreur (le test du rapport n'utilise plus `std::regex`, faux `maybe-uninitialized` de GCC 13) ; `make check` vert ; `python3 -m unittest tests/tools/test_perf_report.py` 4 tests OK |
| Revue de la PR #153 (Revuo, CodeRabbit) | Fait | **Barrières OpenGL** : `glslMayWriteStorage` compte comme écriture une macro qui porte un mot de stockage (`uniform`, `buffer`, `readonly`, `layout`, image…) ou un collage `##`, une macro sur plusieurs lignes et un `#include` laissé au pilote (cas « glslMayWriteStorage… », 21 vérifications) ; **rapport** : chaque mesure GPU rattachée à l'image qui l'a produite (`PerfRecorder::collectGpu`, compteurs relevés avant l'image par `Profiler::SampleCounts`), mesures tardives lues par `report`, `framesInFlight` lu sur le périphérique (cas « M10bis-L15 PerfRecorder GPU samples… ») ; `Application` : rapport réécrit à l'arrêt après un `writePerfReport` pendant la boucle, écrit aussi quand la fenêtre se ferme pendant `frame` (scène `lighting`) (cas « M10bis-L15 Application perf report… ») ; démo : image refusée = mesure interrompue, pas de rapport ; taille demandée si aucune image ; `cascadeBlend`, `graphCache`, `fpsLimit`, `directPresentation`, `hudLevel`, `debugView` dans les options ; Vulkan : `vmaSetCurrentFrameIndex` à chaque image (budgets relus) ; `tools/perf_report.py` sépare vsync, mode sans fenêtre, GPU et pilote. Intel Arc : `-tc="M10bis-L15*,*launch options*,parseArguments*,*Profiler*,RenderGraph*"` 62 / 62 cas, 1 486 assertions ; Mesa 25.2.8 : `M10bis-L15*,*launch options*` 49 / 49 cas (976 assertions, le plus long 7,1 s), suites `rhi/opengl*,rhi/glsl-storage,rhi/backend*,renderer/oit*,renderer/forward-plus*` 86 / 86 cas (4 349 assertions) ; 30 captures identiques à l'octet ; fichiers touchés compilés avec les drapeaux ASan ; `make check` vert ; tests Python 5 / 5. Commentaire écarté : arrêt de la boucle en fenêtre (`frames()` compte déjà les images de mise en route) |
| Revue de la PR #153, second tour (CodeRabbit) | Fait | **Barrières OpenGL** : suites de ligne (`\` + LF ou CRLF) jointes avant tout (`withoutContinuations`, un mot coupé `buf\` / `fer` redevient `buffer`), compteurs atomiques actifs vus par `programUsesStorage` et `GL_ATOMIC_COUNTER_BARRIER_BIT` dans la barrière (cas « glslMayWriteStorage… », 25 vérifications) ; **rapport** : test des mesures GPU déterministe (minuterie factice, retard de deux images, valeurs exactes), compteurs de dessins relevés à la création du `PerfRecorder` (périphérique passé au constructeur), compteurs remis à zéro sans dépassement, texte non UTF-8 remplacé sans exception ; `Application` : attente du GPU et `Profiler::Process` avant le rapport, `perfGpuTimings` (la scène `lighting` garde `--gpu-timings off`), pas de rapport si la boucle s'arrête sur une erreur, taille demandée sans image ; démo : image non commencée sans fenêtre = mesure interrompue, taille de la dernière image mesurée, `freezeFrustum` et `transparentShadow` dans les options (22) ; `tools/perf_report.py` refuse un JSON qui n'est pas un objet et `--top` non positif. Intel Arc : `-tc="M10bis-L15*,*launch options*,parseArguments*,*Profiler*,RenderGraph*"` 62 / 62 cas, 1 503 assertions ; Mesa 25.2.8 : `M10bis-L15*,*launch options*` 49 / 49 cas (993 assertions, le plus long 4,8 s), suites `rhi/opengl*,rhi/glsl-storage,rhi/backend*,renderer/oit*,renderer/forward-plus*` 86 / 86 cas (4 353 assertions) ; 30 captures identiques à l'octet ; fichiers touchés compilés avec les drapeaux ASan ; `make check` vert ; tests Python 68 / 68 ; site : build, liens et ancres verts |
| Documentation | Fait | `docs/PERF_BUDGETS.md` (nouveau), `docs/GAPS.md` (G1200 à G1209 ; G962, G954, G1016, G1044, G1084, G1104, G1107, G1114, G1119, G1127, G1139, G1149, G1167, G1183 mis à jour), `docs/QUESTIONS.md` (A157), `docs/ADD_A_BACKEND.md`, `src/rhi/README.md`, `src/renderer/README.md`, `src/app/README.md` ; site : `guides/noyau/rapport-de-performance.md` (nouveau), `reference/options-demo.md`, `interne/rhi.md`, journal `journal/m10bis/l15-performance.mdx` et `index.mdx` (L14 fusionné, PR #152). Contrôles du site : `npm --prefix site run -s etat` (Fait 76, Partiel 47, Absent 28 ; `etat.json` inchangé), `build` (147 pages, sans avertissement), `check-links` (16 443 liens internes, aucun cassé), `check-anchors` (3 208 liens avec ancre, aucun cassé), `check-etat` (à jour), `check-extraits` (14 blocs, 99 lignes, 62 noms) |

## M10 bis lot L14 : traceur GPU des lightmaps (REN-16, EXT-03 ; G1012, G1029, G1180 à G1189, A155)

Branche `feat/M10bis-L14-lightmap-gpu` (depuis `milestone/M10bis` à `d38f3c44`), 2026-12-12. Linux x64, g++ 13.3, Mesa 26.1.6,
Intel Arc (MTL, Xe KMD ; OpenGL 4.6 Iris, Vulkan 1.3 ANV), GPU et processeur partagés avec d'autres lots (temps indicatifs) ;
Mesa 25.2.8 de la CI (llvmpipe, lavapipe) pour les cas GPU. Choix et ajouts d'interface proposés en A155 (à confirmer).
**REN-16 reste Partiel** (validation de l'auteur, comme avant le lot) ; EXT-03 reste Fait.

| Fonction | État | Preuve |
| --- | --- | --- |
| Réglage et choix | Fait | `include/orosmo/renderer/lightmap_settings.hpp` : `Lightmapper` (`kCpu` défaut, `kGpu`, `kAuto`), `lightmapperName`, `LightmapSettings::lightmapper` (`validate` refuse une valeur inconnue) ; `include/orosmo/renderer/lightmap_gpu_tracer.hpp` : `gpuLightmapperSupported` (compute et 7 *storage buffers*, lus dans `Capabilities`), `chooseLightmapper`, `makeLightmapTracer` → `LightmapTracerChoice`. Cas « M10bis-L14 lightmapper choice… » (défauts et préréglages en CPU, noms, `validate`, capacités simulées, sans périphérique : CPU avec une raison) |
| Traceur GPU | Fait | `GpuLightmapTracer` (`src/renderer/lightmap_gpu_tracer.cpp`), `shaders/rhi/lightmap_trace.comp` : même interface, mêmes sorties et mêmes erreurs que `CpuLightmapTracer` ; tracé par `ray_query.glsl` (BVH logicielle sur OpenGL et Vulkan, ray queries du pilote quand le périphérique les a) ; machine à états, un seul appel de `rtTraceAny` et de `rtTraceClosest` (G1155) ; boucles bornées sorties par `break` ; lots de 4 194 304 rayons au plus ; liaisons 0 à 6 d'un programme à part (aucune liaison ajoutée à un groupe plein) |
| Borne de la boucle du shader (revue de la PR #152) | Fait | `lightmapGpuStepBound` (`lightmap_gpu_tracer.hpp`) : nombre exact de tours au pire de la machine à états pour un point, plus `kLightmapGpuStepMargin` (64), poussé dans `LmPush::maxSteps` (68 octets) ; avant, une borne nominale de 2^31 - 1. Un point qui l'atteint sort à 0 et invalide (variance -1), compté par le CPU (`GpuLightmapTracerStats::stepLimitPoints`) et écrit au journal. Cas « M10bis-L14 GPU lightmapper step bound: exact count… » (formule par phase, réglages maximaux sur 32 bits) et « … exact bound, default and no bound give the same bytes… » (OpenGL et Vulkan) : sur cinq lumières et ciel en direct (borne 238 tours), avec 3 rebonds (558) et sur la boîte de Cornell à 3 rebonds (1 318), **borne exacte, borne par défaut et 2^32 - 1 donnent les mêmes octets**, aucun point arrêté ; borne de 4 tours : chaque point arrêté, à 0, invalide, compté, un avertissement. Les scènes de référence comparées au CPU vérifient aussi `stepLimitPoints == 0` (G1182) |
| Mêmes données que le CPU | Fait | Cas « M10bis-L14 GPU lightmapper vs CPU on reference scenes… » (OpenGL et Vulkan, BVH logicielle) et « … through hardware ray queries… » (Vulkan matériel) : cinq lumières et ciel occultés par 12 boîtes (640 points), four blanc à 1 rebond (exact à 1e-4) et à 4 rebonds (moyenne du CPU à 1e-4, de la série à 2 %), panneau émissif, boîte de Cornell à 1 et 3 rebonds (320 points, radiance et indirect), sol texturé et texture incomplète, masques de validité, points sur l'arête d'un mur posé sur le sol. **Écart mesuré : 8,5e-7 relatif au plus par point, biais de la moyenne 7,6e-8 au plus, mêmes masques, variance égale à 1e-3** (Intel Arc ; llvmpipe et lavapipe de Mesa 25.2.8). Seuils : 1e-4 pour 99 % des points, biais 1e-4 (G1180). Défaut trouvé par la pièce de rendu et corrigé : bornes des rayons (t = 0 accepté par `ray_query.glsl`, refusé par le CPU ; en voie matérielle, test de triangle du pilote, G1186) ; le cas des points sur l'arête échoue sans la correction (15 / 48 points, biais 35 %) |
| Rendu d'une cuisson GPU | Fait | Cas « M10bis-L14 lightmaps baked on the GPU… render like the CPU bake… » (`tests/renderer/lightmap_render_tests.cpp`, lumière Baked et Mixed, OpenGL et Vulkan, validation 0) : même atlas, somme des texels égale, **0 / 12 198 canaux à plus de 2 %, images identiques** (écart 0 / 255) |
| Déterminisme | Fait | Cas « M10bis-L14 GPU lightmapper determinism… » : mêmes octets à deux cuissons, avec un nouveau traceur, et par lots de 64 points ; une autre graine change le résultat. Fichier complet : cas de l'API simple ci-dessous (deux cuissons GPU : mêmes octets). Démo `--scene lighting` : même MD5 à chaque cuisson GPU (`1684ab27…` Vulkan, `9411c9a2…` OpenGL, 4 cuissons de chaque). D'un GPU à l'autre : non garanti (G1181) |
| CPU inchangé (règle 2, règle 9) | Fait | Sommes figées de `lightmap/tracer` et `lightmap/bake` vertes (44 cas, 407 635 assertions) après le déplacement des scènes de test dans `tests/renderer/lightmap_scenes.hpp` ; démo `--scene lighting --bake-lighting` (Vulkan, CPU) : **MD5 `8ffe7b2b…`, celui de `79e76757` mesuré en L12** (même fichier à l'octet), à chaque cuisson CPU ; aucun shader de rendu modifié (captures inchangées) |
| Repli | Fait | Cas « M10bis-L14 GPU lightmapper fallback and errors… » : périphérique réel → GPU ; `CountingDevice` sans compute → CPU avec « no compute » dans la raison, `create` → `kUnsupported` ; mêmes erreurs que le CPU (tailles, réglages, sommet non fini) ; aucun point ; scène vide = CPU. `runLightmapBake` refait sur le CPU une cuisson GPU qui échoue (non testé : pas d'injection de fautes, G1185) |
| Application, `orosmo bake`, démo | Fait | `ApplicationSettings::lightmapper`, `--lightmapper cpu\|gpu\|auto` (`parseArguments`, cas « parseArguments… ») ; `runLightmapBake(job, context)` ; ligne « Lightmaps baked: …, lightmapper <nom>, <ms> ms (GPU: …) ». API simple : `game.lightmapSettings().lightmapper` (rien d'ajouté, A155) ; cas « M10bis-L14 the GPU lightmapper through the simple API… » (OpenGL et Vulkan : journal « lightmapper gpu » ou « cpu » selon le réglage et l'option, qui l'emporte dans les deux sens ; mêmes octets à deux cuissons GPU ; fichier GPU **identique** au CPU sur cette pièce). `orosmo bake --lightmapper` (`tools/engine-init-rs/src/bake.rs`, `cargo test` : 41 / 41) ; démo `--scene lighting --bake-lighting --lightmapper cpu\|gpu\|auto` (cas « launch options parse --scene lighting… » ; revue de la PR #152 : sans `--scene lighting`, seul, avec `--bake-lighting` ou avec une autre scène, « --lightmapper requires --scene lighting » comme les autres options de la scène, puis sans `--bake-lighting` ; aide : mêmes octets pour le CPU seulement) |
| Temps de cuisson | Mesuré | Démo `--scene lighting --bake-lighting` (11 objets, 14 459 texels, Mixed et Baked), `apps/demo/bin/release/<binaire> --api <vulkan\|opengl> --strict-backend --scene lighting --bake-lighting --headless --lightmapper <cpu\|gpu>`, dix cuissons de chaque, en séries entrelacées : Vulkan **CPU 0,58 à 2,35 s, GPU 0,70 à 0,93 s** ; OpenGL **CPU 0,69 à 2,30 s, GPU 0,83 à 1,27 s** ; part du GPU : scène et programme 0,13 à 0,27 s, tracé 0,53 à 0,54 s en 6 lots. Le CPU (8 threads) va du simple au quadruple selon la charge des autres lots ; le GPU intégré n'est pas plus rapide qu'un CPU au repos. Boîte de Cornell (2 880 points, Medium, cas « M10bis-L14 indicative bake time… ») : CPU 70 à 98 ms avec 6 à 8 threads (jusqu'à 375 ms quand 2 à 4 threads seulement étaient libres), GPU 46 à 52 ms ; première cuisson (compilation) 0,29 à 0,56 s. llvmpipe : GPU 0,5 à 1,1 s |
| Fichier GPU contre CPU | Mesuré | Démo : 16 octets différents sur 2 542 992 (Vulkan et OpenGL) ; capture `--baked-lighting on` (Vulkan, 1280 × 720, 120 images) : 8 pixels à 1 / 255 (`tools/compare_png.py`) |
| Mesa 25.2.8 (CI) | Fait | `. mesa252/env.sh` (llvmpipe, lavapipe) : les 8 cas `M10bis-L14*` verts ; durées 44,8 s (API simple, trois cuissons par API), 0,0 s, 2,0 s, 5,5 s (voie matérielle de lavapipe), 3,0 s, 1,4 s, 3,1 s, 5,3 s : moins de 60 s chacun. Après la borne de la boucle (revue de la PR #152, shader modifié, cache de shaders vide) : **10 / 10 cas, 5 734 assertions** ; durées 55,7 s (API simple, machine chargée par d'autres lots), 0,0 s, 0,0 s, 6,8 s (borne), 1,9 s, 8,9 s (voie matérielle), 2,2 s, 0,8 s, 1,9 s, 5,8 s |
| Revue CodeRabbit de la PR #152 | Fait | Voie matérielle : tolérance de 1e-5 × la taille de l'origine en distance monde, convertie en unités de t (direction non unitaire des rayons d'ombre) et tenue sous tMax / 2 (tMin ≤ tMax, G1186) ; lots d'**au moins un point** au lieu de 64 (`raysPerDispatch` reste une borne, G1182 ; cas de déterminisme : un point par lot, 100 envois, mêmes octets) ; écart d'un canal non fini compté infini (`gapOf`) ; règle 11 : les cas GPU lisent `gpuLightmapperSupported` et vérifient le repli CPU quand la capacité manque ; journal compté avec ses répétitions (`timesSaidL14`). Cas de l'API simple : pièce sans grille de sondes (mêmes lightmaps : somme 7 294,18), **42,8 s sous Mesa 25.2.8** au lieu de 55,7 s (machine aussi chargée qu'avant : les autres cas y prenaient le double), 18,8 s sur l'Intel Arc. `-tc='M10bis-L14*'` : 10 / 10 cas, 5 710 assertions, Intel Arc et Mesa 25.2.8 |
| Tests et contrôles | Fait | Après la revue de la PR #152 : `-tc='M10bis-L14*'` **10 / 10 cas, 5 734 assertions** (Intel Arc, 49 s) ; suites `lightmap/*`, `renderer/lightmap*`, `app/application`, `Demo launch options`, `apps/demo-lighting`, `renderer/raytracing`, `raytracing/bvh` : 125 / 125 cas, 537 768 assertions ; `M10bis-L14*`, `parseArguments*`, `*launch options*` : 46 / 46. Avant la revue : `-tc='M10bis-L14*'` : **8 / 8 cas, 3 079 assertions** (Intel Arc, 39 s) ; suites voisines `lightmap/*`, `renderer/lightmap*`, `assets/bake`, `assets/lightmap_uv`, `renderer/raytracing`, `raytracing/bvh`, `app/application`, `apps/demo-lighting`, `Demo launch options` : **140 / 140 cas, 540 161 assertions** ; cas de l'application `M10-L7c7*`, `M10-L7c8*`, `M10-L7 *`, `M10-L7b*`, `parseArguments*`, `launch options*` avec `M10bis-L14*` : 61 / 61 (5 929 assertions) ; `make check` vert ; `tools/check_test_parts.py` : 1 615 cas, chacun dans une part ; compilation ASan + UBSan (`-O3 -Werror -fsanitize=address,undefined`) des 13 fichiers touchés sans avertissement. Suite complète et ASan laissés à la CI |
| Documentation | Fait | `src/renderer/README.md` (« Lightmaps : traceur GPU »), `src/app/README.md`, `docs/02` REN-16 et EXT-03, `docs/GAPS.md` G1180 à G1189 (G1012, G1029 mis à jour), `docs/QUESTIONS.md` A155 ; site : `guides/rendu-3d/eclairage-precalcule.md` (« Cuire sur le GPU »), `reference/commande-orosmo.md`, `reference/api-simple.md`, `reference/options-demo.md`, `interne/renderer.md`, `interne/scene-sim-app.md`, journal `m10bis/l14-lightmaps-gpu.mdx` (index : L14 en relecture, L12 fusionné). Preuve (2026-12-12) : dans `site/`, `npm run -s etat` (état à jour : Fait 76, Partiel 47, Absent 28), `npm run -s build` construit 144 pages ; `npm run -s check-links` : 15 929 liens internes, aucun cassé ; `check-anchors` : 3 168 liens avec ancre, aucun cassé ; `check-etat` : à jour ; `check-extraits` : 14 blocs, 99 lignes et 62 noms vérifiés |

Totaux de `docs/02` : inchangés (REN-16 reste Partiel, EXT-03 reste Fait).

## M10 bis lot L16 : nettoyage (avertissements, code mort, dernier TODO, tri de GAPS ; G1190 à G1195, A156)

Branche `chore/M10bis-L16-nettoyage` (depuis `milestone/M10bis` à `d38f3c44`), 2026-12-12. Linux x64, g++ 13.3, Mesa 26.1.6,
Intel Arc. Proposition acceptée par l'auteur en A139 ; aucun changement de comportement, d'API publique ni d'image.
Identifiants de `docs/02` : aucun ne change d'état.

| Fonction | État | Preuve |
| --- | --- | --- |
| Avertissements de clang sous Linux | Fait (analyse, pas compilation : G1190) | Pas de binaire `clang` ici : libclang 18 (`/usr/lib/llvm-18/lib/libclang-18.so.18`, paquet `libclang1-18`) analyse chaque unité avec les drapeaux de `mk/engine.mk` (`-std=c++23 -Wall -Wextra -Wpedantic`, `compile_commands.json` de `tools/gen_compile_commands.py`), plus `--gcc-install-dir=…/13 -U__cpp_concepts -D__cpp_concepts=202002L` (sans quoi clang 18 ne voit pas `std::expected` de la libstdc++ 13). 391 unités : 179 du moteur, 190 de `tests/`, 15 de `apps/demo/src/`, 7 vues générées : **0 avertissement, 0 erreur**. Avec en plus `-Wunused-member-function -Wunneeded-member-function -Wunused-template -Wunused-macros` sur le moteur : 1 (`putAll`, retiré). Sonde de contrôle : un champ privé inutilisé et une capture de lambda inutile sont bien signalés (`-Wunused-private-field`, `-Wunused-lambda-capture`). Job CI `linux-clang` proposé (A156 point 1), non ajouté |
| Code mort retiré | Fait | Fonctions exportées des objets `obj/release/Libraries/**/*.o` absentes de toutes les relocations (`nm --defined-only`, `objdump -r` sur les 181 objets du moteur et les 218 de la démo et des tests), puis gardées si leur nom n'apparaît que dans sa déclaration et sa définition (`git grep -w`) ; GCC `-Wmissing-declarations -Wunused -Wunused-const-variable=2` sur les 179 unités. Retirées (privées ou internes, jamais appelées) : `putAll` (`src/renderer/pipeline_cache.cpp`), `Logger::CalculateLogLength` (`src/core/log.cpp`, `log.hpp`), `rhi::vk::loaderAvailable` (`src/rhi/vulkan/vk_device.*`), `GiFeature::totalProbes` (`src/renderer/gi_feature.*`) : **47 lignes**. `getTerminalWidth` (`log.cpp`) passe en `static`. En-têtes, shaders et scripts de `tools/` : tous référencés (aucun fichier mort) |
| API publique jamais appelée | Listée, gardée (règle 3) | 7 noms : A156 point 2, G1192 |
| Dernier `TODO` | Fait | `grep -rn "TODO\|FIXME\|XXX" include src shaders apps tests tools` : avant, `include/orosmo/platform/window.hpp:56` (`taskbarVisible`) ; après, seul le code de bloc `"XXXX"` d'un test (`tests/renderer/baked_lighting_tests.cpp:396`), qui n'est pas un marqueur. Le champ reste non lu (G26, G1191 ; A156 point 3) |
| Tri de `docs/GAPS.md` | Fait en partie (G1194) | 43 lignes vérifiées dans le code et marquées, avec preuve : **29 « Traité »** (G5, G6, G9, G11, G16, G17, G20, G26, G28, G29, G32, G33, G38, G39, G41, G44, G45, G46, G47, G65, G68, G77, G78, G82, G86, G89, G207, G209, G380), **13 « En partie traité »** (G2, G27, G51, G57, G81, G87, G91, G692, G915, G923, G933, G934, G954), **1 doublon** (G139 → G162). Aucune ligne retirée ; légende en tête du fichier ; section « Nettoyage de M10 bis lot L16 » (G1190 à G1195). G1017, placée dans ce lot par L1, est laissée : sa correction change le comportement (A156 point 4, G1195) |
| Image inchangée | Fait | Démo release avant (`d38f3c44`) et après le lot, `--strict-backend --headless --scene <s> --capture … --capture-frames 30`, 1280 × 720 : `scene.png` **identiques à l'octet** pour `default` et `lighting`, OpenGL et Vulkan. MD5 : `default` OpenGL et Vulkan `183bdf7184b5637a8a9f606437572121` (les deux API donnent la même image), `lighting` OpenGL `4850d6ba645bf3a05e1150a7e62027fb`, Vulkan `ca7aeb763826bde18619ed7ad9e75e8f`. `ui.png` n'est pas comparé (il change d'un lancer à l'autre avec le même binaire, G31) |
| Tests et contrôles | Fait | Construction `make -j14 demo-test TEST_ARGS=--no-run=true` puis `make -j14 all-release` sans avertissement (`-Werror`). Suites des fichiers touchés : `-ts=Logger,platform/window,rhi/vulkan/device,rhi/vulkan/backend,rhi/vulkan/raytracing,renderer/shader,renderer/gi/gpu,renderer/gi/scheduler,renderer/gi/grids,renderer/baked-lighting/gpu` **82 / 82 cas, 1 759 441 assertions** ; `-tc=*PipelineCache*,*Logger*,*G201*` 5 / 5 ; fichiers touchés compilés un par un avec les drapeaux ASan de la CI (`-O3 -Werror -fsanitize=address,undefined -fno-omit-frame-pointer`) : `log.cpp`, `pipeline_cache.cpp`, `vk_device.cpp`, `gi_feature.cpp`, `window.cpp` sans erreur ; `make check` vert (0 violation de couche, 0 infraction d'isolation, 186 en-têtes autonomes) ; `make cui-test` vert ; `python3 -m unittest discover -s tests/tools` 63 / 63. Suite complète et ASan : CI |
| Documentation | Fait | `docs/GAPS.md`, `docs/QUESTIONS.md` (A156), journal `site/src/content/journal/m10bis/l16-nettoyage.mdx` et sa ligne dans `m10bis/index.mdx`. Dans `site/` : `npm run -s build` construit 144 pages ; `check-links` 15 919 liens internes, aucun cassé ; `check-anchors` 3 159, aucun cassé ; `check-etat` à jour (Fait 76, Partiel 47, Absent 28) ; `check-extraits` 14 blocs, 99 lignes, 62 noms |

Totaux de `docs/02` : inchangés.

## M10 bis lot L12 : éclairage global à plusieurs grilles (REN-15, REN-16 ; G966, G1170 à G1179, A154)

Branche `feat/M10bis-L12-gi-grilles` (depuis `milestone/M10bis` à `79e76757`), 2026-12-12. Linux x64, g++ 13.3, Mesa 26.1.6,
Intel Arc (ANV ; OpenGL 4.6 Iris), GPU et processeur partagés avec d'autres lots (7 cœurs, charge 9 à 13 pendant les mesures).
Design d'A136 point 6 (G966) et réponses d'A139 Q14 à Q16 appliqués ; noms et choix de détail proposés en A154 (à confirmer).
**REN-15 et REN-16 restent Partiel** (validation de l'auteur, comme avant le lot).

| Fonction | État | Preuve |
| --- | --- | --- |
| Plusieurs volumes manuels (8 au plus) | Fait | `include/orosmo/renderer/gi_feature.hpp` : `VolumeId`, `addVolume`, `addVolumeData`, `setVolumeData(id, data)`, `setVolumesData`, `removeVolume`, `volumeIds`, `volumeCount`, `volume(id)`, `readVolumeData(id)`, `volumeProbeCount` ; `GpuGiHeader` (un `GpuGiVolume` de 80 octets par grille), grilles bout à bout dans les liaisons 8 et 9 (aucune liaison ajoutée). Cas « M10bis-L12 several volumes (loaded data, no capture)… » (OpenGL et Vulkan, validation 0) : une grille donne la même image **à l'octet** par `setVolumeData`, `setVolumesData`, `addVolumeData` et avec un volume lointain plus fin ; deux volumes qui se chevauchent : la fine l'emporte dans sa boîte (rouge > vert + 60), la grossière dehors (image du volume seul, écart 0), fondu entre les deux ; à écart égal, le premier ajouté ; un neuvième refusé (`kOutOfRange`) |
| Règle de choix et fondu (A139 Q15) | Fait | `probe_volume.hpp` : `giGridPriority`, `accumulateGridSample`, `sampleIrradianceVolumes` (référence CPU) ; `gi.glsl` : `giIrradiance` boucle autour d'un seul appel à `giVolumeIrradiance` (G1155), première grille prise telle quelle, arrêt au premier poids plein. Cas CPU « M10bis-L12 grid priority… » et « M10bis-L12 grid blend (CPU reference of giIrradiance)… » (une grille = échantillon de L6 exact ; dans la fine sa valeur, à une demi-cellule dehors la grossière, fondu entre ; égalité : le premier ajouté) |
| Cascades qui suivent la caméra (4 au plus, éteintes par défaut) | Fait | `include/orosmo/renderer/gi_cascade.hpp` (`GiCascadeSettings`, `validateCascades`, `GiCascadeGrid` : recentrage par cellule en double précision, rangement torique, sondes entrées), `GiFeature::setCascades`, `cascades`, `cascadesActive`, `cascade(k)`, `readOrder` ; `GiStats::grids`, `probesScrolled`, `scrolledProbeTotal`. Cas CPU « M10bis-L12 cascade scrolling… » (les sondes qui restent gardent rangement et position, seules les tranches entrées sont neuves, un saut d'une boîte renouvelle tout) ; cas GPU « M10bis-L12 dynamic… » : une cascade de 4³ converge, un pas d'une cellule ne capture que les 16 sondes entrées (2 passages, 32 captures), coupée quand les volumes ne sont plus capturés (A139 Q16), reprise avec `keepWithBakedData` |
| Budget partagé | Fait | Un `ProbeScheduler` pour toutes les grilles captées (`reset(positions, units)`, `rebuild`, `relocate`). Cas CPU « M10bis-L12 shared scheduler… » ; cas GPU « M10bis-L12 dynamic… » : deux volumes (54 sondes), au plus 16 captures par image pour les deux, chaque sonde capturée et convergée |
| Précalcul à plusieurs volumes (REN-16) | Fait | `BakedLighting::additionalVolumes`, `volumes()`, `volumeCount()` ; fichier « OGBL » v2 à plusieurs « OGIV » (`docs/FORMATS.md`) ; `GiBake` cuit tous les volumes (cascades éteintes pendant la cuisson, puis rendues), `applyBakedLighting` les charge tous. Cas CPU « M10bis-L12 OGBL v2 with several OGIV… » (ordre d'ajout, mêmes octets à chaque écriture, un fichier à un volume a les octets d'avant, limites) ; cas GPU « M10bis-L12 bake of two volumes… » (OpenGL et Vulkan : **mêmes octets** à deux cuissons, relu sans capture, cascades coupées puis rendues) |
| API simple | Fait | `Scene::irradianceVolume` répété (une autre boîte ajoute, la même change l'écart, `spacing` 0 retire tout ; 8 et 32 768 sondes au plus), `Scene::probeCascades` (Low : 2 cascades de 6 sondes par axe, Medium : 3 de 8, High : 4 de 8). Cas « M10bis-L12 irradianceVolume called with another box… » (OpenGL et Vulkan, validation 0 : 8 volumes, le neuvième refusé, écart changé en place, 12 grilles lues en High, 3 en Low) |
| Une seule grille : image d'avant | Fait | Binaires release de `79e76757` et de la branche, démo `--scene lighting` (grille unique, captures en cours) : `scene.png` **identiques à l'octet** à 120 images (OpenGL et Vulkan) et à 600 images (Vulkan, 3 lancers de chaque) ; avec l'éclairage cuit (`--baked-lighting on`, fichier cuit par `79e76757`) : identiques à l'octet (OpenGL et Vulkan) ; cuisson de la scène par la branche : **même fichier à l'octet** que `79e76757` (MD5 `8ffe7b2b…`) |
| Démo | Fait | `--gi-volumes on` (volume de 0,3 m sur le cube lumineux et la sphère, en plus de la grille de 0,6 m), `--gi-cascades on` (`probeCascades`) ; ligne `Perf: gi … grids=`. Captures (Vulkan, 900 images) : volume fin, écart jusqu'à 57 / 255 autour du cube (lueur plus serrée) ; cascades convergées : écart au plus 4 / 255 avec la grille seule (même éclairage, pas de couture). OpenGL et Vulkan : écart au plus 3 / 255 entre les deux API |
| Coût GPU indicatif | Mesuré | `--scene lighting`, 1280 × 720, 600 images, minuteries du profileur, médianes de trois lancers entrelacés `79e76757` / branche (GPU partagé). Vulkan, passe `scene` : `79e76757` 10,39 à 10,69 ms ; branche, une grille 10,79 à 10,80 ms ; avec le volume fin 10,88 à 10,90 ms ; avec 3 cascades 11,37 à 11,41 ms. `gi.capture` : 0,43 → 0,44 ms (une grille), 0,54 ms (deux volumes), 0,26 ms (cascades) ; `gi.project` : 0,36 ms partout. OpenGL, passe `scene` : `79e76757` 11,44 à 11,64 ms ; une grille 11,76 à 11,96 ms ; volume fin 11,83 à 12,02 ms ; cascades 12,39 à 12,65 ms ; `gi.capture` (projection comprise, G921) : 16,0 à 16,1 → 16,3 à 16,6 ms (une grille), 18,4 à 18,5 ms (deux volumes), 11,6 à 12,3 ms (cascades). La boucle coûte donc de 0,1 à 0,4 ms à une grille (environ 2 à 3 %) et chaque grille lue de plus quelques dixièmes de ms là où elle couvre l'image (G1176). Images des lancers `79e76757` et branche identiques à l'octet (6 / 6 sous OpenGL comme sous Vulkan) |
| API-27 (règle de G1155) | Mesuré | `-tc="API-27 a heavy scene*"` trois fois (vert, 51 à 53 s chacun, machine chargée par trois autres suites) : changement préparé **OpenGL 1 143, 985, 1 002 ms ; Vulkan 527, 505, 595 ms** ; sans préparation OpenGL 2 568, 2 110, 2 225 ms, Vulkan 1 641, 1 598, 1 720 ms ; préparé en 63, 91, 79 / 44, 48, 42 images. Plus long que les mesures de G1155 (OpenGL 177 à 300 ms, au repos) : charge de la machine (compilation des shaders sur le processeur). Aucun programme sans GI ne change : `gi.glsl` n'est inclus que sous `OROSMO_GI` (`mesh.frag`, `mesh_pbr.frag`, `ibl.glsl`, `post/ssr.frag`), et la scène d'API-27 n'a pas d'éclairage global ; avec GI, une seule copie de `giVolumeIrradiance` par programme |
| Tests et contrôles | Fait | `apps/demo/bin/tests/tests -tc='M10bis-L12*'` : **9 / 9 cas, 8 764 assertions** (5 CPU, 4 GPU sur OpenGL et Vulkan, validation 0) ; suites voisines (`renderer/gi*`, `renderer/baked-lighting*`, `renderer/probe-volume`, `renderer/lightmap*`, `lightmap/*`, `assets/bake`, `apps/demo-lighting*`, `Demo launch options`) : 161 / 162 cas verts, 476 538 assertions, le seul rouge étant « M10bis-L12 bake of two volumes… » (cascades non rendues après la cuisson : le constructeur de déplacement de `GiBake` les oubliait), corrigé puis vert dans la série `M10bis-L12*` ; cas de l'API simple `M10-L6*`, `M10-L6b*`, `M10-L7 *`, `M10-L7b*`, `M10-L7d*` et lanceur : 53 / 53 cas, 10 631 assertions ; `make check` vert ; construction sans avertissement (`-Werror`). Suite complète et ASan : CI. Après les revues de la PR #148 (2026-12-12) : `-tc='M10bis-L12*'` **13 / 13 cas** (7 CPU, 6 GPU) sous llvmpipe et lavapipe de Mesa 25.2.8 (comme la CI ; 4 214 assertions par backend, 60 s et 54 s) ; GPU Intel : `-tc='M10bis-L12*,M10-L6*,GI*,Baked lighting*,M10bis-L10*,M10-L9*'` 37 / 37 cas, 112 710 assertions, et `-tc='M10-L7*,Demo launch options*,M10-L6b*,M10-L7b*,M10-L7d*'` 84 / 84 cas, 426 082 assertions ; suites `renderer/gi/grids` et `renderer/gi/scheduler` vertes ; démo `--scene lighting` identique à l'octet (une grille, `--baked-lighting on`, `--gi-volumes on`, OpenGL et Vulkan) ; `make check` vert |
| Documentation | Fait | `src/renderer/README.md` (« Éclairage global par sondes » : plusieurs grilles ; « Éclairage précalculé »), `docs/FORMATS.md` (plusieurs OGIV), `docs/02` REN-15 et REN-16, `docs/GAPS.md` G966 et G1170 à G1179, `docs/QUESTIONS.md` A154 ; site : `guides/rendu-3d/eclairage-global.md` (« Plusieurs grilles »), `guides/rendu-3d/eclairage-precalcule.md`, `reference/api-simple.md`, `reference/options-demo.md`, `reference/formats.md`, `interne/renderer.md`, journal `m10bis/l12-gi-grilles`. Preuve (2026-12-12, après la revue de la PR #148) : dans `site/`, `npm run -s build` construit 142 pages ; `npm run -s check-links` : 15 596 liens internes, aucun cassé ; `npm run -s check-anchors` : 3 140 liens avec ancre, aucun cassé ; `npm run -s check-etat` : à jour (Fait 74, Partiel 48, Absent 29) ; `npm run -s check-extraits` : 14 blocs, 99 lignes et 62 noms vérifiés ; `make check` vert |

Totaux de `docs/02` : inchangés (REN-15 et REN-16 restent Partiel).

## M10 bis lot L9 : transmission et volume (REN-12c, REN-38, G1101, G1160 à G1169, A153)

Branche `feat/M10bis-L9-transmission` (depuis `milestone/M10bis` 79e76757), 2026-12-12. Linux x64, g++ 13.3, Mesa 26.1.6, Intel Arc
(MTL, Xe KMD), OpenGL 4.6 et Vulkan 1.3. Périmètre : lot L9 de la proposition M10 bis (A139 Q2 : transmission avec réfraction en
M10 bis, REN-38 avancé de M13 ; A150 reco (b) : copie de la scène dans le groupe 0, transmission et épaisseur à la liaison 15).
Limites : G1160 à G1169 ; G171, G1020, G1101, G1102, G1137 mis à jour. Choix à confirmer : A153 (API simple proposée, non ajoutée).

| Fonction | État | Preuve |
| --- | --- | --- |
| Formules de réfraction (boîte à outils GLSL) | Fait | `shaders/include/orosmo/transmission.glsl` : `transmissionRay` (`refract` par la normale et `1/ior`, × épaisseur × échelle du modèle), `transmissionLod` (`log2(largeur) × rugosité × clamp(2·ior − 2, 0, 1)`), `transmissionUv`, `volumeAttenuation` (Beer-Lambert), `transmissionEnvBrdf` (Karis) ; références CPU de même nom dans `include/orosmo/renderer/transmission.hpp`. Cas « M10bis-L9 CPU reference: refraction offset (Snell), mip level…, Beer-Lambert… » (incidence normale sans déviation, loi de Snell à 45°, ior 1 sans déviation, échelle du modèle par axe, niveaux de mip, Beer-Lambert, coordonnées d'écran, réflectance de Karis dans [0, 1]) et « GLSL transmission functions match their CPU references » (compute, OpenGL et Vulkan) |
| Matériau PBR transmissif | Fait | `include/orosmo/renderer/material.hpp` : `PbrMaterialDesc::transmission`, `PbrParams::transmission`, `ior`, `thickness`, `attenuationDistance`, `attenuationColor` (bornes de Khronos vérifiées : `kInvalidArgument`), `PbrMap::kTransmission` (R) / `kThickness` (G) à la liaison 15, bits `kPbrTransmission`, `kPbrTransmissionMap`, `kPbrThicknessMap`, bloc de 160 octets, `blend()` = `kTransmission` ; `shaders/rhi/mesh_pbr.frag` : `transmittedLight` appelée une fois, sous `#ifdef OROSMO_PBR_TRANSMISSION` (`orosmoLightShadow` garde son appel unique, G1155). Cas « material: variant bits and defines, binding 15 shared…, texture budget, blend mode » |
| Copie de la scène et passe « transmission » (REN-38) | Fait | `SceneRenderer` : `transmission.copy` (copie de `scene.color` avec toute sa chaîne de mips, `generateMips`, groupe 0 liaison 12 `kTransmissionColorBinding`) et `transmission` (verres triés de l'arrière vers l'avant, profondeur testée, AOV en `Load`), déclarées seulement s'il y a un verre ; `transmissionDrawCount()`, `transmissionColor()`. Cas « a glass plate shows the opaque scene behind it shifted, tinted and blurred as the CPU reference (OpenGL and Vulkan) » : plaque inclinée devant un fond à deux couleurs, image du GPU comparée à un tracé CPU (rayon réfracté, mip, Beer-Lambert) : verre épais teinté **0,24 / 255** de moyenne, **0,50** au plus (4532 pixels, 234 montrent l'autre moitié du fond : décalage), parois minces 0,25 / 0,51, verre rugueux (dernier mip) 0,12 / 0,19 ; mêmes chiffres sous OpenGL et Vulkan ; ordre des passes vérifié ; sans verre : passes absentes et mêmes octets qu'avant |
| Rien ne change sans verre (règle 2) | Fait | cas « transmission 0 gives the material and the image of before, byte for byte; parameters are checked » (mêmes bits, mêmes defines, même image) ; démo `apps/demo/bin/release/<binaire> --api <opengl\|vulkan> --strict-backend --headless --ui off --shadows on --scene <default\|mixed\|valley\|anim> --capture <dir> --capture-frames 5` : les **8** `scene.png` identiques à l'octet à ceux de 79e76757 (`cmp`, binaire construit depuis `git archive 79e76757`) |
| glTF | Fait | `src/assets/render_model.cpp` (`pbrMaterialDesc` ; `setMaterial` sur les maillages mélangés, pour l'OIT) ; cas « a hand-written glTF with transmission, volume and ior (one texture for both maps) reaches the picture » (fichier écrit à la main, tampon base64 : bits, 7 textures, paramètres lus, passe présente, centre vert à travers le verre : 5, 73, 32 contre 0, 0, 0 opaque, OpenGL et Vulkan) |
| Fichiers d'objet → image | Fait | `src/app/simple.cpp` (`spawnLayeredShape`) ; cas « M10bis-L9 material.transmission, volume and ior of object files reach the picture (shape and mesh, JSON and .asset) » (`tests/app/simple_materials_advanced_tests.cpp`, OpenGL et Vulkan, sources et `.asset`) : sphère de verre contre sphère ordinaire **207 / 255**, verre teinté contre clair 173, modèle glTF en verre contre opaque 71 ; transmission 0 = même image qu'une sphère sans clé (0 / 255) ; passes et nombre de verres vérifiés |
| PBR mélangés dans l'OIT (G1101) | Fait | `SceneRenderer::drawMeshWith` (en `kWeightedBlended`, maillage PBR `kBlend` / `kPremultiplied` confié à la première `TransparentFeature`), `TransparentFeature::submit` (programme PBR `OROSMO_OIT` 1, 2, 3 par `SceneRenderer::pbrProgram`, taille de constantes poussées du pipeline). Cas « PBR blended materials go through the weighted blended OIT when it is on (G1101); sorted: the same as before » (plaque PBR `kBlend` : triée, rien n'est déposé dans la `TransparentFeature`, comme avant ; OIT : accumulée, passes `accumulate` et `resolve` présentes, **0 / 255** d'écart avec le tri pour une couche ; modèle glTF `BLEND` (`RenderModel`) aussi accumulé ; OpenGL et Vulkan) |
| Coût GPU (indicatif, G1168) | Mesuré | cas « indicative GPU cost of the transmission passes… » (1024 × 1024, sphère qui couvre une grande part de l'image devant un mur, image entière, la plus courte de 6 ; GPU partagé avec d'autres lots) : OpenGL sphère opaque **0,58 à 0,60 ms**, verre **1,01 à 1,02 ms** (+0,41 à 0,44), verre dépoli 0,99 ms ; Vulkan 0,64 à 0,65, 1,38 à 1,39 (+0,73 à 0,75), 1,36 à 1,37 ms (deux passages) |
| Changement de scène préparé (G1155) | Mesuré | `-tc='API-27 a heavy scene*'`, trois passages alternés avec le même test construit depuis 79e76757 (machine chargée par d'autres lots : charge 7 à 18) : changement préparé OpenGL **384, 410, 368 ms** (avant le lot : 385, 374, 474), Vulkan **215, 213, 230 ms** (avant : 216, 237, 241) ; changement sans préparation OpenGL 893 à 980 ms (avant : 857 à 1110), Vulkan 748 à 773 ms (avant : 699 à 790). Aucun écart dû au lot (programmes sans verre inchangés : `transmittedLight` et les sorties OIT sont sous `#ifdef`). Le cas échoue parfois des deux côtés sous cette charge (une image au-dessus de la moitié du changement : 3e passage d'avant ; deux passages sur trois d'une première série d'après, plus chargée : 560 à 735 ms sous OpenGL) |
| Images avant / après | Fait | `OROSMO_TEST_DUMP=<dossier> apps/demo/bin/tests/tests -tc='M10bis-L9 indicative*'` : `<api>-transmission-{opaque,glass,tinted-glass,frosted-glass}.png` (384 × 384, même caméra ; OpenGL et Vulkan donnent les mêmes octets) ; site : `site/src/assets/captures/materiaux-transmission.webp`, `site/src/assets/journal/m10bis/l9-verre-*.webp`. Pas d'option de la démo (A153 point 6, G1167) |
| Règles 2, 4, 7, 10, 11 | Fait | image inchangée sans verre (ci-dessus) ; aucun appel d'API graphique hors de `src/rhi/<backend>/` (`make check`) ; aucun changement de `docs/03`, du RHI ni des couches, ajouts d'interface listés dans A153 ; `core::Result` ; nombre de textures lu dans `Capabilities` (20 au plus, G1137) |
| Tests et contrôles | Fait | `-tc='M10bis-L9*'` : **9 / 9 cas** (1333 assertions ; suites `renderer/transmission` 2 cas, `renderer/transmission/gpu` 6 cas, `app/simple/gpu` 1 cas) ; avec `M10bis-L8*` : 24 / 24 (3492 assertions). Suites voisines : `assets/gltf`, `assets/material_ext`, `assets/object_*`, `assets/pbr*`, `assets/render_model*`, `renderer/blend-mode`, `renderer/gi/gpu`, `renderer/graph-cache`, `renderer/ibl`, `renderer/lightmap/gpu`, `renderer/materials-advanced*`, `renderer/oit`, `renderer/render_graph`, `renderer/shader*`, `renderer/scene`, `renderer/transparency`, `renderer/transparent-shadow`, `rhi/shader`, `rhi/backend/shader` : 212 / 213 cas (42 440 assertions) ; l'échec (« RenderModel: … instance », `tests/assets/pbr_tests.cpp` : le groupe d'une instance ignoré parce que `RenderModel` posait le matériau sur tous les maillages) est corrigé (matériau posé sur les seuls maillages mélangés, G1165), puis `assets/pbr*`, `assets/render_model*`, `renderer/transmission*`, `renderer/oit`, `renderer/transparency` : **35 / 35** (6490 assertions) ; `app/simple` et `app/simple/gpu` (fichiers `simple_materials_advanced`, `simple_transparency`, `simple_light`, `simple_tests`) : **84 / 84** (6540 assertions) ; `anim/crowd`, `app/crowd-shadows/gpu` et le début d'`app/simple/gpu` : 128 cas verts avant l'arrêt par ma limite de temps (`timeout`, pendant une cuisson de lightmap, M10-L7c7 ; non relancé) ; validation Vulkan et `GL_KHR_debug` à 0 (`expectNoValidationErrors` dans chaque cas GPU) ; `make check` vert (415 fichiers, 0 violation de couche, 0 infraction d'isolation, 185 en-têtes autonomes) ; site : `etat`, `build` (142 pages), `check-links`, `check-anchors`, `check-etat`, `check-extraits` verts ; suite complète et ASan + UBSan laissées à la CI (règle du 2026-12-09) |
| Documentation | Fait | `src/renderer/README.md` (« Transmission et volume »), `src/assets/README.md`, `docs/FORMATS.md`, `docs/02` REN-12, REN-37, REN-38, REN-40, `docs/GAPS.md` G1160 à G1169 (G171, G1020, G1101, G1102, G1137), `docs/QUESTIONS.md` A153 ; site : `guides/rendu-3d/materiaux-pbr.md` (« Transmission et volume (verre) »), `guides/rendu-3d/transparence.md`, `guides/contenus/objets-et-groupes.md`, `guides/contenus/gltf.md`, `reference/formats.md`, `reference/en-tetes.md`, `interne/renderer.md`, journal `m10bis/l9-transmission.mdx` |

## M10 bis lot L13 : TAAU maison (REN-20c, G1052, A147, G1115 à G1119)

Branche `feat/M10bis-L13-taau` (depuis `milestone/M10bis`), 2026-12-11. Linux x64, g++ 13.3, Mesa, Intel Arc (MTL, Xe KMD), OpenGL
4.6 et Vulkan 1.3. A139 Q6 (TAAU en fin de M10 bis) ; G1052 fermé (avec le TAAU) ; trois ajouts d'interface proposés et appliqués
(A147, à confirmer). **REN-20 reste Partiel** (API simple, place avant les post-traitements HDR : G1115 à G1119).

| Fonction | État | Preuve |
| --- | --- | --- |
| Mode « taau » | Fait | `include/orosmo/renderer/taau.hpp`, `src/renderer/taau.cpp`, `shaders/rhi/post/taau_resolve.frag` (`TaauUpscaleMode` : `create`, `validate`, `execute`, `shutdown`, `setSettings`, `stats`, `lastFrameReset`, `historySize`, `readHistoryInfo` ; `TaauSettings`, `TaauStats`, `taauJitterSequenceLength`, `taauSampleOffset`, `taauSampleWeight`, `enableTaau`) ; RCAS facultatif réutilisé de FSR1 (`fsr1_rcas.frag`) |
| Jitter selon l'échelle | Fait | suite `renderer/taau`, cas « jitter sequence length grows as 1/scale^2… » : ceil(8 / s²) dans [8, 64] (1 → 8, 0,77 → 14, 0,67 → 18, 0,5 → 32, 0,25 → 64), décalage de l'échantillon (signe du repère A26), poids exp(−2,29 d²), 7 réglages refusés ; suite `renderer/taau/gpu`, cas « the renderer's Halton jitter follows the scale… » : `jitterSequenceLengthInUse` = 32, 14, 8 aux échelles 0,5, 0,77, 1 ; toutes les phases d'une période distinctes, période exacte, amplitude ≤ ½ pixel de rendu |
| Échelle 1 et règle 2 | Fait | même cas : à l'échelle 1 le TAAU s'exécute (`runsAtNativeScale`, frameWidth = sortie, jitter non nul) ; TAAU enregistré mais `bilinear-blit` actif : image identique à l'octet à celle d'un renderer sans TAAU, à l'échelle 1 et à 0,5, sans jitter |
| Historique gardé au changement d'échelle (G1052) | Fait | cas « (G1052): the history at output size is kept when the scale changes… » : 24 images à 0,5 puis 0,77 → 1 → 0,6 : aucune réinitialisation (`historyResets` = 1), une seule allocation, `renderSizeChanges` = 3, poids moyen accumulé **8,34 → 9,14 → 10,51 → 11,00** (jamais reparti de ~1) ; `resetTemporalHistory` : historique ignoré une image (poids < 2) ; sortie redimensionnée : historique refait |
| Convergence | Fait | cas « TAAU converges… » (mire 128 × 96, damier et deux losanges, scène fixe), erreur absolue moyenne (0–255) face à une référence suréchantillonnée 4 × 4 (rendu 512 × 384 moyenné) : bilinéaire 50 % **5,26**, FSR1 50 % **4,05**, TAAU 50 % première image 5,36, **TAAU 50 % après 64 images 2,74 (OpenGL) / 2,73 (Vulkan)**, rendu plein écran sans anticrénelage 4,10. Seuils du test : TAAU < 0,75 × bilinéaire, < FSR1, < première image, < 3,5 |
| Vulkan et OpenGL proches | Fait | même cas : écart absolu moyen entre les images TAAU des deux backends **0,06 à 0,19** (seuil 1,5) |
| Rejet | Fait | cas « TAAU rejects the history… » : 32 images rouges puis vertes : avec l'écrêtage (défaut) vert dès la première image (r ≤ 3, g ≥ 252) ; sans écrêtage l'historique est gardé (r = 254) ; `resetTemporalHistory` : vert. Objet blanc qui glisse sur un fond gris (≈ 4,5 pixels de sortie par image), sans écrêtage : pixels fantômes derrière l'objet **0** avec le rejet par le mouvement contre **105** sans |
| Validation | Fait | `expectNoValidationErrors` sur chaque cas GPU (couches Vulkan et `GL_KHR_debug`) : 0 |
| Option de la démo | Fait | `--upscale` (bilinear, fsr1 ou taau), `--render-scale S` (`apps/demo/src/launch_options.cpp`, `resolveUpscale` : le TAAU remplace `--aa`, accepté avec `--instances` depuis la fusion de L10) ; suite « Demo launch options », deux cas |
| Coût (indicatif, G1119) | Mesuré | cas « TAAU GPU cost… » : passe `upscale` vers 1920 × 1080 (minuteries du graphe, moyenne de 8 images, scène HDR avec bloom et tonemapping, **GPU partagé avec d'autres lots**). OpenGL : échelle 0,5 bilinéaire 0,18 ms, FSR1 2,27, **TAAU 3,65**, TAAU + RCAS 3,83 ; 0,67 : 0,21 / 1,78 / **2,92** / 2,93 ; 0,77 : 0,22 / 1,36 / **2,72** / 2,77 ; échelle 1 : TAAU 2,93, + RCAS 3,25. Vulkan : 0,5 : 0,22 / 1,66 / **3,25** / 3,61 ; 0,67 : 0,21 / 1,95 / **4,01** / 4,29 ; 0,77 : 0,33 / 1,90 / **3,76** / 3,99 ; échelle 1 : TAAU 4,14, + RCAS 4,40 |
| Règles 4, 10, 11 | Fait | aucun appel graphique hors de `src/rhi/<backend>/` (`make check`) ; erreurs par `core::Result` ; `isSupported` lit `Capabilities::maxColorAttachments` (≥ 2) ; profondeur lue seulement si elle est échantillonnable |

Commandes (Linux) : construction sous le verrou (`make -j14 demo-test TEST_ARGS=--no-run=true`, sans avertissement) ; puis
`apps/demo/bin/tests/tests -ts='renderer/taau*'` (6 cas, 11 347 assertions, 0 échec), suites voisines
`-ts='renderer/fsr1*,renderer/dynamic-resolution*,Demo launch options' -tce='*GPU cost*'` (65 cas, 4 024 assertions, 0 échec) ;
`make check` vert. Suite complète et ASan à la CI. Images : `OROSMO_TEST_DUMP=<dossier> apps/demo/bin/tests/tests -ts='renderer/taau*'`
(`devlog_taau_*`, `taau_chart_*`) ; démo (`make all-release`) : `apps/demo/bin/release/Orosmo --api vulkan --headless --ui off --size 1280x720 --upscale taau
--render-scale 0.5 --capture <dossier> --capture-frames 64` (`ui.png` : image mise à l'échelle ; captures du journal, avec
`bilinear`, `fsr1` et la référence sans `--render-scale`). Autres cas voisins (`-tc='*pscal*,*frame generation*,*REN-19*,*advanced*'`) :
22 cas, 3 775 assertions, 0 échec.

## M10 bis lot L10 : instances, AOV, définitions GI et forward+, vues de debug (REN-21, REN-35, REN-41 ; G169, G170, G1140 à G1144)

Branche `feat/M10bis-L10-instances` (depuis `milestone/M10bis` à `061f4cf5`), 2026-12-11. Linux x64, g++ 13.3, Mesa 26.1.6 :
Intel Arc (MTL ; ANV et OpenGL 4.6 Iris), GPU partagé avec d'autres lots (coûts indicatifs). Choix d'architecture : A151 (à
confirmer). Les objets instanciés (`ObjectSet` + `InstanceRenderer`, `GpuDrivenFeature`) sont dessinés comme un maillage identique.

| Fonction | État | Preuve |
| --- | --- | --- |
| Mêmes image et AOV qu'un maillage identique | Fait | cas « M10bis-L10 an instance and an identical mesh give the same image and the same AOVs… » (suite `renderer/instances-aov/gpu`) : couleur + 7 AOV (mouvement, normales, matériau, identifiant, profondeur linéaire, émission, albédo), maillage seul / culling CPU / culling GPU, OpenGL et Vulkan, écart ≤ 2,5/255 (profondeur : relatif) ; identifiant 5 au centre, 0 au bord |
| Vecteurs de mouvement des instances (G169, G1032) | Fait | même cas : boîte déplacée de +1 en x, caméra orthographique (2 pixels par unité) : mouvement = 0,125 (rendu absolu, caméra fixe) et 0,0625 (rendu relatif à la caméra qui bouge de +0,5) sur les trois chemins. Code : `TransformTrack` (`include/orosmo/renderer/transform_history.hpp`, partagé avec `Mesh`), `InstanceAovData` / `GpuInstanceHistory` (`instance_batch.hpp`), `VisibilityOptions::motionFrame` (`object_set.hpp`), `mesh_instanced.vert` (`OROSMO_INSTANCE_HISTORY`), `gpu_cull.comp` (liaison 7) |
| GI par sondes et forward+ sur les instances | Fait | cas « M10bis-L10 instances read the GI probe volume and the forward+ clusters like meshes » : grille de sondes figée rouge (`GiFeature`, `setVolumeData`) : instance = maillage, différente de l'image sans GI ; forward+ à une lumière par cluster (deux lumières) : instance = maillage forward+, différente du forward. Code : `SceneDrawInfo::defines`, `InstanceRenderer::resolveProgram` |
| Vues de debug (G170) | Fait | cas « M10bis-L10 debug views (albedo, overdraw, wireframe, normals, motion, uv2) show instances like meshes » : couleur de la scène identique sur les trois chemins pour les six vues. Code : `debugViewReplacesProgram`, `applyDebugViewState`, `debug_view.frag` (`OROSMO_INSTANCED`) |
| Chemin GPU couvert, validation | Fait | aucun cas sauté (« GPU-driven path unsupported » absent) ; `expectNoValidationErrors` dans chaque cas : **4 / 4 cas, 82 594 assertions** (`apps/demo/bin/tests/tests -ts=renderer/instances-aov/gpu`) |
| Démo : `--aa taa` avec `--instances` | Fait | `resolveAntiAliasing` garde la demande ; cas « --aa taa with --instances is accepted since M10 bis L10… » (`Demo launch options`) ; capture `--instances 2000 --aa taa` : TAA appliqué, validation Vulkan 0 message |
| Rien ne change sans AOV | Fait | captures `demo-capture` (hud, shadows, 7 onglets sombres, light-widgets, framed-themes, hud Vulkan) et `--instances 2000` (OpenGL, Vulkan) : **identiques octet pour octet** à `061f4cf5` (`tools/compare_png.py`), sauf le texte « RSS » de la mémoire du HUD Vulkan (74 pixels) ; `--debug-view motion` identique (objets fixes) ; `normals`, `albedo` et `--aa taa` changent comme attendu (les instances y apparaissent) |
| Non-régression | Fait | suites `renderer/instancing`, `renderer/gpu-driven`, `renderer/aov`, `visibility/*`, `Demo launch options`, `renderer/aa`, `renderer/camera-effects*`, `renderer/forward-plus`, `anim/crowd`, `app/crowd-shadows/gpu`, `renderer/gi/gpu`, `renderer/lightmap/gpu`, `renderer/baked-lighting/gpu` : 183 cas verts, 76 857 assertions, 0 échec (passe coupée par le délai de 1 500 s dans `renderer/ssr`, relancée ensuite) ; `renderer/ssr*`, `renderer/shadows-gpu`, `shadows`, `app/crowd-shadows/gpu`, `anim/crowd`, `app/simple`, `app/simple/gpu`, `scene*` : 351 / 352 cas, 294 918 / 294 919 assertions. Le seul échec est un rapport de temps sur OpenGL (« API-27 a heavy scene… », `preparedChange < plainChange / 2`) qui échoue aussi sur `061f4cf5` : en alternance base / branche, ratios 0,49 et 0,67 (base) contre 0,49 et 0,55 (branche) : même dispersion avant et après le lot (GPU partagé). `make check` OK (couches, isolation, en-têtes, maths déterministes, jeu sans état) |
| Coût GPU (indicatif) | Mesuré | cas « M10bis-L10 GPU cost of the scene pass… » (10 000 instances, 256 × 256, quatre séries, GPU partagé) : passe de scène sans AOV / avec mouvement + normales + profondeur linéaire + identifiant : OpenGL CPU 1,1–2,3 / 1,3–2,2 ms (une série à 10,1), OpenGL GPU 0,9–2,3 / 1,2–3,5 ms, Vulkan CPU 1,2–4,0 / 2,0–4,8 ms, Vulkan GPU 1,3–3,6 / 1,2–4,3 ms : écart dans le bruit. Culling GPU : Vulkan 0,6–1,3 ms sans suivi, 1,2–1,9 ms avec ; OpenGL 2,7–4,4 / 1,8–5,1 ms |
| Documentation | Fait | `src/renderer/README.md` (« Instances : AOV, définitions et vues de debug »), `docs/02` REN-21, REN-35, REN-41, `docs/GAPS.md` (G169, G170, G918, G1032, G159 mis à jour ; G1140 à G1144), `docs/QUESTIONS.md` A151 ; site : guides `instancing-culling`, `rendu-gpu`, `debug-visuel`, `anticrenelage`, `post-traitement`, `demarrer/demo`, `reference/options-demo`, `reference/conventions-glsl`, `reference/en-tetes`, `interne/renderer` ; journal `m10bis/l10-instances` |

Limites : foules sans AOV (G1140), ni lightmap ni capture de GI pour les instances (G1141), capacités et plafond 2^24 de
l'historique (G1142), programmes imposés figés et API simple encore un dessin par forme avec les réflexions (G1143), coût et cas
limites du suivi GPU (G1144). Non vérifié ici : Windows, macOS, lavapipe, ASan (en CI).

Images (avant : `061f4cf5` ; après : cette branche ; même caméra) : `site/src/assets/journal/m10bis/l10-instances-normales-*.webp`
(`--instances 2000 --debug-view normals`), `l10-instances-taa-*.webp` (`--instances 2000 --aa taa`, détail ×2).

## M10 bis lot L8 : vernis, tissu et parallaxe (REN-12b, G1135 à G1139, A150)

Branche `feat/M10bis-L8-clearcoat-sheen-pom` (depuis `milestone/M10bis` f80a322f), 2026-12-11. Linux x64, g++ 13.3, Mesa (Intel Arc,
MTL), OpenGL 4.6 et Vulkan 1.3. Périmètre : lot L8 de la proposition M10 bis, choix techniques d'A139 acceptés (vernis GGX F0 0,04 ;
tissu Charlie à albédo analytique, `ibl.cpp` non touché ; POM linéaire + sécante sans *pixel depth offset* ; budget de textures Q4).
Limites : G1135 à G1139 ; G1020 et G1022 mis à jour. Question ouverte : A150 (API simple, liaisons du groupe 1 pour L9).

| Fonction | État | Preuve |
| --- | --- | --- |
| BRDF de vernis et de tissu, POM (boîte à outils GLSL) | Fait | `shaders/include/orosmo/pbr.glsl` : `clearcoatFresnel`, `brdfClearcoat`, `distributionCharlie`, `visibilityCharlie`, `brdfSheen`, `sheenAlbedo`, `sheenAlbedoScaling` ; `shaders/include/orosmo/parallax.glsl` : `parallaxOcclusionUv`. Cas « M10bis-L8 clearcoat (CPU reference)… » (F0 0,04, albédo du lobe ≤ 1 : 0,31 à 1,00, base blanche sous vernis ≤ 1), « …sheen (CPU reference)… » (D normalisée, V dans [0, 1], albédo ajusté contre l'intégrale : écart max **0,032**, 0,026 pour n·v ≥ 0,1), « GLSL clearcoat, sheen and parallax functions match their CPU references » (compute, OpenGL et Vulkan, 42 valeurs ; nombre de pas du POM selon l'angle, décalage d'UV) |
| Matériau PBR avec les trois extensions | Fait | `include/orosmo/renderer/material.hpp` : `PbrMap::kClearcoat` … `kHeight` (liaisons 9 à 14, `pbrMapBinding`), `PbrParams::clearcoat`, `clearcoatRoughness`, `clearcoatNormalScale`, `sheenColor`, `sheenRoughness`, `heightScale`, `parallaxMinSteps`, `parallaxMaxSteps` (vérifiés : `kInvalidArgument`), `PbrMaterialDesc::clearcoat`, `sheen`, bits `kPbrClearcoat` … `kPbrSheenRoughnessPacked` ; `shaders/rhi/mesh_pbr.frag` : le vernis reçoit les lumières directes (`layerLight`) et les réflexions de l'environnement (IBL préfiltrée et sondes de réflexion de la GI, `coatEnvironment`), pas l'éclairage diffus ; le tissu reçoit les lumières directes et l'irradiance diffuse (ambiante, grille GI, lightmap, irradiance IBL : `layerDiffuse`). Cas « spheres with clearcoat and with sheen are drawn as the CPU reference shades them » (96 × 96, 5 matériaux, OpenGL et Vulkan) : écart moyen **0,25 / 255**, max **1,5 / 255** ; « clearcoat and sheen receive the IBL environment like the base » : vernis 54 (attendu 53,3), tissu 54 (attendu 53,0) / 255 |
| Parallaxe | Fait | cas « parallax: an inclined view of a plane shifts its UV as the CPU reference; depth 0 gives the image without parallax » (OpenGL et Vulkan) : décalage d'UV = référence CPU à **1 texel** près sur 2156 pixels, profondeur 0 = mêmes octets que sans carte |
| Rien ne change sans les extensions (règle 2) | Fait | cas « a material without the extensions keeps the variant bits, defines and parameter block of before » ; « no regression… byte for byte » (extensions éteintes : mêmes octets ; vernis et tissu neutres : **0 / 255**) ; démo `apps/demo/bin/release/Orosmo --api <opengl\|vulkan> --strict-backend --headless --ui off --shadows on --scene <default\|mixed\|valley\|anim> --capture <dir> --capture-frames 5` : les **8** `scene.png` identiques à l'octet à ceux d'avant le lot (`cmp`) |
| Limite de textures (A139 Q4) | Fait (simulée, G1137) | `rhi::Capabilities::maxSampledTexturesPerStage` (OpenGL `GL_MAX_TEXTURE_IMAGE_UNITS` = 32 ; Vulkan min(images, échantillonneurs)) ; `pbrSampledTextureCount`, `fitPbrTextureLimit`, `PbrShaderCache::setSampledTextureLimit` ; foules (`src/anim/crowd.cpp`). Cas « texture budget… » (12 avant L8, 18 avec tout, 16 avec canaux partagés) et « texture limit simulated… » (limite 10 : sans normale du vernis, 9 : sans parallaxe ; même image que le matériau sans ces cartes ; un avertissement) |
| glTF | Fait | `src/assets/render_model.cpp` (`pbrMaterialDesc`) ; cas « a hand-written glTF with clearcoat and sheen (shared channels, like the Khronos samples) » (fichier écrit à la main, tampon base64 : bits « packed », 7 textures, paramètres lus, image changée ; pas d'exemple de Khronos dans le dépôt) |
| Fichiers d'objet → image | Fait | `src/app/simple.cpp` (`Scene::spawnFile` → `spawnLayeredShape`, `spawnPbrShape`) ; cas « M10bis-L8 material.clearcoat, sheen and parallax of object files reach the picture (shape and mesh, JSON and .asset) » (`tests/app/simple_materials_advanced_tests.cpp`, OpenGL et Vulkan, sources et `.asset`) : sphère vernie, sphère en velours, plan avec parallaxe, modèle glTF avec tissu, chacun différent de sa version neutre (écart max 108 à 184 / 255) |
| Coût GPU (indicatif, G1139) | Mesuré | cas « indicative GPU cost of each extension… » (1024 × 1024 couverts par un sol, deux lumières, plus court de 6 images, plus court de 4 passages ; GPU partagé, un même cas varie jusqu'à ×5) : OpenGL sans extension **0,53 ms**, vernis 0,60, tissu 0,77, vernis + tissu 0,79, parallaxe 0,70, les trois 1,00 ; Vulkan 0,66, 0,77, 0,93, 1,04, 0,78, 2,81 ms |
| Images du journal | Fait | `OROSMO_TEST_DUMP=<dossier>` sur le cas de coût : sphères (sans, vernis, tissu, les deux) et sol de briques (sans, avec parallaxe), même caméra (Vulkan, 384 × 384) ; site : `site/src/assets/captures/materiaux-*.webp`, `site/src/assets/journal/m10bis/l8-*.webp` |
| Règles 2, 4, 7, 10, 11 | Fait | image inchangée sans extension (ci-dessus) ; aucun appel d'API graphique hors de `src/rhi/<backend>/` (`make check`) ; une capacité de plus, aucun ajout d'architecture (A150 posée pour la suite) ; `core::Result` ; limite lue dans `Capabilities` |
| Tests et contrôles | Fait | `-tc='M10bis-L8*'` : **15 / 15 cas** (2159 assertions ; suites `renderer/materials-advanced` 4 cas, `renderer/materials-advanced/gpu` 8 cas, `app/simple/gpu` 2 cas, `assets/material_ext` 1 cas ; après la revue CodeRabbit de #132 : hauteurs hors de [0, 1] bornées et décalage jamais au-delà du segment parcouru, couche sans effet sur le chemin des formes ordinaires, carte de hauteur rangée par contenu — le cas échoue avec l'ancienne clé —, partage RGB/A du tissu gardé dans le `.asset`) ; après la revue, suites `assets/material_ext`, `assets/render_model*`, `assets/pbr*`, `assets/object*`, `app/simple`, `renderer/shader-toolbox` : 104 / 104 cas (21 323 assertions) ; suites voisines `anim/crowd`, `app/crowd-shadows/gpu`, `assets/gltf`, `assets/material_ext`, `assets/pbr*`, `assets/render_model*`, `renderer/gi/gpu`, `renderer/ibl`, `renderer/lightmap/gpu`, `renderer/shader*`, `rhi/shader`, `rhi/backend/shader`, `app/simple` : **123 / 123 cas** (28 243 assertions) ; validation Vulkan et `GL_KHR_debug` à 0 (`expectNoValidationErrors` dans chaque cas GPU) ; `make check` vert ; suite complète et ASan + UBSan laissées à la CI (règle du 2026-12-09) |
| Documentation | Fait | `src/renderer/README.md` (« Vernis, tissu et parallaxe »), `src/assets/README.md`, `src/rhi/README.md`, `docs/FORMATS.md`, `docs/02` REN-12, `docs/GAPS.md` G1135 à G1139 (G1020, G1022), `docs/QUESTIONS.md` A150 ; site : `guides/rendu-3d/materiaux-pbr.md`, `guides/contenus/objets-et-groupes.md`, `guides/contenus/gltf.md`, `reference/formats.md`, `reference/en-tetes.md`, `interne/renderer.md`, `interne/rhi.md`, journal `m10bis/l8-vernis-tissu-parallaxe.mdx` |

## M10 bis lot L11 : ombres restantes, fondu entre cascades, ombres de contact, cache des cascades (REN-08, G156, G1145 à G1149)

Branche `feat/M10bis-L11-ombres-restantes` (depuis `milestone/M10bis` à `061f4cf5`), 2026-12-11. Linux x64, g++ 13.3, Mesa 26.1.6,
Intel Arc (ANV ; OpenGL 4.6 Iris), GPU partagé avec d'autres lots. A139 ne dit rien de L11 : options de la démo seulement, API simple
proposée en A152 (avec le choix de la profondeur relue). Fondu et contact éteints par défaut ; le cache des cascades est actif par
défaut (`cascadeCacheTexels = 32`) et ne change aucun octet des images comparées.

| Fonction | État | Preuve |
| --- | --- | --- |
| Cache des cascades qui suit la caméra (G156) | Fait | `include/orosmo/renderer/shadows.hpp` : `cascadeCacheOffset`, `cascadeCacheCell`, `cascadeCacheStrips`, `cascadeStripView`, `cascadeCacheDepthBias`, `cascadeCacheCopyDepth`, `TileRect` ; `ShadowFeature::prepare` (ancre, cellule, recopie décalée, bandes), `shadow_tile.frag` (copie décalée) ; `ShadowSettings::cascadeCacheTexels`, `ShadowStats::cacheShifts`, `stripRedraws`. Cas « M10bis-L11 cascade cache (G156)… » (OpenGL et Vulkan) : 10 images de glissement sous-texel, cellule 32 : **0 redessin de la géométrie fixe** (13 recopies décalées, 13 vues avec bandes) contre 13 avec la cellule 0 (comportement d'avant) ; image **identique octet pour octet** à un dessin complet (mode Dynamic) et à la cellule 0 ; au-delà de la cellule, une nouvelle ancre puis de nouveau des recopies. CPU (suite `renderer/shadow-cascades`, 3 cas, 43 639 assertions) : décalages entiers (pixels à 0,02 près, profondeur à 10⁻⁵), bandes couvrant exactement les pixels sans source (décalages −6 à 6), cellule contenant toute vue de la cellule |
| Fondu entre cascades | Fait | `ShadowSettings::cascadeBlend` (0 à 0,5), `cascadeParams[c].w`, `cascadeMoving[c].params.w` ; `orosmoCascade`, `orosmoMovingCascade`, `orosmoBlendWeight` (`shadow_receiver.glsl`). Cas « M10bis-L11 cascade blending… » : sol plat, bord d'ombre parallèle à la colonne, frontière des cascades à 0,5 à 1,5 texel du bord ; plus grand saut d'une rangée à l'autre : **PCF 127 → 29, PCSS 133 → 29, deux résolutions 127 → 29** (fondu 0,2), OpenGL et Vulkan ; hors des zones de fondu, mêmes valeurs |
| Ombres de contact | Fait | `ShadowSettings::contactShadows`, `contactLength`, `contactSteps`, `contactThickness` ; `ShadowFeature::shaderDefines` (`OROSMO_CONTACT_SHADOWS`), passe `shadow.contact.depth` (`recordContactDepth`), liaison `kContactDepthBinding` (15, groupe 0), `updateContactView` (reprojection vers l'image précédente), `orosmoContactShadow` ; `ShadowStats::contactShadows`. Cas « M10bis-L11 contact shadows… » (vrai `mesh.frag` par `receiverProgramWith(shaderDefines())`, pavé qui n'est pas caster) : sol devant le pavé **255 → 41** (deux points), sur le côté et plus loin inchangés (±1) ; éteintes : aucune ombre ; sans profondeur échantillonnable : refusées (avertissement), image inchangée ; validation à 0 |
| Non-régression par défaut | Fait | Démo de `061f4cf5` et de la branche (binaires debug), 10 captures `scene.png` comparées (OpenGL et Vulkan × `--ui hud`, `--shadows on`, `--shadow-quality high`, `--scene valley --shadows on --post full`, `--scene mixed --shadows on --transparent-shadow dithered`) : **0 pixel d'écart** ; `ui.png` de `--ui hud` diffère comme entre deux lancers du même binaire (texte des temps) ; sans `OROSMO_CONTACT_SHADOWS`, le récepteur est le même calcul. Cas existant « ShadowFeature cache: nothing redrawn when nothing moves… » : déplacement de la caméra porté de 1 à 8 m (au-delà de la cellule) |
| Coût GPU indicatif | Mesuré | Cas « M10bis-L11 GPU cost… » (1280 × 720, sol et 169 pavés casters, soleil 4 cascades, minuteries du profileur ; GPU partagé, trois séries très bruitées) : passe de scène 4,9 à 10,5 ms sans rien ; fondu 0,1 : +0 à +1,4 ms ; ombres de contact 12 pas : +3 à +11 ms, 24 pas : +6 à +17 ms ; recopie de la profondeur 0,45 à 1,3 ms. À remesurer au repos (G1149, L15) |
| Démo | Fait | `--contact-shadows on` (ou `off`), `--cascade-blend F` (`apps/demo/src/launch_options.cpp`, `main.cpp`, `Game.cpp` : `setDepthAsTextureEnabled(true)` avec les ombres de contact) ; `--shadows on --contact-shadows on --cascade-blend 0.1` : Vulkan, validation 0 message |
| Tests et contrôles | Fait | `apps/demo/bin/tests/tests -ts='renderer/shadow-cascades*'` : **8 / 8 cas, 47 053 assertions** (3 CPU, 5 GPU sur OpenGL et Vulkan, dont celui des images du journal : `OROSMO_L11_IMAGE_DIR=…`) ; cas « launch options parse --contact-shadows and --cascade-blend… » vert ; suites voisines (`renderer/shadow*`, `shadows*`, `renderer/pcss`, `renderer/transparent-shadow`, `transparent-shadow`, `app/crowd-shadows/gpu`, `Demo launch options`, `renderer/area-light`) : 123 / 124 cas, le seul rouge étant le cas des ombres de contact lancé pendant une modification du shader (binaire et shader désaccordés), vert ensuite dans la série ci-dessus ; `make check` vert ; construction sans avertissement (`-Werror`). Suite complète et ASan : CI |
| Documentation | Fait | `src/renderer/README.md` (« Ombres restantes »), `docs/02` REN-08 (Partiel → Fait), `docs/GAPS.md` G156 mis à jour, G1145 à G1149, `docs/QUESTIONS.md` A152 ; site : `guides/rendu-3d/ombres.md`, `reference/options-demo.md`, `interne/renderer.md`, `projet/etat.md`, journal `m10bis/l11-ombres-restantes` |

Totaux de `docs/02` : Fait +1 (REN-08), Partiel −1 (`site/src/data/etat.json` : Fait 73, Partiel 49, Absent 29).

## M10 bis lot L7 : tracé de rayons logiciel sur GPU et `RayTracingScene` (EXT-03b, G1105 à G1114)

Branche `feat/M10bis-L7-rt-logiciel` (depuis `milestone/M10bis` à `c590b29c`, qui contient L1 et L7c-3), 2026-12-11. Linux x64,
g++ 13.3, Mesa 26.1.6 : Intel Arc (MTL, ANV ; OpenGL 4.6 Iris) et lavapipe (llvmpipe, LLVM 20.1.2). Périmètre : lot L7 de M10 bis
(A139 Q10 et Q11, acceptées le 2026-12-11) ; aucune question nouvelle (pas d'A146). Rien n'est branché dans le moteur, la démo ou
l'application (G1110) : sans `RayTracingScene`, rien ne change.

| Fonction | État | Preuve |
| --- | --- | --- |
| BVH partagé à deux niveaux, aplati pour le GPU | Fait | `include/orosmo/renderer/ray_tracing_bvh.hpp`, `src/renderer/ray_tracing_bvh.cpp` : `RayTracingBvh` (`addMesh`, `setInstances`, `nodes`, `triangles`, `instances`, `header`, `closestHit`, `anyHit`), `RayTracingGpuInstance` (112 octets), `RayTracingGpuHeader`, `validateRayTracingTransform`, `rayTracingRows` ; un BVH par maillage (le `TriangleBvh` de L7c-3, même SAH) et un BVH de boîtes au-dessus des instances (`buildBoxBvh`, `triangle_bvh.hpp`, même construction : `buildNodes` partagé) ; sommes de contrôle des lightmaps inchangées (`lightmap/tracer` 17 / 17) |
| Déterminisme | Fait | cas « EXT-03: the two-level BVH is deterministic… » (suite `raytracing/bvh`) : mêmes octets deux fois, somme FNV-1a figée `0x8d105cd1a12f780f` (317 nœuds, 313 triangles, 40 instances, profondeur de TLAS 8) ; `tools/check_deterministic_math.py` couvre les deux fichiers (OK) |
| `ray_query.glsl` : une interface, deux implémentations | Fait | `shaders/include/orosmo/ray_query.glsl` : `rtTraceClosest`, `rtTraceAny`, `RtHit` (t, instance, id, géométrie, primitive, barycentriques, triangle), `rtHitPosition`, `rtHitNormal` ; `OROSMO_RT_HARDWARE` (`GL_EXT_ray_query`, `rtScene`) ou `OROSMO_RT_SOFTWARE` (parcours en SSBO, pile bornée `ORO_RT_STACK_SIZE` = 64) ; liaisons `ORO_RT_SET`, `ORO_RT_BINDING` + 0 à 3 |
| `RayTracingScene` et `RayTracingFallback` | Fait | `include/orosmo/renderer/ray_tracing_scene.hpp`, `src/renderer/ray_tracing_scene.cpp` : `create`, `addMesh`, `addInstance`, `setTransform`, `setInstance`, `removeInstance`, `commit`, `shaderDefines`, `appendBindings`, `bindingsRevision`, `stats` ; `chooseRayTracingMode` lit `Capabilities` (`rayQuery`, `accelerationStructure`, `compute`, `maxStorageBufferBindings`) ; `kSoftware`, `kDisable`, `kCustom` ; cas « EXT-03: the ray tracing mode follows Capabilities… » (capacités simulées) et « EXT-03: kDisable and kCustom build nothing… » |
| Logiciel GPU = référence CPU, OpenGL et Vulkan | Fait | cas « EXT-03: the software path in compute matches the brute-force reference… » (suite `renderer/raytracing`) : scène et rayons de L1 ; OpenGL 4.6 et Vulkan : 3 183 / 3 200 rayons comparés, 358 hits ; après `setTransform` et `removeInstance` : 3 189 / 3 200, 415 hits ; égal aussi au parcours CPU du même BVH ; validation à 0 |
| Matériel = logiciel = référence | Fait | cas « EXT-03: hardware and software paths give the same hits… » : Vulkan ray query, mêmes 3 183 et 3 189 rayons, même point, triangle et barycentriques que le logiciel ; agrandissement de la TLAS (capacité 2 → 40, `bindingsRevision`) ; Intel Arc et lavapipe 256 bits |
| lavapipe 128 bits (G1095) | Fait (logiciel) / Sauté (matériel) | `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json LP_NATIVE_VECTOR_WIDTH=128` : 8 / 8 cas (37 796 assertions), chemin logiciel vert (3 183 / 358, 3 189 / 415, image), matériel « Skipped (G1095…) » ; `allowHardware = false` contourne le pilote (G1109) |
| Test visuel : ombres et occlusion ambiante par rayons | Fait | cas « EXT-03: shadows and ambient occlusion by rays… » : 320 × 200, 16 échantillons d'AO, soleil rasant ; 389 / 389 pixels ombrés plus sombres avec les rayons, 8 973 / 8 973 éclairés pas plus clairs ; images identiques entre `opengl-software`, `vulkan-software`, `vulkan-rq-hardware`, `vulkan-rq-software` (0 pixel au-delà de 24/255, écart moyen 0) ; `OROSMO_RT_IMAGE_DIR` écrit les PNG avant et après |
| Coût indicatif (aucun seuil) | Mesuré | Intel Arc, 16 142 triangles, 1,15 M rayons (primaires + ombre + AO × 16) : Vulkan logiciel 0,33 à 0,57 ms (primaires seuls), 2,0 à 3,2 ms (avec ombres et AO), 360 à 585 M rayons/s ; Vulkan matériel 1,35 ms et 17 à 17,4 ms, 66 à 68 M rayons/s (plus lent que le logiciel sur ce GPU et ce pilote, G1114) ; construction CPU 21 à 46 ms (maillages) ; OpenGL : horodatages inutilisables sur ce pilote (0,0006 ms), temps de soumission à relecture 0,9 à 1,4 ms ; lavapipe 256 : image logicielle 2 366 ms, matérielle 668 ms |
| Aucun changement sans la demande | Fait | aucun code du moteur, de la démo ou de l'application ne crée de `RayTracingScene` (`grep`) ; `TriangleBvh::build` donne les mêmes nœuds (`lightmap/tracer` 17 / 17, sommes inchangées) ; aucun shader existant n'inclut `ray_query.glsl` |
| Tests et contrôles | Fait | `apps/demo/bin/tests/tests -ts='renderer/raytracing,raytracing/bvh,rhi/raytracing,rhi/vulkan/raytracing,rhi/opengl/raytracing,lightmap/tracer'` : **34 / 34 cas, 153 643 assertions** (Intel Arc, OpenGL et Vulkan) ; lavapipe 256 (`ENGINE_TEST_BACKENDS=vulkan`, `-ts='renderer/raytracing,rhi/vulkan/raytracing'`) : 8 / 8 cas (73 296 assertions) ; `make all-debug` et construction des tests sans avertissement (`-Werror`) ; `make check` vert. Suite complète et ASan : CI |
| Documentation | Fait | `src/renderer/README.md` (« Tracé de rayons »), `docs/03` §14, `docs/02` EXT-03, `docs/GAPS.md` G1105 à G1114 ; site : `guides/avance/trace-de-rayons.md` (guide d'addon, images), `interne/renderer.md`, `interne/rhi.md`, `reference/conventions-glsl.md`, `reference/en-tetes.md`, `projet/etat.md` |

Images (avant : éclairage seul ; après : ombres et AO par rayons) : `Orosmo-rapports/images-nuit-2026-12-10/l7bis-rt/`
(`opengl-software`, `vulkan-software`, `vulkan-rq-hardware`, `vulkan-rq-software`, `comparaison-opengl-logiciel.png`) ;
copies WebP du site : `site/src/assets/captures/rt-logiciel-avant.webp`, `rt-logiciel-apres.webp`.

## M10 bis lot L5 : OIT pondéré (REN-40, G1100 à G1104)

Branche `feat/M10bis-L5-oit` (depuis `milestone/M10bis` c590b29c), 2026-12-11. Linux x64, g++ 13.3, Mesa (Intel Arc, MTL), OpenGL 4.6
et Vulkan 1.3. Périmètre : lot L5 de la proposition M10 bis (A139 Q9 acceptée : weighted blended seulement, désactivé par défaut).
Limites : G1100 à G1104. Nom d'API retenu : celui proposé, `setTransparencyMode` (`SceneRenderer`, `Game`), `TransparencyMode::kSorted` /
`kWeightedBlended` (API simple : `Sorted` / `WeightedBlended`).

| Fonction | État | Preuve |
| --- | --- | --- |
| `Capabilities::independentBlend` | Fait | `include/orosmo/rhi/capabilities.hpp` ; Vulkan : `features_.independentBlend` (`vk_device.cpp`, déjà vérifié par `createGraphicsPipeline`) ; OpenGL : vrai (`glBlendFuncSeparatei`, cœur 4.0) ; Metal : via MoltenVK (non vérifié, G1103). L'état de mélange par cible existait déjà (`ColorTargetState::blend`). Cas « capabilities describe the device… » (OpenGL : `independentBlend` vrai) ; vrai aussi sur Vulkan Intel Arc |
| OIT pondéré (accumulation, révélation, composition) | Fait | `include/orosmo/renderer/oit.hpp`, `src/renderer/oit.cpp` (`TransparencyMode`, `OitPasses`, `oitPassesFor`, `oitWeight`, `oitComposite`) ; `TransparentFeature` (`submit` : pipelines d'accumulation RGBA16F ONE/ONE et de révélation R16F ZERO/ONE_MINUS_SRC_COLOR ; passes `transparents.oit.accumulate`, `transparents.oit.revealage`, `transparents.oit.resolve`, `transparents.additive`) ; `shaders/rhi/mesh.frag` (`OROSMO_OIT` 1, 2, 3), `shaders/rhi/oit.glsl`, `shaders/rhi/oit_resolve.frag`. Poids : équation (7) de McGuire et Bavoil 2013, α · clamp(10 / (1e-5 + (\|z\|/5)² + (\|z\|/200)⁶), 0,01, 3000), z en espace vue |
| Désactivé par défaut, mêmes octets | Fait | `SceneRenderer::setTransparencyMode` (défaut `kSorted`) ; cas « REN-40 not enabled… » (OpenGL et Vulkan) : image par défaut **identique à l'octet** à celle d'un renderer neuf, une seule passe `transparents`, aucune passe d'OIT ; activé : l'image change ; remis à `kSorted` : de nouveau identique à l'octet. Suites voisines inchangées (ci-dessous) |
| Indépendance de l'ordre | Fait | cas « REN-40 crossing planes… » (128 × 128, trois plans de même centre qui se croisent, alpha 0,5, OpenGL et Vulkan) : trié, ordre de dépôt inversé → **87 / 255** d'écart (artefact de tri) ; OIT pondéré, ordre inversé → **1 / 255** (arrondi des demi-flottants, tolérance documentée : 1) |
| Composition | Fait | cas « REN-40 composition… » : une couche à alpha 1 (`kBlend`, `kPremultiplied`, `kTransmission`) = couleur opaque à **1 / 255** près ; une couche à 0,5 = `src × a + dst × (1 − a)` à 1 près ; deux couches parallèles (profondeurs 3 et 8, alphas 0,5 et 0,7) = référence CPU `oitComposite` à 2 près dans les deux ordres (poids GLSL = poids CPU) ; cas « REN-40 oitWeight… » (sans GPU) : formule de l'article à 1e-5 près, plafond, plancher, une couche = mélange exact, deux couches = moyenne pondérée |
| Repli sans independentBlend | Fait (simulé, G1103) | `oitPassesFor` : `independentBlend` faux → `kTwoPasses` (cas « REN-40 oitPassesFor… » avec une `Capabilities` simulée) ; `TransparentFeature::setOitPasses(OitPasses::kTwoPasses)` : cas « REN-40 fallback… » (OpenGL et Vulkan) : passe `transparents.oit.revealage` entre accumulation et composition, 6 dessins pour 3 objets, image **identique à l'octet** à celle d'une passe. Choix : deux passes plutôt qu'un refus, l'image reste la même (coût : géométrie dessinée deux fois) |
| Ordre des passes avec les autres modes | Fait | cas « REN-40 with depth writers and additives… » : `scene` < `transparents` (objets qui écrivent la profondeur, cachent l'OIT derrière eux) < `transparents.oit.accumulate` < `transparents.oit.resolve` < `transparents.additive` ; pixels attendus à 2 près |
| API simple | Fait (effet limité, G1101) | `Game::setTransparencyMode(TransparencyMode)`, `Game::transparencyMode()` (`include/orosmo/app/simple.hpp`, `src/app/simple.cpp`) ; cas « M10bis-L5 setTransparencyMode… » (`tests/app/simple_transparency_tests.cpp`, OpenGL et Vulkan) : `Sorted` par défaut, gardé jusqu'à `attach`, appliqué tout de suite après, rendu au défaut par `detach`, même image sans transparent. Les modèles glTF `BLEND` de l'API simple passent par `drawMesh`, pas encore par l'OIT (lot L9) |
| Coût GPU (indicatif, G1104) | Mesuré | cas « REN-40 GPU cost… » (640 × 360, 16 plans plein écran d'alpha 0,3, image entière, meilleur de 4, Intel Arc, GPU partagé avec d'autres lots) : OpenGL trié **0,45 ms**, OIT une passe **0,56 ms**, deux passes **0,79 ms** ; Vulkan trié **0,37 ms**, OIT une passe **0,52 ms**, deux passes **0,69 ms** |
| Images du journal | Fait | `OROSMO_TEST_DUMP=<dossier>` sur le cas des plans croisés (Vulkan, même caméra) : `Orosmo-rapports/images-nuit-2026-12-10/l5bis-oit/` (trié et OIT dans les deux ordres, paires avant/après) ; site : `site/src/assets/captures/transparence-oit.webp` |
| Règles 2, 4, 7, 10, 11 | Fait | rien ne change sans activation (cas ci-dessus) ; aucun appel d'API graphique hors de `src/rhi/<backend>/` (`make check`) ; aucun ajout d'architecture hors de `docs/03` (un plugin existant gagne des passes, une capacité de plus) ; erreurs par `core::Result` ; `independentBlend` lu dans `Capabilities`, jamais supposé |
| Tests et contrôles | Fait | suite `renderer/oit` : **8 / 8 cas** (1145 assertions) ; `M10bis-L5*` : 1 / 1 (44) ; suites voisines `renderer/transparency*`, `renderer/blend*`, `rhi/*` : **130 / 130 cas** (19 812 assertions) ; validation Vulkan et `GL_KHR_debug` à 0 ; suite complète et ASan + UBSan laissées à la CI (règle du 2026-12-09) |
| Documentation | Fait | `src/renderer/README.md` (« Transparence indépendante de l'ordre »), `src/rhi/README.md` ; site : `guides/rendu-3d/transparence.md` (OIT, poids, repli, coût), `reference/api-simple.md`, `interne/renderer.md` ; `docs/02` REN-40 ; `docs/GAPS.md` G1100 à G1104 |

## M10 bis lot L4b : FSR1, EASU + RCAS (REN-20b, G1050, G1080 à G1084)

Branche `feat/M10bis-L4b-fsr1` (depuis `milestone/M10bis`), 2026-12-10. Linux x64, g++ 13.3, Mesa, Intel Arc (MTL, Xe KMD), OpenGL
4.6 et Vulkan 1.3. A139 Q5 : port du code d'AMD (licence MIT). G1050 fermé ; **REN-20 reste Partiel** (API simple, options de la
démo, variantes 16 bits : G1080 à G1084). Aucune question ouverte (A143 non utilisée).

| Fonction | État | Preuve |
| --- | --- | --- |
| Mode « fsr1 » | Fait | `include/orosmo/renderer/fsr1.hpp`, `src/renderer/fsr1.cpp` (`Fsr1UpscaleMode` : `create`, `validate`, `upscale`, `shutdown`, `setSettings`, `easuConstants`, `constantUpdates`, `intermediate`, `intermediateAllocations` ; `Fsr1Settings` : `sharpness` en stops, défaut 0,2, `sharpen` ; `fsr1EasuConstants`, `fsr1RcasSharpness`, `enableFsr1`) |
| Shaders portés d'AMD, licence | Fait | `shaders/rhi/post/fsr1_common.glsl` (`ffx_a.h` : `ARcpF1`, `ASatF1`, `AMin3*`, `AMax3*`, `APrxLoRcpF1`, `APrxMedRcpF1`, `APrxLoRsqF1`), `fsr1_easu.frag` (`FsrEasuTapF`, `FsrEasuSetF`, `FsrEasuF`), `fsr1_rcas.frag` (`FsrRcasF`, alpha transmis) : en-tête MIT d'AMD (et de M. Drobot pour les approximations) dans chaque fichier ; `THIRD_PARTY_NOTICES.md` à la racine, copié dans le paquet (`mk/engine.mk`, cible du paquet) ; écarts du port en tête des shaders |
| Constantes (CPU) | Fait | suite `renderer/fsr1`, cas « EASU constants follow FsrEasuCon… » : con0 à con3 pour 960 × 540 → 1920 × 1080 et 1478 × 831 → 1920 × 1080, `fsr1RcasSharpness` (0 → 1, 1 → 0,5, 0,2 → 2^-0,2), quatre réglages refusés (`kInvalidArgument`) |
| Contours plus nets qu'en bilinéaire | Fait | suite `renderer/fsr1/gpu` (OpenGL et Vulkan, validation à 0), cas « at scale 0.5 and 0.77 the edges of a test chart are sharper than bilinear… » (mire 128 × 96 : damier et carré incliné) : gradient maximal de luminance **108 → 211** à 0,5 et **157 → 219** à 0,77 ; énergie des gradients par unité de variation 65 → 109 et 110 → 138 (mêmes valeurs sur les deux backends) |
| Image plate → plate | Fait | même cas : fond seul noir, (0,5 ; 0,25 ; 0,75) et blanc, échelles 0,5 et 0,77 : écart entre pixels 0, écart à la couleur de fond ≤ 1 |
| Règle 2 : échelle 1 et bilinéaire identiques | Fait | cas « at scale 1, and with the bilinear mode active, the image is identical to the byte » : FSR1 actif à l'échelle 1 (non exécuté, `constantUpdates` = 0) = image d'un renderer sans FSR1 ; de même après un passage à 0,77 ; FSR1 enregistré mais `bilinear-blit` actif à 0,5 = image du renderer sans FSR1 à 0,5, octet pour octet |
| Résolution dynamique | Fait | cas « with dynamic resolution: EASU constants are recomputed when the scale changes… » : échelles 0,5 → 0,77 → 0,6 → 0,5 par `DynamicResolution` : 4 calculs de constantes (aucun à échelle stable), con0 et con1 suivent la taille de rendu, une seule texture intermédiaire ; EASU seul (`sharpen = false`) ≠ EASU + RCAS ; réglage refusé sans effet ; intermédiaire libérée au changement de mode |
| Ordre dans l'image | Fait (rien à changer) | la passe `upscale` lit la scène par `readFinal` : après TAA, bloom, tonemapping, étalonnage, FXAA/SMAA, vignettage, avant l'interface, comme le recommande AMD ; cas de coût exécuté avec bloom et tonemapping |
| Coût (indicatif, G1084) | Mesuré | cas « FSR1 GPU cost… » : passe `upscale` vers 1920 × 1080 (minuteries du graphe, moyenne de 8 images, scène HDR tonemappée, **GPU partagé avec d'autres lots**), deux passages : bilinéaire 0,5 à 1,0 ms ; EASU seul 3,6 à 6,0 ms ; EASU + RCAS 5,4 à 7,7 ms en OpenGL, 6,2 à 9,2 ms en Vulkan, aux échelles 0,5, 0,67 et 0,77 |
| Images avant/après | Fait | `Orosmo-rapports/images-nuit-2026-12-10/fsr1-img/` : `devlog_fsr1_{bilinear,fsr1}_{50,77}_{opengl,vulkan}.png` (même caméra, même cadrage), `devlog_fsr1_native_*.png` (échelle 1), mires `fsr1_chart_*` |
| Règles 4, 10, 11 | Fait | aucun appel graphique hors de `src/rhi/<backend>/` (`make check`) ; erreurs par `core::Result` ; aucune capacité optionnelle utilisée (`textureGather` et `texelFetch` : GL 4.0+ et Vulkan 1.0) |

Commandes (Linux) : construction sous le verrou (`make -j14 all-debug`, puis `make -j14 demo-test TEST_ARGS=--no-run=true`, sans
avertissement) ; puis `apps/demo/bin/tests/tests -ts='renderer/fsr1*'` (5 cas, 2 968 assertions, 0 échec), suites voisines
`-ts='renderer/dynamic-resolution*,renderer/post*,post/*' -tce='*GPU cost*'` (20 cas, 18 117 assertions) et `-tc='*pscal*'`
(10 cas, 4 828 assertions), 0 échec ; `make check` vert (391 fichiers, 0 violation de couche, 0 infraction d'isolation, 175
en-têtes autonomes). Suite complète et ASan à la CI. Images : `OROSMO_TEST_DUMP=<dossier> apps/demo/bin/tests/tests
-ts='renderer/fsr1*'`.

## M10 bis lot L1 : accès au ray tracing matériel dans le RHI (EXT-03a, A139, G1015 à G1019)

Branche `feat/M10bis-L1-rhi-ray-query` (depuis `milestone/M10bis` = `milestone/M10` à `fb2b4b9c`), 2026-12-10. Linux x64,
g++ 13.3, Mesa 26.1.6 : Intel Arc (MTL, ANV) et lavapipe (llvmpipe, LLVM 20.1.2), Vulkan 1.3 ; OpenGL 4.6. Périmètre : lot L1 de la
proposition de M10 bis (questions A139 : **toutes les recommandations acceptées par l'auteur le 2026-12-11**, dont Q10, Q11 et les choix (a) à (e) du lot ;
mise à jour de `docs/03` §14 appliquée ; `milestone/M10bis` (L2, L3, L4, L6 et synchronisations de M10) fusionné dans la branche le
2026-12-11). Ray queries seulement (Q11).

| Fonction | État | Preuve |
| --- | --- | --- |
| API RHI des structures d'accélération | Fait | `AccelerationStructureHandle` (`include/orosmo/rhi/handle.hpp`) ; `AccelerationStructureDesc`, `AccelerationStructureGeometry`, `AccelerationStructureFlags`, `AccelerationStructureInstance`, `AccelerationStructureBuildMode`, `BufferUsage::kAccelerationStructureInput`, `BindingType::kAccelerationStructure`, `BindGroupEntry::accelerationStructure` (`types.hpp`) ; `Device::createAccelerationStructure`, `destroy`, `setTopLevelInstances`, `CommandEncoder::buildAccelerationStructure`, `DeviceDesc::enableRayQuery`, `DeviceStats::accelerationStructures`, `validateAccelerationStructureDesc`, `validateAccelerationStructureInstance` (`device.hpp`, `src/rhi/acceleration_structure.cpp`) |
| Validation sans GPU | Fait | suite `rhi/raytracing` (`tests/rhi/acceleration_structure_tests.cpp`) : descriptions valides, 17 refus (drapeaux exclusifs, champs de TLAS dans une BLAS et l'inverse, stride, format, décalages, nombres d'indices…), instance (id sur 24 bits : `kOutOfRange`, transform non fini, BLAS nulle) |
| Backend Vulkan | Fait | `src/rhi/vulkan/vk_acceleration.cpp` (tailles, stockage, scratch buffer aligné, tampon d'instances, construction et mise à jour en place entre deux `memoryBarrierAll`), `vk_device.cpp` (`createLogicalDevice` : extensions et fonctions seulement si demandées et toutes présentes ; VMA `BUFFER_DEVICE_ADDRESS` dans ce cas seulement ; `fillCapabilities`), `vk_pipelines.cpp` (réflexion, descripteurs `ACCELERATION_STRUCTURE_KHR`, réserves), `vk_encoder.cpp` (TLAS construite et BLAS vivantes au `setBindGroup`) |
| Ray queries en compute contre une référence CPU | Fait | cas « EXT-03: ray queries in compute match a brute-force CPU reference… » (suite `rhi/vulkan/raytracing`) : BLAS cube (indices 16 bits) + triangle non indexé non opaque, BLAS sphère (indices 32 bits, stride 16), 5 instances (rotation, échelle, id 0xFFFFFF, une masquée par le cull mask), 3 200 rayons orthographiques et perspective ; t, instance, géométrie, primitive, barycentriques égaux à Möller-Trumbore en double (3 183 rayons comparés, 358 hits ; les rayons à 2·10⁻³ d'une arête sont écartés) ; après déplacement et `kUpdate` de la TLAS : 3 189 comparés, 415 hits ; Intel Arc **et** lavapipe (`ENGINE_VULKAN_DEVICE=llvmpipe`) verts, validation Vulkan à 0 |
| Ray query dans un fragment | Fait | cas « EXT-03: a shadow ray query in a fragment shader » : rayon d'ombre vers le haut depuis le sol, cube de côté 2 ; pixels ombrés et éclairés conformes à la référence (hors 0,15 des bords), validation 0 |
| Refus et destruction différée | Fait | cas « EXT-03: Vulkan checks… » (trop d'instances, id 2²⁴, TLAS comme BLAS, limite du périphérique, tampon sans l'usage d'entrée, BLAS liée, TLAS jamais construite, TLAS avant sa BLAS, BLAS détruite : `kNotFound` à la liaison ; compteur et `pendingDestruction`) et « EXT-03: without enableRayQuery, Vulkan keeps ray queries off… » (capacités fausses, `kUnsupported` partout) |
| OpenGL et Metal : refus propre | Fait | `Device` refuse par défaut (`kUnsupported`) ; `GlDevice::createBuffer`, `createBindGroup`, `GlEncoder::buildAccelerationStructure` ; cas « EXT-03: OpenGL has no ray queries and refuses cleanly » (suite `rhi/opengl/raytracing`). Metal : pas de backend compilé, même refus par défaut |
| SPIR-V 1.4 par shader | Fait | `src/rhi/shader_compiler.cpp` `usesRayQuery`, `baseOptions` (Vulkan 1.2 / SPIR-V 1.4 seulement si le source prétraité active `GL_EXT_ray_query`), `ShaderReflection::rayQuery` ; cas « EXT-03: only shaders with GL_EXT_ray_query target SPIR-V 1.4… » (1.4 pour le shader à ray queries, 1.3 pour l'autre, même résultat par `ShaderCache`) ; `createShaderFromCompiled` refuse un shader à ray queries sans la capacité |
| Aucun changement sans la demande | Fait | `DeviceDesc::enableRayQuery` faux par défaut : `createLogicalDevice` active les mêmes extensions et `createAllocator` les mêmes drapeaux qu'avant ; aucun shader du dépôt n'active `GL_EXT_ray_query` (`grep`), donc tous gardent la même cible (SPIR-V 1.3) et la même traduction GLSL 430 ; `kCacheVersion` inchangé. Suites `rhi*` : 120 / 120 cas (16 203 assertions) |
| Capacités | Fait | `Capabilities::rayQuery`, `accelerationStructure`, `maxAccelerationStructureInstances`, `…Primitives`, `…Geometries` (Vulkan, avec la demande) ; `bufferDeviceAddress` reste faux (non exposé). CI sans le support (Mesa trop ancien) : les cas Vulkan s'arrêtent avec « Skipped (no hardware ray query on …) », même sous `ENGINE_TEST_REQUIRE_GPU` |
| Tests et contrôles | Fait | `apps/demo/bin/tests/tests -ts='rhi/raytracing,rhi/vulkan/raytracing,rhi/opengl/raytracing'` : 9 / 9 cas (11 971 assertions) ; `make check` vert (couches, isolation des API, en-têtes autonomes). Après la fusion de `milestone/M10bis` (2026-12-11) : `make all-debug` et la construction des tests sans avertissement (`-Werror`), mêmes 9 / 9 cas, `-ts='rhi*'` 120 / 120 cas (16 203 assertions), validation Vulkan à 0, `make check` vert. Suite complète et ASan : CI |
| Documentation | Fait | `src/rhi/README.md` et `src/rhi/vulkan/README.md` (« Structures d'accélération »), `docs/RHI.md`, `docs/ADD_A_BACKEND.md`, `docs/03` §14 mis à jour (A139 Q10 et choix (e), acceptés le 2026-12-11), `docs/02` EXT-03 → Partiel (`site/src/data/etat.json` régénéré), `docs/QUESTIONS.md` A139, `docs/GAPS.md` G1015 à G1019 ; site : `interne/rhi.md` (« Ray queries et structures d'accélération »), `guides/application/peripherique.md`, `interne/ajouter-un-backend.md`, `projet/etat.md` |
| CI Linux arm64 : lavapipe en 128 bits (G1095) | Contourné (test) | le job « Linux arm64 » plantait (SIGSEGV) dans le premier cas : llvmpipe y travaille en vecteurs de 128 bits (sous-groupes de 4) alors que le tri de lavapipe pour les constructions est réglé pour 8. Reproduit sur x64 avec le même exécutable, `VK_DRIVER_FILES=…/lvp_icd.json LP_NATIVE_VECTOR_WIDTH=128` : plante dès la construction de la BLAS du cube (seule, dans sa propre soumission) ; `=256` : 4 / 4 cas, mêmes 3 183 et 3 189 rayons comparés. Défaut du pilote (G1095) : `makeRayQueryDevice` saute les trois cas qui construisent sur `llvmpipe (…, 128 bits)` avec « Skipped (G1095…) » ; les autres pilotes gardent les mêmes vérifications |
| Repli logiciel, `RayTracingScene`, guide d'addon | Fait (lot L7) | section « M10 bis lot L7 » ci-dessus ; G1105 à G1114 |

## M10 bis lot L6 : petits restes du rendu (REN-19, REN-05, G159, G166)

Branche `feat/M10bis-L6-smaa-cone` (depuis `milestone/M10bis`), 2026-12-10. Linux x64, g++ 13.3, Mesa 26.1.6, Intel Arc (Xe KMD),
OpenGL 4.6 et Vulkan 1.3. Périmètre : lot L6 de la proposition M10 bis (Q18, recommandation « oui » ; A139 sans réponse). Limites :
G1040 à G1044. Vues de debug cascades et clusters non faites (`debug_view` est modifié par M10 L7c-1) : G1043.

| Fonction | État | Preuve |
| --- | --- | --- |
| SMAA : détection des diagonales | Fait | `shaders/rhi/post/smaa_weights.frag` (`diagonalWeights`, `searchDiag1`, `searchDiag2`, `areaDiag`, `cellArea` : SMAACalculateDiagWeights et les 16 formes de `AreaTex.py`, aire exacte) ; `SmaaSettings::maxDiagonalSearchSteps` (8) ; cas « REN-19 (M10 bis L6): SMAA diagonal detection… » (OpenGL et Vulkan, mêmes valeurs) : écart moyen à une référence suréchantillonnée 8 × 8 **0,102 → 0,021** (arête à 40°) et **0,102 → 0,025** (50°) ; arête exactement à 45° et 135° : plus grand saut entre deux pixels d'une ligne **0,75 → 0,50** (dégradé plus doux), écart à la référence 0,141 → 0,168 (mélange à 25 % comme la référence, G1040) |
| SMAA : arrondi des coins | Fait | `smaa_weights.frag` (`cornerRounding`, facteurs de SMAADetect*CornerPattern) ; `SmaaSettings::cornerRounding` (0,25) ; cas « …corner rounding keeps the corners of an axis-aligned square » : écart total d'un carré blanc de 16 × 16 à l'image d'entrée **14,2 → 3,5**, coin > 0,8 |
| SMAA : seuil prédiqué par la profondeur | Fait (désactivé par défaut, G1041) | `smaa_edges.frag` (`OROSMO_SMAA_PREDICATION`, `predicatedThreshold`, `viewDepthAt`), `SmaaFeature::prepare` (`invProj`), `SmaaFeature::declare` (variante choisie si la profondeur est échantillonnable), `lastFramePredicated` ; cas « …predicated threshold… » : contraste 0,14 sur un contour de profondeur : 134 pixels intermédiaires sans et avec ; même contraste sur une surface plane : **134 → 0** ; profondeur non échantillonnable : seuil simple, sans erreur |
| SMAA éteint : image inchangée | Fait | même cas : image sans anticrénelage identique octet pour octet avant et après un passage par le SMAA ; cas existant « graph order … disabled AA adds no pass » |
| Culling en cône des projecteurs | Fait | `spotLightTouchesBox` (`src/renderer/forward_plus.cpp`) et `spotConeTouchesBox` (`shaders/rhi/light_clusters.comp`) ; cas « spotLightTouchesBox (REN-05, G166)… » (sans GPU, graine fixe, 4000 cas, force brute sur 13³ points par boîte) : 468 boîtes éclairées, **0 manquée** ; 780 des 846 boîtes sombres dans la sphère de portée écartées ; cas « a narrow spot light is culled by its cone… » (OpenGL et Vulkan) : même image qu'en forward (tolérance 8), projecteur de 12° listé dans **113 clusters au lieu de 2567** pour sa sphère (sur 3456) ; 64 projecteurs de 15° : **0,70 lumière par cluster en moyenne au lieu de 8,62** |
| Coûts (horodatages GPU, indicatifs, G1044) | Mesuré | SMAA complet (contours, poids, mélange, copie) sur une image de 1080 × 1080 entièrement couverte de contours (soleil de 96 rayons et anneaux), meilleur de 3, quatre passages, GPU partagé avec d'autres lots : avant L6 1,7 à 2,5 ms (OpenGL) et 2,0 à 6,1 ms (Vulkan), après 1,9 à 3,5 ms (OpenGL) et 2,5 à 5,0 ms (Vulkan) ; passage le plus régulier : 2,0 → 2,5 ms sur les deux backends (+ 25 %, cas le pire : chaque pixel près d'un contour). Forward+ (image entière 96 × 64, 64 lumières) : 1,17 ms avec les projecteurs contre 1,43 ms avec les ponctuelles de mêmes sphères (OpenGL), 0,32 contre 0,38 ms (Vulkan) |
| Image de la démo | Fait | `--scene valley --aa smaa --headless --capture` (OpenGL, 1280 × 720) : 12 041 pixels changent entre le SMAA d'avant (ancien `smaa_weights.frag` remis dans `bin/release/res`, même binaire) et celui de L6 ; toits à 45° plus lisses, fenêtres et coins nets |
| Règles 4, 10, 11 | Fait | aucun appel d'API graphique hors de `src/rhi/<backend>/` (`make check` vert) ; erreurs par `core::Result` ; profondeur lue seulement si elle est échantillonnable (`TextureUsage::kSampled`) |
| Tests et contrôles | Fait | `make -j14 demo-test TEST_ARGS='-tc=__none__'` sans avertissement ; suites `aa/names`, `renderer/aa`, `renderer/forward-plus`, `renderer/light`, `renderer/area-light` : **35 / 35 cas** (4457 assertions), validation Vulkan et `GL_KHR_debug` à 0 ; `make check` vert ; suite complète et ASan + UBSan laissées à la CI (règle du 2026-12-09) |
| Documentation | Fait | `src/renderer/README.md` (« SMAA 1x (M10 bis L6) », forward+) ; site : `guides/rendu-3d/anticrenelage.md` (réglages, limites), `interne/renderer.md`, `projet/etat.md`, `src/data/etat.json` régénéré ; `docs/02` (REN-05 Fait, REN-19 mis à jour) ; `docs/GAPS.md` G159, G166, G170, G1040 à G1044 |

## M10 bis lot L4 (noyau) : contrôleur de résolution dynamique (REN-20b, en partie REN-19, G1050 à G1054)

Branche `feat/M10bis-L4-resolution-dynamique` (depuis `feat/M10bis-L2-dof-motion-blur`, PR #101), 2026-12-10. Linux x64, g++ 13.3,
Mesa 26.1.6, Intel Arc (MTL, Xe KMD), OpenGL 4.6 et Vulkan 1.3. Noyau seulement : FSR1 (EASU + RCAS) attend A139 Q5 (G1050) ; le
contrôleur agrandit par la copie bilinéaire existante. REN-19 et REN-20 restent **Partiel** (texte mis à jour dans `docs/02`).
Choix à confirmer : A140 (cibles refaites au changement d'échelle plutôt qu'un viewport réduit).

| Fonction | État | Preuve |
| --- | --- | --- |
| Contrôleur `DynamicResolution` | Fait | `include/orosmo/renderer/dynamic_resolution.hpp`, `src/renderer/dynamic_resolution.cpp` (`DynamicResolution::create`, `validate`, `setSettings`, `update`, `scaleOfLevel`, `reset`, `stats` ; `DynamicResolutionSettings` : `targetFrameTimeMs`, `minScale`, `maxScale`, `scaleStep`, `historyFrames`, `headroom`, `cooldownFrames`, `maxStepsDown`, `maxStepsUp`) : grille d'échelles entière, moyenne glissante, bande d'hystérésis, niveau visé d'après un coût en échelle², pas bornés, refroidissement ; désactivé par défaut |
| Convergence vers le budget | Fait | suite `renderer/dynamic-resolution`, cas « simulated frame times converge to the budget… » : six charges simulées (fixe + parPixel · s²), changement final avant 60 images, temps final ≤ budget, échelle à un pas au plus de la meilleure de la grille ; charge légère : 1 partout ; très lourde : 0,5, jamais en dessous |
| Aucune oscillation, déterminisme | Fait | cas « with seeded noise the scale does not oscillate… » : bruit ±10 % (mt19937, graines 1, 7, 42, 1234), 3 000 images : au plus 2 changements après l'image 100, aucun aller-retour A → B → A ; même graine : même suite d'échelles |
| Bornes, pas, hystérésis, refroidissement | Fait | cas « the scale grid starts at maxScale… » (11 niveaux de 1 à 0,5 ; grille irrégulière ramenée à `minScale` ; `setSettings` garde l'échelle au niveau égal ou juste en dessous) ; « bounded steps, hysteresis band and cooldown » (au plus `maxStepsDown` niveaux en descente, 1 en remontée ; 5 temps ignorés puis 4 pour la moyenne ; moyenne dans la bande : aucun changement) ; échelles bruitées toutes sur la grille et dans les bornes |
| Réglages invalides refusés | Fait | cas « invalid settings are refused with std::expected… » : 17 réglages hors bornes → `kInvalidArgument` (`create`, `setSettings` qui laisse les anciens) ; temps NaN, infini, nul ou négatif rejetés (`stats().rejectedSamples`) |
| Branchement sur le rendu | Fait | `DynamicResolution::beginFrame` / `endFrame` : anneau de `GpuTimer` (framesInFlight + 1, `attachGpuTimer`), mesures lues sans bloquer et écartées si prises à un autre niveau, échelle posée par `SceneRenderer::setRenderScale` ; la passe `upscale` existante (`BilinearBlitUpscaleMode`) remet l'image à la taille de sortie, place de FSR1. Aucune interface d'architecture modifiée (`SceneRenderer`, `RenderFeature`, RHI inchangés) |
| Échelle 0,5 : demi-taille puis agrandissement | Fait | suite `renderer/dynamic-resolution/gpu` (OpenGL et Vulkan, validation à 0), cas « at scale 0.5 the scene is rendered at half size… » : cible de scène 32 × 32 pour une sortie 64 × 64, passe `upscale` exécutée, cible de scène identique à l'octet au rendu direct à 32 × 32, sortie égale à l'agrandissement bilinéaire CPU de référence à 2/255 près |
| Règle 2 : échelle 1 identique à l'octet | Fait | cas « at scale 1 the image is identical to the byte… » : désactivé, puis activé à l'échelle 1 (mesures GPU réelles), puis après un passage à 0,5 et retour, puis désactivé après avoir piloté (échelle et mise à l'échelle d'avant rendues) : octets égaux à ceux d'un renderer sans contrôleur |
| Les minuteries pilotent l'échelle ; cibles gardées | Fait | cas « GPU timers drive the scale… » : budget impossible, l'échelle descend à 0,5 d'après les mesures ; ensuite six images : même attachement de couleur de la cible de scène, graphe réutilisé, `graphBuildCount` inchangé |
| Règle 11 | Fait | `attachGpuTimer` lit `Capabilities::timestampQueries` : sans elles `kUnsupported` (branche lue dans le code, **non exécutée** : les deux backends de cette machine et de la CI ont les horodatages ; revue revuo de #102), l'application donne alors un temps à `update` ; aucun appel graphique hors de `src/rhi` (`make check`) |
| Coût (indicatif) | Fait | cas « REN-20b GPU cost… » (960 × 540, sol en damier, quatre boîtes, bloom et tonemapping, **GPU partagé avec les autres lots en cours**, deux passages) : image entière (minuterie du contrôleur, moyenne de 16) OpenGL 2,6 à 3,3 ms à l'échelle 1, 1,8 à 2,4 ms à 0,75, 1,5 à 2,1 ms à 0,5 ; Vulkan 1,7 ms, 1,3 à 1,6 ms, 1,0 à 1,3 ms. Passe `upscale` (agrandissement bilinéaire, ou copie 1:1 à l'échelle 1) : 0,07 à 0,16 ms. Changement d'échelle (cible de scène et graphe refaits) : image CPU de 2,2 à 2,5 ms contre 1,4 à 1,8 ms en OpenGL, 3,3 à 4,2 ms contre 2,4 à 2,6 ms en Vulkan (+ 0,7 à 1,9 ms, une fois par changement). `update` : 16 à 20 ns |
| Documentation | Fait | `src/renderer/README.md` (« Résolution dynamique », table des en-têtes, limite du TAA) ; site : `guides/rendu-3d/anticrenelage.md` (« Résolution dynamique »), `guides/rendu-3d/post-traitement.md` (limites), `interne/renderer.md` ; `docs/02` (REN-19, REN-20 : texte, états inchangés ; `npm run etat` : Fait 69, Partiel 50, Absent 31) ; `docs/GAPS.md` G1050 à G1054 et G159 ; `docs/QUESTIONS.md` A140 |

Commandes (Linux) : construction sous le verrou (`make -j14 demo-test TEST_ARGS='--no-run'`, sans avertissement) ; puis
`apps/demo/bin/tests/tests -ts='renderer/dynamic-resolution*'` (9 cas, 4 709 assertions, 0 échec) et `make check` vert (374
fichiers, 0 violation de couche, 0 infraction d'isolation, 168 en-têtes autonomes). Suite complète et ASan à la CI. Images
avant/après : `OROSMO_TEST_DUMP=<dossier> apps/demo/bin/tests/tests -tc='REN-20b GPU cost*'`.

## M10 bis lot L2 : profondeur de champ et flou de mouvement, noyau (REN-20a, G1030 à G1034)

Branche `feat/M10bis-L2-dof-motion-blur` (depuis `milestone/M10bis`), 2026-12-10. Linux x64, g++ 13.3, Mesa 26.1.6, Intel Arc (MTL,
Xe KMD), OpenGL 4.6 et Vulkan 1.3. **REN-20 : Absent → Partiel** (profondeur de champ et flou de mouvement ; FSR : lot L4). Noyau
seulement : A139 sans réponse, les recommandations Q7 (réglages physiques) et Q8 (flou par objet, `shutter` 0,5, éteint) sont
suivies ; API simple et options de la démo après M10 L9 (G1033).

| Fonction | État | Preuve |
| --- | --- | --- |
| Profondeur de champ (`post.dof`) | Fait | `include/orosmo/renderer/camera_effects.hpp`, `src/renderer/post/depth_of_field.cpp` (`DepthOfFieldFeature`, `DepthOfFieldSettings` : `focusDistance`, `aperture`, `focalLength`, `sensorHeight`, `maxCocRadius`, `sampleCount`), `shaders/rhi/post/dof_setup.frag`, `dof_tiles.frag`, `dof_dilate.frag`, `dof_gather.frag`, `dof_composite.frag`, `camera_effects_common.glsl` : cercle de confusion d'une lentille mince, gather à demi-résolution, champ proche (scatter-as-gather) et champ du pixel séparés, composition à pleine résolution (agrandissement bilatéral) |
| Cercle de confusion physique | Fait | `thinLensCocDiameter`, `focalLengthFromProjection`, `depthOfFieldCoc`, `dofCocRadius` ; suite `renderer/camera-effects` : « the circle of confusion follows the thin lens equation » (189 points comparés à l'équation des lentilles 1/f = 1/z + 1/v, à 1e-4) et « CoC in pixels… » (échelle du capteur, focale déduite du champ de vision, borne) |
| Flou de mouvement par objet (`post.motion-blur`) | Fait | `src/renderer/post/motion_blur.cpp` (`MotionBlurFeature`, `MotionBlurSettings` : `shutter` 0,5, `maxBlurPixels` 32, `sampleCount` 16), `motion_blur_tiles.frag` (TileMax séparable), `motion_blur_neighbor.frag`, `motion_blur_reconstruct.frag` : structure de McGuire 2012, parts « tout ou rien » par échantillon (les cônes de l'article raccourcissaient la traînée d'environ 20 %, mesuré) ; références CPU `motionBlurVector`, `motionBlurTileMax`, `motionBlurNeighborMax` (cas « motion blur vector, tile size, TileMax and NeighborMax on synthetic data ») |
| Place dans la chaîne | Fait | `addCameraEffects` (après `addTemporalAntiAliasing`, avant `addPostEffects`) ; cas GPU « graph order TAA -> depth of field -> motion blur -> bloom -> tonemapping » (OpenGL et Vulkan) |
| Plan au point net, plan lointain flou | Fait | cas GPU « depth of field keeps the focus plane sharp and blurs a far plane » : dégradé à 2 m identique à 1/255 près ; damier à 20 m (CoC 6,5 px) : contraste 0,5 → 0,018 |
| Le premier plan déborde | Fait | cas GPU « an out-of-focus foreground bleeds over the sharp background » : fond gris à +2 et +4 pixels du bord d'un premier plan blanc (CoC 7,2 px) : 0,25 → 0,46 et 0,35 ; à +36 pixels : identique |
| Traînée de vitesse × shutter | Fait | cas GPU « a moving object leaves a trail of length speed x shutter » : vitesses de 12 et 23 pixels, `shutter` 0,5 et 1 : traînées de 6, 12, 12 et 22 pixels (attendu 6, 11,5, 12, 23), centrées, à un pixel près |
| Règle 2 : éteints, image inchangée | Fait | cas « disabled camera effects leave the image identical to the pixel » (octets égaux à ceux d'un renderer sans les effets, puis de nouveau après allumage et extinction) ; « a still camera and scene look the same with or without motion blur » (octets égaux) |
| Règles 4 et 11 | Fait | aucun appel graphique hors de `src/rhi` (`make check` : `check_api_isolation` 0 infraction) ; `DepthOfFieldFeature::supportedBy` lit `Capabilities::maxColorAttachments` (deux cibles) ; profondeur non lisible : erreur `kUnsupported` ; caméra orthographique : aucune passe (G1034) |
| Coût GPU (indicatif) | Fait | cas « REN-20a GPU cost… » (960 × 540, minuteries GPU du graphe, **GPU partagé avec les autres lots en cours**) : profondeur de champ 1,3 à 1,5 ms en OpenGL, 1,1 à 2,7 ms en Vulkan (dont le gather 0,7 à 0,8 et 0,5 à 2,0 ms) ; flou de mouvement 0,42 à 0,54 ms en OpenGL, 0,57 à 0,59 ms en Vulkan (reconstruction 0,18 à 0,24 et 0,29 ms) ; passe de scène 0,5 à 1,0 ms. Les mesures varient du simple au double d'une exécution à l'autre |
| Documentation | Fait | `src/renderer/README.md` (« Profondeur de champ et flou de mouvement ») ; site : `guides/rendu-3d/post-traitement.md`, `interne/renderer.md` ; `docs/02` (REN-20) et `site/src/data/etat.json` régénéré (`node scripts/etat.mjs` : Fait 69, Partiel 50, Absent 31) ; `docs/GAPS.md` G1030 à G1034 |

Commandes (Linux) : construction sous le verrou (`make -j14 demo-test TEST_ARGS='-tc=__none__'`, sans avertissement) ; puis
`apps/demo/bin/tests/tests -ts='renderer/camera-effects*,renderer/aa*,aa/*,renderer/post*,post/*'` (24 cas, 18 453 assertions, 0 échec ; après formatage, `-ts='renderer/camera-effects*'` : 10 cas, 1 608 assertions, 0 échec) et
`make check` vert (372 fichiers, 0 violation de couche, 0 infraction d'isolation, 167 en-têtes autonomes). Suite complète et
ASan à la CI. Images avant/après : `OROSMO_TEST_DUMP=<dossier> apps/demo/bin/tests/tests -tc='REN-20a GPU cost*'`.

## M10 bis lot L3 : extensions de matériau glTF en données, sans shader (REN-12a, G1020 à G1024)

Branche `feat/M10bis-L3-materiaux-gltf` (depuis `milestone/M10bis`), 2026-12-10. Linux x64, g++ 13.3, Mesa, Intel Arc (OpenGL 4.6 et
Vulkan 1.3 pour le seul cas GPU). Lancé avant la réponse de l'auteur à A139 : sûr et réversible, noms de la spec Khronos, **rien
n'est rendu** (M10 bis L8 et L9).

| Fonction | État | Preuve |
| --- | --- | --- |
| Champs de `MaterialData` (défauts de Khronos) | Fait | `include/orosmo/assets/model.hpp` : `ClearcoatData`, `SheenData`, `TransmissionData`, `VolumeData` (`std::optional` : absente du fichier = `nullopt`), `MaterialData::ior` (`kDefaultIor` 1,5), `ParallaxData` ; `Model::validate` vérifie chaque carte ; cas « M10bis-L3 empty extension objects give the Khronos defaults… », « …validate checks every extension texture » |
| Import `.gltf` / `.glb` | Fait | `src/assets/gltf_import.cpp` (`kSupportedExtensions` : 9 extensions, dont `KHR_materials_clearcoat`, `sheen`, `transmission`, `volume`, `ior`) ; cas « …a hand-written material modelled on the Khronos samples (car paint, attenuated glass, velvet) » (valeurs écrites à la main, extensions déclarées requises et acceptées) |
| Export `.gltf` / `.glb`, aller-retour champ par champ | Fait | `src/assets/gltf_export.cpp` (`has_clearcoat`… ; `extensionsUsed` par cgltf ; ior écrit s'il diffère de 1,5 ; distance infinie omise ; parallaxe jamais écrite) ; cas « …round-trip field by field through .glb and .gltf » (deux matériaux, cartes sur `TEXCOORD_0` et `TEXCOORD_1`, échelle de `clearcoatNormalTexture`, ré-export stable), « …parallax is never written to glTF… » |
| Extension requise inconnue refusée | Fait | cas « …an unknown required extension is still refused… » (`KHR_materials_iridescence` requise : `kUnsupported` qui la nomme ; requise à côté d'une comprise : seule l'inconnue est nommée ; non requise : lue) ; cas existant « errors: … unsupported required extension » vert |
| Clés `*.object.json` | Fait | `include/orosmo/assets/object_desc.hpp` : `material.clearcoat`, `sheen`, `transmission`, `volume`, `ior` (facteurs de Khronos sans le préfixe), `material.parallax` (`heightMap`, `heightScale`, `parallaxMinSteps`, `parallaxMaxSteps`), `material.glow.emissiveLighting` (A133) ; fusion feuille par feuille, `ResolvedObject::materialExtras` / `heightMap` / `emissiveLighting`, `sameGeometry` ; cas « …every field is read… », « …clear errors with the field path… » (19 erreurs avec leur chemin, 3 avertissements), « …merge leaf by leaf… » |
| `.asset` : META version 2, lecture de la version 1 | Fait | `src/assets/object_asset.cpp` (`kObjectMetaVersion`, extensions dans la structure d'un modèle cuit, `material` et `heightMap` des formes et des objets animés, `emissiveLighting`, `applyMaterialExtras`) ; cas « …survive compilation, development loading agrees » (`compileObject` / `loadObject` et `loadObjectSource` : mêmes matériaux ; mêmes octets à la recompilation), « …a shape keeps its material settings… », « …a META of version 1 (before this lot) is still read, a newer one is refused » (forme écrite à la main en version 1 ; maillage compilé puis META ramenée à 1) |
| A133 appliquée par l'API simple | Fait | `Scene::spawnFile` (`src/app/simple.cpp`) appelle `setEmissiveLighting` ; cas GPU « M10bis-L3 material.glow.emissiveLighting of an object file (A133) : JSON and .asset ; absent : no » (OpenGL et Vulkan, JSON et `.asset`, validation à 0) |
| Image inchangée (règle 2) | Fait (par le code) | aucun fichier de `src/renderer/`, `shaders/`, ni `src/assets/render_model.cpp` touché (`git diff --stat origin/milestone/M10bis`) : le rendu ne lit pas les nouveaux champs (G1020) |
| Tests et contrôles | Fait | `apps/demo/bin/tests/tests -ts=assets/material_ext` : 11 cas, 509 assertions ; `-ts=assets/gltf,assets/object_desc,assets/object_asset,assets/object_open,assets/asset_build,assets/preload_asset,assets/bake` : 74 cas, 2093 assertions ; `-tc='API-22*,API-40*,API-41*,*REN-43*'` : 36 cas ; `-ts='assets/pbr*,assets/render_model*'` : 13 cas ; `make check` OK ; build release sans avertissement. Suite complète et ASan : en CI |
| Documentation | Fait | `docs/FORMATS.md` (glTF, META 2), `src/assets/README.md`, `docs/GAPS.md` G1020 à G1024 (G932 mis à jour), `docs/02` REN-12 et REN-43 ; site : `guides/contenus/objets-et-groupes.md`, `guides/contenus/gltf.md`, `reference/formats.md` |

## CI : vitesse (`chore/ci-vitesse`, 2026-12-11, décisions de l'auteur du même jour)

**2026-12-22** : la partie « simple API 1 » atteignait 33 à 45 min sous ASan (limite : 45, dépassée par la PR #194). Ses cas « M10* » (18 min)
ont leur propre partie, « simple API 3 » (`.github/test-parts.json`) ; `tools/check_test_parts.py` vérifie que chaque cas est dans une seule partie.

Point de départ (run 48701842544, PR #114) : 52 min ; Linux x64 51 min (étape Tests 35,4 min), Linux arm64 49,5, ASan
`renderer` 49,4 (dont 22 min de compilation, refaite par chacune des quatre parties), Windows 47,2 (vcpkg 18,4), macOS x64 52
(vcpkg 22,6) ; aucun cache vcpkg ni ccache trouvé (PR vers un jalon) ; cache Actions à 11,0 Go pour 10 permis (69 entrées,
`ccache-*` en `run_id`).

| Changement | Où | Preuve |
| --- | --- | --- |
| vcpkg épinglé : `builtin-baseline` `ef452ad5` (HEAD de microsoft/vcpkg au moment du run vert de la PR #114) | `vcpkg.json`, `tools/vcpkg-baseline.sh`, `tools/vcpkg-bootstrap.sh` (CI et local) | `vcpkg install --dry-run` au commit épinglé, clone superficiel : plans `x64-linux` et `x64-mingw-static` identiques à ceux de la CI (glad 0.1.36, GLFW 3.5.1, msdfgen 1.13.1) |
| Archives vcpkg : une entrée par triplet et par version des dépendances (sans `run_id`), sauvée seulement sur absence et après une installation réussie | `.github/actions/linux-deps`, `ci.yml`, `build-engine.yml`, `cache-warmup.yml` | `actionlint` 0 erreur |
| ccache : une entrée par job et par branche (suppression puis sauvegarde), `CCACHE_MAXSIZE` 400M | `.github/actions/ccache-save` | à voir au 2e run d'une PR (> 80 % de hits attendus) |
| Nettoyage : entrées d'une PR à sa fermeture ; chaque jour PR fermées, branches supprimées, anciennes clés ; budget affiché | `cache-cleanup.yml` | à lancer une fois (`workflow_dispatch`) après la fusion |
| Préchauffage : push `milestone/**` : dépendances + compilation seule de chaque job (ccache du jalon) ; push `dev` : dépendances | `cache-warmup.yml` | premier push sur le jalon après la fusion |
| Revue revuo de la PR #94 : ccache sauvé seulement après une compilation réussie et jamais après une annulation (G1120) ; `timeout-minutes` sur chaque job qui compile ou teste (parties Linux 30, parties ASan 45, compilations et TSan 60, arm64 90, Windows et macOS 100 : ~2× la plus longue durée notée), après une partie ASan restée bloquée une heure (abandon d'ASan, `tests` jamais terminé sous `xvfb-run`) | `ci.yml`, `cache-warmup.yml` | `actionlint` 0 problème |
| Tests Linux x64 et ASan + UBSan compilés **une fois**, lancés en 5 parties parallèles (artefact d'un jour) ; agrégateurs aux noms requis | `ci.yml` (`linux-tests-build`, `linux-tests`, `linux-ok`, `sanitizer-build`, `sanitizer-parts`, `sanitizers`) | partition `.github/test-parts.json` ; `tools/check_test_parts.py` (5 tests Python) : 1424 cas = 72 + 215 + 934 + 122 + 81, aucun en double ; archive de `tools/ci-pack-tests.sh` dépaquetée dans un checkout neuf sans `vcpkg_installed` : 772 / 772 cas unitaires et 104 cas GPU verts |
| Caches de shaders (Mesa, SPIR-V et pipelines du moteur) gardés d'un run à l'autre pour les tests GPU | `ci.yml` (parties, arm64) | local, lavapipe, `API-34*` : 96 s à froid, 71 s avec les caches |
| `OROSMO_TEST_FAST=1` (CI) : moins d'images pour les cas qui ne font que mesurer un coût | `tests::fastTests` / `measuredFrames` (`tests/support/test_support.hpp`) | ci-dessous |
| macOS x64 seulement sur push `dev` et à la demande (plus sur les PR) ; `main` couvert par `build-engine.yml` | job `plan` de `ci.yml` | — |
| Linux arm64 (~35 min, le plus long) seulement sur les PR vers `dev` ou `main`, push `dev` et à la demande (jamais sur les PR vers un jalon ; décision du 2026-12-11, G1087 fait) ; contrôle requis de `main` : condition sur la branche visée, donc **exécuté** sur les PR vers `main` (un job sauté compterait comme réussi ; exceptions `skip` et docs seules, base changée après coup : G1130) ; préchauffage arm64 du jalon retiré (`dev_only`) | `plan` (sortie `arm64`) et `linux-arm64` de `ci.yml`, `cache-warmup.yml` | `actionlint` 0 problème ; à voir au premier run (PR vers le jalon : « Linux arm64 » sauté ; PR jalon → `dev` : exécuté) |
| glm de vcpkg sous Linux aussi (1.0.3 par la baseline épinglée, comme Windows et macOS ; G892 traité) : `libglm-dev` retiré d'apt (CI, release, docs d'installation) ; `tools/setup-linux-deps.sh` ne relie plus `/usr/include/glm` et retire l'ancien lien d'une installation existante (relancé par `make`, qui demande alors `vcpkg install`) ; le paquet du moteur prend glm de vcpkg (`tools/package-deps.sh`) | `vcpkg.json`, `Makefile`, `tools/setup-linux-deps.sh`, `tools/package-deps.sh`, `.github/apt-packages.txt`, `build-engine.yml` | local (Linux x64, g++ 13.3, `vcpkg install` au commit épinglé dans un `vcpkg_installed` propre) : glm:x64-linux@1.0.3 installé, `g++ -H` résout `glm/glm.hpp` dans `vcpkg_installed/x64-linux/include` (`GLM_VERSION` 1.0.3) ; `make all-debug` (-Werror) et l'exécutable des tests compilent sans avertissement ; 783 / 783 cas sans GPU (733 229 assertions) ; 20 / 20 cas « determinism », « checksum », « frozen », « fingerprint » (sommes figées, lightmaps L7c-2 à L7c-6 comprises) ; `make check` OK ; passage d'une installation à lien apt essayé sur une copie (lien retiré, `vcpkg install` demandé, puis OK) |

**Les 20 cas les plus longs** (CI Linux x64 du run 48701842544, llvmpipe et lavapipe, durées tirées des lignes `[trace]`) :
`Baked lighting: baked, saved and reloaded…` 29 s ; `API-36 a prepared scene waits…` 27 ; `API-24 a floor with NoReceive…` 26 ;
**`PCSS GPU cost…` 25** ; `API-32 --desync-delay 1..4…` 20 ; `API-37 inBackground: in start…` 19 ; **`Dedicated shadows GPU cost…`
18** ; `API-36 relearn…` 17 ; `API-40 (G810) at the end of desyncStart…` 16 ; `M10-L8 two alike shapes…` 16 ; `M10-L7
--bake-lighting writes…` 15 ; `API-37 background errors…` 15 ; `Spot shadow in mesh.frag…` 15 ; `API-06 identical shapes…` 15 ;
`API-35 --desync-delay is refused…` 14 ; `REN-19: TAA leaves no excessive ghosting…` 14 ; `API-40 bloom…` 14 ; **`Shadow casters:
cost of 1000 kSingle entities…` 14** ; `API-27 a heavy scene…` 13 ; `API-36 the automatic test…` 13. Sous ASan, les mêmes cas
de coût valent 48, 28 et 22 s. La durée est étalée (1424 cas, 28 min de tests) : seuls les trois cas en gras ne font que
mesurer, et sont allégés sous `OROSMO_TEST_FAST` (24 → 8 images par variante ; 40 → 14 images, les 10 dernières mesurées ; 5 + 20
→ 2 + 5 images). Mesure locale avant / après (lavapipe et llvmpipe, machine chargée) : 34,2 → 11,3 s, 17,7 → 9,6 s, 90,6 →
13,4 s. Les autres ne sont pas touchés : ils vérifient une convergence, un ordre ou une image, et moins d'images changerait ce
qu'ils vérifient. La mesure locale de la suite complète avec `--duration=true` a été arrêtée après 104 cas (machine chargée
par d'autres compilations : 3 à 5 fois plus lente que la CI) ; les parties de la CI affichent maintenant `--duration=true`.

**Budget du cache estimé** (tailles mesurées le 2026-12-11) : par jalon actif ~2,3 Go (archives vcpkg 0,5, apt 0,1, MSYS2
0,2, cargo 0,15, ccache des 7 jobs ~1,3) ; `dev` ~3,1 Go (avec macOS x64 et les caches de shaders) ; `main` ~1,3 Go
(`build-engine.yml`) ; chaque PR ouverte qui a tourné ~1,6 Go (ccache et shaders ; vcpkg et apt viennent de la base), effacés à
sa fermeture. Jalon + 2 PR ≈ 5,5 Go ; avec `dev` et `main` récents ≈ 10 Go au pire, mais une entrée non lue depuis 7 jours
disparaît et GitHub évince d'abord les moins récemment lues (celles du jalon sont lues par chaque PR).

**Premier run à regarder** : noms des contrôles requis présents et verts (« Linux x64 (build, tests, checks, capture) »,
« Linux x64 (ASan + UBSan tests) », « Linux x64 (TSan unit tests) », « Linux arm64 (build, tests) », « Windows x64 (MinGW)
(build, tests) », « macOS arm64 (build, tests) ») ; pas de macOS x64 ; « Every test case is in exactly one part » vert dans les
deux jobs de build ; « Restore vcpkg archives » : le premier run d'une PR vers un jalon pas encore préchauffé ne trouve rien
(attendu), après le push de préchauffage il trouve la clé exacte. **Second run** : « Cache restored from key: ccache-… »,
`ccache --show-stats` > 80 % de hits, vcpkg < 1 min. Chemin critique attendu (PR vers `dev` ou `main`) : Linux arm64 (~35-38 min, d'un seul tenant, G1087) ; PR vers un jalon (sans arm64) :
ASan (~18-20 min : compilation 3-5 min avec ccache + partie la plus longue ~12 min), Windows (~20 min), Linux x64 (~15 min).

## Correction de M10 : changement de scène préparé plus lent (G1155)

Branche `fix/M10-api27-changement-prepare` (depuis `dev`), 2026-12-11. `orosmoLightShadow` n'est plus appelée qu'une fois par
lumière dans `mesh.frag`, `mesh_pbr.frag` et `gi_capture.frag` (le pilote la copiait trois fois) : liaison OpenGL d'un pipeline
PBR récepteur 108-137 ms → 31-54 ms (`v0.8.0` : 8-13 ms, reste : G1156) ; image du changement préparé du test `API-27 a heavy
scene` 272-488 ms → 177-300 ms sous OpenGL, 158-205 ms → 112-172 ms sous Vulkan. Images inchangées (14 captures du journal M10,
OpenGL et Vulkan, identiques à l'octet). Cas lancés : `*API-27*` 9 / 9 ; reste : G1156, G1157.

## M10 lot L9 : démo comparée de chaque effet et coût GPU par passe

Branche `feat/M10-L9-demo-couts` (depuis `milestone/M10`), 2026-12-11. Linux x64, g++ 13.3, Mesa 26.1.6, Intel Arc (MTL, Xe KMD),
OpenGL 4.6 et Vulkan 1.4 (`docs/BASELINE/README.md`, « Coûts de M10 »). Périmètre : `docs/05` M10 (démo et coût par passe),
reste de G1053 pour les options de l'éclairage ; choix faits ici : A148 ; restes : G1125 à G1129.

| Fonction | État | Preuve |
| --- | --- | --- |
| Scène de la démo pour l'éclairage avancé | Fait | `apps/demo/src/Scene/lighting_scene.cpp` (`LightingScene`, `prepareLightingGame`, `runLightingDemo`), jouée par l'API simple (A148) ; `apps/demo/src/main.cpp` (`--scene lighting`) ; boîte ouverte, lampe ponctuelle ombrée, néon et disque, soleil large, cube lumineux, tabouret à ombres dédiées, sondes |
| Un interrupteur par effet, même caméra | Fait | `apps/demo/src/launch_options.cpp` (`kLightingEffectFlags`, `lightingEffectsFor`, `describeLightingEffects`) : `--point-shadows`, `--area-lights`, `--ssr`, `--soft-shadows`, `--emissive-lighting`, `--gi`, `--baked-lighting`, `--dedicated-shadows` (`on`/`off`), `--bake-lighting` ; touches 1 à 7 en fenêtre ; options de la cour refusées avec un message (G1125). Cas « launch options parse --scene lighting and its effects on\|off; each one on by default (M10 L9) » |
| Chaque effet éteint change l'image ou retire sa passe | Fait | cas « M10-L9 lighting scene: each effect turned off alone changes the picture; reflections and GI off leave the graph » (OpenGL et Vulkan, 480 × 270, 40 images, validation à 0) ; pixels changés (un canal > 3/255), Vulkan, sur 129 600 : ombres ponctuelles 1 850, lumières de surface 12 051, réflexions 11 492, pénombre 937, objets lumineux 20 701, éclairage global 36 367, ombres dédiées 84 (seuils : le quart environ) ; sans réflexions, plus de `post.ssr.*` ; sans éclairage global, plus de `gi.*` |
| Éclairage précalculé cuit, relu, sans capture | Fait | cas « M10-L9 lighting scene: the baked lighting is baked to a file, read back without captures, and changes the picture » : cuisson par `ApplicationSettings::bakeLighting`, fichier écrit, relu ; contre l'image sans éclairage global : 51 959 pixels changés (OpenGL et Vulkan) ; aucune passe `gi.capture` |
| Temps GPU par passe dans la façade | Fait | `ApplicationSettings::gpuTimings`, `Application::gpuTimingsActive` (`src/app/application.cpp` : `ProfilerGpuTimerFactory` installé à la création, encodeur de chaque image, `Profiler::Process` après la soumission, retiré à la destruction) ; cas « M10-L9 ApplicationSettings::gpuTimings: every pass of the graph is timed on the GPU, and nothing is installed without it » (OpenGL et Vulkan : chaque passe > 0 ms, fournisseur retiré, absent sans le champ) ; fournisseur du Profiler unique : une seconde application ne remplace pas celui de la première (avertissement, pas de minuteries GPU pour elle, G1152) et `gpuTimingsActive` suit `Profiler::GpuTimingsEnabled`, cas « M10-L9 ApplicationSettings::gpuTimings: a second application keeps the first one's GPU timers, and gpuTimingsActive follows Profiler::GpuTimingsEnabled » ; sortie de la démo marquée par sa source (`Perf: pass timers source=gpu\|cpu`, clés `cpu…` pour le repli CPU), cas « M10-L9 printPassTimes names the timer source: gpu keys for GPU timers, cpu keys for the CPU fallback » |
| Coût par passe reproductible | Mesuré | `--gpu-timings on` (médiane et 10e centile de chaque passe sur la seconde moitié des images) ; `tools/lighting_costs.py` (exécutions entrelacées, médiane des exécutions, tableaux) ; `tests/tools/test_lighting_costs.py` (6 tests : dont refus des temps CPU, binaire par défaut). Tableaux ci-dessous |
| L'API simple règle chaque effet | Fait | la scène n'utilise que l'API simple : `pointLight(...).setShadow(Shadow::Cast)`, `areaLight`, `diskLight`, `Game::enableReflections`, `setSoftShadows`, `setSourceAngle`, `setSourceRadius`, `Glow::emissiveLighting` / `setEmissiveLighting`, `enableGlobalIllumination`, `irradianceVolume`, `reflectionProbe`, `enableBakedLighting`, `bakedLighting`, `setLightMode`, `setContributeGI`, `setShadow(Shadow::Dedicated)`. Manque : minuteries GPU dans `oro::Game` (G1126) |
| Règle 2 (rien ne change par défaut) | Fait | démo sans `--scene lighting` : options et chemins inchangés (`main.cpp` ne bifurque que pour `lightingScene`) ; la démo hors de cette scène n'utilise pas `app::Application` (seul code du moteur modifié) ; captures du binaire du lot : par défaut (`--api opengl --headless --ui off`), 332 pixels d'écart avec `docs/BASELINE/reference/scene-opengl-demo-1280x720.png`, le même écart que celui noté avant ce lot (`docs/BASELINE/README.md`, arêtes) ; Vulkan identique à OpenGL (0 pixel) ; `--shadows on` dans la tolérance de `make demo-capture` (921 pixels au-delà de 8/255, 0,1 %) ; `ApplicationSettings::gpuTimings` faux par défaut : `Application::frame` inchangé sans lui (cas gpuTimings : rien d'installé) |
| Règles 4, 5, 10, 11 | Fait | aucun appel graphique hors de `src/rhi/<backend>/` ; `app` dépendait déjà de `renderer` (`check_layers` : 0) ; erreurs par `core::Result` ; sans `Capabilities::timestampQueries`, avertissement et mesure CPU |
| Tests et contrôles | Fait | `-tc='*M10 L9*,*M10-L9*,launch options*'` (OpenGL et Vulkan, binaire final des tests) : 36 / 36 cas, 1 440 assertions (les trois cas de L9 et les 33 cas des options) ; `python3 -m unittest discover -s tests/tools` : 58 tests OK ; `make check` OK (dépôt, couches 0, isolation 0, 176 en-têtes autonomes, maths déterministes, jeu sans état) ; site : `npm run build` (126 pages, après la fusion de `milestone/M10`), `check-links`, `check-anchors`, `check-etat`, `check-extraits` OK. Suite complète et ASan : à la CI (règle des lots) |
| Documentation | Fait | `src/app/README.md` ; site : `guides/rendu-3d/eclairage-avance.md` (nouvelle page : lequel choisir, exemple, coûts), `reference/options-demo.md` (« Éclairage avancé »), `guides/noyau/profilage.md`, `guides/application/facade.md`, `interne/tests-controles.md`, `interne/scene-sim-app.md`, journal `journal/m10/l9-demo-couts.mdx` et `index.mdx` ; `docs/02` REN-09, REN-15, REN-16, REN-42 (démo) et REN-43 (Fait, à valider) ; `docs/GAPS.md` G1125 à G1129 ; `docs/QUESTIONS.md` A148 ; `docs/BASELINE/README.md` |

États REN de M10 après L9 (`docs/02`) : REN-09 Partiel (ombres d'horizon non faites, G953) ; REN-15 Partiel (à valider : L6b,
limites G960 à G968, G995 à G999 ; GI par voxels ou rayons en P3) ; REN-16 Partiel, à valider (lightmaps : G1038, G1026,
G1056, G1057, G1090 à G1094) ; REN-42 Fait ; REN-43 Fait, à valider (le reste par les sondes de L6 ; limites G930 à G934).

Coût GPU par effet (`tools/lighting_costs.py --runs 3 --baked`, binaire release, `--scene lighting`, 1280 × 720, 240 images par
exécution, mesure sur les 120 dernières ; **10e centile** des images de chaque passe, médiane de trois exécutions entrelacées ; ms).
Coût d'un effet : total des passes avec tous les effets moins total sans lui. GPU partagé avec d'autres agents pendant la mesure
(G1127) : le total « tout allumé » a varié de 20,8 à 24,9 ms sous Vulkan et de 49,2 à 50,1 ms sous OpenGL d'une exécution à l'autre ;
un écart de moins de 2 ms est « dans le bruit ». Données brutes : `docs/BASELINE/lighting-costs-M10-L9.json` (médianes des images
aussi, et chaque exécution).

| Effet, éteint seul | Vulkan : coût | dont passe `scene` | OpenGL : coût | dont passe `scene` | Passes propres (Vulkan / OpenGL) |
| --- | ---: | ---: | ---: | ---: | --- |
| Ombres des ponctuelles (L1) | 3,4 | 2,7 | 5,5 | 1,8 | dans `shadow.atlas` (tout l'atlas : 0,35 / 0,78) |
| Lumières de surface (L2) | 6,4 | 5,9 | 4,7 | 4,2 | aucune |
| Réflexions écran (L3) | 2,7 | 1,5 | dans le bruit | dans le bruit | `post.ssr.*` : 1,42 / 1,19 |
| Pénombre variable (L4) | dans le bruit | dans le bruit | 1,9 | 0,9 | aucune |
| Objets lumineux (L5) | 7,3 | 7,0 | 10,4 | 6,6 | aucune (six lumières de surface, une par face du cube) |
| Éclairage global par sondes (L6), pendant la convergence | 5,1 | 2,4 | 31,0 | 2,3 | `gi.*` : 2,33 / 28,24 (dont `gi.capture` 0,49 / 21,73, `gi.reflection.capture` 0,72 / 5,03) ; convergé (après ≈ 3 900 images ici) : aucune passe `gi.*` |
| Précalculé au lieu des sondes (L7) | − 4,6 | − 2,0 | − 30,0 | − 1,4 | aucune passe `gi.*` |
| Ombres dédiées (L8) | 3,6 | 3,0 | 2,6 | 0,3 | dans `shadow.atlas` |
| **Tout allumé** (total des passes) | **22,2** | 17,2 | **49,6** | 18,7 | |

Lecture :

- La passe de scène coûte 17 à 19 ms à 1280 × 720 sur ce GPU intégré, les deux backends à égalité ; les lumières (deux de surface,
  six de plus pour le cube lumineux) en sont la plus grosse part : objets lumineux 7 ms, lumières de surface 4 à 6 ms.
- Les réflexions écran coûtent leurs trois passes, 1,2 à 1,4 ms, comme mesuré au lot L3.
- **L'éclairage global sous OpenGL** : `gi.capture` prend 21,7 ms et `gi.reflection.capture` 5,0 ms, contre 0,5 et 0,7 ms sous
  Vulkan pour le même travail (onze formes captées, qualité moyenne). L'écart est plus grand qu'au lot L6 (4 à 6 ms pour six formes,
  G962) ; la scène diffère aussi (sondes, sonde de reflet), la cause n'est pas profilée ici (G962). Avec
  l'éclairage précalculé, ces passes disparaissent : 30 ms de gagnés sous OpenGL, 4,6 ms sous Vulkan.
- Les images mesurées (120 à 240) tombent pendant la convergence de l'éclairage global : la grille de 336 sondes demande 72
  passages par sonde à 8 sondes par image (M10 L6b), soit environ 3 900 images. Une fois convergée, les sondes dorment et les
  passes `gi.*` disparaissent du graphe : `--capture-frames 8000` sous Vulkan (images 4 000 à 8 000, une exécution) donne
  `Perf: gi updating=0 … probesCaptured=0`, aucune passe `gi.*` et 18,0 ms au total au 10e centile (22,2 pendant la phase).
  La démo écrit cet état (`Perf: gi updating=…`, `GiStats`).
- Les ombres (ponctuelles, dédiées, pénombre) coûtent surtout dans la passe de scène (lecture de l'atlas) ; l'atlas lui-même,
  mis en cache, ne coûte que 0,35 à 0,78 ms pour toute la scène.

Commande : `python3 tools/lighting_costs.py --runs 3 --baked --out costs.json` (depuis n'importe quel dossier, après
`make all-release`). Binaire par défaut : celui de ce build, `apps/demo/bin/release/<PROJECT_NAME>`, le nom étant lu comme le lit
le Makefile de la démo : `apps/demo/config.local.mk` (ignoré par git ; `Orosmo` sur le poste de l'auteur), sinon
`apps/demo/config.mk` (clone propre : `{{PROJECT_NAME}}`, le nom du modèle) ; `--bin` en donne un autre. Une exécution dont
les passes sont mesurées sur le CPU (`Perf: pass timers source=cpu`, périphérique sans horodatages) est refusée.

## M10 lot L8c : ombres des foules par un caster qui lit leurs poses (G199, G940, A134 point 6)

Branche `feat/M10-L8c-ombres-foule` (depuis `milestone/M10`), 2026-12-10. Linux x64, g++ 13.3, Mesa, Intel Arc (MTL, Xe KMD), OpenGL 4.6
et Vulkan 1.3. Périmètre : décision de l'auteur sur A134 point 6 (option B, 2026-12-10) ; choix faits ici : A134 point 6 (a) à (e), **acceptés par l'auteur
le 2026-12-11**, dont l'interface `ShadowCasterSource` ;
restes : G990 à G994.

| Fonction | État | Preuve |
| --- | --- | --- |
| Source de casters du renderer | Fait | `include/orosmo/renderer/shadow_caster_source.hpp` (`ShadowCasterSource::prepareShadowDraws`, `recordShadowDraws`, `ShadowSourceItem`, `shadowCasterState`) ; `ShadowFeature::addSourceCaster`, `setSourceItems`, `gatherCasters` (rejet par vue, empreinte : identifiant, numéro, révision ; ombre dédiée par groupe), `collectDedicated`, `prepare` (éléments retenus par source, une liste par image), `drawCasters` ; cas « Shadow casters: a source's items cast where they are, are cached by revision and get their dedicated view (M10 L8c) » (OpenGL et Vulkan : deux ombres à leur place, rien redessiné sans changement, redessiné à une autre révision, vue dédiée d'un élément qui quitte les cascades, plus d'ombre sans élément, refus `kNotFound` / `kInvalidArgument` / `kUnsupported`) |
| La foule, source de casters | Fait | `anim::CrowdRenderer` (`include/orosmo/anim/crowd.hpp`) : `prepareShadowDraws` (instances en monde, tampon `crowd.shadow.instances`), `recordShadowDraws` (même tampon de palettes que la passe de scène, `shaders/rhi/mesh_pbr_crowd.vert` avec `OROSMO_CROWD_SHADOW` + `shadow_caster.frag`, un appel instancié par lot et par vue), `agentBounds` (boîte par os des lots dessinés, posée par la palette, poids non normalisés suivis), `agentRevision` (matrice + indice du clip + temps ramené, ou pose, ou palette) |
| G199 ombre ordinaire de la foule | Fait | `SceneRenderSystem::Impl::castCrowd` (`src/app/scene_render_system.cpp`) : un élément par membre dont `castShadows` est vrai, cascades, projecteurs et ponctuelles ; `SceneRenderStats::crowdCasters` ; cas « M10-L8c each crowd member casts its shadow on the ground; none by default, none when hidden » (OpenGL et Vulkan : trois membres, une ombre par tiers de l'image, plus de 20 pixels assombris chacun ; par défaut et caché : aucun dessin d'ombre) |
| G940 ombre dédiée sans copie | Fait | `CrowdShadow`, `retiredCrowdShadows`, `poseCrowdShadows`, `castCrowdShadow`, `crowdDrawnItems` supprimés ; cas « Shadow casters: a crowd member with a dedicated shadow casts it through the crowd's caster, without a copy (M10 L8c) » (tampons du périphérique identiques d'un membre dédié à deux, révision par la pose, retrait), « Shadow casters: a crowd entity's dedicated shadow plays its clip by index… » (clip par indice ; la pièce rigide n'élargit plus le cadre : même texel que sans elle), « M10-L8c a crowd member's dedicated shadow falls where the ordinary one does; the clip is taken by index » (pixels : ombre dédiée à 0,7–1,3 fois l'ordinaire au même endroit, deux clips : deux ombres) |
| Cache des vues | Fait | une foule animée change la révision de ses membres : les vues qui la voient sont redessinées comme un caster `kMovable` ; immobile : gardées (cas renderer ci-dessus, `viewsUpdated` 0) |
| Coût | Mesuré | cas « M10-L8c crowd shadow cost: 1, 10 and 100 dedicated members and 500 ordinary, GPU timers and CPU time » (1280 × 720, membre de 656 sommets, animé, médiane des 10 dernières de 40 images) ; avant (copie) et après, tableau ci-dessous. Indicatif : machine chargée (charge 16 à 20, autres compilations), valeurs de deux ou trois passages |
| Règle 2 (rien ne change par défaut) | Fait | `AnimatedModelComponent::castShadows` vaut faux par défaut ; l'API simple ne fait pas de foules ; la démo n'a pas d'entité `kCrowd` (sa foule `--scene anim` n'a pas de plugin d'ombres). Cas ci-dessus : `castShadows` faux, aucun dessin d'ombre de la foule. Changement seulement pour un programme qui mettait déjà `castShadows` à vrai sur des membres (G993, A134 (d)) |
| Règles 4, 5, 10, 11 | Fait | aucun appel graphique hors de `src/rhi/<backend>/` ; `renderer` ne connaît pas `anim` (`check_layers` : 0 violation) ; erreurs par `core::Result` ; capacité inchangée (sans foules, pas d'ombre de foule) |
| Tests et contrôles | Fait | `-tc='*M10-L8c*,*M10 L8c*,*M10 L8*,*M10-L8*,*Shadow casters*'` (sans le coût) : 26 / 26 cas, 3 842 assertions ; suites `anim/crowd*`, `shadows*`, `renderer/shadows*`, `app/crowd-shadows/gpu` (sans le coût) : 49 / 49 cas, 12 584 assertions (après la fusion de `milestone/M10` avec L7 et L8b) ; OpenGL et Vulkan, validation Vulkan à 0 (les cas la vérifient) ; `make check` OK (dépôt, couches 0, isolation 0, 166 en-têtes autonomes, maths déterministes, jeu sans état). Après la fusion de `milestone/M10` du 2026-12-10 (L4b, L8b, L7b, L7d, L7c-1 à L7c-5) : `make all-debug` et tests sans avertissement ; `-tc='*L8c*'` (sans le coût) **5 / 5** (738 assertions) ; `-tc='*L8*'` (sans le coût) **67 / 67** (424 039 assertions) ; suites `renderer/shadow*`, `anim/crowd*`, `app/crowd-shadows/gpu`, `shadows*`, `*transparent-shadow` (sans le coût) **67 / 67** (434 002 assertions) ; `make check` OK (385 fichiers, 0 violation de couche, 0 infraction d'isolation, 173 en-têtes autonomes). Suite complète et ASan : CI |
| Documentation | Fait | `src/renderer/README.md` (« Sources de casters »), `src/anim/README.md`, `src/app/README.md` ; site : `guides/rendu-3d/ombres.md` (« Une foule »), `guides/animation/foules.md` (« Ombres »), `reference/en-tetes.md` ; `docs/GAPS.md` G199, G353, G620, G940, G990 à G994 ; `docs/QUESTIONS.md` A134 point 6 ; `docs/02` ANIM-04 (preuve des ombres) |

Coût (avant : copie d'un modèle animé par membre dédié, binaire de `c5c6979c` ; après : L8c). Passe d'atlas : minuterie GPU
`shadow.atlas` ; CPU : image entière. La passe de scène n'est pas comparée : le sol du cas « après » reçoit les ombres, pas celui du
binaire « avant ».

| Cas | Passe d'atlas avant → après | CPU par image avant → après | Première image avant → après | Tampons créés | Appels d'ombre |
| --- | --- | --- | --- | --- | --- |
| OpenGL, 1 dédié | 1,1–1,9 → 1,4–2,8 ms | 0,7–1,2 → 0,8–1,7 ms | 0,8–1,5 → 0,7–2,6 s | + 18 → + 11 | 1 → 1 |
| OpenGL, 10 dédiés | 2,6–3,1 → 2,6–6,4 ms | 0,5–1,7 → 0,5–1,6 ms | 1,0–4,2 → 0,7–1,7 s | + 90 → + 11 | 6 → 6 |
| OpenGL, 100 dédiés | 3,0–6,7 → 3,2–5,1 ms | 2,2–6,3 → 0,7–2,0 ms | 9,3–20,8 → 0,6–1,6 s | + 810 → + 11 | 182 → 8 |
| OpenGL, 500 ordinaires | 0,7–1,3 (rien) → 4,2–7,1 ms | 0,5–1,8 → 0,8–3,1 ms | 0,4–1,2 → 0,5–1,9 s | + 10 → + 11 | 0 → 1 (223 instances) |
| Vulkan, 1 dédié | 1,3–1,6 → 1,3–1,6 ms | 0,9–3,3 → 1,1–3,1 ms | 0,4–1,3 → 0,5–1,2 s | + 18 → + 11 | 1 → 1 |
| Vulkan, 10 dédiés | 2,4–4,2 → 2,6–3,9 ms | 1,4–4,3 → 1,4–3,0 ms | 0,9–2,3 → 0,4–1,3 s | + 90 → + 11 | 6 → 6 |
| Vulkan, 100 dédiés | 3,7–5,7 → 2,8–3,8 ms | 18–44 → 1,3–3,3 ms | 8,3–20,3 → 0,4–0,7 s | + 810 → + 11 | 182 → 8 |
| Vulkan, 500 ordinaires | 1,1–1,2 (rien) → 3,4–6,8 ms | 1,3–3,1 → 1,0–3,6 ms | 0,3–0,9 → 0,5–1,1 s | + 10 → + 11 | 0 → 1 (223 instances) |

Lecture : pour les membres dédiés, la copie coûtait surtout à la création (un `AnimatedModel` par membre : 6 à 20 s de première image
et 810 tampons pour 100 membres) et au CPU (pose de chaque copie : 18 à 44 ms sous Vulkan pour 100) ; le caster de la foule ne crée
rien par membre (les 11 tampons sont ceux de la foule), dessine un appel instancié par vue et par lot (8 au lieu de 182), et la passe
d'atlas reste du même ordre. Les 500 membres ordinaires projettent maintenant (avant : rien, G199) : 2 à 6 ms de GPU de plus pour
l'atlas (223 membres dans les vues), un appel par vue. Commande : `cd apps/demo && nice -n 10 ./bin/tests/tests -tc='M10-L8c crowd
shadow cost*' -s`.

## M10 lot L7c-1 : UV2 des lightmaps (REN-16, A138)

Branche `feat/M10-L7c1-uv2` (depuis `milestone/M10`), 2026-12-10. Linux x64, g++ 13.3, Mesa 26.1.6 (Xe KMD), Intel Arc partagé,
OpenGL 4.6 et Vulkan 1.3. Premier des sept sous-lots des lightmaps (A138) : UV2 générées, stockées et envoyées au GPU ; aucune
lightmap encore. **REN-16 : inchangé (Partiel)**. Limites : G1005 à G1009.

| Fonction | État | Preuve |
| --- | --- | --- |
| xatlas par vcpkg, sans code copié | Fait | overlay port `tools/vcpkg-ports/xatlas` (commit `f700c779` épinglé, SHA512, `CMakeLists.txt` d'installation, licence MIT, `usage`), `vcpkg-configuration.json` (`overlay-ports`), `vcpkg.json`, `-lxatlas` (`tools/engine-sdk/engine.mk`), clés de cache de la CI sur le port ; `~/vcpkg/vcpkg install` n'ajoute que `xatlas:x64-linux@2022-07-25` (11 s, aucun paquet retiré) ; construit sans multithread et sans contraction FMA |
| `generateLightmapUvs` | Fait | `include/orosmo/assets/lightmap_uv.hpp`, `src/assets/lightmap_uv.cpp` (`LightmapUvOptions` : `hardAngle`, `packMargin`, `angleError`, `areaError`, `resolution` ; `LightmapUvReport` ; `measureUvDistortion`) ; `tests/assets/lightmap_uv_tests.cpp`, suite `assets/lightmap_uv` : cube soudé, tore, sphère, grille rastérisés sur le CPU (`tests/assets/chart_raster.hpp`) : tout dans [0, 1]², aucun texel partagé entre deux charts, marge ≥ `packMargin` texels, attributs suivis ; `hardAngle` découpe le cube en charts plates ; distorsion mesurée ; entrées invalides refusées (`kInvalidArgument`) |
| Déterminisme | Fait (une plateforme, G1006) | cas « generateLightmapUvs is deterministic » (tore, sphère, cube : mêmes octets) ; `bakePrimitive` deux fois : même `.omesh` |
| Cuisson et formats | Fait | `BakeOptions::generateLightmapUvs` (UV2 générées seulement sans `TEXCOORD_1` ; un `TEXCOORD_1` donné est gardé), `UvEncoding`, `.omesh` v2 (bit 8 : uv1 en unorm16 si tout est dans [0, 1]) ; `.asset` v2 (`kAssetFormatVersion`, `compileObject` les génère pour `shadow.static`, `assetKind` lit la v2) ; `docs/FORMATS.md` ; cas « .omesh version 2 … version 1 still read » et « .asset version 2 … version 1 file is still read » (aller-retour unorm16 à 1/65535 près, fichiers v1 relus, bit 8 refusé en v1) ; `BakedPrimitive::uv1Encoding` vaut `kHalf` par défaut (comme `uv0` et la version 1 : une primitive remplie à la main est relue juste ; `bakePrimitive` et `readBakedMesh` règlent toujours le codage ; décision de l'auteur du 2026-12-10) |
| UV2 jusqu'au GPU | Fait | `MeshData::lightmapUvs`, `Mesh::kLightmapUvBinding` (2) et `kLightmapUvLocation` (11), `Mesh::lightmapUvBuffer` (hors de `vertexBuffers()`), `SceneRenderer::readsLightmapUv` ; `mesh.vert`, `mesh_textured.vert`, `mesh_pbr.vert` sous `OROSMO_LIGHTMAP` ; `render_model.cpp` remplit le flux depuis `uv1` |
| Vue de debug `uv2` | Fait | `DebugView::kLightmapUv`, `debug_view.frag` mode 4, `--debug-view uv2` (démo) ; `tests/renderer/aov_tests.cpp`, cas « M10-L7c1 the uv2 debug view … » : couleurs des UV2 lues dans l'image, maillage sans UV2 gris violet, **même image sous Vulkan et OpenGL** (écart ≤ 2 par canal), sans la vue l'image est celle d'un maillage sans UV2, validation 0 |
| UV2 analytiques de `MeshBuilder` | Fait | `MeshBuilder::enableLightmapUvs`, `lightmapUvs()`, `addVertex(vertex, uv2)` (cube 3 × 2, plan entier, sphère en bandes, rangées sur des étagères) ; `tests/renderer/mesh_lightmap_uv_tests.cpp` : mêmes règles (dans [0, 1]², aucun recouvrement, marge), format `kColored` inchangé sans l'option, erreurs, déterminisme |
| Rien ne change par défaut (règle 2) | Fait | le flux n'est lié que pour la vue `uv2` ; formats des sommets inchangés ; `.omesh` et `.asset` v1 relus ; suites `assets/*`, `renderer/mesh*`, `renderer/aov`, `renderer/debug` vertes |
| Documentation | Fait | A138, G1005 à G1009, `docs/FORMATS.md`, `README.md`, `src/ThirdParty/README.md`, `src/assets/README.md`, `src/renderer/README.md`, `CLAUDE.md` ; site : `guides/contenus/cuisson.md` (« UV2 des lightmaps »), `guides/rendu-3d/debug-visuel.md`, `reference/formats.md`, `reference/options-demo.md`, `reference/en-tetes.md`, `interne/renderer.md` |

Commandes (Linux) : `~/vcpkg/vcpkg install` (xatlas par l'overlay port) ; construit sous le verrou (`make demo-test
TEST_ARGS='-tc=__none__'`, sans avertissement) ; tests exécutés à part : `-tc='*M10-L7c1*'` **12 / 12** (14 011 assertions) ;
suites `assets/*`, `renderer/mesh*`, `renderer/aov`, `renderer/debug`, `apps/demo-debug-world`, `core/container*` **166 / 166** (19 497 assertions, OpenGL et Vulkan, validation 0) ; `*API-22*`, `*API-24*`, `*API-33*`, `*M10-L7*` **31 / 31** (15 068 assertions) ; `make check` vert (371 fichiers, 0 violation de couche, 0 infraction d'isolation, 167 en-têtes autonomes). Démo `--headless --capture` non relancée (binaire de démo non construit ici : la règle 2 est vérifiée par le cas de la vue `uv2`, sous les deux backends). Suite complète et ASan + UBSan laissées à la CI (règle de l'auteur).

Démo : `make all-debug`, puis `apps/demo/bin/debug/main --debug-view uv2` (les maillages de la démo n'ont pas encore d'UV2 : gris
violet ; un `.asset` d'objet statique en a).

## M10 lot L7c-2 : atlas et texel G-buffer des lightmaps (REN-16, A138)

Branche `feat/M10-L7c2-atlas` (avec `milestone/M10` fusionné : L7c-1 #98, L7c-3 #95), 2026-12-10. Linux x64, g++ 13.3. Deuxième des sept sous-lots
des lightmaps (A138) : chaque instance statique reçoit sa place dans des pages d'atlas, et chaque texel son point de surface ;
code CPU, sans GPU. **REN-16 : inchangé (Partiel)**. Limites : G1035 à G1039.

| Fonction | État | Preuve |
| --- | --- | --- |
| Taille des rectangles | Fait | `include/orosmo/renderer/lightmap_atlas.hpp`, `src/renderer/lightmap/lightmap_atlas.cpp` : `measureLightmapInstance` (aire monde, aire UV2), `lightmapRectSize` (⌈`texelsPerUnit` × `lightmapScale` × √(aire monde / aire UV2)⌉, `resolution` imposée, bornes) ; cas « M10-L7c2 rectangle size … » : valeurs exactes, densité obtenue entre `texelsPerUnit` et un texel de plus |
| Packing skyline | Fait | `packLightmapAtlas`, `buildLightmapAtlas` (`LightmapAtlas` : `pageSize`, `pageCount`, `LightmapAtlasRect` : page, x, y, size, `scaleOffset` comme `unity_LightmapST`, `texelDensity`) ; cas « M10-L7c2 skyline packing … » : 400 carrés au hasard (graine fixe) × padding 0, 2, 5 × pages de 256, 1024, 1000 : pages ≤ `maxAtlasSize`, plusieurs pages, chaque carré dans sa page, **aucun recouvrement, `padding` respecté** entre toutes les paires, même résultat deux fois ; petit jeu : placement bottom-left, égalité départagée par l'indice, page réduite à 64 ; disposition figée (entiers : somme de contrôle identique partout) ; remplissage 65 à 70 % sur ce jeu difficile (carrés jusqu'à une page) |
| Texel G-buffer | Fait | `src/renderer/lightmap/lightmap_gbuffer.cpp` : `rasterizeLightmapGBuffer` → `LightmapGBuffer` (positions, normales, objets, couverture, `flags`, `texels`, `points` pour `LightmapTracer::bake`, `sharedTexels`) ; cas « covered area equals the expected area » (plan, cube tourné, sphère, 8 × 8 sous-échantillons : couverture = aire UV2 × côté² et = aire monde × densité² à 2 % près ; rien hors des rectangles) ; « triangles and charts smaller than a texel are still marked » (300 triangles de 1/100 et 1/10000 de texel, certains sur une arête ou un coin de texel : chacun marque 1 à 4 texels, point sur le triangle ; un cube entier dans 1 texel et dans 2 × 2 texels : tous valides, point sur la surface, texels partagés comptés) |
| Positions et normales exactes | Fait | cas « exact positions and normals on a plane » (texels pleins : centre du texel à 1e-5 près ; normale exactement (0, 1, 0) ; tous les points dans le plan) et « … on a rotated, non-uniformly scaled cube » (chaque point sur la surface du cube à 1e-5, normale = inverse transposée de la face qui porte le point ; texels pleins exacts ; sans normales : normale de la face, mêmes valeurs) |
| Déterminisme | Fait | aucun appel de la libm (`check_deterministic_math.py` couvre `src/renderer/lightmap/` et `lightmap_atlas.hpp`) ; cas « determinism: same bytes … » : 24 instances, 7 pages de 128, 47 299 texels : **mêmes octets** sans `TaskSystem`, avec 1 thread et avec 8 threads (deux fois), somme de contrôle figée |
| Vue de debug « texel density » | Fait (image CPU, G1037) | `lightmapTexelDensityImage` : damier d'un texel teinté par densité / `texelsPerUnit` (bleu, vert, rouge), magenta pour un texel partagé entre deux charts, gris sombre si vide ; cas « texel density debug view … » (couleurs vérifiées par objet ; image écrite avec `OROSMO_TEST_DUMP`) |
| Branché sur le traceur (L7c-3, G1035 traité) | Fait | réglages pris dans `LightmapSettings` (`LightmapAtlasSettings` retiré), `LightmapGBuffer::points` en `LightmapSurfacePoint` ; cas « M10-L7c2 atlas points baked by CpuLightmapTracer … » : sol de 4 × 4 m et cube de 1 m sous un soleil net, points de l'atlas passés à `CpuLightmapTracer::bake` (4 threads) : 1642 texels cuits, 2454 texels invalides comptés ; aucune valeur NaN ni négative ; dessus du cube = N·L exact ; sol tout ou rien (1050 éclairés, 106 à l'ombre : ombre de 1,2 à 2 m², attendu ≈ 1,56) ; faces tournées de l'autre côté à 0 (243) |
| Documentation | Fait | `src/renderer/README.md` (« Lightmaps : atlas et texel G-buffer »), G1035 à G1039 |

Commandes (Linux) : construit sous le verrou (`make demo-test TEST_ARGS='-tc=__none__'`, sans avertissement) ; tests exécutés à
part : `-tc='*M10-L7c2*'` **11 / 11** (226 326 assertions) ; `lightmap/*` (atlas et traceur) **21 / 21** (244 068 assertions,
`ENGINE_TEST_NO_GPU=1`) ; `make check` vert (380 fichiers, 0 violation de couche, 0 infraction d'isolation, 171 en-têtes
autonomes, `check_deterministic_math` OK). Avant la fusion : `renderer/mesh` et `assets/lightmap_uv` 14 / 14. Suite complète et ASan + UBSan laissées à la CI (règle de l'auteur). Image de la vue :
`OROSMO_TEST_DUMP=<dossier> apps/demo/bin/tests/tests -tc='*M10-L7c2 texel density*'` → `m10-l7c2-texel-density.png`.

## Journal de développement du site (demande de l'auteur du 2026-12-10)

Branche `docs/M10-devlog` (depuis `milestone/M10`), 2026-12-10. Linux x64, g++ 13.3, Mesa 26.1.6, Intel Arc (Vulkan), Node 24.20.0.
Le site montre l'avancement : une entrée par lot (ce qui a changé, expliqué) et une par jalon (synthèse réécrite des lots, avec
comparaisons d'images et mesures). Méthode : `docs/06` (contenu d'une PR de lot, fin de jalon), `site/README.md`, « Journal de
développement ».

| Fonction | État | Preuve |
| --- | --- | --- |
| Partie `/journal/` de la vitrine (hors de Starlight, revue de l'auteur du 2026-12-10) | Fait | collection `journal` (`site/src/content.config.ts`, MDX sous `site/src/content/journal/<jalon>/`), pages `site/src/pages/journal/index.astro` et `[...slug].astro`, gabarit `site/src/layouts/Journal.astro` (charte Argile, barre latérale du journal seul : par jalon puis par lot ; sommaire repliable sous 60 rem), `site/src/data/journal.ts`, `site/src/styles/vitrine/journal.css` ; le groupe « Journal » est retiré de la barre latérale de la documentation ; mêmes adresses qu'avant (`/journal/m10/…`), donc pas de redirection ; liens « Journal » gardés (en-tête et pied de page de la vitrine et de la documentation) ; vu dans Chrome sans tête (1400 px et 420 px) |
| Accueil de la vitrine : dernier jalon | Fait | `site/src/components/vitrine/JournalApercu.astro` (après « Fait, partiel, absent ») : nom, état, « En bref », une comparaison, un lien ; rempli par le frontmatter de la synthèse du jalon le plus récent (`nom`, `etat`, `enBref`, `apercu`) ; le même « En bref » est en tête de `/journal/m10/` |
| Composants | Fait | `site/src/components/journal/Comparaison.astro` : « avant » à gauche du séparateur, « après » à droite ; le séparateur suit la main (glisser sur l'image : souris, doigt, stylet ; curseur natif dessous : flèches, Début, Fin). Corrigés après la revue : le curseur était inversé (la valeur comptait depuis la droite), et dans Starlight la règle d'espacement de `.sl-markdown-content` décalait l'image « après » superposée de 1 rem vers le bas (paires vues mal alignées ; les PNG l'étaient). Vérifié dans Chrome sans tête par CDP : souris à 80 % → séparateur à 614 px sur 768, doigt de 70 % à 20 %, 5 × flèche droite : 20 → 25, 2 × gauche : 23, Fin : 100, Début : 0. `Mesures.astro` (tableau et légende : GPU, résolution, méthode, source, « valeurs indicatives » si le GPU était partagé) ; styles dans les composants |
| Entrées M10 | Fait (jalon en cours) | `journal/m10/index.mdx` (synthèse, « En bref ») et une page par lot : L1 à L6, L8, L7 marqué « en relecture » (PR #89, écrit d'après les docs de sa branche, sans image : l'image relue est celle de L6, test « écart 0/255 ») ; mesures reprises des sections « M10 lot L… » ci-dessous. L7 : emplacement « Mesures » (temps réel contre cuit par image, cuisson, chargement) à refaire après la fusion de #89 ; valeurs provisoires lues sur la branche, GPU partagé (cas « GI GPU cost » : Vulkan captures 0,39 ms + projection 1,83 ms, OpenGL captures 43,8 ms ; cuisson Vulkan 791 ms puis 835 ms, OpenGL 2 334 ms puis 1 758 ms ; chargement non chronométré par les tests) |
| Images avant / après | Fait | 14 captures du moteur (7 paires, 960 × 540, Vulkan), sans retouche : `tests/journal/m10_captures_tests.cpp` (suite `journal/gpu`, ignorée par défaut, rien d'écrit sans `OROSMO_JOURNAL_DIR`) ; une fonction par paire construit scène et caméra, seul le réglage comparé change ; `checkAligned` : silhouette sur le fond identique et zone non touchée par l'effet identique (à 1 près), pour chaque paire (L2 : silhouette seule, la lumière change tout le sol) ; `OROSMO_JOURNAL_DIR=<dossier> ENGINE_TEST_BACKENDS=vulkan apps/demo/bin/tests/tests --no-skip --test-suite=journal/gpu` : 7 / 7 cas, 420 assertions (validation Vulkan à 0) ; images refaites : mêmes pixels que les précédentes (écart 0), WebP inchangés ; `site/scripts/journal-images.mjs` (WebP qualité 90) : 2,8 à 10,0 Ko par image, **94,8 Ko** en tout (`site/src/assets/journal/m10/`) |
| Mise à jour du 2026-12-10 (après #89) | Fait | `origin/milestone/M10` fusionné (L7, `fb2b4b9c`, sans conflit ; `etat.json` déjà à jour : Fait 69, Partiel 49, Absent 32) ; L7 marqué fusionné, « huit lots sur neuf » ; nouvelle entrée `journal/m10/l8b-une-ombre-par-entite.mdx` (L8b, PR à venir, texte du lot) et sa ligne, sa comparaison et sa note de coût CPU dans la synthèse ; images du test du lot (Vulkan, 128 × 128) converties sans perte (`journal-images.mjs --sans-perte`, 1,3 et 1,4 Ko, mêmes pixels que les PNG), cubes aux mêmes pixels dans les deux, seules les ombres diffèrent ; `Comparaison pixels` (fichier servi tel quel, agrandi sans lissage). `npm run build` 95 pages sans avertissement, `check-links` 10 263, `check-anchors` 2 765, `check-etat`, `check-extraits` verts ; `make check` vert |
| Revue revuo de #90 | Fait | `Comparaison.astro` : chaque image une seule fois dans la page (2 `img` au lieu de 4 ; le script superpose les deux, les légendes deviennent les étiquettes), `touch-action: pan-y`, au doigt le séparateur ne bouge qu'au glissement et revient sur `pointercancel`, position arrondie au pour cent comme le curseur natif ; vérifié par CDP (souris à 80 % → 614 px sur 768 ; doigt 70 → 20 % ; appui seul : rien ; glissé puis annulé : retour à 20 % ; flèches, Début, Fin ; étiquettes à 8 px et 760 px). `journal-images.mjs` crée le dossier de sortie. `ordre` décimal documenté (L8b : 8.5). Synthèse : L7 fusionné |
| Pages des anciens jalons (demande de l'auteur du 2026-12-10, branche `docs/journal-anciens-jalons`) | Fait | une synthèse courte par jalon terminé, sans lots : `site/src/content/journal/{m00,m0,m1,m1-bis,m2,m3,m3-bis,m4,m5,m6,m8,api,m14,m15}/index.mdx`, plus `m9/` (« en attente », hors de `dev` et de `main`) ; M7 supprimé : une ligne dans `/journal/` (A39). Chaque page : dates (premier commit, fusion dans `main`, tirées de git), version, « En bref », apports, chiffres, limites, liens vers `docs/releases/` et la documentation ; tout vient des notes de version, de ce fichier ou de git. Schéma : `debut`, `fin`, `version`, état `en attente` (`site/src/content.config.ts`) ; ordre (`site/src/data/journal.ts`) : jalon en cours d'abord, puis par `fin` ; barre latérale : groupe M10 avec ses lots, puis « Jalons précédents » ; l'accueil de la vitrine montre toujours M10. Images déjà dans le dépôt, légende avec source et date : trois références de `docs/BASELINE/reference/` en WebP (`site/src/assets/journal/{m4,m5,m8}/`, 32 à 38 Ko), `ecran-reglages.webp` (M15) et `orosmo-instances-clair-1600x900.webp` (API) réutilisés. `npm run build` 110 pages sans avertissement, `check-links` 11 436, `check-anchors` 2 825, `check-etat`, `check-extraits` verts ; `make check` vert ; vu dans Chrome sans tête (1400 et 420 px) |
| Contrôles | Fait | `npm run build` (93 pages, sans avertissement), `check-links` (9 993 liens, 0 cassé ; moins qu'avant car la barre latérale de la documentation ne liste plus le journal), `check-anchors` (2 731, 0 cassé), `check-etat`, `check-extraits` verts ; `make check` vert (367 fichiers, 0 violation de couche, 0 infraction d'isolation, 165 en-têtes autonomes) ; `make demo-test TEST_ARGS='-tc=__none__'` sans avertissement |

## M10 lot L8b : une ombre par entité pour un maillage partagé (G941, reste de G353)

Branche `feat/M10-L8b-casters-partages` (depuis `origin/milestone/M10`, `c5c6979c`), 2026-12-10. Linux x64, g++ 13.3, Mesa,
Intel Arc, OpenGL 4.6 et Vulkan 1.3. Décision de l'auteur sur A134 (point 5 : corriger dans M10, un caster par entité) ; restes :
G985, G986.

| Fonction | État | Preuve |
| --- | --- | --- |
| Un caster par entité `kSingle` (maillage partagé) | Fait | `src/app/scene_render_system.cpp` : `Impl::castEntity` (caster maillage par entité, clé `entityKey`, posé à sa place, avec la boîte du maillage, ombre dédiée ou non ; refait si le maillage ou la mobilité change) ; plus de caster par maillage (`MeshCaster`, `ensureMeshCaster`, `placeMeshCaster` retirés) ; cas « Shadow casters: entities sharing a mesh each cast their own shadow, where they are (M10 L8b, G941) » (OpenGL et Vulkan, vue de dessus 128 × 128 : trois cubes d'un même maillage, 722 / 760 / 722 pixels assombris dans chaque bande, contre 0 / 0 / 722 avant ; entité détruite : 0 dans sa bande, les autres gardées ; changement de maillage suivi ; ombre dédiée de l'une : les deux ombres restent) |
| Modèles animés partagés | Fait | `Impl::ensureModelCasters`, `placeModelCasters`, `dedicateModel`, `castFromProxy` par (entité, modèle) (`ModelKey`) : un caster par dessin du modèle ET par entité, posé après le `setTransform` de cette entité (même pose, plusieurs places) ; le modèle d'ombre de `setShadowLod` aussi ; cas « Shadow casters: entities sharing an animated model each cast their own shadow (M10 L8b, G941) » (deux bras, 168 et 189 pixels assombris, 0 et 0 avant ; bras détruit : son ombre part) |
| Cycle de vie, cache | Fait | casters retirés à la fin du `draw` où l'entité ne les demande plus (détruite, cachée, sans ombre, `kCrowd`), ou quand la ressource disparaît (`forgetStale`) ; le cache des vues fixes suit l'empreinte du contenu (`gatherCasters`), une entité fixe a son caster `kStatic` (plus de caster « mixte » partagé entre entités fixes et mobiles) ; `ShadowFeature::findCaster` (recherche dichotomique : `casters_` trié par identifiant) pour les réglages par caster, appelés une fois par entité et par image ; cas « Shadow casters: removed when… », « …keep their own dedicated shadow setting (M10 L8) » (trois casters, un par entité, à chaque étape) |
| Chemins gardés | Fait | `kInstanced` (`ObjectSet` instancié, API-26), ombres dédiées, foules (copies posées), modèles d'ombre : 37 cas `*M10 L8*,*M10-L8*,*Shadow casters*,*API-14*,*API-26*,*edicated*,*Shadows and HDR*` verts ; suites `*shadow*` : 46 cas verts ; `app/simple/gpu` liés aux ombres (`*hadow*,*API-26*,*API-14*,*API-12*,*API-13*`) : 34 cas verts ; validation 0 (`validationErrorCount` des cas) |
| Démo identique | Fait | la démo n'utilise pas la façade ; `--headless --capture` (Vulkan et OpenGL ; par défaut, `--ui off --shadows on`, `--ui off --shadows off`, `--scene mixed --shadows on --transparent-shadow dithered`) : `scene.png` **identique au pixel** à celle du binaire de la base (`c5c6979c`, construit à part) ; `ui.png` identique sauf 150 pixels du texte de mesure sous OpenGL (par défaut) |
| Coût mesuré | Fait (G985) | cas « Shadow casters: cost of 1000 kSingle entities sharing a mesh, measured (M10 L8b, G941) » (1 000 cubes d'un maillage, 320 × 240, 20 images après 5, deux passages, binaire de base et binaire du lot ; machine chargée, charge 15 à 17 sur 22 fils) : avec ombres, OpenGL **29 → 35 à 37 ms** de CPU du processus par image (165 à 194 ms au mur, les deux), Vulkan 38 à 68 → 47 à 49 ms (dans le bruit) ; 2 → 31 appels de dessin d'ombre (deux cascades mises à jour par image, les cubes hors d'une vue en sont rejetés) ; sans ombre, le dessin seul des 1 000 entités prend déjà 15 à 19 ms (OpenGL) et 39 à 67 ms (Vulkan) de CPU ; en `kInstanced`, l'image entière prend 5 à 13 ms. Proposition (non faite) : A134 |
| Tests et contrôles | Fait | cas ciblés ci-dessus ; `make check` vert (`check_layers` 0 violation, `check_api_isolation` 0 infraction) ; suite complète et ASan + UBSan laissées à la CI (règle de l'auteur du 2026-12-09) |
| Documentation | Fait | `src/app/README.md`, `include/orosmo/app/scene_render_system.hpp` ; site : `guides/rendu-3d/ombres.md` (« Ombres des composants de la façade »), `guides/application/facade.md` ; API simple inchangée (chaque modèle a déjà son `AnimatedModel`, une forme seule qui projette son maillage : G986) ; `docs/QUESTIONS.md` A134 (réponses de l'auteur) ; `docs/GAPS.md` G941 corrigé, G353 mis à jour, G985, G986 |

## M10 lot L8 : ombres dédiées sous toutes les lumières, cadre de la pose, cache (A80, G620 à G623)

Branche `feat/M10-L8-ombres-dediees` (depuis `milestone/M10`), 2026-12-09. Linux x64, g++ 13.3, Mesa 26.1.6, Intel Arc (MTL, Xe KMD),
OpenGL 4.6 et Vulkan 1.3. Périmètre : réponse de l'auteur à A80 (2026-12-09) ; choix faits ici : A134 ; restes : G940 à G944.

| Fonction | État | Preuve |
| --- | --- | --- |
| G620 ombres dédiées sous les projecteurs et les ponctuelles | Fait | `ShadowFeature::collectDedicated` (une demande par objet et par lumière qui l'atteint : portée, cône), `fitFor` → `fitSphereFromPoint` (`src/renderer/shadows.cpp`), `writeGpuData` (`ShadowGpuData::points.y` : nombre d'ombres dédiées locales), `shaders/rhi/shadow_receiver.glsl` `orosmoLocalDedicated` ; `gatherCasters` : les vues ordinaires de la lumière ne dessinent plus l'objet servi ; cas « fitSphereFromPoint: … » (sans GPU), « Dedicated shadow under a spot light and under a point light… » (OpenGL et Vulkan : vue depuis la lumière, ombre au bon endroit, l'objet hors des autres vues, lumière dans la sphère : ombre ordinaire), « M10-L8 a dedicated shadow under a spot light and under a point light » (API simple : deux images, ombres des deux lumières, plus de 300 pixels assombris chacune) |
| G620 `ObjectSet` | Fait | `ShadowFeature::setObjectDedicated`, `ObjectCasters::dedicated`, `VisibilityOptions::skipSlots` (`src/renderer/object_set.cpp`) ; cas « Dedicated shadow of one object of an ObjectSet… » (l'objet seul dans sa vue, plus dans les cascades : 3 dessins, 3 instances ; erreurs `kUnsupported`, `kInvalidArgument`, `kNotFound`) |
| G620 maillage partagé, réglage par entité | Fait | `src/app/scene_render_system.cpp` : `castEntity` (une entité `kSingle` à ombre dédiée a son caster), `placeMeshCaster` ; cas « Shadow casters: entities sharing a mesh keep their own dedicated shadow setting (M10 L8) » (trois entités, un maillage : 0 → 1 → 2 → 3 images dédiées, casters 1 → 2 → 3 → 3 → 1) et « M10-L8 two alike shapes keep their own shadow setting… » (API simple, pixels) |
| G620 foules | Fait (copie par membre, G940 ; remplacé par le caster de la foule au lot L8c, voir « M10 lot L8c ») | `SceneRenderSystem::Impl::poseCrowdShadows`, `castCrowdShadow` ; cas « Shadow casters: a crowd entity with a dedicated shadow casts it from a posed copy of its model (M10 L8) » (une image, révision par la pose, retirée au retour à 0 et à la destruction ; la foule seule ne projette toujours rien) |
| G621 cadre qui suit la pose | Fait | `include/orosmo/anim/pose_bounds.hpp` (`poseBoundsParts`, `poseBounds`), `AnimatedModel::poseBounds`, `poseHash` ; `posedSphere` (modèle et modèle d'ombre de `setShadowLod`) ; `sphereOfModel` sans la marge de 1,5 ; suite `anim/pose-bounds` (chaque sommet déformé dans la boîte, au repos et coude porté à 3 m) ; cas « M10-L8 an animated model's dedicated shadow is framed on its pose… » (rayon du cadre > 1,5 m, ombre de la partie éloignée présente) |
| G622 cache et budget | Fait | `ShadowFeature::prepare` (action `kFull` seulement si la matrice ou une empreinte change ; première image hors budget ; `ShadowStats::dedicatedUpdated`) ; cas « Dedicated shadow cache: a still object is not redrawn… » (immobile : 0 mise à jour, 0 passe ; déplacé ou déformé (révision) : sa seule vue redessinée ; deux à la fois avec un budget de 1 : une par image, l'autre gardée ; lumière qui tourne : toutes refaites au rythme du budget) ; « a nearer dedicated shadow takes the tile… » : 3 vues mises à jour au lieu de 4 (celle qui ne change pas est gardée) |
| G622 coût GPU mesuré | Fait | cas « Dedicated shadows GPU cost… » (minuteries GPU du profileur, `waitIdle` après chaque image, 40 images par cas, médiane des 10 dernières ; 1280 × 720, réglages par défaut, huit boules de 1024 redessinées à chaque image)  : passe de l'atlas avec les huit images dédiées **+ 1,4 à 4,7 ms** (OpenGL, quatre passages : 2,3 à 7,5 ms contre 1,0 à 2,8 ms pour les mêmes boules dans les quatre cascades seules) et **+ 2,6 à 4,8 ms** (Vulkan, trois passages : 3,9 à 7,8 ms contre 1,3 à 3,1 ms), soit 0,2 à 0,6 ms par image de 1024 ; passe de scène qui les lit : + 0,5 à 3,1 ms (OpenGL), + 1,0 à 2,7 ms (Vulkan) ; immobiles : aucune image redessinée, seule la lecture reste. GPU partagé avec d'autres suites de tests pendant la mesure : écarts d'un passage à l'autre jusqu'au triple, à refaire au calme (G944) |
| G623 avertissement | Fait | `ShadowFeature::warnShrunk`, `Request::asked`, `ShadowStats::shrunkViews` ; cas « Shadow sizes reduced to fit the atlas: one warning in the log per change, not one per frame (M10 L8, G623) » (1, puis 0 sur les images suivantes, puis 1 au changement) |
| Règles 2, 4, 10, 11 | Fait | images existantes : démo `--headless --capture` (Vulkan et OpenGL ; par défaut, `--ui off --shadows on`, `--ui off --shadows off`, `--scene mixed --shadows on --transparent-shadow dithered`) : `scene.png` **identique au pixel** à celle du binaire de la base du lot (`14cb372d`, construit à part) ; `ui.png` identique sauf 70 à 84 pixels du texte de mesure, qui diffèrent autant entre deux lancements du binaire de base ; aucun appel d'API graphique hors de `src/rhi/<backend>/` (`make check`) ; erreurs par `core::Result` ; pas de capacité nouvelle |
| Tests et contrôles | Fait | suite complète avant la fusion de `origin/milestone/M10` (`make -C apps/demo test`, release) : 1315 / 1317 cas (446 333 assertions), les deux échecs étant des mesures de temps sur le GPU chargé (« API-27 a heavy scene… » ; « SSR GPU cost… » sous Vulkan, corrigé : `waitIdle` après chaque image), verts relancés seuls ; après la fusion : 78 / 78 cas des ombres, des lumières et de SSR (`--test-case='*edicated*,*M10 L8*,*M10-L8*,*Shadow casters*,*pose*,*API-40*,*M10-L1*,*area*,*SSR*'`) ; ASan + UBSan et la suite complète après fusion laissés à la CI (règle de l'auteur du 2026-12-09) ; `make check` vert (`check_layers` 0 violation, `check_api_isolation` 0 infraction) ; démo `--headless --capture` : « Vulkan validation: 0 error/warning message(s) » sur les quatre lancements Vulkan, OpenGL sans message |
| Revue de la PR #85 (CodeRabbit, CI) | Fait | `shadow_receiver.glsl` (projecteur : ombre dédiée lue hors de la tuile ordinaire ; ponctuelle : portée `spotNear` / `spotRange` pour les deux images) ; `fitSphereFromPoint` (refusée si `spotNear` coupe la sphère) ; `ShadowFeature::prepare` (inscriptions d'objets retirés oubliées ; vues ordinaires redessinées hors budget l'image où un objet devient dédié), `allocateTiles` (recherche arrêtée à la première dédiée sans place), `gatherCasters` (génération et maillage du niveau 0 dans l'empreinte), `warnShrunk` (signature triée) ; `anim::poseBounds` (poids non normalisés) ; `castCrowdShadow` / `poseCrowdShadows` (clip par indice, éléments que la foule dessine) ; cas « Dedicated shadow under a local light: read outside the spot's ordinary tile… », « Caster that becomes dedicated… », « Dedicated shadows beyond the atlas room… », « Shadow sizes reduced… another order… », « …a reused slot is another object… », « poseBounds follows weights that do not sum to 1… », « Shadow casters: a crowd entity's dedicated shadow plays its clip by index… » ; test G623 : compte des avertissements regroupés par le journal (échec CI Mesa). Local (Linux, Intel Arc, Mesa, OpenGL et Vulkan) : 55 cas ciblés (`--test-case='*M10 L8*,*M10-L8*,*pose*,*Shadow casters*,*API-14*,*SSR GPU cost*'`) verts, `make check` vert ; suite complète et ASan + UBSan laissées à la CI |
| Documentation | Fait | `src/renderer/README.md`, `src/anim/README.md` ; site : `guides/rendu-3d/ombres.md` (« Ombres dédiées »), `guides/application/api-simple.mdx`, `reference/api-simple.md`, `interne/renderer.md` ; `docs/QUESTIONS.md` A80 (réponse) et A134 ; `docs/GAPS.md` G620, G621, G623 fermés, G622 en partie, G290, G353 mis à jour, G940 à G944 ; `docs/05` (L8) |

## M10 lot L2 : lumières de surface (REN-42)

Branche `feat/M10-L2-lumieres-surface` (depuis `milestone/M10`), 2026-12-09. Linux, GCC 13.3, Mesa (Vulkan et OpenGL).
Décisions à confirmer : A131 (table LTC dans le tampon des lumières, unités, portée, ombre approchée, noms). Limites : G910 à G915.

| Fonction | État | Preuve |
| --- | --- | --- |
| Rectangle et disque (`LightType::kRect`, `kDisk`) | Fait | `include/orosmo/renderer/area_light.hpp` (`rectLight`, `diskLight`, `RectLightDesc`, `DiskLightDesc`, `areaLightPolygon`), `src/renderer/area_light.cpp` ; suite doctest `renderer/area-light` (`tests/renderer/area_light_tests.cpp`) : 7 cas, 304 assertions |
| LTC (Heitz et al. 2016) : spéculaire GGX et diffus | Fait (précision : G912) | `shaders/rhi/area_lights.glsl` (`ltcIntegrate`, `areaLightIntegrals`), branches de `mesh_pbr.frag`, `mesh.frag`, `simple_height.frag` ; table `src/renderer/ltc_table.cpp` générée par `tools/ltc_fit.py --size 32 --samples 32` ; facteur de forme à 10⁻⁴ près des formules analytiques, intégration par polygone à 0,2 % de l'intégrale numérique de la LTC, norme à 2 % ; spéculaire à 1–10 % de GGX dans le lobe (rétrodiffusion rasante : G912) ; GLSL identique au CPU (calcul GPU, 1e-3) |
| Agencement GPU | Fait | `GpuLight` 112 octets (`static_assert`, `light.hpp`), table entre l'en-tête et le tableau (`kLightTableOffset` 48, `kLightArrayOffset` 32816) ; cas « std430 layout » |
| Clusters du forward+ | Fait | `shaders/rhi/light_clusters.comp` : sphère portée + demi-diagonale et demi-espace devant une lumière à une face ; `areaLightTouchesBox` ; rendu forward+ identique au forward (tolérance 1/255) |
| Ombre approchée | Partiel (G910) | `ShadowFeature` : projecteur au centre, demi-angle 75° (`kAreaShadowHalfAngle`) ; cas API simple : au moins une vue d'ombre |
| API simple | Fait | `Scene::areaLight`, `Scene::diskLight`, `Scene::setLightSize`, `Scene::setTwoSided`, `Entity::setLightSize`, `Entity::setTwoSided` (`include/orosmo/app/simple.hpp`) ; `LightComponent::width`, `height`, `widthAxis`, `twoSided` réfléchis ; cas « REN-42 areaLight and diskLight » (`tests/app/simple_light_tests.cpp`) |
| Plan éclairé par un rectangle (Vulkan et OpenGL) | Fait | cas GPU de `renderer/area-light` : centre du plan = facteur de forme analytique (+ spéculaire), à 2,5/255 et à 5 % du facteur pur |
| Images existantes inchangées (règle 2) | Fait | démo `--headless --capture --ui off`, avec et sans `--shadows on`, OpenGL et Vulkan : `scene.png` identique à l'ancien binaire (écart max 0) ; Vulkan : « 0 error/warning message(s) » |

Commandes : `make demo-test` : **1286 cas, tous verts** ; `make check` : vert (357 fichiers, 0 violation ; 160 en-têtes autonomes) ;
`make demo-test SANITIZE=address,undefined` (après `make fclean demo-fclean`) : **1286 cas verts, aucun rapport ASan ni UBSan**.

## M10 lot L1 : ombres des lumières ponctuelles et des projecteurs larges (REN-09, G174)

Branche `feat/M10-L1-ombres-ponctuelles` (depuis `milestone/M10`), 2026-12-09. Linux, g++ 13.3, Intel Arc (Mesa, Xe KMD),
OpenGL et Vulkan. Choix : **six vues perspectives dans l'atlas d'ombres** plutôt qu'une cubemap (aucune capacité nouvelle du RHI ;
justification : `src/renderer/README.md`, « Ponctuelles et projecteurs larges » ; A129).

| Fonction | État | Preuve |
| --- | --- | --- |
| REN-09 ombres des lumières ponctuelles | Partiel (PCSS et ombres d'horizon : M10 L4) | `src/renderer/shadows.cpp` `fitPointFace`, `pointShadowFace`, `pointFaceNdc`, `pointShadowTanHalf` ; `src/renderer/shadow_feature.cpp` `collectRequests` (six faces, `kCubeLayer`), `writeGpuData` (`ShadowGpuData::point*`), budget par lumière entière ; `shaders/rhi/shadow_receiver.glsl` `orosmoPointShadow` ; `tests/renderer/shadow_tests.cpp` : « Point shadow faces: right-handed bases… », « Point shadow atlas budget… » (sans GPU), « Point light shadow: spheres all around the light… » (ombres exactes dans les six faces, éclairé aux arêtes du cube, cache), « Point light shadow in mesh.frag… » (forward et forward+), « Point light shadows: at most maxPointShadows… » (OpenGL et Vulkan, validation à 0) ; `make demo-test` : **1286 / 1286** cas (440 074 assertions) et `test_game_static` OK ; `make check` vert ; démo `--headless` (Vulkan et OpenGL, ombres `on` et `off`) : « Vulkan validation: 0 error/warning message(s) », captures `--ui off --shadows on`, `--scene mixed --shadows on --transparent-shadow dithered` et sans ombres **identiques au pixel** à celles du binaire d'avant le lot, et dans la tolérance (8, 2 %) de `docs/BASELINE/reference/` |
| G174 projecteur de plus de 85° | Fait | `ShadowFeature::collectRequests` (cône trop large : faces d'un cube, `pointShadowFacesForCone`) ; « Wide spot shadow (more than 85 degrees)… », « Point shadow faces for a wide spot… » |
| API simple | Fait | `Scene::pointLight(...).setShadow(Shadow::Cast)` (pas par défaut, G925, A129), projecteur large ombré sans avertissement, `pointResolution` des qualités Low et Medium (`src/app/simple.cpp` `shadowSettings`) ; `tests/app/simple_light_tests.cpp` « M10-L1 a point light casts a shadow when asked… » (OpenGL et Vulkan) |
| Documentation | Fait | `src/renderer/README.md`, `site/src/content/docs/guides/rendu-3d/ombres.md` (« Lumières ponctuelles et projecteurs larges »), `guides/application/api-simple.mdx`, `reference/api-simple.md`, `interne/renderer.md` ; `docs/GAPS.md` G156 mis à jour, G174 fermé, G922 à G925 |

## M10 lot L3 : réflexions écran (REN-15, A132)

Branche `feat/M10-L3-ssr` (depuis `milestone/M10`), 2026-12-09. Linux x64, g++ 13.3, Mesa 26.1.6, Intel Arc (MTL), OpenGL 4.6 et
Vulkan 1.3. **REN-15 : Absent → Partiel** (réflexions écran faites ; éclairage global par sondes : lot L6). Choix d'architecture :
A132 ; limites : G916 à G921.

| Fonction | État | Preuve |
| --- | --- | --- |
| Effet `post.ssr` (plugin du graphe, après l'IBL, avant bloom et tonemapping) | Fait | `include/orosmo/renderer/ssr.hpp`, `src/renderer/post/ssr.cpp` (`SsrFeature`, `SsrSettings`), `shaders/rhi/post/ssr.frag`, `ssr_common.glsl`, `ssr_hiz.comp` ; lit les AOV normales, matériau, profondeur linéaire, albédo (REN-21) ; passes `post.ssr.hiz` (compute), `post.ssr.trace`, `post.ssr.copy` ; règle 4 : `make check` (`check_api_isolation` 0 infraction) |
| Marche Hi-Z ou linéaire selon `Capabilities` (règle 11) | Fait | `ssrTraceFor` (Hi-Z si `compute` et `preferHiZ`, sinon linéaire) ; références CPU `ssrTraceLinear`, `ssrTraceHiZ`, `ssrBuildPyramid` ; suite `renderer/ssr` : « SSR settings… », « SSR pyramid… », « SSR reference traces… » (les deux marches touchent le mur au même pixel, à 2 près) |
| Fondus (bords de l'écran, rugosité avec seuil, distance) | Fait | `ssrRoughnessFade`, `ssrEdgeFade`, `ssrDistanceFade` (mêmes formules dans `ssr_common.glsl`) ; cas « SSR fades… », « SSR ray… » (rayon coupé au bord et avant le plan proche, profondeur corrigée en perspective) |
| Repli sur l'IBL pour les rayons perdus | Fait | composition `scène + intensité × confiance × S × (touché − E)` (A132 point 4) ; cas GPU « SSR with IBL… » (OpenGL et Vulkan) : le pixel du bord, dont le rayon ne touche rien, garde le reflet bleu de l'IBL à 2/255 près ; là où le cube est trouvé, il remplace le ciel |
| Sol miroir sous un cube coloré | Fait | cas GPU « SSR on a mirror floor… » (OpenGL et Vulkan, marche linéaire et Hi-Z) : le rouge du cube apparaît dans le sol avec SSR (+60 au moins), pas sans ; effet enregistré mais éteint ou sol rugueux : image inchangée (±1) ; validation 0 |
| Rugosité et métal des maillages par défaut | Fait | `Mesh::setSurface` / `clearSurface` (`include/orosmo/renderer/mesh.hpp`, bits de `info.y`), `shaders/rhi/mesh.frag` (AOV matériau) ; `MeshRenderer::roughness` / `metallic` (`src/app/scene_render_system.cpp`) ; sans appel, l'AOV d'avant (0,5 ; 0) |
| Façade et API simple | Fait | `Application::enableReflections` / `removeReflections` / `reflections` ; `Game::enableReflections(ReflectionQuality)`, `setReflections`, `setReflectionStrength`, `Shape::roughness` / `metallic`, `Entity::setRoughness` / `setMetallic` ; `tests/app/simple_reflection_tests.cpp` (suite `app/simple/gpu`, 2 cas, OpenGL et Vulkan) : sans `enableReflections` rien n'est ajouté et l'image est identique (écart 0) ; avec, le reflet du cube apparaît, éteint ou de force 0 l'image est celle sans reflet (±1), `detach` retire l'effet |
| Désactivé par défaut (règle 2) | Fait | rien d'enregistré sans `enableReflections` ; démo inchangée : `apps/demo/bin/debug/main --headless --capture` en Vulkan (« Vulkan validation: 0 error/warning message(s) ») et `--api opengl` (aucun message) |
| Coût GPU mesuré | Fait | cas « SSR GPU cost… » (minuteries GPU du profileur par passe, 1280 × 720, 64 pas, Intel Arc, release) : **Vulkan** : marche linéaire 2,13 ms ; Hi-Z 1,46 ms + pyramide 0,45 ms ; recopie 0,15 ms (passe de scène 0,33 ms). **OpenGL** : linéaire 2,03 ms ; Hi-Z 1,50 ms ; recopie 0,09 à 0,11 ms (scène 0,41 ms) ; la pyramide en compute n'est pas mesurée sous OpenGL (0,0006 ms lu, G921) |
| Documentation | Fait | `src/renderer/README.md` (« Réflexions écran ») ; site : `guides/rendu-3d/post-traitement.md`, `guides/application/api-simple.mdx`, `reference/api-simple.md`, `interne/renderer.md`, `projet/etat.md` ; `site/src/data/etat.json` régénéré (`node scripts/etat.mjs` : Fait 68, Partiel 46, Absent 36) |

Commandes (Linux) : `make all-debug` sans avertissement ; `make demo-test` (construit sous le verrou, exécuté à part) : **1289 / 1289
cas** (438 343 assertions), dont 11 nouveaux (9 `renderer/ssr*`, 2 `app/simple/gpu`) ; `make check` vert (356 fichiers, 0 violation de
couche, 0 infraction d'isolation, 160 en-têtes autonomes) ; ASan + UBSan depuis un arbre propre (`make fclean`, puis
`make demo-test SANITIZE=address,undefined`, exécuté avec `ASAN_OPTIONS=alloc_dealloc_mismatch=0` pour `libshaderc`, G76) :
**1289 / 1289 cas**, aucun message ASan ni UBSan. Formatage : `clang-format` 23.1.1 (celui de l'extension C++ de VS Code,
aucun autre ici) appliqué aux quatre fichiers C++ neufs seulement (les fichiers existants ne sont pas au format de cette version :
G135).

## M10 lot L5 : objets lumineux qui éclairent (REN-43, A133)

Branche `feat/M10-L5-objets-lumineux` (depuis `milestone/M10`, après L2 et L3), 2026-12-09. Linux x64, g++ 13.3, Mesa, Intel Arc,
OpenGL 4.6 et Vulkan 1.3. **REN-43 : Absent → Partiel** (formes simples par les lumières de surface de L2, maillages quelconques
approchés ; le reste par l'éclairage global, L6). Choix à confirmer : A133 ; limites : G930 à G934 ; G862 traité en partie.

| Fonction | État | Preuve |
| --- | --- | --- |
| Conversion forme → lumières | Fait | `include/orosmo/renderer/glow_light.hpp`, `src/renderer/glow_light.cpp` (`GlowSource`, `GlowShape`, `appendGlowLights`, `glowArea`, `glowPower`, `glowPointLight`) : plan et disque → lumières de surface à une face par face émettrice (deux dos à dos s'il est double face), cube → une par face, sphère → ponctuelle de même aire, maillage plat → rectangle à deux faces, autre → ponctuelle de même aire au centre de sa boîte ; suite `renderer/glow-light` (`tests/renderer/glow_light_tests.cpp`) : taille, orientation (tournée, étirée), aire (ellipsoïde à 1,1 %) |
| Intensité | Fait | émission (couleur × force) = intensité des lumières de surface : un point blanc sous un plan reçoit émission × facteur de forme (à 3 % du rectangle de référence) ; sphère : émission × r² / d² (à 3 %, d = 1 à 3 m) ; ponctuelle de rayon équivalent pour un maillage (aire `Mesh::localArea`, déformée par \|det\|^(2/3)) |
| Pas d'auto-éclairage | Fait | lumières à une face posées `kGlowLightOffset` × (1 + demi-taille) devant chaque face, tournées vers l'extérieur ; tests : apport nul (≤ 1e-6) en 54 points des six faces d'un cube tourné et étiré, et sur un plan (dedans, bord, coin, deux faces) ; GPU : le pixel du cube lumineux ne change pas (±2) quand son choix est activé. Les lumières ne projettent pas d'ombre (`ShadowMode::kNone`, G930) |
| Budget et repli | Fait | `renderer::glowLights(sources, budget, out)` : une lumière par objet d'abord (puissance décroissante, ordre stable), puis la forme complète, sinon une ponctuelle de même aire, au-delà rien (`GlowLightStats`) ; cas « budget… » (15, 9, 4, 2, 0 lumières ; même entrée, mêmes lumières) ; `SceneRenderSystem::setEmissiveLightBudget` (32 par défaut), `SceneRenderStats::glowLights`, `emissiveReduced`, `emissiveDropped` |
| Suivi à chaque image | Fait | `SceneRenderSystem::update` (`collectGlowSources`, `src/app/scene_render_system.cpp`) : `MeshRenderer::emissiveLighting` / `emissiveShape`, `AnimatedModelComponent::emissiveLighting` (réfléchis) ; lumières ajoutées après celles des `LightComponent` ; caché, inactif, sans lueur ou `kInstanced` : aucune |
| Émission du matériau ou de sa carte | Fait (moyenne : G931) | `drawEmission` : lueur, ou facteur d'émission × `Texture::average()` de la carte (`include/orosmo/renderer/texture.hpp`, au plus 64 × 64 texels, RGBA8) ; `RenderModel::meshMaterial` ; cas GPU « a mesh knows its area and a texture its average colour » (Vulkan et OpenGL) |
| API simple (un seul choix) | Fait | `Entity::setEmissiveLighting(bool)` / `emissiveLighting()`, `Scene::setEmissiveLighting` / `emissiveLightingOf`, `Glow::emissiveLighting` (`include/orosmo/app/simple.hpp`) ; refusé sur une lumière (message) |
| Plan lumineux au-dessus d'un sol (OpenGL et Vulkan) | Fait | `tests/app/simple_glow_light_tests.cpp` (suite `app/simple/gpu`) : sol noir sans le choix (≤ 2/255 autour du panneau), éclairé avec (> 40/255), deux lumières ; déplacé, le sol s'assombrit, revenu, la même image ; `removeGlow`, `setVisible(false)`, `setActive(false)`, `setEmissiveLighting(false)` : noir ; `Glow::emissiveLighting` à la création ; cube qui rougit le sol ; panneau glTF qui émet (2 lumières) ; budget 2 puis 1 ; validation à 0 |
| Désactivé par défaut (règle 2) | Fait | `emissiveLighting` faux par défaut : aucune source, aucune lumière ajoutée (`stats().emissiveLights == 0`) ; démo (n'active pas le choix) : Vulkan, « Vulkan validation: 0 error/warning message(s) » ; OpenGL : aucun message `GL_KHR_debug` |

Commandes (2026-12-09, après fusion de `origin/milestone/M10` avec L1 et L3) :
- `make demo-test TEST_ARGS='--test-case=*REN-43*'` : 9 cas (7 de `renderer/glow-light`, 2 de `app/simple/gpu`), OpenGL et Vulkan, verts.
- `make demo-test` : **1314 cas, 1314 passés, 441 310 assertions** ; `test_game_static` OK.
- ASan + UBSan : construit depuis un arbre propre, passage arrêté avant la fin (règle de l'auteur du 2026-12-09 : la suite complète et les sanitizers font foi en CI, 5 plateformes).
- `make check` : vert (couches 0 violation, isolation des API 0 infraction, 162 en-têtes autonomes, maths déterministes, jeu statique).
- `make all-debug` puis `apps/demo/bin/debug/main --headless --capture <dossier>` : « Vulkan validation: 0 error/warning message(s) » ;
  `--api opengl` : aucun message.

## M10 lot L4 : pénombre variable (PCSS, REN-09)

Branche `feat/M10-L4-pcss` (depuis `milestone/M10`), 2026-12-09. Linux x64, g++ 13.3, Mesa 26.1.6, Intel Arc (MTL), OpenGL 4.6 et
Vulkan. **REN-09 reste Partiel** : pénombre variable faite pour les quatre sortes de lumières ; ombres d'horizon non faites, aucun
terrain ne les utilise (G953, pas de stub). Limites : G950 à G954 ; G156, G910, G923 et G924 mis à jour.

| Fonction | État | Preuve |
| --- | --- | --- |
| PCSS : recherche des bloqueurs puis filtre de taille (récepteur − bloqueur) / bloqueur × source | Fait (médiane des bloqueurs, G950) | `shaders/rhi/shadow_receiver.glsl` `orosmoPcss`, `OrosmoPcssView`, `orosmoPcssBlocker`, `orosmoPcssMaxPenumbra`, `orosmoVogel` ; copies CPU `pcssPerspectivePenumbra`, `pcssPerspectiveBlocker`, `pcssOrthoPenumbra`, `pcssOrthoHeight`, `pcssMedianPenumbra`, `pcssFilterRadius`, `vogelDiskSample` (`include/orosmo/renderer/shadows.hpp`) ; suite `shadows-pcss` (4 cas sans GPU : formules, dichotomie, disque de Vogel, taille des sources) |
| Soleil (cascades, taille angulaire), projecteurs, ponctuelles, lumières de surface | Fait | `ShadowGpuData::soft`, `softSun`, `spotSource`, `pointFaceParams[].w` (taille 15 872, `static_assert`) ; `pcssSourceRadius` (soleil 0,5357° par défaut, locale 0,1 m, rectangle : disque de même aire, disque : son rayon ; G910 en partie corrigé) ; suite `renderer/pcss` (OpenGL et Vulkan) : projecteur (bloqueur à 1 m : 0,125 m de pénombre, à 4 m : 0,625 m ; source 0,25 / 0,5 / 0,75 m : 0,375 / 0,625 / 0,906 m), soleil (10° : 0,125 m puis 0,4375 m ; 4° : 0,125 m), rectangle (0,5 m : 0,375 m ; 1,5 m : 1,19 m ; éteint : 0,25 m) |
| Faces des ponctuelles : noyau dans la bande de garde | Fait | `pointShadowGuardTexels`, `pointShadowGuardOf`, `pointShadowKernelBound` (`src/renderer/shadows.cpp`), `ShadowFeature::pointGuardTexels` ; cas « PCSS point light… » : ombres nettes sous les sphères des six directions, aucun texel éclairé assombri aux arêtes du cube (255 à (±4, ±4), (±8, ±8), (±2,5, ±2,5)) |
| Réglages globaux et par lumière | Fait | `ShadowSettings::softShadows` (éteint par défaut), `softSamples` (4–64), `softSearchSamples` (4–32), `softMaxRadius` (1–32 texels), `softRotate` ; `LightShadowParams::sourceRadius`, `sourceAngle` ; `LightComponent::sourceRadius`, `sourceAngle` (réfléchis) ; démo `--soft-shadows off\|on` (cas « launch options parse --soft-shadows… ») |
| Éteint : image d'avant (règle 2) | Fait | cas « PCSS off… » (OpenGL et Vulkan : tailles de source sans effet, allumer puis éteindre redonne la même image) ; démo `--headless --capture` (`--ui off`, `--shadows on` et `off`, `--scene mixed --transparent-shadow dithered`) en OpenGL et Vulkan : `scene.png` identique au binaire d'avant le lot (écart max 0) |
| Capacités (règle 11) | Fait | aucune capacité optionnelle : comparaisons de profondeur du cœur (échantillonneur `sampler2DShadow` déjà lié) ; aucun appel d'API graphique hors de `src/rhi/` (`make check`) |
| API simple | Fait | `Game::setSoftShadows`, `Game::softShadows`, `Scene::setSourceRadius`, `Scene::setSourceAngle`, `Entity::setSourceRadius`, `Entity::setSourceAngle` (`include/orosmo/app/simple.hpp`, noms d'Unreal « Source Radius » / « Source Angle » et d'Unity « Soft Shadows ») ; échantillons selon `ShadowQuality` (Low 8/4, Medium 12/6, High 16/8) ; cas « M10-L4 soft shadows… » (`tests/app/simple_light_tests.cpp`, OpenGL et Vulkan) |
| Coût GPU mesuré | Fait | cas « PCSS GPU cost… » (minuteries GPU du profileur, passe `scene`, 1280 × 720, soleil + projecteur + ponctuelle ombrés, médiane de 20 images attendues une à une) : **OpenGL** : PCF 7,2–7,6 ms ; PCSS bas (8 + 5 × 5) 10,5 ms ; haut (16 + 9 × 5) 12,3–13,0 ms. **Vulkan** : PCF 7,5–7,9 ms ; bas 13,1 ms ; haut 13,0–17,0 ms. Soit +40 à +120 % sur la passe de scène (G954) ; l'attente de chaque image fait baisser la fréquence du GPU : valeurs absolues plus hautes qu'en jeu, rapport significatif |
| Ombres d'horizon pour le terrain | Absent (non demandé) | G953 : aucun terrain du dépôt ne les utilise (`orosmo::world` archivé, A37 ; `Scene::heightPlane` sans ombre) |
| Documentation | Fait | `src/renderer/README.md` (paragraphe « Pénombre variable », section Ombres) ; site : `guides/rendu-3d/ombres.md` (« Pénombre variable (ombres douces) »), `guides/application/api-simple.mdx`, `reference/api-simple.md`, `interne/renderer.md` ; `docs/02` REN-09 |

Commandes (Linux) : `make all-debug` sans avertissement ; tests du lot (construits sous le verrou, exécutés à part) : suites
`shadows-pcss` et `renderer/pcss` **10 / 10 cas** (3 029 assertions sans le cas de coût, OpenGL et Vulkan, validation à 0), cas
« M10-L4 soft shadows… » et « launch options parse --soft-shadows… » **2 / 2** ; `make check` vert (359 fichiers, 0 violation de
couche, 0 infraction d'isolation, 161 en-têtes autonomes) ; démo `--headless --capture --shadows on --soft-shadows on` : Vulkan
« 0 error/warning message(s) », OpenGL sans message, les deux images à 2/255 l'une de l'autre (6 pixels). Une suite complète
locale, lancée pendant que trois autres lots testaient sur le même GPU, a donné 1315 / 1317 cas (2 échecs non identifiés, la
sortie était filtrée) ; selon la règle du 2026-12-09, la suite complète et ASan + UBSan sont laissés à la CI (5 plateformes), qui
fait foi.

Corrections après la CI et la revue revuo de la PR #88 : seuil du test de pénombre de l'API simple ramené à 20 pixels (Mesa
llvmpipe en change 30) ; `softSun.x` écrit aussi depuis la vue mobile des cascades ; `--soft-shadows` ignore la casse. Tests
ciblés verts (`shadows-pcss` 4 cas, `M10-L4` API simple, options de la démo) et `make check` vert.

## M10 lot L6b : mise à jour hybride des sondes et priorité à la caméra (REN-15, A136)

Branche `feat/M10-L6b-sondes-hybrides` (depuis `milestone/M10`, L1 à L8 compris), 2026-12-10. Linux x64, g++ 13.3, Mesa 26.1.6
(Xe KMD), Intel Arc **partagé** (une autre compilation tournait : temps indicatifs), OpenGL 4.6 et Vulkan 1.3. Réponses de l'auteur
à A136 (points 4 à 7) du 2026-12-10 ; ajout d'architecture `RenderFeature::observeScene` / `lightingRevision` (règle 7)
**accepté** par l'auteur le 2026-12-11. **REN-15 : reste Partiel, à valider.** Limites : G995 à G999 (G960 à G966 mis à jour).

| Fonction | État | Preuve |
| --- | --- | --- |
| Ordonnanceur des captures : tour à tour (L6) ou priorité caméra avec âge maximum, phases du mode hybride | Fait | `include/orosmo/renderer/probe_scheduler.hpp`, `src/renderer/probe_scheduler.cpp` (`ProbeScheduler`, `GiUpdateMode`, `ProbeScheduleSettings`, `effectiveMaxAge`, `convergencePassesFor`) ; `tests/renderer/probe_scheduler_tests.cpp`, suite `renderer/gi/scheduler` (sans GPU) **6 / 6 cas** (28 290 assertions) : ordre de L6 ; premier lot = sondes les plus proches, devant avant derrière ; sur un trajet de caméra de 3000 images (800 sondes, 8 par image), écart maximal entre deux captures ≤ `maxProbeAge` (120, 100 et 20 relevé à 100), lots pleins et sans doublon ; mêmes lots pour le même trajet ; `kOnChange` : phase, sommeil (lots vides), réveil, changements à chaque image avec l'âge maximum tenu ; passages déduits 72 / 20 / 8 |
| Détection des changements peu coûteuse | Fait | `SceneSignature`, `RenderFeature::observeScene`, `RenderFeature::lightingRevision` (`include/orosmo/renderer/render_feature.hpp`) ; `SceneRenderer` (`captureSignature`, `lightsSignature`, `src/renderer/scene_renderer.cpp`) ; `IblFeature::lightingRevision`, `ShadowFeature::lightingRevision` |
| Mode hybride (`GiSettings::updateMode = kOnChange`, défaut) | Fait | `src/renderer/gi_feature.cpp` (`prepare`, `observeScene`, `wake`) ; `tests/renderer/gi_tests.cpp`, suite `renderer/gi/gpu`, cas « GI M10-L6b on change » (Vulkan et OpenGL, 27 sondes, 16 par image, une sonde de reflet) : endormi après 40 images ; 5 images immobiles : **0 sonde, 0 reflet capturés, 0 passe `gi.*`**, compteurs inchangés ; la lumière bouge : 16 sondes capturées dès l'image suivante, rendormi après 39 images ; **écart 1/255** sur toute l'image avec le mode continu tour à tour après 100 images (seuil 3) ; validation 0 |
| Priorité caméra et âge maximum sur GPU | Fait | cas « GI M10-L6b camera priority » (Vulkan et OpenGL, 125 sondes, 8 par image, `maxProbeAge` 20) : première image, les 8 sondes prises sont les plus proches ; 80 images sur un trajet de caméra : `largestProbeGap` ≤ 20 à chaque image, âge de toutes les sondes < 20 à la fin |
| API simple : la scène immobile se rendort | Fait | `tests/app/simple_gi_tests.cpp`, cas « M10-L6b enableGlobalIllumination » (OpenGL et Vulkan) : `kOnChange` par défaut ; endormi, plus aucune capture et deux images identiques (écart 0) : le résumé de l'API simple est stable d'une image à l'autre |
| Éclairage précalculé de L7 non touché | Fait | `GiBake::begin` impose `kContinuous` et l'ordre tour à tour (`src/renderer/baked_lighting.cpp`, deux lignes) ; suite `renderer/baked-lighting*` verte : deux cuissons, mêmes octets ; rechargé = grille dynamique convergée, écart 0/255 ; cas `*M10-L7*` de l'API simple verts |
| Rien ne change par défaut (règle 2) | Fait | même image convergée dans les deux modes (cas « on change » : 1/255) ; sans `enableGlobalIllumination` rien n'est enregistré (cas `*M10-L6*` : écart 0) ; la démo n'utilise pas l'éclairage global |
| Coût GPU (minuteries du profileur, release, 125 sondes, 8 par image × 6 × 16², une sonde de reflet, 6 dessins, `convergencePasses` 8) | Fait | cas « GI M10-L6b GPU cost » : **scène immobile : 0 passe d'éclairage global sur 30 images (0 ms)** ; pendant une phase (126 images) : Vulkan 8,6 à 9,8 ms par image (captures, projection, reflet et préfiltrage), OpenGL 13 à 20 ms ; sous la même charge, le cas « GI GPU cost » de L6 donne Vulkan 5,3 ms et OpenGL 31 ms (L6 mesurait 2,4 ms et 6 ms machine libre) : temps indicatifs, GPU partagé et chargé. Relance du 2026-12-11 pour le journal (même cas, GPU moins chargé) : phase Vulkan 1,95 ms par image, OpenGL 7,8 à 10,6 ms ; scène immobile 0 passe. |
| Documentation | Fait | A136 (réponses 4 à 7, défauts), G960 à G966, G995 à G999, `docs/02` (REN-15), `src/renderer/README.md` ; site : `guides/rendu-3d/eclairage-global.md` (« Quand les sondes se mettent à jour »), `interne/renderer.md`, `reference/api-simple.md` ; `site/src/data/etat.json` régénéré (inchangé : Fait 69, Partiel 49, Absent 32) |

Revue de la PR #94 (revuo) : `maxProbeAge` n'avait pas de borne haute alors qu'il dimensionnait le tampon des échéances et une
boucle par image. Corrigé : `GiSettings::maxProbeAge` dans [1, `kMaxProbeAgeLimit` = 65 535] (sinon `kInvalidArgument`), et
`ProbeScheduler` ramène l'âge à cette borne puis ne compte les échéances que jusqu'à ceil(sondes / budget) + 1 (au-delà, aucune
n'oblige à rien) : tampon et boucle bornés par le nombre de sondes, tampon réutilisé d'une image à l'autre. Tests : cas « Probe
scheduler, huge maxProbeAge » (65 535, 65 536 et 4 × 10⁹ : lots pleins, sans doublon) et refus par `setSettings` dans le cas « GI
M10-L6b camera priority ».

Revue de la PR #94 (revuo, suite) : (1) les compteurs `lightingRevision` avançaient à chaque appel des setters, même sans
changement : un appelant qui réapplique ses réglages à chaque image empêchait la GI de se rendormir. Corrigé : `IblFeature::setIntensity`,
`IblFeature::setProbes`, `ShadowFeature::setSettings` (réglages comparés après leurs bornes) et `ShadowFeature::setLightParams`
n'avancent le compteur que si une valeur change (comparaison exacte, `operator==` par défaut sur `ShadowSettings`,
`LightShadowParams`, `ProbeSet`, `LightProbe`, `ShIrradiance`) ; `setEnvironment` compte toujours (il refait l'environnement). Cas
« GI M10-L6b on change (revue de la PR #94): shadow and IBL settings reapplied » (Vulkan et OpenGL) : les quatre setters rappelés
avec les mêmes valeurs avant chaque image, la GI s'endort puis 10 images sans capture ni passe `gi.*`, compteurs et `wakeups`
inchangés ; une intensité diffuse différente, puis un `pcfRadius` différent : révision + 1 et 16 sondes capturées dès l'image
suivante ; `setLightParams` et `setProbes` : une valeur différente avance la révision d'un, la même ensuite ne l'avance plus ;
validation 0. (2) Caméra : cas « … the camera moves and turns for 40 frames » (Vulkan et OpenGL, ombres et sonde de reflet,
priorité caméra) : endormi, puis 40 images où la caméra se déplace et tourne : **0 sonde, 0 reflet capturés, 0 passe `gi.*`**,
`wakeups` et compteurs inchangés ; validation 0. La priorité caméra ne choisit que l'ordre dans une phase (G996, G998).
Revue revuo suivante : le résumé hachait les push constants du dessin (données de l'appelant : un programme qui y pousse une
position relative à la caméra aurait réveillé les sondes à chaque mouvement) et les 16 derniers octets du bloc du modèle, qui sont
`lightmapScaleOffset` depuis L7c-6 et non plus `info` : une lueur changée (`setGlow`) ne réveillait pas les sondes. Corrigé
(`captureSignature`, `scene_renderer.cpp`) : seul ce que lisent `gi_capture.vert` et `gi_capture.frag` est haché, dont le mot `info`
(`Mesh::kModelBlockInfoOffset`) ; plus de push constants. Cas « … with camera-relative rendering the camera moves far and turns for
40 frames » (Vulkan et OpenGL, rendu relatif à la caméra, ombres, sonde de reflet) : 40 images, caméra jusqu'à ~30 m et rotation :
0 sonde, 0 reflet, 0 passe `gi.*`, `wakeups` inchangé ; puis `setGlow` sur un mur : `wakeups` + 1 et 16 sondes capturées dès
l'image suivante ; validation 0. `-tc='*L6b*'` : 7 / 7 cas, 19 966 assertions. Même revue (CI ASan) : le cas « on change: a still
scene… » passait à `INFO` une expression sur `gi`, évaluée à la demande au `MESSAGE` final, après `scene.removeGi()` (lecture de
mémoire libérée) : valeur copiée avant.
(3) `GiFeature::setSettings` réveillait toujours la GI : il ne réveille plus que si un réglage qui change l'image convergée change
(`GiSettings::operator==`, comparaison exacte) ; le budget et l'ordonnancement (`probesPerFrame`, `prioritizeCamera`, `maxProbeAge`,
`reflectionProbesPerFrame`) non. Même cas étendu : `setSettings` réappliqué à chaque image, budget changé : pas de réveil ;
`hysteresis` changé : réveil et 16 sondes capturées. `-tc='*L6b*'` : 6 / 6 cas, 17 810 assertions.

Défauts choisis : `updateMode = kOnChange`, `prioritizeCamera = true`, `maxProbeAge = 120` (2 s à 60 images/s), `convergencePasses = 0`
(déduit : 72 passages à l'hystérésis 0,85). Plusieurs grilles : design de l'auteur noté (G966), pour M10 bis.

Commandes (Linux) : construit sous le verrou (`make demo-test TEST_ARGS='-tc=__none__'`, sans avertissement) ; exécutés à part :
`renderer/gi*`, `renderer/probe-volume`, `renderer/baked-lighting*` **28 / 28 cas** ; `*M10-L6*`, `*M10-L7*` **8 / 8** ; `make check`
vert (371 fichiers, 0 violation de couche, 0 infraction d'isolation, 167 en-têtes autonomes). Suite complète et ASan + UBSan : non
lancés en local (la CI les fait). Après la revue (2026-12-11) : `-tc='*L6b*'` **6 / 6 cas** (16 582 assertions) ;
`-ts='renderer/gi*,renderer/probe*,renderer/ibl*,renderer/shadow*'` **60 / 60 cas** (61 472 assertions) ; `make check` vert (386
fichiers, 0 violation, 0 infraction, 173 en-têtes autonomes).

## M10 lot L7c-5 : dilatation et débruitage à-trous des lightmaps (REN-16, A138)

Branche `feat/M10-L7c5-debruitage` (base : L7c-2, PR #109, et L7c-4, PR #108, fusionnées dans la branche), 2026-12-10. Linux x64,
g++ 13.3. Cinquième des 7 sous-lots des lightmaps : finition des texels après le traceur. Code CPU seul, pas encore branché à une
cuisson complète ni au rendu (G1055). **REN-16 reste Partiel.** Limites : G1055 à G1059.

| Fonction | État | Preuve |
| --- | --- | --- |
| Chart de chaque texel | Fait | `LightmapGBuffer::charts` (`include/orosmo/renderer/lightmap_atlas.hpp`, `src/renderer/lightmap/lightmap_gbuffer.cpp`) : 0, 1… dans l'ordre du premier triangle, `kLightmapNoChart` hors des charts ; cas « texel G-buffer charts » : une chart pour le plan, six pour la boîte (une normale par chart) ; somme figée du G-buffer de L7c-2 inchangée (`1943683323413489875`) |
| Sorties du traceur pour le filtre | Fait | `LightmapBakeTargets` (`radiance`, `validity`, `indirect`, `indirectVariance`), `LightmapTracer::bake(…, targets)` (les deux anciennes formes restent) ; `LightmapIndirect::variance` (variance de la luminance de la moyenne des chemins, en double, sans effet sur la radiance : sommes figées de L7c-3 et L7c-4 inchangées) |
| Dilatation (« dilation ») | Fait | `dilateLightmap` → `LightmapDilation` (`include/orosmo/renderer/lightmap_denoise.hpp`, `src/renderer/lightmap/lightmap_denoise.cpp`) ; cas « dilation » (plan, boîte de six charts, plan ; padding 3 ; 30 % de texels invalides à 1000, une face entièrement invalide) : 772 invalides remplis, chaque texel de chart à la valeur exacte de SA chart (aucune fuite), la face morte gardée (289 texels, `invalidLeft`), 697 texels de bord remplis, chacun par une seule chart à au plus 3 texels, les texels plus loin restent à 0 ; 0 passe de bord : seuls les invalides ; mêmes octets sur le thread appelant et 8 threads |
| Débruitage à-trous (SVGF) | Fait | `denoiseLightmap` : noyau B3-spline 5 × 5, pas 1, 2, 4…, poids de normale, de plan, de luminance (variance filtrée 3 × 3), couple (objet, chart) ; **indirect seul** (direct exact hors pénombre, ombres nettes gardées) ; cas « uniformly lit floor » (sol de 16 641 texels, indirect 0,5 ± 0,1) : écart type **divisé par 3,42 en Medium (2 passes)**, 4,48 en 3 passes, 5,04 en 4, 5,30 en 5 ; 7,55 sans variance ; moyenne gardée à 0,01 % (0,49943 → 0,49940) ; total = direct + indirect débruité ; variance filtrée plus petite partout |
| Aucune couture traversée | Fait | cas « sharp edge » : deux sols coplanaires collés (padding 0), 5 passes (pas de 16 texels) : l'objet 0 donne **les mêmes octets** quel que soit l'objet 1 (0,8 ou 50) ; texels à moins de 3 texels de l'autre objet : moyenne 0,197 (0,2 attendu) ; boîte : changer une face ne change aucun octet des cinq autres |
| Énergie | Fait | moyenne à 1 % : sol uniforme (écart 0,01 %), boîte de Cornell (0,21908 → 0,21927, +0,09 %) |
| Boîte de Cornell de bout en bout | Fait | cas « Cornell box end to end » : 5 plans (une instance chacun), atlas → G-buffer → `CpuLightmapTracer` (Medium) → `finishLightmap` ; contre une référence à 1024 chemins : erreur quadratique de l'indirect **0,00567 → 0,00274** (÷ 2,07), écart moyen entre texels voisins du sol 0,00853 → 0,00295 (référence : 0,00383) ; 700 texels de bord remplis ; images avec `OROSMO_TEST_DUMP` |
| Réglages | Fait | `denoise`, `denoiseIterations` (Preview 3, **Medium 2 par défaut**, High 1), `denoiseNormalPower` (128), `denoisePositionSigma` (0,2), `denoiseLuminanceSigma` (2), choisis par la plus petite erreur sur la boîte de Cornell (16, 64, 256 chemins ; 1 à 5 passes ; σl de 1 à 8 ; sans poids de luminance l'erreur triple) ; `validate` refuse 0 ou plus de 10 passes, une puissance hors de [1, 1024], un sigma nul, infini ou NaN |
| Déterminisme (règle 9) | Fait | + - × ÷ et sqrt seulement (e^-x : polynôme et carrés successifs, `expNegative`), sommes en double dans un ordre fixe, passes de Jacobi ; `tools/check_deterministic_math.py` OK (nouvel en-tête ajouté à `DETERMINISTIC_PATHS` et `SIGNED_ZERO_PATHS`) ; cas « determinism » (sol, boîte enfoncée, soleil, ciel, 2 rebonds) : **mêmes octets** sur le thread appelant, 1 et 8 threads ; sommes FNV-1a figées : entrée `0x4838d337b822f3c4`, sortie `0x3be2424203fee4e7` (Linux, glm 0.9.9 ; à vérifier par la CI sur les autres plateformes) |
| Coût | Fait | cas « indicative cost » (machine chargée, release ; sol de 263 169 texels, page de 1024) : débruitage **0,66 à 1,43 µs par texel et par passe** sur un thread, **0,13 µs** avec 17 à 21 threads ; dilatation (2 passes de bord) 0,11 à 0,48 µs par texel sur un thread, 0,09 à 0,37 µs avec 17 à 21 threads (plusieurs mesures, pendant d'autres compilations) ; boîte de Cornell : finition 7 à 15 ms pour 5780 texels, cuisson 27 à 34 ms |
| Correction d'un test de L7c-2 | Fait | « M10-L7c2 atlas points baked by CpuLightmapTracer » attendait le direct seul (tout ou rien sous un soleil net) ; depuis la fusion avec L7c-4, les réglages par défaut ajoutent 2 rebonds : `bounces = 0` dans ce test |
| Documentation | Fait | `src/renderer/README.md` (« Lightmaps : dilatation et débruitage »), site (`interne/renderer.md`, `reference/en-tetes.md`), G1055 à G1059 (G1028 et G1039 mis à jour) |

Commandes (Linux) : construit sous le verrou (`make demo-test TEST_ARGS='-tc=__none__'`, sans avertissement) ; tests exécutés à part :
`apps/demo/bin/tests/tests -ts='lightmap/*'` : **36 / 36 cas** (375 761 assertions ; dont 8 cas `*M10-L7c5*`) ; images :
`OROSMO_TEST_DUMP=<dossier> apps/demo/bin/tests/tests -tc='*M10-L7c5 Cornell*'` ; `make check` vert (384 fichiers, 0 violation de
couche, 0 infraction d'isolation, 172 en-têtes autonomes, `check_deterministic_math` OK) ; `python3 -m unittest discover -s
tests/tools` : 49 tests OK. Suite complète, ASan + UBSan et TSan : non lancés en local (la CI les fait).

## M10 lot L7d : keyframed bake d'une lumière qui suit un chemin connu (REN-16, A137 question 20)

Branche `feat/M10-L7d-bake-trajectoire` (empilée sur `feat/M10-L7b-orosmo-bake`, PR #93), 2026-12-10. Linux x64, g++ 13.3,
Mesa 26.1.6 (Xe KMD), Intel Arc partagé, OpenGL 4.6 et Vulkan 1.3. Réponse de l'auteur (A137, question 20 : **B, dans M10**) ;
choix proposés sous A137 (détail de la réponse 20). **G1002 fait** ; limites G1045 à G1049.

| Fonction | État | Preuve |
| --- | --- | --- |
| Blend de deux keyframes de l'éclairage cuit (SH des sondes, texels des sondes de reflet ; état et visibilité de la plus proche) | Fait | `renderer::keyframeBlend`, `blendBakedLighting`, `compatibleBakedLighting`, `bakedKeyframePath`, `loadBakedLightingKeyframes`, `updateBakedLighting` (`src/renderer/baked_lighting.cpp`) ; `tests/renderer/baked_lighting_tests.cpp`, cas « M10-L7d keyframe blend… » et « M10-L7d blend of two keyframes… » : keyframes voisines et poids (bornes, NaN, aller-retour), noms `salle.k0.oglight`, octets exacts à 0 et 1, moyenne à 0,5, visibilité de la plus proche, scènes différentes refusées, keyframe manquante nommée |
| Keyframed bake (un fichier « OGBL » par keyframe, v1 dans ce lot seul, v2 sans lightmap une fois fusionné avec L7c-6 et L7c-7 (G1077), grille vide au départ de chacune, lumière posée puis deux images) | Fait | `GiBakeSettings::startEmpty`, `app::BakedLightPath` (`validate`, `positionAt`), `app::pathPosition`, `Application::bakeLighting(file, settings, path)` (`Impl::placeKeyframe`, `stepKeyframes`) ; `tests/app/simple_baked_lighting_tests.cpp`, cas « M10-L7d keyframed bake of a lamp on a path… » (**OpenGL et Vulkan**) : 3 keyframes écrites, pas de fichier seul, **une ligne `@@ors baked` par keyframe, dans l'ordre** (`ORS_PROGRESS=1`), **mêmes octets** d'une cuisson à l'autre, validation à 0 |
| Blend au jeu selon t | Fait | `Application::loadBakedLighting(file, keyframes)`, `setBakedLightingBlend`, `Impl::applyBlend` (avant l'image, seulement si t change) ; même cas : **t = 0, 0,5 et 1 : image identique (0/255) à celle de la keyframe chargée seule** ; t = 0,25 : chaque pixel entre ceux des keyframes 0 et 1 (±1), écart à leur moyenne 3/255 au plus, 0,15 en moyenne ; **aller-retour** (0,25 → 0,75 → 0,25) : même image ; aucune capture ; lampe posée sur le chemin |
| API simple | Fait | `Entity::setBakedPath(points, keyframes = 5)`, `Entity::setPathPosition(t)`, `Scene::setBakedPath`, `Scene::setPathPosition` (`src/app/simple.cpp`, `Owned::BakedPath`, `Game::applyGlobalIllumination`) ; même cas |
| Lumière Baked ou Mixed qui bouge sur son chemin | Fait | `renderer::Light::bakedPath`, `app::LightComponent::bakedPath` (champ réfléchi), `ShadowFeature` (pas de violation de mobilité), `SceneRenderSystem` (pas d'avertissement G1000, `sameLight`) ; pas de test d'image Mixed à part (G1049) |
| Sans chemin déclaré : rien ne change (règle 2) | Fait | `startEmpty` faux par défaut, `bakeLighting(file)` et `loadBakedLighting(file)` inchangés ; cas `*M10-L7*` de L7 et L7b et suites `app/application*`, `renderer/baked-lighting*` verts sans changement d'attente |
| `orosmo bake` et plusieurs fichiers par scène (G1002) | Fait | `tools/engine-init-rs/src/bake.rs`, test « a_scene_with_keyframes_writes_one_file_each » (faux jeu qui écrit et annonce trois keyframes : trois fichiers, montrés chacun) ; `cargo test bake` **6 / 6** ; pas ajouté à `make e2e-bake` (G1049) |
| Documentation | Fait | A137 (détail de la réponse 20), G1002, G1045 à G1049, `docs/02` (REN-16) ; `src/renderer/README.md`, `src/app/README.md` ; site : `guides/rendu-3d/eclairage-precalcule.md`, `guides/application/api-simple.mdx`, `reference/api-simple.md`, `reference/commande-orosmo.md`, `interne/scene-sim-app.md` |

Mesures (indicatives, Intel Arc partagé, scène du test : 75 sondes, pas de sonde de reflet) : **47 Ko par keyframe** (46 868 octets) ;
**blend seul 1,1 µs (OpenGL) à 2,3 µs (Vulkan)** sur le processeur ; une image où t change coûte de 0,1 à 0,4 ms de plus qu'une
image où il ne change pas (OpenGL 0,56 contre 0,39 ms, Vulkan 1,20 contre 0,76 ms, mesures bruitées d'un GPU partagé), surtout
l'envoi (SH, état et atlas de visibilité, G1047) ; aucune passe GPU de plus, rien quand t ne change pas.

Commandes (Linux) : construit sous le verrou (`make -j14 demo-test TEST_ARGS='-tc=__none__'`), sans avertissement ; exécuté à
part : cas `*M10-L7*` **6 / 6** (1 136 assertions, OpenGL et Vulkan) ; suites `app/application*` et `renderer/baked-lighting*`
**35 / 35** (5 928 assertions) ; `cargo test bake` 6 / 6 ; `make check` vert (369 fichiers, 0 violation, 166 en-têtes
autonomes). Suite complète et ASan : non lancés en local (la CI les fait).

Démo : `OROSMO_TEST_DUMP=<dossier> apps/demo/bin/tests/tests -tc='*M10-L7d keyframed*'` écrit les images à t = 0, 0,25, 0,5 et 1.
Dans un jeu : `lampe.setLightMode(LightMode::Baked).setBakedPath({p0, p1}, 5)`, `orosmo bake`, puis `lampe.setPathPosition(t)`.

## M10 lot L7b : commande `orosmo bake` (REN-16, A137, G973)

Branche `feat/M10-L7b-orosmo-bake` (depuis `milestone/M10`, L1 à L8 compris), 2026-12-10. Linux x64, g++ 13.3, Rust 2024, Mesa
26.1.6 (Xe KMD), Intel Arc partagé, OpenGL 4.6 et Vulkan 1.3. Décision de l'auteur (A137, question 15) : garder `--bake-lighting`
**et** ajouter `orosmo bake`. **G973 fait** ; limites G1000 à G1004 ; G974 coupé en deux (G1000).

| Fonction | État | Preuve |
| --- | --- | --- |
| `orosmo bake [scène…] [--quality low\|medium\|high] [--api vulkan\|opengl] [-C dossier]` | Fait | `tools/engine-init-rs/src/bake.rs` (`cmd_bake`, `parse_options`, `parse_marker`, `classify`) : construit le jeu (debug), `--list-scenes`, puis une exécution par scène (`--bake-scene <scène> --headless`) ; tests `cargo test -p orosmo` (dans `make cui-test`), **40 / 40** dont 5 de `bake` : options (valeurs refusées, doublons), marqueurs, jeu qui ne compile pas (code de `make`, rien lancé), faux jeu (script) : toutes les scènes cuites et arguments transmis, scène inconnue refusée avant toute cuisson, scène nommée sans fichier (code 1), scène qui échoue (code 1, les autres cuites), rien à cuire (code 0) |
| Options du jeu `--list-scenes`, `--bake-scene`, `--bake-quality` | Fait | `Game::readBakeOptions`, `listScenes`, `checkBakeScene` (`src/app/simple.cpp`), `Keeper::takeOptions` (`--bake-scene` devient `--bake-lighting` pour l'application) ; `BakeQuality`, `bakeSettings`, `parseArguments` (`src/app/application.cpp`) ; `tests/app/simple_baked_lighting_tests.cpp`, cas « M10-L7b --bake-scene NAME… » (OpenGL et Vulkan) : la scène nommée démarre à la place de la première et son fichier est écrit ; une scène sans fichier échoue **à la première image** (au lieu des 60 images de `--bake-lighting`) ; scène inconnue : `kNotFound` ; `tests/app/application_tests.cpp`, cas « parseArguments » : `--bake-quality`, valeurs refusées, réglages low / medium / high |
| Annonce des fichiers écrits (`@@ors baked <ms> <fichier>`, une ligne par fichier) | Fait | `Application::Impl::finishBake`, avec `ORS_PROGRESS=1` ; plusieurs fichiers par scène lus et montrés par l'outil (prévu pour le *keyframed bake*, L7d, G1002) |
| De bout en bout | Fait | `make e2e-bake` (`tools/e2e/bake/`, `tools/e2e_bake.py`) : projet `orosmo init --simple` à trois scènes ; **OpenGL et Vulkan** : deux fichiers écrits, `menu` sautée, résumé `2 scene(s) baked, 1 without a file, 0 failed` ; second bake : **mêmes octets** ; `bake salle cave` : code 1, `no scene named cave` ; `bake menu` : code 1 ; validation Vulkan 0 message pendant une cuisson ; même vérification dans `make e2e-init` (OpenGL, `--quality low`, CI Linux) |
| Version finale | Fait | `orosmo-assets` copie les `*.oglight` tels quels (`isCopiedAsIs`, `src/assets/asset_build.cpp`) ; `tests/assets/asset_build_tests.cpp`, cas « API-42 shader sources (M10 L7b : and baked lighting files)… » : fichier binaire copié à l'octet près, pas avec `--preload-only` |
| Lumière Baked qui bouge sans données (G1000) | Fait (journal) | `SceneRenderSystem::Impl::warnBakedMove` : un avertissement, une fois ; pas de test automatique (journal seulement) |
| Documentation | Fait | A137 (réponses 13 à 16 et 20), G973, G974, G1000 à G1004 ; `tools/engine-init-rs/README.md` (nouveau), `src/app/README.md`, `README.md` ; site : `reference/commande-orosmo.md` (section `bake`), `guides/rendu-3d/eclairage-precalcule.md`, `guides/application/api-simple.mdx`, `reference/api-simple.md`, `interne/scene-sim-app.md`, `interne/tests-controles.md` ; `npm run build`, `check-links` (9 384 liens), `check-anchors` (2 728), `check-etat`, `check-extraits` verts |

Exemple (Vulkan, projet de `make e2e-bake`, debug) :

```text
$ orosmo bake --api vulkan
ok: 0 step(s) built, 0.9 s
bake: 3 scene(s) to look at
  baked   couloir  assets/lighting/couloir.oglight  (1.8 s bake, 4.9 s in all)
  skip    menu     no baked lighting file
  baked   salle    assets/lighting/salle.oglight  (1.4 s bake, 4.9 s in all)
bake: 2 scene(s) baked, 1 without a file, 0 failed, 17.0 s
```

Commandes (Linux) : construit sous le verrou (`make -f mk/engine.mk release`, tests, `cargo test --no-run`, `make e2e-bake-build`),
sans avertissement ; exécuté à part : `cargo test -p orosmo` **40 / 40** ; cas `*M10-L7*`, `parseArguments`, `shader sources`
**5 / 5** (303 assertions) ; suites `app/application*` et `renderer/baked-lighting*` **30 / 30** (3 478 assertions) ;
`make e2e-bake-run` en OpenGL et en Vulkan : OK ; `make check` vert (369 fichiers, 0 violation, 166 en-têtes autonomes). Suite
complète, ASan et `make e2e-init` complet : non lancés en local (la CI les fait).

Démo : dans un projet de l'API simple dont des scènes appellent `bakedLighting(fichier)` : `orosmo bake`, puis `orosmo run`.

## M10 lot L7c-4 : lumière indirecte des lightmaps, path tracing multi-rebonds (REN-16, A138)

Branche `feat/M10-L7c4-rebonds` (empilée sur `feat/M10-L7c3-traceur-cpu`, PR #95), 2026-12-10. Linux x64, g++ 13.3. Quatrième des
7 sous-lots des lightmaps : rebonds, matériaux, émission et texels invalides dans `CpuLightmapTracer::bake`. Code CPU seul, pas
encore branché à une cuisson (G1010). **REN-16 reste Partiel.** Limites : G1025 à G1029.

| Fonction | État | Preuve |
| --- | --- | --- |
| Path tracing à `bounces` rebonds, `indirectSamples` chemins | Fait | `lightmapIndirect` (`include/orosmo/renderer/lightmap_tracer.hpp`, `src/renderer/lightmap/lightmap_indirect.cpp`) : cosinus (premier segment stratifié), NEE de chaque lumière à chaque impact (`lightsAt`, `src/renderer/lightmap/lightmap_lights.hpp`, mêmes fonctions que le direct), roulette russe à partir du 2e rebond, ciel quand un rebond s'échappe ; `tests/renderer/lightmap_tracer_tests.cpp`, suite `lightmap/tracer` |
| Four blanc (« white furnace ») | Fait | cas « white furnace » : boîte fermée, ρ = 0,5, 0,8 et (0,9 ; 0,5 ; 0,2), émission (1 ; 0,5 ; 2) : 0 rebond → 0 exact ; 1 rebond → Le (1 + ρ) à 1e-4 près sur chaque point (sans roulette, sans bruit) ; 2, 4, 8 rebonds → moyenne de 24 points à 2 % de Le (1 + ρ + … + ρᴺ) (écart mesuré : au plus 0,7 %), chaque point à 20 % ; sans biais : ρ = 0,8, 8 rebonds, 6 graines → moyenne 4,3287 (attendu 4,3289) |
| Émission (objets `setGlow`) | Fait | `LightmapMaterial::emission` ; cas « emission (setGlow) » : panneau émissif de 1 m² vu par les rebonds = lumière rectangulaire de même radiance (direct de L7c-3) à 3 % près sur 4 points ; dos du panneau : 0 |
| Boîte de Cornell | Fait | cas « Cornell box » (murs rouge et vert, rectangle au plafond) : sur le sol, indirect rouge près du mur rouge (0,053 ; 0,027 ; 0,021), vert près du mur vert (0,034 ; 0,042 ; 0,023), rapport rouge / vert décroissant du mur rouge au mur vert ; 2 rebonds > 1 rebond ; centre, 1 rebond : 0,0534 contre la référence par facteurs de forme 0,0490 (+9 %, tolérance 25 %) |
| 0 rebond = L7c-3 | Fait | `bounces = 0` : aucun ajout, le direct seul ; cas « determinism » de L7c-3 rejoué avec `bounces = 0` : somme figée inchangée `0xa9b7cd21ae129d7f` ; cas « determinism with bounces » : 640 points, chaque octet égal à `lightmapDirect` |
| Matériaux | Fait | `LightmapMaterial` (`baseColor`, `baseColorTexture`, `emission`, `doubleSided`), `LightmapTexture` (RGB linéaire, bilinéaire, répétée, orientation glTF), `LightmapTriangle::uvs`, `lightmapAlbedo` ; cas « albedo » : texels, milieu, répétition, sans texture, matériau hors du tableau ; four texturé = four d'albédo constant à 1e-5 près |
| Texels invalides (« Backface Tolerance ») | Fait | `LightmapSettings::backfaceTolerance` (0,9), masque `validity` de `bake` (1 valide, 0 invalide) ; cas « invalid texels » : sol sous une boîte fermée et point dans la boîte → 0 ; dehors, au pied, dessus → 1 ; normale nulle → 0 ; même masque avec 0, 1 et 2 rebonds ; tolérance 0 ou boîte `doubleSided` : valides |
| Réglages | Fait | `indirectSamples`, `environmentSamples`, `bounces`, `backfaceTolerance` lus ; préréglages Preview (16, 1 rebond), Medium (64, 2), High (256, 3) ; `validate` refuse `backfaceTolerance` hors de [0, 1] ou NaN et un masque de taille fausse |
| Déterminisme (règle 9) | Fait | hachage sur (graine, point, rebond ≥ 1, chemin, dimension) ; `tools/check_deterministic_math.py` OK sur les nouveaux fichiers ; cas « determinism with bounces » (640 points, 3 rebonds, matériaux simple et double face, boîte émissive, 95 texels invalides) : **mêmes octets** sur le thread appelant, 1 et 8 threads, même masque ; somme FNV-1a figée `0xae4a9082193eebb8` (même valeur avec le code des lightmaps compilé en -O0 et en -O3, et avec glm 0.9.9 comme avec glm 1.0.3, celui de Windows et macOS : l'ancienne valeur `0x811e1ccbf66b03e6` dépendait du signe du zéro donné par `-v` selon la version de glm, G1013 ; normales à zéros +0 et -0 : mêmes octets) ; un point seul = le même point dans la cuisson ; autre graine : autre résultat |
| Mesure indicative | Fait | cas « indicative speed » (machine chargée, release) : boîte de Cornell, Medium (64 directs, 64 chemins, 2 rebonds), 1280 texels : **70 à 211 µs par texel** sur un thread, **8 à 68 µs** avec 21 threads (trois mesures, les deux dernières pendant d'autres compilations) |
| Documentation | Fait | `src/renderer/README.md` (« Lightmaps : traceur CPU », rebonds et texels invalides), G1025 à G1029 (G1010 mis à jour) |

Commandes (Linux) : construit sous le verrou (`make demo-test TEST_ARGS='-tc=__none__'`, sans avertissement) ; tests exécutés à part :
`apps/demo/bin/tests/tests -ts='lightmap/*'` : **17 / 17 cas** (19 078 assertions) ; `make check` vert (377 fichiers, 0 violation de
couche, 0 infraction d'isolation, 169 en-têtes autonomes, `check_deterministic_math` OK). Suite complète, ASan + UBSan et TSan : non
lancés en local (la CI les fait).

## M10 lot L7c-3 : BVH, traceur CPU et lumière directe des lightmaps (REN-16, A138)

Branche `feat/M10-L7c3-traceur-cpu` (depuis `milestone/M10`), 2026-12-10. Linux x64, g++ 13.3. Troisième des 7 sous-lots des
lightmaps (A138 : path tracing sur CPU, qualité Medium par défaut). Code CPU seul, pas encore branché à une cuisson (G1010).
Consignes de coordination appliquées : BVH dans un en-tête à part en disposition plate (traceur GPU EXT-03), hasard haché sans état,
interface du traceur en données simples. **REN-16 reste Partiel.** Limites : G1010 à G1014.

| Fonction | État | Preuve |
| --- | --- | --- |
| Réglages aux noms d'Unity, préréglages | Fait | `include/orosmo/renderer/lightmap_settings.hpp` (`LightmapSettings`, `LightmapQuality::kPreview/kMedium/kHigh`, `fromQuality`, `validate`) ; `tests/renderer/lightmap_tracer_tests.cpp`, suite `lightmap/tracer`, cas « settings » : Medium par défaut (10 texels/m, 64 échantillons, 2 rebonds), Preview et High, bornes refusées (`kInvalidArgument`), aussi par `bake` |
| BVH SAH binnée, disposition plate | Fait | `include/orosmo/renderer/triangle_bvh.hpp`, `src/renderer/triangle_bvh.cpp` (`TriangleBvh::build`, `closestHit`, `anyHit`, `BvhNode` 32 octets, `BvhPackedTriangle` 48 octets, masques, objet, primitive, barycentriques) ; cas « BVH » : 4 scènes aléatoires (1 à 3000 triangles, dégénérés et centres confondus compris, graine fixe), 16 000 rayons (axes, bords, `tMax`, masques) : **0 écart** avec la recherche brute (`bvhClosestHitBruteForce`) en closest hit et any hit ; deux constructions : mêmes octets ; sommet NaN refusé |
| Interface du traceur (règle 14) | Fait | `LightmapTracer::bake(scene, points, settings, radiance)`, `CpuLightmapTracer(TaskSystem *)` (`include/orosmo/renderer/lightmap_tracer.hpp`, `src/renderer/lightmap/lightmap_direct.cpp`) ; tampon de taille fausse refusé |
| Ponctuelle et projecteur | Fait | `lightmapDirect` ; cas « point light over a plane » : atténuation du moteur × cos à 1e-5 près, cos / r² à 1 % près (a = 100), ombre nette, rayon par défaut et rayon 0,3 ; rien sous la surface ; projecteur : dans le cône la formule, dehors 0 |
| Soleil | Fait | cas « sun over a plane » : N·L à 1e-6 près, angle 0, par défaut (0,5357°) et 5°, normales quelconques |
| Rectangle et disque | Fait | cas « rectangle and disk lights » : facteur de forme exact (sans table) = diffus LTC du temps réel (`areaLightFormFactor` × fenêtre) à 0,2 % près, double face compris ; rien derrière une lumière à une face |
| Pénombre | Fait | cas « penumbra of a box under a rectangle light » : pénombre mesurée de x = -0,28 à 0,5 (géométrie : -0,3 à 0,5), part visible à 0,06 près de la droite attendue sur 101 points, croissante, 0 exact dans l'ombre totale, valeur sans ombre exacte en pleine lumière |
| Occlusion complète et partielle | Fait | cas « complete and partial occlusion » : pièce fermée : 0 exact pour les cinq lumières et le ciel ; demi-plan sous un disque, un rectangle, une ponctuelle de rayon 0,5 : la moitié à 6 % près |
| Ciel occulté | Fait | cas « sky occluded under a roof » : ciel vu sous un toit carré 0,4455 (analytique 1 − facteur de forme : 0,4459) ; toit immense : 0 ; ciel ouvert : l'ambiante exacte ; environnement en SH : `ShIrradiance::evaluate` à 1e-6 près |
| Déterminisme (règle 9) | Fait | `lightmapRandom` (PCG hash sur graine, point, rebond, échantillon, dimension), `src/renderer/lightmap/lightmap_sampling.hpp` (sinus, cosinus, arc tangente en polynômes), `tools/check_deterministic_math.py` étendu aux fichiers des lightmaps ; cas « determinism » : 640 points, cinq lumières et ciel : **mêmes octets** sur le thread appelant, 1 thread et 8 threads ; somme FNV-1a des sorties figée `0x2b859f731707dca1` et des entrées `0xe13fd738c85a3bce` (même valeur avec le code des lightmaps compilé en -O0 et en -O3 ; mesurée aussi par la CI macOS arm64) ; un point seul = le même point dans la cuisson |
| Mesure indicative | Fait | cas « indicative speed » (machine chargée, release, un thread) : 4802 triangles, BVH de 4757 nœuds, profondeur 18, construite en 2,3 à 3,4 ms ; **1,5 à 2,2 M rayons/s** en closest hit, **2,6 à 3,5 M rayons/s** en any hit (deux mesures) |
| Documentation | Fait | `src/renderer/README.md` (« Lightmaps : traceur CPU »), G1010 à G1014 |

Commandes (Linux) : construit sous le verrou (`make demo-test TEST_ARGS='-tc=__none__'`, sans avertissement) ; tests exécutés à part :
`apps/demo/bin/tests/tests -ts='lightmap/tracer'` : **10 / 10 cas** (17 741 assertions) ; `make check` vert (375 fichiers, 0 violation
de couche, 0 infraction d'isolation, 169 en-têtes autonomes, `check_deterministic_math` OK). Suite complète, ASan + UBSan et TSan : non
lancés en local (la CI les fait ; la suite `lightmap/tracer` est hors de `renderer/*`, donc aussi dans `demo-test-unit` et sous TSan).

## M10 lot L7 : éclairage précalculé par sondes cuites (REN-16, A137)

Branche `feat/M10-L7-eclairage-precalcule` (depuis `milestone/M10`, L1 à L6 compris), 2026-12-10. Linux x64, g++ 13.3, Mesa
26.1.6 (Xe KMD), Intel Arc partagé, OpenGL 4.6 et Vulkan 1.3. Consigne : sondes cuites qui réutilisent L6, pas de lightmaps.
**REN-16 : Partiel, à valider** (proposition A137 ; lightmaps : G970). Limites : G970 à G977 (G965 fait).

| Fonction | État | Preuve |
| --- | --- | --- |
| Rôle de chaque lumière et comportement résolu | Fait | `include/orosmo/renderer/shadows.hpp` (`LightBakeRole`, `lightBakeRole`, `BakedLightingState`, `ShadowStatus::kBaked`, `ShadowBehavior::lights`, `resolveShadowBehavior(mobilité, mode, état)`) ; `tests/renderer/baked_lighting_tests.cpp`, suite `renderer/baked-lighting`, cas « Light bake roles » : Realtime / Mixed / Baked pour les 12 combinaisons ; sans données `kBakedFallback` comme avant ; pendant la cuisson les lumières Realtime n'éclairent pas ; chargées, les lumières Baked ni direct ni ombre (`kBaked`) |
| Lumière Baked sans coût en temps réel | Fait | `LightManager::setBakedLighting` (lumière envoyée vide, type 0), `ShadowFeature` (aucune vue, statut `kBaked` ; avertissement unique pour `kBakedFallback`) ; suite `renderer/baked-lighting/gpu`, cas « Baked light » (Vulkan et OpenGL) : chargée, 0 vue d'ombre, type 0 dans le tampon ; sol 232 (cuit) contre 223 (temps réel), mur du fond 173 contre 170 ; grille éteinte : le sol est noir (aucun apport direct) ; données retirées : retour au temps réel |
| Direct des lumières Baked cuit dans la grille (choix A137) | Fait | `addDirectLight` (`src/renderer/baked_lighting.cpp`) ; cas « Direct light of a Baked light » : soleil, ponctuelle (sonde derrière un mur : rien ; sonde vide ou dans un objet : rien), projecteur (cône), rectangle, ambiante sans effet |
| Cuisson en plusieurs rebonds, déterministe | Fait | `GiBake` (`begin`, `update`, `done`, `plannedFrames`, `finish`) ; cas « Baked lighting: baked, saved and reloaded… » (boîte de Cornell, 125 sondes, 8 rebonds, 6 × 16², 6 dessins) : 16 images comme prévu ; **deux cuissons : mêmes octets** (écart 0) ; temps : Vulkan 610 à 665 ms, OpenGL 920 à 1020 ms (GPU partagé, indicatif) |
| Cuit, sauvé, rechargé = grille dynamique convergée | Fait | même cas : rechargé sans capture (`probeUpdates` inchangé), écart **0/255** sur les points vérifiés avec l'image de la grille dynamique convergée ; rebond rouge présent (sol près du mur rouge ≥ rouge pur + 8) |
| Fichier « OGBL » v1 | Fait | `encode` / `decode` / `save` / `loadBakedLighting`, `docs/FORMATS.md` ; cas « OGBL baked lighting » : aller-retour octets et fichiers ; étiquette fausse, version plus récente (`kVersionMismatch`), blocs tronqués ou en trop, données vides ou incohérentes, fichier absent (`kNotFound`) refusés |
| Chargement sans compute (G965) | Fait | `GiFeature::create` avec `dynamicUpdates = false` sans `Capabilities::compute` ; `tests/renderer/counting_device.hpp` (`capabilitiesOverride`) ; cas « Baked lighting without compute » : même image que le chargement avec compute ; grille dynamique, `setSettings(dynamicUpdates)` et `GiBake::begin` refusés (`kUnsupported`) |
| Outil hors ligne : `--bake-lighting` | Fait | `ApplicationSettings::bakeLighting`, `parseArguments`, `Application::bakeLighting` / `bakingLighting` / `loadBakedLighting` / `clearBakedLighting` (`src/app/application.cpp`) ; `tests/app/application_tests.cpp`, cas « parseArguments » ; `tests/app/simple_baked_lighting_tests.cpp` : le programme lancé avec l'option cuit, écrit le fichier et s'arrête (moins de 300 images) |
| API simple | Fait | `LightMode`, `Entity::setLightMode`, `Scene::setLightMode`, `Scene::bakedLighting`, `Game::enableBakedLighting` / `bakedLighting` ; `LightComponent::lightMode` (champ réfléchi) ; `tests/app/simple_baked_lighting_tests.cpp` (suite `app/simple/gpu`, cas `*M10-L7*`, OpenGL et Vulkan) : relu sans aucune capture, le sol rosit près du mur rouge (soleil `Mixed` et `Baked`) ; soleil `Baked` envoyé vide, grille éteinte : seule l'ambiante ; validation 0 |
| Rien ne change par défaut (règle 2) | Fait | même suite : sans `enableBakedLighting`, une scène qui déclare un fichier et un soleil `Baked` donne l'image d'avant (écart 0) ; fichier absent : image sans lui (±1) ; démo : `apps/demo/bin/debug/main --headless --capture` (Vulkan, « Vulkan validation: 0 error/warning message(s) ») et `--api opengl` : `scene.png` **identique au pixel** (écart max 0) à celle du binaire du dépôt principal construit le 2026-12-08 (avant L1) ; `ui.png` ne diffère que dans une zone de 15 × 11 pixels (un nombre affiché) |
| Documentation | Fait | `src/renderer/README.md` (« Éclairage précalculé », tableau des ombres), `src/app/README.md`, `docs/FORMATS.md`, `docs/02` (REN-16 Partiel), A137, G970 à G977 ; site : `guides/rendu-3d/eclairage-precalcule.md` (nouveau), `eclairage-global.md`, `ombres.md`, `guides/application/api-simple.mdx`, `reference/api-simple.md`, `interne/renderer.md` ; `site/src/data/etat.json` régénéré (Fait 69, Partiel 49, Absent 32) |

Trouvé en route (G975) : le programme instancié par défaut ne lit pas la grille (compilé sans les définitions des plugins) ; l'API
simple dessine donc chaque forme seule dès que l'éclairage global est présent, cuit compris (comme L6).

Commandes (Linux) : construit sous le verrou (`make demo-test TEST_ARGS='-tc=__none__'`, `make all-debug` sans avertissement) ;
tests exécutés à part : `renderer/baked-lighting*`, `renderer/gi/gpu`, `renderer/probe-volume`, ombres (`shadows*`, `pcss`),
`forward-plus`, `frame-ring`, `area-light`, `light` : **87 / 87 cas** (20 773 assertions) ; cas `*M10-L7*` et `*M10-L6*` de l'API simple **4 / 4** (404 assertions), `app/application` **3 / 3**, reste de `app/simple*` **218 / 219** (54 107 assertions : le cas de temps « API-27 a heavy scene » a échoué une fois, la machine compilant en même temps ; relancé seul : vert). `make check` vert
(367 fichiers, 0 violation de couche, 0 infraction d'isolation, 165 en-têtes autonomes). Suite complète et ASan + UBSan : non lancés
en local (règle de l'auteur : la CI les fait). `clang-format` absent ici : formatage à la main (style des fichiers voisins).

Démo : `make all-debug`, puis, dans un jeu de l'API simple qui appelle `enableBakedLighting` et `bakedLighting(fichier)` :
`bin/debug/main --bake-lighting --headless` (écrit le fichier), puis `bin/debug/main` (le relit).

## M10 lot L4b : pénombre variable par la moyenne des bloqueurs (PCSS classique, REN-09, A135)

Branche `feat/M10-L4b-pcss-moyenne` (depuis `milestone/M10`, qui contient L1 à L6 et L8), 2026-12-10. Linux x64, g++ 13.3, Mesa,
Intel Arc, OpenGL 4.6 et Vulkan 1.3. Décisions de l'auteur sur les questions de L4 (A135) : tailles de source par défaut gardées
mais réglables par source ; pénombre éteinte par défaut ; moyenne des bloqueurs tout de suite. **REN-09 reste Partiel** (ombres
d'horizon, G953). G950 résolu ; reste G980.

| Fonction | État | Preuve |
| --- | --- | --- |
| Atlas lu sans comparaison (liaison libre du groupe 1) | Fait | `kShadowDepthBinding` = 8 (`include/orosmo/renderer/shadow_feature.hpp`), `ShadowFeature::appendReceiverBindings` (même atlas, échantillonneur `shadow.point` au plus proche) ; `orosmoShadowDepth` (`shaders/rhi/shadow_receiver.glsl`). Liaisons 8 à 15 du groupe 1 libres avant le lot (L6 n'occupe que 8 à 10 du **groupe 0**) ; OpenGL : emplacement plat 33 (`rhi::flatBinding(1, 8)`), unités de texture vérifiées à la création (`kScratchTextureUnit`) ; Vulkan : layout tiré de la réflexion, jeu de descripteurs depuis les entrées du groupe ; tous les groupes récepteurs (`receiverGroup`, `PbrMaterial`, captures de l'éclairage global) passent par `appendReceiverBindings`. Validation Vulkan à 0 sur les suites ci-dessous |
| Profondeur moyenne des bloqueurs, sortie anticipée sans bloqueur | Fait | `orosmoPcss` (recherche : `softSearchSamples` + 1 lectures, bloqueurs = profondeur lue plus proche que le plan du récepteur, moyenne en distance ; aucun : 1, sans filtre), `orosmoPcssLinear`, `orosmoPcssPenumbra` ; copies CPU `pcssPerspectiveLinearDepth`, `pcssAverageBlockerDepth` (`include/orosmo/renderer/shadows.hpp`) ; cas « PCSS blocker search (M10 L4b)… » (suite `shadows-pcss`, sans GPU : aller-retour de la profondeur, bloqueur plan exact, 70 % à 2 m et 30 % à 6 m : 3,2 m, échantillons éclairés exclus, récepteur incliné, aucun bloqueur, chaîne complète d'un projecteur : 6,25 texels). `pcssMedianPenumbra` et `kPcssSearchSteps` retirés (seule la médiane les utilisait) ; `pcssPerspectiveBlocker` et `pcssOrthoHeight` gardés |
| Largeurs de pénombre attendues | Fait | suite `renderer/pcss` (OpenGL et Vulkan, mêmes valeurs) : largeur mesurée (pixels entre 10 et 90 %) comparée à 2 × 0,687 × la demi-pénombre de la formule, à 25 % + 2 pixels près (`closeToExpected`). Avant → après (m) : projecteur, source 0,25 / 0,5 / 0,75 m, bloqueur à 4 m : 0,375 / 0,625 / 0,906 → **0,3125 / 0,625 / 0,969** (attendu 0,34 / 0,69 / 1,03) ; bloqueur à 1 m : 0,125 → 0,125 (PCF) ; soleil 10° : 0,4375 → 0,4375 (attendu 0,48), 4° : 0,125 → **0,1875** (attendu 0,19) ; rectangle 0,5 / 1,5 m : 0,375 / 1,1875 → **0,375 / 1,094** (attendu 0,39 / 1,16) |
| Taille de source par lumière | Fait (existait, désormais testé) | bas niveau : `ShadowFeature::setLightParams(index, {.sourceRadius / .sourceAngle})`, cas « PCSS per light (M10 L4b)… » : deux projecteurs au même endroit, 0,25 et 0,75 m, dans la même image : 0,3125 m et 0,969 m de pénombre ; API simple : `Entity::setSourceRadius` par entité, cas « M10-L4b source size per light… » (`tests/app/simple_light_tests.cpp`, OpenGL et Vulkan) : deux ponctuelles (0,05 et 0,6 m) et deux projecteurs (défaut 0,1 m et 0,4 m) jusqu'aux `LightShadowParams` et au bloc des ombres (`pointFaceParams[].w`, `spotSource`) |
| Éteinte : image inchangée (règle 2) | Fait | cas « PCSS off… » vert ; démo release `--headless --ui off --shadows on --soft-shadows off` : `scene.png` identique au binaire d'avant le lot (écart max 0, Vulkan et OpenGL) ; `--soft-shadows on` : 138 pixels changés (0,015 %, écart max 78/255), les mêmes sur les deux backends |
| Ponctuelle : bloqueur épais près d'une grosse source | Limite (G980) | cas « PCSS point light… » : sous la lumière, la boule de 0,5 m à 0,5 m d'une source de 0,5 m laisse passer 53/255 au centre de l'ombre (< 40 avec la médiane) ; seuil du test à 64 pour ce point, 40 ailleurs ; aucune fuite aux arêtes (inchangé) |
| Coût GPU | Mesuré (indicatif) | cas « PCSS GPU cost… », trois passages avant et trois après (GPU partagé : la fréquence change d'un passage à l'autre, de 3 à 20 ms pour le même PCF ; seuls les rapports au PCF du même passage comptent). **Avant** (médiane, 5 comparaisons par échantillon de recherche) : PCSS bas +4 à +39 %, haut +14 à +82 % ; **après** (1 lecture) : bas −1 à +38 %, haut +20 à +68 %. Aucune différence mesurable au-delà du bruit ; la recherche fait 9 lectures au lieu de 45 comparaisons bilinéaires (qualité haute) |
| Documentation | Fait | `src/renderer/README.md` (« Pénombre variable »), `docs/GAPS.md` (G950 résolu, G980, G156), `docs/QUESTIONS.md` (A135), `docs/02` (REN-09) ; site : `guides/rendu-3d/ombres.md`, `guides/application/api-simple.mdx`, `reference/api-simple.md`, `interne/renderer.md` ; `site/src/data/etat.json` régénéré (inchangé : Fait 69, Partiel 48, Absent 33) |

Commandes (Linux) : tests construits sous le verrou (`make -j14 demo-test TEST_ARGS='-tc=__none__'`, sans avertissement), exécutés à
part : `--test-suite='shadows-pcss*,shadows,renderer/shadows*,renderer/pcss*,renderer/gi*'` sans le cas de coût **54 / 54 cas**
(20 071 assertions), `--test-case='*M10-L4*'` **2 / 2** ; `make check` vert (367 fichiers, 0 violation de couche, 0 infraction
d'isolation, 165 en-têtes autonomes). Suite complète et ASan + UBSan : laissées à la CI (règle du 2026-12-09). Formatage :
`clang-format` 23.1.1 sur les lignes du lot.

## M10 lot L6 : éclairage global par sondes (REN-15, A136)

Branche `feat/M10-L6-gi-sondes` (depuis `milestone/M10`), 2026-12-09. Linux x64, g++ 13.3, Mesa (Xe KMD), Intel Arc, OpenGL 4.6 et
Vulkan 1.3. **Décision de l'auteur : option A (2026-12-09)** : éclairage global dynamique par grille de sondes, sans matériel de ray
tracing. **REN-15 : reste Partiel, à valider** (réflexions écran en L3, grille d'irradiance et sondes de reflet ici ; « Fait »
après l'accord de l'auteur : A136, point 8 à trancher). Choix à confirmer : A136 ; limites : G960 à G968 (G862 et G916 mis à jour).

| Fonction | État | Preuve |
| --- | --- | --- |
| Grille d'irradiance : placement, indices, interpolation, poids de visibilité | Fait | `include/orosmo/renderer/probe_volume.hpp`, `src/renderer/probe_volume.cpp` (`IrradianceVolumeLayout`, `sampleIrradianceVolume`, `chebyshevVisibility`, `blendWeight`) ; suite `renderer/probe-volume` (`tests/renderer/probe_volume_tests.cpp`, 9 cas sans GPU) : « Irradiance volume layout » (placement déterministe, indices, refus), « Chebyshev visibility », « Volume sampling » (trilinéaire, fondu hors de la boîte, sondes vides ignorées, un mur cache la sonde derrière lui) |
| Irradiance en SH d'ordre 2, moments de distance octaédriques 8 × 8, hystérésis | Fait | `projectProbeCapture`, `blendProbe`, `giOctEncode` / `giOctDecode` ; cas « Probe captures » (aller-retour octaédrique, directions des faces, angles solides = 4π), « Probe projection » (ciel uniforme, environnement à moitié rouge identique à la projection de l'IBL, moments), « Hysteresis », « Visibility atlas » (bordures) ; GPU : `shaders/rhi/gi_project.comp` (même calcul, groupes de travail par sonde et par tâche) |
| Captures raster à budget par image (six vues, éclairage direct, ombres, grille précédente, émission) | Fait | `src/renderer/gi_feature.cpp` (`GiFeature`, passes `gi.capture`, `gi.project`), `shaders/rhi/gi_capture.vert/frag`, `gi_sky.vert/frag` ; `RenderFeature::wantsSceneGeometry`, `FrameResources::geometry` (`scene_renderer.cpp`) |
| Lecture par les matériaux, repli hors de la grille | Fait | `shaders/rhi/gi.glsl` (`giIrradiance`, `giReflection`), `mesh.frag`, `mesh_pbr.frag`, `ibl.glsl` (`iblShadeWeighted`) ; sans grille : expressions d'avant |
| Boîte de Cornell rouge et verte (Vulkan et OpenGL) | Fait | `tests/renderer/gi_tests.cpp`, suite `renderer/gi/gpu` : le sol près du mur rouge devient plus rouge que vert, près du mur vert l'inverse ; grille vide ou plugin éteint : image identique à celle sans plugin ; aller-retour `readVolumeData` → `encodeIrradianceVolume` → `setVolumeData` : même image ; validation 0 |
| Mur épais sans fuite | Fait | même suite, cas « GI thick wall » : seule source, un objet lumineux (`setGlow`) d'un côté d'un mur de 0,4 m ; pièce éclairée au pied du mur ≥ 10/255, pièce sombre ≤ 3/255 ; sondes de la pièce sombre à 0 |
| Sondes de reflet (cartes octaédriques préfiltrées par rugosité, projection dans la boîte, repli IBL) | Fait | `ReflectionProbeDesc`, `boxProjectedDirection`, `reflectionProbeWeight`, `shaders/rhi/gi_reflection_filter.comp`, passes `gi.reflection.capture` et `gi.reflection.filter` ; cas « GI reflection probe » : la sphère miroir (PBR, ciel bleu de l'IBL) reflète la pièce orange et non le ciel ; relue, encodée et rechargée : même image |
| SSR : rayons perdus vers les sondes de reflet | Fait | `shaders/rhi/post/ssr.frag` (`OROSMO_GI`), `SsrFeature::traceProgram(…, probes)` (`src/renderer/post/ssr.cpp`) ; suites `renderer/ssr*` vertes |
| Objets lumineux qui éclairent (L5, REN-43) | Fait (par la grille) | émission PBR et `setGlow` captées par `gi_capture.frag` ; cas « GI thick wall » (objet lumineux) |
| Sauvegarde et chargement (pour L7) | Fait | `saveIrradianceVolume` / `loadIrradianceVolume` (« OGIV » v1), `saveReflectionProbe` / `loadReflectionProbe` (« OGIR » v1), `std::expected` ; cas « Serialization » (octets et fichiers, fichiers abîmés refusés) ; aucun outil de précalcul (L7) |
| Capacités (règle 11) | Fait | `GiFeature::supports` (compute) ; `create` rend `kUnsupported` sans compute ; RHI : 16 liaisons par groupe (`rhi::flatBinding`, `include/orosmo/rhi/types.hpp`), suite `rhi/shader` (`tests/rhi/shader_compiler_tests.cpp` : liaisons hautes, tableau à cheval refusé) |
| Façade et API simple | Fait | `Application::enableGlobalIllumination` / `removeGlobalIllumination` / `globalIllumination` ; `Scene::irradianceVolume`, `Scene::reflectionProbe`, `Game::enableGlobalIllumination(GlobalIlluminationQuality)`, `setGlobalIllumination`, `globalIllumination` ; `tests/app/simple_gi_tests.cpp` (suite `app/simple/gpu`, 2 cas, OpenGL et Vulkan) : sans demande rien n'est ajouté (image identique, écart 0) ; demandé sans grille, même image (±1) ; avec grille, le sol rosit près d'un mur rouge (rouge − vert : +186 000 sur l'image) ; éteint, l'image d'avant (±1) ; `detach` retire le plugin |
| Désactivé par défaut (règle 2) | Fait | rien d'enregistré sans demande ; démo inchangée : `apps/demo/bin/debug/main --headless --capture` (Vulkan : « Vulkan validation: 0 error/warning message(s) ») et `--api opengl` (aucun message) : `scene.png` identique au pixel (écart max 0) à celle du binaire de L1 ; `ui.png` ne diffère que par la mémoire RSS affichée (un chiffre) |
| Coût GPU mesuré | Fait | cas « GI GPU cost » (minuteries GPU du profileur, release, 8 sondes × 6 × 16², 6 dessins ; le verdict porte sur les passes exécutées, un temps nul est rapporté « mesure indisponible », comme sous ASan en CI ; garde RAII du fournisseur de minuteries) : **Vulkan** : captures 0,21 ms, projection 0,65 ms, capture d'une sonde de reflet 0,12 ms, préfiltrage 0,70 à 1,38 ms (scène 0,09 ms) ; **OpenGL** : captures 4,1 à 5,6 ms (19 ms avant l'envoi des push constants une fois par face, G962), projection non isolée par les requêtes de temps (0,0005 ms lu, comme G921), reflet 0,61 ms, préfiltrage 0,90 à 1,16 ms (scène 0,28 ms) |
| Documentation | Fait | `src/renderer/README.md` (« Éclairage global par sondes »), `src/rhi/README.md`, `docs/RHI.md`, `docs/ADD_A_BACKEND.md` ; site : `guides/rendu-3d/eclairage-global.md` (nouveau), `guides/rendu-3d/environnement-ibl.md`, `guides/application/api-simple.mdx`, `reference/api-simple.md`, `interne/renderer.md`, `interne/rhi.md`, `interne/ajouter-un-backend.md` ; `site/src/data/etat.json` régénéré (`node scripts/etat.mjs` : Fait 69, Partiel 47, Absent 34) |

Commandes (Linux) : `make all-debug` sans avertissement ; tests du lot (construits sous le verrou, exécutés à part) :
`--test-suite='renderer/gi/gpu,renderer/probe-volume'` **13 / 13 cas** (2807 assertions), cas `*M10-L6*` (API simple) **2 / 2**,
`rhi/shader`, `renderer/ssr*`, IBL et `*M10-L3*` **30 / 30** ; suite complète avant la fusion de `origin/milestone/M10`
(`5c457f35`, noms de l'API) : **1320 / 1320 cas** (443 931 assertions, 1 ignoré) ; après la fusion, cas `*M10*` et `GI *` : 9 / 9 ;
`make check` vert (363 fichiers, 0 violation de couche, 0 infraction d'isolation, 163 en-têtes autonomes). ASan + UBSan et suite
complète après la fusion : **non lancés en local** (règle de l'auteur du 2026-12-09 : la CI à cinq plateformes les fait et fait foi).
Formatage : `clang-format` 23.1.5 (paquet pip, dans le dossier temporaire) appliqué aux seules lignes modifiées (`git clang-format`) ;
shaders à la main (lignes ≤ 140).
Corrections de la revue de la PR #86 (2026-12-09) : constante `kPi` inutilisée retirée (clang `-Wunused-const-variable`, macOS ;
clang absent ici, vérification manuelle des constantes des fichiers du lot) ; garde contre `normalize(vec3(0))` dans `giIrradiance`
et `sampleIrradianceVolume` (cas « Volume sampling » : échantillon sur une sonde, fini) ; cas « GI GPU cost » indépendant d'un temps
positif. Tests relancés : `renderer/probe-volume` 9 / 9, `renderer/gi/gpu` 4 / 4, `*M10-L6*` 2 / 2, `renderer/ssr*` 9 / 9 (Vulkan et
OpenGL) ; `make check` vert.

## M10 lot L7c-8 : lightmaps des modèles glTF (REN-16, G1071)

Branche `feat/M10-L7c8-modeles` (base : L7c-7, `feat/M10-L7c7-api`), 2026-12-11. Linux x64, g++ 13.3, Mesa 26.1.6 (Xe KMD), Intel
Arc partagé, OpenGL 4.6 et Vulkan 1.3. Un modèle glTF fixe contribue aux lightmaps comme une forme. **REN-16 reste Partiel, à
valider par l'auteur** : manquent la validation A137, la cuisson avec les ressources compilées pour un modèle décrit par un
fichier d'objet (G1090), les lightmaps d'un *keyframed bake* (G1077), les sondes pour un modèle sans lightmap (G1093), et la suite
complète avec ASan, laissée à la CI. Limites : G1090 à G1094 (G1071 traité ; G1005 mis à jour). Aucune question nouvelle (A142
non utilisée).

| Fonction | État | Preuve |
| --- | --- | --- |
| UV2 des modèles : fichier d'objet | Fait | clé `"generateLightmapUvs"` d'un `*.object.json` et des `defaults` d'un groupe (`assets::ObjectDesc::generateLightmapUvs`, `ResolvedObject::generateLightmapUvs`, `src/assets/object_desc.cpp`) ; `compileObject` la passe à la compilation du maillage (UV2 gardées dans le `.omesh`), `loadSourceModel` les génère à la lecture des sources (`src/assets/object_asset.cpp`) ; un `.asset` compilé n'est jamais déplié à l'exécution (G1090). Cas « M10-L7c8 generateLightmapUvs of an object file… » (`tests/assets/object_asset_tests.cpp`) : UV2 présentes compilé et depuis les sources, UV2 du fichier gardées, **mêmes octets** à deux compilations, absentes sans la clé |
| UV2 des modèles : `assets::generateModelLightmapUvs` | Fait | `include/orosmo/assets/lightmap_uv.hpp`, `src/assets/lightmap_uv.cpp` : chaque primitive indexée sans `TEXCOORD_1` est dépliée (xatlas), une primitive qui a ses UV2 est gardée ; rend `ModelLightmapUvReport` (`generated`, `refused`). Correction de revue (PR #120) : une primitive refusée par le dépliage (triangles tous dégénérés, refus de xatlas) reste sans UV2 et la boucle continue, les suivantes sont dépliées ; un seul avertissement les nomme (G1094) ; erreur seulement pour une entrée invalide en soi (réglage hors plage, primitive mal formée), modèle alors inchangé. `compileObject` déplie le modèle entier de la même façon avant `bakePrimitive` (un objet `shadow.static` avec une primitive dégénérée n'est plus refusé à la compilation). Cas « M10-L7c8 generateModelLightmapUvs… » : aucune primitive dépliée deux fois, entrée invalide sans changement, objet animé laissé tel quel ; cas « M10-L7c8 generateModelLightmapUvs : a primitive refused… » : primitive dégénérée puis deux valides, directement, compilé (**mêmes octets** à deux compilations) et depuis les sources : la première sans UV2, les suivantes avec, un avertissement ; cas GPU « M10-L7c8 an animated model is refused… » étendu (modèle du groupe précédé d'une primitive dégénérée : places `{kNoLightmap, n}`, un avertissement, OpenGL et Vulkan) |
| API simple : `ModelDesc::generateLightmapUvs` et `setContributeGI` sur un modèle | Fait | `include/orosmo/app/simple.hpp`, `src/app/simple.cpp` (`Game::modelWithLightmapUvs`, `Scene::applyContributeGI`), `src/app/simple_prepare.cpp` ; `AnimatedModelComponent::contributeGI`, `receiveGI`, `lightmapScale`, `lightmapResolution` (champs réfléchis, `include/orosmo/app/render_components.hpp`) ; `setReceiveGI`, `setLightmapScale`, `setLightmapResolution`, `Group::setContributeGI` valent pour un modèle |
| Cuisson : un objet cuit par dessin du modèle | Fait | `src/app/application_lightmaps.{hpp,cpp}` : `lightmapModelMoves`, `lightmapModelItems`, `LightmapContributor::model` / `item`, `modelGeometryOf`, `materialOf` ; transformation entité × nœud, couleur moyenne du matériau (comme G1072), objets triés par empreinte avec les formes (G1070). Cas « M10-L7c8 a model that contributes… » (`tests/app/simple_lightmap_model_tests.cpp`, **OpenGL et Vulkan**) : fichier « OGBL » v2 avec les places du modèle, relu, pixel du modèle égal à la référence (`sampleLightmap`), avec et sans ombres |
| Rendu : une place par (entité, dessin) | Fait (choix G1092) | `assets::RenderModel::setItemLightmaps` / `ItemLightmap`, `setLightmapDefines` (`include/orosmo/assets/render_model.hpp`, `src/assets/render_model.cpp`) ; `SceneRenderSystem::setModelLightmaps`, `clearModelLightmaps`, `modelLightmaps` (`src/app/scene_render_system.cpp`) ; `applySceneLightmaps`. La place voyage dans le bloc du modèle de chaque `drawMesh` (`Mesh::setLightmap`, mécanisme de L7c-6) : aucun maillage copié, aucun changement du renderer. Cas « M10-L7c8 two objects of the same model at two places… » : deux objets du même modèle et une poignée partagée, **4 places différentes**, lumière **0,8 contre 0,4** |
| Refus et replis | Fait | cas « M10-L7c8 an animated model is refused… » : modèle avec animation refusé avec un message (il reste éclairé comme un objet qui bouge), modèle sans UV2 cuit comme occulteur sans place (message), groupe ; autre niveau de détail ou modèle reconstruit : dessiné sans lightmap (G1091) |
| Sans `setContributeGI` sur un modèle, rien ne change | Fait | cas « M10-L7c8 without setContributeGI on a model nothing changes… » : fichier sans lightmap, **mêmes octets** à deux cuissons, même image |
| `orosmo bake` et e2e | Fait | `make e2e-bake` : l'atelier a une caisse en modèle (`tools/e2e/bake/src/scenes/pieces.hpp`, `generateLightmapUvs`, `setContributeGI`) ; 3 scènes cuites, **mêmes octets** au second `orosmo bake`, jeu relancé sur l'atelier : code 0, « Lightmaps loaded: 4 object(s) » (`tools/e2e_bake.py`) |
| Validation | Fait | 0 erreur des couches de validation Vulkan et de `GL_KHR_debug` (`validationErrorCount() == 0`) dans chaque cas GPU du lot, OpenGL et Vulkan |
| Images avant / après | Fait | `OROSMO_TEST_DUMP=<dossier> apps/demo/bin/tests/tests -tc='*M10-L7c8 pictures*'` : `m10-l7c8-avant-modele-sans-lightmap-<backend>.png` (la caisse ne contribue pas) et `m10-l7c8-apres-modele-lightmap-<backend>.png` (elle contribue), 640 × 400, même caméra ; OpenGL et Vulkan donnent les mêmes octets ; cuisson 2,0 s dans les deux cas, fichiers de 2 097 664 et 2 097 792 octets (indicatif, machine partagée) |
| Documentation | Fait | `src/app/README.md`, `src/assets/README.md`, `src/renderer/README.md`, `docs/02` (REN-16), G1090 à G1094 ; site : `guides/rendu-3d/eclairage-precalcule.md` (« Un modèle glTF qui contribue »), `guides/contenus/objets-et-groupes.md` (clé), `reference/api-simple.md`, `interne/scene-sim-app.md`, journal `journal/m10/l7c8-modeles.mdx` ; `npm run etat` (Fait 69, Partiel 49, Absent 32), `npm run build` (118 pages), `check-links` (12 217), `check-anchors` (2 905), `check-etat`, `check-extraits` verts |

Commandes (Linux) : construit sous le verrou (`make -j14 all-debug`, `make -j14 demo-test TEST_ARGS=--no-run=true`, sans
avertissement) ; tests exécutés à part : `apps/demo/bin/tests/tests -tc='*M10-L7c8*'` : **7 / 7 cas** (679 assertions) ;
`-tc='*M10-L7*'` : **82 / 82 cas** (425 857 assertions) ;
`-ts='lightmap/*,renderer/lightmap/gpu,renderer/baked-lighting*,assets/*,app/simple,app/application*'` : **242 / 242 cas**
(441 423 assertions) ; `-ts='app/simple/gpu'` (non-régression de l'API simple) : **214 / 214 cas** (38 164 assertions) ; `make e2e-bake` vert ; `make check`
vert (390 fichiers, 0 violation de couche, 0 infraction d'isolation, 174 en-têtes autonomes, `check_deterministic_math` OK) ;
`python3 -m unittest discover -s tests/tools` : 49 tests OK. Suite complète, ASan + UBSan : non lancés en local (la CI les fait).
Correction de revue (PR #120, primitive refusée) : `-tc='*M10-L7c8*,*lightmap uv*,*Lightmap UV*'` : **11 / 11 cas** (10 081
assertions, dont les 8 cas du lot) ; `-ts='assets/*'` : **131 / 131 cas** (7 342 assertions) ; `make check` vert.

Démo : `make e2e-bake` (projet `build/e2e-bake/projet`, `orosmo bake` puis le jeu relancé sur l'atelier, caisse en modèle
comprise), ou dans un projet : l'exemple du guide, `orosmo bake`, puis `make run`.

## M10 lot L7c-7 : lightmaps dans l'API simple et l'application (REN-16, A138)

Branche `feat/M10-L7c7-api` (base : L7c-6, `feat/M10-L7c6-rendu`), 2026-12-10. Linux x64, g++ 13.3, Mesa 26.1.6 (Xe KMD), Intel
Arc partagé, OpenGL 4.6 et Vulkan 1.3. Dernier des 7 sous-lots des lightmaps : branchement à `Application`, à l'API simple et à
`orosmo bake`. **REN-16 reste Partiel, à valider par l'auteur** (manquent les lightmaps des modèles, G1071, faites en L7c-8, celles d'un
*keyframed bake*, G1077, et la validation A137). Limites : G1070 à G1077 (G1060 traité ; G970, G1005, G1025, G1036, G1062, G1065 mis à jour). Aucune
question nouvelle (A142 non utilisée).

| Fonction | État | Preuve |
| --- | --- | --- |
| API simple : `setContributeGI` | Fait | `Entity::setContributeGI` / `contributeGI`, `Scene::setContributeGI` / `contributeGIOf`, `Group::setContributeGI` (`GroupSetting::ContributeGI`) (`include/orosmo/app/simple.hpp`, `src/app/simple.cpp` : `Scene::applyContributeGI`, `Game::setShapeLightmapped`, `buildShapeMesh(..., lightmapUvs)`) ; cas « M10-L7c7 setContributeGI… » : la forme quitte l'instancing (`kSingle`), son maillage a des UV2 (`Mesh::hasLightmapUvs`), `Shadow::Static` implicite, un `Shadow::Dynamic` choisi l'emporte, le groupe donne le réglage, `false` rend la forme instanciée ; modèle refusé (G1071) |
| API simple : réglages par objet et par scène | Fait | `setReceiveGI(ReceiveGI::Lightmaps\|LightProbes)`, `setLightmapScale`, `setLightmapResolution`, `Scene::lightmapResolution(texels par mètre)` ; même cas : `MeshRenderer::receiveGI`, `lightmapScale`, `lightmapResolution` (champs réfléchis de `include/orosmo/app/render_components.hpp`) |
| Qualité : Medium par défaut, tout réglable | Fait | `Game::enableBakedLighting(BakedLightingQuality)`, `Game::lightmapSettings()`, `lightmapQuality(BakeQuality)`, `ApplicationSettings::bakeQualityGiven` ; cas « M10-L7c7 lightmap quality… » : défaut = `LightmapSettings::fromQuality(kMedium)` (10 texels/m, 64 échantillons, 2 rebonds), Preview (5, 16, 1), High (20, 256, 3), un champ changé à la main gardé ; `--bake-quality low\|medium\|high` → Preview, Medium, High (`orosmo bake --quality` inchangé, `tools/engine-init-rs/src/bake.rs`) |
| `Application` : cuisson | Fait | `Application::bakeLighting` (`src/app/application.cpp`, `src/app/application_lightmaps.{hpp,cpp}` : `gatherLightmapContributors`, `prepareLightmapBake`, `runLightmapBake`) : lightmaps cuites à la fin des sondes, ou seules sans grille ni sonde de reflet, dans le même fichier « OGBL » v2 ; objets triés par empreinte (G1070) ; cas « M10-L7c7 --bake-lighting bakes the lightmaps… » : fichier sans grille, une lightmap, texel du sol = 0,8 (soleil Baked de 0,8) à 1 % près |
| `Application` : lecture | Fait | `Application::loadBakedLighting` → `applySceneLightmaps` (`LightmapFeature`, `applyLightmaps`, `MeshRenderer::lightmapIndex`, `SceneRenderSystem::setLightmaps`), `Application::lightmaps()` ; même cas : pixel du sol égal à celui d'une scène de référence éclairée par l'ambiante seule à **2 / 255** près au centre, plus grand écart **3 / 255**, avec et sans ombres (variante du programme récepteur d'ombres) ; lightmaps désactivées : sol noir (≤ 3) |
| Déterminisme et repli | Fait | cas « M10-L7c7 a room… » : salle de trois objets, **mêmes octets** à deux cuissons (sondes et lightmaps), indices {0, 1, 2} ; bloc déplacé : empreinte refusée, un avertissement (`mismatchWarned`), aucun indice posé |
| Sans `setContributeGI`, rien ne change | Fait | cas « M10-L7c7 without setContributeGI nothing changes » : fichier sans lightmap, mêmes octets à deux cuissons, réencodé à l'identique ; aucun plugin `LightmapFeature` créé |
| `orosmo bake` et e2e | Fait | `make e2e-bake` (`tools/e2e_bake.py`, `tools/e2e/bake`, scène `atelier` : sol, mur et établi qui contribuent, soleil Baked, sans grille) : `orosmo bake --api opengl` 3 scènes cuites (atelier 0,1 s de cuisson, fichier de 524 800 octets), en-tête v2 et sections `LMPG`, `LMOB`, `SCNH` présentes pour l'atelier seul ; **mêmes octets** au second `orosmo bake salle couloir atelier` ; jeu relancé sur l'atelier (`BAKE_E2E_SCENE=atelier`, `--headless --frames 20`) : code 0, « Lightmaps loaded: 3 object(s) », aucun « made for another scene » |
| Fusion avec L7d (*keyframed bake*) : keyframes en sondes seules | Fait (choix G1077) | `Application::bakeLighting(file, settings, path)` ne prépare aucune lightmap (avertissement s'il y a des objets qui contribuent) ; `loadBakedLighting(file, keyframes)` retire les lightmaps lues avant et ignore celles d'un fichier de keyframe ; `loadBakedLighting(file)` oublie les keyframes ; `Game::applyGlobalIllumination` pose les réglages des lightmaps puis choisit la cuisson avec ou sans chemin. Cas « M10-L7c7 keyframed bake of a scene whose objects contribute… » (`tests/app/simple_baked_lighting_tests.cpp`, OpenGL et Vulkan) : 3 keyframes écrites, aucune avec lightmap, relues (`bakedKeyframes() == 3`, `lightmaps() == nullptr`), validation à 0 ; cas `M10-L7d…` inchangés et verts |
| Validation | Fait | 0 erreur des couches de validation Vulkan et de `GL_KHR_debug` (`validationErrorCount() == 0`) dans chaque cas GPU du lot, OpenGL et Vulkan |
| Images avant / après | Fait | `OROSMO_TEST_DUMP=<dossier> apps/demo/bin/tests/tests -tc='*M10-L7c7 pictures*'` : `m10-l7c7-avant-temps-reel-<backend>.png` (soleil en temps réel) et `m10-l7c7-apres-lightmaps-<backend>.png` (lightmaps de l'atelier, Medium, 16 texels/m), 640 × 400, même caméra ; OpenGL et Vulkan donnent les mêmes octets ; cuisson 3,7 s (OpenGL) et 4,2 s (Vulkan) lancement compris, fichier de 2 097 664 octets (indicatif, machine partagée) |
| Documentation | Fait | `src/app/README.md`, `docs/02` (REN-16), G1070 à G1077 ; site : `guides/rendu-3d/eclairage-precalcule.md` (exemple complet de l'API simple), `reference/api-simple.md`, `interne/scene-sim-app.md`, journal `journal/m10/l7c7-lightmaps-api.mdx` ; `npm run etat` (Fait 69, Partiel 49, Absent 32), `npm run build` (115 pages), `check-links` (11 895), `check-anchors` (2 886), `check-etat`, `check-extraits` verts |

Commandes (Linux) : construit sous le verrou (`make -j14 all-debug`, `make -j14 demo-test TEST_ARGS=--no-run=true`, sans
avertissement) ; tests exécutés à part : `apps/demo/bin/tests/tests -tc='*M10-L7c7*'` : **6 / 6 cas** (413 assertions) ;
`-ts='lightmap/*,renderer/lightmap/gpu,renderer/baked-lighting*,assets/lightmap_uv,app/application,app/application-gpu,app/simple'` :
**117 / 117 cas** (437 544 assertions) ; `-ts='app/simple/gpu'` (non-régression de l'API simple) : **205 / 206 cas** (36 699 / 36 700
assertions), le cas rouge est une mesure de temps (« API-27 a heavy scene… », `preparedChange < plainChange / 2`) sur la machine
partagée, rouge aussi une fois sur deux avec le binaire de la base L7c-6 (même scène, sans lightmap) ; `make e2e-bake` vert ; `make check` vert (390 fichiers, 0 violation de couche, 0 infraction d'isolation,
174 en-têtes autonomes, `check_deterministic_math` OK) ; `python3 -m unittest discover -s tests/tools` : 49 tests OK.
Suite complète, ASan + UBSan : non lancés en local (la CI les fait).

Après la fusion de `milestone/M10` (L7d, G1077) et de A141 (2026-12-10) : même construction sous le verrou, sans avertissement ;
`-tc='*M10-L7*'` : **75 / 75 cas** (425 178 assertions), cas `M10-L7d…` et `M10-L7c7…` inchangés, plus le cas de G1077 ;
`-ts='lightmap/*,renderer/lightmap/gpu,renderer/baked-lighting*,app/simple,app/application*'` : **112 / 112 cas** (434 125
assertions) ; `-ts='app/simple/gpu'` : **209 / 209 cas** (37 405 assertions) ; `make e2e-bake` vert ; `make check` vert ;
outils Python : 49 tests OK ; site : `npm run -s etat` et `npm run -s build` (117 pages).

Démo : `make e2e-bake` (projet `build/e2e-bake/projet`, `orosmo bake` puis le jeu relancé sur l'atelier), ou dans un projet :
l'exemple du guide, `orosmo bake`, puis `make run`.

## M10 lot L7c-6 : rendu des lightmaps, fichier « OGBL » v2 (REN-16, A138)

Branche `feat/M10-L7c6-rendu` (base : L7c-5, `feat/M10-L7c5-debruitage`), 2026-12-10. Linux x64, g++ 13.3, Mesa 26.1.6 (Xe KMD),
Intel Arc partagé, OpenGL 4.6 et Vulkan 1.3. Sixième des 7 sous-lots des lightmaps : cuisson de bout en bout, fichier et rendu,
**dans le renderer seulement** (ni `Application`, ni API simple, ni `orosmo bake` : L7c-7, G1060). **REN-16 reste Partiel.**
Limites : G1060 à G1069. Question nouvelle : A141 (crochet `RenderFeature::lightmapShaderDefines`, accepté par l'auteur le 2026-12-11 ;
détail en G1069). Pages plus grandes que `Capabilities::maxTextureSize` : refus propre et repli sur les sondes
(`lightmapPagesFit`, règle 11).

| Fonction | État | Preuve |
| --- | --- | --- |
| Cuisson de bout en bout | Fait | `bakeLightmaps(LightmapBakeInput, tracer, tasks, report)` → `LightmapData` (`include/orosmo/renderer/lightmap.hpp`, `src/renderer/lightmap/lightmap_bake.cpp`) : atlas → G-buffer → traceur → `finishLightmap` → pages RGBA16F (`lightmapHalf`) ; cas « bakeLightmaps errors » : aucune instance, `lightRoles` d'une autre longueur, réglages hors bornes (`kInvalidArgument`), plus de 255 pages (`kOutOfRange`) ; cas « half floats » : les 31 744 demi-flottants finis positifs font l'aller-retour, arrondi au plus proche pair |
| Baked, Mixed, Realtime dans les texels | Fait | cas « a Baked light gives direct and bounces… » : sous la lumière, Baked 0,174 / 0,162 / 0,162 (direct 0,160 + rebonds rouges du mur), Mixed 0,0143 / 0,0018 / 0,0018 (rebonds seuls), Realtime 0 ; Baked = Mixed + direct seul à 0,084 % près sur 1 427 texels |
| Fichier « OGBL » v2 | Fait | `encodeBakedLighting` (conteneur de `core/container.hpp`, sections `OGIV`, `OGIR`, `LMPG`, `LMOB`, `SCNH` ; `LMDR` réservée), `decodeBakedLighting` (v1 et v2), `encodeBakedLightingV1`, `BakedLighting::lightmaps` (`include/orosmo/renderer/baked_lighting.hpp`, `src/renderer/baked_lighting.cpp`, `docs/FORMATS.md`) ; `tests/renderer/baked_lighting_tests.cpp`, cas « M10-L7c6 OGBL v2… » : aller-retour (pages, objets, empreinte), **mêmes octets** à deux écritures, CRC faux et fichier tronqué refusés (`kParse`), `minReader` plus récent (`kVersionMismatch`), section inconnue obligatoire (`kUnsupported`) ou optionnelle (ignorée), sections de lightmap dépareillées (`kParse`) ; cas « OGBL file… » de L7 adapté : un fichier v1 (`encodeBakedLightingV1`) est relu et ses erreurs refusées comme avant |
| Plugin `LightmapFeature` | Fait | `include/orosmo/renderer/lightmap_feature.hpp`, `src/renderer/lightmap_feature.cpp` : `sampler2DArray` RGBA16F au groupe 0, liaison 11 (`kLightmapBinding`), `setData`, `clear`, `setEnabled`, `assign(mesh, objet)` ; `ModelBlock` 208 → 224 octets (`kModelBlockSize`, `Mesh::setLightmap` : `lightmapScaleOffset`, page + 1 dans les bits 24 à 31 de `info.y`) ; variante `OROSMO_LIGHTMAP` par dessin (`RenderFeature::lightmapShaderDefines`, `SceneRenderer::lightmapShaderDefines`, `Mesh::setLightmapProgram`) |
| Shaders, Vulkan et OpenGL | Fait | `shaders/rhi/lightmap.glsl` (`orosmoLightmap`), `mesh.vert`, `mesh_textured.vert`, `mesh_pbr.vert`, `mesh.frag`, `mesh_pbr.frag`, `ibl.glsl` (`iblShadeSpecular`) ; cas « Baked light: static objects read their lightmap… » : pixel = albédo × `sampleLightmap` (référence CPU), **écart 0 / 255** sur 5 points, maillages par défaut et PBR, OpenGL et Vulkan ; ombre cuite du bloc visible, lumière Baked éteinte en temps réel |
| Mixed : rebonds cuits, direct en temps réel | Fait | cas « Mixed light… » : pixel = image du direct seul + albédo × lightmap, écart **1 / 255** (OpenGL et Vulkan) ; lumière Realtime : absente de la lightmap, présente à l'écran |
| Jamais les deux sur un pixel | Fait | cas « never both on one pixel » : ambiante 0,5 et grille de sondes uniforme 0,5 chargées ; sol avec lightmap : 49 / 255 avec ou sans la grille (102 avec la grille seule) ; le bloc sans UV2 lit la grille |
| Repli sur empreinte différente | Fait | `lightmapSceneFingerprint`, `lightmapFingerprintMismatch`, `applyLightmaps` ; cas « fallback » : objet déplacé → `false`, **un** avertissement (pas de second au deuxième appel), lumières intactes, image = celle sans lightmap ; cas « scene fingerprint » (CPU) : maillage, compteurs, échelle, déplacement refusés ; dernier bit de la transformation ou zéro négatif acceptés |
| Sans lightmap, image inchangée | Fait | cas « without lightmaps the image does not change by one byte » : sans plugin, plugin vide, données chargées sans `setLightmap`, plugin désactivé, après `clear` : **mêmes octets** que l'image d'avant (OpenGL et Vulkan) ; `SceneRenderer::lightmapShaderDefines()` vide sans données |
| Du fichier à l'écran | Fait | cas « OGBL v2 file to screen » : cuisson, `saveBakedLighting`, `loadBakedLighting`, `applyLightmaps`, rendu : même image que sans le fichier ; fichier de 131 488 octets (1 page de 128) |
| Validation | Fait | 0 erreur des couches de validation Vulkan et de `GL_KHR_debug`, vérifié dans chaque cas de `renderer/lightmap/gpu` |
| Déterminisme (règle 9) | Fait | cas « determinism » : mêmes octets deux fois, avec 1 ou N threads, somme figée `0x13f11160c26754a1` (Linux x64 ; les autres plateformes par la CI, G1068) ; `tools/check_deterministic_math.py` OK |
| Coût | Mesuré | salle de test en 512 × 512, page de 256 (fichier 524 704 octets, cuisson 86 ms sur 8 threads, machine chargée) : **1,80 ms par image avec lightmaps contre 1,83 ms** avec la même lumière en temps réel sans lightmap en OpenGL, **1,33 contre 1,34 ms** en Vulkan (indicatif : une lecture de texture remplace une lumière ponctuelle) |
| Images avant / après | Fait | `OROSMO_TEST_DUMP=<dossier> apps/demo/bin/tests/tests -tc='*M10-L7c6 OGBL v2 file to screen*'` : `m10-l7c6-avant-temps-reel-<backend>.png` (lumière en temps réel, sans ombre) et `m10-l7c6-apres-lightmaps-<backend>.png` (lumière Baked : ombre du bloc et rouge du mur sur le sol), même caméra |
| Documentation | Fait | `src/renderer/README.md` (« Lightmaps : cuisson, fichier et rendu »), `docs/FORMATS.md` (« OGBL » v2), `docs/02` (REN-16), G1060 à G1069 (G970, G976, G1037, G1055 mis à jour) ; site : `guides/rendu-3d/eclairage-precalcule.md`, `interne/renderer.md`, `reference/formats.md`, `reference/en-tetes.md` ; `npm run etat`, `npm run build` (114 pages), `check-links`, `check-anchors`, `check-extraits` verts |

Commandes (Linux) : construit sous le verrou (`make -j14 demo-test TEST_ARGS=--no-run=true`, sans avertissement) ; tests exécutés à
part : `apps/demo/bin/tests/tests -tc='*M10-L7c6*'` : **13 / 13 cas** (33 753 assertions) ;
`-ts='lightmap/*,renderer/lightmap/gpu,renderer/baked-lighting*'` : **55 / 55 cas** (412 138 assertions) ; non-régression du bloc du
modèle : `-ts='renderer/*,lightmap/*'` **334 / 334 cas** (506 810 assertions) et
`-ts='anim/skinning/gpu,assets/pbr/gpu,assets/render_model/gpu,app/application-gpu,apps/demo,anim/crowd'` **50 / 50 cas**
(4 703 assertions) ; `make check` vert
(388 fichiers, 0 violation de couche, 0 infraction d'isolation, 174 en-têtes autonomes, `check_deterministic_math` OK).
Suite complète, ASan + UBSan : non lancés en local (la CI les fait).

Démo : pas de commande de démo (rien n'est branché à l'application, G1060) ; les images ci-dessus viennent du test.

## M15 : site vitrine et documentation (A78, A114)

Branche `feat/M15-site` (depuis `feat/API-28-29-integration`), 2026-12-04. Linux, Node 24.20.0, npm 11.19.0, Docker,
Chrome sans tête 1255 (Playwright). C++ touché seulement par le thème `argile` (démo : option et menu ; exemple complet : réglage du thème) ; `make check` vert (dépôt, couches, isolation des API, 155
en-têtes autonomes, mathématiques déterministes, bibliothèque de jeu sans état). WEB-01 à WEB-05 gardent leur état de M14
(publication et prévisualisation hors du périmètre de M15).

| Fonction | État | Preuve |
| --- | --- | --- |
| Vitrine (accueil, fonctionnalités, histoire, installation, 404) | Fait (à relire par l'auteur) | `site/src/pages/*.astro`, `site/src/components/vitrine/`, portage de la maquette Argile v3 (écarts : `site/CHARTE.md`) ; `npm run build` : 81 pages, **aucun avertissement** ; captures 1440 et 360 px, clair et nuit chaude : **aucun défilement horizontal, aucune erreur de console** (seule la 404 répond 404, voulu), aucun `id` en double, aucune image sans `alt`, toutes les cibles `aria-*` présentes, premier arrêt de tabulation « Aller au contenu », avec et sans JavaScript |
| Barre d'avancement calculée | Fait | `site/scripts/etat.mjs` → `src/data/etat.json` : Fait 68, Partiel 45, Absent 35 (148 lignes suivies ; plus Archivé 11, Hors moteur 7, Incompatible 1), mêmes totaux que ci-dessus ; `npm run check-etat` (CI) échoue si `docs/02` change sans `npm run etat` |
| Extraits de code vérifiés | Fait | `site/scripts/check-extraits.mjs` : « 14 blocs, 99 lignes et 62 noms vérifiés » contre `tools/engine-sdk/examples/complet/` et `include/orosmo/app/simple*.hpp` (extraits raccourcis : `// …` pour des lignes omises, `…` pour du code omis dans une ligne, commentaire de fin retirable) ; une ligne ou un `…` modifiés à la main sont bien refusés (essai, non commité) ; une ligne modifiée à la main a bien été refusée (essai, non commité) ; en CI |
| Documentation séparée et habillée | Partiel | accueil de la doc en `/docs/` (`src/content/docs/docs/index.mdx`, déplacé par `git mv`) ; `src/styles/custom.css` (couleurs Argile sur les variables de Starlight, Atkinson et JetBrains Mono), `SiteTitle.astro`, `SocialIcons.astro`, `Footer.astro` ; aucune animation. Contenu non simplifié : G740 |
| Horloge à pas fixe | Fait | `site/src/components/doc/Horloge.astro`, `src/scripts/horloge.ts` (même règle que `core::FixedStepper::advance`, `src/core/time.cpp` : chaque pas relié à la première image qui le suit), dans `guides/application/api-simple.mdx` (`#horloge`) ; essai Playwright : 60 i/s et 60 Hz → « 15 images après la première, 15 pas » ; irrégulier et 240 Hz → « 12 images, 51 pas, 12 images avec plusieurs pas » ; sans JavaScript : schéma par défaut, réglages masqués |
| Adresses et redirections | Fait | `/projet/histoire` → `/histoire/`, `/projet/fonctionnalites` → `/fonctionnalites/` (pages de doc retirées, `git rm`) ; `check-links` : **8785 liens internes, aucun cassé** ; `check-anchors` : **2497 liens avec ancre, aucun cassé** |
| Mouvement | Fait | classe `.motion-ok` seulement si le mouvement est permis ; logo « il roule » une fois par session (`sessionStorage`), jamais dans la doc ; capture de l'accueil sous `prefers-reduced-motion: reduce` (1440 et 360 px) : tout à l'état final ; animation d'Oro remplacée par l'image fixe |
| Polices auto-hébergées | Fait | `site/public/fonts/` (Fontsource 5.3.0, latin, OFL 1.1, licences jointes) : Fraunces 121 Ko, Atkinson Hyperlegible Next 34 Ko, JetBrains Mono 40 Ko |
| Favicon et image sociale | Fait | `site/public/favicon.svg`, `favicon-32.png`, `apple-touch-icon.png` (180 px), `og-orosmo.png` (1200 × 630, 45 Ko) ; balises `og:` et `twitter:` sur la vitrine et la doc |
| Image Docker | Fait (local) | `docker build -t orosmo-site:m15 site/` (1 min 39 s, 117 Mo) puis `docker run -p 8093:80` : `/`, `/fonctionnalites/`, `/histoire/`, `/installation/`, `/docs/`, un guide, l'image sociale, la foule (ancienne Fig. 6), les polices → 200 ; `/projet/histoire/` → page de redirection vers `/histoire/` ; adresse inconnue → 404 (page de la vitrine) |
| README du dépôt | Fait | `README.md` : Oro (capture clair et sombre selon le thème de GitHub), liens du site, extrait vérifié de l'exemple complet, capture d'instanciation |
| Paysage des Fig. 2 et 3 (`--scene valley`, `valley-dusk`) | Fait | `apps/demo/src/Scene/valley_layout.cpp` (`buildValley`, déterministe : graine 7, + - * / sqrt seulement, `tools/check_deterministic_math.py`), `valley_scene.cpp` (`ValleyScene`) ; `tests/demo/valley_layout_tests.cpp` (suite `demo/valley`, empreinte figée) ; captures Vulkan 1600 × 900, 240 images, validation Vulkan 0, OpenGL identique à 1 pixel près : `site/src/assets/captures/vallee-crepuscule.webp` et `vallee-ombres.webp` (105 et 106 Ko). Ni ciel, ni brouillard, ni reflets dans le moteur : peints dans les couleurs (G744, G745) |
| Thème d'interface `argile` (nuit chaude de la charte) | Fait (à relire par l'auteur) | `res/themes/argile.json` (étend `base.json` ; polices `res/fonts/AtkinsonHyperlegibleNext-*.ttf`, `Fraunces-SemiBold.ttf`, faites par `tools/theme_fonts.py`) ; `--theme argile` et menu Theme de la démo, exemple complet (`main.cpp`, `reglages.theme`) ; test `ui/theme` « the argile theme… » (jetons, polices, contrastes WCAG) ; `base.json` : jetons `color.danger`, `color.onDanger` (bouton Quit), dark, light, framed et hud **identiques au pixel près** (15 captures OpenGL avant/après, `tools/compare_png.py --tolerance 0`) ; Fig. 4 de la vitrine refaite (Vulkan, 0 message de validation) ; limites G742, G743 |
| Fig. 4 : écran de réglages de l'exemple complet | Fait (à relire par l'auteur) | `tools/engine-sdk/examples/complet/src/scenes/reglages.hpp` (`EcranReglages`), `ReglagesView.cui`, `reglages_state.hpp`, `Reglages` dans `sauvegarde.hpp` ; bouton « Réglages » du menu ; option de l'exemple `--scene reglages`. Son : `setVolume(Mix::Master / Music / Effects)` tout de suite, son d'essai des effets ; Image : ombres et vsync au lancement suivant (G750), compteur d'images montré ou caché ; Commandes : touches recopiées (G751) ; `reglages.txt`. Variantes de thème `display`, `settingName`, `settingRow`, `settingSlider`, `keycap`, `buttonPrimary` (`base.json`, habillées par `argile.json` ; aucune propriété existante changée). Deux mises en page essayées (panneau à gauche, panneau centré : il cachait la scène) ; capture `site/src/assets/captures/ecran-reglages.webp` (20,8 Ko), Vulkan **0 message de validation**, OpenGL 10 pixels différents de 3/255 au plus ; commande dans `site/README.md` |

**Poids mesurés** (`dist/`, Chrome, 1440 px) :

| Page | HTML (gzip -9) | JS minifié (gzip) | CSS | Reçu au chargement | Reçu après défilement |
| --- | --- | --- | --- | --- | --- |
| Accueil | 78,5 Ko (17,5 Ko) | **15,5 Ko** (5,8 Ko), plus 0,46 Ko en ligne (thème) : sous le plafond de 20 Ko | 54,4 Ko | 369 Ko (dont polices 191 Ko, images 24 Ko) | 694 Ko (images 350 Ko, dont l'animation d'Oro 331 Ko, chargée à l'approche ; recalculé à partir des fichiers) |
| Doc (`/docs/`) | 53,4 Ko (10,2 Ko) | 6,3 Ko de Starlight, plus la recherche à la demande | 71,3 Ko | — | 323 Ko (polices 73 Ko) |

Images de la vitrine (provenance et commandes : `site/README.md`) : mascotte 21,9 et 16,5 Ko ; instanciation 202 et 209 Ko
(WebP qualité 85) ; animation d'Oro (entre, salue, repart) 331 et 282 Ko (720 × 720, 15 i/s, qualité 55 ; 1,24 et 1,14 Mo à l'origine, sans perte, G739 ;
les poids après défilement sont recalculés à partir de ces fichiers) ; images fixes d'Oro 7,7 et 7,0 Ko (sources 960 × 960).

**Contrastes de la documentation** (WCAG 2.x, calculés) : texte 12,0:1 (clair) et 11,9:1 (nuit chaude) ; titres 14,7 et
15,6 ; texte secondaire 6,8 et 8,3 ; liens 5,7 et 7,8 (5,2 et 6,6 sur une surface) ; bouton 5,7 et 6,4 ; bords de contrôle
4,0 et 4,1 (≥ 3). Vitrine : jetons de la maquette, plus petit ratio de texte 5,16:1 (clair) et 6,33:1 (nuit chaude).

Non vérifié : Firefox, Safari, lecteurs d'écran et écrans tactiles réels (G741) ; la CI du site sur GitHub (les étapes
ajoutées à `.github/workflows/site.yml` ont tourné en local seulement).

## API-01, lot 1 : API simple et scènes (A100)

Branche `feat/API-01-scenes`. `include/orosmo/app/simple.hpp` (`oro::Game`, `oro::Scene`), `src/app/simple.cpp` ;
`Simulation::setStep`, `Application::onFrameStart` / `onExit` / `gamepads` / `setGamepadNavigation`, `ViewHost::clear`,
`MeshBuilder::addSphere`. Tests : `tests/app/simple_tests.cpp` (suite `app/simple/gpu`), `sim/simulation`. Manques : G600 à G605.

Lot 2 (branche du jalon `milestone/API`) : `Color::random`, `frameStats`, fils d'une scène, `publish` / `read`, `Service`,
`Monitor` (`Application::addOverlay`) ; `~Game` sans `detach` rendu sûr. Manques : G606 à G608.

Lot 3 : actions (`Actions`, `started` / `active` / `ended` (renommés `pressed` / `held` / `released` au lot 30) / `value`, `bind`, actions des services). Lot 4 : ombres
(`Game::enableShadows`). Lot 5 : `positionOf`, `setPosition` (`World::setPositionNow`), une file de transformations par fil
(`scene::DirtyQueues`), `parallelFor` / `parallelForEven` / `setThreadCount`, `onMainThread`, refus des appels depuis un
fil qui tourne seul ; lot 12 : distance maximale des ombres (`setShadowMaxDistance`, cas `API-12`) ; lot 11 : taille, rotation et visibilité (`scale`, `scaleOf`, `rotationOf`, `rotate`, `setVisible`, cas
`API-11`) ; lot 10 : `Shape::texture`, `model`, `play`, `animations` (cas `API-10`) ; lot 9 : `orosmo init --simple` (`tools/engine-sdk/template-simple`, construit par `make e2e-init`) ; lot 8 : lissage entre deux pas (`setSmoothing`, `teleport`, cas `API-08`) ; lot 6 : qualité des ombres, `setCastShadows`, `setStatic`, `setShadowCached` / `Resolution` /
`Priority` (champs ajoutés à `MeshRenderer` et `LightComponent`), une ombre par forme (cas `API-06`) ; tests `API-05` (`scene/world`, `app/simple/gpu`). Tests : cas `API-03` et `API-04` de `tests/app/simple_tests.cpp` (`make demo-test`, Linux ; entrées
simulées seulement). Résultats des lots 5 à 10 (Linux) : `make demo-test` 987 / 987 (1 ignoré) et `make check` au lot 10 ;
`make e2e-init` aux lots 7 et 9.

Lot 13 : maillages simplifiés selon la distance (`setLod`, `setShadowLod`, `mesh` ; `MeshRenderer::shadowModel`,
`AnimatedModelComponent::shadowModel`, `RenderModel::placeMeshes`, `AnimatedModel::followPlayer` ; cas `API-13`, dont une
preuve par pixels que la silhouette d'ombre projette à la place de l'objet). Manques : G612 à G614.

Lot 14 : ombres dédiées et deux résolutions (`setShadow`, `Shadow`, `setShadowImportance`, `ShadowImportance`,
`setShadowResolution(lumière, ShadowResolution)` ; `ShadowFeature::setCasterDedicated`, `LightShadowParams::splitMoving`,
`fitSphere`, `shadow_receiver.glsl` ; Vulkan et OpenGL). Cas `API-14` (preuves par pixels) et `fitSphere` dans
`tests/renderer/shadow_tests.cpp`. Manques : G620 à G625. Résultat (Linux, arbre propre, 2026-11-30, lots 13 et 14) :
`make all-debug` sans avertissement, `make demo-test` 997 / 997 (1 ignoré), `make check`.

Lots 16 à 18 (branche `feat/API-16-ombres-groupes`, 2026-12-02) : `oro::Entity` classe (identifiant du moteur + lien vers la scène, réglages chaînés), drapeaux `Shadow` combinables (`Cast`, `Static`, `Cached`, `Dedicated`, `Hero`...), `oro::Group` (`Scene::group`, réglages communs, priorité à l'objet, `inherit`, `unset`, `move`, `destroy`, `dissolve`) ; exemple `scenes/balle.hpp` avec `setLod` / `setShadowLod`. Choix : A105 ; manques : G660 (`NoReceive`), G661, G662. Tests : cas `API-16` et `API-17` de `tests/app/simple_tests.cpp` ; `make all-debug` sans avertissement, `make demo-test-unit` 608 / 608, suites `app/simple*` et `app/application*` 89 / 89, `make check` et `make e2e-init` verts (`E2E_RELOAD_MAX=30` : la limite de 10 s de rechargement a été dépassée de 0,3 s sur une machine chargée).

Lot 15, son (branche `feat/API-15-son`) : module `audio` (`include/orosmo/audio`, `src/audio` : `loadClip`, `Mixer`,
`Device`, `OcclusionWorker` ; miniaudio et stb_vorbis) et façade (`app/simple_audio.hpp`, `src/app/simple_audio.cpp` :
`playSound`, `playSoundAt`, `playSoundOn`, `playMusic`, `Sound`, volumes et catégories, auditeur, `setAcoustic` /
`setAcousticShape`, `setSoundsAfterDestroy`). Tests : cas `API-15` de `tests/audio/audio_tests.cpp` (sans GPU ni carte
son) et de `tests/app/simple_sound_tests.cpp`. Démo : l'exemple de `site/.../api-simple.md`, section Son. Manques : G640 à
G645 ; choix à confirmer : A103.

Revue de la PR #67 (lots 14 et 15 réunis, 2026-11-30) : distances mesurées depuis la caméra et les places monde de l'image
dessinée, `detach` depuis `update` ou un pas physique, écritures de `update` gardées malgré le lissage, niveau de détail
sans le clip au repos (`AnimatedModel::stop`), une ombre par nœud glTF (`ShadowFeature::setCasterPlacement`),
`setPhysicsRate` refusé hors du fil principal, `onMainThread` demandé dans `start` à l'image suivante, distance d'ombre 0,
résolution d'ombre arrondie vers le bas, réglages d'ombre d'une application fournie gardés, fondus longs, obstacle aplati
après rotation. Tests : cas `API review` de `tests/app/simple_tests.cpp`, `API-15 review` de `tests/audio/audio_tests.cpp`.
Reste : G625, G646.

Deux points de G625 faits ensuite : `Scene::destroy` d'un parent libère ce qui est gardé pour ses descendants (modèles,
niveaux de détail, maillages texturés, réglages d'ombre ; sons selon `setSoundsAfterDestroy`), et `Scene::bind` est
refusé depuis un fil qui tourne seul (`src/app/simple.cpp`, deux cas `API review` de `tests/app/simple_tests.cpp`).

Deuxième revue de la PR #67 (2026-12-01) : `castShadows` écrit par le jeu gardé sous une distance d'ombre ;
`Game::setManualSoundRendering` pour un programme qui produit les échantillons ; un changement de scène libère ce que les
moniteurs gardent des objets accrochés à ceux de la scène ; un jeu passé à une autre application depuis un pas physique
arrête ce pas ; `setLod` sans le modèle de base ; clip bouclé plus court repris à la même phase ; sphère d'une ombre dédiée
sous une échelle parentale non uniforme ; une ombre dédiée plus proche prend la tuile d'une plus lointaine, et les cascades
sont redessinées l'image où un objet perd la sienne ; image des casters mobiles d'un projecteur comparée dans sa pose
(`shadow_receiver.glsl`, Vulkan et OpenGL) ; fermeture vérifiée dans la sauvegarde de l'exemple complet. Tests : cas
`API review` de `tests/app/simple_tests.cpp` et `simple_sound_tests.cpp`, `followPlayer` de
`tests/anim/animated_model_tests.cpp`, deux cas `API-14` de `tests/renderer/shadow_tests.cpp`. Reste : G626, G646, G647.

Fin du jalon « API simple » (2026-12-01) : G647 corrigé (`Game::detach` depuis un pas physique puis `attach` à la même
application ; cas `API review … (G647)` de `tests/app/simple_tests.cpp`). Note de jalon : `docs/releases/API.md` (avec la
vérification depuis un clone propre), description de la MR `milestone/API` → `dev` : `docs/releases/API-MR.md`. Reste : G626,
G646. Proposition A104 sur M10.

Lots 19 à 21 (branche `feat/API-19-assets`, depuis `milestone/API`) : objets et groupes en fichiers. **Fait** : conteneur binaire
`core/container.hpp` (CRC-32, version, troncature, déterministe) ; `*.object.json` / `*.group.json` (`assets/object_desc.hpp` : analyse
avec le chemin du champ, version de schéma, fusion par champ feuille, groupes imbriqués, cycles refusés, emplacement du groupe : le code
l'emporte) ; `.asset` compilé et sa lecture (`assets/object_asset.hpp` : maillages `.omesh`, textures KTX2, `lod` et `autoLod`, glTF
embarqué si animé, texture de remplacement ou de secours) ; `assets/asset_build.hpp`, outil `tools/assets/orosmo_assets.cpp`,
`orosmo build-assets`, `make assets`, `make release`. Tests : `tests/core/container_tests.cpp`, `tests/assets/object_desc_tests.cpp`
(`API-19`), `object_asset_tests.cpp` (`API-20`), `asset_build_tests.cpp` (`API-21`), `make e2e-init` (compilation du dossier
`tools/e2e/assets`, deux fois, mêmes octets). Décisions : `docs/QUESTIONS.md` A106. Format : `docs/FORMATS.md`. Guide :
`site/src/content/docs/guides/contenus/objets-et-groupes.md`. **Pas encore** : la façade (`Scene::model("x.asset")`, `Scene::group` :
lot 22, après `feat/API-16-ombres-groupes`), le rechargement à chaud. Manques : G650 à G655 ; déterminisme entre plateformes non vérifié (G651).
Résultats (Linux, GCC 13, 2026-12-02) : `make -j3 all-debug` sans avertissement (`-Werror`) ; `make -j3 demo-test-unit` 657 cas / 302088
assertions verts (dont les 49 cas des suites `core/container`, `assets/object_desc`, `assets/object_asset`, `assets/asset_build`) ; ces 49 cas
aussi sous ASan + UBSan (binaire séparé, mêmes sources) ; `make check` vert ; `cargo test` de l'outil (`build_assets_takes_only_a_project_directory`) ;
`make -j3 e2e-init E2E_RELOAD_MAX=40` vert (la limite de 10 s du rechargement a été dépassée de peu, 10,27 s, sur la machine chargée : sans lien avec ce lot).

Lot 22 (branche `feat/API-22-assets-jeu`, depuis `feat/API-16-21-integration`) : objets et groupes en fichiers dans l'API simple.
**Fait** : `Scene::object("props/rocher", ModelDesc)`, `Scene::loadGroup("rochers", Placement)`, `Group::object`, `Group::setPosition` /
`position` (`include/orosmo/app/simple.hpp`, `src/app/simple.cpp`) ; JSON en debug et dev, `.asset` en version finale
(`Game::setAssetFiles`, `AssetFiles::Auto` suit `NDEBUG` de `libapp`), dossier `assets/` cherché comme `res/` (`Game::assetDirectory`) ;
maillage ou forme, texture (y compris d'une forme, depuis la mémoire), LOD et `autoLod`, ombres (drapeaux, distance, LOD d'ombre) par les
mécanismes existants ; `defaults` du fichier de groupe = réglages du `Group`, ce que le fichier de l'objet définit est son choix (il
l'emporte) ; emplacement du groupe : fichier, ou code champ par champ. Sous la façade, `assets::openObject` / `openGroup`
(`include/orosmo/assets/object_open.hpp`, `std::expected`, messages avec fichier et dossier) et les champs `own` / `defaults` de l'index
d'un groupe compilé. Correction : `make release` d'un projet ne compilait pas `assets/` (prérequis lu avant la définition de
`ASSETS_GOAL`, `apps/demo/Makefile`). Exemple complet : dossier `assets/` (rocher glTF avec LOD en fichier, `autoLod`, LOD d'ombre,
texture de secours ; borne ; groupe `rochers`), chargé par `scenes/menu.hpp` et `scenes/balle.hpp`. Décisions : A107. Manques : G663 à
G667 ; G650 fermé. Tests : cas `API-22` de `tests/assets/object_open_tests.cpp` (sans GPU : mêmes résultats JSON et `.asset`, priorité
objet > groupe, emplacement, erreurs) et de `tests/app/simple_tests.cpp` (suite `app/simple/gpu`, OpenGL et Vulkan : objet et groupe dans
les deux modes, priorité, `inherit`, emplacement du code, erreurs qui arrêtent le jeu).
Résultats (Linux, GCC 13, 2026-12-02) : `make -j3 all-debug` sans avertissement ; `make -j3 demo-test-unit` 663 / 663 cas (302 272
assertions) ; suites `app/*` 124 / 124 cas (6 627 assertions) ; `make check` vert ; `make -j3 e2e-init E2E_RELOAD_MAX=30` vert (exemple : `make release` écrit 3 `.asset`, le programme final les lit, celui de debug lit les JSON ; captures `capture-exemple` et `capture-exemple-debug` écrites et regardées : groupe de rochers et borne visibles dans le menu). Non vérifié : ASan / UBSan des nouveaux cas, Windows et macOS, clang-format (absent du poste).

Lot 23 (branche `feat/API-23-sons-declares`, depuis `feat/API-22-assets-jeu`) : sons déclarés, mesure de la physique, `make exemple`.
**Fait** : sons déclarés comme les actions (`static void sounds(Sounds &)`, `Game::sounds()`, `Sounds::add(nom, fichier, SoundDesc)`,
`Scene::play` / `playAt` / `playOn` / `soundStats` ; `include/orosmo/app/simple.hpp`, `src/app/simple_audio.cpp`) : anti-répétition
(`cooldown` dans le temps du jeu, `radius`), plafond de voix (`maxVoices`, `WhenFull::StopOldest` par défaut ou `Refuse`), fichiers lus au
démarrage de la scène (commun et `Monitor` : à `attach`), nom inconnu signalé une fois, comptes `SoundStats`. `Scene::physicsStats()`
(`PhysicsStats`) et `FrameStats::updateMilliseconds` / `drawMilliseconds` (`src/app/simple.cpp`) ; dans le moteur,
`core::FixedStepper::droppedSteps` et `sim::Simulation::droppedSteps`. Exemple complet : rebond déclaré (`scenes/balle.hpp`, sons ignorés
affichés), ligne « physique » du `Monitor` (`compteur.hpp`, `FpsView.cui`). `make exemple` / `make exemple-run` (`Makefile`,
`tools/sync_tree.py`, `DIST_TYPES` de `mk/engine.mk`). Guide : ce que coûte un objet `Shadow::Static` qui bouge (vérifié par un test).
Décisions : A108. Manques : G668 à G670. Tests : `tests/app/simple_declared_sound_tests.cpp` (cas `API-23`, suite `app/simple/gpu`),
`tests/core/time_tests.cpp`, `tests/sim/simulation_tests.cpp`, `tests/tools/test_sync_tree.py`. Résultats (Linux, GCC 13, 2026-12-03) : `make -j3 all-debug` sans avertissement ; `make -j3 demo-test-unit` 663 / 663 cas (302 281
assertions) ; suites `app/*` 130 / 130 cas (7 213 assertions), dont les 6 cas `API-23` (586 assertions, OpenGL et Vulkan) ; `make check`
vert ; `python3 -m unittest discover -s tests/tools` vert ; site : `npm run build`, `check-links`, `check-anchors` verts ; `make -j3 e2e-init
E2E_RELOAD_MAX=30` vert ; `make exemple` : 2 min la première fois, **6,6 s** la deuxième (rien recompilé ni relié) ; un fichier de l'exemple
modifié : seul `src/main.cpp` recompilé puis relié (24 s) ; `src/app/simple_audio.cpp` du moteur modifié : `libapp.a` refaite, recopiée, jeu
relié, la chaîne modifiée présente dans le programme (36 s) ; `make exemple-run ARGS="--api opengl --headless --capture ..."` : capture
regardée, ligne « physique : 60/60 pas/s » du compteur affichée. Non vérifié : ASan / UBSan des nouveaux cas, Windows et macOS (G670),
aucun son écouté, scène de la balle non capturée (le programme démarre au menu).

Lot 24 (branche `feat/API-24-sans-ombre-recue`, depuis `feat/API-22-assets-jeu`) : un objet qui ne reçoit pas d'ombre (réponse de
l'auteur à A105.4). **Fait** : `renderer::Mesh::setReceivesShadows` (bit 0 de `ModelBlock.info.y`) et `renderer::setReceivesShadows(GpuInstance&)`
(`normal[1].w`) ; les vertex shaders des maillages éclairés passent le bit (`shadowFlags`, `shaders/rhi/shadow_flags.glsl`) et
`orosmoLightShadow` (`shadow_receiver.glsl`) rend 1 d'emblée : cascades, deux résolutions, ombres dédiées et projecteurs, Vulkan et OpenGL,
même pipeline. `MeshRenderer` / `AnimatedModelComponent::receiveShadows` (posé à chaque dessin : maillage partagé) ; façade :
`Shadow::NoReceive` sur formes et modèles, `GroupSetting::Receive` (l'objet l'emporte, `inherit`, `unset`), `NoReceive` refusé sur une
lumière ; `shadow.receive` des fichiers d'objet et de groupe (JSON et `.asset`, champ facultatif). Décisions : A105.15 à A105.18 ;
G660 fermé ; manque : G671 (foules, GPU-driven). Tests : cas `API-24` de `tests/app/simple_tests.cpp` (pixels : sol `NoReceive` sans
ombre, `Receive` avec, en cascades, ombre dédiée et deux images, et par un groupe ; drapeaux, groupe, fichiers), `tests/renderer/shadow_tests.cpp`,
`tests/renderer/instancing_tests.cpp`, `tests/assets/object_desc_tests.cpp`, `tests/assets/object_open_tests.cpp`.
Résultats (Linux, GCC 13, 2026-12-03) : `make -j8 all-debug` sans avertissement ; `make -j8 demo-test-unit` 665 / 665 cas (302 315 assertions) ; suites GPU `renderer/*`, `app/*`, `assets/*`, `anim/*` (OpenGL et Vulkan, `ENGINE_TEST_REQUIRE_GPU=1`) 474 / 474 cas (81 657 assertions) ; `make check` vert ; `make demo-vulkan-check` vert (validation Vulkan silencieuse, images dans la tolérance) ; `make -j8 e2e-init E2E_RELOAD_MAX=30` vert. Non vérifié : ASan / UBSan des nouveaux cas, Windows et macOS, clang-format (absent du poste).

Lot 25 (branche `feat/API-25-outils-debug`, depuis `feat/API-22-assets-jeu`) : voir ce qui se passe dans un jeu de l'API simple.
**Fait** : outils de debug du moteur (F12 : console, inspecteurs d'interface et d'entités, profileur, réutilisés tels quels) dans tout
`oro::Game`, en debug et dev (`Game::setDebugTools`, `setDebugToolsKey`, `debugTools()`, `src/app/simple_debug.cpp`), tenus par
`app::Application` (`enableDebugTools`, `disableDebugTools`, `debugTools` : passent avant l'interface, dessinés au-dessus) ; la touche
n'est pas vue par le jeu, ni la souris et le clavier pris par les outils ; console `objects`, `scene`, `quit` ; ajouts à `DebugTools` :
`setEntityLabel` (« balle (sphere) ») et `setProfilerLines` (scène, objets, durée d'image, physique ; place des `physicsStats` du lot 23).
Liste des objets : `Scene::objects()` / `objectCount()` / `find(nom)` (publics, lus par un `Monitor`), `ObjectInfo` (poignée, genre,
nom, position, visibilité, groupe, fichier), `ObjectKind`, `kindName`, `Entity::setName` / `name`. Exemple complet : le compteur montre
la scène et son nombre d'objets, objets nommés dans `balle.hpp`, README « F12 ». Décisions : A109. Manques : G690, G691.
Tests : 7 cas `API-25` (`tests/app/simple_debug_tests.cpp` : 2 sans GPU, 5 dans `app/simple/gpu`, OpenGL et Vulkan).
Résultats (Linux, GCC 13, 2026-12-03) : `make -j8 all-debug` sans avertissement ; `make -j8 demo-test-unit` 665 / 665 cas (302 287 assertions) ; suites `app/*` 131 / 131 cas (6 871 assertions, OpenGL et Vulkan, `ENGINE_TEST_REQUIRE_GPU=1`) ; `make check` vert ; `make -j8 e2e-init E2E_RELOAD_MAX=30` vert (capture `capture-exemple-debug` regardée : le compteur affiche « scène menu : 7 objets »). Non vérifié : outils ouverts dans une vraie fenêtre (souris et clavier pris, G690), ASan / UBSan des nouveaux cas, Windows et macOS, clang-format (absent du poste).

Réunion des lots 23 à 25 (branche `feat/API-23-25-integration`, 2026-12-03) : documents fusionnés, compteur de l'exemple avec les lignes
scène, physique et temps par image ; le profileur de F12 montre `physicsStats` et les durées `update` / affichage (G690 corrigé en partie).
Résultats (Linux, GCC 13) : `make -j8 all-debug` sans avertissement ; `make -j8 demo-test-unit` 667 / 667 cas ; suites GPU `app/*`,
`renderer/*`, `assets/*`, `anim/*` (`ENGINE_TEST_REQUIRE_GPU=1`) 487 / 487 cas ; `make check` vert ; `make -j8 e2e-init E2E_RELOAD_MAX=30` vert.

Lot 26 (branche `feat/API-26-instanciation`, depuis `feat/API-23-25-integration`) : plus de gel, une forme = un appel de dessin.
**Fait** : programmes récepteurs d'ombre partagés par variante (`ShadowFeature::receiverProgramWith`, table `receiverVariants_`,
`receiverVariantCount`) : ajouter une forme ombrée ne charge plus de programme ni de pipeline. Formes instanciées : un maillage unité
par genre et par scène (`Game::unitMesh`), taille et couleur par instance (`app::MeshRenderer::size` / `color`, `DrawMode::kInstanced`,
`Mesh::setInstancedProgram`) ; ombres des entités `kInstanced` réunies dans deux `ObjectSet` (fixes, mobiles) dessinés en instances
par maillage et par vue, chacune à sa place (`SceneRenderSystem` `castInstance`, `syncInstanceCasters`, `Mesh::localBounds`) ;
`Shadow::Static` : lot instancié figé, refait seulement quand son contenu change (pas de fusion de maillages). `Entity::setInstanced`,
`Scene::setInstanced` / `instancedOf`. Préchauffage (`Game::setWarmUp`, défaut oui ; `SceneRenderSystem::prepare`,
`InstanceRenderer::preparePipeline`, `ShadowFeature::prepareCasterPipelines`). Compteurs `FrameStats::drawCalls` / `instances` /
`shadowDrawCalls`, ligne « Draw calls » du profileur F12, ligne « dessin » du compteur de l'exemple complet. Cache SPIR-V sur disque
(`ApplicationSettings::shaderCache` / `shaderCacheDirectory`, `OROSMO_SHADER_CACHE_DIR`) ; le cache de pipelines Vulkan sur disque
existait déjà (RHI-06). Décisions : A110. Manques : G692 à G698 ; G353 et G611 en partie corrigés, G352 (couleur par instance) corrigé.
Tests : 6 cas `API-26` (`tests/app/simple_instancing_tests.cpp`, suite `app/simple/gpu`, OpenGL et Vulkan) ; cas modifiés, avec la
raison en commentaire : `Shadow casters: an instanced mesh...` (`tests/app/application_tests.cpp` : chaque instance projette, le
maillage partagé n'est plus déplacé) et le nombre de maillages des cas `API-01`, `API-06`, `API-10` (3 maillages unité par scène).
Mesures (Linux, GCC 13, Intel Arc, Mesa, headless, 2026-12-03), image où l'on ajoute la 2e, la 3e et la 51e balle ombrée :

| | OpenGL | Vulkan |
| --- | --- | --- |
| Avant | 133,75 / 120,02 / 128,86 ms (pire 185,49 ms) ; programmes 15 → 65, pipelines 6 → 56 | 134,28 / 132,02 / 199,18 ms (pire 272,30 ms) |
| Programme récepteur partagé seul | 0,70 / 2,25 / 7,07 ms (pire 8,73 ms) ; programmes et pipelines constants | 1,50 / 0,84 / 3,01 ms (pire 4,47 ms) |
| Lot 26 complet | 0,35 / 1,00 / 0,93 ms (pire 3,43 ms) ; programmes 14, pipelines 6, constants | 1,18 / 0,88 / 1,22 ms (pire 4,23 ms) |

100 balles et un sol (les deux backends) : avant 101 dessins seuls et 400 dessins d'ombre ; après 0 seul, 2 appels instanciés
(101 instances) et 4 appels d'ombre (332 instances de caster). Images instanciées et seules (6 formes, avec et sans ombres) : aucun
canal à plus de 8 d'écart (pire écart 1). Cache SPIR-V : cas `API-26 a hundred shadowed balls` (deux applications) 8,07 s avec un
dossier vide, 5,77 s et 5,72 s ensuite (24 fichiers). Résultats : `make -j8 all-debug` sans avertissement ; `make -j8 demo-test-unit`
667 / 667 cas (302 339 assertions) ; suites GPU `app/*`, `renderer/*`, `assets/*`, `anim/*` (OpenGL et Vulkan, `ENGINE_TEST_REQUIRE_GPU=1`)
493 / 493 cas (82 897 assertions), tests de pixels des lots 4, 13, 14 et 24 inchangés ; `make check` vert ; `make -j8 e2e-init
E2E_RELOAD_MAX=30` vert (capture `capture-exemple-debug` regardée : « dessin : 4 appels (2 objets instanciés), ombres : 9 appels ») ; site :
`npm run build` (79 pages), `check-links`, `check-anchors` verts ; ASan + UBSan (après `make fclean` et `make demo-fclean`, cas
`API-26`, `API-01`, `API-06`, `API-10`, `API-14`, `API-24`, `Shadow casters`) : 26 / 26 cas (1 427 assertions), aucun message (le build
sanitizer a d'abord échoué sur un faux positif `-Warray-bounds` de GCC 13, corrigé). Non vérifié : ASan / UBSan de toute la suite,
Windows et macOS, clang-format (absent du poste), essai dans une vraie fenêtre.

Lot 27 (branche `feat/API-27-prechargement`, depuis `feat/API-26-instanciation`) : préparer une scène sans figer le jeu.
**Fait** : déclaration `static void preload(oro::Preload &p)` détectée par `addScene<S>` (`Game::declaredPreload<S>` ; `Preload::model`,
`object`, `group`, `texture`, `sound`, `copies` ; sons de `sounds` ajoutés) ; `Game::prepareScene` / `sceneProgress` / `dropPreparedScene`
(et sur `Scene`), `SceneProgress`, `PrepareState`, `Game::setPrepareBudget` (4 ms par défaut), `Game::loadStats` (`LoadStats`) ;
un fil par préparation lit et décode (`src/app/simple_prepare.cpp`, `Game::Preparation`), le fil principal fait le reste au début de
l'image dans le budget (`Game::pumpPreparations`), puis le préchauffage du lot 26 ; `changeScene` attend une scène en préparation
(`Game::waitingFor`, la scène actuelle continue), la scène prend la préparation (`Game::takePreparation`, `detail::Prepared`) et son
`start` ne relit rien ; ce qui n'est pas pris est libéré à la fin de la scène, une scène jamais lancée garde tout jusqu'à
`dropPreparedScene` ou `detach`. Moteur : `assets::decodeTexture`, `TextureCache::provide` / `provideEncoded` / `encodedKey` /
`withdrawProvided` / `providedUsed`, premier transcodage KTX2 seul (`ktx2.cpp`). Correction trouvée en mesurant :
`anim::SkinnedModel::create` ne charge plus `skin.comp` pour un modèle sans peau (environ 90 ms par modèle, l'essentiel du gel).
Exemple complet : le menu prépare `balle` dès son ouverture et montre la progression (barre et texte, `MenuState`), `Balle::preload`.
Décisions : A111. Manques : G699 à G703.
Tests : 7 cas `API-27` dans `tests/app/simple_prepare_tests.cpp` (2 sans GPU, suite `app/simple` ; 5 en `app/simple/gpu`, OpenGL et
Vulkan : progression jusqu'à 1 et changement sans relecture, attente sans gel, fichier manquant, scène jamais lancée, scène lourde) et
2 dans `tests/assets/texture_loading_tests.cpp` (`decodeTexture` sur plusieurs fils ; image fournie au cache).
Mesures (Linux, GCC 13, Intel Arc, Mesa, headless, 2026-12-03), passage menu → jeu avec les fichiers de l'exemple complet (modèle,
objet, groupe de rochers, texture, son) et une scène lourde (6 sphères denses à texture 1024² intégrée, 4 textures 1024²) :

| | OpenGL | Vulkan |
| --- | --- | --- |
| Avant (sans préparation ni correction du skinning), exemple | 2 202 ms | 2 100 ms |
| Lot 27, exemple, sans préparation | 635 ms | 560–590 ms |
| Lot 27, exemple, préparé : images de préparation | 4–5 images, pire 190–220 ms | 4–6 images, pire 190–200 ms |
| Lot 27, exemple, préparé : image du changement | 240–325 ms (les suivantes 1–3 ms) | 185 ms |
| Avant (sans préparation ni correction du skinning), scène lourde | 1 255 ms | 1 216 ms |
| Lot 27, scène lourde, sans préparation | 690–770 ms | 605–655 ms |
| Lot 27, scène lourde, préparée | 44–63 images, médiane 0,7–1,1 ms, pire 388 ms (une seule) | 38–47 images, médiane 1,0–2,5 ms, pire 400 ms (une seule) |
| Lot 27, scène lourde, image du changement | 228–252 ms | 198–206 ms |

Le pire de la préparation est la première compilation du programme PBR d'une variante de matériau, une étape qui ne se coupe pas
(G699) ; l'image du changement préparé paie les pipelines du premier dessin des modèles (G700). 19 éléments pris à la préparation,
0 fichier relu. Résultats : `make -j8 all-debug` sans avertissement ; `make -j8 demo-test-unit` 670 / 670 cas (302 375 assertions) ;
suites GPU `app/*`, `renderer/*`, `assets/*`, `anim/*` (OpenGL et Vulkan, `ENGINE_TEST_REQUIRE_GPU=1`) 502 / 502 cas (83 754
assertions) ; `make check` vert ; `make -j8 e2e-init E2E_RELOAD_MAX=30` vert (capture `capture-exemple-debug` regardée : barre pleine
et « La balle est prête » sous le bouton) ; site : `npm run build` (79 pages), `check-links` (7 880 liens), `check-anchors` (2 335 ancres) verts. ASan + UBSan (après `make fclean` et `make demo-fclean`, cas `API-27`, `API-22`, `API-26` et de skinning, OpenGL et Vulkan) : 32 / 32 cas (4 527 assertions), aucun message (le build sanitizer a d'abord échoué sur un faux positif `-Wstringop-overflow` de GCC 13 dans le test, corrigé). Non vérifié : Windows et macOS, clang-format (absent du poste),
essai dans une vraie fenêtre.

Lot 28 (branche `feat/API-28-sons-transitions`, depuis `feat/API-27-prechargement`) : réponses de l'auteur (2026-12-03) à A108,
A110 et A111 : noms des sons, salves de sons, transitions de scène, F12 et `make exemple-run`.
**Fait** : les sons déclarés se jouent par `Scene::playSound` / `playSoundAt` / `playSoundOn` (`play` / `playAt` / `playOn` retirés) :
nom déclaré cherché d'abord (scène ou `Monitor`, puis commun), sinon fichier ; ni l'un ni l'autre : avertissement une fois, rien
n'est joué, le jeu continue (avant : un fichier absent arrêtait le jeu) ; un fichier qui existe mais ne se lit pas arrête le jeu ;
options données avec un nom déclaré : leurs champs non par défaut l'emportent (`Game::playNamed`, `playDeclared`,
`src/app/simple_audio.cpp`). `SoundDesc::maxPerCooldown` (défaut 1 = règle du lot 23) : lancements acceptés ensemble dans
`cooldown` et `radius`, refusés comptés dans `tooSoon`. Transitions (`src/app/simple_prepare.cpp`, `src/app/simple.cpp`) :
`changeScene(nom, SceneChange)`, `WhileLoading` (`Default`, `Stay`, `LoadingScene`, `StartAnyway`), `Game::setLoadingScene` /
`setWhileLoading` / `whileLoading` / `loadingTarget` / `sceneReady`, `Scene::changeSceneWhenReady` / `sceneReady` / `loadingTarget`,
`virtual Scene::loading(const SceneProgress &, float)`, `virtual Scene::onSceneReady(std::string_view)` (`Game::advanceScenes`,
`beginChange`, `noticeReady`, `startScene`) ; une scène jamais démarrée ne reçoit pas `stop` ; `Monitor::currentScene()` nul tant
qu'une scène lancée tout de suite attend. `make exemple` / `exemple-run` en debug par défaut (`EXEMPLE_TYPE ?= debug`) ; dans une
version sans outils de debug, leur touche l'écrit une fois dans le journal (`simple_debug.cpp`). Exemple complet : écran de
chargement (`scenes/chargement.hpp`, `ChargementView.cui`, `chargement_state.hpp`, `game.setLoadingScene("chargement")`),
`Menu::preload`, fin de la collecte en « porte » (`prepareScene("menu")`, animation, `onSceneReady`, `changeSceneWhenReady`),
Échap de la balle et de la collecte par `changeSceneWhenReady("menu")`, compteur avec la scène attendue, rebond
`maxVoices = 8, maxPerCooldown = 3`. A110 confirmé. Décisions : A112. Manques : G704 à G707 ; G701 en partie corrigé.
Tests : 9 cas `API-28` : 3 dans `tests/app/simple_declared_sound_tests.cpp` (nom d'abord puis fichier, options ; 10 lancements au
même endroit et à la même image avec `maxPerCooldown = 3` : 3 acceptés, refusés comptés dans `tooSoon`, lancements espacés de plus
que `cooldown` tous entendus ; `maxPerCooldown` sous 1 ramené à 1), 5 dans `tests/app/simple_transition_tests.cpp` (1 sans GPU ;
choix du jeu : `Stay` par défaut, `LoadingScene` dès `setLoadingScene` ; 4 en `app/simple/gpu`, OpenGL et Vulkan : scène de
chargement pendant la préparation puis `start` sans relire de fichier, scène de chargement donnée par l'appel, la scène de
chargement qui part ailleurs, cible au fichier manquant, scène de chargement inconnue ; `StartAnyway` avec `loading` à chaque image
jusqu'à `start` ; porte : `sceneReady`, `onSceneReady`, `changeSceneWhenReady`), 1 dans
`tests/app/simple_debug_tests.cpp` (message une fois de la touche sans outils) ; le cas `API-15` du fichier manquant attend
maintenant un message et pas d'erreur.
Résultats : `make -j8 all-debug` sans avertissement (chaque commit du lot compilé à part) ; `make -j8 demo-test-unit` 671 / 671 cas
(302 385 assertions) ; suites GPU `app/*`, `renderer/*`, `assets/*`, `anim/*` (OpenGL et Vulkan, `ENGINE_TEST_REQUIRE_GPU=1`) 511 / 511
cas (84 403 assertions) ; `make check` vert ; `make -j8 e2e-init E2E_RELOAD_MAX=30` vert (captures `capture-exemple` et
`capture-exemple-debug` regardées : menu, « La balle est prête », compteur) ; site : `npm run build` (79 pages), `check-links`
(7 880 liens), `check-anchors` (2 341 ancres) verts ; ASan + UBSan (après `make fclean` et `make demo-fclean`, cas
`API-28`, `API-23`, `API-15`, `API-25`, `API-27`, OpenGL et Vulkan) : 45 / 45 cas (4 278 assertions), aucun message (UBSan a d'abord
signalé une conversion vers un mauvais type dans le harnais du test des sons déclarés, `Harness::start` sur la scène « shadowed » du
lot 23 : corrigé par `Harness::open`). Non vérifié : Windows et macOS, clang-format
(absent du poste), essai dans une vraie fenêtre (écran de chargement et porte vus par les tests, pas à l'œil).

Lot 29 (branche `feat/API-29-rechargement`, depuis `feat/API-27-prechargement`) : modifier les scènes en direct (G603 fermé).
**Fait** : en debug et dev, scènes et `Monitor` d'un projet de l'API simple dans la bibliothèque de jeu (`OROSMO_SCENES` dans
`src/game/scenes.cpp`, `Game::addScenes(oro::projectScenes())`, `include/orosmo/app/simple_reload.hpp`) ; en version finale
(`OROSMO_GAME_STATIC`) liés dans l'exécutable, sans constructeur ni chargeur. Construction lancée par le programme
(`make game BUILD_TYPE=<type>`, `app::BuildScheduler` : 1 s de calme, une à la fois, une seule de plus si des fichiers changent
pendant l'une ; `src/app/simple_reload_dev.cpp`) ; `--reload auto|manual|off` et `Game::setHotReload` (défaut `manual` : F5,
commande `reload` de la console, `make game` à la main), `setReloadKey`, `reloadNow`, `reloadStats` (`ReloadStats`) ;
`--reload-scene keep|restart` et `Game::setReloadScene`. Rechargement gardé (`detail::Keeper`, `src/app/simple_reload.cpp`) :
valeurs nommées par `OROSMO_KEEP` écrites par l'ancien code dans un arbre de valeurs et relues par nom par le nouveau (`oro::Keep`,
conversions de nombres, messages pour les champs nouveaux, changés ou disparus), scène reconstruite à la même place
(`Scene::operator new` : 1,5 fois la taille plus 256 octets) pour que les vues gardent leurs pointeurs (`ViewHost::addressesInto`
vérifie où elles pointent), état du moteur de la scène gardé (`swapBase`), fils arrêtés avant, demandes `onMainThread` de
l'ancienne version retirées, `Scene::reloaded()` ensuite ; sinon relance avec message. Toutes les versions de la bibliothèque
restent chargées (`GameModule::retainCode`). Erreur de compilation ou bibliothèque invalide : l'ancien code continue, erreur
en notification (haut à droite) et au journal. `data<T>()` et `Board` rangés par nom de type et taille (`detail::typeKey`).
Vues `.cui` d'un `Monitor` reconstruites après un rechargement (`setRoot`, couches mises à jour à chaque image). Modèle
`orosmo init --simple` et exemple complet passés à `src/game/scenes.cpp`. Décisions : A113. Manques : G720 à G729.
Tests : `tests/app/simple_reload_tests.cpp` (suite `app/simple` : `projectScenes`, options de lancement, `data<T>` par nom ;
suite `app/simple/gpu`, OpenGL et Vulkan, bibliothèque de scènes `tests/app/scene_module/scenes.cpp` en trois versions :
(a) logique changée et valeurs gardées, monitor et `std::atomic` compris, fil de la scène arrêté avant, `reloaded` appelée ; (b) `restart` rappelle `start`, version
sans `OROSMO_KEEP` relancée ; (c) compilation en erreur (faux compilateur), bibliothèque sans scènes, fichier abîmé : l'ancien
code continue, puis la bonne version est prise) ; `tests/app/build_scheduler_tests.cpp` (suite `app/build`, (d) : dix
enregistrements rapprochés donnent une construction, fausse horloge et faux compilateur ; jamais deux à la fois) ;
`make e2e-init` : `tools/e2e_simple_reload.py` (projet `--simple`, `--reload auto`, `Level::update` modifié, même processus,
`hud.line` gardé, exécutable intact) et contrôle GAME-07 de la version finale `--simple`.
Mesures (Linux, GCC 13, Intel Arc, Mesa, headless, 2026-12-03) : remplacement dans le jeu 0,07 à 0,17 ms (tests, OpenGL et
Vulkan) ; projet `--simple` de `make e2e-init` : enregistrement → nouveau code en marche 7,0 s (construction 5,5 s) ; exemple
complet (`menu.hpp` modifié, `etat.record` gardé) : 9,5 s machine au repos (construction 8,1 s), 20 à 23 s machine chargée par
d'autres constructions (19 à 21 s), remplacement 0,1 ms. Corrections trouvées en construisant l'exemple : champs de type
caractère (`std::in_range` refuse `char` : `detail::fitsIn`), `ViewHost::mountFromLibrary` absent de l'exécutable d'un projet
simple (`ViewHost::keepLibraryViews`), faux positif `-Wstringop-overflow` de GCC 13 sur `resize` d'un `std::vector<char>` en
release. Résultats : `make -j8 all-debug` sans avertissement ; `make -j8 demo-test-unit` 677 / 677 cas (302 446 assertions) ;
suites GPU `app/*`, `renderer/*`, `assets/*`, `anim/*` (OpenGL et Vulkan, `ENGINE_TEST_REQUIRE_GPU=1`) 512 / 512 cas
(83 924 assertions) ; `make check` vert ; `make -j8 e2e-init E2E_RELOAD_MAX=30` vert ; site : `npm run build` (79 pages),
`check-links` (7 882 liens), `check-anchors` (2 343 ancres) verts ; ASan + UBSan (après `make fclean` et `make demo-fclean`, cas `API-29`, `API-25`, `API-27` et du
rechargement des vues `.cui`, OpenGL et Vulkan) : 29 / 29 cas (2 415 assertions), aucun message. Non vérifié : Windows (MinGW) et macOS (G724),
clang-format (absent du poste), essai dans une vraie fenêtre (F5 au clavier réel).

Lot 30 (branche `feat/API-30-noms-entrees`, depuis `feat/API-28-29-integration`, demande de l'auteur du 2026-12-05) : requêtes
d'actions nommées comme des entrées. **Fait** : `Scene::started` → `pressed`, `Scene::active` → `held`, `Scene::ended` →
`released` (aussi pour `Monitor`) ; `Service::started` → `pressed`, `Service::active` → `held`, et `Service::released` ajouté
(`Board::ActionSeen` : `presses` et `releases`). Sans alias ; `value` inchangé. Exemple complet, modèle `--simple`, guide et
référence du site mis à jour. Décision : A115. Tests : cas `API-03` de `tests/app/simple_tests.cpp` (le cas du service couvre
maintenant `pressed`, `released` et `held`). Résultats (Linux, GCC 13) : `make -j8 all-debug` sans avertissement ;
`make -j8 demo-test-unit` 678 / 678 cas (302 456 assertions) ; suites GPU `app/simple*` (OpenGL et Vulkan,
`ENGINE_TEST_REQUIRE_GPU=1`) 115 / 115 cas (8 638 assertions) ; `make check` vert ; `make -j8 e2e-init E2E_RELOAD_MAX=30` vert
(exemple complet et modèle `--simple` compilés ; avec la limite par défaut de 5 s, seul le temps de rechargement échoue, 7,5 s
sur une machine chargée par d'autres constructions) ; site : `npm run build` (79 pages), `check-links` (7 882 liens),
`check-anchors` (2 349 ancres) verts. Reste : `site/src/data/code-etapes.html` (branche `feat/M15-site`) à mettre à jour à la
fusion. Non vérifié : Windows et macOS, ASan/UBSan, clang-format (absent du poste).

Lot 31 (branche `feat/API-31-hasard-minuterie`, depuis `feat/API-28-29-integration`) : demande de l'auteur du 2026-12-05
(« ajoute random, after et le callback de fin de son », pour lancer des musiques à intervalles aléatoires).
**Fait** : `oro::random(min, max)` (`include/orosmo/app/simple.hpp`, gabarits `std::integral` sauf `bool` : `[min, max]` ;
`float` / `double` : `[min, max)` ; `detail::randomBelow` / `randomBetween` dans `src/app/simple.cpp`), même générateur et même
graine (`Game::setRandomSeed`) que `Color::random`, conversion propre depuis un tirage de 64 bits, sûre depuis tout fil, non remise
à zéro par un rechargement. `Scene::after(seconds, code)` : une fois, sur le fil principal, au temps des pas de la physique
(`Game::runWaits` à la fin de chaque pas, après `fixedUpdate` de la scène et des monitors), oublié quand la scène est quittée et au
rechargement (`Scene::waits_`, non repris par `swapBase`). `Sound::onEnd(std::function<void()>)` (fin naturelle seulement) et
`Sound::onEnd(std::function<void(SoundEnd)>)` (`SoundEnd::Finished` / `Stopped`) : appelés dans `Game::updateAudio`
(`Game::endSounds`, `src/app/simple_audio.cpp`) au plus une image après la fin ; oubliés au changement de scène
(`stopAllSounds`), au rechargement (`Game::dropSoundCallbacks` dans `Keeper::takeVersion`) et à `detach`. Exemple « musique à
intervalles aléatoires » dans le guide et la référence (et sa forme `Monitor` pour toute la partie). Décisions : A117.
Manques : G770 à G772.
Tests : `tests/app/simple_timer_tests.cpp` : 4 cas `app/simple` sans GPU (même graine même suite, autre graine autre suite ;
premiers nombres de la graine 42 figés ; bornes : entier compris des deux côtés, réel jamais égal à `max`, bornes échangées,
égales, infinies, NaN, `int64` entier ; 4 fils en même temps) ; 6 cas `app/simple/gpu`, OpenGL et Vulkan (`after` : pas 1, 10,
15, 30 et 30 pour 0, 0 depuis `fixedUpdate`, 0,25 s, 0,5 s et 0,25 + 0,25 s, une seule fois chacun, sur le fil principal ;
oubli au changement de scène et depuis `stop()`, refus depuis un fil, attente d'un monitor au pas 60 ; `onEnd` dans l'image où
`playing()` devient faux, après `update`, une fois, remplacé par un second, rien sur un `Sound` vide ou déjà fini ; raisons
`Stopped` de `stop`, `fadeOut`, `stopSounds`, `AfterDestroy`, boucle jamais finie ; oubli au changement de scène, son d'un monitor
compris, et à `detach` ; musique à intervalles aléatoires : 6 lancements ou plus en 1,5 s, attentes dans [0,05 ; 0,1),
identiques d'une partie à l'autre) ; 1 cas `API-31` dans `tests/app/simple_reload_tests.cpp` (sans rechargement, l'attente et le
`onEnd` de la v1 s'exécutent ; avec, ni l'un ni l'autre, et `reloaded()` de la v2 repose une attente qui s'exécute). Le test du
rechargement a trouvé l'oubli des `onEnd` placé au premier chargement au lieu du rechargement : corrigé avant le commit.
Résultats, après fusion de `feat/API-28-29-integration` (API-30) : `make -j8 all-debug` sans avertissement ; `make -j8 demo-test-unit`
682 / 682 cas (312 678 assertions) ; suites GPU `app/*` (OpenGL et Vulkan, `ENGINE_TEST_REQUIRE_GPU=1`) 183 / 183 cas (21 655
assertions), dont les 11 cas `API-31` ; `make check` vert ; `make -j8 e2e-init E2E_RELOAD_MAX=30` vert (machine chargée par
cinq agents) après correction de `mk/engine.mk` (`TOOLS_TEMPLATE` ne suivait pas `template-simple` : l'outil `orosmo` gardait
l'ancien modèle `--simple`, avec `started`) ; site : `npm run build` (79 pages), `check-links` (7 883 liens), `check-anchors`
(2 371 ancres) verts (`check-extraits` n'existe pas sur cette branche) ; ASan + UBSan (après `make fclean` et `make demo-fclean`) :
`demo-test-unit` 682 / 682 cas, cas GPU `API-31`, `API-29`, `API-15`, `API-28` 44 / 44 (13 602 assertions), aucun message.
Non vérifié : Windows et macOS (G770 à G772), clang-format (absent du poste), essai dans une vraie fenêtre avec une carte son.

Lot 32 (branche `feat/API-32-demarrage-desync`, depuis `feat/API-28-29-integration`, demande de l'auteur du 2026-12-05,
refaite selon sa conception) : ce qui peut arriver plus tard. **Fait** : `virtual void Scene::desyncStart()`, appelée juste après
`start()` dans la même image (`Game::startScene` → `startDesync`) ; `model`, `object`, `loadGroup`, forme texturée,
`playSound` / `playMusic` d'un fichier pas encore là y lancent la lecture en arrière-plan, listés dans `preload` ou non
(`Game::collect`, `Preparation` en mode `desync` : file `pending`, `readOrder`, `urgent`, une erreur reste avec son élément ;
`queueSteps` / `queueDesync` / `desyncFailed` dans `src/app/simple_prepare.cpp`) ; entité rendue à sa place, invisible, maillage
greffé à l'arrivée et réglages rejoués (`Scene::waitFor`, `later`, `arrive`, `Game::deliverPending`) ; groupe rendu vide puis
rempli (`fillGroup`) ; son joué à l'arrivée (`collectSound`), sauté s'il est demandé ailleurs avant (`desyncSkips`, une ligne une
fois en debug) ; `ready` (objet, groupe, son), `desyncReady`, `need`, `loadNow` (ligne « loaded by force at picture N, X ms »),
`LoadStats::loadedNow` ; message de lecture trop tôt (`Scene::early` : `animations`, `Group::members`, `Group::name`, `find`) ;
`--desync-delay S|A..B|never` et `--desync-seed N` (`Game::readDesyncOptions` à `attach`, filtrés et vérifiés par
`Keeper::takeOptions`, dans `--help`, acceptés si les outils de debug sont actifs ; splitmix64). Retirés : `desyncStart("nom")`,
`WhileLoading::DesyncStart`, `restartDesync`, `readNow` (première version du lot). Corrigé : `pumpPreparations` sortait tôt
quand aucune préparation de scène n'était en cours. Décision : A116. Manques : G760 à G764. Tests :
`tests/app/simple_desync_tests.cpp` (suite `app/simple` : valeurs fausses de `--desync-delay` / `--desync-seed` refusées par
`run` ; suite `app/simple/gpu`, OpenGL et Vulkan : arrivée dans l'ordre des appels sans lecture sur le fil principal, même
entité, réglages rejoués, groupe rempli, musique jouée à l'arrivée ; `need` en tête ; `loadNow` ; délai fixe et son sauté dans
`update` ; délai tiré reproductible ; `never` et `loadNow` ; option refusée sans outils de debug ; scène quittée avant la fin ;
lecture trop tôt ; fichier manquant). Résultats (Linux, GCC 13, Intel Arc, Mesa, 2026-12-05, après fusion de l'API-31) :
`make -j8 all-debug` sans avertissement ; `make -j8 demo-test-unit` 683 / 683 cas (312 688 assertions) ; suites GPU
`app/simple*` (`ENGINE_TEST_REQUIRE_GPU=1`) 135 / 135 cas (24 138 assertions) ; ASan + UBSan (après `make fclean` et
`make demo-fclean`) sur `app/simple*` : 135 / 135 cas (27 043 assertions), aucun message ; `make check` vert ;
`make -j8 e2e-init E2E_RELOAD_MAX=30` vert (machine chargée par d'autres constructions) ; site : `npm run build` (79 pages),
`check-links` (7 883 liens), `check-anchors` (2 377 ancres) verts. Démo : `./bin/debug/main --desync-delay 1..4` dans un projet
qui définit `desyncStart`. Non vérifié : Windows et macOS, clang-format (absent du poste), essai dans une vraie fenêtre ; pas
d'usage dans l'exemple complet (d'autres lots le modifient).

Lot 33 (branche `feat/API-33-preload-appris`, depuis `feat/API-28-29-integration`, conception de l'auteur du 2026-12-05) :
préchargement appris en jouant. **Fait** : en debug (outils de debug actifs), `Game::learnUse` note ce que la scène courante
charge par la couche simple (`model`, `object`, `loadGroup`, forme texturée, niveaux `mesh("fichier")` via `Game::collect` ;
`playSound` / `playMusic` d'un fichier via `startSound`), dans l'ordre du premier usage, avec le moment (`start`, `desync`,
`update`) et le nombre de copies avant le premier `update` ; à la fin de la scène (`stopScene` → `learnEnd`), la passe est
fusionnée (`detail::mergeLearned`) dans `assets/preload.learned.json` (`writeLearned` / `parseLearned`, JSON stable : scènes par
nom, éléments par priorité, aucune horloge, écrit seulement s'il change, par `.tmp` puis renommage). Affinage à chaque passe ;
appris de nouveau quand plus de la moitié de `start` / `desyncStart` diffère (avertissement « changed too much ») ou quand le
fichier a été effacé à la main (avertissement « was deleted ») ; un élément dont le fichier a disparu est retiré. `prepareScene`,
les transitions de `changeScene` et `hasToPrepare` utilisent le fichier en plus du `static void preload` facultatif
(`Game::addLearnedJobs`, même ordre, copies au maximum des deux). Avertissement « never analysed » pour une scène absente du
fichier (au démarrage en debug ; `--check-preload` à la construction finale). Test automatique : `Game::testScenes(images)` ou
`--test-scenes` (`learnFrame` : première scène puis les autres par nom, puis `quit`), `make test-scenes`. Réglage du projet
`OROSMO_PRELOAD ?= learn test` dans `config.mk` (mots `learn`, `test`, `off` ; `detail::parsePreloadSetting`,
`detail::makeVariable` ; `Game::setLearnPreload` force). `make release` (jeu de l'API simple) : test des scènes d'abord si `test`,
copie du fichier dans `bin/release/assets` (aussi par `orosmo-assets`, `kCopiedAssetFiles`), puis `--check-preload`
(avertissements seulement). API : `setLearnPreload`, `learnPreload`, `testScenes`, `testingScenes`, `learnedPreload`,
`sceneAnalysed`, `scenesNotAnalysed`, `learnedPreloadFile` (`include/orosmo/app/simple.hpp`, `simple_learn.hpp`,
`src/app/simple_learn.cpp`). Décision : A118. Manques : G780 à G785. Tests : `tests/app/simple_learn_tests.cpp` (suite
`app/simple`, 5 cas : fichier écrit, relu, refusé s'il est faux ; fusion par priorité, affinage, fichiers disparus ; remise à
zéro ; lecture de `OROSMO_PRELOAD` ; `Game` avant `run` et `--check-preload` sans fenêtre ; suite `app/simple/gpu`, OpenGL et
Vulkan, 4 cas : `start`, `desyncStart` et `update` notés dans l'ordre avec les copies, fichier inchangé sans apprentissage ;
affinage, remise à zéro et fichier effacé ; test automatique de toutes les scènes ; préparation d'après le fichier, sans lecture
au démarrage ni dans `update`, par `prepareScene` et par `StartAnyway`) ; `make e2e-init` construit l'exemple complet et le jeu
`--simple` en release et vérifie le fichier (4 scènes), sa copie et `--check-preload`. Résultats (Linux, GCC 13, Intel Arc,
Mesa, 2026-12-05) : `make -j8 all-debug` sans avertissement ; `make -j8 demo-test-unit` 688 / 688 cas (312 753 assertions) ;
suites GPU `app/simple*` (`ENGINE_TEST_REQUIRE_GPU=1`) 144 / 144 cas (25 109 assertions), aucun message de validation ; ASan +
UBSan (après `make fclean` et `make demo-fclean`) sur `app/simple*` : 144 / 144 cas (28 244 assertions), aucun message ; `make check` vert ;
`make -j8 e2e-init E2E_RELOAD_MAX=30` vert ; site : `npm run build` (79 pages), `check-links` (7 884 liens), `check-anchors`
(2 385 ancres) verts. Démo : dans un projet `orosmo init --simple`, `make test-scenes` puis `make release` (`./bin/release/<jeu>
--check-preload`). Non vérifié : Windows et macOS, clang-format (absent du poste), essai dans une vraie fenêtre.

Lot 34 (branche `feat/API-34-actif`, depuis `feat/API-28-29-integration`, spécification de l'auteur du 2026-12-05) : garder
un objet sans effet. **Fait** : `Entity::setActive(bool)` / `active()`, `Scene::setActive` / `activeOf`, `Group::setActive` /
`active()`, `GroupSetting::Active`, `ObjectInfo::active` (`include/orosmo/app/simple.hpp`, `src/app/simple.cpp`
`Scene::applyActive`). Inactif : caché, donc ni dessin ni ombre, et animation figée (`SceneRenderSystem::update` n'avance que les
modèles visibles) ; visibilité demandée gardée à part (`Owned::inactive`, `applyVisible`, `visibleOf`) ; sons de l'objet tenus
en pause, pause du jeu gardée à part, `resume*` ne les relance pas, son lancé sur lui tenu aussi, arrêtés s'il est détruit
inactif ; plus un obstacle acoustique (`Game::holdSoundsOf`, `SoundState::Object::inactive`, `Playing::held` / `paused`,
`src/app/simple_audio.cpp`) ; groupe : l'objet qui choisit l'emporte, `inherit`, `unset` ; `desyncStart` : rejoué à l'arrivée,
`active()` dit déjà ce qu'il sera (`Owned::activeAsked`) ; listé par `objects()` et `find`, marqué « (inactive) » par la
commande `objects` de la console F12 et « boss (model, inactive) » dans l'onglet Entities (`src/app/simple_debug.cpp`). Lumière
refusée (message). Pas de physique ni de collision dans l'API simple : rien à couper. Décision : A119. Manques : G790 à G795.
Tests : `tests/app/simple_active_tests.cpp`, suite `app/simple/gpu`, OpenGL et Vulkan, 8 cas `API-34` : image identique à
`setVisible(false)` et ombre partie (pixels), retour à l'image d'avant ; visibilité demandée pendant l'inactivité, appels de
`Scene`, lumière refusée, objet détruit ; sons en pause puis repris (niveaux du mélangeur), `pauseSounds` / `resumeSounds`
pendant l'inactivité, son lancé sur un objet inactif, pause du jeu gardée, objet détruit inactif ; obstacle retiré puis remis ;
animation figée puis reprise au même temps ; `objects()`, `find`, console F12, onglet Entities ; groupe (l'objet l'emporte,
membre ajouté ensuite, `inherit`, `unset`, `remove`, `setVisible` du groupe, lumière du groupe) ; `desyncStart` (objet et groupe
rendus inactifs avant l'arrivée). Résultats (Linux, GCC 13, Intel Arc, Mesa, 2026-12-05) : `make -j8 all-debug` sans
avertissement ; `make -j8 demo-test-unit` 683 / 683 cas (312 688 assertions) ; suites GPU `app/simple*`
(`ENGINE_TEST_REQUIRE_GPU=1`, OpenGL et Vulkan) 143 / 143 cas (24 594 assertions), dont les 8 cas `API-34` (597 assertions) ;
ASan + UBSan (après `make fclean` et `make demo-fclean`) sur `app/simple*` : 143 / 143 cas (25 152 assertions), aucun message ; `make check` vert ; site : `npm run build` (79 pages), `check-links` (7 883 liens), `check-anchors`
(2 380 ancres) verts. Démo : `make exemple-run` puis F12, commande `objects`, sur un projet qui appelle `setActive(false)`.
Non vérifié : Windows et macOS, clang-format (absent du poste), essai dans une vraie fenêtre avec une carte son,
rechargement à chaud et `Monitor` (G795) ; pas d'usage dans l'exemple complet (d'autres lots le modifient). Après fusion de
l'API-33 (`feat/API-28-29-integration` c3b889e0, depuis un arbre propre) : `make -j8 all-debug` sans avertissement ;
`make -j8 demo-test-unit` 688 / 688 cas (312 753 assertions) ; suites GPU `app/simple*` 152 / 152 cas (25 662 assertions) ;
`make check` vert ; site : 79 pages, `check-links` (7 884 liens), `check-anchors` (2 388 ancres) verts. ASan + UBSan : mesuré
avant la fusion seulement.

Lot 35 (branche `feat/API-35-retours-hasard`, depuis `feat/API-28-29-integration`, décisions de l'auteur du 2026-12-05 sur A116
et A117) : version finale, suite à soi, attente répétée. **Fait** : `--desync-delay` / `--desync-seed` **refusés dans la version
finale du jeu même avec `setDebugTools(true)`** (`Game::readDesyncOptions`, `src/app/simple_prepare.cpp`) ; la version vient du
jeu : `oro::GameBuild`, `detail::kGameBuildHere` (constante à liaison interne selon `NDEBUG`), argument par défaut des
constructeurs de `Game`, `Game::build()` (`include/orosmo/app/simple.hpp`). `oro::Random` (`Random(seed)`, `Random()` dont la
graine est un tirage de la suite partagée, `random(min, max)` avec les surcharges et conversions de la fonction libre, `color()`,
`==`) ; les fonctions libres `random` et `Color::random` restent, leur suite est inchangée (`detail::randomBelow` /
`randomBetween` / `randomColor` prennent le générateur, `src/app/simple.cpp`). `Scene::repeat(seconds, code)` (`Scene::addWait`,
`Wait::every` / `order`, `Game::runWaits` : grille fixe, une fois par pas au plus, ordre heure puis appels avec `after`, même
vie qu'`after`). Vérifié : `after` est oublié au changement de scène (sauf `Monitor`) et au rechargement, `keep` compris (écart
avec la demande du lot, à confirmer : A120 §6). Pas de moyen d'arrêt pour `after`, `repeat`, `every` : proposition A120 §5.
Décisions : A116 §9, A117, A120. Manques : G800 à G803 (G770, G772 mis à jour). Tests : `tests/app/simple_timer_tests.cpp`
(`app/simple` : 2 cas `API-35` `Random` ; `app/simple/gpu`, OpenGL et Vulkan : 2 cas `API-35` `repeat`),
`tests/app/simple_build_debug_tests.cpp` et `simple_build_final_tests.cpp` (unités compilées sans et avec `NDEBUG`, même moteur
release : `Debug` / `Final`), `tests/app/simple_desync_tests.cpp` (cas `API-35` : refus en version finale avec et sans outils
de debug, prise en debug ; le harnais passe `GameBuild::Debug`), cas `API-31` de `tests/app/simple_reload_tests.cpp` étendu
(`repeat` oublié au rechargement). Résultats (Linux, GCC 13, Intel Arc, Mesa, 2026-12-05) : `make -j8 all-debug` sans
avertissement ; `make -j8 demo-test-unit` 692 / 692 cas (318 988 assertions) ; suites GPU `app/simple*`
(`ENGINE_TEST_REQUIRE_GPU=1`, OpenGL et Vulkan) 159 / 159 cas (32 663 assertions), aucun message de validation, dont les 7 cas
`API-35` et le cas de rechargement (7 423 assertions) ; ASan + UBSan (après `make fclean` et `make demo-fclean`) sur
`app/simple*` : 159 / 159 cas (33 168 assertions), aucun message ; `make check` vert ; `make e2e-init E2E_RELOAD_MAX=30` vert (`-j14`) ; site : `npm run build`
(79 pages), `check-links` (7 884 liens), `check-anchors` (2 394 ancres) verts. Démo (projet `--simple` de `make e2e-init`) :
`./bin/release/simplegame --api opengl --headless --frames 5 --desync-delay 3` écrit « not in the final build of the game »
(option ignorée), `./bin/debug/main` avec les mêmes options écrit « what desyncStart asks arrives 3.000000 s later » ;
`Random` et `repeat` par le code du jeu. Non vérifié : Windows et macOS, clang-format (absent du poste), essai dans une vraie fenêtre ; pas d'usage dans
l'exemple complet. Note : les nouveaux tests évitent `Game(title)` et `simpleSettings` (`defaultSettings` est inline et
`tests/app/view_host_tests.cpp` en a une autre définition, `OROSMO_CUI_RELOADABLE` : une première version des tests faisait
échouer ce cas-là selon l'ordre de l'édition de liens).

Lot 36 (branche `feat/API-36-preload-par-scene`, depuis `feat/API-28-29-integration`, décisions de l'auteur du 2026-12-05 sur
A118) : préchargement appris, un fichier par scène. **Fait** : un fichier par scène, `assets/preload/<scène>.preload.json`
(`orosmo::assets::preloadFileStem` / `sceneOfPreloadStem` : `[a-z0-9-_]` gardés, tout autre octet `%XX`, noms réservés de
Windows évités ; `writePreloadSource` / `parsePreloadSource` : `version`, `about`, `scene`, `start`, `desyncStart`, éléments
`kind`, `name`, `copies`, clé inconnue refusée ; `include/orosmo/assets/preload_asset.hpp`, `src/assets/preload_asset.cpp`) ;
compilé pour la version finale en `<scène>.preload.asset` (`compilePreload` / `loadPreload` : conteneur `.asset`, `kind` 3,
section `PREL`, sans JSON) par `orosmo-assets` (`buildAssets` : `preload/*.preload.json`, `.asset` sans source retiré,
`--preload-only`, `BuildOptions::preloadOnly`) ; seuls `start` (et `loading` d'une scène `StartAnyway`) et `desyncStart` sont
appris (`Game::learnStarted` ferme la passe ; plus de moment `update`) ; fusion au seuil d'un tiers (`detail::mergeLearned`) ;
`Game::relearn(std::string_view)`, `relearnAll`, `--relearn <scène>|all` (debug du jeu seulement : `build()` puis outils de
debug, comme `--desync-delay`) ; `testNewScenes` / `--test-new-scenes` (ce que lance `make release`), `make test-scenes`
rejoue tout ; `--check-preload` nomme aussi les fichiers d'aucune scène ; ancien `assets/preload.learned.json` converti une
fois (`detail::parseLegacyLearned`) ; avertissement au démarrage pour un fichier d'aucune scène. Préparation : la scène
n'attend que sa partie `start` (`Preparation::waited`, `hasToPrepare` via `hasLearnedStart`) ; la partie `desyncStart` suit en
arrière-plan, dans l'ordre appris, au budget `Game::setPrepareDesyncBudget` (1 ms par image par défaut) tant que la scène n'est
pas courante, puis par la lecture de `desyncStart` (`Game::seedDesync`, `openDesync`, `runDesyncThread`) ;
`SceneProgress::desyncTotal` / `desyncDone`. `make release` du projet : `--test-new-scenes`, puis `orosmo-assets
--preload-only`, puis `--check-preload` (`apps/demo/Makefile`, `assets/preload/` hors de la date des assets). Décisions : A118
(appliquée), A121. Manques : G810 à G819 (G780 à G783 mis à jour, G782 corrigé). Tests : `tests/assets/preload_asset_tests.cpp`
(`assets/preload`, 4 cas : nom de fichier, JSON, `.asset` et relecture identique, octet changé refusé, `buildAssets`),
`tests/app/simple_learn_tests.cpp` (`app/simple`, 4 cas : fusion au tiers et `relearn`, ancien fichier, `OROSMO_PRELOAD`,
fichiers par scène et `--check-preload` en sources et en compilé ; `app/simple/gpu`, OpenGL et Vulkan, 6 cas : rien de `update`
appris, affinage / tiers / `relearn` / fichier effacé, `relearn` sans apprentissage et refusé sans outils de debug ou en version
finale, conversion de l'ancien fichier et fichier orphelin, `testScenes` / `testNewScenes`, la scène n'attend que `start` et la
partie `desyncStart` arrive en arrière-plan, budget 0 puis budget par défaut avant le début, première scène non préparée) ;
`make e2e-init` vérifie un fichier et un `.asset` par scène (exemple complet : 4 scènes ; jeu `--simple` : `level`), aucun
ancien fichier, `--check-preload`, et que les `make release` suivants ne rejouent rien. Résultats (Linux, GCC 13, Intel Arc,
Mesa, 2026-12-05), après fusion de l'API-35 (`feat/API-28-29-integration` ed9e6238, arbre propre, `-j14`) : `make all-debug`
sans avertissement ; tests unitaires (`demo-test-unit`, binaire lancé hors du verrou) 695 / 695 cas (319 122 assertions) ;
suites GPU `app/simple*` et `assets/preload` (`ENGINE_TEST_REQUIRE_GPU=1`, OpenGL et Vulkan) 164 / 164 cas (33 196
assertions), aucun message de validation, dont les 14 cas `API-36` / `API-33` (1 544 assertions) ; `make check` vert ;
`make e2e-init E2E_RELOAD_MAX=30` vert ; site : `npm run build` (79 pages), `check-links` (7 885 liens), `check-anchors`
(2 395 ancres) verts. Avant la fusion : `demo-test-unit` 691 / 691 cas (312 887 assertions), GPU 157 / 157 cas (25 978
assertions), ASan + UBSan (après `make fclean` et `make demo-fclean`) sur `app/simple*` et `assets/preload` : 157 / 157 cas
(26 753 assertions), aucun message ; ASan + UBSan non relancés après la fusion. Démo : dans un projet `orosmo init --simple`,
jouer en debug (`make run`), puis `ls assets/preload`, `make release` et `./bin/release/<jeu> --check-preload` ;
`./bin/debug/main --relearn level`. Non vérifié : Windows et macOS (G818, G819), clang-format (absent du poste), essai dans une
vraie fenêtre.

Lot 37 (branche `feat/API-37-arriere-plan`, depuis `feat/API-28-29-integration` 954f0629, demande de l'auteur du 2026-12-05) :
charger et calculer en arrière-plan depuis `update`. **Fait** : `Scene::inBackground(code)` (`desyncStart` à la demande, depuis
`start`, `update`, `fixedUpdate` et les rappels du fil principal : `Game::collectFrom` / `readCollected`, la collecte, le fil de
lecture et le budget de l'API-32, que `startDesync` emprunte aussi ; entités invisibles remplies à l'arrivée, réglages rejoués,
`ready` / `need` / `loadNow`, sons joués à l'arrivée ; un monitor, `loading` ou une scène qui s'arrête : fait tout de suite, un
avertissement) ; `Scene::background(work)` → `Background<T>` (`then`, `onError`), `Job` (`cancel`, `done`, `cancelled`),
`Loader` (`model`, `object`, `group`, `texture`, `sound`, `stopRequested` : lecture et décodage par `detail::Reader`, le lecteur
des préparations, sorti de `Game::Preparation`), `Loaded` ; `Scene::object` / `model` / `loadGroup` / `use` d'un `Loaded`
(`Game::adopt` : étapes `Game::jobSteps`, séparées de `queueSteps`) ; groupe de fils borné `detail::Background`
(`Game::setBackgroundThreads`, 2 par défaut, sur `Workers` : le moteur y est refusé) ; `then` au début d'une image suivante, dans
l'ordre des appels (`Game::deliverBackground`) ; erreur : `onError`, sinon le jeu s'arrête (exception du travail attrapée) ;
travaux annulés, ceux en cours attendus, au départ de la scène, à `detach` et au rechargement du code (`Game::dropBackground`,
`Keeper::takeVersion`) ; `--desync-delay` sur les deux formes (horloge depuis `attach`) ; `LoadStats::backgroundStarted` /
`backgroundDone` / `backgroundCancelled` / `backgroundFailed`. Exemple complet : `Collecte`, un trophée lu en arrière-plan à 10
pièces. Décisions : A122. Manques : G820 à G829. Tests : `tests/app/simple_background_tests.cpp` (`app/simple`, 1 cas sans GPU ;
`app/simple/gpu`, OpenGL et Vulkan, 8 cas : `inBackground` depuis `update`, dans `start` avec `need` / `loadNow` et dans un
monitor, `--desync-delay` et départ de la scène ; valeurs dans l'ordre des appels une image plus tard ; la voiture remplacée sans
relire le fichier, `object` / `group` / `texture` / `sound` ; `cancel`, départ de la scène, monitor ; travail en file annulé,
fils bornés ; erreurs, `onError`, exception, `--desync-delay`), un cas `API-37` de `tests/app/simple_reload_tests.cpp`
(rechargement : travaux annulés, celui en cours attendu, `reloaded()` qui redemande ; `tests/app/scene_module/`). Résultats
(Linux, GCC 13, Intel Arc, Mesa, 2026-12-05, `-j14`) : `make all-debug` sans avertissement ; tests unitaires (binaire lancé hors
du verrou, `ENGINE_TEST_NO_GPU=1`, suites GPU exclues) 696 / 696 cas (319 134 assertions) ; suites GPU `app/simple*` et
`assets/preload` (`ENGINE_TEST_REQUIRE_GPU=1`, OpenGL et Vulkan) 174 / 174 cas (35 028 assertions), aucun message de validation,
dont les 10 cas `API-37` (trois passages de suite verts) ; un premier passage pendant `make e2e-init` (machine chargée) avait vu
faillir `API-27 a heavy scene` (mesure de temps, vert seul et au passage suivant) et le cas de rechargement `API-37` (travail de
0,3 s fini avant le rechargement : il dure maintenant jusqu'à son annulation) ; `make check` vert ; `make e2e-init E2E_RELOAD_MAX=30` vert ; site :
`npm run build` (79 pages), `check-links` (7 885 liens), `check-anchors` (2 402 ancres) verts. ASan + UBSan (après `make fclean` et `make demo-fclean`, `SANITIZE=address,undefined`) sur `app/simple*` et
`assets/preload` : 174 / 174 cas (38 066 assertions), aucun message (preuve aussi pour le lot 36, après sa fusion). TSan (`SANITIZE=thread`, après `make fclean` et `make demo-fclean` ; lancé sous `setarch x86_64 -R`, sinon « unexpected
memory mapping » avec l'ASLR de ce noyau) sur les 10 cas `API-37` : 10 / 10 verts ; 50 rapports, tous dans la création du
périphérique (`GlDevice::create`, `VulkanDevice::init` : pile réutilisée après un `pthread_barrier_destroy` de Mesa, `libxcb`),
aucun dans `oro::` ni dans le code de l'arrière-plan (G829). Après la fusion de l'API-39 lot 1 (`feat/API-28-29-integration`
432c32c4, fusion 266ce871, arbre propre) : `make all-debug` sans avertissement ; tests unitaires 696 / 696 cas (319 134
assertions) ; suites GPU `app/simple*` et `assets/preload` (OpenGL et Vulkan) 182 / 182 cas (37 000 assertions), aucun message
de validation ; ASan + UBSan (après `make fclean` et `make demo-fclean`) sur les mêmes suites, lots 36 et 37 compris : 182 / 182
cas (38 669 assertions), aucun message ; TSan sur les 10 cas `API-37` : 10 / 10 verts, 51 rapports, tous dans la création du
périphérique (Mesa, `libxcb`), aucun dans `oro::` ; `make check` vert ; `make e2e-init E2E_RELOAD_MAX=30` vert ; site :
`npm run build` (79 pages), `check-links` (7 885 liens), `check-anchors` (2 410 ancres) verts. Après la fusion de l'API-39 lot 2
(`feat/API-28-29-integration` 1151412a, fusion 8309b5c0) : `make all-debug` sans avertissement ; tests unitaires 699 / 699 cas
(319 377 assertions) ; suites GPU `app/simple*` et `assets/preload` (OpenGL et Vulkan) 187 / 187 cas (37 944 assertions), aucun
message de validation ; ASan + UBSan (après `make fclean` et `make demo-fclean`) sur les 10 cas `API-37` : 10 / 10 (1 760
assertions), aucun message ; `make check` vert ; `make e2e-init E2E_RELOAD_MAX=30` vert ; site : `npm run build` (79 pages),
`check-links` (7 885 liens), `check-anchors` (2 413 ancres) verts. Démo : `make exemple-run`,
la scène « collecte », ramasser 10 pièces ; `./bin/debug/main --desync-delay 0.5..2` dans un projet `--simple` qui appelle
`inBackground`. Non vérifié : Windows et macOS (G829), clang-format (absent du poste), essai dans une vraie fenêtre.
Jalon API-39, lot 1 (branche `feat/API-39-L1-animation`, depuis `feat/API-28-29-integration`, demande de l'auteur du
2026-12-05, forme finale du même jour) : animation d'un modèle dans l'API simple. **Fait** : `Animation Scene::play(Entity,
clip, float fadeSeconds = 0)` joue **une fois** à la place de tout ce que joue le modèle, coupe nette ou fondu ; **rupture**
(G830) : `play(e, clip)` bouclait, et `play(e, clip, loop, speed)` est retiré (`play(e, c).loop().speed(s)`) ; poignée
`oro::Animation` aux réglages chaînés `loop()`, `speed(x)`, `onEnd(code)` / `onEnd(code(AnimationEnd))`, appliqués ensemble
dans l'image du `play` (`Scene::replay` refait la lecture depuis l'état gardé), en place plus tard ; `stopAnimation(e, nom,
fondu)`, `stopAnimations(e, fondu)` (pose de repos du modèle), `animation`, `animationTime`, `pauseAnimation` /
`resumeAnimation` / `animationPaused` (`src/app/simple_animation.cpp`, `simple_animation_impl.hpp`) ; `onEnd` dit par
`Game::endAnimations` (après `update` et le choix des niveaux), oublié avec la scène, au rechargement
(`dropAnimationCallbacks`) et à `detach` ; modèle en attente (`desyncStart`) : fait à l'arrivée ; niveaux de détail en phase
(fondu, pause, fin : `Scene::players`, `applyDetails`, `setLod`, G614). Moteur (`anim`) : `AnimatedModel::finished`,
`stop(seconds)`, `setSpeed`, `setLoop`, `setPaused` / `paused`, `playOptions`, `playback` / `setPlayback` (`Playback`), après
un test qui fige le lecteur existant. Appelants convertis (`.loop()`) : `tests/app/simple_tests.cpp`, `simple_active_tests.cpp`,
guide et référence du site (l'exemple complet, les modèles `orosmo init --simple` et le tutoriel n'appelaient pas `play`).
Décisions : A123 (lot 2, couches : `.layer`, `.keep`, `playOn`, `playOver`, proposé avec sa règle, non fait : G839). Manques :
G830 à G839 (G614, G251 mis à jour ; G752 est sur `feat/M15-site`). Tests : `tests/anim/animated_model_tests.cpp` (2 cas
`API-39` : lecteur figé avant le changement, nouvelles fonctions du lecteur), `tests/app/simple_animation_tests.cpp`
(`app/simple/gpu`, OpenGL et Vulkan, 8 cas : fondu entre deux clips et une fois par défaut, `onEnd` une fois au plus une image
après la fin et jamais en boucle, arrêt par nom / autre nom / `stopAnimations` / remplacement / destruction, oubli au
changement de scène, chaîne dans n'importe quel ordre et réglages plus tard, état et pause, `desyncStart`, niveaux de
détail), cas `API-31` de `simple_reload_tests.cpp` étendu (`onEnd` d'une animation oublié au rechargement), bras animé
partagé `tests/app/animated_arm.hpp`. Résultats (Linux, GCC 13.3, Intel Arc, Mesa, 2026-12-05/06, base
`feat/API-28-29-integration` 954f0629, `-j14`) : `make all-debug` sans avertissement ; tests unitaires (binaire lancé hors du
verrou, `ENGINE_TEST_NO_GPU=1`, suites GPU exclues) 695 / 695 cas (319 122 assertions) ; suites GPU `app/simple*` et `anim/*`
(`ENGINE_TEST_REQUIRE_GPU=1`, OpenGL et Vulkan) 193 / 193 cas (38 115 assertions), aucun message de validation, dont les 11 cas
`API-39` (2 700 assertions) ; ASan + UBSan (après `make fclean` et `make demo-fclean`) sur les mêmes suites : 193 / 193 cas
(38 725 assertions), aucun message ; `make check` vert ; `make e2e-init E2E_RELOAD_MAX=30` vert ; site : `npm run build` (79
pages), `check-links` (7 885 liens), `check-anchors` (2 403 ancres) verts. Démo : l'exemple du guide (« Animer un modèle » :
`play(oro, "marche").loop()`, `play(oro, "repos", 0.3f).loop()`, `play(oro, "salut", 0.2f).onEnd([this] { play(oro, "marche",
0.4f).loop(); })`) dans une scène de l'API simple ; tests : `ENGINE_TEST_REQUIRE_GPU=1 ./bin/tests/tests -tc="*API-39*"` dans
`apps/demo`. Non vérifié : Windows et macOS (G838), clang-format (absent du poste), essai dans une vraie fenêtre.

Jalon API-39, lot 2 (branche `feat/API-39-L2-couches`, depuis `feat/API-28-29-integration` 432c32c4, forme finale de
l'auteur) : couches d'animation. **Fait** : moteur (`anim`) `LayerStack` (`include/orosmo/anim/layers.hpp`,
`src/anim/layers.cpp` : couches numérotées à partir de 1 sur la pose de base, remplacement avec masque (`LayerBones::kAnimated`,
`Clip::animatedNodes`, `only` et descendants) ou additif (différence à la première image, poids), fondu par clip sans saut,
état porté par noms avec couche inerte) ; `AnimatedModel::playLayer` / `stopLayer` / `layerClip` / `layerTime` /
`layerFinished` / `layerInTransition` / `setLayerSpeed` / `setLayerLoop` / `layers` / `freeLayer` / `layerStack`,
`Playback::layers`, `stop` et `setPose` les retirent. API simple (`src/app/simple_animation.cpp`) : `playOn(e, clip, fondu)`,
`playOver(e, clip, poids, fondu)`, `Animation::layer(n)`, `keep(...)` (variadique), `bones({...})`, `animation(e, couche)` ;
`play` arrête toutes les couches sauf `.keep`, `.layer(n)` ne remplace que la couche `n`, plus petite couche libre pour
`playOn` / `playOver`, arrêt par nom sur toute couche, `stopAnimations` sur toutes, couche jouée une fois qui descend à sa fin
(`onEnd(Finished)`), plusieurs lectures par modèle (`detail::Plays::byId`), chaîne refaite avec les lectures suivantes de
l'image (`Scene::redo`), niveaux de détail à jour (`detail::stateOf`, aussi dans `applyDetails` et `setLod`). Règle 2 : test
qui fige le lecteur à un clip et l'API simple du lot 1, vert avant le changement (commit 374ccc4e). Décisions : A125 (à
confirmer) ; A123 §8 renvoie vers elle. Manques : G850 à G856 (G839 traité ; G834, G835 mis à jour). Tests :
`tests/anim/layers_tests.cpp` (`anim/layers`, 3 cas sans GPU), `tests/anim/animated_model_tests.cpp` (+2 cas : lecteur figé,
couches sur le lecteur), `tests/app/simple_animation_tests.cpp` (+5 cas `app/simple/gpu`, OpenGL et Vulkan : figé, `playOn` /
`playOver` / couche libre / arrêt par nom, `play` + `keep` / `.layer` / `Stopped` / chaîne dans les deux ordres / os inconnu,
fin d'une couche / pause / `stopAnimations`, niveaux de détail et `desyncStart`). Résultats (Linux, GCC 13.3, Intel Arc, Mesa,
2026-12-06, `-j14`) : `make all-debug` sans avertissement ; tests unitaires (binaire lancé hors du verrou, `ENGINE_TEST_NO_GPU=1`, suites GPU exclues) 698 / 698 cas (319 365 assertions) ; suites `app/simple*` et `anim/*` (`ENGINE_TEST_REQUIRE_GPU=1`, OpenGL et Vulkan) 203 / 203 cas (39 267 assertions), aucun message de validation, dont les 21 cas `API-39` ; ASan + UBSan (après `make fclean` et `make demo-fclean`) sur les mêmes suites : 203 / 203 cas (39 471 assertions), aucun message ; `make check` vert ;
`make e2e-init E2E_RELOAD_MAX=30` vert ; site : `npm run build` (79 pages), `check-links` (7 885 liens), `check-anchors`
(2 406 ancres) verts. Démo : guide « Animer un modèle », section « Plusieurs animations à la fois » (`playOn(oro, "salut",
0.2f)`, `playOver(oro, "respire", 0.5f).loop()`, `play(oro, "course", 0.2f).loop().keep("respire")`) ; tests :
`ENGINE_TEST_REQUIRE_GPU=1 ./bin/tests/tests -tc="*API-39*"` dans `apps/demo`. Non vérifié : Windows et macOS (G856),
clang-format (absent du poste), essai dans une vraie fenêtre.

Lot API-40 (branche `feat/API-40-lumieres`, depuis `feat/API-40-41-integration` 06ab3df5, décisions de l'auteur du
2026-12-06) : lumières, lueur, bloom, G810. **Fait** : lumière inactive (`app::LightComponent::enabled`, ignorée par
`SceneRenderSystem::syncLights` : ni lumière, ni vue d'ombre, ni place dans l'atlas ; réglages gardés), `Entity::setActive` et
`Group::setActive` l'acceptent (remplace A119 §8), `ObjectInfo::active` et F12 la disent inactive ; projecteur
`Scene::spotLight(position, direction, angle, couleur, force, portée)`, `setSpotAngle`, `setSpotSoftness`, `ObjectKind::SpotLight`
(« spot light »), ombre du projecteur avec les réglages du soleil ; lueur `Entity::setGlow` / `removeGlow`, `Shape::glow`
(`MeshRenderer::glow`, `AnimatedModelComponent::glow`, `renderer::Mesh::setGlow` : demi-flottants du bloc du modèle, lus par
`mesh.vert`, `mesh_textured.vert`, `mesh_pbr.vert`, ajoutés dans `mesh.frag`, à la place de l'émission dans `mesh_pbr.frag`),
émission glTF prise par défaut, clé `material.glow` des `*.object.json` (`assets::GlowDesc`, META `glow`) ; bloom
`Game::setBloom(Bloom::Auto|On|Off)` (Auto par défaut) sur `Application::setBloom(BloomMode)` / `bloomActive` (effet créé au
premier usage, `SceneRenderStats::glowing`) ; G810 : `Game::dropUnasked` libère à la fin de `desyncStart` ce que le fichier
appris a préparé et qui n'est pas demandé. Décisions : A126 (à confirmer). Manques : G860 à G869 (G790 pour les lumières et
G810 traités). Tests : `tests/app/simple_light_tests.cpp` (7 cas `app/simple/gpu`, OpenGL et Vulkan : lumière inactive et
ombre, point / projecteur / ambiante / groupe, F12, projecteur, lueur des formes, émission glTF, bloom dont « rien ne luit :
image identique à `Off` » octet pour octet), `tests/app/simple_learn_tests.cpp` (`API-40 (G810)`, première scène et scène
préparée d'avance), `tests/app/simple_active_tests.cpp` (lumière inactive, lumière d'un groupe), `tests/assets/object_desc_tests.cpp`
et `object_asset_tests.cpp` (`material.glow`). Résultats (Linux, GCC 13.3, Intel Arc, Mesa, 2026-12-06/07, `-j14`) : `make
all-debug` sans avertissement ; tests unitaires (binaire lancé hors du verrou, `ENGINE_TEST_NO_GPU=1`, suites GPU exclues)
707 / 707 cas (319 652 assertions) ; suites GPU de `make demo-test-gpu` (`ENGINE_TEST_REQUIRE_GPU=1`, OpenGL et Vulkan) :
`renderer/*` 219 / 219 cas (68 651 assertions), les autres 327 cas verts, dont trois lancés une seconde fois seuls (un blocage
de `FrameData (REN-03)` et de `API-02 random colours` sous la charge des autres agents, `PLAT-01 the framebuffer size` dans une
vraie fenêtre redimensionnée par le compositeur), aucun message de validation ; ASan + UBSan (après `make fclean` et `make
demo-fclean`) sur `app/simple*`, `app/application*`, `assets/*` : 336 / 336 cas (dont les 10 cas `API-40`), aucun message ;
`make check` vert ; `make cui-test` vert (35 + 18 cas) ; `make e2e-init E2E_RELOAD_MAX=30` vert ; site : `npm run build`
(79 pages), `check-links` (7 885 liens), `check-anchors` (2 420 ancres) verts (`check-extraits` n'existe pas sur cette
branche). Démo : guide du site « Projecteurs, lueur et bloom (API-40) » ; tests : `ENGINE_TEST_REQUIRE_GPU=1
./bin/tests/tests -tc="*API-40*"` dans `apps/demo`. Non vérifié : Windows et macOS (G868), clang-format (absent du poste),
essai dans une vraie fenêtre.
Lot API-41 (branche `feat/API-41-animation-defaut`, depuis `feat/API-40-41-integration` 06ab3df5, décisions de l'auteur du
2026-12-06) : animation par défaut, fin de clip réglable, `playWhile`. **Fait** : numéros des couches de l'API simple (0
l'animation par défaut, 1 `play`, 2 et plus `playOn` / `playOver` ; `LayerStack::freeLayer(from)`) ; `setDefaultAnimation` /
`defaultAnimation` (en boucle, mise en pause par `play`, reprise au même temps avec le fondu du `play` ou de l'arrêt,
`Scene::resumeDefault`), `stopAnimations` qui la garde, retrait par `""` ou par son nom ; `AnimationEndPose` (`HoldLastPose`
par défaut, `RestPose`) par objet, par groupe (`GroupSetting::AnimationEndPose`) et dans `*.object.json` (`defaultAnimation`,
`defaultAnimationFade`, `animationEndPose`, compilés dans le `.asset`) ; `playWhile` → `PlayRule` (`priority`, `speed`, `stop`,
`playing`), demandées dans `Game::endAnimations` après les `onEnd` (`Scene::askRules`), puis fins de la couche 1 réglées
(`Scene::settleEnded`) ; règles retirées à la destruction, à la scène quittée et au rechargement (`Plays::dropCode`).
Décisions : A127 (à confirmer) ; A123 et A125 y renvoient. Manques : G870 à G879. Tests : `tests/app/simple_animation_default_tests.cpp`
(6 cas `app/simple/gpu`, OpenGL et Vulkan), `tests/app/simple_animation_tests.cpp` (lot 2 renuméroté),
`tests/anim/layers_tests.cpp` (`freeLayer(from)`), `tests/assets/object_desc_tests.cpp` et `object_asset_tests.cpp` (+1 cas
chacun). Résultats (Linux, GCC 13.3, Intel Arc, Mesa, 2026-12-07, `-j14`) : `make all-debug` sans avertissement ; tests sans
GPU (binaire lancé hors du verrou, `ENGINE_TEST_NO_GPU=1`, suites GPU exclues) 707 / 707 cas (319 660 assertions) ; suites
GPU (`ENGINE_TEST_REQUIRE_GPU=1`) 543 / 544 cas (103 822 assertions) : seul `PLAT-01 the framebuffer size...` (vraie
fenêtre sous COSMIC, la taille donnée par le compositeur) échoue par moments, aussi avec le binaire du dépôt principal (1 fois
sur 3), vert relancé ; les 8 cas `API-41` : 8 / 8 (1 192 assertions) ; suites `app/simple*`, `anim/*`, `assets/*` : 343 / 343
(46 830 assertions) ; ASan + UBSan (arbre propre) : 1 251 / 1 251 cas (425 101 assertions), aucun signalement, `test_game_static` OK ; `make check` vert ; `make cui-test` vert ; `make e2e-init E2E_RELOAD_MAX=30` vert ; site :
`npm run build` (79 pages), `check-links` (7 885 liens), `check-anchors` (2 424 ancres) verts (`check-extraits` n'existe pas
sur cette branche). Démo : guide « Animer un modèle », sections « Animation par défaut » et « Jouer tant qu'une condition est
vraie » ; tests : `ENGINE_TEST_REQUIRE_GPU=1 ./bin/tests/tests -tc="*API-41*"` dans `apps/demo`. Non vérifié : Windows et
macOS (G879), clang-format, essai dans une vraie fenêtre, rechargement à chaud des règles (G876).

Lot 38 (branche `feat/API-38-timer-noms`, depuis `feat/API-28-29-integration` c11421a6, décisions de l'auteur du 2026-12-05 sur
A120 §5 et A121 §1) : arrêt des minuteries et noms lisibles des fichiers de préchargement. **Fait** : `after`, `repeat` et `every`
rendent un `oro::Timer` (`stop()`, `done()`, `stopped()`, `explicit operator bool` ; pas de `[[nodiscard]]`) : état du moteur
`detail::TimerState` (verrou et atomiques) tenu par l'attente (`Scene::Wait::timer`) ou le fil d'`every` par
`detail::TimerHold`, fini quand il est lâché (exécuté, scène quittée, rechargement, fil fini) ; aucun appel ne commence après
`stop()`, l'appel en cours d'`every` n'est pas attendu ; formes `repeat` / `every` qui donnent au code son `Timer` ;
`Workers::start` rejoint les fils finis (`src/app/simple.cpp`, `Game::runWaits`). Préchargement : le fichier porte le nom de
la scène (`orosmo::assets::checkSceneName`, `checkSceneNames`, `sceneNameKey`, `preloadFileStem`, `sceneOfPreloadStem`,
`utf8Path`, `utf8Name` dans `src/assets/preload_asset.cpp`) ; noms refusés et noms égaux à la casse près refusés par
`Game::run` (avant la fenêtre), `Game::attach`, `Keeper::takeVersion` (version refusée) et `buildAssets` (`orosmo-assets`) ;
anciens noms `%XX` renommés une fois par le debug (`renameLegacyFiles` dans `src/app/simple_learn.cpp`), lus en repli en
version finale (`learnedPreloadFile`), compilés sous le nouveau nom par `orosmo-assets`. Décisions : A124 (à confirmer ; A120 §5
et A121 §1 y renvoient). Manques : G840 à G845 (G801 traité ; G770, G813, G816, G819 mis à jour). Tests (12 cas `API-38`) :
`tests/assets/preload_asset_tests.cpp` (`assets/preload`, 5 cas : nom lisible, noms refusés et message, casse, anciens noms,
`buildAssets` avec casse et ancien nom ; le cas `API-36` de `buildAssets` passé aux noms lisibles),
`tests/app/simple_learn_tests.cpp` (`app/simple`, 2 cas : `run` refuse avant la fenêtre, repli d'un ancien `.preload.asset` ;
`app/simple/gpu`, 1 cas : ancien fichier renommé une fois, nom accentué écrit lisible), `tests/app/simple_timer_tests.cpp`
(`app/simple/gpu`, 3 cas : `stop()` avant l'heure, après la fin, depuis son code, au même pas, `after` refusé depuis un fil,
valeur ignorée ; `every` ; scène quittée), `tests/app/simple_reload_tests.cpp` (1 cas : `Timer` gardé dans `data<T>()` après
un rechargement ; `tests/app/scene_module/`). Résultats (Linux, GCC 13.3, Intel Arc, Mesa, 2026-12-06, `-j14`) :
`make all-debug` sans avertissement ; tests unitaires (binaire lancé hors du verrou, `ENGINE_TEST_NO_GPU=1`, suites GPU
exclues) 705 / 705 cas (319 617 assertions) ; suites `app/simple*` et `assets/preload*` (`ENGINE_TEST_REQUIRE_GPU=1`, OpenGL et
Vulkan) 198 / 198 cas (38 878 assertions), aucun message de validation ; les 12 cas `API-38` trois fois de suite verts (932
assertions) ; ASan + UBSan (après `make fclean` et `make demo-fclean`, `ENGINE_TEST_REQUIRE_GPU=1`) sur les suites `app/simple*` et
`assets/preload*` : 198 / 198 cas (39 763 assertions), aucun rapport ; TSan (`setarch x86_64 -R`) sur les 12 cas `API-38` : 12 / 12 verts (932
assertions), 21 rapports, tous dans Mesa (barrières de `libgallium` et `libvulkan_intel` à la création du périphérique) ou
`libxcb`, aucun dans `Timer`, `every` ni `Workers` ; build normal remis ensuite ; `make check` vert ; `make e2e-init E2E_RELOAD_MAX=30` vert ; site : `npm run build`
(79 pages), `check-links` (7 885 liens), `check-anchors` (2 417 ancres) verts. Démo : guide de l'API simple, « Arrêter une
attente ou une répétition » (`Timer vagues = repeat(5.0f, ...)`, `vagues.stop()`, `every(0.5f, [this](const Timer &self) {
... })`) ; tests : `ENGINE_TEST_REQUIRE_GPU=1 ./bin/tests/tests -tc="*API-38*"` dans `apps/demo`. Non vérifié : Windows et
macOS (G844), le refus d'un nom au rechargement (G843), clang-format (absent du poste), essai dans une vraie fenêtre.
Lot API-42 (branche `feat/API-42-compute`, depuis `feat/API-40-41-integration` 06ab3df5, demande de l'auteur du 2026-12-06,
forme acceptée gardée) : compute shaders dans l'API simple. **Fait** : `Scene::compute(chemin, defines)` (fichier de `assets/`,
erreur de compilation `fichier:ligne` au journal et `Compute` vide, le jeu continue ; rechargé à chaud quand `Game::build()` est
`Debug`), `gpuBuffer<T>(n)` (`write`, `read` asynchrone), `gpuImage(l, h, GpuFormat)` (`R32F`, `RG32F`, `RGBA16F`, `RGBA8`,
`R32UI`), `swap(a, b)` (ping-pong), `Compute::bind` / `set(nom, valeur)` (membres du bloc `push_constant` par réflexion :
`rhi::ShaderReflection::pushConstantMembers`) / `params(const T &)` / `run` / `runOver` ; commandes dans l'ordre des appels,
jouées sur la liste de l'image dans `Application::onRender` (avant les passes de la scène) ; `read` remis une fois au début de
l'image `F + framesInFlight + 1` (Vulkan : `readBuffer` d'un tampon `kReadback` n'attend que son dernier usage GPU) ;
`Shape::image` (texture d'une forme, suivie à travers `swap`), `heightPlane` (grille déplacée sur le GPU, normales recalculées,
éclairée : `shaders/rhi/simple_height.vert` / `.frag`), `addEffect` / `Effect::remove` (fonctionnalité de rendu `oro.effects`,
une passe de calcul par effet sur l'image de la scène) ; `computeAvailable()` et refus propre selon `Capabilities` ; tout libéré à
la sortie de la scène (sauf ce d'un `Monitor`), rappels de `read` oubliés au rechargement, poignées gardables par `OROSMO_KEEP` ;
`orosmo-assets` copie les sources GLSL pour la version finale (compilées au premier chargement, cache SPIR-V). Code :
`include/orosmo/app/simple_compute.hpp`, `src/app/simple_compute.cpp`. Décisions : A128 (à confirmer). Manques : G880 à G889.
Tests : `tests/app/simple_compute_tests.cpp` (`app/simple/gpu`, OpenGL et Vulkan, 8 cas : noyau contre le CPU et paramètres par
nom et par structure ; ordre des `run` d'une image et `read` une fois à `framesInFlight + 1` ; ping-pong ; image du GPU sur une
forme et `swap` suivi (capture) ; `heightPlane` (capture) ; `addEffect`, réglage, `remove` (capture) ; programme qui ne compile
pas (`broken.comp:3` dans l'erreur), fichier absent, rechargement à chaud, programme réparé ; l'érosion du guide, shaders lus
dans la page, comparée au CPU), `tests/rhi/shader_compiler_tests.cpp` (1 cas : membres du bloc), `tests/assets/asset_build_tests.cpp`
(1 cas : sources GLSL copiées), le cas `API-29 (a)` étendu (un `GpuBuffer` gardé au rechargement, lectures oubliées ; bibliothèque
`tests/app/scene_module/`). Résultats (Linux, GCC 13.3, Intel Arc, Mesa, 2026-12-07, `-j14`, compilation sous le verrou, tests
hors du verrou) : `make all-debug` sans avertissement ; tests unitaires (`ENGINE_TEST_NO_GPU=1`, suites GPU exclues) 707 / 707
cas (319 656 assertions), `test_game_static` OK ; suites GPU (`ENGINE_TEST_REQUIRE_GPU=1`, OpenGL et Vulkan, lancées en deux fois
car la première a atteint la limite de 50 min, machine partagée) : 359 / 359 puis 190 / 191 cas (87 556 + 29 280 assertions),
le seul échec (`G192: a reused GpuTimer…`, OpenGL, sans lien avec le lot) vert 5 fois de suite seul ; cas `API-42`, `API-29`,
`API-21` : 25 / 25 (13 701 assertions), aucun message de validation ; ASan + UBSan (après `make fclean` et `make demo-fclean`) :
tests unitaires 707 / 707 (319 656 assertions), suites `app/simple*` et `assets/*` sur GPU 314 / 314 (55 854 assertions), aucun
rapport ; `make check` vert ; `make cui-test` vert ; `make e2e-init E2E_RELOAD_MAX=30` vert (un premier essai a dépassé la limite
de rechargement, 105 s, pendant les tests GPU ; refait : 13,65 s) ; site : `npm run build` (80 pages), `check-links` (8 066 liens),
`check-anchors` (2 464 ancres) verts ; le programme du guide (`src/main.cpp` extrait par `tools/extract_doc_code.py`) compilé avec
`-Wall -Wextra -Wpedantic -Werror` (`-fsyntax-only`). Démo : guide « Calcul sur le GPU » (érosion) ; tests :
`ENGINE_TEST_REQUIRE_GPU=1 ./bin/tests/tests -tc="*API-42*"` dans `apps/demo`. Non vérifié : Windows et macOS (G887), refus sans
`Capabilities::compute` (G887), `npm run check-extraits` (absent de cette base), clang-format (absent du poste), essai dans une
vraie fenêtre.

## M8 lot L15 : démo, documentation, release (A79)

Branche `feat/M8-L15-finalisation` (depuis `dev` à `305c643`). Choix : `docs/QUESTIONS.md`, A79, « Lot L15 ». Critères de
`docs/05` M8 un par un, avec commande et résultat : `docs/releases/M8.md`, « Démo et critères ».

| Élément | Fichier et symbole | Commande | Résultat |
| --- | --- | --- | --- |
| Identifiants | `docs/02` GAME-01, GAME-02, GAME-07 (Absent → Fait, preuves du lot L5) ; `docs/GAPS.md` ECS-03, SIM-01 | comptage par script de `docs/02` | Fait 68, Partiel 45, Absent 35, Archivé 11, Hors moteur 7, Incompatible 1 (avant M8 : 53 / 44 / 51) |
| Suites GPU des tests | `Makefile` `GPU_TEST_SUITES`, `ENGINE_TEST_NO_GPU` ; `tests/support/test_support.hpp` `REQUIRE_GPU_ALLOWED` ; 21 cas en `<suite>/gpu` | `make demo-test-unit` ; `make demo-test-gpu` ; `make demo-test` | 562 / 562 sans GPU (avant la correction : un cas oublié échouait sur la garde, preuve qu'elle marche) ; 362 cas GPU ; total inchangé 924 (G381) |
| Démo M8 | projet `orosmo init` + `make e2e-init` ; `apps/demo --sim-agents` | voir `docs/releases/M8.md` | rechargement logique 1,80 s, vues 2,65 s ; empreinte `0xa3f0f4166622ae05` deux fois |
| Site et wiki | `site/src/content/docs/` : 9 pages neuves, 23 touchées (liste dans `docs/releases/M8.md`) | `npm ci && npm run build && npm run check-links && npm run check-anchors` | 76 pages, 0 lien ni ancre cassés (G383 : CI non observée) |
| Version | `mk/config.mk` `ENGINE_VERSION`, `vcpkg.json`, `tools/*/Cargo.toml`, `tools/Cargo.lock`, `tools/vscode-cui/package.json` | `make e2e-init` | `OROSMO_VERSION := 0.7.0` écrit par `orosmo init` ; ni tag ni release (G382) |
| Documentation | `docs/03` §12 et §13 (notes « réalisé en M8 »), README `scene`, `sim`, `app`, `docs/releases/M8.md`, `M8-MR.md` | relecture | — |

Vérifications (clone propre, Linux x64, g++ 13.3, Mesa, Intel Arc) : `make all-debug` 0 avertissement ; `make demo-test`
924 / 924 ; `make check` OK ; `make cui-test`, tests Python OK ; `make e2e-init` OK ; démo OpenGL et Vulkan sans message de
validation ; ASan + UBSan (après `make fclean`, `make demo-fclean`) : 924 / 924, 0 message ; TSan (`demo-test-unit`, binaire lancé par `setarch -R` à cause de G233) : 562 / 562, 0 rapport. Non vérifié : Windows, macOS (G384).

## M8 lot L14 : programme de départ et tutoriel 3D avec la façade (A79, A77)

Branche `feat/M8-L14-depart-tutoriel` (depuis `feat/M8-L8-cui-rechargement`, qui contient `dev` avec L13). Choix de
réalisation : `docs/QUESTIONS.md`, A79, « Lot L14 ». Linux x64 seulement en local (g++ 13.3, Intel Arc, Mesa).

| Élément | Fichier et symbole | Commande | Résultat |
| --- | --- | --- | --- |
| A77 Mesure | `tools/engine-sdk/template/src/`, `site/src/content/docs/demarrer/tutoriel-jeu-3d.md` | commandes de `docs/releases/M8.md` | programme de départ **403 → 59** lignes (≤ 80) ; tutoriel 3D **459 → 170** (≤ 180) |
| G365 Hôte de la vue dans la façade | `Application::setView`, `views()`, `ApplicationSettings::views`, `ViewHost::setLinkedRoot` | `make demo-test` : cas « View host (A79 L14, G365) » (forme liée), « Application::setView (A79 L14, G365) » (bibliothèque de jeu de test `test_view_v1` puis `v2`) | vue installée ; construite par la bibliothèque puis recréée après son rechargement (`rebuilds() == 1`) ; sans bibliothèque : vue liée ; sans interface : `kUnsupported` ; 0 message de validation (OpenGL, Vulkan) |
| Réglages du projet | `defaultViews()`, `defaultSettings(titre)` (`include/orosmo/app/default_game.hpp`) | cas « defaultViews and defaultSettings » | `.cui` de `<projet>/src`, `make game BUILD_TYPE=<type>` dans `<projet>` ; validation et `logs/log.log` en debug |
| Pause du tutoriel | `Application::pauseAnimations` | cas « pauseAnimations (A79 L14) » | lecteur `kSingle` figé, simulation continue ; repart après |
| Sol PBR | `Application::addMesh(constructeur, matériau)`, `createMaterial` | cas « addMesh(builder, material) » | matériau gardé, récepteur d'ombres (`kPbrShadows`) ; disposition colorée refusée |
| Cube aux faces colorées | `renderer::MeshBuilder::addBox(demi-côtés, six couleurs)` | cas « MeshBuilder::addBox with one color per face » | même géométrie, couleur par face (+X, −X, +Y, −Y, +Z, −Z) |
| Programme de départ | `tools/engine-sdk/template/src/main.cpp`, `game/game.cpp` | `make e2e-init` | vert de bout en bout : projet créé compilé (debug, release sans code de rechargement), lancé sans fenêtre (capture, puis sans bibliothèque de jeu : HUD lié) ; GAME-06 : modification → code rechargé **1,91 s** (≤ 5 s) ; `.cui` enregistré → vue recréée **2,67 s**. À la main : `--api opengl` et `--api vulkan --headless --capture` : captures identiques (0/255), cube tourné et éclairé, HUD ; Vulkan : 0 message de validation |
| Tutoriel compilé par un test | `tools/extract_doc_code.py` ; étape de `make e2e-init` | `python3 -m unittest discover -s tests/tools` ; `make e2e-init` | 3 tests Python verts ; `make e2e-init` extrait `menu_state.hpp`, `MenuView.cui`, `main.cpp` et compile le projet (`-Werror`). À la main, avec `figure.gltf` de la démo : OpenGL et Vulkan sans fenêtre, personnage animé, sol, ombre, ciel ; Vulkan : 0 message de validation ; lancement non automatisé (G370) |

Vérifications : `make all-debug` sans avertissement ; `make check` vert ; `make demo-test` **924 / 924** (1 ignoré) et `test_game_static: OK` ; `make fclean && make demo-test SANITIZE=address,undefined` : 923 / 924, **aucun signalement** ASan ni UBSan ; le seul cas rouge est le cas de fenêtre `PLAT-01` (taille du tampon d'image), instable et connu (non touché par L14), vert 2 fois sur 3 relancé seul. Non vérifié : Windows, macOS (clang `-Werror`), `clang-format` absent de la machine, boucle fenêtrée (G374).

## M8 lot L8 : interface rechargée à chaud (A79, UI-08)

Branche `feat/M8-L8-cui-rechargement` (depuis `feat/M8-L7-build-incremental`). Linux x64 seulement en local (g++ 13.3) ;
Windows et macOS par la CI (G360). Choix de réalisation : `docs/QUESTIONS.md`, A79, « L8, choix de réalisation ».

| Élément | Fichier et symbole | Commande | Résultat |
| --- | --- | --- | --- |
| UI-08 État gardé par identifiant | `include/orosmo/ui/view_state.hpp` `replaceRoot`, `captureViewState`, `restoreViewState` ; `Widget::saveRetained` / `restoreRetained` (ScrollView, TextArea, Section, Tabs) | `make demo-test` (suite `ui/view_state`) | 5 cas verts : focus et anneau, défilement, section, onglet gardés, widget ajouté ; borne à la mise en page ; refus pendant `Ui::update` |
| UI-08 Point d'entrée des vues | `tools/cui-rs/src/engine.rs` (`orosmoCuiView_<Vue>`, `cui_bindings`, `OROSMO_CUI_VIEW_LOCAL`) ; `include/orosmo/ui/view_entry.hpp` | `make cui-test` | `cargo test` 18 verts (dont `a_view_exports_its_entry_point_and_the_fingerprint_of_its_structure`) |
| UI-08 Vue rechargée depuis la bibliothèque de jeu | `include/orosmo/app/view_host.hpp` `ViewHost` ; `src/app/view_reloader.cpp` ; `GameModule::findSymbol`, `retainCode` ; `platform::runCommand` | `make demo-test` (suite `app/view_host`, bibliothèques `bin/tests/test_view_v1..v3`) | 7 cas verts : arbre recréé (un widget de plus, focus, défilement et section gardés, état lié gardé) ; structure changée : ancienne vue et son code gardés, `kVersionMismatch`, notification ; construction en échec : vue gardée, message ; forme liée |
| UI-08 Version finale liée | `ViewHost::setRoot` sans `OROSMO_CUI_RELOADABLE` ; `src/app/view_host.cpp` seul | `make demo-test` (`bin/tests/test_game_static`, contrôle `nm`) ; `make e2e-init` (version finale de `mygame`) | `test_game_static: OK (static game and linked view, no hot reload code linked)` ; ni `ViewHost::mountFromLibrary`, ni `DevReloader`, ni `runCommand` |
| UI-08 De bout en bout | gabarit (`src/main.cpp` `hudSettings`, `HudView.cui` avec `Notifications`), `apps/demo/Makefile` (`GAME_VIEW_OBJS`, `CUI_IN_GAME`), `tools/e2e/view_reload_host.cpp`, `tools/e2e_view_reload.py` | `make e2e-init` | `.cui` invalide : ancienne vue gardée (7 widgets), erreur signalée ; `.cui` enregistré -> vue recréée (8 widgets, focus gardé) en 2,57 s (limite 5 s) ; exécutable non refait. GAME-06 inchangé : 1,91 s (limite 5 s) |

Vérifications (Linux x64, g++ 13.3) : `make all-debug` sans avertissement ; `make demo-test` 912 cas verts (1 ignoré) puis
`test_game_static: OK` ; `make check` OK (règle 13 vérifiée aussi sur les bibliothèques de test qui contiennent une vue) ;
`make e2e-init` OK ; `make cui-test` vert. ASan + UBSan sur arbre propre (`make demo-test-unit SANITIZE=address,undefined`, `ASAN_OPTIONS=alloc_dealloc_mismatch=0` comme en L7) : 599 cas verts, `test_game_static` sans message. Rendu non touché (aucune capture refaite).
Site : `reference/construction` complété. Non vérifié : Windows, macOS (G360) ; `clang-format` absent de la machine.

Revue CodeRabbit de la PR #34 : les 11 remarques retenues (constantes d'une vue à `@cui-cpp` dans `cui_bindings`, version
chargée pendant une construction en échec ignorée, G367, estampille `CUI_IN_GAME`, HUD lié sans bibliothèque de jeu, tests de
`app/view_host` sans processus ni pause). Après revue : `make -j6 all-debug`, `make -j6 demo-test` (918 cas verts, 1 ignoré),
`make check`, `make cui-test`, `make -j6 e2e-init` verts ; sanitizers non relancés.

## M8 lot L7 : construction incrémentale de la bibliothèque de jeu (A79, GAME-06)

Branche `feat/M8-L7-build-incremental` (depuis `feat/M8-L5-jeu-rechargeable`). Linux x64 seulement en local (g++ 13.3) ;
Windows et macOS par la CI (G330). Mesures : `docs/BASELINE/game-reload-M8-L7.txt`.

| Élément | Fichier et symbole | Commande | Résultat |
| --- | --- | --- | --- |
| GAME-06 En-tête léger | `include/orosmo/game.hpp`, `sim/system.hpp` (`StepContext`, `ConstView`), `core/math_types.hpp` | `make check` (`tools/check_headers.py`, `LIGHT_HEADERS`) | ni `renderer`, `rhi`, `platform`, `ui`, `Simulation`, `nlohmann/json`, `glm.hpp` ; game.cpp du gabarit : 6,9-7,4 s avant, 3,9-4,0 s après |
| GAME-06 Cible du gabarit et `ccache` | `apps/demo/Makefile` (`game`, `CCACHE`) | `make e2e-init` | `make -n -W src/game/game.cpp game` : `ccache g++ … game.cpp`, ni `src/main.cpp` ni édition de liens du programme |
| GAME-06 Outil | `tools/engine-init-rs/src/main.rs` (`build --game`, `make_goals`) | `cargo test` (`tests::build_game_option`), `make e2e-init` | 34 tests verts |
| GAME-06 Reconstruire et recharger < 5 s | `tools/e2e/reload_host.cpp`, `tools/e2e_reload.py` | `make e2e-init` (`E2E_RELOAD_MAX=5`) | 2,0-2,5 s (charge ~7), 4,0 s sous charge ~20-40 ; code changé exécuté, état du composant gardé, exécutable non refait ; copie sous nom unique avant chargement : L5 (suite `app/game_module`) |

Vérifications (Linux x64, g++ 13.3, 22 threads, machine partagée) : `make all-debug` sans avertissement ; `make demo-test` vert
(806 puis 811 cas, 1 ignoré à chaque passage, puis `test_game_static: OK`) ; ASan + UBSan sur arbre propre
(`make demo-test-unit SANITIZE=address,undefined`, `ASAN_OPTIONS=alloc_dealloc_mismatch=0`) : 508 cas verts, `test_game_static`
sans message ; sans cette option, la passe s'arrête sur l'erreur connue de `libshaderc` du système (antérieure, notée en L5).
`make check` OK ; `make e2e-init` OK ; `cargo test` de l'outil 34 verts. Rendu non touché (pas de captures). Site non
reconstruit ; code non formaté par `clang-format` (absent de la machine).

## M8 lot L13 : façade d'application et rendu de scène (A79, A75.1, reste d'A75.9, A73 point 3)

Branche `feat/M8-L13-application` (depuis `dev` avec L3, L5, L10, L12a, L12b). Module `app` (`src/app/README.md`) :
`Application`, composants de rendu définis par le moteur et leur système. Décisions sous A79 « Lot L13 ». Linux x64 seulement
en local (g++ 13.3, Intel Arc, Mesa, OpenGL et Vulkan) ; Windows et macOS par la CI (G350). La démo `apps/demo` n'est pas
touchée (elle garde l'API bas niveau) ; le gabarit et le tutoriel passent à la façade en L14.

| Élément | Fichier et symbole | Commande | Résultat |
| --- | --- | --- | --- |
| A75.1 Façade d'application | `include/orosmo/app/application.hpp` (`Application::create`, `main`, `run`, `frame`, `spawn`, `addMesh`, `loadAnimatedModel`, `ApplicationSettings`, `parseArguments`) | `make demo-test` (suite `app/application-gpu`, cas « Application without a window renders the same image ») | sur OpenGL et Vulkan, l'image d'une application sans fenêtre (cube, ambiante, directionnelle, caméra en composants) est **identique** (tolérance 1/255, 0 pixel hors tolérance) à la même scène construite avec `SceneRenderer`, `LightManager`, `Mesh` et `Camera` ; 0 message de validation |
| A75.1 Repli de backend | `Application::Impl::createGraphics`, `ApplicationSettings::backendFallback`, `createDevice` | cas « Backend fallback » | Vulkan qui échoue : OpenGL (`fellBack()`, deux essais) ; `--strict-backend` : `kUnsupported` qui cite l'erreur, un essai ; pas de repli depuis OpenGL |
| A75.1 Ordre des rappels | `onUpdate`, `onUi`, `onRender`, `RenderFrame` | cas « Callbacks » | `update`, `ui`, `render` à chaque image ; jeu lié (`GameSource::fromApi`) : système et action enregistrés, 3 pas en 3 images ; pause : 0 pas ; un `onRender` qui échoue rend l'erreur |
| A75.9 (reste) Temps fourni | `FrameTime` (`dt`, `fixedStep`, `steps`, `alpha`, `simulationStep`), `maxFrameDelta`, `settings.clock` | cas « Time (A75.9) » | horloge manuelle : 0, 40 ms (2 pas), 1 s ramenée à 250 ms (8 pas, plafond) ; sans fenêtre : `dt` = un pas fixe |
| Composants de rendu | `include/orosmo/app/render_components.hpp` (`MeshRenderer`, `LightComponent`, `CameraComponent`, `AnimatedModelComponent`), `registerRenderComponents`, `ResourcePool` (`core::Handle<T>`) | suite `app/application` (sans GPU) | trivialement copiables, enregistrés par nom, sauvegardés et rechargés avec l'état de la simulation (même empreinte) ; poignée retirée jamais réutilisée |
| A73 point 3 Mode de dessin | `DrawMode`, `SceneRenderSystem::draw` | cas « Draw modes » | 3 cubes `kSingle` = 3 dessins ; `kInstanced` = 1 lot de 3, même image (tolérance 2) ; poignée périmée ignorée ; modèle animé `kSingle` (lecteur avancé) et foule `kCrowd` (2 agents, clip absent ignoré) |
| A75.2 Dispatch compute | `SceneRenderSystem::dispatch`, appelé par `Application::frame` avant `beginFrame` | cas « Draw modes » | skinning enregistré hors passe ; 0 message de validation |
| Ombres et HDR | `ApplicationSettings::shadows`, `hdr` ; casters des composants | cas « Shadows and HDR » | un caster par maillage `castShadows`, oublié quand le maillage est retiré ; lumière `kDynamic` ; caster retiré aussi quand aucune entité ne le demande (cas « Shadow casters ») |
| Revue PR #32 : arrêt et erreurs | `Application::Impl::~Impl`, `Application::frame` | cas « Destruction », « beginFrame », « present », « Capture without a window » (`tests::CountingDevice` injecte les erreurs) | rappels libérés avant le jeu et le périphérique ; erreurs de `beginFrame`/`present` propagées (kBusy toléré) ; capture au-delà de 3 images écrite ; limite avant la capture = échec |

Vérifications (Linux x64, g++ 13.3, Intel Arc, Mesa ; après fusion de `dev` avec L4 et L16) : `make all-debug` sans
avertissement ; `make check` vert ; tests **879 / 879** (1 ignoré, 372 174 assertions) et `test_game_static: OK` ; ASan +
UBSan sur les suites `app/*`, `scene/*`, `sim/*` (66 cas, 212 514 assertions, avant la fusion) sans signalement ; démo
inchangée, `--headless --capture` en Vulkan (validation : 0 message) et en OpenGL sans erreur. Non vérifié : Windows,
macOS (G350), `clang-format` absent de la machine.

Après la revue de la PR #32 et la fusion de `dev` avec L6 : `make all-debug`, `make check` verts, tests **898 / 898**
(1 ignoré, 372 554 assertions), `test_game_static: OK` (sanitizers non relancés).

## M8 lot L6 : migration d'état, gestionnaires par nom, paramètres JSON (A79, GAME-03, GAME-04, GAME-05)

Branche `feat/M8-L6-migration-parametres` (depuis `feat/M8-L5-jeu-rechargeable`, `origin/dev` fusionné). Choix de réalisation
sous A79 « L6 ». Linux x64 seulement en local (g++ 13.3) ; Windows et macOS par la CI (G310, G326).

| Élément | Fichier et symbole | Commande | Résultat |
| --- | --- | --- | --- |
| GAME-03 Migration par réflexion | `include/orosmo/scene/component_migration.hpp` (`migrateComponentValue`, `classifyMigration`), `scene::World::migrateComponent`, `app::GameContext::registerComponent` | suites `scene/migration` et `app/game_module` (bibliothèque `v1` puis `v3`) | champ ajouté au milieu : champs communs copiés, nouveau à sa valeur par défaut (`bonus == 42`), `kCopied`, ordre dense gardé, ancien identifiant refusé |
| GAME-03 Repli sauvegarde/restauration | même code ; `GameModule::lastMigrations` | mêmes suites (`v3` puis `v1`, tables `kMoverChanged`) | champ retiré ou type changé : `kRestored`, un avertissement par champ, entier relu en réel, non convertible à sa valeur par défaut |
| GAME-03 Échec de l'`init` | `GameModule::Impl::switchTo` (copie du monde avant `init`, G319) | `app/game_module` (`kMoverFails` par `GameModule::replace`) | ancienne version active, monde remis (valeurs, identifiant du type, entités), son système marche encore |
| GAME-04 Gestionnaire renommé | `GameModule::missingActions`, journal après chaque passage | `app/game_module` (« renamed handler ») | liaison `bind("game.v1")` sans effet ni plantage après v2, `missingActions() == {"game.v1"}` |
| GAME-05 Paramètres JSON | `include/orosmo/app/params_host.hpp` (`ParamsFile`, `ParamsHost<T>`, `Params<T>`), `GameContext::registerParams`, relu dans `GameModule::update` | `app/game_module` (« game parameters », « ParamsHost ») | `tuning.json` modifié : valeur lue au premier `update` après sa détection (au plus `pollInterval`, 100 ms par défaut ; 0 dans le test), sans compilation ; JSON illisible, type faux ou hors plage : dernière valeur valide gardée, `lastError` ; champ inconnu : avertissement |

## M8 lot L16 : performances décidées pour M8 (A61 G et C)

Branche `feat/M8-L16-perf-a61` (A79). Preuves sous Linux x64 (g++ 13.3, Mesa 26.1.6, Intel Arc, OpenGL et Vulkan). Aucune ligne
de `docs/02` ne change d'état (A61 n'a pas d'identifiant de checklist). Décisions : `docs/QUESTIONS.md`, A79 « Lot L16 ».

| Proposition | État | Fichier et symbole | Preuve |
| --- | --- | --- | --- |
| A61 G : images en vol réglables (1 à 3), deux par défaut | **Fait** (Windows, macOS, Metal non vérifiés : G343) | `include/orosmo/rhi/device.hpp` `DeviceDesc::framesInFlight`, `kDefaultFramesInFlight`, `kMaxFramesInFlight`, `Device::framesInFlight` ; `src/rhi/opengl/gl_device.cpp`, `src/rhi/vulkan/vk_swapchain.cpp` (`framesInFlight_`) ; `SceneRendererConfig::framesInFlight` = 0 (celle du périphérique) ; démo `--frames-in-flight` | `tests/rhi/frames_in_flight_tests.cpp` (refus de 0 et 4 ; valeur rendue ; libération après exactement N présentations ; image k finie au retour de `beginFrame` k + N ; N = 1, 2, 3, deux backends) et suite `renderer/frames-in-flight` : verts ; démo Vulkan fenêtrée et hors écran avec 1, 2, 3 images : validation 0 message. Mesure : pas de gain stable de 3 images, défaut gardé à 2 (`docs/PERF_OPENGL_VS_VULKAN.md`, section M8) |
| A61 C : graphe de passes gardé tant que plugins, cibles et tailles ne changent pas | **Fait** pour les plugins avec signature (post-traitements, GPU-driven, vues sans signature : G340) | `render_feature.hpp` `RenderFeature::passSignature`, `mixPassSignature` ; `render_graph.hpp` `RenderGraph::setImportedTexture`, `setImportedBuffer`, `compileCount` ; `scene_renderer.hpp` `GraphKey`, `setRenderGraphCaching`, `graphBuildCount`, `graphReused` ; signatures des ombres, du forward+, de l'IBL, de la couche 2D, des transparents, de la vue de debug, de `demo::FrameOverlay` ; démo `--graph-cache` | `tests/renderer/graph_cache_tests.cpp` (suite `renderer/graph-cache` : graphe construit une fois sur 6 images, sortie changée sans reconstruction et vue par la passe, taille, couleur d'effacement et plugin ajouté ou retiré : une reconstruction, signature changée ou absente, cache coupé, image en échec) et cas A61 C de `render_graph_tests.cpp` : verts ; démo : 2 à 3 reconstructions sur 600 images au lieu de 600 ; `CPU/Graph` 0,60 → 0,50 ms (scène lourde, OpenGL hors écran) |

Non-régression : 16 captures (8 configurations × OpenGL et Vulkan : HUD, ombres, widgets, post-traitements, scène mixte avec
ombres tramées, scène mixte avec post-traitements, animation, forward+) faites avec le binaire d'avant puis d'après :
les 16 `scene.png` identiques au pixel près (`tools/compare_png.py`, tolérance 0), avec 2 et avec 3 images en vol ; les `ui.png` sans HUD identiques, celles avec HUD diffèrent seulement par les temps affichés (deux exécutions du binaire d'avant diffèrent de la même façon).

Vérifications : `make all-debug` sans avertissement ; `make demo-test` (après fusion d'`origin/dev`, L3) : 830 cas, 830 verts, 1 ignoré ; `make check` vert ; démo debug Vulkan et OpenGL (`--ui full --scene mixed --shadows on`, `--frames-in-flight 1` et `3`, hors écran, et Vulkan fenêtré avec 1, 2, 3) : validation Vulkan 0 message, aucune erreur GL_KHR_debug ; ASan + UBSan (`make fclean && make demo-fclean && make demo-test SANITIZE=address,undefined TEST_ARGS='--test-suite=*frames-in-flight*,renderer/*,rhi/backend*'`) : 249 cas verts, aucun rapport. Démo : `apps/demo/bin/debug/main --frames-in-flight 3 --graph-cache on` (journal « Perf: framesInFlight=3 graphBuilds=… »). Windows et macOS non vérifiés (G343).

## M8 lot L4 : thread de simulation optionnel (A79, extension de SIM-01)

Branche `feat/M8-L4-thread-simulation` (depuis `feat/M8-L3-sauvegarde-simulation`). Module `sim` (`src/sim/README.md`) :
`simulation_thread.hpp`, `snapshot_buffer.hpp` ; `Simulation` reçoit événements et arène de pas ; `core::ManualClock` devient
lisible depuis un autre thread. Choix de réalisation sous A79 « L4 » ; limites G300 à G306. Le mode mono-thread reste le défaut.

| Élément | Fichier et symbole | Commande | Résultat |
| --- | --- | --- | --- |
| Thread dédié, même résultat qu'en mono-thread | `include/orosmo/sim/simulation_thread.hpp` (`SimulationThread::start`, `frame`, `sync`, `stop`) | `make demo-test-unit` (suite `sim/thread`) | 12 agents, 300 pas, 6 entrées (apparitions, destructions, impulsions) poussées par la file : **même empreinte et mêmes événements** qu'en mono-thread, en 1, 3 et 4 pas par image et en fréquence fixe (`ManualClock`) |
| Cadence (`Config`) | `Cadence`, `ThreadSettings`, `declareSimulationConfig`, `readSimulationConfig`, `stepForRate` | suite `sim/thread` | 20, 50 et 120 Hz pendant 2 s d'images à 60 Hz (`ManualClock`) : 40, 100 et 240 pas, nombre exact après chaque image, `alpha` = fraction du `FixedStepper` à 1e-9 ; 1, 2 et 4 pas par image : 50 N pas, au plus une image de retard ; réglages `sim.*` lus (fichier et ligne de commande), valeurs hors plage refusées |
| Instantané immuable en double tampon, interpolation | `SnapshotBuffer`, `RenderSnapshot` (`alpha`, `transformAt`, `column`, `read`), `interpolate`, `relativeMatrix` | suite `sim/thread` | dernier publié lu, inchangé jusqu'au prochain `acquire` ; état d'avant apparié par entité (nouvelle entité : état courant) ; composants listés copiés ; interpolation exacte aux bornes, rotation de 90° à mi-chemin = 45° sans perte d'échelle |
| Événements et entrées par `SpscQueue`, arène par thread | `StepContext::emit`, `Simulation::takeEvents`, `StepContext::scratch`, `SimulationThread::pushInput`, `popEvent`, `rejectedInputs` | suite `sim/thread` | file d'événements de 4 places, 400 événements : aucun perdu, dans l'ordre ; entrée d'un pas déjà joué refusée et comptée ; entrées en file rendues à la simulation par `stop` ; arène vide au début de chaque pas |
| Test concurrent simulation + lecteur (rôle du rendu), sans GPU | `tests/sim/simulation_thread_tests.cpp` (« concurrent simulation and snapshot reader ») | `setarch -R make demo-test-unit SANITIZE=thread` (après `make fclean demo-fclean`, sans affichage ni pilote Vulkan, comme le job `tsan`) | 1000 Hz (horloge réelle) puis 3 pas par image, 64 entités, au moins 400 pas : aucun instantané déchiré, aucun événement perdu, toute entrée livrée, refusée ou en attente |

Vérifications (Linux x64, g++ 13.3, Intel Xe, Mesa ; avant fusion de `origin/dev`) : `make all-debug` sans avertissement ;
`make demo-test` **798 cas verts** (1 ignoré ; 13 nouveaux, suite `sim/thread`) ; `make demo-test-unit` 505 cas ; **TSan** : 505 cas
unitaires verts, **0 signalement** ; **ASan + UBSan** (`make demo-test SANITIZE=address,undefined`, arbre propre) : 798 cas verts,
aucun message ; `make check` OK (118 en-têtes autonomes, 0 violation de couche, chemin rejoué propre). Windows MinGW et macOS : par
la CI seulement. Non formaté par `tools/format_sources.sh` (clang-format absent) : style voisin suivi à la main.

## M8 lot L5 : module de jeu rechargeable, version finale statique (A79, GAME-01, GAME-02, GAME-07)

Branche `feat/M8-L5-jeu-rechargeable` (depuis `feat/M8-L3-sauvegarde-simulation`). Nouveau module `app` (niveau `app` de
`tools/layers.json`, A79 choix 3, provisoire), archive `libapp.a` (`src/app/README.md`). Choix de réalisation sous A79 « L5 ».
Linux x64 seulement en local (g++ 13.3) ; Windows et macOS par la CI (G310, G311).

| Élément | Fichier et symbole | Commande | Résultat |
| --- | --- | --- | --- |
| GAME-01 Interface C | `include/orosmo/app/game_api.hpp` (`OrosmoGameApi`, `orosmoGameApi`, `kGameAbiVersion`, `OROSMO_GAME_EXPORT`) | suite `app/game_module` | table lue par son nom ; `abiVersion` différente refusée au chargement et au rechargement (`kVersionMismatch`, ancienne version gardée) |
| GAME-01 Chargement et rechargement | `include/orosmo/app/game_module.hpp` (`GameModule::load`, `update`, `reload`), `src/app/game_reloader.cpp` | suite `app/game_module` avec `tests/app/game_module/game.cpp` construit en v1, v2, badabi, failinit | v1 puis v2 copiée sur le fichier surveillé : rechargée à l'`update` suivant, comportement changé (+1 → +10 par pas), état du composant intact (5 → 25), `onReload` appelé ; copie de la v1 effacée ; `init` qui échoue après avoir écrit dans le monde, fichier tronqué : ancienne version active, enregistrements remis, empreinte de la simulation identique (monde et générateur remis) |
| GAME-02 État côté moteur | `include/orosmo/app/game_context.hpp` (`GameContext::registerComponent`, `addSystem`, `addAction`) | suite `app/game_module` | systèmes et actions de l'ancienne version absents après rechargement (`Simulation::systemOrder`, `ActionRegistry::contains`) ; `stop` : `shutdown`, plus aucun système ni action, données des composants gardées ; nom déjà pris par l'hôte refusé |
| GAME-02 Règle 13 sur le binaire | `tools/check_game_static.py` (`make check`, CI, après chaque édition de liens d'une bibliothèque de jeu) | `make check` | auto-test : six formes d'état refusées (global `.bss`/`.data`, `thread_local` `.tbss`/`.tdata`, `static` local et `static` d'une fonction `inline`), constantes et vtables acceptées ; bibliothèque de test v1 et v2 sans état |
| GAME-07 Version finale | `GameModule::fromApi`, `OROSMO_GAME_STATIC` ; `bin/tests/test_game_static` (`tests/app/game_module/static_main.cpp`) | `make demo-test` (lien + `nm` + exécution) | aucun symbole `platform::DynamicLibrary`, `GameModule::load(` ni `DynamicReloader` dans l'exécutable ; `test_game_static: OK` |
| Gabarit | `apps/demo/Makefile` (`GAME_MODULE_DIR`, `GAME_MODULE`, `.DEFAULT_GOAL := all`), `tools/engine-sdk/template/src/game/` (`Spin`, système `spin`), `main.cpp` (`startGame`) | `make e2e-init` | `make debug` : `bin/debug/game.so` (contrôle de la règle 13 après l'édition de liens) ; `orosmo run -- --headless` : `game: started, version 1` puis `game: stopped` ; `make release` : jeu lié, aucun symbole de rechargement (`nm`) ; à la main, programme lancé puis `src/game/game.cpp` modifié et `make debug` : `game: reloaded, version 2` (un premier essai sur le fichier à moitié écrit a échoué proprement, G315) |

Vérifications (Linux x64, g++ 13.3, Intel Xe, Mesa ; machine chargée par d'autres agents) : `make all-debug` sans avertissement ;
`make demo-test` **793 cas verts** (1 ignoré ; 8 nouveaux, suite `app/game_module`) ; après la revue de la PR #28 (fusion de `dev`) : **827 cas verts**, 9 dans `app/game_module`, 31 tests Python puis `test_game_static: OK` ;
`make demo-test-unit` 500 cas verts ; `make check` OK (119 en-têtes autonomes, 0 violation de couche, `check_game_static` OK) ;
`make e2e-init` OK ; ASan + UBSan (`make fclean && make demo-test-unit SANITIZE=address,undefined`) : suite `app/game_module` 8 / 8 et `test_game_static` sans aucun message ; le passage complet s'arrête sur une erreur **antérieure au lot** (`alloc-dealloc-mismatch` dans `libshaderc` du système, appelé par le test de foule `anim` qui crée un périphérique graphique alors qu'il est dans `demo-test-unit`), et le passage complet avec `ASAN_OPTIONS=alloc_dealloc_mismatch=0` n'a pas fini en 15 min sur la machine chargée. Pas de rendu touché (démo inchangée). Non formaté par `tools/format_sources.sh`
(clang-format absent de la machine) : style du code voisin suivi à la main.

## M8 lot L10 : outils de debug et inspecteur (A79, UI-04, UI-10)

Branche `feat/M8-L10-inspecteur-console` (depuis `feat/M8-L2-ecs`). Outils construits sur `orosmo::ui`, sans Dear ImGui (A79
choix 6) ; `ui` dépend désormais de `scene` (couche inférieure) pour l'inspecteur d'entités. Décisions : `docs/QUESTIONS.md`,
A79, « Lot L10 » ; limites G295 à G299. Démo : `apps/demo/bin/debug/main` puis F12, ou `--debug-tools [--debug-tab
console|widgets|entities|profiler]`.

| Élément | Fichier et symbole | Commande | Résultat |
| --- | --- | --- | --- |
| UI-04 Console | `include/orosmo/ui/debug_console.hpp` (`debug::Console::add`, `execute`, `pollLog`, `splitCommandLine`) ; `core::Logger::RecordsSince`, `LastSequence` | suite `ui/debug` (« console runs a registered command… », « console mirrors the engine log », « the console input runs the typed line ») ; `Logger` (« RecordsSince… ») | commande exécutée par nom avec arguments entre guillemets ; commande inconnue : `kNotFound` et ligne d'erreur ; journal recopié (avertissement, erreur) ; saisie + Entrée exécute et vide le champ |
| UI-04 Inspecteur d'entités | `include/orosmo/ui/reflect.hpp` (`reflectedPanel(ObjectLocator, span<const FieldDesc>)`), `debug_tools.hpp` (`entityPanel`, `describeEntity`) | « the runtime reflected panel edits fields… », « the entity inspector modifies a component » | entier, double, uint8 (hors plage refusé), booléen modifiés par l'interface aux bons décalages ; composant modifié dans le `World`, y compris après déplacement de son stockage ; panneau refait à la destruction |
| UI-04 Profileur | `include/orosmo/ui/frame_history.hpp` (`FrameHistory`, `FpsStats`, repris de la démo), `core::Profiler::Names`, onglet Profiler | « frame history computes the frame rate », `Profiler` (« Names lists… »), suite `apps/demo` de `tests/apps/demo_performance_tests.cpp` (inchangée ; nom de suite corrigé en M10 bis L19) | FPS moyenne / min / max identiques au calcul de la démo |
| UI-10 Inspecteur d'interface | `debug_tools.hpp` (`describeWidgetTree`, `describeWidget`, `DebugTools::widgetTree`, `highlight`) | « the widget inspector lists the tree with the layout sizes » | arbre dans l'ordre, rectangles égaux à ceux de la mise en page (bouton 120×30 en 5,5), widget masqué signalé ; survol d'une ligne = surlignage du widget |
| UI-13 Rien quand fermé | `DebugTools::update`, `draw` | « closed debug tools neither lay out nor draw » | fermés : liste de dessin vide, aucune mise en page ; F12 ouvre et ferme |

Vérifications (Linux, g++ 13.3, Intel Xe, Mesa) : `make all-debug` sans avertissement ; `make demo-test` **772 cas verts** (1
ignoré ; 10 nouveaux : 8 dans `ui/debug`, 1 `Logger`, 1 `Profiler`) ; `make check` OK (113 en-têtes autonomes, 0 violation de
couche, 0 appel d'API graphique hors zone) ; captures `--debug-tab widgets|console|entities|profiler` en OpenGL et Vulkan sans
fenêtre : code 0, « Vulkan validation: 0 error/warning » ; outils fermés : `ui.png` de `--tab controls --focus detailMedium`
identique pixel pour pixel à `docs/BASELINE/reference/ui-opengl-controls-focus-1280x720.png` ; ASan + UBSan (`make fclean`, `make demo-test-unit SANITIZE=address,undefined`) : 487 cas verts sans GPU (dont les 10 nouveaux), aucun message ; le `make demo-test` complet sous sanitizers n'a pas été relancé (lot sans code GPU).
`make demo-capture` ajoute les quatre captures des outils. `clang-format` absent de la machine : sources non reformatées.

Revue de la PR #26 (CI MinGW et CodeRabbit, après fusion de `dev`) : `Result` ignoré corrigé dans les tests (libstdc++ 15 ;
reproduit sous g++ 13.3 avec une copie de `<expected>` marquée `[[nodiscard]]`) ; `Console` non copiable, état des commandes gardé
(« a console command keeps its state… ») ; surlignage gardé lié au widget (« the pinned highlight follows its widget… ») ;
direction de caméra parallèle à `up` refusée (suite `apps/demo-debug-world`) ; plein écran des builds debug déplacé de F12 à F10
(`static_assert` dans `Game/debug_world.hpp`). `make all-debug`, `make demo-test` (**806 cas verts**, 1 ignoré) et `make check` OK.
Après fusion de `dev` (PR #25, lot L3) : faux positif `-Warray-bounds` de GCC 16 (MinGW) désactivé dans `debug_tools_tests.cpp`
(G34 ; non reproductible sous g++ 13.3, à confirmer par la CI) ; `make demo-test` **832 cas verts**, 1 ignoré, `make check` OK.

## M8 lot L3 : sauvegarde de scène et boucle à pas fixe (A79, ECS-03, SIM-01)

Branche `feat/M8-L3-sauvegarde-simulation` (depuis `feat/M8-L2-ecs`). Sauvegarde et empreinte dans `scene`
(`src/scene/README.md`), nouveau module `sim` (`src/sim/README.md`), couche 9, archive `libsim.a`. Choix de réalisation sous
A79 « L3 ». Linux x64 seulement en local (g++ 13.3) ; arm64, Windows et macOS par la CI (G280).

| Élément | Fichier et symbole | Commande | Résultat |
| --- | --- | --- | --- |
| ECS-03 Sauvegarde JSON et binaire | `include/orosmo/scene/scene_file.hpp` (`saveScene`, `loadScene`, `saveSceneBinary`, `loadSceneBinary`, `saveSceneFile`, `loadSceneFile`) ; `World::entityTable`, `resetEntities`, `componentEntities` | `make demo-test-unit` (suite `scene/file`) | aller-retour JSON et MessagePack **exact** (même empreinte, même texte, mêmes octets ; -0, infinis, dénormaux, `int64` min, `uint64` max, références `Entity`, ordre dense, ordre des enfants, indices libres, `create` suivants identiques) ; cache monde recalculé |
| ECS-03 Versions | `SceneMigrations` (format et par type), `kSceneFormatVersion` | suite `scene/file` | migration de composant v1 -> v2 ; sans migration ou version plus récente : `kVersionMismatch`, monde inchangé ; champ manquant = défaut ; champ inconnu et type non enregistré ignorés avec avertissement ; documents invalides refusés (tout ou rien) |
| Empreinte | `include/orosmo/scene/fingerprint.hpp` (`fingerprint`, `hashWorld`), `include/orosmo/core/hash.hpp` (`Fnv1a`) | suite `scene/file` | ignore remplissage et cache monde ; sensible à un ulp, au signe de zéro, à l'ordre dense ; indépendante de l'ordre d'enregistrement des types |
| SIM-01 Pas fixe, systèmes | `include/orosmo/sim/simulation.hpp` (`Simulation::advance`, `step`, `run`, `addSystem`, `systemOrder`) | suite `sim/simulation` | nombre de pas égal au temps cumulé / pas pour trois découpages d'images ; `maxStepsPerFrame` ; ordre phase, ordre, nom ; pas d'ajout pendant un pas |
| SIM-01 Entrées, rejeu | `Simulation::queueInput`, `inputLog`, `recording`, `play`, `Replay`, `replayToJson` | suite `sim/simulation` | entrées livrées à leur pas, dans l'ordre ; enregistrement rejoué (aussi via JSON) : même empreinte ; autre graine refusée |
| SIM-01 Capture et restauration | `Simulation::capture`, `restore`, `saveState`, `loadState`, `Snapshot` | suites `sim/simulation`, `demo/simulation` | 500 agents, graine 42 : capture au pas 500 puis restauration, et état JSON/MessagePack rechargé dans une nouvelle simulation : même empreinte au pas 1000 |
| SIM-01 Mode sans fenêtre de la démo | `apps/demo/src/Sim/agent_simulation.cpp` (`runSimulationMode`), options `--sim-agents`, `--seed`, `--sim-steps` | `apps/demo/bin/debug/main --sim-agents 500 --seed 42 --sim-steps 1000` | `Simulation: agents=500 seed=42 steps=1000 alive=500 fingerprint=0xa3f0f4166622ae05` en 84 ms, sans fenêtre ni GPU ; **même valeur en debug et en release**, figée par la suite `demo/simulation` (deux exécutions identiques, autre graine différente) |
| Chemin rejoué déterministe | `tools/check_deterministic_math.py` (`make check`, CI), `-ffp-contract=off` (`mk/engine.mk`, `tools/engine-sdk/engine.mk`) | `make check` ; `python3 -m unittest discover -s tests/tools` | OK ; 5 tests du contrôle (refus de `sin`, `glm::angleAxis`, `rand`, `<random>`, horloge ; commentaires ignorés) |

Vérifications (Linux x64, g++ 13.3, Intel Xe, Mesa) : `make all-debug` sans avertissement ; `make demo-test` **777 cas verts**
(1 ignoré ; 16 nouveaux : 6 `scene/file`, 6 `sim/simulation`, 4 `demo/simulation`) ; `make demo-test-unit` 492 cas verts ;
`make check` OK (114 en-têtes autonomes, 0 violation de couche, chemin rejoué propre) ; `python3 -m unittest discover -s
tests/tools` 26 tests OK. ASan + UBSan (`-fsanitize=address,undefined -fno-sanitize-recover=all`, `-O1`) **sur les sources et
tests du lot seulement** (`src/scene/`, `src/sim/`, `apps/demo/src/Sim/`, `launch_options.cpp`, suites `scene/*`, `sim/*`,
`demo/simulation`, `core/serialization`, liés aux archives release du reste du moteur) : 43 cas verts, aucun message,
empreinte figée retrouvée ; le `make demo-test SANITIZE=address,undefined` complet n'a pas été relancé (machine partagée, lot
sans code GPU). Non formaté par `tools/format_sources.sh` (clang-format absent de la machine) : style du code voisin suivi à la
main.

## M8 lot L2 : entités et transformations (A79, ECS-01, ECS-02)

Branche `feat/M8-L2-ecs` (depuis `feat/M8-L1-fondations`). Nouveau module `scene` (`src/scene/README.md`), couche 6, archive
`libscene.a`, dépend seulement de `core`. ECS maison (A79 choix 1), composants trivialement copiables (choix 2) ; choix de
réalisation sous A79 « L2 ». Linux seulement en local (g++ 13.3) ; macOS et Windows par la CI (G264).

| Élément | Fichier et symbole | Commande | Résultat |
| --- | --- | --- | --- |
| ECS-01 Entités | `include/orosmo/scene/entity.hpp` (`Entity`), `world.hpp` (`World::create`, `destroy`, `alive`) | `make demo-test` (suite `scene/world`) | une entité détruite est refusée par sa génération, même après réutilisation de l'indice, et n'atteint pas les composants de la nouvelle |
| ECS-01 Composants par nom | `component.hpp` (`ComponentDesc`, `validateComponentDesc`, `describeComponent<T>`), `World::registerComponent`, `componentId`, `componentType<T>`, `add(e, nom)` | suite `scene/world` | description copiée (survit à l'original), valeur par défaut, version ; composant inconnu refusé par nom (`kNotFound`) ; disposition différente `kAlreadyExists` ; descriptions invalides refusées ; retrait d'un type et identifiant périmé |
| ECS-01 Stockage contigu, requêtes | `component_pool.hpp` (`ComponentPool`), `World::view`, `forEach`, `forEachComponent` | suite `scene/world` | stockage contigu aligné (64 octets), dense après retraits ; vues typées et non typées concordantes ; copie profonde ; **100 000 entités parcourues** (temps dans `src/scene/README.md`) |
| Réflexion avec décalages | `include/orosmo/core/reflection.hpp` (`FieldDesc::offset`, `size`, `fields`, `kDVec3`, `kQuat`, `kDQuat`) | suite `core/reflection` | décalages et tailles égaux à `offsetof` / `sizeof`, sous-champs, type sans constructeur par défaut |
| ECS-02 Hiérarchie, transformations | `transform.hpp` (`Transform`, `composeWorld`, `relativeMatrix`), `World::setParent`, `updateTransforms` | suite `scene/hierarchy` | ordre des enfants, changement de parent, cycle refusé, destruction du sous-arbre ; propagation (rotation, échelle, ancêtre sans `Transform`) ; seules les entités sales et leurs descendants recalculées ; **précision à 10^7 m : erreur < 1 mm relative à la caméra** ; 100 000 entités en hiérarchie |

Vérifications (Linux, g++ 13.3, Intel Xe, Mesa) : `make all-debug` sans avertissement ; `make demo-test` **757 cas verts**
(1 ignoré ; 30 cas dans les suites `scene/*`, `core/reflection` et `core/serialization`, dont 18 nouveaux pour `scene` et 3 pour la
réflexion) ; `make check` OK (110 en-têtes autonomes, 0 violation de couche) ; ASan + UBSan (`-fsanitize=address,undefined
-fno-sanitize-recover=all`, debug) **sur les tests du lot seulement** (sources `src/scene/` et tests `tests/scene/`,
`tests/core/reflection_layout_tests.cpp`, `serialization_tests.cpp`, liés à `libcore.a`) : 30 cas verts, aucun message ; le
`make demo-test SANITIZE=address,undefined` complet n'a pas été relancé (machine partagée, lot sans code GPU).

Après la revue de la PR #22 (CodeRabbit) : décalages mesurés sur un objet construit (`FieldDesc::kUnknownOffset` sinon),
vues par `ComponentId`, `kBusy` pour un nouveau type pendant un parcours, garde de parcours sûre face aux exceptions, copie de
la valeur avant agrandissement du stockage, taille bornée (`ComponentDesc::kMaxSize`), textes d'aide hors de la disposition,
remontée des ancêtres mémorisée dans `updateTransforms`, valeur par défaut sans `resize` + `memcpy` (faux positif
`-Warray-bounds` de GCC 16 sous MinGW) ; 7 cas de régression. Horloges retirées des tests : mesures dans `apps/demo/benchmark`
(`scene-view`, `scene-transforms`, `make -C apps/demo ENGINE_DIR=orosmo TEST_DIR=../../tests benchmark`). Vérifications :
`make all-debug` sans avertissement, `make demo-test` **776 cas verts** (1 ignoré), `make check` OK, ASan + UBSan sur les tests
du lot (37 cas) sans message.

## M8 lot L1 : fondations (A79)

Branche `feat/M8-L1-fondations`. Aucune ligne de `docs/02` ne change d'état : ce lot prépare GAME-01, UI-08 (chargement
dynamique), SIM-01 bis (file entre threads, TSan) et ECS/SIM (couches). Linux seulement en local (g++ 13.3) ; Windows MinGW et
macOS par la CI (G230).

| Élément | Fichier et symbole | Commande | Résultat |
| --- | --- | --- | --- |
| Bibliothèque dynamique | `include/orosmo/platform/dynamic_library.hpp`, `src/platform/dynamic_library.cpp` (`DynamicLibrary::load`, `symbol`, `function<Sig>`, `unload`, copie sous un nom unique) | `make demo-test` (suite `platform/dynamic_library`) | 5 cas verts : fichier absent `kNotFound`, symbole absent `kNotFound`, appel d'une fonction, copie unique effacée au déchargement, deux versions chargées ensemble |
| Bibliothèque liée au moteur de l'hôte | `tools/engine-sdk/engine.mk` (`engine_host_ldflags`, `engine_module_ldflags`, `ENGINE_MODULE_EXT`, `engine_count_exports`), `apps/demo/Makefile` (`TEST_MODULE`), `tests/platform/test_module/test_module.cpp` | même commande ; `nm -DC bin/tests/test_module.so` | le message écrit par la bibliothèque arrive dans le `Logger` de l'hôte et la bibliothèque lit le même compte ; `Logger::AddLog` et `KeptLogCount` indéfinis (`U`) dans la bibliothèque, contrôle `nm` au lien ; **10 109** symboles exportés par l'exécutable des tests (limite PE 65 535, G231) |
| Générateur PCG32 | `include/orosmo/core/random.hpp` (`Random`) | suite `core/random` | 5 cas verts : 1 000 valeurs de la graine 42 égales à `tests/core/random_seed42_table.inc` (référence Python indépendante, début = `pcg32-demo`), `advance`, `fromState`, bornes |
| File SPSC sans verrou | `include/orosmo/core/spsc_queue.hpp` (`SpscQueue<T>`) | suite `core/spsc_queue` ; sous TSan : `setarch -R` + `-fsanitize=thread` | 3 cas verts, 1e6 éléments entre deux threads dans l'ordre ; propre sous TSan ; une version cassée (`relaxed` à la publication) y est signalée (data race) |
| Couches `scene`, `sim`, `app`, `game` | `tools/layers.json` (niveau `app` entre `sim` et `game`, A79 à confirmer), `docs/03` §1 annoté | `make check` ; `python3 -m unittest discover -s tests/tools` | OK ; 5 tests de `tests/tools/test_check_layers.py` (arbre factice : `scene -> app` et `sim -> game` refusés) |
| Job CI TSan | `.github/workflows/ci.yml` (job `tsan` : `make demo-test-unit SANITIZE=thread`, `vm.mmap_rnd_bits=28`) | actionlint 1.7.12 ; en local `make fclean && setarch -R make demo-test-unit SANITIZE=thread`, puis le binaire sans affichage ni pilote Vulkan (G233) | actionlint : 0 erreur ; **439 cas unitaires verts et propres sous TSan** ; le job lui-même s'observe au push |

Vérifications (Linux, g++ 13.3, Intel Xe, Mesa) : `make demo-test` **724 cas verts** (13 nouveaux) ; `make fclean && make demo-test
SANITIZE=address,undefined` : aucun message ASan ni UBSan, 723 cas sur 724 (le seul échec est `PLAT-01 the framebuffer size…`,
instable sous un gestionnaire de fenêtres qui redimensionne la fenêtre de test, déjà noté sous G201 ; 1 échec sur 3 en le relançant
seul) ; `make all-debug` sans avertissement ; `make check` OK.

## M8 lot L11 : API de rendu simplifiée (A75.3 à A75.7, A75.15)

Sur `feat/M8-L11-api-rendu` (A79). Preuves sous Linux x64 (g++ 13.3, Mesa, OpenGL et Vulkan). Les anciennes signatures restent (choix 10) et sont encore exercées par les tests. Tests : `tests/renderer/render_api_tests.cpp` (suites `renderer/render-api`, `renderer/mesh-builder`, sur les deux backends).

| Proposition | État | Fichier et symbole | Preuve |
| --- | --- | --- | --- |
| A75.3 définitions et programme résolu au dessin | **Fait** (récepteurs d'ombres par `mesh.frag` : G240 ; dispositions texturée et instanciée : G243) | `scene_renderer.hpp` `SceneRenderer::shaderDefines`, `revision`, `resolveProgram` ; `render_feature.hpp` `RenderFeature::shaderDefines` ; `ForwardPlusLighting::shaderDefines` | cas « SceneRenderer::shaderDefines and revision », « drawMesh(mesh) (A75.3, A75.6) » (recompilé pour un AOV ajouté, mêmes pixels que l'ancien chemin) : verts |
| A75.4 `RenderContext` | **Fait** | `render_context.hpp` `RenderContext` ; surcharges `create(const RenderContext &…)` de 17 fabriques, `enableForwardPlus` et `enableGpuDriven` | cas « RenderContext (A75.4) » : contexte possédant et contexte qui référence, ancienne signature : verts |
| A75.5 matériau porté par le maillage, `MeshBuilder` | **Fait** | `mesh.hpp` `Mesh::setMaterial`, `material` ; `mesh_builder.hpp` `MeshBuilder` (`computeTangents`, `addBox`, `addPlane`) | cas « MeshBuilder (A75.5) » et « Mesh::setMaterial » (matériau gardé vivant, groupe suivi, mêmes pixels que l'ancien chemin) : verts |
| A75.6 `drawMesh(Mesh &)`, `setWireframe` | **Fait** | `SceneRenderer::drawMesh(Mesh &)`, `setWireframe` | cas « setWireframe (A75.6) » : verts ; démo migrée (`apps/demo/src/Scene/demo_scene.cpp`) |
| A75.7 `endFrame(backbuffer)` | **Partiel** (passe « upscale » non renommée : G241) | `SceneRenderer::endFrame(rhi::TextureHandle)` | cas « endFrame(texture) (A75.7) » : mêmes pixels, sortie étirée, texture inconnue refusée : verts ; démo migrée (`Game::render`) |
| A75.15 `kBack` pour le contenu glTF | **Fait** pour les matériaux (défaut global gardé : G242) | `Mesh::setMaterial` ; `assets::RenderModel` (depuis M6) | cas « Mesh::setMaterial » : `kBack`, `kNone` en double face |

Non-régression : 24 captures (12 configurations × OpenGL et Vulkan : HUD, ombres, forward+, forward+ et ombres, widgets, scène mixte, ombre tramée, animation, TAA, debug normales, fil de fer, 200 instances) faites avant puis après : les 24 `scene.png` identiques au pixel près (`tools/compare_png.py --tolerance 0`), `ui.png` identiques sauf le texte des mesures en direct du HUD (FPS, ms) ; couches de validation Vulkan : 0 message sur chaque exécution.

Vérifications : `make all-debug` sans avertissement ; `make demo-test` : 718 cas, 718 verts (7 nouveaux), 1 ignoré ; ASan + UBSan sur les suites `renderer/*` et `assets/*` (`make demo-test SANITIZE=address,undefined TEST_ARGS='--test-suite=renderer/*,assets/*'`) : 260 cas verts, aucun rapport ; `make check` : OK ; `make demo-capture` : OK (références comparées) ; `make demo-vulkan-check` : OK, validation Vulkan silencieuse. Non vérifié : Windows et macOS (compilés par la CI au push).

## M8 lot L12a : API des contenus (A75.2, A75.11)

Sur `feat/M8-L12a-api-contenus` (A79), fondé sur L11. Preuves sous Linux x64 (g++ 13.3, Mesa, OpenGL et Vulkan). Anciennes API gardées (`SkinnedModel`, `CrowdRenderer::create(…, render)`, `setAgents(worlds, poses)`). Tests : `tests/anim/animated_model_tests.cpp` (suite `anim/animated-model`, sur les deux backends) et `tests/apps/demo_anim_scene_tests.cpp`.

| Proposition | État | Fichier et symbole | Preuve |
| --- | --- | --- | --- |
| A75.2 `assets::ModelLoader` | **Fait** | `model_loader.hpp` `ModelLoader::create`, `load`, `createRenderModel`, `reloadChanged` | cas « ModelLoader: a missing file is an error naming it… » : vert |
| A75.2 `anim::AnimatedModel` (modèle animé en 5 lignes) | **Fait** (événements de clip : G251) | `animated_model.hpp` `AnimatedModel::create`, `play`, `crossFade`, `update`, `setPose`, `dispatch`, `draw`, `rebuild`, `reloadChanged` | cas « an animated glTF model is loaded and played in five lines » et « play and crossFade give the same poses as a StateMachine » (égalité exacte) : verts |
| A75.2 repli CPU (`skinVertices`) | **Fait** (maillage partagé par plusieurs nœuds : G250) | `AnimatedModel` (`SkinningPath::kCpu`, `forceCpuSkinning`) | cas « the CPU fallback deforms the vertices like the compute skinning, to 1e-4 » (au milieu d'un fondu, sommets relus sur le GPU) : vert sur OpenGL et Vulkan |
| A75.11 foule depuis un modèle | **Fait** | `crowd.hpp` `CrowdRenderer::create(context, animatedModel)`, `setAgents(worlds, clips, times)` | cas « a crowd created from an animated model… draws like a hand-built crowd » (images identiques) : vert |
| Démo `--scene anim` migrée | **Fait** | `apps/demo/src/Scene/anim_scene.cpp` `AnimScene::init`, `update`, `updateCrowd`, `reloadChanged` | suite `apps/demo-anim` : verte ; captures avant/après (ci-dessous) |

Non-régression : `--scene anim` capturée avant (anciens `anim_scene.*` de `dcbadf8` sur le même moteur) puis après, OpenGL et Vulkan, à 30 images et à 240 images (4 s : le fondu de 3 s vers « wave » est passé) : les 4 `scene.png` identiques au pixel près (`tools/compare_png.py --tolerance 0`) ; couches de validation Vulkan : 0 message.

Vérifications : `make all-debug` sans avertissement ; `make demo-test` : 726 cas verts avant la fusion de `origin/dev`, 736 cas verts (1 ignoré) après ; ASan + UBSan sur les suites `anim/*`, `assets/*` et `apps/demo-anim` : 83 cas verts, aucun rapport ; `make check` : OK. Non vérifié : Windows et macOS (compilés par la CI au push) ; `clang-format` absent de la machine (formatage non appliqué).

## M8 lot L0 : `--shadow-quality` de la démo

Option de la démo, sans changement du moteur (`docs/05` M8, A79). `apps/demo/src/launch_options.hpp` : `ShadowQuality`, `parseShadowQuality`, `shadowSettingsForQuality` (préréglages `low`, `medium`, `high` = `ShadowSettings{}`), `shadowQualityLabel` ; `Game::setShadowSettings` passe les réglages à `ShadowFeature::create` ; le panneau de performances affiche « shadows on <qualité> ». Tests : `tests/demo/launch_options_tests.cpp` (lecture, défaut `high`, valeur invalide refusée, préréglages, `high` égal à `ShadowSettings{}`). Démo : `apps/demo/bin/debug/main --shadows on --shadow-quality low`.

## M8 lot L12b : petites fabriques et plateforme (A75.10, A75.12, A75.16, part `platform` d'A75.8)

Sur `feat/M8-L12b-fabriques-platform` (A79). Preuves sous Linux x64 (g++ 13.3, Mesa, OpenGL et Vulkan). Tests : `tests/renderer/light_camera_api_tests.cpp` (sans GPU), cas « A75.10 descriptor light factories give the same image… » de `tests/renderer/forward_plus_tests.cpp` (deux backends), cas A75.8 et A75.16 de `tests/platform/window_input_tests.cpp`.

| Proposition | État | Fichier et symbole | Preuve |
| --- | --- | --- | --- |
| A75.10 une convention de direction, portée, degrés | **Fait** (limites : G272) | `light.hpp` `DirectionalLightDesc`, `PointLightDesc`, `SpotLightDesc`, `directionalLight(desc)`, `pointLight(desc)`, `spotLight(desc)`, `lightDirection` ; anciennes fabriques gardées | cas « A75.10 directionalLight(desc) / spotLight(desc) / pointLight(desc) » (portée = `lightRange`) et « same image as the old ones » (tolérance 0, OpenGL et Vulkan) : verts |
| A75.12 `setForward`, `lookAt` | **Fait** (verticale : G273) | `camera.hpp` `Camera::setForward`, `lookAt`, `forward` | cas « A75.12 setForward… », « A75.12 lookAt… » (cible au centre de l'écran, même vue que `glm::lookAt`) : verts |
| A75.16 `pollEvents` séparé de `newFrame` | **Fait** | `window.hpp` `Window::pollEvents`, `newFrame` (documenté ; faux sans fenêtre au lieu d'un pointeur nul) ; gabarit : `break` au lieu de `continue` | cas « A75.16 pollEvents… » et « a window that was never created behaves safely » : verts |
| A75.8 (part `platform`) `init` → `Result<>`, `Window::input()` | **Fait** pour `init` et `input` (changement incompatible : G270 ; reste : G271) | `Window::init` (kInvalidArgument, kAlreadyExists, kUnsupported ; `glfwInit` en échec ne quitte plus), `Window::input` | cas « A75.8 Window::init returns a Result… », « a second init… », « Window::input() is the InputManager of getInstance » : verts |

## SDK (v0.6.2)

Distribution du SDK, décision A76 (`docs/QUESTIONS.md`), contrat `docs/03` §16. Aucun code C++ du moteur touché ; aucune ligne de `docs/02` ne change d'état (BLD-01, BLD-02 : Partiel, Windows et macOS non vérifiés). Preuves sous Linux x64 (Ubuntu 24.04, g++ 13.3), branche `docs/SDK` fondée sur `feat/SDK-integ` (`788c332`) :

| Élément | Fichier et symbole | Commande | Résultat |
| --- | --- | --- | --- |
| Moteurs dans `OROSMO_HOME` | `tools/engine-init-rs/src/home.rs` (`home_from`, `normalize_version`, `remove_version`), `install.rs` (installation atomique, chemins refusés), `main.rs` (`install_version`, `check_download`) | `cargo test --manifest-path tools/Cargo.toml -p orosmo` | 14 tests verts |
| `build --json` | `tools/engine-init-rs/src/makerun.rs` (`Progress::feed`, `diagnostic_json`, `done_json`) | même commande ; puis `orosmo build --json -C <projet>` | test `json_events` vert ; build réel : code 0, dernière ligne `done` avec `failed: []` |
| `doctor` sans vcpkg, `--fix` | `tools/engine-init-rs/src/doctor.rs` (`check_project_layout`, `fix_command`) | même commande ; `orosmo doctor <projet>` | tests verts ; 13 ok, 0 erreur avec `OROSMO_HOME` isolé |
| Paquet avec `deps/`, lecture seule, sans vcpkg | `tools/package-deps.sh`, `tools/engine-sdk/engine.mk` (`ENGINE_DEPS_DIR`, `ENGINE_GEN_DIR`), `Makefile` (`e2e-init`) | `make -j8 e2e-init` | vert jusqu'à `orosmo doctor` ; **rouge à cette étape** (G220 : `OROSMO_HOME` non transmis) ; `compile-commands` et CMake relancés à la main : verts |
| Projet sans moteur copié | `apps/demo/Makefile` (résolution de `ENGINE_DIR`), `apps/demo/config.mk` (`OROSMO_VERSION`) | `orosmo run -C <projet> -- --api opengl --headless --capture <dir>` | code 0, `scene.png` et `ui.png` |
| Contrôles | — | `make check` ; `cd site && npm run build && npm run check-links && npm run check-anchors` | OK ; 65 pages, 5524 liens, 1729 ancres, 0 cassé |

Après la revue de la PR #15 (`fix/SDK-review1`, 2026-11-26) : `make e2e-init` vert de bout en bout (G220 corrigé, `doctor` 13 ok, 2e build sur moteur en lecture seule) ; `orosmo migrate` essayé à la main sur deux projets `--vendor` (build cassé : migration annulée, fichiers et `orosmo/` restaurés ; build sain : `orosmo.old/` supprimé) ; `cargo test` 28 verts. Les lignes du tableau ci-dessus datent de `788c332` (2026-11-25).

Non prouvé : Windows et macOS (G215, G216 ; `install.ps1` jamais exécuté), installeurs et `orosmo install` depuis GitHub (après publication), `update` de bout en bout, chemins avec espaces (G214, atténué), redirections hors curl (G221). Limites : G214 à G220.

## Identifiants de `docs/02` touchés par M8 lot L9 (UI-09)

> **Note de M10 bis L19** : les sections « Identifiants de `docs/02` touchés par … » ci-dessous sont l'historique de chaque
> jalon, laissé tel qu'il a été écrit. Plusieurs preuves y citent des fichiers renommés ou supprimés depuis
> (`include/Utilities/Logger.h`, `tests/suites/logger_tests.cpp`, `tests/rhi/opengl_device_tests.cpp` pour les cas déplacés
> dans `rhi_device_tests.cpp`, `tests/renderer/parity_tests.cpp`, `scene-opengl-seed1-1280x720.png`, `make core-demo`,
> `make gallery-capture`, `GraphicsLaunchOptions`, les anciens noms `PascalCase` de `platform`). Les preuves actuelles sont
> dans `docs/02` (corrigées en L19) ; la liste est dans « M10 bis lot L19 ».

Preuves sous Linux x64 (g++ 13.3, Mesa 26.1.6, Intel Arc), branche `feat/M8-L9-ui-focus`. Windows et macOS non vérifiés (CI).
Décisions sur les ambiguïtés : `docs/QUESTIONS.md`, A79, « Lot L9 ».

| ID | Avant | Après | Preuve |
| --- | --- | --- | --- |
| UI-09 | Absent | **Fait** | Ordre de tabulation : `include/orosmo/ui/widget.hpp` `Widget::setTabIndex`, `setFocusable`, `canTakeFocus` ; `src/ui/ui.cpp` `Ui::focusNext` (positif croissant, puis 0 dans l'ordre de l'arbre, négatif exclu). Flèches : `Ui::moveFocus` (voisin le plus proche, sans boucler), `Widget::usesArrowKey` (curseur, champ de texte, liste, menus gardent leurs flèches). Manette : `include/orosmo/ui/gamepad_navigation.hpp` `GamepadNavigator` → `InputFrame::navigation`. Focus visible : style de thème `focusRing` (`res/themes/base.json`, jetons `color.focus`, `border.focus`, `focus.ringGap`), `Ui::drawFocusRing`, `Ui::focusVisible` (clavier ou manette, pas la souris). Langage : `.tabIndex(n)`, `.focusable(false)`, moins unaire (`tools/cui-rs/src/engine.rs`, `parser.rs`). Tests : `tests/ui/navigation_tests.cpp` (6 cas : ordre de tabulation, grille 3 x 3 aux flèches, flèches gardées par un curseur, manette simulée avec branchement, répétition, A / B / LB / RB, liste déroulante fermée par B, anneau de focus du thème), `tests/ui/cui_widgets_tests.cpp` (`tabIndex` et `focusable` compilés depuis `tests/ui/cui/test_widgets.cui`), `tools/cui-rs/src/tests.rs` `ui09_tab_index_and_focusable_describe_the_keyboard_order`. Démo : `apps/demo/bin/debug/main --api opengl --headless --ui full --tab controls --focus detailMedium --capture <dir>` ; `make demo-capture` compare à `docs/BASELINE/reference/ui-opengl-controls-focus-1280x720.png`. Résultats : `make demo-test` 717 / 717 (1 ignoré) ; `make demo-test-unit SANITIZE=address,undefined` (après `make fclean demo-fclean`) 432 / 432 sans signalement ; `make cui-test` vert (17 tests `cargo` de `cui`, 18 cas d'erreur) ; `make check` vert ; captures sans `--focus` identiques avant / après (0 pixel, onglets `controls`, `widgets`, `windows`, liste ouverte) ; capture avec focus identique OpenGL / Vulkan (0 pixel), validation Vulkan 0 message. Reste : G222 (défilement vers le widget focalisé) |
| PLAT-03 | Absent | Partiel | `include/orosmo/platform/gamepad.hpp` `Gamepads` (`poll` par GLFW, `simulate`, `events`, `first`), `GamepadState`, `GamepadButton`, `GamepadAxis` ; tests par `Gamepads::simulate` dans `tests/ui/navigation_tests.cpp` ; démo : manette branchée sur l'interface complète (`apps/demo/src/Game/Game.cpp`). **Manque** : vibrations, remappage, joysticks sans disposition connue, aucune manette réelle essayée (G223) |

Totaux de `docs/02` : Fait +1 (UI-09), Partiel +1 (PLAT-03), Absent −2.

## Identifiants de `docs/02` touchés par M14

Preuves sous Linux (Node 24.20.0, npm 11.19.0, Docker 29.1.3), sur `feat/M14-site` puis depuis un clone propre (`docs/releases/M14.md`).
Aucun code C++ touché (`make check` vert). Hébergement : A74 (proposé, appliqué par défaut, à confirmer).

| ID | Avant | Après | Preuve |
| --- | --- | --- | --- |
| WEB-01 | Absent | **Fait** | `site/` (Astro 7.4.13, Starlight 0.43.1, versions exactes, `package-lock.json`) : « Utiliser le moteur » (`site/src/content/docs/utiliser/` : installation, `orosmo init`/`doctor`/`update`, Make et CMake, `.cui`, thèmes, exemples) et « Architecture interne » (`architecture/` : couches, RHI, renderer, ui, compilateur `cui`, shaders), chaque page citant ses sources ; `(cd site && npm ci && npm run build && npm run check-links && npm run check-anchors)` : première livraison 16 pages, 470 liens, 0 cassé ; **après la refonte** (`docs/releases/M14-MR.md`) : 64 pages, 5375 liens internes, 1659 ancres, 0 cassé ; mise à jour par jalon : `docs/DEPLOIEMENT_SITE.md` ; CI GitHub non observée (G203) |
| WEB-02 | Absent | Partiel | `index.mdx` (vision de `docs/01`, captures de référence, fonctions **Fait** seulement, M6 « en préparation », liens releases et wiki), `histoire.md` (texte de transparence de WEB-02, lié depuis l'accueil, la barre latérale et le pied de page `src/components/Footer.astro`), `etat.md` ; **manque** : publication (G203, G204) ; le contenu de M6 est couvert par la refonte (à relire à chaque jalon, G206) |
| WEB-03 | Absent | Partiel | `site/Dockerfile` (node 24.20.0 alpine → nginx 1.30.4 alpine, `HEALTHCHECK`), `site/nginx.conf` ; `docker build -t orosmo-site:test site/` puis `docker run -p 8089:80` : accueil 200, `/architecture/rhi/` 200, `/histoire/` 200, page absente 404, santé `healthy`, image 104 Mo ; registre GHCR (A74) ; **manque** : première publication (G203) |
| WEB-04 | Absent | Partiel | `.github/workflows/site.yml` : PR sur `site/**` → build, liens et image sans publication ; tag `v*` (refusé hors de `main`) ou lancement manuel → publication `ghcr.io/<propriétaire>/orosmo-site` (`GITHUB_TOKEN`, `packages: write`) ; actionlint 1.7.7 : 0 erreur ; procédure : `docs/DEPLOIEMENT_SITE.md` ; **manque** : jamais exécuté sur GitHub, déploiement serveur manuel (G203, G204) |
| WEB-05 | Absent | Absent | optionnel, non retenu pour l'instant (A74 point 4, G205) |

Totaux de `docs/02` (167 lignes), M6 et M14 intégrés dans `dev` : **Fait 53, Partiel 44, Absent 51, Archivé 11, Hors moteur 7, Incompatible 1.** Variation due à M14 (depuis les totaux de M6 : Fait 52, Partiel 41, Absent 55) : Fait +1 (WEB-01), Partiel +3 (WEB-02 à WEB-04), Absent −4. Somme : 53 + 44 + 51 + 11 + 7 + 1 = 167.

## Identifiants de `docs/02` touchés par M6

Preuves sous Linux (g++ 13.3, Mesa 26.1.6, Intel Arc), mesurées sur un clone propre de `chore/M6-release` (`b54f89d`, `docs/releases/M6.md`). Windows, macOS et arm64 : non vérifiés pour le code de M6. Chaque « Partiel » écrit son manque dans la cellule de `docs/02`. **Résultat des tests de chaque ligne « Fait »** : les fichiers de test cités (`tests/assets/`, `tests/anim/`, `tests/renderer/ibl_tests.cpp`) font partie de `make demo-test` (679 cas, 678 verts, 1 rouge connu instable (fenêtre), 1 ignoré, 0 échec).

| ID | Avant | Après | Preuve |
| --- | --- | --- | --- |
| ASSET-01 | Absent | **Fait** | `include/orosmo/assets/model.hpp` `Model`, `loadGltf`, `parseGltf`, `saveGltf` (cgltf, A70) ; `tests/assets/gltf_tests.cpp` : aller-retour `.glb` et `.gltf` + `.bin` champ par champ, `.gltf` écrit à la main (data URI, bande de triangles, matrice de nœud), erreurs `kIo`, `kParse`, `kUnsupported` ; limites : `src/assets/README.md`, `docs/FORMATS.md` |
| ASSET-02 | Partiel | **Fait** | `image_loader.hpp` `TextureRole` → `textureFormatFor`, `texture_cache.hpp` `TextureCache` ; `tests/assets/texture_loading_tests.cpp` sur OpenGL et Vulkan (mip sRGB 188 contre 128 en linéaire) ; limite : 8 bits par canal |
| ASSET-03 | Absent | **Fait** | `ktx2.hpp` `decodeKtx2`, `encodeKtx2` ; `rhi::Format::kBC7*`, `kASTC4x4*` ; `tests/assets/ktx2_tests.cpp` sur OpenGL et Vulkan ; replis ASTC et RGBA8 vérifiés sur CPU seulement (G200) |
| ASSET-04 | Absent | **Fait** | `bake.hpp` `bakePrimitive`, `writeBakedMesh`, `readBakedMesh` ; `tests/assets/bake_tests.cpp` (ACMR non dégradé, LOD1 ≤ 60 %, déterminisme octet pour octet, fichiers corrompus refusés) ; **manque** assumé : pas d'exécutable de cuisson (G200) |
| ASSET-05 | Absent | Partiel | `TextureCache::reloadChanged` ; `ktx2_tests.cpp` (PNG et KTX2, en place, taille changée, fichier corrompu) ; **manque** : modèles glTF non rechargés (G200) |
| REN-10 | Absent | **Fait** | `renderer/material.hpp` `PbrMaterial`, `shaders/rhi/mesh_pbr.vert` et `mesh_pbr.frag`, `assets/render_model.hpp` `blendModeForAlpha` ; `tests/assets/pbr_tests.cpp` sur OpenGL et Vulkan ; G195 |
| REN-11 | Absent | Partiel | variantes par combinaison de cartes (`PbrShaderCache`), instances (`PbrMaterial::instantiate`) ; `pbr_tests.cpp` ; **manque** : spécialisation de constantes (A71, G196) |
| REN-13 | Absent | **Fait** | `renderer/ibl.hpp` `projectEquirect`, `computeBrdfLut`, `ProbeSet`, `IblFeature`, `shaders/rhi/ibl_prefilter.comp` ; `tests/renderer/ibl_tests.cpp` sur OpenGL et Vulkan ; G197 |
| ANIM-01 | Absent | **Fait** | `anim/skinning.hpp` `SkinnedModel`, `shaders/rhi/skin.comp` ; `tests/anim/skinning_tests.cpp` sur OpenGL et Vulkan (compute = référence CPU) ; G198 |
| ANIM-02 | Absent | **Fait** | `anim/clip.hpp`, `pose.hpp`, `state_machine.hpp` ; `tests/anim/anim_tests.cpp` ; G198 |
| ANIM-03 | Absent | **Fait** | `anim/curves.hpp` `Curve<T>`, `PropertyAnimation` ; `anim_tests.cpp` (caméra, lumière, paramètre de matériau) |
| ANIM-04 | Absent | **Fait** | `anim/crowd.hpp` `CrowdRenderer`, `shaders/rhi/mesh_pbr_crowd.vert` ; `tests/anim/crowd_tests.cpp` sur OpenGL et Vulkan (1000 agents = 1 draw call) ; mesure : `docs/PERF_OPENGL_VS_VULKAN.md` ; G199 |

Totaux de `docs/02` (167 lignes comptées par script sur le tableau) : **Fait 52, Partiel 41, Absent 55, Archivé 11, Hors moteur 7, Incompatible 1.** Avant M6 (`dev`) : Fait 42, Partiel 40, Absent 66, Archivé 11, Hors moteur 7, Incompatible 1. Variation : Fait +10 (9 d'Absent, 1 de Partiel : ASSET-02), Partiel +1 (+2 venus d'Absent : REN-11 et ASSET-05, −1 passé à Fait : ASSET-02), Absent −11 (9 vers Fait, 2 vers Partiel). Somme : 52 + 41 + 55 + 11 + 7 + 1 = 167.

## Identifiants de `docs/02` touchés par M5

Preuves sous Linux (g++ 13.3, Mesa, Intel Arc ; la CI exécute aussi sous llvmpipe + xvfb), mesurées sur `milestone/M5` (`docs/releases/M5.md`). Windows, macOS et arm64 : non vérifiés pour le code de M5 (G164). Chaque « Partiel » écrit son manque dans la cellule de `docs/02`. **Résultat des tests de chaque ligne « Fait »** : les fichiers de test cités font partie de `make demo-test` (dernier passage complet sur `dev` : voir la ligne M5 du tableau des jalons, tous les cas verts, 0 échec) ; les suites GPU passent aussi en Vulkan et sur rasteriseurs logiciels (CI).

| ID | Avant | Après | Preuve |
| --- | --- | --- | --- |
| REN-01 | Absent | **Fait** | `render_graph.hpp` `RenderGraph`, `render_feature.hpp` `RenderFeature` ; `tests/renderer/render_graph_tests.cpp` (ordre déduit des accès, passe inutile écartée, cycle refusé, transitoires réutilisés, `read` / `readFinal`, durée GPU par passe) ; limites G151, G152 |
| REN-03 | Partiel | **Fait** | `frame_data.hpp` `FrameData` : 640 octets, 19 `offsetof` figés par `static_assert` ; `shaders/rhi/frame_data.glsl` ; test « FrameData (REN-03): the C++ block and frame_data.glsl share one std140 layout, read by a shader through the graph » |
| REN-04 | Absent | **Fait** | `forward_plus.hpp` `ForwardPlusLighting`, `shaders/rhi/light_clusters.comp`, `SceneRenderer::setDepthPrepass` ; `tests/renderer/forward_plus_tests.cpp` (1000 lumières : même image que le forward, budgets appliqués) ; un pixel d'écart sur la démo (G161) ; limites G153 |
| REN-05 | Partiel | Partiel | ponctuelles et projecteurs rendus (`lights.glsl`, `mesh.frag`) ; **manque** : lumières de surface, projecteur testé comme une sphère dans les clusters (G166) |
| REN-06 | Absent | **Fait** | `shadows.hpp` `resolveShadowBehavior`, `ShadowFeature` ; `tests/renderer/shadow_tests.cpp` (toutes les combinaisons mobilité × mode, violations refusées) |
| REN-07 | Absent | **Fait** | `ShadowFeature` (cascades, PCF `shadow_receiver.glsl`, translation au texel) ; `shadow_tests.cpp` (`cascadeSplits`, `fitCascade`, image identique en rendu relatif à la caméra) ; démo `--shadows on` |
| REN-08 | Absent | Partiel | atlas, budget, priorité, cache (0 redessin quand rien ne bouge), projecteurs, fondu à distance ; **manque** : ombres de contact, fondu entre cascades, cache d'une cascade redessiné dès que la caméra bouge d'un texel (G156) |
| REN-17 | Absent | **Fait** | `setSceneColorFormat` (RGBA16F), `tonemap.hpp`, `TonemapFeature` ; `tests/renderer/post_effects_tests.cpp` (`post/math` sans GPU, `renderer/post` sur chaque backend) ; G158 |
| REN-18 | Absent | **Fait** | `post_effects.hpp` : `BloomFeature`, `AutoExposureFeature` (histogramme en compute), `ColorGradingFeature`, `VignetteFeature` ; `post_effects_tests.cpp` ; démo `--post full` |
| REN-19 | Partiel | Partiel | FXAA, TAA, SMAA 1x analytique (`antialiasing.hpp`) ; **manque** : SMAA sans diagonales ni coins arrondis ni seuil prédiqué, MSAA absent, résolution dynamique sans contrôleur (G159) |
| REN-21 | Partiel | Partiel | AOV à la demande (`aov.hpp`, `declareAov`, `requiredAovs`) ; **manque** : objets instanciés et GPU sans AOV, valeurs provisoires jusqu'à REN-09, règle MSAA non exercée (G169) |
| REN-22 | Absent | Partiel | `shaders/include/orosmo/` (7 fichiers), `shader_toolbox_tests.cpp` ; **manque** : l'atmosphère du critère (module REN-24 : A39, A56, G168) |
| REN-28 | Partiel | **Fait** | `instance_batch.hpp`, `instance_renderer.hpp`, `object_set.hpp` ; `tests/renderer/instancing_tests.cpp` ; démo : 10 000 instances en 2 draw calls |
| REN-29 | Absent | **Fait** | `gpu_driven.hpp` `GpuDrivenFeature`, `gpu_scene.hpp`, `gpu_cull.comp`, `hiz_build.comp` ; `tests/renderer/gpu_driven_tests.cpp` (même ensemble visible et même image que le culling CPU, Hi-Z, OpenGL et Vulkan) ; G154 |
| REN-30 | Absent | **Fait** | `culling.hpp` (`Frustum`, `Bvh`, petits objets) ; `tests/renderer/visibility_tests.cpp` ; BVH : 279 tests d'objets contre 10 000 en linéaire |
| REN-31 | Absent | Partiel | `lod.hpp` `selectLod`, fondu tramé sans trou ; **manque** : imposteurs automatiques (G167) |
| REN-32 | Absent | **Fait** | `transparent_feature.hpp` `sortTransparents` ; `tests/renderer/transparency_tests.cpp` ; démo `--scene mixed` |
| REN-35 | Partiel | Partiel | `debug_view.hpp` : normals, albedo, overdraw, lod, wireframe, motion, gel du frustum ; **manque** : cascades, clusters, instances sur albedo, overdraw et normals (G170) |
| REN-37 | Absent | Partiel | 8 `BlendMode` (`blend_mode.hpp`), `tests/renderer/blend_mode_tests.cpp` (image de référence par mode) ; **manque** : `kMaskA2C` = `kMask`, `kTransmission` = `kBlend` (G171) |
| REN-39 | Absent | **Fait** | `transparent_shadow.hpp`, `ShadowFeature::setCasterTransparency` ; `tests/renderer/transparent_shadow_tests.cpp` ; instances : ombre pleine seulement ; G157 |
| REN-41 | Absent | Partiel | `Mesh::setAovMaterial` ; `aov_tests.cpp` ; **manque** : instances sans AOV (G169) |
| R2D-01 | Partiel | **Fait** | `renderer2d.hpp` `Renderer2D`, `canvas_renderer.hpp` ; `tests/renderer/renderer2d_tests.cpp`, `canvas_tests.cpp` ; interface 143 → 18 draw calls ; un matériau = une texture (G160) |
| R2D-02 | Partiel | **Fait** | `camera2d.hpp` `Camera2D`, mode pixel parfait ; `renderer2d_tests.cpp` |
| R2D-03 | Partiel | **Fait** | `Renderer2D` : rectangles, cercles, lignes, polygones ; `renderer2d_tests.cpp` ; G160 |
| R2D-05 | Partiel | **Fait** | `layer2d_feature.hpp` `Layer2DFeature` (monde, superposition, vers texture) ; `tests/renderer/mixed_2d3d_tests.cpp` ; démo `--scene mixed` |
| R2D-06 | Absent | **Fait** | `mixed_2d3d_tests.cpp` « several views place their own cameras in zones of the output; a view shows in the interface » ; exercé par les tests seulement, pas dans la démo |
| UI-13 | Partiel | Partiel | cachés et hors découpage éliminés (`tests/ui/lean_render_tests.cpp`, 4 cas) ; **manque** : cache par couche (A54, G165) |
| UI-03 | Fait | Fait | le carré d'un `ColorPicker` ouvre la roue `ColorEditor` (`tests/ui/widgets_tests.cpp` « ColorPicker: clicking the swatch opens a ColorEditor popup… ») |

Totaux de `docs/02` (167 lignes comptées : 162 de M5 + WEB-01 à WEB-05 de M14, A43) : **Fait 42, Partiel 40, Absent 66, Archivé 11, Hors moteur 7, Incompatible 1.** Avant M5 : Fait 25, Partiel 41, Absent 77 (le fichier compte une ligne Partiel de plus que l'annonce de M4, 161 identifiants avec Partiel 40 : écart non identifié). Variation : Fait +17 (11 d'Absent, 6 de Partiel), Partiel −1 (+5 venus d'Absent, −6 passés à Fait), Absent −16.

## Identifiants de `docs/02` touchés par M4

Preuves sous Linux (g++ 13.3, Mesa 26.1.6, Intel Arc, ANV, Vulkan 1.4 ; la CI exécute aussi sous llvmpipe + xvfb), depuis un clone propre de `dev`
(`docs/releases/M4.md`). Windows et macOS : jamais observés pour Vulkan (G142).

| ID | Avant | Après | Preuve |
| --- | --- | --- | --- |
| RHI-03 | Absent | **Fait** (Linux, un GPU) | `src/rhi/vulkan/` (`vk_device.cpp`, `vk_encoder.cpp`, `vk_pipelines.cpp`, `vk_resources.cpp`, `vk_swapchain.cpp`, VMA dans `vk_vma.cpp`) ; tests `tests/rhi/vulkan_device_tests.cpp`, `vulkan_backend_tests.cpp`, `rhi_device_tests.cpp` (mêmes cas sur les deux backends, `validationErrorCount() == 0`) ; suites GPU en Vulkan : 125 cas réussis ; `make demo-vulkan-check` : validation à 0 sur la démo |
| RHI-04 | Partiel | Partiel | `--backend`/`--api`, `--strict-backend`, repli sur OpenGL (`demo::resolveBackend`, `tests/demo/launch_options_tests.cpp`), `Capabilities` lisible. **Manque** : Metal (reconnu et refusé ; M9) |
| RHI-06 | Partiel | **Fait** | `PipelineCache` en mémoire (`tests/renderer/resources_tests.cpp`), cache de pipelines Vulkan sur disque (`vk_pipelines.cpp` ; `tests/rhi/vulkan_backend_tests.cpp`, « the pipeline cache is written at shutdown and read back… » : écrit puis relu, fichier d'un autre GPU ignoré) |
| RHI-14 | Partiel | Partiel | `tools/demo_parity.py` (comparaison automatisée, image de différence `--diff-out`), `make demo-vulkan-check`. **Manque** : une seule scène, une seule référence (OpenGL) pour les deux backends, outil hors de `demo-test` et de la CI (G143) |
| TER-01 à TER-04, TER-07, TER-11 à TER-13, TOOL-01, TOOL-02 | Fait / Partiel | **Archivé** | retirés du dépôt (A37), branche `archive/procedural-world` |
| TER-05, TER-06, TER-08, TER-09, TER-10, SIM-02, SIM-03 | Absent | **Hors moteur** | A39 ; addons éventuels après M11 |
| REN-14, REN-23 à REN-27, REN-33, REN-38 | Absent | Absent (module préinstallé, M13) | A39 |
| MOD-05 à MOD-09 | — | Absent | registre d'addons (M12) et modèles `orosmo init` (M11) ; A38, A40 |
| WEB-01 à WEB-05 | — | Absent | site vitrine et wiki (M14) ; A43 |

Totaux de `docs/02` (166 identifiants) : **Fait 25, Partiel 40, Absent 82, Archivé 11, Hors moteur 7, Incompatible 1** (WEB-01 à WEB-05 ajoutés, A43 ; total 166). (Fait −6 :
8 archivés, +2 nouveaux ; Partiel −3.)

## Identifiants de `docs/02` touchés par M3 bis

Ajoutés à la checklist (section M, jalon M11) : `MOD-01`, `MOD-02`, `MOD-03`, `MOD-04`, tous **Absent**. BLD-01 et BLD-02 restent
Partiel (Windows et macOS : G126). Totaux : Fait 31, Partiel 43, Absent 81, Incompatible 1.

## Identifiants de `docs/02` touchés par M3

Preuves sous Linux (g++ 13.3, Mesa 26.1.6, Intel Arc ; la CI exécute aussi sous llvmpipe + xvfb), depuis un clone propre de `dev`
(`docs/BASELINE/tests-M3.txt`). Windows et macOS : jamais observés (G110).

| ID | Avant | Après | Preuve |
| --- | --- | --- | --- |
| TER-01 | Partiel | **Fait** | `include/orosmo/world/noise.hpp` : `perlin2/3`, `simplex2/3`, `worley2/3`, `fbm2/3`, `warpedFbm2` sur hachage entier et opérations IEEE de base (`-ffp-contract=off`) ; `tests/world/noise_tests.cpp` (5 cas, sommes de contrôle de référence) ; GPU : `world/gpu_noise.hpp` `GpuNoise`, `tests/world/gpu_noise_tests.cpp` : écart max 0,5 mm pour 150 m d'amplitude (tolérance `kGpuTolerance` 1e-4 relative), chaque base, avec et sans distorsion |
| TER-02 | Partiel | **Fait** | `terrain.hpp` `generateTile`, `TileKey`, positions depuis des indices entiers globaux ; `tests/world/terrain_tests.cpp` « TER-02: a tile is a pure function… », somme de contrôle de tuile ; asynchrone : `TileStreamer` (TER-04) |
| TER-03 | Absent | **Fait** | `lod.hpp` `selectTiles` (quadtree équilibré, `LodConfig::distanceFactor` = distance de vue), `buildTileMesh` (bords cousus) ; cas « TER-03: the selection covers the roots without overlap… », « TER-03: no crack… » |
| TER-04 | Absent | Partiel | `streaming.hpp` `TileStreamer` (tâches de `core`, budget mémoire, éviction LRU) ; cas « TER-04: streaming generates asynchronously (same bytes as synchronous), respects the memory budget… » ; **manque** : mesure de saccade (G108) |
| TER-07 | Absent | **Fait** (OpenGL) | `include/orosmo/renderer/terrain_renderer.hpp` `TerrainRenderer` (tableau de 4 couches, triplanaire, pente et altitude), `shaders/rhi/terrain.*` ; `tests/renderer/terrain_render_tests.cpp` (2 cas : sable, herbe, neige, roche aux bons endroits) |
| TER-11 | Absent | **Fait** | `world/export.hpp` : `writeHeightPng16`, `writeHeightExr`/`readHeightExr`, `writeObj`, `writeGltf`, `writeStl` (fermé), `writeBiomePng` ; `tests/world/export_tests.cpp` : chaque fichier relu (stb, EXR, JSON + base64, variété fermée orientée) |
| TER-12 | Absent | **Fait** | `apps/terrain_viewer/src/TerrainPanel.cui` + `viewer_state.cpp` (graine, hasard journalisé, préréglages chargés et « Save », thème, `ParamPanel` des `TerrainParams`) ; `tests/world/preset_tests.cpp` (2 cas) ; `make viewer-capture` : panneau rendu, thèmes sombre et clair différents |
| TER-13 | Absent | **Fait** | `world/raycast.hpp` `raycastTerrain`, `meshHeightAt` ; cas « TER-13: consistent with rendering: the rendered depth at the image centre gives the same point as the ray » (5 cm près) |
| TOOL-01 | Partiel | Partiel | `apps/terrain_viewer` (caméra libre, streaming, panneau, export, `--headless --capture`) ; `make viewer-capture` vert ; **manque** : caméra et export non exercés automatiquement (G109) |
| TOOL-02 | Absent | **Fait** | `apps/terrain_gen/main.cpp` ; `make terrain-gen-check` : mêmes octets avec 1 et 4 threads, somme de référence `docs/BASELINE/terrain-gen-seed42-256.txt`, codes 0/1/2 ; 4096² en 0,75 s |
| REN-02 | Partiel | **Fait** | `camera.hpp` : reverse-Z à plan lointain infini, orthographique, `relativeViewMatrix` (rendu relatif à la caméra), jitter ; `tests/renderer/scene_tests.cpp` « Camera (REN-02)… » ; repère du RHI (A26) : `tests/rhi/opengl_state_tests.cpp` |
| REN-34 | Absent | **Fait** | `debug_draw.hpp` `DebugDraw` (lignes, boîtes, sphères, repères ; désactivé par défaut hors debug), `SceneRenderer::drawDebug` ; `tests/renderer/debug_draw_tests.cpp` (2 cas) |
| UI-03 | Absent | **Fait** | `include/orosmo/ui/widgets.hpp` : `Button`, `Slider`, `Checkbox`, `Dropdown`, `TextField`, `NumberField`, `ColorPicker`, `Plot`, `Tabs`, `ScrollView`, `Section`, `Separator`, infobulles ; `tests/ui/widgets_tests.cpp` (18 cas, entrées simulées) ; `tests/ui/ui_render_tests.cpp` (GPU, police réelle, thème sombre). Ajouts (`feat/UI-03-widgets-more`) : `controls.hpp` (`RadioButton`, `RangeSlider`, `SpinBox`, `TextArea`, sélection et presse-papiers de `TextField`), `color.hpp` (roue, éditeur RGB / HSV / HSL / hexadécimal, dégradé, courbe), `menus.hpp` (`Dialog` modale, `MenuBar` / `Menu` / `MenuItem`, `ContextMenu`, `Notifications`, `DynamicImage` / `ImageView`) ; `tests/ui/{controls,color,menus,cui_widgets}_tests.cpp` (17 cas) ; galerie `make gallery-capture`. Limites levées (`feat/UI-03-widget-limits`) : annuler / rétablir, retour à la ligne automatique, menus au clavier, raccourcis installés (`MenuItem`, `Button::setShortcut`, `InputFrame::shortcuts`), touches répétées et entrées communes (`window_input.hpp`) ; `tests/ui/editing_tests.cpp` (5 cas), `tests/platform/text_input_tests.cpp` |
| UI-05 | Partiel | **Fait** | `tools/cui-rs/src/engine.rs` (cible `orosmo/ui`) : arbre compilé en C++, événements `onClick`/`onChange`/`onHover`/`onFocus` nommant des fonctions C++ (appel direct ou action nommée), liaisons `$`, `@cui-cpp`, erreurs `fichier:ligne:colonne`, `#line` ; dépendances de build (`engine.mk`) ; `cargo test` (8), `make cui-test` (18 entrées invalides dont une erreur C++ ramenée au `.cui`), `tests/ui/cui_tests.cpp` (vue compilée et exécutée) |
| UI-06 | Partiel | **Fait** | `layout.hpp` : `VBox`, `HBox`, `Grid` (`columnSpan`), `Overlay`, `ScrollView` ; tailles fixes, ajustées, de remplissage pondérées, min et max ; marges ; alignement ; `tests/ui/layout_tests.cpp` (8 cas, valeurs calculées à la main) |
| UI-07 | Partiel | Partiel | `theme.hpp` `Theme` (jetons, alias, propriétés par widget et par état, `extends`), `ThemeHost` (rechargement à chaud, dernier thème valide gardé), `res/themes/{base,dark,light}.json`, `.style(...)` du langage ; `tests/ui/theme_tests.cpp` (7 cas) ; canevas : coins arrondis, bordures, ombres (`tests/renderer/canvas_tests.cpp`) ; **manque** : jeton de famille de police (G111) |
| UI-11 | Partiel | **Fait** | `docs/UI_LANGUAGE.md` (grammaire, composants, événements, thèmes, erreurs, limites) ; tests valides (`tests/ui/cui/test_panel.cui`) et invalides avec messages attendus (`tests/ui/cui_errors/`, `tools/check_cui_errors.py`, `tools/cui-rs/src/tests.rs`) |
| UI-12 | Absent | **Fait** | `reflect.hpp` `reflectedPanel` (booléen, énumération nommée par `core::EnumNames`, entiers et flottants bornés ou non, chaîne, couleur, vecteurs, structures imbriquées) ; `tests/ui/reflect_tests.cpp` (3 cas) ; `ParamPanel` du langage |
| PLAT-05 | Absent | Partiel | `InputManager::GetTextInput` (rappel de caractères, UTF-8), `AppendUtf8` ; `tests/platform/text_input_tests.cpp` ; presse-papiers du système (`Window::GetClipboardText` / `SetClipboardText`, `ui::useSystemClipboard`) ; **manque** : composition IME (G107) |
| TEST-03 | Partiel | Partiel | sommes de contrôle de référence (bruit, tuile, région, `terrain-gen`) vérifiées sous Linux x64 (CI : Linux x64 et arm64, Windows et macOS non observés) |
| BLD-02 | Partiel | Partiel | `make e2e-init` (paquet, `orosmo init --package`, compilation, lancement sans fenêtre, exemples) en CI Linux ; Windows et macOS rapportés, jamais observés |
| BLD-01 | Partiel | Partiel | `docs/USING_THE_ENGINE.md` (prérequis par système, `orosmo init`, `ENGINE_DIR`) ; Windows et macOS non vérifiés |
| DOC-01 | Partiel | Partiel | `docs/USING_THE_ENGINE.md`, `docs/UI_LANGUAGE.md`, README de `src/world`, `src/ui`, `apps/terrain_gen`, `apps/terrain_viewer` ; manquent toujours le schéma des modules et `ADD_A_BACKEND.md` |

| UI-07 (ajouts) | Partiel | Partiel | polices par thème (section `fonts`, propriété `font`, `.style(font:)`) : `tests/ui/text_tests.cpp` ; images en neuf parties : `tests/ui/nine_slice_tests.cpp` ; le reste comme ci-dessus ; **reste** (revue de M3) : des tailles en dur dans les widgets (largeur minimale d'un champ, pas de défilement : G111) |
| REN-36 (ajouts) | Partiel | Partiel | texte UTF-8 (Latin-1, Latin étendu A, ponctuation) : `tests/ui/text_tests.cpp` ; parité `ui.png` inchangée ; **manque** : autres écritures, mise en forme complexe (G106) |

Totaux après M3 et ses ajouts : Fait 31, Partiel 43, Absent 77, Incompatible 1 (UI-07 reste Partiel : G111) (avant M3 : 16 / 47 / 88 / 1).

## Identifiants de `docs/02` touchés par la revue de la PR #7 (G97 à G100)

| ID | Avant | Après | Preuve |
| --- | --- | --- | --- |
| RHI-15 | Fait (OpenGL) | Fait (OpenGL) | rendu vers `Capabilities::maxColorAttachments` cibles (8 sur Mesa Intel Arc et llvmpipe), une valeur distincte par cible : `tests/rhi/opengl_state_tests.cpp`, cas « MRT up to Capabilities::maxColorAttachments » |
| RHI-03 | Partiel | Absent | l'ancien backend Vulkan est retiré du build et archivé (A1) ; `--api vulkan` répond « not available yet (Vulkan: M4) » (`tests/suites/graphics_api_tests.cpp`) |
| RHI-08 | Partiel | Partiel | destruction différée gardée par une clôture GPU par image (`GlDevice::present`, `flushReleases`) : cas « destroyed resources are released only after the frames in flight AND the GPU fence » |
| RHI-09 | Fait (OpenGL) | Fait (OpenGL) | barrière de stockage entre deux dessins d'une passe qui lie un tampon ou une image de stockage (`GlEncoder::beforeDraw`) ; limite des SSBO exposée (`Capabilities::maxStorageBufferBindings`) |
| RHI-12 | Fait | Fait | réflexion des tableaux de ressources et des chevauchements, includes absents surveillés, étages validés ensemble (`tests/rhi/shader_compiler_tests.cpp`, `tests/renderer/resources_tests.cpp`) |
| UI-02 | Partiel | Partiel | couches prémultipliées, couches gardées (découpage, dépendances), redessin partiel dans l'ordre (`tests/renderer/canvas_tests.cpp`, `ui_collect_tests.cpp`) ; parité `ui.png` toujours dans la tolérance (`parity_tests.cpp`) |

## Identifiants de `docs/02` touchés par M2 lot C

| ID | Avant | Après | Preuve |
| --- | --- | --- | --- |
| PLAT-01 | Partiel | Partiel | `include/orosmo/platform/window.hpp`, `src/platform/window.cpp` : poignée opaque, `GetFramebufferSize`, `GetContentScale`, `RequestClose`, curseur ; `tests/platform/window_input_tests.cpp` (3 cas fenêtre). **Manque** : DPI ×2 non observé (G94), plein écran et sans bordure non testés, `Window` pas encore dans `orosmo::platform` |
| PLAT-02 | Partiel | Partiel | molette cumulée par rappel et exposée par `GetMouseScroll` (cas `PLAT-02 the mouse wheel…`, `TODO` retiré) ; `InputManager` dans `src/platform/`. **Manque** : manettes (PLAT-03), remappage persistant, nommage `orosmo::platform` |
| PLAT-04 | Absent | Partiel | `--headless` (`GraphicsLaunchOptions::headless`, `Game(bool)`) : aucune fenêtre créée par la démo, `scene.png` **identique** à la référence (0/255) ; cas `launch options parse --headless`. **Manque** : exige encore un serveur d'affichage (GLFW crée un contexte caché, G93), vérifié sous Linux seulement |
| RHI-08 | Partiel | Partiel | `--vsync` règle `Device::setVSync` ; **manque** : swapchain Vulkan (M4) |
| TEST-05 | (inchangé) | (inchangé) | isolation des API : bloquante pour toutes les API, baseline supprimée |

## Identifiants de `docs/02` touchés par M2 B6

Preuves sous Linux (g++ 13.3, Mesa 26.1.6, Intel Arc ; la CI exécute aussi sous llvmpipe + xvfb). Windows et macOS : tests GPU et démo non exécutés (G67).

| ID | Avant | Maintenant | Fichier / symbole, test, résultat |
| --- | --- | --- | --- |
| RHI-02 | Partiel | **Fait** (OpenGL) | la démo tourne sur le RHI : `apps/demo/src/Game/Game.cpp` (`SceneRenderer`, `CanvasRenderer`, périphérique adoptant la fenêtre) ; `apps/demo/bin/debug/main --api opengl --capture <dir>` : `scene.png` **identique à `docs/BASELINE/reference/scene-opengl-seed1-1280x720.png`** (0 pixel d'écart) ; `tests/renderer/parity_tests.cpp` (scène et `ui.png`, 0 pixel d'écart) ; plus aucun `gl*`/`GL_*` hors `src/rhi/opengl/` |
| RHI-14 | Absent | Partiel | tests d'images de référence : `Image`, `compareImages`, `parity_tests.cpp` (scène, interface), capture de la démo comparée en CI (`tools/compare_png.py`, tolérance pour llvmpipe). **Manque** : référence par backend (Vulkan M4), rapport de différence publié en CI |
| RHI-04 | Partiel | Partiel | `--api opengl` seul disponible, `--api vulkan` / `metal` refusés avec la raison (`GraphicsAPI.cpp`, test `GraphicsAPI`) ; `--list-apis`, `--choose-api`. **Manque** : option `--backend`, repli documenté, Vulkan (M4) |
| RHI-18 | Partiel | **Fait** | l'ancien backend Vulkan, qui annonçait `rayQuery = true` à tort, est supprimé ; `Capabilities` du RHI : toutes les capacités optionnelles `false`, testé (`tests/rhi/opengl_device_tests.cpp`) |
| RHI-11 | Partiel | Partiel | `ProfilerGpuTimerFactory` : le `Profiler` de la démo mesure en GPU par horodatages du RHI (testé : `tests/renderer/resources_tests.cpp` ; démo : durées non nulles après 200 images). **Manque** : noms de debug non relus (G69), Vulkan (M4) |
| REN-05 | Partiel | Partiel | l'éclairage de la démo passe par `LightManager` (parité de `scene.png`) ; ponctuelles et projecteurs non rendus (G82) |
| REN-36 | Partiel | Partiel | le texte de la démo passe par la liste de dessin et le RHI (parité de `ui.png`) ; UTF-8 (G27) |
| UI-01 | Partiel | Partiel | la démo utilise `Manager::Collect` ; le singleton `UI::Manager::Instance()` reste (G85) |
| UI-02 | Partiel | Partiel | l'interface ne contient plus aucun chemin de dessin immédiat (`Draw`, `Sprite`, `RenderTarget` supprimés) ; **manque** : batch 2D (R2D-01, M5), contexte explicite à la place du singleton (G85) |
| PLAT-01 | Partiel | Partiel | `Window` ne connaît plus aucune API graphique (rappel `beforeCreate`) ; **manque** : `platform::Window`, GLFW encore dans `Window`, `InputManager`, la démo (lot C) |

Totaux après B6 : Fait 16, Partiel 47, Absent 88, Incompatible 1 (après B5 : 14 / 48 / 89 / 1 ; RHI-02 et RHI-18 passent à Fait, RHI-14 d'Absent à Partiel).

## Identifiants de `docs/02` touchés par M2 B5

Preuves sous Linux (g++ 13.3, Mesa 26.1.6, Intel Arc ; la CI exécute aussi sous llvmpipe + xvfb). La démo n'utilise pas encore ce chemin (bascule en B6).

| ID | Avant | Maintenant | Fichier / symbole, test, résultat |
| --- | --- | --- | --- |
| UI-02 | Absent | Partiel | `include/orosmo/renderer/draw_list.hpp` `DrawList` (données pures) ; `ComponentBase::Collect`, `ContainerBase::Collect` (couches, découpage, défilement), `TextWidgetBase::Collect`, `Manager::Collect` ; `tests/renderer/ui_collect_tests.cpp` (6 cas, sans GPU) ; `CanvasRenderer` : `tests/renderer/canvas_tests.cpp` (7 cas). **Manque** : l'interface connaît encore le chemin hérité (`Draw`, `Sprite`, `RenderTarget`, G84) ; pas de batch R2D-01 (M5, A21) |
| REN-36 | Partiel | Partiel | texte par RHI : `TextRenderer::setDrawListSink`, shader MSDF en GLSL 450 (`ui_glyph`), atlas mis en cache ; `tests/renderer/parity_tests.cpp` : six lignes de texte identiques à la référence (0 pixel d'écart). **Manque** : UTF-8 (G27), mise en page avancée non testée par liste (G87) |
| UI-01 | Partiel | Partiel | `Manager::Collect` ; le singleton et l'ancien chemin restent (G84, G85) |
| RHI-02 | Partiel | Partiel | parité de `ui.png` (en plus de `scene.png`, B4) : `docs/BASELINE/reference/ui-opengl-fixedtext-1280x720.png` ; reste la bascule de la démo |

Totaux après B5 : Fait 14, Partiel 48, Absent 89, Incompatible 1 (UI-02 : Absent → Partiel ; avant : 14 / 47 / 90 / 1).

## Identifiants de `docs/02` touchés par M2 B4

Preuves sous Linux (g++ 13.3, Mesa 26.1.6, Intel Arc ; la CI exécute aussi sous llvmpipe + xvfb). La démo applicative n'utilise pas encore la nouvelle couche (bascule en B6) : RHI-02 et les identifiants de migration restent donc ouverts.

| ID | Avant | Maintenant | Fichier / symbole, test, résultat |
| --- | --- | --- | --- |
| RHI-02 | Partiel | Partiel | `tests/renderer/parity_tests.cpp` : terrain graine 1 (250 000 sommets, 500 000 triangles), caméra, ambiante + directionnelle, rendus par `SceneRenderer` sur le RHI : **0 pixel d'écart à la tolérance 0** avec `docs/BASELINE/reference/scene-opengl-seed1-1280x720.png`. **Manque** : la démo n'utilise pas encore cette couche, l'interface et le texte ne sont pas migrés (B5, B6), `ui.png` non couvert |
| REN-05 | Partiel | Partiel | `LightManager` / `Light` : ambiante, directionnelle, ponctuelle, projecteur ; disposition std430 vérifiée par `static_assert` et relue octet par octet (`tests/renderer/scene_tests.cpp`) ; tampon qui grandit. **Manque** : ponctuelles et projecteurs non rendus par le shader (G82) ; clusterisation (M5) |
| REN-02 | Absent | Absent | `Camera` reprend la perspective de l'ancienne caméra (GL, profondeur −1..1). Le reverse-Z reste à faire (M3, A26) |
| RHI-15 | Fait (OpenGL) | Fait (OpenGL) | `SceneRenderer` s'en sert : cible de scène RGBA8 + RG16F (vecteurs de mouvement) + profondeur, testée |
| RHI-10 | Partiel | Partiel | `Mesh` instancié dessiné par `drawIndexed` avec `instanceCount` (attributs par instance) |

Totaux inchangés : Fait 14, Partiel 47, Absent 90, Incompatible 1.

## Identifiants de `docs/02` touchés par M2 B3

Preuves sous Linux (g++ 13.3, Mesa 26.1.6, Intel Arc ; la CI exécute aussi sous llvmpipe + xvfb). Windows et macOS : tests GPU non exécutés (G67). Les nouvelles classes ne sont **pas encore branchées** sur la démo (B4, B5) : les états de migration (RHI-02, REN-05, REN-36, UI-01, UI-02) ne changent donc pas.

| ID | Avant | Maintenant | Fichier / symbole, test, résultat |
| --- | --- | --- | --- |
| RHI-05 | Partiel | Partiel | `orosmo::renderer::Texture`, `GpuBuffer` : création, texels, mips selon le filtre, `resize`, relecture, libération RAII sans fuite (`stats()` revient à 0) ; `tests/renderer/resources_tests.cpp`. **Manque** : cube, tableau et 3D échantillonnés dans un shader, façade 2D seulement (G79) |
| RHI-06 | Partiel | Partiel | `PipelineCache` (un pipeline par programme, révision et état ; périmés détruits au rechargement) et cache SPIR-V disque relu par une seconde bibliothèque (testé). **Manque** : cache de pipelines natifs du pilote |
| RHI-11 | Partiel | Partiel | `GpuTimer` (`isReady`, `elapsed` sans blocage) et `Device::timestampsReady` (testés). **Manque** : relier au `Profiler` (G78), noms de debug relus (G69), Vulkan (M4) |
| RHI-12 | Partiel | Partiel | `ShaderLibrary::pollHotReload` : une modification recompile et reconstruit le pipeline, une édition cassée garde l'ancien shader (testé de bout en bout par un rendu vert puis bleu). **Manque** : shaders du dépôt encore en GLSL 430 (B4), sortie MSL (M9) |
| RHI-14 | Absent | Absent | `Image`, `readImage`, `savePng` / `loadPng`, `compareImages` (tolérance, écart max et moyen) sont prêts ; le test d'images de référence par backend en CI reste à écrire (B6) |
| TOOL-03 | Partiel | Partiel | `savePng(device, texture, chemin)` sur le RHI (testé, aller-retour PNG exact) ; la capture de la démo passe encore par l'ancien `Screenshot` |

Totaux inchangés : Fait 14, Partiel 47, Absent 90, Incompatible 1.

## Identifiants de `docs/02` touchés par M2 B1 et B2

Preuves sous Linux (g++ 13.3, Mesa 26.1.6, Intel Arc ; la CI exécute aussi sous llvmpipe + xvfb). Fenêtre : invisible dans les tests. Windows et macOS : tests GPU et fenêtre non exécutés (G67).

| ID | Avant | Maintenant | Fichier / symbole, test, résultat |
| --- | --- | --- | --- |
| RHI-12 | Partiel | Partiel | `shader_compiler.hpp` : `compileGlsl` (shaderc), `translateToGlsl430` (SPIRV-Cross), `ShaderCache`, `createShaderFromGlsl`, `ShaderHotReloader` ; `tests/rhi/shader_compiler_tests.cpp` (8 cas CPU : réflexion, traduction `set*8+binding`, erreurs avec fichier:ligne, `#include`, cache disque, rechargement à chaud ; 2 cas GPU : rendu MRT avec push constants, compute). **Manque** : compilation « hors ligne » au sens d'une étape de build (ici à l'exécution avec cache), sortie MSL (M9), shaders du dépôt encore en GLSL 430 (B4) |
| RHI-06 | Partiel | Partiel | cache disque de **SPIR-V** (`ShaderCache`, testé : survit à un autre cache, fichier corrompu ignoré). **Manque** : cache de pipelines natifs du pilote |
| RHI-08 | Partiel | Partiel | `prepareWindowHints`, `SurfaceDesc::nativeWindow`, `beginFrame`/`present`/`resize`/`setVSync` sur une fenêtre adoptée ; `tests/rhi/window_surface_tests.cpp` (5 cas : adoption, rendu et relecture sur 3 images, usages interdits du backbuffer, redimensionnement). **Manque** : vsync mesuré, fenêtre réduite, fenêtre visible (G73, G74) ; swapchain Vulkan (M4) |
| PLAT-01 | Partiel | Partiel | la surface de fenêtre côté RHI existe ; `platform::Window` reste à écrire (lot C) |

Totaux inchangés : Fait 14, Partiel 47, Absent 90, Incompatible 1.

## Identifiants de `docs/02` touchés par M2 lot A

Preuves mesurées sous Linux (g++ 13.3, Mesa 26.1.6, Intel Arc, OpenGL 4.6 core ; la CI exécute aussi les tests sous Mesa llvmpipe + xvfb). Le RHI n'est branché sur **aucun** code de rendu existant : la migration (éclairage, texte, UI) est le lot B, donc RHI-02 et les identifiants de migration restent inchangés. Windows et macOS : tests GPU non exécutés (G67).

| ID | Avant | Maintenant | Fichier / symbole, test, résultat |
| --- | --- | --- | --- |
| RHI-01 | Incompatible | Partiel | `include/orosmo/rhi/{handle,types,capabilities,device}.hpp` : `Device`, `CommandEncoder`, handles opaques ; `check_headers --strict` (102 en-têtes, 0 non autonome) ; `tests/rhi/handle_tests.cpp`. **Manque** : aucune façade (`Mesh`, `Texture`…) ne l'utilise encore (lot B) |
| RHI-04 | Partiel | Partiel | `createDevice`, `isBackendCompiled` (`src/rhi/device.cpp`) : Vulkan et Metal refusés avec `kUnsupported` (testé). **Manque** : l'option `--backend` de la démo, le repli documenté |
| RHI-05 | Partiel | Partiel | `createTexture` 2D/tableau/cube/3D, mips (`generateMips`), échantillonneur ; `tests/rhi/opengl_device_tests.cpp` : 12 formats aller-retour octet pour octet, régions, niveaux, erreurs. **Manque** : cube et tableau jamais échantillonnés dans un shader (seulement cibles de rendu) |
| RHI-06 | Partiel | Partiel | `createGraphicsPipeline` / `createComputePipeline` : état explicite par pipeline, validé contre la passe (testé). **Manque** : cache de pipelines **sur disque** (lot B) |
| RHI-07 | Absent | Partiel | `BindGroupDesc`, `setBindGroup` ; groupes 0/1/2 aplatis `groupe × 8 + binding` ; tests : UBO à décalage dynamique, texture + échantillonneur, SSBO, image de stockage, erreurs. **Manque** : table de réflexion des shaders (lot B), traduction Vulkan (M4) |
| RHI-08 | Partiel | Partiel | `beginRenderPass`, `LoadOp`/`StoreOp`, `beginFrame`/`present`/`resize` (handle conservé) ; testé hors écran. **Manque** : swapchain de fenêtre et vsync (lot C) |
| RHI-09 | Absent | **Fait** (OpenGL) | `CommandEncoder::dispatch`, `Capabilities::maxComputeWorkGroup*` ; `tests/rhi/opengl_device_tests.cpp` « compute writes a storage buffer… » : 64 éléments exacts ; barrières calculées par le RHI (conservatrices, G70) |
| RHI-10 | Partiel | Partiel | `draw`/`drawIndexed` instanciés avec `firstInstance`, `drawIndirect`/`drawIndexedIndirect` multi-draw (testés). **Manque** : compteur lu sur le GPU (G71) |
| RHI-11 | Partiel | Partiel | `writeTimestamp`, `readTimestamps` (testé : valeurs croissantes) ; `glObjectLabel`/`glPushDebugGroup` appelés. **Manque** : noms non relus ni observés dans RenderDoc (G69) ; Vulkan (M4) |
| RHI-15 | Partiel | **Fait** (OpenGL) | `RenderPassDesc` : cibles RGBA8 + RG16F + R32UI dans un seul shader, `LoadOp`/`StoreOp` par cible, limite lue dans `Capabilities::maxColorAttachments` (test) ; seules 3 cibles ont été rendues, la limite (8 ici) est vérifiée par refus |
| RHI-16 | Absent | Partiel | Texture 3D R32F écrite par un shader de calcul et relue tranche par tranche (testé) ; RG16F, RGBA16F, R32F, R32UI créables et aller-retour exacts. **Manque** : `imageLoad` en compute, chaque format garanti utilisé comme image de stockage |
| RHI-17 | Absent | **Fait** (OpenGL) | `dispatchIndirect` (test : 2 groupes lus dans un tampon), décalages dynamiques de tampons uniformes (test) |
| RHI-18 | Incompatible | Partiel | `Capabilities` du RHI : `rayQuery`, `accelerationStructure`, `bindless`, `meshShader`, `bufferDeviceAddress`, `sparseResources` toutes `false` (testé). **Manque** : l'ancien backend Vulkan annonce encore `true` à tort jusqu'à son retrait (lot B) |

Total après M2 lot A : Fait 14, Partiel 47, Absent 90, Incompatible 1 (après M1 : 11 / 44 / 94 / 3).

## Identifiants de `docs/02` touchés par M1

Preuves mesurées sous Linux (g++ 13.3). Windows et macOS : la CI du push les exercera (limite notée, `docs/GAPS.md` G28) ; un identifiant `Fait` ici l'est sur cette preuve, hors portabilité observée.

| ID | Avant | Maintenant | Fichier / symbole, test, résultat |
| --- | --- | --- | --- |
| CORE-01 | Partiel | **Fait** | `include/Utilities/Logger.h` `Logger` ; `tests/suites/logger_tests.cpp` (6 cas : fichier, flush, dédoublonnage, `Clear`, 4 fils) verts. Limites : couleurs et `<stacktrace>` non testés ; G50 (exception de `Initialize`) |
| CORE-02 | Absent | Partiel | `include/orosmo/core/error.hpp` `Result<T>`, `makeError`, `ENGINE_ASSERT` ; `tests/core/error_tests.cpp` verts. **Partiel** : le code existant lance encore des exceptions (G51) |
| CORE-03 | Absent | **Fait** | `memory.hpp` `ArenaAllocator`, `ObjectPool<T>` ; `tests/core/memory_tests.cpp` (alignement, plein, recyclage, `liveCount()`) ; usage documenté dans `src/core/README.md` ; pas encore employé par le moteur (G57) |
| CORE-04 | Absent | **Fait** | `tasks.hpp` `TaskSystem`, `TaskGroup` ; `tests/core/tasks_tests.cpp` : 10 000 tâches, dépendances, attente dans une tâche avec 1 fil, arrêt propre ; 30 exécutions consécutives sans échec ; `make core-demo` : 10 000 tâches en ~17 ms |
| CORE-05 | Partiel | Partiel | `trace.hpp` `TraceRecorder`, `ENGINE_TRACE_SCOPE`, export Chrome trace ; `tests/core/trace_tests.cpp` ; trace de 10 002 événements relue en JSON. **Manque** : minuteries GPU branchées sur le RHI (G54) |
| CORE-06 | Partiel | **Fait** | `config.hpp` `Config` ; `tests/core/config_tests.cpp` (couches, CLI, rechargement, aide) ; la démo principale utilise encore son analyseur (G52) |
| CORE-07 | Partiel | **Fait** | `time.hpp` `FrameTimer`, `FixedStepper`, `ManualClock` ; `tests/core/time_tests.cpp` (même temps de simulation pour deux séquences de deltas) |
| CORE-08 | Absent | **Fait** | `events.hpp` `EventBus` ; `tests/core/events_tests.cpp` : `publish` sans allocation (compteur d'`operator new`), abonnement pendant la diffusion |
| CORE-09 | Partiel | **Fait** | `math.hpp` `WorldPosition` (double), `toLocal`/`toWorld` ; `tests/core/math_tests.cpp` : précision de 2 mm à 10 000 km de l'origine ; pas encore utilisé par le terrain (M3) |
| CORE-10 | Absent | **Fait** | `resources.hpp` `Handle<T>`, `ResourceCache<T>` ; `tests/core/resources_tests.cpp` : génération, comptage, chargement asynchrone, rechargement à chaud, échec |
| CORE-11 | Partiel | **Fait** | `vfs.hpp` `Vfs` ; `tests/core/vfs_tests.cpp` (montages superposés, `..` refusé) ; macros héritées non migrées (G53) |
| CORE-12 | Absent | **Fait** | `reflection.hpp`, `serialization.hpp` ; `tests/core/serialization_tests.cpp` : JSON et MessagePack exacts, version, migration, erreurs qui nomment le champ |
| CORE-13 | Absent | Partiel | `file_watcher.hpp` `FileWatcher` ; `tests/core/file_watcher_tests.cpp` verts sous Linux. **Manque** : preuve sur Windows et macOS (CI) ; interrogation, pas d'API native (G55) |
| TEST-01 | Partiel | Partiel | `tests/core/*.cpp` (83 cas) ; manque la mesure de couverture (G58) |
| A12 / G36 | — | Traité | `Noise()` et `PCGRandom()` supprimés (`static_assert` dans `tests/suites/noise_tests.cpp`) ; la démo tire et journalise sa graine |

Total après M1 : Fait 11, Partiel 44, Absent 94, Incompatible 3 (après M0 : 1 / 47 / 101 / 3).

## Identifiants de `docs/02` touchés par M0

Seul `REPO-01` est `Fait` : un identifiant n'est `Fait` que si tout son critère est exercé, et la CI (qui exerce TEST-01, BLD-02, TEST-02) n'a jamais tourné sur GitHub.

| ID | Avant (audit) | Maintenant | Preuve |
| --- | --- | --- | --- |
| TEST-01 | Partiel (framework maison) | Partiel | `tests/support/test_support.hpp`, `tests/suites/*.cpp` ; `make demo-test` : 118 cas / 647 assertions verts (`docs/BASELINE/tests-M0.txt`) ; manque : exécution en CI, couverture de `core` |
| TEST-02 | Partiel | Partiel | `mk/engine.mk` (`WERROR`, `SANITIZE`) ; build `-Wall -Wextra -Wpedantic -Werror` : 0 avertissement ; `make demo-test SANITIZE=address,undefined` : verts, aucun rapport ASan/UBSan (leaks désactivés) ; manque : clang-tidy / clang-format, CI |
| BLD-02 | Partiel | Partiel | `.github/workflows/ci.yml` (YAML valide ; étapes Linux rejouées localement) ; jamais exécuté sur GitHub |
| TOOL-03 | Absent (P2) | Partiel (**P0**) | `src/Graphics/Screenshot.cpp`, `Renderer::SaveColorPng`, `main --capture` ; 3 captures identiques ; `tools/compare_png.py` (6 tests Python) ; OpenGL seulement |
| TEST-03 | Partiel | Partiel | séquence PCG figée (`noise_tests.cpp`) + image de terrain reproductible ; pas de checksum multi-OS |
| RHI-14 | Absent | Absent | outil de comparaison et image de référence prêts ; pas de test automatisé par backend |
| BLD-01 | Partiel | Partiel | build Linux documenté dans `CLAUDE.md` et `README.md` ; Windows/macOS non vérifiés |
| DOC-01 | Partiel | Partiel | README racine, README par module, `CLAUDE.md` (commandes) ; manquent schéma des modules et `ADD_A_BACKEND.md` |
| REPO-01 | Fait | Fait (confirmé par l'auteur le 2026-11-17) | `sh tools/check-repo.sh` : OK ; 102 tests et journal de démarrage identiques avant/après M00 ; capture reproductible depuis M0 ; l'auteur accepte ces preuves d'identité et l'absence de `third_party/` (rien de copié) |

Total après M0 : Fait 1, Partiel 47, Absent 101, Incompatible 3 (audit initial : 1 / 46 / 102 / 3 ; seul TOOL-03 change, d'Absent à Partiel).

Commandes (Linux) : voir `CLAUDE.md` § Commandes. Démo : `make all-debug && make run`. Tests : `make demo-test`. Contrôles : `make check`.
