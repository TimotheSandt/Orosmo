# Jalon « API simple » : jeux écrits avec `oro::Game` et `oro::Scene`

Demandé par l'auteur le 2026-11-28 (A100), hors des jalons numérotés de `docs/05-PLAN_PAR_JALONS.md`. Branche
`milestone/API`, à proposer à `dev`. Fusionné dans `main` par la PR #74 (2026-12-08). Version **`0.8.0`** (proposée le 2026-12-08 : nouvelles fonctions et
changements incompatibles de l'API simple, avant la 1.0 ; PR `chore/version-0.8.0`) ; tag `v0.8.0` et release par l'auteur.

Lots 1 à 4 : PR #54 à #57, fusionnées dans `milestone/API`. Lots 5 à 15 et corrections de revue : PR #67
(`feat/API-15-son`), qui contient les branches des PR #58 à #66 et #68. Lots 16 à 39 et corrections de la CI : PR #70
(`feat/API-28-29-integration`). Lots 40 à 42 : PR #72 (`feat/API-40-41-integration`). Le jalon entre dans `dev` par la
PR #69 (2026-12-07).

## Ce qui change

Une couche au-dessus de la façade `app::Application` : espace de noms `oro`, un seul en-tête `<orosmo/orosmo.hpp>`, un jeu
fait de scènes (une classe, une chargée à la fois). Guide : `site/src/content/docs/guides/application/api-simple.md`.

| Lot | Sujet | Contenu | Cas de test |
| --- | --- | --- | --- |
| 1 | Scènes | `oro::Game`, `oro::Scene`, `fixedUpdate` à rythme réglable, entrées, `data<T>()` ; `Simulation::setStep`, `MeshBuilder::addSphere` | `API-01` (`tests/app/simple_tests.cpp`, `tests/sim/simulation_tests.cpp`) |
| 2 | Services, monitors, fils | `Service`, `Monitor`, `publish` / `read`, fils d'une scène, `Color::random`, `frameStats` | `API-02` |
| 3 | Actions | boutons et axes par scène ou communs, `pressed` / `held` / `released` (noms du lot 30 ; d'abord `started` / `active` / `ended`) / `value`, `bind` | `API-03` |
| 4 | Ombres | `Game::enableShadows`, formes simples qui reçoivent les ombres | `API-04` |
| 5 | Fils et déplacements | `positionOf`, `setPosition`, `parallelFor`, `onMainThread`, refus des appels depuis un fil qui tourne seul | `API-05` (`tests/scene/world_tests.cpp` aussi) |
| 6 | Réglages des ombres | qualité, `setCastShadows`, `setStatic`, cache, résolution et priorité d'une lumière | `API-06` |
| 7 | Exemple complet | `tools/engine-sdk/examples/complet` (menu, deux scènes), livré dans le paquet | `make e2e-init` |
| 8 | Lissage | affichage entre deux pas de physique, `setSmoothing`, `teleport` | `API-08` |
| 9 | Programme de départ | `orosmo init --simple` (`tools/engine-sdk/template-simple`) | `make e2e-init` |
| 10 | Textures et modèles | `Shape::texture`, `model`, `play`, `animations` | `API-10` |
| 11 | Transformations | `scale`, `rotationOf`, `rotate`, `setVisible` | `API-11` |
| 12 | Distance des ombres | `setShadowMaxDistance` par objet, par scène, pour le jeu | `API-12` |
| 13 | Niveaux de détail | `setLod`, `setShadowLod` | `API-13` |
| 14 | Ombres dédiées | `setShadow`, `setShadowImportance`, deux résolutions ; plugin d'ombres et shader récepteur (Vulkan et OpenGL) | `API-14` (`tests/app/simple_tests.cpp`, `tests/renderer/shadow_tests.cpp`) |
| 15 | Son | module `audio` (WAV, MP3, FLAC, OGG, mixeur, carte son, obstacles) et façade (`playSound`, `playSoundAt`, `playSoundOn`, `playMusic`) | `API-15` (`tests/audio/audio_tests.cpp`, `tests/app/simple_sound_tests.cpp`) |
| 16 | Réglages chaînés, drapeaux d'ombre | `oro::Entity` devient une classe (identifiant du moteur + scène, copiable, convertible depuis et vers l'ancien identifiant) : `cube({...}).setShadow(Shadow::Static \| Shadow::Dedicated).setPosition(...)` ; drapeaux `Shadow` (`Cast`, `Receive`, `Static`, `Dynamic`, `Cached`, `Dedicated`, `Hero`...) ; les anciens appels de `Scene` restent (A105, G660, G662) | `API-16` (`tests/app/simple_tests.cpp`) |
| 17 | Groupes | `oro::Group` (`group("decor")`) : créer ou ajouter des objets, réglages communs (ombres, distance, niveaux de détail, visibilité, `move`) ; l'objet qui règle lui-même l'emporte (`inherit`, `unset`) ; `destroy`, `dissolve`, sortie, changement de scène (A105, G661) | `API-17` |
| 18 | Exemple de niveaux de détail | `scenes/balle.hpp` de l'exemple complet : `setLod` (maillage) et `setShadowLod` (ombre) avec des sphères fabriquées par `MeshBuilder`, sans fichier ; réécrit avec la syntaxe chaînée et un groupe | `make e2e-init` |
| 17 bis | Sons de l'exemple | `examples/complet` : rebond de la balle (`playSoundAt`, joué dans `update`, le son n'étant pas permis depuis `parallelFor`) et musique du menu (`playMusic`) ; `res/sons/` (Kenney et isaiah658, CC0, `LICENCES.md`) | `API-17` (`make e2e-init` : construit l'exemple et le lance avec ses sons ; aucun son écouté) |
| 19-21 | Objets et groupes en fichiers | conteneur binaire `core/container.hpp` ; `*.object.json` / `*.group.json` (analyse, erreurs avec le chemin du champ, fusion par champ feuille, groupes imbriqués) ; `.asset` compilé (maillages `.omesh`, textures KTX2, LOD explicites et `autoLod`, glTF embarqué si animé) et sa lecture ; outil `orosmo-assets`, `orosmo build-assets`, `make release` ; guide `site/…/guides/contenus/objets-et-groupes.md` (la façade : lot 22) | `API-19` (`tests/core/container_tests.cpp`, `tests/assets/object_desc_tests.cpp`), `API-20` (`tests/assets/object_asset_tests.cpp`), `API-21` (`tests/assets/asset_build_tests.cpp`, `make e2e-init`) |
| 22 | Objets et groupes en fichiers dans l'API simple | `Scene::object("props/rocher")`, `Scene::loadGroup("rochers", Placement)`, `Group::object`, `Group::setPosition` / `position` ; JSON en debug et dev, `.asset` en version finale (`Game::setAssetFiles`, `setAssetDirectory`, dossier trouvé comme `res/`) ; `defaults` du fichier de groupe = réglages du `Group`, ce que le fichier d'un objet définit l'emporte ; `assets::openObject` / `openGroup` ; champs `own` et `defaults` de l'index d'un groupe compilé ; exemple complet : dossier `assets/` (rochers glTF avec LOD et `autoLod`, borne, groupe) chargé par `scenes/menu.hpp` et `scenes/balle.hpp` ; correction : `make release` compile vraiment `assets/` (A107, G663 à G667) | `API-22` (`tests/assets/object_open_tests.cpp`, `tests/app/simple_tests.cpp`), `make e2e-init` (exemple lancé en debug sur les JSON et en release sur les `.asset`) |
| 23 | Sons déclarés, mesure de la physique, `make exemple` | `static void sounds(Sounds &)` et `game.sounds()` ; `play("rebond")`, `playAt`, `playOn`, `soundStats` ; anti-répétition (`cooldown` dans le temps du jeu, `radius`), `maxVoices` (`WhenFull::StopOldest` / `Refuse`), fichiers lus au démarrage de la scène ; `physicsStats()` (pas par seconde, durée d'un pas, pas abandonnés : `FixedStepper` / `Simulation::droppedSteps`), `FrameStats::updateMilliseconds` / `drawMilliseconds` ; exemple : rebond déclaré, ligne « physique » du compteur ; `make exemple` / `make exemple-run` ; guide : `Shadow::Static` qui bouge (A108, G668 à G670) | `API-23` (`tests/app/simple_declared_sound_tests.cpp`, `tests/core/time_tests.cpp`, `tests/sim/simulation_tests.cpp`, `tests/tools/test_sync_tree.py`), `make exemple` |
| 24 | Objet qui ne reçoit pas d'ombre | `renderer::Mesh::setReceivesShadows` (bit du bloc du modèle) et `renderer::setReceivesShadows(GpuInstance&)` lus par `shadow_receiver.glsl` (cascades, deux résolutions, ombres dédiées, projecteurs ; Vulkan et OpenGL, même pipeline) ; `MeshRenderer` / `AnimatedModelComponent::receiveShadows` ; `Shadow::NoReceive` accepté sur formes et modèles, `GroupSetting::Receive` (l'objet l'emporte, `inherit`, `unset`) ; `shadow.receive` des fichiers d'objet et de groupe, `.asset` compris (A105.15 à A105.18, G660 fermé, G671) | `API-24` (`tests/app/simple_tests.cpp`, `tests/renderer/shadow_tests.cpp`, `tests/renderer/instancing_tests.cpp`, `tests/assets/object_desc_tests.cpp`, `tests/assets/object_open_tests.cpp`) |
| 25 | Voir ce qui se passe : outils de debug et liste des objets | F12 dans tout `oro::Game` (outils du moteur réutilisés : console avec `objects`, `scene`, `quit` ; inspecteurs d'interface et d'entités, les objets nommés y montrent leur nom ; profileur avec la scène et le nombre d'objets), en debug et dev, `Game::setDebugTools`, `setDebugToolsKey` ; `Application::enableDebugTools` ; `Scene::objects()` / `objectCount()` / `find`, `ObjectInfo`, `Entity::setName` ; exemple complet : le compteur montre la scène et ses objets, objets nommés dans `balle.hpp` (A109, G690, G691) | `API-25` (`tests/app/simple_debug_tests.cpp`), `make e2e-init` |
| 26 | Plus de gel, une forme = un appel de dessin | programmes récepteurs d'ombre partagés (`ShadowFeature`) ; cubes, sphères et plans instanciés (maillage unité par genre et par scène, `MeshRenderer::size` / `color`) : un appel par genre, ombres comprises (`ObjectSet` des casters `kInstanced`, chaque instance à sa place) ; `Shadow::Static` en lot instancié figé ; `Entity::setInstanced(false)`, `Scene::setInstanced` / `instancedOf` ; préchauffage (`Game::setWarmUp`, `SceneRenderSystem::prepare`, `InstanceRenderer::preparePipeline`, `ShadowFeature::prepareCasterPipelines`) ; `FrameStats::drawCalls` / `instances` / `shadowDrawCalls`, profileur F12 et compteur de l'exemple ; cache SPIR-V sur disque (`ApplicationSettings::shaderCache`). Ajouter une balle ombrée : 120 à 270 ms → moins de 7 ms ; 100 balles et un sol : 101 appels et 400 appels d'ombre → 2 et 4 (A110, G692 à G698) | `API-26` (`tests/app/simple_instancing_tests.cpp`), `make e2e-init` |
| 27 | Préparer une scène sans figer le jeu | `static void preload(Preload &)` (`model`, `object`, `group`, `texture`, `sound`, `copies`) ; `prepareScene` / `sceneProgress` / `dropPreparedScene` (sur `Game` et `Scene`), `SceneProgress`, `PrepareState`, `Game::setPrepareBudget`, `Game::loadStats` ; un fil lit et décode, le fil principal fait modèles, textures et préchauffage dans un budget par image ; `changeScene` attend une scène en préparation (la scène actuelle continue), puis `start` ne relit rien ; moteur : `assets::decodeTexture`, `TextureCache::provide` ; exemple : le menu prépare la balle et montre la progression ; correction : un modèle sans peau ne charge plus `skin.comp` (A111, G699 à G703) | `API-27` (`tests/app/simple_prepare_tests.cpp`, `tests/assets/texture_loading_tests.cpp`), `make e2e-init` |
| 28 | Réponses de l'auteur : noms des sons, salves de sons, transitions de scène | sons déclarés joués par `playSound("rebond")`, `playSoundAt`, `playSoundOn` (nom déclaré d'abord, sinon fichier ; ni l'un ni l'autre : message une fois ; `play` / `playAt` / `playOn` retirés) ; `SoundDesc::maxPerCooldown` ; `changeScene(nom, SceneChange)`, `WhileLoading` (`Stay`, `LoadingScene`, `StartAnyway`), `Game::setLoadingScene` / `setWhileLoading` / `loadingTarget`, `Scene::loading`, `onSceneReady`, `sceneReady`, `changeSceneWhenReady` ; exemple complet : écran de chargement (`scenes/chargement.hpp`), fin de la collecte en « porte », `maxPerCooldown = 3` ; `make exemple` en debug par défaut, touche des outils dans une version finale : un message ; A110 confirmé | `tests/app/simple_declared_sound_tests.cpp`, `simple_transition_tests.cpp`, `simple_debug_tests.cpp` (`API-28`) ; A112 ; G704 à G707 |
| 29 | Modifier les scènes en direct | scènes et `Monitor` d'un projet de l'API simple dans la bibliothèque de jeu en debug et dev (`OROSMO_SCENES`, `Game::addScenes(oro::projectScenes())`, liées dans l'exécutable en version finale) ; construction lancée par le programme (`make game`, `app::BuildScheduler` : 1 s de calme, une à la fois) ; `--reload auto\|manual\|off` / `Game::setHotReload` (défaut `manual` : F5, commande `reload`, `make game` à la main) ; `--reload-scene keep\|restart` / `Game::setReloadScene` ; valeurs nommées par `OROSMO_KEEP` relues par nom (`oro::Keep`), scène reconstruite à la même place, vues gardées, `Scene::reloaded()` ; erreur de compilation : l'ancien code continue, erreur à l'écran et au journal ; `data<T>()` rangé par nom de type ; `Game::reloadStats` ; modèle `--simple` et exemple complet passés à `src/game/scenes.cpp` (A113, G603 fermé, G720 à G729) | `API-29` (`tests/app/simple_reload_tests.cpp`, `tests/app/build_scheduler_tests.cpp`), `make e2e-init` (`tools/e2e_simple_reload.py`) |
| 30 | Noms des requêtes d'actions | `pressed`, `held`, `released` (anciens `started`, `active`, `ended`, sans alias) ; `Service::released` (A115) | `API-30` |
| 31 | Hasard, attente, fin d'un son | `oro::random(min, max)`, `Scene::after(secondes, code)`, `Sound::onEnd` (`SoundEnd::Finished` / `Stopped`) (A117) | `API-31` |
| 32 | Ce qui peut arriver plus tard | `Scene::desyncStart()` : lu en arrière-plan, objets rendus tout de suite et remplis à l'arrivée ; `ready`, `desyncReady`, `need`, `loadNow` ; `--desync-delay`, `--desync-seed` (debug) (A116) | `API-32` |
| 33 | Préchargement appris | en debug, ce que chaque scène charge est appris et sert à la préparation et aux transitions ; `make test-scenes`, `make release` (A118) | `API-33` |
| 34 | Objet sans effet | `setActive` / `active` sur `Entity`, `Scene` et `Group` (`GroupSetting::Active`) : caché, sans ombre, animation figée, sons tenus, tout gardé (A119) | `API-34` (`tests/app/simple_active_tests.cpp`) |
| 35 | Version finale, `oro::Random`, `repeat` | `GameBuild` (lu par `NDEBUG` dans le `main` du jeu), `oro::Random`, `Scene::repeat` (A120) | `API-35` |
| 36 | Un fichier de préchargement par scène | `assets/preload/<scène>.preload.json`, compilé en `.preload.asset` ; seuls `start` et `desyncStart` appris ; `--relearn`, `Game::relearn` (A121) | `API-36` |
| 37 | Arrière-plan depuis `update` | `inBackground(code)`, `background(travail).then(suite).onError(...)`, `Loader`, `Job::cancel`, `Game::setBackgroundThreads` (A122) | `API-37` |
| 38 | Minuteries et noms des scènes | `after`, `repeat`, `every` rendent un `oro::Timer` (`stop`, `done`, `stopped`) ; fichiers de préchargement au nom lisible de la scène, règles des noms (A124) | `API-38` |
| 39 | Animation | lot 1 : `play(e, clip, fondu)` joue une fois, `.loop()`, `.speed()`, `.onEnd()`, `stopAnimation`, `stopAnimations`, pause ; lot 2 : couches `playOn`, `playOver`, `.layer`, `.keep`, `.bones` ; moteur `anim/layers.hpp` (A123, A125) | `API-39` |
| 40 | Lumières et lueur | lumière inactive (aussi par un groupe), `spotLight`, `setSpotAngle`, `setSpotSoftness`, `setGlow` / `removeGlow`, `Shape::glow`, clé `material.glow`, émission glTF par défaut, bloom automatique (`Game::setBloom`) ; G810 : partie `desyncStart` non demandée libérée (A126) | `API-40` (`tests/app/simple_light_tests.cpp`) |
| 41 | Animation par défaut et `playWhile` | `setDefaultAnimation` (couche 0, mise en pause par `play`, reprise au même temps), `AnimationEndPose`, `playWhile(...).priority(n)`, clés `defaultAnimation`, `animationEndPose` ; couches renumérotées (A127) | `API-41` (`tests/app/simple_animation_default_tests.cpp`) |
| 42 | Compute | `compute`, `gpuBuffer<T>`, `gpuImage`, `swap`, `run` / `runOver`, `read` asynchrone, `Shape::image`, `heightPlane`, `addEffect` ; guide « Calcul sur le GPU » avec une érosion (A128) | `API-42` (`tests/app/simple_compute_tests.cpp`) |

Les noms `API-nn` sont des numéros de lot de ce jalon, pas des identifiants de `docs/02` : aucun état de `docs/02` n'est
modifié ici.

Dernier correctif (G647) : après `Game::detach()` depuis un pas physique, la même application refusait un nouvel `attach`
(`addSystem: a system named oro.fixedUpdate already exists`). Reproduit par un test avant correction ; le système resté
inscrit est maintenant retiré à l'image suivante, ou par le prochain `attach` du même jeu. Limite : un **autre** jeu doit
attendre qu'une image ait passé.

### Ce qui change hors de la façade

- Module neuf `audio` (`libaudio.a`, niveau 1 de `tools/layers.json`, ne dépend que de `core`).
- Dépendance neuve : **miniaudio 0.11.26** (`vcpkg.json` ; Unlicense ou MIT-0). Sur un dépôt déjà installé, relancer
  `~/vcpkg/vcpkg install`. OGG est lu par `stb_vorbis` (paquet `stb`, déjà présent).
- `mk/engine.mk`, paquet du SDK et CMake mis à jour pour `libaudio.a`.
- `docs/01` : le son de base entre dans le périmètre (décision de l'auteur du 2026-11-30).
- Lots 16 à 42 : aucune dépendance neuve. Nouveau cache utilisateur `<données utilisateur>/Orosmo/shader_cache`
  (`OROSMO_SHADER_CACHE_DIR`). `MeshRenderer` reçoit `size`, `color` et `glow` ; `LightComponent` reçoit `enabled`.
- **Ruptures d'API** : lot 30, `started` / `active` / `ended` deviennent `pressed` / `held` / `released` ; lot 39,
  `play(e, clip)` joue une fois et `play(e, clip, loop, speed)` est retiré (`play(e, clip).loop().speed(s)`) ; lot 41,
  couches renumérotées (0 animation par défaut, 1 `play`, 2 et plus `playOn` / `playOver`) ; lot 28, `play` / `playAt` /
  `playOn` des sons deviennent `playSound*`.
- Projets `orosmo init --simple` : la liste des scènes passe dans `src/game/scenes.cpp` (`OROSMO_SCENES`).

## Commande de démo

La démo unique `apps/demo` n'utilise pas l'API simple (elle est inchangée). La démonstration du jalon est le programme de
départ et l'exemple complet :

```bash
make all-debug && make e2e-init     # paquet, outil orosmo, exemple complet et « orosmo init --simple » construits et capturés
```

À la main, avec un moteur installé depuis le paquet (`tools/engine-sdk/examples/complet/README.md`) :

```bash
orosmo init depart --simple && cd depart && make run
# exemple complet : orosmo init exemple && cd exemple && rm -rf src && cp -r <paquet>/examples/complet/src . && make run
```

Lot 23, résultats (Linux, GCC 13, 2026-12-03) : `make -j3 all-debug` sans avertissement ; `make -j3 demo-test-unit` 663 / 663 cas (302 281
assertions) ; suites `app/*` 130 / 130 cas (7 213 assertions), dont les 6 cas `API-23` (586 assertions, OpenGL et Vulkan) ; `make check`
vert ; `python3 -m unittest discover -s tests/tools` vert ; site : `npm run build`, `check-links`, `check-anchors` verts ; `make -j3 e2e-init
E2E_RELOAD_MAX=30` vert ; `make exemple` : 2 min la première fois, **6,6 s** la deuxième (rien recompilé ni relié) ; un fichier de l'exemple
modifié : seul `src/main.cpp` recompilé puis relié (24 s) ; `src/app/simple_audio.cpp` du moteur modifié : `libapp.a` refaite, recopiée, jeu
relié, la chaîne modifiée présente dans le programme (36 s) ; `make exemple-run ARGS="--api opengl --headless --capture ..."` : capture
regardée, ligne « physique : 60/60 pas/s » du compteur affichée. Non vérifié : ASan / UBSan des nouveaux cas, Windows et macOS (G670),
aucun son écouté, scène de la balle non capturée (le programme démarre au menu).

Lot 23 : `make exemple-run ARGS="--api opengl"` construit l'exemple complet comme un projet (`build/exemple/projet`) et le
lance ; le compteur en haut à droite affiche la ligne « physique », la scène de la balle compte les rebonds ignorés.

Pour le son : l'exemple de la section « Son » du guide (aucun des deux programmes ci-dessus ne joue de son).

## Preuves

### État final : clone propre de `dev` après la PR #69 (2026-12-07)

Clone neuf de `dev` à `8efe2806` (« Merge pull request #69 »), depuis GitHub, dans un dossier vide sous `/mnt/data`,
supprimé ensuite. Linux x64, g++ 13.3.0, Intel Arc (Meteor Lake), Mesa 26.1.6, session COSMIC (Wayland). Compilation en
`-j14`, tests lancés à part.

| Commande | Résultat |
| --- | --- |
| `~/vcpkg/vcpkg install` | OK (323 s, archives en cache) |
| `make -j14 all-debug` | OK, aucun avertissement (`-Werror`) |
| `make -j14 demo-test-unit` | 711 / 711 cas |
| suites GPU de `demo-test-gpu` (OpenGL et Vulkan, `platform/window` compris) | 560 / 560 cas |
| `make check` | OK |
| `make cui-test` | OK |
| `make e2e-init E2E_RELOAD_MAX=30` | OK (paquet, moteur en lecture seule, `orosmo init`, exemple complet, `--simple`, rechargement de la vue) |
| `python3 -m unittest discover -s tests/tools` | 47 tests, OK |
| site : `npm ci`, `npm run build`, `check-links`, `check-anchors` | 80 pages, 8 067 liens et 2 474 ancres, aucun cassé |

CI des PR #70, #72 et #69 : verte (Linux x64 build, tests, contrôles et capture ; ASan + UBSan ; TSan ; Linux arm64 ;
Windows MinGW ; macOS arm64 ; site). Sur la PR #69, un premier essai du job Linux arm64 a échoué sur un test de durée
(`API-27 a heavy scene`, 226,4 ms pour une limite de 225,2 ms, image calculée en logiciel ; G646) ; relancé, il est passé.

### Lots 1 à 15 : clone de `feat/API-15-son` (2026-12-01)

Clone neuf de `feat/API-15-son` à `e3905088` (depuis GitHub, dans un dossier vide sous `/mnt/data`, supprimé ensuite),
2026-12-01, Linux x64, g++ 13.3.0, Mesa, Intel (Core Ultra 7 155H), session COSMIC (Wayland, fenêtres pavées
automatiquement). Trois cœurs (`taskset -c 0-2`, `-j3`), machine chargée par d'autres programmes (charge moyenne 6 à 15
pour 6 cœurs). Dépendances : paquets apt déjà installés sur la machine (la commande `apt install` n'a pas été rejouée),
puis `~/vcpkg/vcpkg install` à la racine (archives en cache). Les commits qui suivent `e3905088` ne changent que `docs/`.

| Commande | Résultat |
| --- | --- |
| `~/vcpkg/vcpkg install` | OK (6 s) |
| `make -j3 all-debug` | OK, aucun avertissement (`-Werror`) |
| `make -j3 demo-test` | **échec : 1030 / 1031** (1 ignoré, 385 843 assertions dont 2 en échec) : seul le cas de fenêtre `PLAT-01 … framebuffer size and the cursor` (G648) |
| suite `platform/window` relancée seule | sur Wayland natif : même échec (10 / 11) ; avec `env -u WAYLAND_DISPLAY` (XWayland) : **11 / 11** |
| `bin/tests/test_game_static` (lancé à la main, `make` s'étant arrêté avant) | OK |
| `make check` | OK : `check-repo`, 322 fichiers sans violation de couche, 0 appel d'API graphique hors zone, 148 en-têtes autonomes, déterminisme, `check_game_static` |
| `make -j3 demo-vulkan-check` | OK (images dans la tolérance, validation Vulkan silencieuse) ; porte sur `apps/demo`, pas sur l'API simple |
| `make -j3 e2e-init` (limite de 5 s) | **échec deux fois** : vue `.cui` recréée en 5,73 s puis 6,11 s, au-delà de la limite (rechargement du code : 4,10 s et 3,97 s) ; étapes suivantes non exécutées |
| `make -j3 e2e-init E2E_RELOAD_MAX=10` | **OK** jusqu'au bout (code rechargé en 3,78 s, vue en 5,63 s) ; exemple complet et `--simple` construits, `scene.png` et `ui.png` écrits hors écran (non regardés) |

Sur le temps de la vue : la même machine a mesuré 2,77 s et 3,08 s sur cette branche les 2026-11-30 et 2026-12-01 (runs
`e2e-init` du dossier de travail), et des valeurs de 2,57 à 5,32 s sur des branches antérieures. La charge est la cause
probable ; ce n'est **pas démontré** (pas de mesure à machine libre depuis ce clone).

CI de la PR #67 à `e3905088` : verte (Linux x64 build, tests, contrôles et capture ; ASan + UBSan ; TSan des tests sans
GPU ; Linux arm64 ; Windows MinGW ; macOS arm64 ; site). CodeRabbit : pas de revue de ce commit (« skipping »).

## À confirmer par l'auteur

Choix pris sans réponse de l'auteur ; le détail est dans `docs/QUESTIONS.md`.

- **A100** : `showMenu` (la manette y navigue) distinct de `showView` ; `gamepadNavigation` désactivée par défaut. Espace de
  noms `oro` (validé), écart avec `docs/03` §7.
- **A101** : l'API simple reste une option (`orosmo init --simple`) ; en faire le départ par défaut retirerait la logique
  rechargée à chaud des nouveaux projets.
- **A102** (ombres) : la réserve d'images garde la taille de la qualité (`{.fixed = 4096, .moving = 1024}` donne 2048 / 1024
  en `High`) ; résolution d'une ombre dédiée fixée par la qualité ; sens de `ShadowImportance` (`Hero`, `Normal`, `Minor`
  à 15 m) ; ombres dédiées pour le soleil seulement.
- **A103** (son) : module `audio` à côté de `platform` (le schéma de `docs/03` §1 n'est pas modifié) ; mixage écrit dans le
  module ; nom `playSoundOn` ; un changement de scène arrête aussi les sons d'un `Monitor` ; `setManualSoundRendering`.
- **A104** (proposition) : le point « qualité d'ombre selon l'importance » de M10 est couvert pour l'essentiel par les lots 12
  à 14 ; `docs/05` n'est pas modifié.
- **A107** (lot 22) : noms `object` / `loadGroup` (pas de surcharge de `group`), mode JSON ou `.asset` selon la compilation de
  `libapp`, dossier d'assets cherché comme `res/`, erreur de fichier qui arrête le jeu (comme `model`), groupes imbriqués aplatis.
- **A108** (lot 23) : noms `play` / `playAt` / `playOn` (à côté de `play(modèle, clip)`), `WhenFull::StopOldest` par défaut,
  temps du jeu pour l'anti-répétition, nom de son inconnu non bloquant, mesures de `physicsStats`, `make exemple` sans
  `orosmo install` (recopie par contenu).
- **A110** (lot 26) : taille et couleur dans `MeshRenderer`, maillages unité par scène, formes seules quand des AOV sont
  demandés, préchauffage au début de chaque scène par défaut, formes fixes regroupées (pas fusionnées), cache SPIR-V dans le
  dossier de l'utilisateur activé par défaut, compteurs de `FrameStats`.
- **A111** (lot 27) : noms de `Preload`, un fil par préparation, budget de 4 ms par image, la scène actuelle continue pendant
  l'attente (pas d'écran d'attente), ce qui est préparé gardé jusqu'à la fin de la scène (ou du jeu si jamais lancée), une
  préparation n'arrête jamais le jeu, verrou du premier transcodage KTX2.
- **A113** (lot 29) : rechargement `manual` par défaut (F5), `keep` par défaut, transfert par nom (`OROSMO_KEEP`) jamais
  par copie de mémoire, scène reconstruite à la même place (1,5 fois sa taille réservée), relance avec message sinon, toutes
  les versions de la bibliothèque gardées chargées, `data<T>()` par nom de type, `Service` non rechargés.
- **Lots 28 à 42** : A112, A113, A115 à A128 (`docs/QUESTIONS.md`) ; chaque entrée sépare les décisions de l'auteur des
  choix faits par l'IA. Les plus visibles : préchargement appris (A118, A121), arrière-plan (A122), `Timer` (A124),
  couches et animation par défaut (A125, A127), lumières et bloom (A126), compute (A128 : résultats en float non
  identiques d'un GPU à l'autre, G884).
- **Module `app`** (A79, choix 3, déjà en attente depuis M8) : toute l'API simple y est.
- **Numéro de version** : `0.8.0` proposé (voir l'en-tête) ; `docs/releases` sous le nom `API`.

## Non fait, et pourquoi

| Sujet | État | Manque |
| --- | --- | --- |
| Matériaux PBR complets, sauvegarde d'une scène | passent encore par `app()` | G602 |
| Interface d'un `Monitor` sans entrées (rechargée depuis le lot 29) | non fait | G606 |
| Temps GPU dans `frameStats` | non fait | G607 |
| Garde contre les fils qui tournent seuls | partielle | G608, G610 |
| Niveaux de détail | une copie par objet, `setLod` pour les modèles seulement, bascule nette | G612 à G614 |
| Ombres dédiées et deux résolutions | soleil seulement, cadre fixe, coût GPU non mesuré, bornées par l'atlas | G620 à G623, G626 |
| Son | pas de lecture en continu, pas d'échos, ni Doppler, ni devant / derrière | G640 à G645 |
| Appels de dessin (lot 26) | modèles et formes texturées ni instanciés ni préchauffés, pas d'AOV en instancié, pas de fusion des formes fixes, SPIR-V non compilés au build, pipelines de programmes morts gardés | G692 à G698 |
| Préparer une scène (lot 27) | une étape (un modèle) d'un coup, pipelines des modèles non préchauffés, pas de préparation avant `run` ni des modèles fabriqués par le programme, pas d'écran d'attente fourni, un programme de calcul par modèle à peau | G699 à G703 |
| Modifier les scènes en direct (lot 29) | `Service` non rechargés, types gardés limités, pointeurs des vues vérifiés en partie, versions de la bibliothèque gardées en mémoire, Windows et macOS non vérifiés, `data<T>()` par nom, actions et sons remis, `Monitor` de l'exécutable aveugle aux scènes de la bibliothèque, un seul fichier compilé | G720 à G729 |
| Lots 30 à 39 | préchargement, arrière-plan, minuteries, animation et couches : limites notées | G730 à G856 |
| Lumières et lueur (lot 40) | pas de lumière de surface (jalon M10), la lueur n'éclaire pas les autres objets (REN-43, M10), bloom sans réglage | G860 à G869 |
| Animation par défaut (lot 41) | `playWhile` pour le corps entier seulement, rechargement des règles non testé | G870 à G879 |
| Compute (lot 42) | pas de SPIR-V précompilé en version finale, `heightPlane` sans ombre, résultats float non identiques d'un GPU à l'autre | G880 à G889 |
| Remarques de revue non traitées | notées | G625 |
| Tests liés à l'horloge réelle | peuvent échouer sur une machine très chargée | G646 |
| Partie non rejouable si le rythme de physique change | limite | G600 |
| Gain de la boucle parallèle | non mesuré | G609 |
| Pages du site | guide de l'API simple, `reference/en-tetes` et `interne/couches` citent le module `audio` ; pas de page `interne/` qui lui soit propre ; relecture du site contre le code et build local du site non faits ici (la CI construit le site) | à faire |

## Non prouvé

- **Aucun son n'a été écouté.** Les tests vérifient les échantillons calculés ; sur la carte son réelle, seules l'ouverture
  et la lecture d'un silence ont été essayées (lot 15), et `audio::Device` n'a pas de test automatique (G641).
- **Aucun essai visuel dans une fenêtre** : toutes les preuves de rendu sont hors écran (pixels et captures). Clavier, souris
  et manette réels non essayés : entrées simulées (G604).
- Windows (MinGW) et macOS : par la CI seulement (compilation et tests de cette CI) ; ombres dédiées et son non vérifiés par
  pixels ni sur carte son hors Linux (G624, G641).
- Un seul GPU (Intel, Mesa).
- `make cui-test` et les tests Python n'ont pas été rejoués depuis le clone (la CI de la PR les exécute selon `ci.yml`).
- ASan + UBSan et TSan : par la CI seulement pour ce dernier état.
