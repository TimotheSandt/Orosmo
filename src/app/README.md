# app

Niveau `app` de `tools/layers.json` (entre `sim` et `game`, A79 choix 3, **provisoire, à confirmer par l'auteur**) : ce qui
assemble les modules pour une application. Archive : `libapp.a` (`src/app/`), API publique `include/orosmo/app/`, namespace
`orosmo::app`. Créé en M8 (A79 lot L5) avec le module de jeu ; façade `Application` et rendu des composants de la scène au
lot L13.

Dépend de `sim` (systèmes), `scene` (composants, migration, lecture JSON des champs), `ui` (`ActionRegistry`, `Ui`, police),
`audio` (mixage, carte son, obstacles : API-15), `anim` (`AnimatedModel`, `CrowdRenderer`), `assets` (`ModelLoader`), `renderer` (scène, 2D, lumières, ombres, tonemapping,
instanciation), `rhi` (périphérique), `platform` (`Window`, `DynamicLibrary`) et `core` (`FileWatcher`, `FrameTimer`, `Handle`,
JSON, erreurs, journal).

| En-tête | Rôle |
| --- | --- |
| `game_api.hpp` | Interface C : `extern "C" const OrosmoGameApi *orosmoGameApi()` (`abiVersion`, `name`, `init`, `update`, `onReload`, `shutdown`), `kGameAbiVersion`, `OROSMO_GAME_EXPORT` (exporté en développement, fonction ordinaire avec `OROSMO_GAME_STATIC`) |
| `game_context.hpp` | `GameContext` passé au jeu : `world()`, `simulation()`, `actions()`, `registerComponent` (par nom), `addSystem`, `addAction`, `version()`, `reloading()` ; `GameTargets` |
| `application.hpp` | **L13** `Application` (A75.1) : `create(settings)` (fenêtre, périphérique avec repli Vulkan -> OpenGL, contexte de rendu, `SceneRenderer`, `CanvasRenderer`, ombres et HDR facultatifs, police et `Ui`, `Simulation`, jeu facultatif), `main(argc, argv, settings, setup)` (programme complet), `run`, `frame`, rappels `onUpdate`, `onUi`, `onRender` avec `FrameTime` (delta borné, pas fixe, pas joués : reste d'A75.9), `spawn(composant, transform)`, ressources (`addMesh`, `loadAnimatedModel`, `addAnimatedModel`), accès bas niveau ; `ApplicationSettings`, `parseArguments`, `usage`, `GameSource` (`fromApi`, `fromLibrary`). **L14** : hôte de la vue racine (`setView(vue)`, `views()`, `ApplicationSettings::views`, `ViewHost::update` à chaque image, détruit avant le jeu et l'interface ; bibliothèque de jeu absente en développement : vue liée), `pauseAnimations`, `addMesh(constructeur, matériau)` et `createMaterial` (PBR, récepteur d'ombres), `ApplicationSettings::logFile` et `windowed`. **API-26** : `ApplicationSettings::shaderCache` / `shaderCacheDirectory` (SPIR-V gardés sur disque ; défaut `OROSMO_SHADER_CACHE_DIR`, sinon `<données utilisateur>/Orosmo/shader_cache`) **M10 L7** éclairage précalculé : `ApplicationSettings::bakeLighting` (option `--bake-lighting` : la cuisson de la première scène, puis arrêt une fois le fichier écrit ; erreur si rien n'est cuit après `kBakeStartFrames` images), `bakeLighting(file[, GiBakeSettings])`, `bakingLighting`, `loadBakedLighting(file)` (sans capture ni compute), `clearBakedLighting`. **M10 L7b** : `BakeQuality`, `ApplicationSettings::bakeQuality` (option `--bake-quality low|medium|high`), `bakeSettings(quality)` (réglages de `bakeLighting(file)`) ; avec `ORS_PROGRESS=1`, chaque fichier écrit est annoncé sur la sortie standard (`@@ors baked <ms> <fichier>`, lu par `orosmo bake`). **M10 L7c-7** lightmaps (`src/app/application_lightmaps.hpp`, interne : `detail::LightmapGeometries`, `gatherLightmapContributors`, `prepareLightmapBake`, `runLightmapBake`, `applySceneLightmaps`) : `bakeLighting` cuit aussi les lightmaps des entités `MeshRenderer::contributeGI` (géométrie gardée sur le CPU par `addMesh(constructeur)` quand il a des UV2), à la fin de la cuisson des sondes ou seules s'il n'y a ni grille ni sonde de reflet, dans le même fichier (« OGBL » v2) ; `loadBakedLighting` les applique (`renderer::LightmapFeature`, `applyLightmaps`, empreinte refusée : repli et un avertissement) et pose `MeshRenderer::lightmapIndex` ; `setLightmapSettings` / `lightmapSettings` (qualité de `--bake-quality` : `lightmapQuality(BakeQuality)`, Preview, Medium, High ; `ApplicationSettings::bakeQualityGiven`), `lightmaps()` ; objets triés par empreinte (G1070). **M10 L7d** keyframed bake : `BakedLightPath` (lumière, ligne brisée, `keyframes` ; `validate`, `positionAt`), `pathPosition(points, t)`, `bakeLighting(file, settings, path)` (la lumière posée à chaque keyframe, deux images d'attente, cuisson depuis une grille vide, un fichier par keyframe `renderer::bakedKeyframePath`, chacun annoncé), `loadBakedLighting(file, keyframes)`, `setBakedLightingBlend(t)` / `bakedLightingBlend()` (blend refait avant l'image quand t change), `bakedKeyframes()` ; `LightComponent::bakedPath` (→ `renderer::Light::bakedPath` : pas de violation de mobilité ni d'avertissement G1000 quand elle bouge). Keyframes et lightmaps (G1077) : un keyframed bake ne cuit que les sondes (aucune lightmap préparée, avertissement si des objets contribuent) ; `loadBakedLighting(file, keyframes)` retire les lightmaps lues avant et ignore celles d'un fichier de keyframe. |
| `default_game.hpp` | `defaultGame()` : table liée (`OROSMO_GAME_STATIC`) ou bibliothèque `game` rechargée ; **L14** `defaultViews()` (`.cui` de `<projet>/src`, `make game BUILD_TYPE=<type>`, en développement) et `defaultSettings(titre)` (jeu, vues, validation et journal `logs/log.log` en debug) ; à inclure par le seul fichier qui crée l'application |
| `render_components.hpp` | **L13** composants de rendu définis par le moteur : `MeshRenderer` (**API-26** : `size`, `color` d'instance), `LightComponent`, `CameraComponent`, `AnimatedModelComponent`, mode de dessin `DrawMode` (seul, instancié, foule : A73 point 3) ; ressources par `core::Handle<T>` ; réflexion ; **M10 L5 (REN-43)** : `MeshRenderer::emissiveLighting` et `emissiveShape`, `AnimatedModelComponent::emissiveLighting` (la lueur éclaire les autres objets, A133) **M10 L7** `LightComponent::lightMode` (`LightBakeRole`, champ réfléchi `lightMode` : `realtime`, `mixed`, `baked`) : `mixed` donne la mobilité `Stationary`, `baked` donne `Static` et `ShadowMode::kBaked`. **M10 L7c-7** `MeshRenderer::contributeGI`, `receiveGI` (`ReceiveGI` : `lightmaps`, `lightProbes`), `lightmapScale`, `lightmapResolution` (réfléchis), `lightmapIndex` (état, `kNoLightmap`). |
| `simple.hpp` (`<orosmo/orosmo.hpp>`) | **API-01** couche simple `oro` au-dessus d'`Application` (A100) : `Game` (`addScene<S>(nom)`, `run`, rythme de la physique, ombres ; `attach` / `detach` pour piloter la boucle soi-même) et `Scene` (`start`, `update`, `fixedUpdate`, `stop` ; formes, lumières, caméra, clavier / souris / manette, `changeScene`, `data<T>()`, `showView` / `showMenu`, `Color::random`, `frameStats`, fils `every` / `startThread`, `publish` / `read`) ; `Service` (fil propre), `Monitor` (après la scène, interface au-dessus par `Application::addOverlay`). **API-16 / 17** `Entity` (classe : identifiant du moteur + lien vers sa scène ; réglages chaînés `setShadow(Shadow::Static | ...)`, `setPosition`, `setLod`...), drapeaux `Shadow`, `Group` (`Scene::group(nom)` : réglages communs, l'objet qui choisit l'emporte, `GroupSetting`). **API-22** objets et groupes en fichiers : `Scene::object("props/arbre")`, `Scene::loadGroup("decor", Placement)`, `Group::object`, `Group::setPosition` ; `Game::setAssetFiles` (`AssetFiles::Auto` : JSON en debug et dev, `.asset` en version finale), `Game::setAssetDirectory` / `assetDirectory` ; sur `assets::openObject` / `openGroup`. **API-25** voir ce qui se passe (`src/app/simple_debug.cpp`) : `Scene::objects()` / `objectCount()` / `find(nom)` (publics, lus par un `Monitor`), `ObjectInfo`, `ObjectKind`, `kindName`, `Entity::setName` / `name` ; outils de debug du moteur dans tout `Game` (F12, `setDebugTools`, `setDebugToolsKey`, `debugTools()`), sur `Application::enableDebugTools` / `disableDebugTools` / `debugTools` (ils passent avant l'interface et sont dessinés au-dessus). **API-23** `Scene::physicsStats()` (`PhysicsStats` : pas par seconde, durée d'un pas, pas abandonnés) et `FrameStats::updateMilliseconds` / `drawMilliseconds`. **API-26** formes instanciées : un maillage unité par genre (cube, sphère, plan) et par scène, taille et couleur par instance (`MeshRenderer::size` / `color`, `DrawMode::kInstanced`) : un appel de dessin par genre, ombres comprises ; `Entity::setInstanced(false)` / `Scene::setInstanced` / `instancedOf` (dessin seul) ; préchauffage au début de chaque scène et `Monitor` (`Game::setWarmUp`) ; `FrameStats::drawCalls` / `instances` / `shadowDrawCalls`, ligne « Draw calls » du profileur F12. **API-27** préparer une scène sans figer le jeu (`src/app/simple_prepare.cpp`) : `static void preload(Preload &)` (détecté par `addScene<S>` ; `model`, `object`, `group`, `texture`, `sound`, avec `copies`), `Game::prepareScene` / `sceneProgress` / `dropPreparedScene` / `setPrepareBudget` / `loadStats` (et les mêmes sur `Scene`), `SceneProgress`, `PrepareState`, `LoadStats` : un fil par préparation lit et décode, le fil principal fait les modèles, textures et le préchauffage au début de chaque image dans un budget de temps ; `changeScene` vers une scène en préparation attend (la scène actuelle continue) ; `start` reprend ce qui est préparé (`takePreparation`). **API-28** transitions de scène : `changeScene(nom, SceneChange)` et `WhileLoading` (`Stay` : la scène actuelle continue ; `LoadingScene` : une scène de chargement, `Game::setLoadingScene` ; `StartAnyway` : la scène est faite tout de suite, `virtual loading(progress, dt)` jusqu'à son `start`), `changeSceneWhenReady`, `sceneReady`, `virtual onSceneReady`, `loadingTarget` (`Game::advanceScenes`, `beginChange`, `noticeReady`) ; touche des outils de debug dans une version sans outils : un message une fois. **API-32** `virtual Scene::desyncStart()` (après `start`, même image) : ce qu'elle demande (`model`, `object`, `loadGroup`, forme texturée, `playSound` / `playMusic` d'un fichier) est lu en arrière-plan au fil des appels (`Game::collect`, `desync_`, `startDesync`, `queueDesync`, `deliverPending`) ; entité à place seule remplie à l'arrivée (`Scene::waitFor`, `arrive`, `Game::spawnHere`), réglages rejoués (`Scene::later`), groupe rempli à l'arrivée (`fillGroup`), son joué à l'arrivée, sauté s'il est demandé ailleurs avant ; `ready`, `desyncReady`, `need`, `loadNow`, message de lecture trop tôt (`Scene::early`) ; `--desync-delay` / `--desync-seed` (outils de debug actifs) ; `LoadStats::arrivedLate` / `soundsSkipped` / `loadedNow` (A116). **API-34** `Entity::setActive` / `active`, `Scene::setActive` / `activeOf`, `Group::setActive` / `active`, `GroupSetting::Active`, `ObjectInfo::active` : un objet gardé sans effet (`Scene::applyActive`, `Owned::inactive` : caché par `visible = false`, ce qui coupe aussi l'ombre et l'avance de l'animation dans `SceneRenderSystem::update` ; visibilité demandée gardée à part ; `Game::holdSoundsOf` : sons en pause « tenus », obstacle retiré), rejoué à l'arrivée avec `desyncStart` (`Owned::activeAsked`), marqué « inactive » dans F12 (A119). **API-35** `oro::Random` (suite à soi, mêmes conversions que `random`, `color()`), `Scene::repeat` (le pendant répété d'`after`), `GameBuild` / `Game::build()` (version du jeu lue dans son unité de traduction : `--desync-delay` refusé en version finale) (A120). **API-39** animation d'un modèle (`src/app/simple_animation.cpp`, `simple_animation_impl.hpp`) : `Scene::play(modèle, clip, fondu = 0)` joue **une fois** (rupture : il bouclait ; l'ancienne forme `play(e, clip, loop, speed)` est retirée) et rend `oro::Animation`, réglée par appels chaînés `loop()`, `speed(x)`, `onEnd(code)` / `onEnd(code(AnimationEnd))` appliqués ensemble dans l'image du `play` (`Scene::replay` refait la lecture depuis l'état gardé, `detail::Play::before`) ; `stopAnimation(modèle, nom, fondu)`, `stopAnimations(modèle, fondu)` (pose de repos du modèle, par fondu si demandé), `animation`, `animationTime`, `pauseAnimation` / `resumeAnimation` / `animationPaused` ; `onEnd` dit dans `Game::endAnimations` (après `update` et le choix des niveaux, au plus une image après la fin), oublié avec la scène (`Owned::plays`), au rechargement (`dropAnimationCallbacks`) et à `detach` ; modèle en attente (`desyncStart`) : fait à l'arrivée (`later`) ; niveaux de détail en phase (`Scene::players`, `AnimatedModel::setPlayback`, aussi dans `applyDetails` et `setLod`) (A123 ; manques G830 à G839). **API-39 lot 2** couches (A125) : `playOn(modèle, clip, fondu)` (os que le clip anime, `.bones({...})`), `playOver(modèle, clip, poids, fondu)` (additif), sur la plus petite couche libre à partir de 1 ; `play(...).layer(n)` (ne remplace que la couche `n`) et `.keep("a", "b")` (`play` arrête tout sauf ces clips) ; arrêt par nom sur toute couche ; une couche jouée une fois descend à sa fin ; `animation(modèle, couche)` ; plusieurs lectures par modèle (`detail::Plays::byId`), chaîne refaite avec les lectures suivantes de l'image (`Scene::redo`), lecteur à jour entre niveaux (`detail::stateOf`) (manques G850 à G856). **API-37** charger et calculer en arrière-plan depuis `update` (`src/app/simple_prepare.cpp`, fin du fichier) : `Scene::inBackground(code)` (`desyncStart` à la demande : `Game::collectFrom`, `readCollected`, même fil de lecture et même budget que l'API-32 ; un monitor ou une scène qui ne joue pas : tout de suite) ; `Scene::background(work)` → `Background<T>` (`then`, `onError`), `Job` (`cancel`, `done`, `cancelled`), `Loader` (`model`, `object`, `group`, `texture`, `sound`, `stopRequested` : lit et décode avec `detail::Reader`, le lecteur des préparations), `Loaded` ; `Scene::object` / `model` / `loadGroup` / `use` d'un `Loaded` (`Game::adopt`, `jobSteps`) ; groupe de fils `detail::Background` (`Game::setBackgroundThreads`, 2 par défaut), `then` au début d'une image suivante dans l'ordre des appels (`Game::deliverBackground`), travaux annulés et attendus au départ de la scène, à `detach` et au rechargement (`dropBackground`) ; `LoadStats::backgroundStarted` / `backgroundDone` / `backgroundCancelled` / `backgroundFailed` (A122). **API-38** `after`, `repeat` et `every` rendent un `oro::Timer` (`stop()`, `done()`, `stopped()`, `explicit operator bool` ; état du moteur `detail::TimerState` tenu par l'attente ou le fil d'`every` via `detail::TimerHold`, fini quand il est lâché ; `repeat` / `every` ont une forme `code(const Timer &self)` pour s'arrêter depuis leur code ; `Workers::start` rejoint les fils finis) ; les noms de scène sont ceux des fichiers de préchargement : `Game::checkSceneNames` (à `run`, `attach`, et au rechargement dans `Keeper::takeVersion`) refuse un nom qui n'est pas un nom de fichier sûr et deux noms égaux à la casse près (A124 ; manques G840 à G845). **API-40** lumières, lueur, bloom (A126) : lumière inactive (`LightComponent::enabled`, ignorée par `syncLights` : ni lumière ni ombre ; `Entity::setActive`, aussi par un groupe) ; `Scene::spotLight(position, direction, angle, couleur, force, portée)`, `setSpotAngle`, `setSpotSoftness`, `ObjectKind::SpotLight` ; `Entity::setGlow` / `removeGlow`, `Shape::glow` (`MeshRenderer::glow`, `AnimatedModelComponent::glow`, `renderer::Mesh::setGlow`), clé `material.glow` des fichiers d'objets ; `Game::setBloom(Bloom::Auto|On|Off)` sur `Application::setBloom(BloomMode)` (Auto : seulement quand `SceneRenderStats::glowing` > 0 ; sinon aucune différence d'image) ; à la fin de `desyncStart`, ce que le fichier appris a préparé et qui n'est pas demandé est libéré (`Game::dropUnasked`, G810) (manques G860 à G869). **API-41** animation par défaut et règles (`src/app/simple_animation.cpp`) : couches renumérotées (0 animation par défaut, 1 `play`, 2 et plus `playOn` / `playOver`) ; `setDefaultAnimation` / `defaultAnimation` (`detail::Default`, temps gardé quand un `play` la couvre, reprise par `Scene::resumeDefault`) ; `AnimationEndPose` (`Entity` / `Scene` / `Group::setAnimationEndPose`, `GroupSetting::AnimationEndPose`, clés `defaultAnimation`, `defaultAnimationFade`, `animationEndPose` des `*.object.json`) ; `playWhile` → `PlayRule` (`priority`, `speed`, `stop`, `playing`), demandées dans `Game::endAnimations` après les `onEnd` (`Scene::askRules`), puis fins de la couche 1 réglées (`Scene::settleEnded`) (A127 ; manques G870 à G879). Guide : `site/.../guides/application/api-simple.md` ; **M10 L5 (REN-43)** : `Entity::setEmissiveLighting(bool)` / `emissiveLighting()`, `Glow::emissiveLighting` : un seul choix, la lueur éclaire les autres objets (A133, G930 à G934) **M10 L7** `LightMode` (`Realtime`, `Mixed`, `Baked` : noms de Unity), `Entity::setLightMode`, `Scene::setLightMode`, `Scene::bakedLighting(file)` (relatif : dans `assetDirectory()`), `Game::enableBakedLighting()` / `bakedLighting()` (avant `run` ; ajoute l'éclairage global sans capture ; avec l'éclairage global, les formes sont dessinées seules, G975). **M10 L7b** options de lancement de `Game` pour `orosmo bake` : `--list-scenes` (les noms, puis arrêt ; en debug après le chargement de la bibliothèque de jeu), `--bake-scene <scène>` (`--bake-lighting` donné à l'application, la scène démarrée à la place de la première ; sans fichier déclaré, `Game::checkBakeScene` fait échouer le jeu dès la première image, `@@ors bake-none`) ; `SceneRenderSystem` avertit une fois d'une lumière `Baked` qui bouge sans données chargées (G1000). **M10 L7c-7** lightmaps (noms d'Unity) : `Entity::setContributeGI` (`Shadow::Static` implicite ; maillage propre avec UV2 : `Game::setShapeLightmapped`, `buildShapeMesh(..., lightmapUvs)` ; refusé sur un modèle, G1071), `setReceiveGI(ReceiveGI)`, `setLightmapScale`, `setLightmapResolution`, `contributeGI` ; les mêmes sur `Scene` ; `Group::setContributeGI` (`GroupSetting::ContributeGI`) ; `Scene::lightmapResolution(texels par mètre)` ; `Game::enableBakedLighting(BakedLightingQuality)` (Preview, Medium par défaut, High) et `Game::lightmapSettings()` (`renderer::LightmapSettings`) ; manques G1070 à G1077. **M10 L7d** `Entity::setBakedPath(points, keyframes = 5)` / `Scene::setBakedPath` (une lumière par scène ; posée au début du chemin ; fichiers `salle.k0.oglight`… tirés de `bakedLighting`), `Entity::setPathPosition(t)` / `Scene::setPathPosition` (lumière posée à t, blend des deux keyframes voisines ; ignoré pendant la cuisson). |
| `simple_audio.hpp` (inclus par `simple.hpp`) | **API-15** son de la couche simple : `Sound`, `SoundOptions`, `Loop`, `Mix`, `AfterDestroy`, `Acoustic`, `AcousticShape` ; membres de `Scene` et `Game` (`playSound`, `playSoundAt`, `playSoundOn`, `playMusic`, volumes, catégories, auditeur, obstacles) ; `src/app/simple_audio.cpp` sur le module [`audio`](../audio/README.md). **API-23** sons déclarés (`Sounds`, `SoundDesc`, `WhenFull`, `SoundStats` dans `simple.hpp` ; `static void sounds`, `Game::sounds()`, `soundStats` : anti-répétition dans le temps du jeu et l'espace, plafond de voix, fichiers lus au démarrage de la scène). **API-28** les sons déclarés se jouent par `playSound` / `playSoundAt` / `playSoundOn` (nom déclaré cherché d'abord, sinon fichier ; ni l'un ni l'autre : message une fois), `SoundDesc::maxPerCooldown` (lancements acceptés ensemble dans `cooldown` et `radius`). **API-31** `Sound::onEnd(code)` (fin naturelle seulement) et `Sound::onEnd(code(SoundEnd))` (`Finished` / `Stopped`), appelés sur le fil principal dans `Game::updateAudio` (`endSounds`), oubliés au changement de scène, au rechargement (`dropSoundCallbacks`) et à `detach` |
| `simple_compute.hpp` (inclus par `simple.hpp`) | **API-42** compute shaders de la couche simple (`src/app/simple_compute.cpp`) : `Scene::compute(chemin, defines)` (fichier de `assets/`, `ShaderLibrary` et `PipelineCache` à part dans `detail::ComputeHub`, rechargé à chaud en `GameBuild::Debug`, programme en échec recompilé quand son fichier change), `gpuBuffer<T>`, `gpuImage(l, h, GpuFormat)`, `swap(a, b)` (ressources échangées entre les états : toute copie suit), `Compute::bind` / `set(nom, valeur)` (membres du bloc `push_constant` par réflexion, `rhi::ShaderReflection::pushConstantMembers`) / `params` / `run` / `runOver` ; commandes dans l'ordre des appels, jouées dans `Application::onRender` sur la liste de l'image (avant les passes du graphe) ; `read` asynchrone remis `framesInFlight + 1` images plus tard (`Game::deliverComputeReads`, au début de l'image) ; `Shape::image` (`Game::spawnImageShape`, `spawnWithTexture`, matériau refait après un `swap` : `refreshComputeShapes`) ; `heightPlane` (`SceneRenderer::drawCustom`, `shaders/rhi/simple_height.vert` / `.frag`) ; `addEffect` / `Effect` (fonctionnalité de rendu `oro.effects`, une passe de calcul par effet sur `sceneColor`) ; `computeAvailable` ; libéré à la sortie de la scène (`releaseCompute`), rappels oubliés au rechargement (`dropComputeCallbacks`), poignées gardables par `OROSMO_KEEP` (A128 ; manques G880 à G889). Guide : `site/.../guides/application/calcul-gpu.md` |
| `simple_reload.hpp` (inclus par `simple.hpp`) | **API-29** scènes modifiées en direct (`src/app/simple_reload.cpp`, toujours lié ; `src/app/simple_reload_dev.cpp`, debug et dev seulement) : `OROSMO_SCENES(liste)` (liste des scènes et moniteurs dans `src/game/scenes.cpp`, fonction exportée `orosmoScenes` + `orosmoGameApi` sans état), `SceneList` (`addScene<S>`, `addMonitor<M>`), `projectScenes()` (liste liée avec `OROSMO_GAME_STATIC`, sinon prise de chaque version de la bibliothèque, `make game` du projet), `Game::addScenes`, `setHotReload` (`HotReload::Off` / `Manual` / `Auto` ; `--reload`), `setReloadScene` (`ReloadScene::KeepState` / `Restart` ; `--reload-scene`), `setReloadKey` (F5), `reloadNow`, `reloadStats` (`ReloadStats`) ; valeurs gardées par nom : `OROSMO_KEEP(champs...)`, `oro::Keep` (conversions, valeur par défaut et message sinon, jamais de copie brute), `Scene::reloaded()` ; l'objet est reconstruit à la même place (`Scene::operator new` laisse une marge) quand une vue pointe dedans (`ViewHost::addressesInto`), sinon la scène repart ; fils arrêtés, demandes `onMainThread` retirées ; chaque version gardée chargée jusqu'à la fin du jeu ; erreur de compilation ou bibliothèque refusée : l'ancien code continue, notification (couche `ui::Notifications`) et journal ; commande `reload` de la console F12. `data<T>()` et le tableau trouvent une valeur par le nom et la taille du type (`detail::typeKey`) |
| `simple_learn.hpp` | **API-33, API-36** préchargement appris en jouant (`src/app/simple_learn.cpp`) : en debug et dev, `Game::learnUse` (appelé par `collect`, les niveaux `mesh("fichier")`, `startSound`) note ce que la scène en cours charge dans `start` (et `loading` d'une scène `StartAnyway`) et dans `desyncStart`, dans l'ordre de première utilisation ; rien de `update`, `fixedUpdate` ni des rappels (`learnStarted` ferme la passe à la fin de `startScene`). `learnEnd` relit le fichier de la scène, fusionne (`detail::mergeLearned` : les deux parties sont celles de la passe ; plus d'un tiers de différence ou `relearn` : tout est remplacé, copies comprises ; sinon copies au maximum) et réécrit `assets/preload/<scène>.preload.json` s'il change (format et nom de fichier : `orosmo/assets/preload_asset.hpp`, `docs/FORMATS.md`). La version finale lit `preload/<scène>.preload.asset` (compilé par `orosmo-assets`). `prepareScene` et les transitions attendent la partie `start` (`addLearnedJobs(scene, false)`, `hasToPrepare` via `hasLearnedStart`) ; la partie `desyncStart` suit en arrière-plan (`Preparation::waited`, `Game::setPrepareDesyncBudget`, `seedDesync` au début de la scène). `Game::relearn` / `relearnAll` (`--relearn <scène>|all`, debug seulement), `testScenes` (`--test-scenes`), `testNewScenes` (`--test-new-scenes`, `make release`), `learnedPreload`, `sceneAnalysed`, `scenesNotAnalysed`, `learnedPreloadFile(scène)`, `--check-preload` ; ancien `assets/preload.learned.json` converti une fois (`detail::parseLegacyLearned`) ; fichier d'aucune scène : avertissement. API-38 : le fichier porte le nom lisible de la scène (`checkSceneName`) ; les anciens noms `%XX` sont renommés une fois au démarrage (`renameLegacyFiles`, sources) ou lus en repli (`.preload.asset`, `learnedPreloadFile`) ; chemins par `utf8Path` / `utf8Name`. Réglage `OROSMO_PRELOAD` du `config.mk` du projet (`detail::makeVariable`, `parsePreloadSetting`). Sans GPU pour le fichier et la fusion. Décisions A118, A121 ; manques G780 à G785, G810 à G819 |
| `build_scheduler.hpp` | **API-29** `BuildScheduler` : commande de construction lancée par des sources modifiées (`core::FileWatcher`, extensions choisies, délai d'apaisement de 1 s) ou sur demande (`request`), une seule à la fois (un changement pendant l'une en demande une seule autre), horloge et lancement remplaçables (tests) ; `BuildOutcome`, `buildErrorSummary`. Développement seulement : une version finale ne le lie pas |
| `resource_pool.hpp` | `ResourcePool<T>` : objets possédés désignés par `core::Handle<T>` (génération : une poignée retirée ne retombe jamais sur un autre objet) |
| `scene_render_system.hpp` | `SceneRenderSystem` : `update` (transformations, lecteurs, lumières), `applyCamera`, `dispatch` (skinning hors passe, A75.2), `draw` ; `SceneResources`, `registerRenderComponents`, `SceneRenderStats`. **API-26** : les ombres des entités `kInstanced` sont réunies dans deux `renderer::ObjectSet` (fixes, mobiles ; le fixe n'est refait que si son contenu change) dessinés en un appel instancié par maillage et par vue ; `prepare(maillages)` (préchauffage au prochain `draw`) ; `SceneRenderStats::modelDraws`, `instancedCasters` ; **M10 L5 (REN-43)** : lumières des objets lumineux (`renderer::glowLights`) ajoutées après celles des `LightComponent` à chaque `update`, dans le budget `setEmissiveLightBudget` (32 par défaut) ; `SceneRenderStats::glowLights`, `emissiveReduced`, `emissiveDropped` ; **M10 L8b (G941)** : casters d'ombre par entité (`Impl::castEntity` en `kSingle`, `ensureModelCasters` / `placeModelCasters` par entité et par modèle) : des entités qui partagent un maillage ou un modèle projettent chacune leur ombre, à leur place ; `SceneRenderStats::shadowCasters` compte un caster par entité `kSingle` **M10 L7c-7** : `setLightmaps(feature)` (au dessin d'une entité `kSingle`, `LightmapFeature::assign` de son `lightmapIndex`, sinon `Mesh::clearLightmap`), `lightmapLights` (lumières `Mixed` et `Baked`, rôles et ambiante pour la cuisson). |
| `game_module.hpp` | `GameModule` : `load(settings)` (développement, rechargement à chaud), `fromApi(api, cibles)` (version finale statique), `update(dt)`, `reload()`, `replace(api)` (statique), `stop()`, état (`version`, `failedReloads`, `lastError`, `systems`, `actions`, `components`, `params`, `orphanComponents`, `removeOrphanComponents`, `lastMigrations`, `missingActions`) |
| `params_host.hpp` | Paramètres JSON relus à chaud (GAME-05, L6) : `ParamsFile` (structure décrite + fichier + `FileWatcher`, dernière valeur valide gardée), `ParamsHost<T>` (hôte), `Params<T>` (poignée du jeu), `ParamsSettings` |
| `view_host.hpp` | **L8** UI-08 : `ViewHost` : `setRoot(vue)` (structure `cui::<Vue>` gardée côté hôte), **L14** `setLinkedRoot(vue)` (forme liée même en développement), `update()` à chaque image ; développement (`OROSMO_CUI_RELOADABLE`, défini par le Makefile du projet) : vue retrouvée dans la bibliothèque de jeu (`orosmoCuiView_<Vue>`, `GameModule::findSymbol`, code retenu par `GameModule::retainCode`), `.cui` observés, commande de construction lancée sur un thread, arbre recréé après chaque rechargement avec focus, défilement et sections gardés (`ui::replaceRoot`), échec = ancienne vue + `lastError` + `Ui::notify` ; version finale : `View::build` appelé directement (`view_host.cpp` seul, sans `view_reloader.cpp`) ; `ViewHostSettings` (`game`, `sources`, `buildCommand`, `buildDirectory`, délais, `notify`, `startBuild` : lancement remplaçable, utilisé par les tests) ; pas de reconstruction de l'arbre pendant une construction (version ignorée si elle échoue) ; un premier montage en échec est retenté à la version suivante. **API-29** : `addressesInto` (pointeurs de la vue dans une scène), `keepLibraryViews` (fait lier `mountFromLibrary` dans un exécutable sans vue propre). |

## Façade d'application (L13)

```cpp
#include <orosmo/app/application.hpp>
namespace app = orosmo::app;

int main(int argc, char **argv)
{
    return app::Application::main(argc, argv, {.title = "Cube"}, [](app::Application &a) -> orosmo::core::Result<> {
        auto cube = a.addMesh(orosmo::renderer::MeshBuilder(orosmo::renderer::MeshLayout::kColored).addBox({1, 1, 1}));
        if (!cube) return std::unexpected(cube.error());
        const auto e = a.spawn(app::MeshRenderer{.mesh = *cube});
        a.spawn(app::LightComponent{.type = orosmo::renderer::LightType::kAmbient, .intensity = 0.3f});
        a.spawn(app::LightComponent{.direction = {-0.6f, -0.8f, -0.5f}});
        a.onUpdate([e](app::Application &self, const app::FrameTime &t) {
            self.world().editTransform(e)->rotation *= glm::dquat(glm::dvec3(0.0, t.dt, 0.0));
        });
        return {};
    });
}
```

Ordre d'une image : événements, temps (delta borné ou pas fixe sans fenêtre), jeu (`GameModule::update`), simulation
(`advance`), `onUpdate`, `Ui::update`, `onUi`, système de rendu (`update`, caméra active, `dispatch`), `beginFrame`,
`setCamera`, dessins des composants, `onRender`, `endFrame`, interface, présentation. Options de la ligne de commande :
`--api`, `--strict-backend`, `--headless`, `--size`, `--frames`, `--capture`, `--capture-frames` (`usage`).

Arrêt et erreurs : une erreur de `beginFrame` ou `present` (perte du périphérique) fait échouer `run` (kBusy toléré) ; la
limite implicite sans fenêtre ne coupe pas une capture, et un `--frames` plus petit que `--capture-frames` est un échec. Les
rappels et leurs captures sont libérés avant le module de jeu et le périphérique.

Modes de dessin : `MeshRenderer` `kSingle` (un `drawMesh` par entité) ou `kInstanced` (un dessin instancié par maillage) ;
`AnimatedModelComponent` `kSingle` (lecteur du modèle, avancé une fois par image) ou `kCrowd` (une foule par modèle, clip et
temps par entité, avancés par le jeu). Limites : G350 à G356. Ombres d'une foule (M10 L8c, G199, G940) : chaque membre dont
`castShadows` est vrai (faux par défaut : rien ne change sans le demander) projette par la foule elle-même, source de casters du
plugin d'ombres (`castCrowd` : un élément par membre, sa boîte posée, sa révision) : un dessin instancié par vue, cascades et
lumières locales comprises, redessiné quand la foule s'anime ; un membre à ombre dédiée (`dedicatedRadius` > 0) a son image à lui,
cadrée sur sa pose, sans copie du modèle (`SceneRenderStats::crowdCasters`). Un membre caché (`visible` faux) ne projette rien.

## Écrire un jeu

```cpp
// game/game.cpp — compilé en bibliothèque (make / make debug) ou lié dans l'exécutable (make release, OROSMO_GAME_STATIC)
#include <orosmo/game.hpp> // en-tête léger : interface C, contexte, monde, systèmes, types mathématiques

namespace {
bool init(orosmo::app::GameContext *ctx)
{
    auto spin = ctx->registerComponent<Spin>("Spin");          // par nom ; même disposition au rechargement : données gardées
    if (!spin) return false;
    const auto type = *spin;                                   // capturé par valeur : la copie est tenue par le moteur
    return ctx->addSystem({"spin", orosmo::sim::Phase::kUpdate, 0, [type](orosmo::sim::StepContext &step) {
        step.world.view(type).each([&](orosmo::scene::Entity, Spin &s) { s.angle += s.speed * float(step.dt); });
    }}).has_value();
}
constexpr OrosmoGameApi kApi{orosmo::app::kGameAbiVersion, "my game", &init, nullptr, nullptr, nullptr};
}
OROSMO_GAME_EXPORT const OrosmoGameApi *orosmoGameApi() { return &kApi; }
```

Hôte :

```cpp
#if defined(OROSMO_GAME_STATIC)
auto game = orosmo::app::GameModule::fromApi(orosmoGameApi(), {.simulation = &sim, .actions = &ui.actions()});
#else
auto game = orosmo::app::GameModule::load({.path = exeDir / "game.so", .targets = {.simulation = &sim, .actions = &ui.actions()}});
#endif
// chaque image : game->update(dt); sim.advance(frameDelta);
```

## Règles

- **Règle 13 (GAME-02)** : la bibliothèque n'a aucun état (ni global modifiable, ni `static` local, ni `thread_local`).
  `tools/check_game_static.py` le vérifie sur le binaire (`nm`) : symboles définis en `.data`/`.bss`/`.tdata`/`.tbss` (ELF),
  `.data`/`.bss`/`.tls` (PE), `__DATA,__data|__bss|__common|__thread_*` (Mach-O) refusés ; constantes et tables en lecture seule
  (`constexpr`, `.rodata`, `.data.rel.ro`) permises ; liste blanche des symboles du démarrage C/C++ commentée dans le script (symboles de section COFF ignorés). Un binaire refusé
  est effacé par le Makefile (sinon il resterait « à jour ») ; un échec de `nm` fait échouer le contrôle.
  Lancé par `make check` (auto-test + bibliothèque de test) et après chaque édition de liens de la bibliothèque de test
  (`apps/demo/Makefile`).
- **Enregistrement par nom** : tout passe par `GameContext` ; le module note ce que chaque version a enregistré. Composants
  dans le monde (description copiée, `scene::World::registerComponent`), systèmes dans la `sim::Simulation`, actions dans
  l'`ui::ActionRegistry`. Un nom déjà pris (par l'hôte ou une autre version active) est refusé (`kAlreadyExists`).
- **Rechargement** (développement) : `update` interroge le fichier (`FileWatcher`, `pollInterval`) et recharge
  `settleDelay` après la dernière modification (l'éditeur de liens écrit en plusieurs fois). Séquence : chargement d'une copie
  sous un nom unique ; contrôle de `abiVersion` ; retrait des systèmes et actions de l'ancienne version (copies gardées) ;
  `init` de la nouvelle ; puis `onReload`. Succès : les fonctions de l'ancienne version sont détruites, PUIS sa bibliothèque est
  déchargée et sa copie effacée. Échec (fichier illisible, symbole absent, ABI, `init` faux) : les enregistrements de la nouvelle
  sont détruits, ceux de l'ancienne remis, le monde et le générateur de la simulation remis à leur état d'avant l'`init`
  (copie, G319), la nouvelle déchargée ; `failedReloads`, `lastError`, message au journal.
- **État** : les composants et leurs données restent dans le monde au rechargement et à l'arrêt (GAME-02). Un type que la
  nouvelle version n'enregistre plus est gardé (`orphanComponents`, avertissement ; décision L6 : gardé par défaut,
  `removeOrphanComponents()` le retire sur demande).
- **Migration (GAME-03, L6, A79 choix 4 modifié)** : quand la nouvelle version enregistre un type d'une version précédente avec
  une autre disposition, c'est le **moteur** qui migre (`scene::World::migrateComponent`), à partir des descriptions copiées :
  chaque valeur est écrite par l'ancienne description, puis relue par nom de champ dans la valeur par défaut de la nouvelle.
  Champ ajouté : champs communs copiés, nouveau à sa valeur par défaut (`kCopied`). Champ retiré ou type changé : repli
  sauvegarde/restauration (`kRestored`) : champ retiré ignoré, type changé converti si la valeur JSON se relit, sinon défaut ;
  un avertissement par champ perdu. Compte rendu : `lastMigrations()` et journal. Le type change de génération (anciens
  identifiants refusés). Le monde copié par `switchTo` avant chaque `init` (G319) sert aussi au retour en arrière : si l'`init` échoue après une migration, il est remis
  (données, identifiants, entités) et l'ancienne version reprend avec ses systèmes. Un type de l'hôte n'est jamais migré.
- **Gestionnaires (GAME-04)** : l'interface appelle les actions par nom (`ActionRegistry::bind`, `.onClick(nom)`) ; celles de
  l'ancienne version sont retirées, celles de la nouvelle ajoutées ; après chaque passage réussi, les noms liés mais absents
  (gestionnaire renommé) sont journalisés et rendus par `missingActions()` ; l'appel reste sans effet ni plantage.
- **Paramètres (GAME-05, L6)** : `ctx->registerParams<T>("tuning", "tuning.json")` (chemin relatif à
  `GameTargets::paramsDirectory`) rend un `core::Result<Params<T>>` ; la `Params<T>` qu'il contient se capture par valeur ; le fichier est tenu par le moteur et relu au
  début de chaque `GameModule::update` quand il change : `ParamsFile::poll` interroge le fichier au plus une fois par
  `ParamsSettings::pollInterval` (100 ms par défaut), donc la valeur est lue au plus `pollInterval` après la modification, au
  début du `GameModule::update` qui la détecte (plusieurs images plus tard au besoin), sans compilation. Fichier invalide
  (JSON, type, plage) : dernière valeur valide gardée, `lastError()` et journal. Champ absent : défaut ; inconnu : avertissement.
  Même nom, même fichier, même disposition à la version suivante : même objet. Hôte : `ParamsHost<T>::open(chemin)`, `poll()`.
- **`shutdown`** n'est appelé qu'à l'arrêt définitif (`stop`, destruction), pas au rechargement.
- **Version finale (GAME-07)** : `fromApi` n'utilise pas `DynamicLibrary` (ni `FileWatcher`, sauf pour les paramètres que le
  jeu enregistre, G326) ; tout le rechargement est dans
  `game_reloader.cpp`, objet à part de `libapp.a` que l'éditeur de liens ne prend que si `GameModule::load` est appelé.
  `bin/tests/test_game_static` le prouve (`nm` : ni `platform::DynamicLibrary` ni `GameModule::load`).
- **Ordre de vie** : les cibles survivent au module ; à appeler hors d'un pas de simulation.

## Liaison (A79 L1)

La bibliothèque de jeu n'embarque pas le moteur : `ENGINE_MODULE_CXXFLAGS` (`-fPIC`, `-fno-gnu-unique` avec GCC) et
`engine_module_ldflags` pour elle, `engine_host_ldflags` pour l'exécutable (`tools/engine-sdk/engine.mk`).

## Tests

`tests/app/application_tests.cpp` : suite `app/application` (sans GPU : réserve, ligne de commande, composants sauvegardés) et
`app/application-gpu` (application sans fenêtre = même scène à la main, repli Vulkan -> OpenGL, ordre des rappels et temps,
modes de dessin, ombres et HDR, capture ; ignorée sans périphérique).
`tests/app/game_module_tests.cpp` (`make demo-test-unit`, sans GPU) avec la bibliothèque `tests/app/game_module/game.cpp`
construite en cinq versions (`v1`, `v2`, `v3` : champ ajouté et paramètres, `badabi`, `failinit`), et des tables liées dans
l'exécutable des tests (`replace`) pour le type changé et l'`init` qui échoue après une migration ;
`tests/scene/component_migration_tests.cpp` ; `bin/tests/test_game_static` (version statique, lancé par
`make test`).
**API-29** : `tests/app/simple_reload_tests.cpp` (`app/simple` sans GPU : options, `projectScenes`, `data<T>` par nom ;
`app/simple/gpu` : valeurs gardées, redémarrage, bibliothèque sans scènes ou illisible, compilation en erreur) avec la bibliothèque
de scènes `tests/app/scene_module/scenes.cpp` construite en trois versions (`bin/tests/test_scenes_v1..v3`) ;
`tests/app/build_scheduler_tests.cpp` (`app/build`, délai d'apaisement, fausse horloge et faux compilateur) ;
`tools/e2e_simple_reload.py` dans `make e2e-init` (projet `--simple`, scène modifiée, recompilée et rechargée par le programme).
**API-31** : `oro::random(min, max)` (`simple.hpp`, fonctions libres ; `detail::randomBelow` / `randomBetween` dans
`simple.cpp`, même générateur que `Color::random`), `Scene::after(seconds, code)` (fil principal, temps des pas ;
`Game::runWaits` à la fin de chaque pas), `Sound::onEnd`. Tests : `tests/app/simple_timer_tests.cpp` (`app/simple` sans GPU :
suite d'une graine, premiers nombres figés, bornes, fils ; `app/simple/gpu` : pas d'exécution d'`after`, oubli au changement de
scène, `onEnd` à la fin, raisons, oubli au changement de scène et à `detach`, musique à intervalles aléatoires) et un cas
`API-31` de `tests/app/simple_reload_tests.cpp` (oubli au rechargement, `reloaded()` qui repose une attente).
**API-35** : `oro::Random` (`simple.hpp` ; `detail::randomBelow` / `randomBetween` / `randomColor` prennent le générateur, les
fonctions libres et `Color::random` les appellent sous leur verrou), `Scene::repeat` (`Scene::addWait`, `Wait::every` /
`order`, reposé sur sa grille par `Game::runWaits`, une fois par pas au plus), `GameBuild` / `Game::build()`
(`detail::kGameBuildHere`, liaison interne, argument par défaut des constructeurs de `Game` ; `Game::readDesyncOptions`).
Tests : `tests/app/simple_timer_tests.cpp` (`app/simple` : `Random` contre la suite partagée, indépendance, bornes,
constructeur par défaut ; `app/simple/gpu` : grille de `repeat`, ordre avec `after`, plus court qu'un pas, oubli au changement de
scène, monitor), `simple_build_debug_tests.cpp` / `simple_build_final_tests.cpp` (version lue dans l'unité du jeu, sans GPU),
un cas `API-35` de `simple_desync_tests.cpp` (refus en version finale) et le cas `API-31` de rechargement (`repeat` oublié).
**API-37** : `inBackground`, `background`, `Loader`, `Loaded`, `Job` (voir `simple.hpp`). Tests :
`tests/app/simple_background_tests.cpp` (`app/simple` sans GPU : `Job` et `Loaded` vides, `setBackgroundThreads` ;
`app/simple/gpu`, OpenGL et Vulkan : `inBackground` depuis `update`, dans `start`, avec `need` / `loadNow`, dans un monitor,
avec `--desync-delay` et en quittant la scène ; valeurs dans l'ordre des appels une image plus tard ; la voiture remplacée et
`object` / `group` / `texture` / `sound` lus ; `cancel`, départ de la scène, monitor ; fils bornés ; erreurs, `onError`,
exception, `--desync-delay`) et un cas `API-37` de `tests/app/simple_reload_tests.cpp` (rechargement : travaux annulés, celui
en cours attendu, `reloaded()` qui redemande ; bibliothèque `tests/app/scene_module/`).
**API-42** : compute shaders (voir `simple_compute.hpp`). Tests : `tests/app/simple_compute_tests.cpp` (`app/simple/gpu`, OpenGL
et Vulkan : noyau contre le CPU, paramètres par nom et par structure ; ordre des `run` d'une image et `read` remis une fois
`framesInFlight + 1` images plus tard ; ping-pong ; image du GPU sur une forme et `swap` suivi ; `heightPlane` ; `addEffect` et
`remove` ; programme qui ne compile pas, fichier absent, rechargement à chaud ; l'érosion du guide, shaders lus dans la page,
comparée au CPU), le cas `API-29 (a)` de `tests/app/simple_reload_tests.cpp` (un `GpuBuffer` gardé par `OROSMO_KEEP`, lectures
oubliées au rechargement), `tests/rhi/shader_compiler_tests.cpp` (membres du bloc `push_constant`) et
`tests/assets/asset_build_tests.cpp` (sources GLSL copiées).
**API-38** : `Timer` (voir `simple.hpp`), noms de scène (`Game::checkSceneNames`). Tests : `tests/app/simple_timer_tests.cpp`
(`app/simple/gpu`, OpenGL et Vulkan : `stop()` avant l'heure, après la fin, depuis son code, au même pas, `after` refusé depuis
un fil ; `every` : aucun appel après `stop()`, l'appel en cours fini puis `done()`, arrêt depuis son code ; scène quittée),
`tests/app/simple_reload_tests.cpp` (un `Timer` gardé dans `data<T>()` après un rechargement : fini, `stop()` sans effet),
`tests/app/simple_learn_tests.cpp` (`app/simple` : `run` refuse avant la fenêtre, repli d'un ancien `.preload.asset` ;
`app/simple/gpu` : ancien fichier `%XX` renommé une fois, nom accentué écrit lisible).

## Pour les lots suivants

- **L6** : fait (migration, `missingActions`, paramètres, décision sur les orphelins).
- **L14** : fait (gabarit d'`orosmo init` et tutoriel 3D réécrits avec `Application::main`, `defaultSettings`, `spawn`,
  `onUpdate`/`onUi` et `setView` ; mesure A77 dans `docs/releases/M8.md`).

## Construction incrémentale (GAME-06, L7)

- **`orosmo/game.hpp`** : seul en-tête à inclure dans la bibliothèque de jeu. Il ne tire ni `renderer`, `rhi`, `platform`,
  `ui`, ni `sim::Simulation`, ni `nlohmann/json`, ni `glm/glm.hpp` (`tools/check_headers.py`, `LIGHT_HEADERS`). Les systèmes
  viennent de `sim/system.hpp` (`StepContext::inputs` est une vue ; pour lire le contenu d'une `Input`, inclure
  `sim/simulation.hpp`, plus lourd), les types mathématiques de `core/math_types.hpp`. `game_context.hpp` n'inclut plus
  `sim/simulation.hpp` ; c'est `game_module.hpp` (côté hôte) qui le fait.
- **`make game`** (gabarit, `apps/demo/Makefile`) : ne refait que la bibliothèque ; **`orosmo build --game`** l'appelle.
  Pour un programme `make dev` : `make game BUILD_TYPE=dev`.
  `ccache` est utilisé s'il est dans le `PATH` (`make CCACHE=` pour s'en passer).
- **Mesure** : `make e2e-init` modifie `src/game/game.cpp` d'un programme lancé (`tools/e2e/reload_host.cpp`,
  `tools/e2e_reload.py`), reconstruit et vérifie le code rechargé en moins de `E2E_RELOAD_MAX` secondes (5 par défaut) ;
  valeurs dans `docs/BASELINE/game-reload-M8-L7.txt`.

Limites : `docs/GAPS.md` (G310 à G318, G320 à G326).

Guides du site : `site/src/content/docs/guides/application/facade.md`, `guides/scene/logique-rechargeable.md`,
`guides/interface/rechargement-vues.md` ; architecture : `site/src/content/docs/interne/scene-sim-app.md`. Limite de la façade
notée en L15 : ni outils de debug ni navigation à la manette branchés (G380).
