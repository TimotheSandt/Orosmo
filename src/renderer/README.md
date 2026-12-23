# renderer

Couche 3 de `docs/03` : ce qui se construit **sur** le RHI. Archive : `librenderer.a` (`src/renderer/`), API publique
`include/orosmo/renderer/`. Dépend de `rhi`, `platform` et `core` seulement. Namespace `orosmo::renderer`.

Schémas (M10 bis L17) : [le chemin d'une image](../../site/src/assets/schemas/image.svg) (passes de `SceneRenderer`) et
[la cuisson de l'éclairage](../../site/src/assets/schemas/cuisson.svg) (sondes et lightmaps, processeur ou GPU).

Sous-lots B3, B4 et B5 de M2 : la **couche de ressources** qui remplace, objet par objet, les anciennes façades à état global (`Buffer`,
`Texture`, `RenderTarget`, `ShaderProgram`, `ShaderLibrary`, `Screenshot`, `GPUTimestampQuery`). Elles **coexistent** avec les anciennes
jusqu'à B4/B5 (les consommateurs `Mesh`, `Sprite`, `Light`, `Renderer*`, texte et interface migrent) ; les anciennes sont supprimées
en B6. Aucune ne se « lie » : tout passe par des handles RHI, des groupes de liaison et des passes explicites.

| En-tête | Rôle |
| --- | --- |
| `gpu_buffer.hpp` | `GpuBuffer` : tampon RAII (`create`, `update`, `read`, `resize`) |
| `batch_arena.hpp` | `BatchArena` : tampon de sommets partagé ; une plage distincte par envoi tant que l'encodeur est le même (deux `render` avant `submit` gardent chacun leurs données sur Vulkan) ; une zone `kUpload` par image en vol (un nouvel encodeur passe à la zone suivante : celle de l'image précédente n'est jamais réécrite) |
| `frame_ring.hpp` | `FrameRing` : anneau de tampons `kUpload`, un par image en vol (`kDefaultFramesInFlight` = `rhi::kDefaultFramesInFlight` = 2, paramètre) ; l'image `n` écrit la zone `n % framesInFlight` ; `alignUp` |
| `texture.hpp` | `Texture` : texture 2D RAII + échantillonneur, mips selon `FilterMode`, `upload`, `resize`, `readback`, `fromFile` (stb, RGBA8, retournée comme l'ancien chargeur ; le retournement est fait ici, le réglage global de stb n'est jamais modifié) |
| `render_target.hpp` | `RenderTarget` : cibles couleur (MRT) + profondeur (lisible ou non), `passDesc` (description de passe), `resize`/`reconfigure` (sans fuite, la cible reste valide si la recréation échoue), `readPixelUInt` / `readPixelRgba8` (origine en haut à gauche) ; un format de profondeur parmi les formats couleur est refusé |
| `shader_library.hpp` | `ShaderLibrary` (explicite, pas de singleton) et `ShaderProgram` : GLSL 450 depuis des fichiers ou des sources, réflexion fusionnée des étages, cache SPIR-V disque, **rechargement à chaud** (`pollHotReload`) : les étages modifiés d'un programme dans un même poll sont validés puis installés ensemble, et si l'un ne compile pas aucun n'est installé (après un échec, la modification suivante recompile tous les étages depuis leurs fichiers) ; un échec reste dans `lastError()` même si un autre programme se recharge dans le même poll ; les fichiers d'un programme libéré (ou d'un chargement en échec) ne sont plus surveillés (`watchedStageCount`). Identifiant de programme unique dans le processus |
| `pipeline_cache.hpp` | `PipelineCache` : un pipeline par (programme, état fixe), reconstruit quand la révision du programme change ; si la nouvelle révision ne se lie pas, l'ancien pipeline est rendu et l'échec gardé dans `lastError()` (pas de nouvel essai pour cette révision) ; `pushConstantSize(pipeline)` donne la taille des push constants de la révision qui l'a construit (c'est elle que `SceneRenderer` envoie) |
| `image.hpp` | `Image` RGBA8 origine en haut, `readImage`, `savePng` / `loadPng`, `compareImages` (tolérance, écart max et moyen) : sert aux captures et aux images de référence (RHI-14, B6) |
| `frame_pacing.hpp` | `FramePacer` : cadence d'images (`kVSync`, `kLimited` à N FPS, `kUnlimited`) changeable à chaud ; ne connaît ni la fenêtre ni le périphérique, l'application lui relie `Device::setVSync` et `Window::setMaxFPS` (les setters ne sont appelés que si leur valeur change). Tests : `tests/renderer/frame_pacing_tests.cpp` |
| `gpu_timer.hpp` | `GpuTimer` : deux horodatages, `isReady` / `elapsed` sans blocage |
| `perf_report.hpp` | **M10 bis L15** : rapport de performance (`--perf-report`). `PerfRecorder` (une `PerfFrame` par image : temps d'image, attente, minuteries GPU actives ; lit `RenderGraph::lastPassTimings`, `Profiler::RecentSamples` et `Device::stats` ; les `warmupFrames` premières images ne comptent pas), `PerfReport` (médiane, 95e centile, min, max et moyenne par `PerfStatistic` : image, travail CPU, draw calls, dispatches, CPU et GPU de chaque passe ; `Device::memoryStats` à la fin), `PerfReportInfo` (programme, scène, API, GPU, pilote, résolution, options), `toJson` (clés dans un ordre fixe, valeurs arrondies à 1e-4 ; deux lancements ne diffèrent que par les valeurs mesurées), `checkPerfReportPath` (chemin vide, dossier ou dossier parent absent : `kInvalidArgument`, avant toute mesure), `writePerfReport`. Tableaux Markdown : `tools/perf_report.py`. Budgets mesurés : `docs/PERF_BUDGETS.md` |

### Couche de scène (B4)

| En-tête | Rôle |
| --- | --- |
| `camera.hpp` | `Camera` : position, orientation, perspective (mêmes formules que l'ancienne), jitter, `data()` = `CameraData` std140 (80 octets) ; `setForward` (direction normalisée, vecteur nul ignoré), `lookAt(cible)`, `forward()` (A75.12, M8-L12b). Aucune entrée, aucun GLFW : le pilotage clavier/souris revient à l'application (G80) |
| `light.hpp` | `Light`, `LightManager` : lumières ambiante, directionnelle, ponctuelle, projecteur (toutes rendues depuis M5, voir REN-05 plus bas) ; SSBO std430 dont la disposition est vérifiée par `static_assert` (`GpuLight` 112 octets depuis REN-42, `GpuLightHeader` 48, table LTC entre les deux, tableau des lumières à `kLightArrayOffset`, offsets des champs) ; le tampon grandit au besoin. Envoi (`packLights`, G1361) : portée calculée une fois (`GpuLight::range`, et `reach` : portée plus demi-diagonale, dans les 32 premiers octets avec le type, la suivante et la position : les boucles des shaders écartent une lumière sans lire le reste, G1421), lumières qui éclairent chaînées par `GpuLight::next` à partir de `GpuLightHeader::first` : ambiantes, directionnelles et lumières locales ombrées, puis les ponctuelles et projecteurs sans ombre (`firstLocal`, G1470), puis les lumières de surface (`firstArea`), celles sans ombre en dernier (`firstUnshadowedArea`, G1400) ; les ponctuelles et projecteurs sans ombre sont aussi rangés par groupes de quatre après la dernière lumière (`appendLightGroups`, `GpuLightGroup`, G1473) : un shader écarte quatre lumières hors de portée d'une lecture ; et les six rectangles d'un pavé lumineux (`glow_light.hpp`) réunis en une seule lumière GPU (`boxLightFromFaces`, type `kGpuBoxLight` = 7, inconnu de `LightType`) ; le rang d'une lumière dans `lights()` et dans le tampon ne change pas. `areaLightShadows()` : une lumière de surface demande une ombre (G1364) ; `unshadowedAreaLightCount()` : combien n'en ont pas, un pavé comptant pour une (G1422) ; `unshadowedLocalLightCount()` : combien de ponctuelles et projecteurs sans ombre (G1470) ; `hadAreaLight()` : une lumière de surface a été ajoutée un jour (G1420) ; `setRealtimeShadows(false)` : aucun plugin d'ombres ne lit ces lumières, aucune n'en a donc (l'application le règle à chaque image d'après `SceneRenderer::drawsRealtimeShadows()`). `light(i)` en lecture seule, `setLight` renvoie kOutOfRange pour un index périmé. Fabriques à descripteur (A75.10, M8-L12b) : `directionalLight(DirectionalLightDesc)`, `pointLight(PointLightDesc)`, `spotLight(SpotLightDesc)` : `direction` = sens de propagation pour tous les types, portée en mètres (atténuation en carré inverse dont `lightRange` vaut la portée), demi-angles en degrés ; `lightDirection(light)` ; les fabriques d'origine restent |
| `area_light.hpp` | **REN-42 (M10 L2)** : lumières de surface `LightType::kRect` et `kDisk`. Fabriques `rectLight(RectLightDesc)` (centre, `direction` = normale de la face qui éclaire, `widthAxis`, `width` × `height` en m, couleur, intensité, portée depuis la surface, `twoSided`) et `diskLight(DiskLightDesc)` (rayon) ; champs `Light::axis`, `halfWidth`, `halfHeight`, `twoSided` (GPU : `GpuLight` 112 octets). Unités : une surface blanche mate reçoit intensité × facteur de forme (une lumière infinie éclaire comme un soleil de même intensité). Éclairage par **Linearly Transformed Cosines** (Heitz et al. 2016) dans `shaders/rhi/area_lights.glsl` (inclus par `mesh.frag`, `mesh_pbr.frag`, `simple_height.frag`) : diffus = intégrale exacte du cosinus sur le polygone coupé à l'horizon, spéculaire GGX = même intégrale après l'inverse de la table `kLtcTable` (32 × 32, `src/renderer/ltc_table.cpp`, générée par `tools/ltc_fit.py`, ajustement réécrit, licence du dépôt) ; un disque est intégré comme un polygone régulier de 16 côtés de même aire. **De loin** (`areaLightFar`, G1363 : distance au carré au-delà de 10 fois la somme des carrés des demi-côtés), l'intégrale est développée au second ordre autour du centre : une division par morceau (un disque, un à trois morceaux d'un rectangle allongé, les faces visibles d'un pavé), écart de 1e-4 au plus pour un facteur de forme, 4e-4 pour le lobe PBR. **Boucle à part** (`OROSMO_AREA_LIGHTS_APART`, G1364) : `mesh.frag` et `mesh_pbr.frag` calculent les lumières de surface sans ombre avant l'éclairage global et les ombres. Celles qui ont une ombre (G1400) : dans la même boucle, juste après les ombres, quand celles-ci sont à demi-résolution et que chaque lumière ombrée a sa voie (`OROSMO_AREA_SHADOWS_READY`) ; sinon dans la boucle commune (`OROSMO_AREA_LIGHTS_COMMON`). Aucune ombrée : définition `OROSMO_AREA_LIGHTS_UNSHADOWED` de `ShadowFeature::shaderDefines`, recalculée quand une lumière de surface demande ou perd son ombre. En forward+, la liste d'un cluster est rangée comme la chaîne, avec un bit par entrée (`kClusterAreaBit`, `kClusterUnshadowedBit`), et la même boucle à part la suit depuis la fin (G1423). **Aucune lumière de surface dans la scène** (`OROSMO_NO_AREA_LIGHTS`, G1420) : leur calcul n'est pas dans les programmes de maillage (1 554 → 305 instructions pour `mesh.frag`, SIMD8 → SIMD16 sur Intel) ; la première ajoutée (`LightManager::hadAreaLight`) les fait recompiler, une fois, `SceneRenderer::keepAreaLights()` d'avance. **À demi-résolution** (G1380, option) : voir « Éclairage à demi-résolution ». `mesh.frag` prend la matrice de son lobe fixe dans un polynôme (`ltcInversePhong16`, G1362). La table est dans le tampon des lumières (entre l'en-tête et le tableau) : aucune liaison de plus (groupes 0 et 1 pleins, A131). Culling du forward+ : sphère (portée + demi-diagonale) et demi-espace devant une lumière à une face (`areaLightTouchesBox`, `light_clusters.comp`). Ombre approchée : projecteur au centre, demi-angle 75° (`kAreaShadowHalfAngle`, `ShadowFeature`). Références CPU : `areaLightPolygon`, `areaLightFormFactor`, `areaLightSpecularIntegral`, `ltcCoefficients`, `ltcIntegrate`, `areaLightWindow`. Tests : `tests/renderer/area_light_tests.cpp`. Limites : G910 à G915 |
| `glow_light.hpp` | **REN-43 (M10 L5)** : objets lumineux qui éclairent. `GlowSource` (forme `GlowShape` : `kPlane`, `kDisk`, `kBox`, `kSphere`, `kAuto`, `kPoint` ; transformation, boîte locale, aire, émission linéaire, deux faces) -> lumières ordinaires : `appendGlowLights` (plan ou disque : une lumière de surface à une face par face émettrice, cube : une par face (réunies en une seule dans le tampon GPU, G1361), sphère et maillage épais : une ponctuelle de même aire, maillage plat : rectangle à deux faces), `glowLights(sources, budget, out)` (une lumière par source d'abord, par puissance décroissante, puis la forme complète, sinon une ponctuelle ; `GlowLightStats`), `glowArea`, `glowPower`, `glowLightCount`, `glowPointLight`. Intensité : l'émission pour une surface (une surface blanche reçoit émission × facteur de forme), `émission × r² / d²` pour une sphère (ponctuelle adoucie, `kGlowPointSoftening`). Pas d'auto-éclairage : lumières à une face posées `kGlowLightOffset` devant la surface, tournées vers l'extérieur ; pas d'ombre, et les ombres des autres lumières ne les arrêtent pas : l'ombre que le soleil donne d'un objet lumineux reçoit sa lumière, autant que sans soleil (vérifié en M10 bis : cas « REN-43 a glowing cube lights the floor in its own sun shadow… » de `tests/app/simple_glow_light_tests.cpp`, G1301). Aides : `Mesh::localArea()` (aire des triangles, calculée par `create`) et `Texture::average()` (couleur moyenne linéaire du niveau 0 envoyé, formats RGBA8). Utilisé par `app::SceneRenderSystem` (`MeshRenderer::emissiveLighting`). Tests : `tests/renderer/glow_light_tests.cpp`. Limites : G930 à G934 ; choix : A133 |
| `mesh.hpp` | `Mesh` : sommets, index (chacun vérifié contre le nombre de sommets), instances optionnelles, attributs décrits par leurs tailles en flottants, transformation (translation, rotations X/Y/Z, échelle, ou matrice donnée par `setModelMatrix` depuis M6) et matrice des normales (inverse transposée, calculée par objet), faces éliminées (`setCullMode`, défaut `kNone`), textures liées (groupe 1), constantes de shader (push constants) |
| `skinned_geometry.hpp` | **G1461** `SkinnedGeometry` : skinning GPU de toutes les copies d'une géométrie. Sommets au repos et influences communs ; chaque personnage a une place (`Output`, `acquire`) dans un tampon de sommets déformés et une palette communs, par blocs dont la taille double ; `dispatch(encodeur, pipelines, skin.comp, places)` : un envoi et un dispatch par suite de places |
| `mesh_pool.hpp` | **G1464** `MeshPool` : maillages de même topologie (disposition, nombre de sommets, index) dans les mêmes tampons, une place par maillage ; `create(device, data)` comme `Mesh::create` ; tenu par les maillages. `Application::addMesh` passe par là |
| `material.hpp` | REN-10 / REN-11 (M6) : `PbrMaterial` (bloc de paramètres std140 + groupe 1 : couleur de base, métal/rugosité, normale, occlusion, émission, bloc à la liaison 5, ombres en 6 et 7 ; **M10 bis L8** : vernis, tissu et parallaxe en 9 à 14, voir « Vernis, tissu et parallaxe »), `PbrDefaults` (textures neutres), `PbrMaterialDesc::features` → `pbrDefines` (variantes par définitions, A48, A71), `instantiate` (instance qui surcharge les paramètres), `setParams`, `rebuild` (nouvel atlas d'ombres) ; `PbrShaderCache` (un programme `mesh_pbr.vert` + `mesh_pbr.frag` par combinaison) ; `kPbrVertexAttributeSizes` (position, normale, uv, tangente, couleur) |
| `ibl.hpp` | REN-13 (M6) : `EquirectImage`, `equirectUv`/`equirectDirection` (−Z au centre, +Y en haut), `ShIrradiance` et `projectEquirect` (harmoniques sphériques d'ordre 2, irradiance / π), `computeBrdfLut` (A, B du split-sum, même BRDF que `pbr.glsl`), `ProbeSet` (16 sondes au plus, poids (1 − d/r)², l'environnement complète), `IblFeature` (plugin : `setEnvironment`, `setIntensity`, `setProbes` ; liaisons de l'image 5 cube préfiltré, 6 table BRDF, 7 bloc `IblBlock`), `iblDefines()` pour un `PbrMaterial` éclairé par l'environnement |
| `bind_group_cache.hpp` | `BindGroupCache` : groupes de liaison qu'une passe décrit à chaque image, gardés tant que leurs entrées ne changent pas (`get`), libérés après `kKeepFrames` images sans servir (`frameEnded`, à la fin de chaque image) ; post-traitements, éclairage global, ombres et repère de la demi-résolution |
| `fullscreen_blit.hpp` | `FullscreenBlit` : copie plein écran par triangle (le RHI n'a pas de commande de blit) ; `draw` respecte le viewport et le ciseau actifs ; `compose` pose une source prémultipliée sur la cible |
| `upscaling.hpp` | extensions de fin d'image : `IUpscaleMode` (avec `initialize`/`shutdown`), `IAdvancedUpscaleMode`, `IPostProcessPass`, `IFrameGenerationMode`, `BilinearBlitUpscaleMode` |
| `dynamic_resolution.hpp` | **REN-20b (M10 bis L4, noyau)** : `DynamicResolution` (contrôleur de résolution dynamique : `create`, `validate`, `setSettings`, `update`, `scale`, `level`, `levelCount`, `scaleOfLevel`, `reset`, `stats`, `setEnabled`, `attachGpuTimer`, `beginFrame` / `endFrame`), `DynamicResolutionSettings` (`targetFrameTimeMs`, `minScale`, `maxScale`, `scaleStep`, `historyFrames`, `headroom`, `cooldownFrames`, `maxStepsDown`, `maxStepsUp`), `DynamicResolutionStats`. Voir « Résolution dynamique » plus bas |
| `taau.hpp` | **REN-20c (M10 bis L13)** : `TaauUpscaleMode` (mode de mise à l'échelle temporel « taau », `IAdvancedUpscaleMode` : historique à la taille de sortie, jitter de Halton selon l'échelle, reprojection, rejet par le mouvement, écrêtage de variance YCoCg, poids selon la distance au centre du pixel de sortie, RCAS facultatif ; `create`, `validate`, `setSettings`, `settings`, `stats`, `lastFrameReset`, `historySize`, `readHistoryInfo`), `TaauSettings`, `TaauStats`, `taauJitterSequenceLength`, `taauSampleOffset`, `taauSampleWeight`, `enableTaau`. Voir « TAAU » plus bas |
| `fsr1.hpp` | **REN-20b (M10 bis L4b)** : `Fsr1UpscaleMode` (mode de mise à l'échelle « fsr1 » : EASU puis RCAS, shaders portés d'AMD FidelityFX FSR1, licence MIT ; `create`, `validate`, `setSettings`, `settings`, `easuConstants`, `constantUpdates`, `intermediate`, `intermediateAllocations`), `Fsr1Settings` (`sharpness` en stops, `sharpen`), `fsr1EasuConstants`, `fsr1RcasSharpness`, `enableFsr1`. Voir « FSR1 » plus bas |
| `scene_renderer.hpp` | `SceneRenderer` : cible de scène, groupe 0 (caméra, lumières, `FrameData`, liaisons 3 à 7 des plugins), pré-passe de profondeur optionnelle (`setDepthPrepass`, REN-04), `beginFrame` / `setCamera` / `drawMesh` (enregistre) / `endFrame` (construit et exécute le graphe de l'image, voir plus bas), plugins (`addFeature`), échelle de rendu, jitter de Halton (seulement pour un mode exécuté ou un plugin qui le demande : `RenderFeature::wantsJitter`, REN-19), historique (les consommateurs lisent l'image PRÉCÉDENTE, `resetHistory` à la première image et après un redimensionnement), vecteurs de mouvement, profondeur lisible. Un mode de mise à l'échelle n'est exécuté que si `upscalingEnabled()` (sinon copie 1:1), il est initialisé avant d'être activé et arrêté quand il est remplacé ; un mode de génération refusé laisse l'actif en place ; `generatedFrame()` expose son image. `abortFrame` ferme une image ouverte sans l'exécuter ; pendant une image, `addFeature` et `setDebugView` sont refusés (kBusy) et `removeFeature` / `removePostProcessPass` différés à sa fin (revue PR #37). Remplace `Renderer` + `Renderer3D` |
| `debug_draw.hpp` | `DebugDraw` (REN-34) : lignes, boîtes, sphères, repères en coordonnées monde ; désactivé par défaut hors debug (chaque appel revient au premier test) ; dessiné par `SceneRenderer::drawDebug` dans la passe de scène, test de profondeur au choix (shaders `debug_line.*` chargés au premier appel) |
| `shaders/rhi/` | `mesh.vert` / `mesh.frag` (éclairage identique à l'ancien), `blit.vert` / `blit.frag` : GLSL 450 (`set`/`binding`, push constants) |

### API simplifiée (M8-L11 : A75.3 à A75.7, A75.15)

Moins de code pour l'usage courant ; les anciennes signatures restent jusqu'à M10 (choix 10 d'A79) et sont encore exercées par les tests.

| En-tête | Rôle |
| --- | --- |
| `render_context.hpp` | `RenderContext` (A75.4) : périphérique, `ShaderLibrary`, `PipelineCache` et dossier des shaders. `RenderContext::create(device, dir)` possède la bibliothèque et le cache ; le constructeur référence des objets existants. Surcharges `create(const RenderContext &, ...)` sur `SceneRenderer`, `CanvasRenderer`, `FullscreenBlit`, `Renderer2D`, `InstanceRenderer`, `TransparentFeature`, `ShadowFeature`, `ForwardPlusLighting` (et `enableForwardPlus`), `IblFeature`, `GpuDrivenFeature` (et `enableGpuDriven`), `PostContext`, `SceneView`, `ViewsFeature`, `Layer2DFeature`, `PbrShaderCache`, `anim::SkinnedModel`, `anim::CrowdRenderer` |
| `mesh_builder.hpp` | `MeshBuilder` (A75.5) : sommets (`MeshVertex` : position, normale, uv, couleur), triangles, quadrilatères, `addBox`, `addPlane`, `addSphere` ; UV2 analytiques sur demande (`enableLightmapUvs`, M10 L7c-1, plus bas) ; disposition `MeshLayout::kPbr` (tangentes calculées, `computeTangents` : Gram-Schmidt, signe glTF) ou `kColored` (programme par défaut de la scène) ; `build` → `MeshData`, `create` → `Mesh` |
| `scene_renderer.hpp` | `shaderDefines()` (définitions des plugins, `RenderFeature::shaderDefines`, puis des AOV actifs) et `revision()` (A75.3) ; `drawMesh(Mesh &)` sans caméra et `setWireframe` (A75.6) ; `drawMesh(Mesh &)` résout le programme au dessin quand le maillage n'en impose pas (l'ancienne `drawMesh(mesh, camera)` exige toujours `setProgram`) : celui du matériau (`PbrShaderCache` interne) ou `mesh.vert`/`mesh.frag` pour la disposition kColored, compilés avec `shaderDefines()` et recompilés à la révision suivante (lue à `beginFrame`) ; `endFrame(rhi::TextureHandle)` lit format et taille de la sortie (A75.7) |
| `scene_renderer.hpp`, `mesh.hpp` | **G1462** dessins regroupés (`scene_renderer_merge.cpp`) : à partir de 8 dessins opaques qui ne diffèrent que par leur bloc du modèle et leur premier sommet (`Mesh::vertexOffset`), un seul dessin à instances par passe s'ils ont les mêmes sommets, sinon une commande par dessin sans rien relier entre elles ; leurs blocs sont lus en table dans l'anneau de l'image (variante `OROSMO_DRAW_TABLE` de `mesh.vert`, `mesh_textured.vert`, `mesh_pbr.vert`, compilée au premier regroupement par `ShaderLibrary::variant`). `setDrawMerging`, `mergedDrawCount`. **Tout code qui dessine un maillage lui-même donne `mesh.vertexOffset()` à `drawIndexed`** (tampons partagés : `Mesh::share`, `setVertexSource`, `MeshPool`) |
| `scene_renderer.hpp`, `mesh.hpp`, `state_order.hpp` | **G1480 à G1483** beaucoup d'objets avec les ombres et l'éclairage global. `Mesh::vertexBounds` : boîte des sommets tels qu'ils sont dessinés ; pour des sommets déformés, celle que donne qui les écrit (`setDeformedBounds` : `anim::SkinnedModel`, d'après la palette de `SkinnedGeometry::Output`), vide si elle est inconnue (`updateVertices`). `SceneRenderer::setFrustumCulling` (allumé), `culledDrawCount` : les dessins hors du champ de la caméra ne sont joués ni dans la pré-passe ni dans la scène, seulement avec un vertex shader du moteur (`ShaderProgram::vertexFile`) ; les plugins gardent toute la géométrie. `FrameResources::modelTable` : les tranches des modèles en table, pour un plugin qui rejoue la géométrie. `StateOrder` : dessins rangés par état, en temps linéaire |
| `mesh.hpp` | `Mesh::setMaterial(std::shared_ptr<PbrMaterial>)` (A75.5) : le maillage garde le matériau vivant, suit son groupe 1 (même après `PbrMaterial::rebuild`), règle les faces éliminées (`kBack`, `kNone` en double face : A75.15) et le mode de fusion des AOV. Défaut `setCullMode` inchangé (`kNone`) pour l'existant ; `assets::RenderModel` met `kBack` depuis M6 |
| `forward_plus.hpp` | `ForwardPlusLighting::shaderDefines()` renvoie `forwardPlusDefines()` : la variante forward+ n'est plus propagée à la main |

Exemple (cube PBR, sans programme ni groupe à relier) :

```cpp
auto context = rd::RenderContext::create(*device, shaderDir);
auto scene = rd::SceneRenderer::create(*context);
auto cube = rd::MeshBuilder().addBox({0.5f, 0.5f, 0.5f}).create(*device);
cube->setMaterial(*rd::PbrMaterial::create(*device, desc, *rd::PbrDefaults::create(*device)));
// image : beginFrame, setCamera, drawMesh(*cube), endFrame(backbuffer)
```

Tests : `tests/renderer/render_api_tests.cpp` (suites `renderer/render-api`, `renderer/mesh-builder`).

### Graphe de passes, plugins et données par image (M5 : REN-01, REN-03)

| En-tête | Rôle |
| --- | --- |
| `render_graph.hpp` | `RenderGraph` : ressources nommées (textures et tampons, importés ou transitoires), passes `kRaster` (le graphe ouvre la passe de rendu sur les attachements déclarés) ou `kGeneric` (la passe enregistre ce qu'elle veut), ordre déduit, passes inutiles écartées, cycle refusé (`compile` : kInvalidArgument avec le chemin des passes), graphe compilé réexécuté sans recompilation (`compileCount`) et ressource importée remplacée en place (`setImportedTexture`, `setImportedBuffer`, A61 C), réserve de transitoires (réutilisées d'une image à l'autre, partagées entre ressources de vies disjointes et de même description, libérées après `kTransientKeepFrames` images sans usage), une mesure du `Profiler` par passe exécutée (`RenderGraph/<passe>`, clé précalculée par passe, minuterie GPU si un `ProfilerGpuTimerFactory` est installé avec l'encodeur de l'image) ; temps CPU d'enregistrement de chaque passe de la dernière exécution, `lastPassTimings()` (M10 bis L15), groupe de débogage par passe (RenderDoc). Les barrières restent au RHI |
| `render_feature.hpp` | `RenderFeature` (plugin : `supports`, `prepare(FrameData)`, `declarePasses(RenderGraphBuilder&)`, `passSignature()` pour le graphe gardé, A61 C, avec `mixPassSignature`) et `RenderGraphBuilder` (graphe de l'image + ressources connues : `sceneColor`, `sceneDepth`, `motionVectors`, `output`, tailles ; `addSceneInput` pour une texture ou un tampon ; `addFrameBinding` : liaison 3 à 7 ajoutée au groupe 0 de l'image) |
| `frame_data.hpp` | `FrameData` (docs/03 §10, std140, 640 octets, `static_assert` sur tailles et offsets), `FrameEnvironment`, `splitDouble`, `frameNoiseSeed` ; côté GLSL : `shaders/rhi/frame_data.glsl` (`#include "frame_data.glsl"`, groupe 0 binding 2) |

**Règles de dépendance** (par ressource ; l'ordre de déclaration ne compte qu'entre les accès à une même ressource) :

- les écrivains d'une ressource (`write`, `writeColor`, `writeDepth` ; une passe qui lit et écrit est un écrivain) s'exécutent dans
  leur ordre de déclaration ; un écrivain ne **dépend** du précédent (qui est alors gardé avec lui) que s'il consomme l'ancien contenu :
  attachement en `kLoad`, `write` générique (écriture partielle possible) ou lecture dans la même passe. Un attachement en `kClear` ou
  `kDontCare` ne fait qu'ordonner : la passe dont le résultat est entièrement écrasé est écartée si rien d'autre ne la lit ;
- `read` voit la version laissée par le dernier écrivain déclaré **avant** la passe, et l'écrivain suivant attend cette passe
  (écriture après lecture) ; sans écrivain déclaré avant elle, la passe voit le contenu **final** ;
- `readFinal` voit toujours le contenu final (après tous les écrivains de l'image, même déclarés plus tard) ;
- une ressource importée sans écrivain est lue telle quelle (contenu d'avant l'image) ; une ressource **transitoire** lue sans
  producteur (aucun écrivain, ou premier attachement en `kLoad`) par une passe gardée est refusée par `compile` (kInvalidArgument :
  son contenu serait indéfini).

Sont gardées : les passes à effet de bord (`sideEffect`), celles qui écrivent une ressource importée, et tout ce dont elles consomment
les données (une écriture après lecture ordonne sans garder le lecteur). À égalité, l'ordre de déclaration est conservé. Un cycle est
refusé par `compile` avec le chemin des passes. À l'exécution, une passe en erreur arrête l'image : l'erreur rendue par la passe, ou
sinon la première commande refusée par l'encodeur pendant la passe (`CommandEncoder::error`), est rendue préfixée du nom de la passe.

**API en bref** (entrées et sorties d'une passe) :

```cpp
RenderGraph &graph = builder.graph();                                       // dans RenderFeature::declarePasses
const RgTexture scene = builder.resources().sceneColor;                     // ressource importée par le renderer
const RgTexture bright = graph.createTexture("bloom.bright", {.format = rhi::Format::kRGBA16Float,
                                                               .size = builder.resources().renderSize}); // transitoire
graph.addPass("bloom.extract", PassType::kRaster, [=](RenderPassContext &ctx) -> core::Result<> {
         ctx.encoder().setBindGroup(0, ctx.frame()->group);                 // groupe 0 : caméra, lumières, FrameData
         /* lier ctx.texture(scene) au groupe 1, dessiner un triangle plein écran */ return {};
     })
    .read(scene)                 // entrée : la scène telle qu'elle est à ce point de la déclaration
    .writeColor(bright);         // sortie : attachement (le graphe ouvre et referme la passe de rendu)
graph.addPass("bloom.apply", PassType::kGeneric, applyFn).read(bright).write(scene); // réécrit la scène
```

Une passe `kGeneric` enregistre ce qu'elle veut (ses propres passes de rendu, compute, copies) et déclare ses accès par `read` /
`write` ; `ctx.texture(h)` / `ctx.buffer(h)` donnent la ressource GPU, `ctx.desc(h)` sa description. Les usages d'une texture
transitoire sont déduits des accès (attachement : `kRenderTarget`, lecture : `kSampled`) ; un accès en stockage ou en copie doit être
déclaré dans `RgTextureDesc::usage`. `findTexture(nom)` retrouve une ressource déclarée par une autre passe (ex. un AOV, REN-21).

**Image de `SceneRenderer`.** `endFrame` déclare, dans cet ordre : `depth-prepass` (seulement avec `setDepthPrepass(true)`, REN-04), `scene` (raster : couleur, vecteurs de mouvement, profondeur ; joue
les dessins enregistrés), `upscale` (mode actif, ou copie 1:1), `frame-generation`, `history` (historique en double tampon : lecture
de l'image précédente dans l'un, copie de la courante dans l'autre), puis les passes des plugins, dans l'ordre d'enregistrement, et
enfin `post.<nom>` (un par `IPostProcessPass`) : déclarés après les plugins, les post-traitements voient la passe principale complète
(3D opaque, transparents, 2D du monde : docs/03 §11) ; `upscale`, `frame-generation` et `history` lisent la scène avec `readFinal`,
donc après eux. Groupe 0 de toute passe : `ctx.frame()->group` (caméra 0, lumières 1, `FrameData` 2).
Comme les dessins sont joués à `endFrame`, les tampons d'un maillage dessiné doivent rester valides jusque-là ; les constantes, le
pipeline et la transformation sont résolus à `drawMesh`, les segments de debug copiés à `drawDebug`. La transformation de chaque dessin
est copiée dans sa propre **tranche** (`recordModelSlice` : bloc `ModelBlock` de 224 octets depuis M10 L7c-6, pas `minUniformAlignment`, un tampon
envoyé une fois par image, groupe 2 lié avec un décalage dynamique, `FrameResources::modelGroup`) : un maillage dessiné (ou déposé
dans `TransparentFeature`) plusieurs fois dans l'image garde chaque pose.

**Données par image : anneau par image en vol (perf M5, option B).** `FrameData`, la caméra, les tranches du modèle et les lignes de
debug de l'image partent dans **une seule** écriture (`updateBuffer`), à `endFrame`, dans la zone `frameSerial() % framesInFlight()`
d'un `FrameRing` (tampons `rhi::MemoryKind::kUpload`, usage uniforme + sommets) : `[FrameData à 0][CameraData][tranches][lignes]`.
La zone réécrite a été lue `framesInFlight` images plus tôt : le RHI (`beginFrame` / `present`) a attendu cette image, aucune plage
lue par une image en vol n'est réécrite. `SceneRendererConfig::framesInFlight` règle la profondeur : 0 (défaut, A61 G) prend celle
du périphérique (`rhi::Device::framesInFlight`, 2 par défaut, réglable de 1 à 3) ; une valeur plus petite est refusée
(kInvalidArgument). `Renderer2D` et `CanvasRenderer` font de même pour leur `BatchArena` ; un groupe 0 et un groupe 2 par zone (le tampon change d'une zone à l'autre). `setCamera` ne fait plus que garder les
données (envoyées à `endFrame` ; la dernière caméra sert aux images suivantes). `FrameResources::buffer` est le tampon de la zone
de l'image (FrameData à l'offset 0) : il change d'une image à l'autre. Mesures et compteurs : rapport perf M5 ; tests
`tests/renderer/frame_ring_tests.cpp` (suite `renderer/frame-ring`).

**Règle pour `Mesh::uploadTransform`** (API publique, gardée). `drawMesh` et `TransparentFeature::submit` appellent
`Mesh::prepareTransform` : le bloc du modèle est calculé côté CPU (`modelBlock()`) et copié dans la tranche de l'image ; le tampon
propre du maillage (`modelGroup()`) n'est **plus réécrit à chaque dessin**. Un appelant qui lie lui-même `modelGroup()` (groupe 2
sans décalage) doit appeler `uploadTransform` (qui fait `prepareTransform` puis écrit le tampon seulement si le bloc a changé depuis
le dernier envoi) avant de dessiner, comme avant ; mais cette écriture vise un tampon qu'une image en vol peut lire (copie ordonnée :
`glBufferSubData` en OpenGL, transfert en Vulkan). Le chemin rapide est la tranche : `SceneRenderer::recordModelSlice` + le groupe
`FrameResources::modelGroup` avec le décalage rendu.

Cycle de vie : `beginFrame` (enregistrement) → `endFrame` (exécution : `beginFrame` y est refusé, par exemple depuis un `drawCustom`)
→ disponible, après le nettoyage, que l'image réussisse ou non : dessins et tranches vidés, `RenderFeature::frameEnded` de chaque
plugin (dépôts des transparents, placements des vues). L'historique temporel n'est publié comme « image précédente » que si la copie
et le graphe entier réussissent ; un échec l'invalide (réinitialisation signalée à l'image suivante). Avec des liaisons de plugins au
groupe 0 (clusters du forward+), tous les dessins de l'image doivent utiliser le `LightManager` actif à `endFrame` : sinon
`endFrame` refuse l'image (kUnsupported) au lieu de lire les clusters d'autres lumières.

**Graphe gardé d'une image à l'autre (A61 C, M8).** `endFrame` ne redéclare le graphe que si sa structure peut avoir changé : clé
`GraphKey` (révision des plugins et post-traitements, modes de mise à l'échelle et de génération, format et taille de sortie,
taille de rendu, format de scène, AOV, profondeur, scène dans la sortie, pré-passe, options d'effacement, vue de debug, historique,
et `RenderFeature::passSignature()` de chaque plugin, lue après son `prepare`). Clé égale à l'image précédente : le graphe compilé
resert tel quel, ses ressources importées (sortie, cible de scène, AOV, profondeur, historique en double tampon) reçoivent les
ressources GPU de l'image (`RenderGraph::setImportedTexture`), les liaisons du groupe 0 des plugins sont reprises, et les passes du
renderer lisent les valeurs de l'image à l'exécution (`passOutput_`, historique). Un plugin sans signature (`std::nullopt`, défaut,
plugins d'avant M8), une image en échec, `setRenderGraphCaching(false)` (`SceneRendererConfig::cacheRenderGraph`) : graphe
reconstruit. `prepare` de chaque plugin est appelé à chaque image, tous avant les `declarePasses` d'une reconstruction. Plugins du
moteur avec signature : ombres, forward+, IBL, éclairage global, couche 2D, transparents, vue de debug des AOV, bloom, tonemap,
étalonnage, vignettage, réflexions écran (`PostEffect::declareSignature` : tout ce que `declare` copie dans ses passes), et tout effet
éteint ; aussi FXAA et SMAA (G1433), exposition automatique, profondeur de champ et flou de mouvement (G1440, G1441, G1444), TAA (G1490 :
`RenderFeature::refreshPasses` remet les textures de son historique, qui alternent) ; sans (reconstruit à chaque image tant qu'il est
allumé, G340) : GPU-driven, vues. Compteurs : `graphBuildCount()`, `graphReused()`, `RenderGraph::compileCount()`.
Tests : `tests/renderer/graph_cache_tests.cpp` (suites `renderer/graph-cache`, `renderer/frames-in-flight`) et le cas A61 C de
`render_graph_tests.cpp`.

**Ajouter une passe d'ombre (REN-06 à 08).** C'est ce que fait `ShadowFeature` (voir « Ombres » plus bas) : atlas persistant importé
(`graph.importTexture`), passes `kGeneric` qui l'écrivent, puis `builder.addSceneInput(atlas)` : elles s'exécutent avant `scene` et ne
sont jamais écartées ; l'atlas est lié au groupe 1 des matériaux qui le lisent. Ni le graphe, ni le renderer, ni les backends n'ont changé.

**Ajouter un post-traitement ou un effet HDR (REN-17 à 19, REN-21 ; exemples réels : section « HDR et post-traitements »).** Un plugin qui lit `resources().sceneColor` avec `read` (et
`sceneDepth`, `motionVectors` au besoin), écrit le résultat dans `builder.nextSceneColor(format)`, puis appelle
`builder.replaceSceneColor()` (G1341) : les plugins suivants, la mise à l'échelle et l'historique lisent cette texture, sans recopie. Les
deux couleurs de la cible de scène alternent (`RenderTarget::alternateColor`), `sceneTarget().color(0)` est toujours l'image finie ; la
seconde n'existe que si un effet s'en sert. `nextSceneColor` est invalide si la scène n'a pas ce format : écrire alors une texture
transitoire, puis une passe qui la réécrit dans `sceneColor` (`write`) ; `PostEffect::sceneOutput` et `declareCopyToScene` font les deux
cas. Un effet qui complète la scène la réécrit simplement (`writeColor` en `kLoad`). Dans tous les cas, il s'exécute après `scene` et avant `upscale`, `frame-generation` et `history`, qui lisent la scène avec `readFinal` bien qu'elles
soient déclarées avant les plugins. Pour écrire **après** la mise à l'échelle (interface, superpositions), une passe qui écrit
`resources().output` : les écrivains de la sortie suivent leur ordre de déclaration, et les plugins sont déclarés après `upscale`.
C'est ainsi que la démo branche l'interface (`CanvasRenderer`) et la présentation (`apps/demo/src/demo_game/frame_overlay.hpp`,
`demo::FrameOverlay`, passes `ui` et `present`). Perf M5 : la sortie donnée à `endFrame` peut être directement le backbuffer
(`Device::beginFrame`) ; la démo le fait quand rien ne relit l'image composée (pas de capture à cette image) et que la vue a la taille
et le format du backbuffer : la copie 1:1 `upscale` y écrit, l'interface s'y pose, sans cible intermédiaire ni passe `present` (une
copie plein écran de moins par image). Sinon (capture : `ui.png` lit la cible `composed` ; vue étirée), le chemin d'avant.
A63 : `setRenderIntoOutput(true)` (désactivé par défaut) supprime aussi la copie `upscale` 1:1 — la passe `scene` dessine dans la
sortie, qui devient la couleur de scène du graphe — quand rien d'autre n'a besoin de la cible de scène (pas de mise à l'échelle ni
de mode, d'historique, de génération d'images, de post-traitement ni d'AOV, sortie de même format et taille) ; `renderedIntoOutput()`
dit si la dernière image l'a fait. Pas sur le framebuffer de fenêtre OpenGL (il refuse la profondeur de la scène). La démo l'active
en Vulkan et sans fenêtre, hors capture ; `app::Application` toujours, sauf pour l'image de `--capture`. **Dernier effet droit dans la
sortie** (G1344) : avec un post-traitement et la même option, le dernier effet écrit la sortie lui-même, à la place de `upscale`, s'il
sait le faire (`RenderFeature::canPresentScene`, `presentScene` ; aujourd'hui `TonemapFeature`, `FxaaFeature`, `SmaaFeature`). Le renderer déclare pour lui une passe
raster à son nom, avant les plugins (les superpositions passent donc après), et l'effet y ajoute ses lectures
(`RenderGraphBuilder::presentPass`). Mêmes conditions que ci-dessus, mais tout format de sortie et AOV permis, et aucun plugin enregistré
après l'effet ne touche à la scène (`RenderFeature::leavesSceneColor`, faux par défaut : prudent). **Étapes par pixel** (G1442) : un effet
qui ne fait que transformer la couleur de chaque pixel (`RenderFeature::pixelStage` : étalonnage, vignettage) est appliqué dans la passe de
l'effet qui le précède si celui-ci les prend (`takesPixelStages` : tonemapping) et qu'aucun plugin placé entre les deux ne touche à la scène.
Il ne déclare alors aucune passe, et le tonemapping peut toujours écrire droit dans la sortie. Ordre pris : étalonnage puis vignettage ; dans
l'autre ordre, le second garde sa passe.

### Sorties auxiliaires et modes de debug (M5 : REN-21, REN-41, REN-35)

| En-tête | Rôle |
| --- | --- |
| `aov.hpp` | `Aov` (mouvement RG16F, normales octaédriques RG16F, rugosité/métal RG8, identifiant R32Uint, profondeur linéaire R32F, émission RGBA16F, albédo RGBA8, réflectance RGBA8 : racine carrée de F0 et rugosité en une cible, G1410), `AovSet`, `AovLayout` (couleur 0 puis un attachement par AOV actif, dans l'ordre de l'énumération), `aovShaderDefines`, `AovMaterial` / `aovWrites` (REN-41), `aovColorTargets` |
| `debug_view.hpp` | `DebugView` (none, normals, albedo, overdraw, lod, wireframe, motion, uv2 : M10 L7c-1, cascades et clusters : M10 bis G1043), `lodDebugColor`, `FrustumFreeze` |
| `shaders/rhi/aov.glsl`, `debug_view*.frag` | sorties GLSL (macros `OROSMO_AOV_*`) ; visualisations |

**À la demande.** `SceneRenderer::declareAov(aov)`, `RenderFeature::requiredAovs()`, `setMotionVectorsEnabled` ou un mode de debug ajoutent des
cibles MRT à la passe de scène (`activeAovs()`, `aovLayout()`). Sans demande, la cible de scène n'a que sa couleur : aucune cible de plus,
aucun coût, l'image de la démo est identique au pixel près (test `renderer/aov`, « nothing extra is allocated »). Un plugin lit un AOV par
`RenderGraphBuilder::aov(Aov)` ; les AOV sont effacés à leur valeur « rien » (identifiant 0, normales -1). Le programme de maillage s'écrit pour les
AOV actifs en le chargeant avec `SceneRenderer::aovShaderDefines()` (`mesh.vert/frag` et la variante texturée `mesh_textured.vert` + `OROSMO_TEXTURED`
les gèrent, albédo = texel ; un programme sans les sorties n'écrit que la couleur, ses AOV gardent la valeur d'effacement). `Mesh::setObjectId` donne
l'identifiant. Profondeur linéaire : `-z` de la position en espace de vue (`FrameData::view`), juste en perspective comme en orthographique.

**Mouvement.** `(NDC courant - NDC précédent) / 2`, jitter retiré. Caméra : `FrameData::prevViewProj`. Objets : le maillage garde sa matrice de l'image précédente
(`ModelBlock::prevModel`, suivie seulement si l'AOV est actif), donc le mouvement des objets mobiles est exact ; le rendu relatif à la caméra est géré.
Le modèle précédent n'est repris que de l'image directement précédente : après une interruption du suivi (maillage non dessiné), le modèle courant sert
de repli (aucun mouvement).

**Résolution MSAA** (la scène est aujourd'hui mono-échantillon ; règle fixée par `aovResolveRule`) : moyenne pour mouvement, matériau, émission, albédo ;
normales décodées, moyennées, renormalisées ; profondeur linéaire : échantillon le plus proche ; identifiants : échantillon le plus proche, JAMAIS moyennés.

**Transparents (REN-41).** `Mesh::setAovMaterial({BlendMode, AovSet})` : un mode transparent (`isTransparent`) n'écrit AUCUN AOV par défaut (masque d'écriture nul) ;
`request` liste ceux qu'il veut écrire. Le mélange et l'absence d'écriture de profondeur du mode sont appliqués au pipeline.

**Debug (REN-35).** `setDebugView` : `normals` / `motion` (AOV + passe `debug.view` sur la couleur), `albedo` / `overdraw` / `wireframe` (programme de remplacement
des maillages `drawMesh` ; variante texturée `mesh_textured.vert` + `OROSMO_TEXTURED` pour un maillage à uv et groupe de textures : l'albédo est le
texel), `lod` (`VisibilityOptions::lodColors` : couleur de l'instance = son niveau), gel du frustum (`FrustumFreeze`, `drawFrozen`).
M10 bis (G170, G1043) : `cascades` (chaque pixel teinté par la couleur fixe de la cascade d'ombre qui l'ombre — la plus fine qui le contient,
rouge, vert, bleu, jaune — en mélange 50 % sur l'image normale ; macro `OROSMO_CASCADE_DEBUG` de `shadow_receiver.glsl`, l'index est relevé
dans `orosmoLightShadow` au premier tour de cascades, repli sur l'image des casters mobiles ; sans ombres directionnelles, image inchangée)
et `clusters` (nombre de lumières du cluster forward+ du pixel en carte de chaleur, bleu 0 -> rouge au budget, magenta si débordement ;
macro `OROSMO_CLUSTER_DEBUG` existante de `mesh.frag` / `clusters.glsl` ; sans forward+, image inchangée). Ces deux vues passent par des
macros ajoutées à `shaderDefines()` (pas de programme de remplacement) : les programmes de maillage sont rechargés (révision relancée).
Démo : `--debug-view none|normals|albedo|overdraw|lod|wireframe|motion|uv2|cascades|clusters` (défaut none ; `cascades` avec `--shadows on`,
`clusters` avec `--lighting forwardplus`), `--freeze-frustum` (avec `--instances N`).
Depuis M10 bis L10, les objets instanciés (`InstanceRenderer`, `GpuDrivenFeature`) écrivent les AOV et suivent toutes les vues comme un maillage
identique (section « Instances : AOV, définitions et vues de debug ») ; la profondeur linéaire et la rugosité/métal/émission sont celles du matériau
par défaut (pas de PBR avant REN-09).

### HDR et post-traitements (M5 : REN-17, REN-18)

Chaque effet est un **plugin du graphe** (`RenderFeature`), activable à l'exécution (`setEnabled` ; désactivé, il ne déclare aucune
passe). Chaque passe déclare ses entrées (`read`) et sa sortie (`writeColor` / `write`) ; l'ordre entre effets est leur ordre
d'enregistrement. Tout s'exécute à la résolution de rendu, entre `scene` et `upscale`.

| En-tête | Rôle |
| --- | --- |
| `tonemap.hpp` | références CPU (mêmes formules que `shaders/rhi/post/post_common.glsl`, comparées par les tests) : `Tonemapper` (`kClamp`, `kAces` ajustement de Hill, `kAgx` approximation de Wrensch, `kReinhardExtended` sur la luminance), `tonemap`, `linearToSrgb` / `srgbToLinear`, `histogramBin` (256 cases log2, case 0 = trop sombre), `histogramStep`, `histogramAverageLuminance`, `targetExposure`, `adaptationFactor`, `vignetteFactor`, `ColorLut` / `identityLut` / `sampleLut` / `parseCubeLut` (.cube) |
| `post_effects.hpp` | `PostContext` (shaders, copie plein écran, échantillonneurs partagés), `PostEffect` (base), les cinq effets, `PostEffects` et `addPostEffects` |

| Effet (nom du plugin) | Passes | Entrées → sorties |
| --- | --- | --- |
| `AutoExposureFeature` (`post.auto-exposure`, exige `Capabilities::compute`) | `post.auto-exposure` (générique : 3 dispatchs, remise à zéro, histogramme par tuiles 16×16 en mémoire partagée, un pixel lu par carré de `histogramStep` de côté (G1440 : tous jusqu'à 511 pixels de petit côté), moyenne géométrique + exposition visée `key / moyenne` bornée + adaptation `1 - exp(-dt × vitesse)`) | scène → tampons importés `post.histogram` (256 uint) et `post.exposure` (vec4 : exposition, moyenne, visée, valide), persistants (adaptation) ; `readHistogram` / `readExposure` / `resetAdaptation` |
| `BloomFeature` (`post.bloom`) | `post.bloom.down<i>` (13 échantillons ; seuil doux et borne anti-lucioles au premier), `post.bloom.up<i>` (tente 3×3, additif), `post.bloom.composite` (additif sur la scène, alpha intact ; absente quand le tonemapping est enregistré juste après et actif : il ajoute le bloom dans sa passe, G1343) | scène → transitoires `post.bloom.<i>` (RGBA16F, 1/2 à 1/2^n) → scène |
| `TonemapFeature` (`post.tonemap`) | `post.tonemap` (+ `post.tonemap.copy` seulement si la scène n'est pas en RGBA16F) | scène, `post.bloom.0` si le bloom est juste avant (+ `post.exposure` s'il est dans le graphe) → couleur de rechange de la scène, ou la sortie (G1344). Exposition = `FrameData::exposure.x` (`FrameEnvironment::exposure`) × 2^`exposureEv` × exposition automatique ; opérateur ; sRGB en sortie (`encodeSrgb`) |
| `ColorGradingFeature` (`post.color-grading`) | `post.color-grading` (+ `post.color-grading.copy` si la scène n'est pas en RGBA16F) ; aucune juste après le tonemapping, qui l'applique (G1442) | scène + LUT 3D (RGBA16F, trilinéaire aux centres des texels, identité 16³ au départ, `setLut`, `setStrength`) → couleur de rechange de la scène |
| `VignetteFeature` (`post.vignette`) | `post.vignette` (mélange multiplicatif, alpha intact) ; aucune juste après le tonemapping (et l'étalonnage), qui l'applique (G1442) | scène (`writeColor` en `kLoad`) |

**Cible HDR.** `SceneRenderer::setSceneColorFormat(kRGBA16Float)` (ou kRGBA32Float) ; défaut kRGBA8Unorm. `PostEffects::sync(renderer)`
choisit RGBA16F seulement si un effet HDR est actif (exposition automatique, bloom, tonemapping ; la LUT et le vignettage marchent en
LDR) : sans effet, la scène, le graphe et l'image restent ceux d'avant (vérifié au pixel près sur la démo). La capture de la scène
(`saveColorPng`) lit aussi RGBA16F (valeurs bornées à [0, 1]).

```cpp
auto fx = addPostEffects(renderer, device, library, pipelines, shaderDir); // cinq effets enregistrés, désactivés
fx->tonemap->setEnabled(true);                                             // ACES par défaut, sRGB en sortie
fx->tonemap->settings().tonemapper = Tonemapper::kAgx;
fx->bloom->setEnabled(true);
fx->sync(renderer);                                                        // scène RGBA16F au prochain beginFrame
```

Avec les plugins de la scène (transparents `TransparentFeature`, 2D monde `Layer2DFeature` en `kWorld`), enregistrer les effets
**après** eux (ils lisent la scène que ces plugins complètent) et **avant** les superpositions qui écrivent `output` (interface, 2D
`kOverlay`) : c'est l'ordre de docs/03 §11 (3D opaque → transparents → 2D monde → post-traitement → 2D en superposition).

Démo : `apps/demo/bin/debug/main --post none|hdr|bloom|full` (défaut `none`) ; `hdr` = tonemapping ACES, `bloom` = + bloom, `full`
= + exposition automatique, LUT chaude calculée, vignettage. Captures de référence : `docs/BASELINE/reference/scene-opengl-post-*.png`.
Tests : `tests/renderer/post_effects_tests.cpp` (suites `post/math` sans GPU et `renderer/post` sur chaque backend).

Limites : les couleurs des matériaux de la démo ne sont pas linéarisées (sRGB traités comme linéaires) : l'image HDR est donc plus
claire que l'image LDR ; sur une scène RGBA8, un effet qui la relit y recopie encore sa sortie (une copie plein écran par effet) ;
l'exposition automatique mesure toute l'image (pas de pondération centrale) ; pas de LUT d'étalonnage HDR (log) ni de sortie HDR
(écran PQ/scRGB) ; l'anticrénelage (REN-19) est décrit plus bas. Les AOV (REN-21) restent corrects avec la scène RGBA16F : seul l'attachement 0 change de format ; la pré-passe forward+ n'écrit aucun AOV.

### Réflexions écran (M10 L3 : REN-15, première moitié)

| En-tête | Rôle |
| --- | --- |
| `ssr.hpp` | `SsrFeature` (`post.ssr`, un `PostEffect`), `SsrSettings` (`steps`, `intensity`, `maxRoughness`, `roughnessFadeStart`, `maxDistance`, `thickness`, `edgeFade`, `preferHiZ`, `guideSpacing`), `SsrQuality` / `ssrStepsFor` (16, 32, 64), `SsrTrace` / `ssrTraceFor` (règle 11). Références CPU des shaders (`shaders/rhi/post/ssr_common.glsl`) : `ssrRoughnessFade`, `ssrEdgeFade`, `ssrDistanceFade`, `ssrEnvBrdfApprox`, `ssrMakeRay` / `ssrRayDepth` / `ssrRayTAtDepth` (rayon en espace écran, interpolation correcte en perspective), `ssrBuildPyramid`, `ssrBuildFarthestPyramid`, `ssrTraceLinear`, `ssrTraceHiZ`, `ssrHiZIterations`, `ssrGuideSpacing`, `ssrGuidedStart` ; M10 bis : `ssrThicknessFade`, `ssrTowardCameraFade`, `ssrConeRadius` (`SsrHit::penetration`) |
| `mesh.hpp` | `Mesh::setSurface(rugosité, métal)` / `clearSurface` / `surface` : ce que les programmes par défaut (`mesh.frag`, sans matériau PBR) écrivent dans l'AOV matériau (défaut (0,5 ; 0), comme avant) ; bits 1 et 8 à 23 de `info.y` du bloc du modèle |
| `render_feature.hpp` | `RenderGraphBuilder::hasFrameBinding(binding)` : un plugin sait si un plugin déclaré avant lui a ajouté une liaison au groupe 0 (l'IBL) |

| Passe | Rôle | Entrées → sorties |
| --- | --- | --- |
| `post.ssr.hiz` (générique, seulement en Hi-Z) | pyramide de la profondeur la plus proche (x) et la plus lointaine (y, épaisseur ajoutée) : niveau 0 = profondeur de la scène (D32F), lue sur place (la texture commence au niveau 1, G1310 ; G1411), huit niveaux en deux dispatchs (un groupe en fait quatre, `ssr_hiz.comp`) ; valeurs linéaires le long d'un rayon à l'écran (`ssrScreenDepth` : 1/profondeur en perspective, −profondeur en orthographique) ; texture agrandie au multiple de 256 pixels : la case x du niveau i couvre les pixels de x << i à (x + 1) << i. Marque aussi les carrés de 16 × 16 pixels où un pixel au moins peut refléter (géométrie, rugosité sous `maxRoughness`) | profondeur de la scène, AOV `reflectance` → transitoires `post.ssr.hiz` (RG32F, 8 mips) et `post.ssr.tiles` (R32UI) |
| `post.ssr.guide` (mêmes carrés que `post.ssr.trace`, Hi-Z et `guideSpacing` > 1) | rayons guides : un pixel sur `guideSpacing` dans chaque sens fait tout le chemin et écrit l'uv touchée (−1 : rien, −2 : ne reflète pas) | AOV, pyramide → transitoire `post.ssr.guides` (RG32F, taille divisée par `guideSpacing`) |
| `post.ssr.trace` (carrés de 64 pixels qui contiennent un carré marqué, `ssr_tiles.vert` ; plein écran en marche linéaire) | rayon réfléchi de chaque pixel (rugosité sous `maxRoughness`), marche Hi-Z ou linéaire, couleur touchée lue sur le cône du reflet, composition `couleur + intensité × confiance × S × (touché − E)` (`ssr.frag`) ; un pixel sans reflet n'est pas écrit (`discard`) | scène et sa profondeur, AOV `normals` et `reflectance`, pyramide ; groupe 0 (FrameData, IBL) → transitoire `post.ssr.out` (RGBA16F, effacé à 0 ; alpha 1 : reflet trouvé) |
| `post.ssr.composite` (mêmes carrés) | reporte dans la scène les seuls pixels qui ont un reflet (`ssr_composite.frag`) ; l'alpha de la scène ne change pas | `post.ssr.out` → scène |

La boucle de la marche Hi-Z fait l'essentiel du coût (scène `lighting` : 34 itérations par rayon en moyenne) : elle ne compare que des
grandeurs linéaires en t, sans division. Elle est faite de deux boucles (G1417) : l'intérieure suit la pyramide, l'extérieure ne lit la
profondeur de la scène (niveau 0) que quand tous les rayons du groupe de pixels en sont là. Ce qui sert après la marche est relu et recalculé, pas gardé en registres : gardées, ces
valeurs coûtaient un quart de la marche (`ssr.frag` ne tenait plus en SIMD16 sur Intel).

**Rayons guides** (`SsrSettings::guideSpacing`, éteints par défaut : 1 ; 2, 4 ou 8 : un guide tous les 2, 4 ou 8 pixels). Deux pixels voisins d'un sol suivent
presque le même chemin. Un pixel dont les quatre guides voisins ont touché à moins de 6 × `guideSpacing` pixels les uns des autres part un
pixel avant le plus proche des quatre points (`ssrGuidedStart`) ; il finit sa propre marche, donc le point touché est exactement celui
de son rayon. Les quatre n'ont rien touché : rien. Sinon (bord d'objet, reflet qui change de surface), le rayon fait tout le chemin.
Limite : dans le reflet, un objet plus étroit que l'espacement peut passer entre les guides.

Les AOV `normals` et `reflectance` sont demandés tant que l'effet est enregistré (`requiredAovs`), allumé ou non : allumer ou éteindre
l'effet ne recompile aucun programme de maillage. La profondeur est celle de la scène : `samplesSceneDepth()` la rend échantillonnable, sans
que l'application ait à le demander. Avant (G1410, G1411), l'effet demandait quatre AOV (`normals`, `material`, `linear-depth`, `albedo`, 14 octets
par pixel ; 8 maintenant). Ils existent toujours pour qui les demande. Un dessin qui écrit la profondeur sans écrire les AOV (programme à une
seule sortie) arrête maintenant un rayon et se voit dans le reflet ; avant, les rayons passaient à travers (G1415). Désactivé (`setEnabled(false)`) ou absent : aucune passe,
image inchangée (test GPU). Enregistrer l'effet **après** l'IBL (`IblFeature`, liaisons 5 à 7 du groupe 0, vues par
`hasFrameBinding`) et **avant** le bloom et le tonemapping (il lit la scène HDR linéaire). Avec l'IBL, `S` vient de la table BRDF
et `E` (le reflet de l'environnement que le matériau PBR a déjà reçu, cube préfiltré × intensité spéculaire) est retiré là où le
rayon trouve un objet : un rayon perdu (hors de l'écran, trop loin, rien touché) garde le reflet de l'IBL. Sans IBL, `S` est
l'approximation analytique de Karis et `E` = 0 : la réflexion s'ajoute seulement là où elle est trouvée.

```cpp
auto post = PostContext::create(context);
auto ssr = SsrFeature::create(*post);                       // linéaire et, avec le compute, Hi-Z
(*ssr)->settings().steps = ssrStepsFor(SsrQuality::kHigh);
renderer.addFeature(std::move(*ssr));                       // après IblFeature, avant BloomFeature et TonemapFeature
floor.setSurface(0.05f, 1.0f);                              // maillage par défaut : sol miroir (un PbrMaterial a les siens)
```

Coût GPU mesuré (`tests/renderer/ssr_tests.cpp`, cas « SSR GPU cost », minuteries GPU du graphe par `ProfilerGpuTimerFactory`) :
à 1280 × 720 et 64 pas sur Intel Arc, 2,1 ms en marche linéaire, 1,5 ms en Hi-Z (plus 0,45 ms de pyramide en Vulkan) ; détail dans
`docs/STATUS.md` (section M10 L3). Correction M10 bis (pyramide lointaine, deux itérations Hi-Z par pas, cône), scène `lighting`
à 1280 × 720, 64 pas, médiane de trois rapports `--perf-report` de 300 images : Vulkan, pyramide 0,43 → 0,63 ms, marche
0,84 → 0,92 ms ; OpenGL, pyramide 1,04 → 1,15 ms, marche 0,70 → 0,74 ms. Application : `Application::enableReflections` (avant bloom et tonemapping) ; API simple :
`Game::enableReflections`, `setReflections`, `setReflectionStrength`, `Shape::roughness` / `metallic`, `Entity::setRoughness` / `setMetallic`.

Qualité (M10 bis, correction après le test de l'auteur sur `--scene lighting` : reflet de la sphère bleue « pixelisé » et
« pas correct par endroits ») :

- **Hi-Z min-max.** La marche Hi-Z lit aussi la pyramide de la profondeur la plus lointaine : une case où le rayon passe derrière
  tout ce qu'elle couvre (au-delà de `thickness`) est sautée et le rayon remonte d'un niveau. Avant, le rayon qui passait derrière la
  sphère avançait texel par texel et épuisait ses itérations : colonnes sans reflet (repli sur l'environnement) et traînées
  verticales. Le Hi-Z a deux itérations par pas (`ssrHiZIterations`) : longer une silhouette coûte une descente et un saut par texel.
- **Épaisseur.** `SsrHit::penetration` (profondeur du rayon derrière la surface vue au point touché) ; la confiance s'éteint de la
  moitié de `thickness` à `thickness` (`ssrThicknessFade`) : au bord d'une silhouette, le reflet passe en douceur au repli (IBL ou
  sonde de reflet) au lieu de montrer les marches des pixels de la profondeur. La marche linéaire mesure la pénétration après sa
  dichotomie et continue au-delà de l'épaisseur.
- **Cône du reflet.** La couleur touchée est lue en bilinéaire (avant : le texel le plus proche, d'où l'aspect pixelisé d'un reflet
  agrandi) et moyennée sur neuf lectures fixes dans un cône de rayon rugosité² × longueur du rayon à l'écran (`ssrConeRadius`, au plus
  8 pixels) : sans bruit ni historique, même image d'une image à l'autre.
- **Vers la caméra.** Un rayon qui revient vers la caméra (z de vue de 0,25 à 0,75) s'éteint (`ssrTowardCameraFade`) : il ne
  toucherait que l'arrière des objets.

Ce qui reste une limite du SSR : le dessous de la sphère posée (invisible de la caméra) ne peut pas se refléter ; à sa place, les
rayons retombent sur la sonde de reflet ou touchent ce qui est derrière (G1298).

Limites (G916 à G921, G1298 à G1300) : seul ce qui est à l'écran est reflété ; le flou selon la rugosité est un cône de lectures, pas
une pyramide de couleurs filtrée (G917, G1300) ; objets instanciés et GPU reflétés et réfléchissants depuis M10 bis L10 (ils écrivent les AOV ; l'API simple les dessine encore un par un avec les réflexions, G918) ; matériau `mesh.frag` sans IBL dans une
scène avec IBL : son reflet d'environnement est retiré à tort là où un objet est trouvé ; pas d'historique temporel (scintillement
possible en mouvement) ; Metal non fait.

### Éclairage global par sondes (M10 L6 : REN-15, seconde moitié)

Option A de l'auteur (2026-12-09, A136) : éclairage global dynamique par une grille de sondes, sans matériel de ray tracing, en
plugin du graphe (`GiFeature`, nom `gi`). Désactivé par défaut : rien n'est enregistré sans demande, et sans grille ni sonde de
reflet l'image ne change pas.

| En-tête | Rôle |
| --- | --- |
| `probe_volume.hpp` | Données CPU et références des shaders (sans GPU) : `IrradianceVolumeDesc` (boîte, `spacing`), `IrradianceVolumeLayout` (placement déterministe : sondes aux coins des cellules, de `boxMin` à `boxMax`, écart réel ≤ `spacing` ; `probeIndex` / `probeCoords` / `probePosition`, `contains`, `blendWeight`, atlas de visibilité), `IrradianceVolumeData` (9 coefficients SH RGB + état par sonde, moments 8 × 8 octaédriques), `giOctEncode` / `giOctDecode`, faces de capture (`captureFaceView`, `captureTexelDirection`, `captureTexelSolidAngle`), `projectProbeCapture` (SH pondérées par l'angle solide, convolution cosinus, moments de distance, détection « dans un objet »), `blendProbe` (hystérésis), `chebyshevVisibility`, `sampleIrradianceVolume` (référence CPU de `giIrradiance`), atlas de visibilité (`visibilityAtlasTexels`, `visibilityFromAtlas`, bordure), sondes de reflet (`ReflectionProbeDesc`, `reflectionProbeWeight`, `boxProjectedDirection`, `ReflectionProbeData`), sauvegarde (`encode` / `decode` / `save` / `load` `IrradianceVolume` et `ReflectionProbe`, formats « OGIV » et « OGIR » v1, `std::expected`) ; **G1481** `captureFaceMask` : faces d'une capture où un objet de boîte donnée peut écrire un texel (hors de la pyramide, ou entre les centres des texels : écarté sans changer l'image) |
| `gi_feature.hpp` | `GiFeature` (`setVolume`, `setVolumeData`, `readVolumeData`, `clearVolume`, `addReflectionProbe`, `setReflectionProbeData`, `readReflectionProbe`, `removeReflectionProbe`, `setSettings`, `setEnabled`, `invalidate`, `stats`, `scheduler`), `GiSettings` (intensité, budget `probesPerFrame`, `captureResolution`, `hysteresis`, décalages, netteté de Chebyshev, sondes de reflet : taille, niveaux, échantillons ; M10 L6b : `updateMode`, `convergencePasses`, `prioritizeCamera`, `maxProbeAge` dans [1, `kMaxProbeAgeLimit` = 65 535]), `GiStats` (M10 L6b : `updating`, `pendingProbes`, `largestProbeGap`, `maxProbeAge`, `convergencePasses`, `wakeups`), liaisons `kGiDataBinding` (8), `kGiVisibilityBinding` (9), `kGiReflectionBinding` (10) du groupe 0 |
| `probe_scheduler.hpp` | M10 L6b, sans GPU : `GiUpdateMode` (`kContinuous`, `kOnChange`), `ProbeScheduleSettings`, `ProbeScheduleView`, `ProbeScheduler` (`reset`, `wake`, `restart`, `select`, `active`, `pendingCount`, `age`, `passes`, `lastLargestGap`, `effectiveMaxAge`, `convergencePassesFor`) : sondes capturées à chaque image, priorité caméra avec âge maximum, phases du mode hybride |
| `render_feature.hpp`, `render_graph.hpp` | `RenderFeature::wantsSceneGeometry()` : le renderer garde les dessins opaques de l'image (`FrameResources::geometry`, `SceneGeometryDraw` : maillage, programme, matériau, décalage du modèle) pour qu'un plugin les rejoue dans ses vues. M10 L6b : `SceneSignature` (résumé de la scène captée : dessins en repère monde, lumières, compteurs des plugins), `RenderFeature::observeScene` (appelé avant `prepare` quand un plugin demande la géométrie) et `RenderFeature::lightingRevision` (`IblFeature`, `ShadowFeature`) |

| Passe | Rôle | Entrées → sorties |
| --- | --- | --- |
| `gi.capture` (raster) | `probesPerFrame` sondes (`ProbeScheduler` : près de la caméra d'abord, ou tour à tour ; absente quand rien n'est à capturer), six faces de `captureResolution`² chacune : les dessins de l'image éclairés en diffus (lumières directes avec leurs ombres, grille précédente : rebonds multiples, émission), chaque face n'enregistrant que ceux qui peuvent y écrire un texel (`captureFaceMask`, G1481 ; boîte inconnue : jamais écarté), rangés par état et lus en table, sans rien relier entre deux, puis le ciel (ambiante, environnement de l'IBL) en un dessin pour tout l'atlas, là où rien n'est touché ; `a` = distance (négative sur une face arrière) | atlas d'ombres, grille → transitoires `gi.capture.atlas` (RGBA16F) et profondeur |
| `gi.project` (compute) | un groupe de travail par (sonde, tâche) : 64 texels de la carte de visibilité (moments ; ceux du bord écrivent aussi leurs copies dans la bordure) et 5 tâches pour l'état et les harmoniques (deux coefficients chacune) ; mélange avec l'hystérésis de la sonde (première capture : aucune ; fondu d'un changement : `ProbeScheduler::fadeHysteresis`, G1330) | atlas de capture → `gi.data` (SSBO) et `gi.visibility` (RGBA16F) |
| `gi.reflection.capture` (raster) | une sonde de reflet par image au plus, six faces de `reflectionCaptureResolution`² (spéculaire non capté) ; en `kOnChange` (G1332) : dès l'image d'un changement de la scène, puis une image sur huit pendant que la grille converge, et une dernière fois quand elle est au repos | → transitoire |
| `gi.reflection.filter` (compute) | carte octaédrique de la couche, niveau 0 puis un niveau par rugosité (GGX, échantillonnage d'importance sur les mips de la capture ; échantillons calculés une fois par le CPU, les mêmes pour tous les texels d'un niveau) | capture → `gi.reflections` (tableau 2D RGBA16F, une couche par sonde) |

Choix (A136) : irradiance en **harmoniques sphériques d'ordre 2** (même base que l'IBL, `shBasis` : 9 coefficients, lecture lisse
et sans couture, coût fixe) plutôt qu'en carte octaédrique ; la **visibilité** (moments de distance, Chebyshev, comme DDGI) en
**cartes octaédriques 8 × 8** dans un atlas, parce qu'elle doit être nette (mur épais). Les sondes de reflet sont des **cartes
octaédriques** dans un tableau 2D (une couche par sonde, mips par rugosité) : aucune cubemap dans le RHI, même chemin Vulkan et
OpenGL. Lecture : `shaders/rhi/gi.glsl` (`giIrradiance` : huit sondes de la cellule, poids trilinéaire × orientation ×
Chebyshev, fondu vers l'ambiante sur une demi-cellule hors de la boîte ; `giReflection` : sondes de reflet avec projection dans la
boîte, repli sur l'IBL). `mesh.frag` et `mesh_pbr.frag` remplacent l'ambiante (et le diffus de l'IBL) par la grille ; avec l'IBL,
le spéculaire vient des sondes de reflet dans leurs boîtes (`iblShadeWeighted`) ; `post/ssr.frag` les prend pour les rayons perdus.
Les objets lumineux (émission PBR, `setGlow`, lot L5) éclairent ainsi leurs voisins par la grille, sans rien de plus.

Capacités (règle 11) : compute exigé pour capturer (projection, préfiltrage) ; sans lui, `GiFeature::create` rend `kUnsupported` et
`Application::enableGlobalIllumination` le dit, sauf avec `dynamicUpdates = false` (données cuites seulement, M10 L7). Le RHI passe à **16 liaisons par groupe** (8 avant) pour les trois liaisons du
groupe 0 ; OpenGL garde ses anciens emplacements pour les liaisons 0 à 7 (`rhi::flatBinding`).

```cpp
auto gi = GiFeature::create(context, {.probesPerFrame = 8});
(*gi)->setVolume({.boxMin = {-4, 0, -4}, .boxMax = {4, 3, 4}, .spacing = 1.0f}); // 9 × 4 × 9 sondes
auto probe = (*gi)->addReflectionProbe({.position = {0, 1.5f, 0}, .boxMin = {-4, 0, -4}, .boxMax = {4, 3, 4}});
renderer.addFeature(std::move(*gi));        // après ShadowFeature et IblFeature, avant SsrFeature
// L7 (précalcul) : GiBake et applyBakedLighting (« Éclairage précalculé » ci-dessous).
```

Coût GPU mesuré (`tests/renderer/gi_tests.cpp`, cas « GI GPU cost », Intel Arc, release, 8 sondes × 6 faces × 16², 6 dessins) :
Vulkan : capture 0,21 ms, projection 0,65 ms, capture d'une sonde de reflet 0,12 ms, préfiltrage 0,7 à 1,4 ms ; OpenGL : capture
4,1 à 5,6 ms (projection non isolée par les requêtes de temps, G921), reflet 0,6 ms, préfiltrage 0,9 à 1,2 ms ; détail dans
`docs/STATUS.md` (M10 lot L6). Application : `Application::enableGlobalIllumination` ; API simple : `Scene::irradianceVolume`,
`Scene::reflectionProbe`, `Game::enableGlobalIllumination`, `setGlobalIllumination`. M10 L6b : en `kOnChange`, ce coût ne court que pendant une
phase de mise à jour ; scène immobile : aucune passe `gi.*` (0 ms, cas « GI M10-L6b GPU cost »).

**Mise à jour hybride et priorité caméra (M10 L6b, réponses de l'auteur à A136, 2026-12-10).** `GiSettings::updateMode` :
`kOnChange` (défaut) ne capture rien tant que la scène captée ne change pas. Le renderer résume chaque image (`SceneSignature` :
un hachage par dessin capté en repère monde, un par lumière, les compteurs `lightingRevision` de l'IBL et des ombres ; la caméra
principale n'y entre pas, G996) ; un résumé
différent, `setVolume`, `setSettings`, `setEnabled(true)` ou `invalidate()` ouvre une phase : `probesPerFrame` sondes par image jusqu'à
ce que chacune ait été capturée `convergencePasses` fois depuis le dernier changement (0 : déduit de l'hystérésis, 14 à 0,85), puis
chaque sonde de reflet une fois, et le plugin se rendort : aucune passe `gi.*` dans le graphe. `kContinuous` garde l'ancien
comportement. Dans une phase, `ProbeScheduler` prend d'abord les sondes dont l'échéance l'exige (EDF : aucune sonde en attente ne
reste plus de `maxProbeAge` images, 120 par défaut, 65 535 au plus, sans capture), puis le reste du budget près de la caméra et devant elle ; sans
horloge ni hasard (même trajet de caméra, mêmes sondes). Fondu d'un changement (G1330) : une capture ne dépend que de la scène et de la
grille, sans bruit à moyenner ; l'hystérésis n'y sert qu'à étaler le changement. Le fondu est linéaire : chaque capture avance d'au plus
`1 − hysteresis` du changement (le pas de la première), la valeur d'avant a disparu après 7 captures à 0,85, et 7 autres prises telles
quelles finissent les rebonds ; une sonde neuve n'a rien à fondre (8 captures). `prioritizeCamera = false` : tour à tour (la cuisson l'impose). Même image
convergée dans les deux modes (même point fixe). Contrat des setters (revue de la PR #94) : `IblFeature::setIntensity`,
`IblFeature::setProbes`, `ShadowFeature::setSettings` (réglages comparés après leurs bornes) et `ShadowFeature::setLightParams`
n'avancent `lightingRevision` que si une valeur change vraiment (comparaison exacte, flottants compris : `operator==` de
`ShadowSettings`, `LightShadowParams`, `ProbeSet`, `LightProbe`, `ShIrradiance`) ; les réappliquer tels quels à chaque image ne
réveille pas les sondes. `IblFeature::setEnvironment` refait l'environnement : il compte toujours. Plusieurs grilles (volumes manuels et cascades autour de la caméra) : M10 bis L12, ci-dessous.

```cpp
GiSettings s;                                 // kOnChange, prioritizeCamera, maxProbeAge 120, convergencePasses déduit
s.updateMode = GiUpdateMode::kContinuous;     // ou : recapture sans fin (L6)
gi->setSettings(s);
gi->invalidate();                             // après un changement que le résumé ne voit pas (texture réécrite en place, G995)
```

**Plusieurs grilles (M10 bis L12, design d'A136 point 6, réponses d'A139 Q14 à Q16).** Noms d'Unity (« Light Probe Group »,
« Adaptive Probe Volumes »), de Godot (cascades de SDFGI) et de DDGI (volumes qui défilent, *scrolling*).

| En-tête | Rôle |
| --- | --- |
| `probe_volume.hpp` | `kMaxGiVolumes` (8), `kMaxGiCascades` (4), `kMaxGiGrids` (12) ; `giGridPriority` (ordre de lecture : la plus petite cellule d'abord, l'ordre d'ajout pour une égalité), `accumulateGridSample` et `sampleIrradianceVolumes` (références CPU de la boucle de `giIrradiance`), `giVisibilityAtlasSize` |
| `gi_cascade.hpp` | `GiCascadeSettings` (`count` 0 : éteintes, `spacing` de la plus fine, `scale` entre deux cascades, `probesPerAxis` de 4 à 16, `keepWithBakedData`), `validateCascades`, `GiCascadeGrid` (placement autour d'un point en double précision, `recenter` par pas d'une cellule, rangement torique `storageIndex` / `scroll`, sondes entrées) |
| `gi_feature.hpp` | `VolumeId`, `addVolume`, `addVolumeData`, `setVolumeData(id, data)`, `setVolumesData`, `removeVolume`, `volumeIds`, `volumeCount`, `volume(id)`, `readVolumeData(id)`, `volumeProbeCount`, `setCascades`, `cascades`, `cascadesActive`, `cascade(k)`, `readOrder` ; `GiStats::grids`, `probesScrolled`, `scrolledProbeTotal`. L'API d'une grille de L6 reste : `volume()` et `readVolumeData()` lisent le premier volume manuel ; `setVolume`, `setVolumeData(data)` remplacent tous les volumes manuels par un seul, `clearVolume` les retire tous (les cascades restent) |
| `probe_scheduler.hpp` | `reset(positions, units)` (unité de distance par sonde : la cellule de sa grille), `rebuild` (garde l'âge et les passes des sondes qui restent), `relocate` (sondes déplacées : à recapturer, sans réveiller tout le reste) |
| `baked_lighting.hpp` | `BakedLighting::additionalVolumes`, `volumes()`, `volumeCount()` : un « OGIV » par volume dans le fichier « OGBL » v2 (docs/FORMATS.md) |

Rangement : toutes les grilles sont **mises bout à bout** dans le tampon de la liaison 8 (en-tête `GpuGiHeader` : un `GpuGiVolume`
de 80 octets par grille, origine, cellule, décalages, tailles, premier indice, décalage torique) et dans l'atlas de visibilité de
la liaison 9 (tuile i de la sonde i, toutes grilles confondues) : aucune liaison ajoutée (le groupe 0 est plein, 16 liaisons).
Lecture (`giIrradiance`, `gi.glsl`) : **une boucle** sur les grilles dans l'ordre de `readOrder()` (volumes manuels puis cascades
à cellule égale), autour d'**un seul appel** à `giVolumeIrradiance` (G1155 : pas de copie de la fonction par grille) ; la
première grille qui contribue est prise telle quelle (une seule grille : image identique à L6 à l'octet près), chaque suivante
ajoute `poids × (1 − poids déjà pris)` ; la boucle s'arrête au premier poids plein. La plus fine l'emporte donc là où elle a un
poids plein, avec un fondu d'une demi-cellule à ses bords. Un programme sans GI ne change pas (`OROSMO_GI` absent).

Cascades (`setCascades`, éteintes par défaut) : `count` boîtes cubiques de `probesPerAxis` sondes centrées sur la caméra
principale, la cascade k espacée de `spacing × scale^k`. Chaque image, l'origine (en cellules entières, double précision) suit
la caméra ; quand elle change, les sondes sortantes deviennent les entrantes **sans copie** (rangement torique : la cellule c est
rangée en `(c + scroll) mod n`), sont mises à zéro (état vide : poids nul, la grille suivante prend le relais) et données à
`ProbeScheduler::relocate` pour deux captures (`kScrolledProbePasses`). Un saut de plus d'une largeur refait toute la cascade.
Budget : **un seul `probesPerFrame`** pour toutes les grilles captées (positions mises bout à bout, priorité caméra en cellules
de la grille de chaque sonde, `maxProbeAge` commun : G1172, G1175). Données cuites : les cascades ne sont pas cuites
(`GiBake` les éteint pendant la cuisson) et sont coupées quand `dynamicUpdates` est faux (`applyBakedLighting`), sauf
`keepWithBakedData` (G1174). Coupées, elles ne sont **pas rangées** : leurs sondes ne comptent pas dans les 32 768 (G1171).
Plugin éteint, le défilement attend. Un rangement remplit des ressources neuves avant de remplacer les anciennes (un échec ne
change rien) ; un retrait qui échoue retire quand même la grille de la lecture (G1170).

```cpp
auto hall = gi->addVolume({.boxMin = {-8, 0, -8}, .boxMax = {8, 4, 8}, .spacing = 1.0f});   // VolumeId
auto desk = gi->addVolume({.boxMin = {-1, 0, -1}, .boxMax = {1, 1.5f, 1}, .spacing = 0.25f}); // plus fin : l'emporte dedans
gi->setCascades({.count = 3, .spacing = 0.5f, .scale = 2.0f, .probesPerAxis = 8});          // autour de la caméra
gi->removeVolume(*desk);
```

Limites (G960 à G968, G995 à G999, G1170 à G1179) : sondes fixes (murs minces : fuites possibles, pas de déplacement automatique des sondes) ; seuls les
dessins seuls sont captés (pas les instances, le GPU-driven, les terrains) ; captures diffuses seulement, rebonds progressifs ;
ajout ou retrait d'une grille : relecture GPU synchrone (G1170) ; sondes de reflet sans bordure (coutures légères) et une par image ; Metal et macOS non vérifiés.

### Éclairage précalculé (M10 L7 : REN-16, sondes cuites)

Les sondes de L6 cuites hors ligne puis relues sans capture (proposition A137 ; les lightmaps sont plus bas : « Lightmaps :
cuisson, fichier et rendu », M10 L7c-6). Noms de Unity
(« Baked » / « Mixed » / « Realtime » de `Light.lightmapBakeType`, « Baked Global Illumination », « Lighting Data Asset ») et
d'Unreal (« Static » / « Stationary » / « Movable », « Build Lighting »).

| En-tête | Rôle |
| --- | --- |
| `shadows.hpp` | `LightBakeRole lightBakeRole(mobility, shadowMode)` : `kNone` (Realtime, mobilité `Dynamic` : jamais cuite), `kIndirect` (Mixed : direct en temps réel, rebonds cuits), `kFull` (Baked : `Static` ou `Stationary` en `ShadowMode::kBaked`, tout cuit) ; `BakedLightingState` (`kNone`, `kBaking`, `kLoaded`) ; `resolveShadowBehavior(mobility, mode, state)` : `ShadowBehavior::lights` faux pour une lumière Baked quand les données sont chargées (statut `kBaked`) et pour une lumière Realtime pendant la cuisson |
| `light.hpp` | `LightManager::setBakedLighting(state)` / `bakedLighting()` : une lumière qui n'éclaire pas est envoyée vide (type 0), sans coût dans les shaders |
| `baked_lighting.hpp` | `BakedLighting` (grille `IrradianceVolumeData`, M10 bis L12 : plus `additionalVolumes`, jusqu'à 8 en tout, + sondes de reflet `ReflectionProbeData`), `lightmaps` facultatives depuis L7c-6, fichier « OGBL » v2 écrit, v1 et v2 lus (`encode` / `decode` / `save` / `loadBakedLighting`, `std::expected`, docs/FORMATS.md), `addDirectLight` (direct d'une lumière Baked ajouté aux SH de chaque sonde visible), `GiBakeSettings`, `GiBake` (cuisson), `applyBakedLighting` (chargement) ; **L7d** keyframed bake : `kMaxBakedKeyframes`, `KeyframeBlend`, `keyframeBlend`, `bakedKeyframePath`, `compatibleBakedLighting`, `blendBakedLighting`, `loadBakedLightingKeyframes`, `updateBakedLighting` |
| `gi_feature.hpp` | `GiFeature::create` accepte `dynamicUpdates = false` sans compute (G965) : rien n'est capturé, seules les données chargées sont lues ; `canCapture`, `reflectionProbeIds`, `GiStats::reflectionUpdates` |

**Cuisson** (`GiBake::begin(gi, lights, settings)`, puis `update()` à chaque image jusqu'à `done()`, puis `finish()`) : hystérésis 0
(chaque passe remplace la précédente), `bounces` passes de toute la grille (une passe = un rebond de plus, la grille de la passe d'avant
éclaire les captures), puis chaque sonde de reflet capturée une fois, éclairée par la grille finale. Les lumières Realtime n'éclairent
pas les captures (état `kBaking`). `finish` relit le GPU, ajoute le direct des lumières Baked (`addDirectLight`) et rétablit les
réglages ; `kBusy` avant la fin, `kUnsupported` sans compute. Nombre d'images prévu : `plannedFrames()` (boîte de Cornell, 125 sondes,
8 rebonds : 16 images ; 0,6 s en Vulkan, 1 s en OpenGL sur l'Intel Arc partagé, indicatif). **Déterministe** : même scène, même
machine, même pilote → mêmes octets (vérifié) ; entre GPU ou pilotes, les arrondis des flottants peuvent différer (tolérance proposée :
2/255 sur l'image, G972).

**Direct des lumières Baked dans la grille** (choix d'A137, plutôt qu'un direct sans ombre) : pour chaque sonde, le lobe de la
lumière (direction, `E × π × bande_k × Y_k`, convention de `mesh.frag`) est ajouté si la sonde voit la lumière d'après ses moments de
Chebyshev (distance testée min(d, 0,98 × portée de la carte)) : pas de fuite derrière un mur, aucun coût en temps réel, mais un direct
basse fréquence sans ombre nette (G971). Directionnelle, ponctuelle, projecteur (cône), rectangle et disque (fenêtre × facteur de
forme) ; rien pour l'ambiante (déjà dans le ciel des captures).

**Chargement** (`applyBakedLighting(gi, lights, data)`) : `dynamicUpdates = false`, `setVolumesData` (tous les volumes du fichier, M10 bis L12 ; les cascades sont coupées), sondes de reflet ajoutées avec
leurs données (taille et niveaux réglés sur le fichier), lumières en `kLoaded`. Aucune capture, compute non exigé.

```cpp
auto bake = GiBake::begin(*gi, lights, {.bounces = 4});       // gi : GiFeature avec setVolume / addReflectionProbe
while (!bake->done()) { bake->update(); /* une image */ }
auto data = bake->finish();                                    // BakedLighting
(void)saveBakedLighting("scene.oglight", *data);
// Plus tard, même sans compute :
auto loaded = loadBakedLighting("scene.oglight");
auto ids = applyBakedLighting(*gi, &lights, *loaded);         // gi créé avec dynamicUpdates = false
```

Application : `ApplicationSettings::bakeLighting` / option `--bake-lighting`, `Application::bakeLighting(file)`,
`loadBakedLighting(file)`, `clearBakedLighting`, `bakingLighting` ; API simple : `Game::enableBakedLighting`,
`Scene::bakedLighting(file)`, `Entity::setLightMode(LightMode::Baked | Mixed | Realtime)` (`src/app/README.md`).

Limites (G970 à G976) : sondes seules, donc direct cuit basse fréquence, sans ombre nette (les lightmaps de L7c-6 la donnent) ; déterminisme vérifié sur une machine ;
une scène par exécution de cuisson ; lumières Realtime absentes des données ; Metal non vérifié.

**Keyframed bake d'une lumière sur un chemin connu (M10 L7d, A137 question 20)** : une lumière Baked ou Mixed qui suit toujours le
même chemin (aller-retour compris) est cuite à N positions (`t = k / (N − 1)`), **un fichier « OGBL » v1 complet par keyframe**
(`bakedKeyframePath("salle.oglight", k)` → `salle.k0.oglight`…, format inchangé), chaque keyframe partant d'une grille vide
(`GiBakeSettings::startEmpty`) ; les autres lumières restent fixes. Au jeu : `keyframeBlend(t, N)` (keyframes voisines et poids),
`blendBakedLighting(a, b, poids, out)` (lerp des SH des sondes et des texels des sondes de reflet ; état et visibilité de la plus
proche ; à 0 et 1 la keyframe exacte, octet pour octet), `updateBakedLighting(gi, ids, data)` (renvoi au plugin sans ajouter de sonde) ;
`loadBakedLightingKeyframes(file, N)` lit et vérifie les N fichiers (`compatibleBakedLighting`). Le blend est fait sur le processeur :
**ni `gi_feature` ni `gi.glsl` ne changent**, aucune passe GPU de plus ; seul l'envoi (SH, atlas de visibilité, sondes de reflet) coûte,
et seulement quand t change. Grilles complètes plutôt que « partie fixe + lumière seule » : la cuisson est linéaire en la lumière, donc
`lerp(fixe + kᵢ, fixe + kᵢ₊₁, f) = fixe + lerp(kᵢ, kᵢ₊₁, f)`, même résultat sans retirer le ciel et les émissifs des captures ;
contrepartie : N grilles sur le disque et une seule lumière sur un chemin par scène (G1045). `Light::bakedPath` : la lumière bouge sans
violation de mobilité dans `ShadowFeature` (ses ombres sont redessinées quand elle bouge). Application : `BakedLightPath`,
`Application::bakeLighting(file, settings, path)`, `loadBakedLighting(file, keyframes)`, `setBakedLightingBlend(t)` ; API simple :
`Entity::setBakedPath(points, keyframes)`, `Entity::setPathPosition(t)`. Limites : G1045 à G1049.

### Profondeur de champ et flou de mouvement (M10 bis L2 : REN-20a)

Deux `PostEffect` (`camera_effects.hpp`, `src/renderer/post/depth_of_field.cpp` et `motion_blur.cpp`, shaders
`shaders/rhi/post/camera_effects_common.glsl`, `dof_*.frag`, `motion_blur_*.frag`), **éteints par défaut** : éteints, aucune
passe, image identique au pixel près (test « disabled camera effects… »). Application : `Application::setDepthOfField`,
`setMotionBlur` (option `--dof D,N[,F]`, `--motion-blur S`) ; API simple : `Game::setDepthOfField`, `setMotionBlur` ; démo :
`--dof`, `--motion-blur` (REN-20, A162 point 10, `tests/app/simple_camera_effects_tests.cpp`).

| En-tête | Rôle |
| --- | --- |
| `camera_effects.hpp` | `DepthOfFieldFeature` (`post.dof`), `DepthOfFieldSettings` (`focusDistance` en m, `aperture` en f-stop, `focalLength` en mm, 0 = déduite du champ de vision, `sensorHeight` = 24 mm, `maxCocRadius`, `sampleCount`), `DofCoc` ; `MotionBlurFeature` (`post.motion-blur`), `MotionBlurSettings` (`shutter` = 0,5, `maxBlurPixels` = 32, `sampleCount` = 16) ; `CameraEffects`, `addCameraEffects`. Références CPU : `thinLensCocDiameter`, `focalLengthFromProjection`, `depthOfFieldCoc`, `dofCocRadius`, `motionBlurVector`, `motionBlurTileSize`, `motionBlurTileMax`, `motionBlurNeighborMax` |

| Passe | Rôle | Entrées → sorties |
| --- | --- | --- |
| `post.dof.setup` | demi-résolution : couleur moyenne 2×2, CoC signé du plus proche des quatre (alpha) | scène, profondeur → `post.dof.setup` (RGBA16F) |
| `post.dof.tiles-x`, `post.dof.tiles`, `post.dof.dilate` | bornes de la couleur et du CoC par tuile de 16 pixels (une ligne, puis huit lignes), puis des tuiles voisines (rayon ⌈maxCocRadius / 16⌉) : CoC proche maximal et classe de la tuile, nette, bord, unie ou floue (G1441) | → `post.dof.tiles.high`, `.low`, `post.dof.dilated` (RGBA16F) |
| `post.dof.gather` (deux sorties) | sur les carrés de 64 pixels qui ont une tuile floue (`dof_squares.vert`) ; une tuile unie garde sa couleur sans lire le disque. Disque d'échantillons ; champ proche = échantillons nettement devant le pixel et devant la mise au point, en « scatter-as-gather » (couleur prémultipliée et couverture) ; champ du pixel = autres échantillons qui le couvrent, un fond plus loin borné pour ne pas baver sur un objet plus net | → `post.dof.near`, `post.dof.own` (RGBA16F, demi-résolution ; alpha de `own` : CoC) |
| `post.dof.composite` | mêmes carrés, mélangés sur place à la scène : net → champ du pixel selon \|CoC\| (agrandissement bilatéral), puis champ proche par-dessus | profondeur, champs → scène |
| `post.dof.scene`, `post.dof.copy` (scène RGBA32F seulement) | copie de la scène en RGBA16F, où l'effet travaille, puis retour : ni le filtrage ni le mélange ne sont garantis sur RGBA32F | scène → `post.dof.scene` → scène |
| `post.motion-blur.tiles-x`, `post.motion-blur.tiles` | TileMax séparable : demi-vecteur le plus long par tuile de K = ⌈maxBlurPixels / 2⌉ | AOV `motion` → `post.motion-blur.tiles` (RGBA16F) |
| `post.motion-blur.neighbor` | NeighborMax : le plus long des 3×3 tuiles voisines, et la longueur du plus court (G1447 : en deçà de 0,95 fois celle-ci, un échantillon compte entier sans lire mouvement ni profondeur) | → `post.motion-blur.neighbor` |
| `post.motion-blur.reconstruct`, `post.motion-blur.copy` | `sampleCount` échantillons le long du vecteur du voisinage, premier plan / fond par profondeur douce. Caméra immobile (G1444) : seulement les carrés de 64 pixels où un objet bouge (`motion_blur_squares.vert`), remis dans la scène par `copy` ; caméra qui bouge : toute l'image, sans copie sur une scène HDR | scène, AOV `motion`, profondeur → scène |

**Cercle de confusion** (lentille mince) : rayon(z) = K · (1 − S / z), K = ½ · hauteur image / `sensorHeight` · f² / (N (S − f)),
négatif devant la mise au point, borné à ± `maxCocRadius` ; égal à la moitié du diamètre donné par l'équation des lentilles
(test CPU). La focale vient du champ de vision (`proj[1][1]`) quand `focalLength` vaut 0 : l'image et le flou décrivent le même
objectif. Caméra orthographique : pas de profondeur de champ (G1034).

**Flou de mouvement** : structure de McGuire et al. 2012 (TileMax, NeighborMax, échantillons le long du vecteur du voisinage,
premier plan et fond séparés par la profondeur). Chaque échantillon prend la couleur de l'échantillon s'il passe sur le pixel
(premier plan dont le vecteur atteint le pixel) ou si le pixel, en mouvement, le laisse voir derrière lui, et la couleur du pixel
sinon : la traînée est une rampe linéaire de largeur vitesse × `shutter`, centrée sur la position courante (test GPU, à un pixel
près). Les cônes et le poids 1 / |v| du pixel de l'article raccourcissaient la traînée d'environ 20 %. Voisinage immobile : couleur
exacte (caméra et scène fixes : image identique avec ou sans l'effet).

**Profondeur** : les deux effets lisent la profondeur de la scène (D32F, reverse-Z, linéarisée avec `FrameData::proj`), qui couvre
aussi les objets instanciés et pilotés par le GPU ; `addCameraEffects` appelle `setDepthAsTextureEnabled(true)`. Le flou de
mouvement demande l'AOV `motion` tant qu'il est enregistré (comme le TAA). **Ordre** : `addTemporalAntiAliasing` →
`addCameraEffects` → `addPostEffects` (test « graph order » : `aa.taa.*` → `post.dof.*` → `post.motion-blur.*` → `post.bloom.*` →
`post.tonemap`).

```cpp
auto post = PostContext::create(context);
auto taa = addTemporalAntiAliasing(renderer, *post);
auto camera = addCameraEffects(renderer, *post);           // après le TAA, avant addPostEffects
auto fx = addPostEffects(renderer, device, library, pipelines, shaderDir);
camera->depthOfField->settings().focusDistance = 5.0f;     // m
camera->depthOfField->settings().aperture = 1.4f;          // f/1.4
camera->depthOfField->setEnabled(true);
camera->motionBlur->setEnabled(true);                      // shutter 0,5 : obturateur à 180°
```

Coût GPU (cas « REN-20a GPU cost », 960 × 540, minuteries GPU du graphe, Intel Arc **partagé avec d'autres lots**, indicatif) :
voir `docs/STATUS.md` (section M10 bis L2). Limites (G1030 à G1034) : objets instanciés et GPU sans vecteur de mouvement (G169,
traité au lot L10 ; restent les foules, G1140), ciel sans flou de caméra, transparents hors de la profondeur, bokeh circulaire sans forme ni points lumineux
étalés.

### Résolution dynamique (M10 bis L4 : REN-20b, noyau)

`DynamicResolution` (`dynamic_resolution.hpp`, `src/renderer/dynamic_resolution.cpp`) choisit l'échelle de rendu de
`SceneRenderer` d'après le temps GPU de l'image et un budget. **Désactivé par défaut** (`setEnabled`) : `beginFrame` ne touche alors
ni au renderer ni à l'encodeur. Noms d'Unreal (`r.DynamicRes.*`) et d'Unity (`DynamicResolutionHandler`) : `targetFrameTimeMs`,
`minScale`, `maxScale`, `scaleStep`, plus `historyFrames` (HistorySize), `headroom` (TargetedGPUHeadRoomPercentage / 100),
`cooldownFrames`, `maxStepsDown`, `maxStepsUp`. Réglages hors bornes : `kInvalidArgument` (`create`, `setSettings`, `validate`).

**Filtre** (CPU, déterministe, testé sans GPU) : échelles en grille (niveau 0 = `maxScale`, niveau k = `maxScale` − k · `scaleStep`,
le dernier = `minScale` ; le niveau est un entier, l'échelle 1 est exacte) ; moyenne glissante de `historyFrames` temps ; descente si
la moyenne dépasse le budget, remontée seulement sous budget × (1 − `headroom`), rien entre les deux ; niveau visé d'après un coût
proportionnel au nombre de pixels (échelle²), au milieu de la bande ; au plus `maxStepsDown` niveaux en descente et `maxStepsUp` en
remontée ; après un changement, moyenne vidée et `cooldownFrames` temps ignorés (les mesures arrivent en retard).

**Branchement.** `attachGpuTimer(device)` lit `Capabilities::timestampQueries` (sans elles : `kUnsupported`, et l'application peut
donner un autre temps à `update`) et crée un anneau de `GpuTimer` (framesInFlight + 1). `beginFrame(renderer, encoder)`, avant
`SceneRenderer::beginFrame`, lit sans bloquer les mesures terminées (dans l'ordre ; une mesure prise à un autre niveau est écartée),
pose l'échelle par `setRenderScale` et commence la mesure ; `endFrame(encoder)`, après `SceneRenderer::endFrame`, la termine. La
scène, ses AOV et les post-traitements sont rendus à échelle × sortie ; la passe `upscale` existante (mode actif,
`BilinearBlitUpscaleMode` par défaut) remet l'image à la taille de sortie ; FSR1 (EASU + RCAS, M10 bis L4b) s'y branche à la
place du bilinéaire (« FSR1 » plus bas). À l'échelle 1, `setRenderScale(1)` coupe la mise à l'échelle (copie 1:1) : image identique à l'octet (règle 2).
Désactivé après avoir piloté, le renderer retrouve l'échelle et la mise à l'échelle qu'il avait avant.

**Cibles.** Elles sont refaites seulement quand l'échelle change (cible de scène `reconfigure`, graphe reconstruit, transitoires à
la nouvelle taille, historique temporel repris) : la grille, l'hystérésis et le refroidissement espacent les changements d'au moins
`cooldownFrames` + `historyFrames` images (11 par défaut), et à échelle stable ni la cible ni le graphe ne bougent (test). Une
allocation unique à `maxScale` avec un viewport réduit n'est pas retenue : chaque passe qui lit la scène (TAA, SSR, SSAO,
profondeur de champ, flou de mouvement, bloom, tonemapping, FXAA/SMAA, transitoires des plugins déclarés à `renderSize`) devrait
borner ses coordonnées au sous-rectangle (G1051).

```cpp
auto dynamic = DynamicResolution::create({.targetFrameTimeMs = 16.6f, .minScale = 0.5f, .maxScale = 1.0f, .scaleStep = 0.05f});
if (auto timer = dynamic->attachGpuTimer(device); !timer) { /* kUnsupported : donner un temps à dynamic->update(ms) */ }
dynamic->setEnabled(true);
// chaque image :
dynamic->beginFrame(renderer, encoder);
renderer.beginFrame(encoder); /* dessins */ renderer.endFrame(output);
dynamic->endFrame(encoder);
```

Tests : `tests/renderer/dynamic_resolution_tests.cpp` (suite CPU `renderer/dynamic-resolution` : réglages refusés, grille,
convergence vers le budget, aucune oscillation avec un bruit fixé par graine, pas bornés, hystérésis, refroidissement ; suite
`renderer/dynamic-resolution/gpu`, OpenGL et Vulkan, validation à 0 : demi-taille puis agrandissement bilinéaire, échelle 1
identique à l'octet, minuteries GPU qui pilotent l'échelle, cible et graphe gardés à échelle stable, coût). Limites : G1050 à
G1054 (FSR1, viewport réduit, historique du TAA repris, Metal non vérifié). Application : `Application::setDynamicResolution`
(option `--dynamic-resolution MS`) ; API simple : `Game::setDynamicResolution(targetFrameMs, minScale)` ; démo :
`--dynamic-resolution MS` (REN-20, A162 point 10).

### FSR1 (M10 bis L4b : REN-20b)

`Fsr1UpscaleMode` (`fsr1.hpp`, `src/renderer/fsr1.cpp`) est un `IUpscaleMode` nommé « fsr1 » : AMD FidelityFX Super Resolution 1,
**porté du code d'AMD** (A139 Q5 ; `ffx_fsr1.h` et `ffx_a.h` v1.20210629, licence MIT). Seuls les shaders sont portés, en GLSL 450,
avec l'en-tête de licence d'AMD : `shaders/rhi/post/fsr1_common.glsl` (fonctions de `ffx_a.h`, dont les approximations de
M. Drobot), `fsr1_easu.frag` (`FsrEasuF` 32 bits) et `fsr1_rcas.frag` (`FsrRcasF` 32 bits, alpha transmis). Mentions reprises dans
`THIRD_PARTY_NOTICES.md` à la racine (copié dans le paquet du moteur). Écarts du port, notés en tête des shaders : shaders de
fragments au lieu du compute, constantes en flottants par push constants, lectures de RCAS bornées au bord, dénominateurs des
limiteurs de RCAS écartés de 0 (un `max` avec NaN n'est pas défini en GLSL).

**Deux passes** dans la passe `upscale` du graphe : EASU (Edge Adaptive Spatial Upsampling : lanczos 2 approché, orienté et étiré
le long des contours, 12 texels, borné au min et max des 4 texels voisins ; égaux à 1/1024 près, leur moyenne suffit et les huit
autres ne sont pas lus, G1494) de la résolution de rendu vers
une texture intermédiaire à la taille de sortie (RGBA8, RGBA16F si la source ou la sortie est en flottants), puis RCAS (Robust
Contrast Adaptive Sharpening : croix de 5 texels, lobe négatif le plus fort qui ne sort pas de [0, 1]) vers la destination.
`Fsr1Settings::sharpness` est en stops comme `FsrRcasCon` (0 = maximum, chaque stop divise la netteté par 2 ; défaut 0,2) ;
`sharpen = false` garde EASU seul, écrit directement dans la destination. Réglages hors bornes ([0, 20], fini) : `kInvalidArgument`.

**Choisi par l'application**, jamais par défaut : `enableFsr1(renderer, context)` crée, enregistre et active le mode ; le mode
actif par défaut reste `bilinear-blit` (image inchangée, règle 2). `setActiveUpscaleMode("bilinear-blit")` revient au bilinéaire
(la texture intermédiaire est alors libérée, `shutdown`).

**Ordre** (recommandation d'AMD : « after tonemapping but before film grain or composite of the UI ») : la passe `upscale` lit la
scène avec `readFinal`, donc après tous les plugins qui la post-traitent (TAA, bloom, tonemapping, étalonnage, FXAA/SMAA,
vignettage) : FSR1 travaille sur l'image tonemappée et anticrénelée, à la résolution de rendu ; l'interface est composée ensuite.
Aucun changement d'ordre n'a été nécessaire. Sans tonemapping, une scène HDR est hors des conditions d'emploi de FSR1 (G1082).

**Résolution dynamique.** `DynamicResolution` change l'échelle ; le mode recalcule les constantes d'EASU (`fsr1EasuConstants`,
formules de `FsrEasuCon`) à chaque changement de taille de la source ou de la sortie (`constantUpdates`), et ne refait la texture
intermédiaire que si la taille ou le format de sortie change (`intermediateAllocations`). À l'échelle 1, `setRenderScale(1)` coupe
la mise à l'échelle : copie 1:1, FSR1 n'est pas exécuté, image identique à l'octet.

```cpp
auto fsr = rd::enableFsr1(*renderer, *context);            // mode « fsr1 » actif
(*fsr)->setSettings({.sharpness = 0.5f});                   // facultatif
dynamic->setEnabled(true);                                  // ou renderer->setRenderScale(0.77f)
```

Tests : `tests/renderer/fsr1_tests.cpp` (suite CPU `renderer/fsr1` : constantes, netteté, réglages refusés ; suite
`renderer/fsr1/gpu`, OpenGL et Vulkan, validation à 0 : contours d'une mire plus nets qu'en bilinéaire aux échelles 0,5 et 0,77,
image plate qui reste plate, échelle 1 et mode bilinéaire identiques à l'octet, constantes recalculées avec la résolution
dynamique, coût en 1080p). Limites : G1080 à G1084.

### TAAU (M10 bis L13 : REN-20c)

`TaauUpscaleMode` (`taau.hpp`, `src/renderer/taau.cpp`, `shaders/rhi/post/taau_resolve.frag`) est un `IAdvancedUpscaleMode`
nommé « taau », écrit ici (approche d'Unreal : B. Karis, « High Quality Temporal Supersampling », 2014 ; écrêtage de variance de
M. Salvi, 2016). La scène est rendue à échelle réduite avec le jitter de Halton(2,3) du renderer ; le mode accumule ses échantillons
dans un **historique à la taille de sortie** (couleur RGBA16F, information RGBA16F : poids accumulé, mouvement ; double tampon).

**Résolution** (une invocation par pixel de sortie) : les 3 × 3 pixels de rendu autour du pixel ; l'échantillon du pixel i est en
i + 0,5 + décalage (`taauSampleOffset` : (−jx · W / 2, +jy · H / 2), repère A26) et pèse exp(−2,29 d²), d mesuré en pixels de
**sortie** (`taauSampleWeight`, Blackman-Harris approchée) ; mouvement pris au pixel le plus proche de la caméra (profondeur
reverse-Z, si elle est échantillonnable) ; historique reprojeté (uv − mouvement), lu en Catmull-Rom (5 lectures bilinéaires),
écarté hors de l'image, à la demande, ou progressivement si son mouvement diffère de plus de `motionTolerancePixels` (désocclusion),
puis écrêté dans la boîte moyenne ± `clipGamma` × écart type (∩ min/max) du voisinage en YCoCg ; résultat = moyenne pondérée
(poids d'historique borné à `maxAccumulatedWeight`). Tant que l'historique est faible (première image, rejet), une reconstruction
lissée (même gaussienne en pixels de rendu, poids 0,1) comble les pixels de sortie loin de tout échantillon. Puis RCAS de FSR1
(`sharpen`) ou copie vers la destination.

**Jitter selon l'échelle** : `jitterSequenceLength(scale)` = ceil(8 / s²) dans [8, 64] (32 phases à 50 %), lue par
`SceneRenderer::beginFrame` (`jitterSequenceLengthInUse`). **Historique et échelle (G1052)** : à la taille de sortie, il traverse
les changements d'échelle (`TaauStats::renderSizeChanges`) ; il est refait si la sortie change de taille, ignoré à la demande de
`resetTemporalHistory` ou après une image où le TAAU n'a pas tourné (mise à l'échelle coupée, image ratée). **Échelle 1** : le mode tourne encore (`runsAtNativeScale`), c'est alors un TAA à la taille de sortie.
Ces deux crochets et la réinitialisation d'un historique propre au mode sont les ajouts d'interface d'A147.

**Choisi par l'application** : `enableTaau(renderer, context)` crée, enregistre et active le mode, et demande les vecteurs de
mouvement et la profondeur échantillonnable. Il **remplace le TAA** (`TaaFeature`) : `beginFrame` écrit un avertissement (une fois)
si un plugin qui veut le jitter est actif en même temps. Place : la passe `upscale`, comme FSR1, sur l'image tonemappée (G1116).

```cpp
auto taau = rd::enableTaau(*renderer, *context);   // mode « taau » actif, mouvement et profondeur demandés
renderer->setRenderScale(0.5f);                     // ou DynamicResolution
renderer->resetTemporalHistory();                   // coupure de caméra
```

Tests : `tests/renderer/taau_tests.cpp` (suite CPU `renderer/taau` : longueur du jitter, décalage, poids, réglages refusés ;
suite `renderer/taau/gpu`, OpenGL et Vulkan, validation à 0 : jitter selon l'échelle et exécution à l'échelle 1, règle 2,
historique gardé aux changements d'échelle, convergence vers une référence suréchantillonnée, accord des backends, rejet par
écrêtage et par le mouvement, coût en 1080p). Démo : `--upscale bilinear|fsr1|taau`, `--render-scale S`. Application : `Application::setUpscaler` (mêmes options) ; API
simple : `Game::setUpscaler(Upscaler::Bilinear|Fsr1|Taau, renderScale)` (REN-20, A162 point 10). Limites : G1116 à G1119.

### UV2 des lightmaps (M10 L7c-1 : REN-16, A138)

Premier des sept sous-lots des lightmaps : l'UV2 (TEXCOORD_1) va jusqu'au GPU ; rien ne la lit encore, sauf une vue de debug.

| En-tête / fichier | Rôle |
| --- | --- |
| `mesh.hpp` | `MeshData::lightmapUvs` (2 flottants par sommet) : **second flux de sommets**, tampon à part (`Mesh::lightmapUvBuffer`, `hasLightmapUvs`), liaison 2 (`Mesh::kLightmapUvBinding`), emplacement 11 (`kLightmapUvLocation`), `lightmapUvLayout()`, `lightmapUvAttribute()`. Il n'est PAS dans `vertexBuffers()` / `vertexAttributes()` : les dessins qui ne lisent pas l'UV2 (ombres, captures, instances, transparents) ne changent pas. L'instanciation garde la liaison 1 ; un attribut à l'emplacement 11 est refusé avec des UV2 |
| `scene_renderer.hpp` | `record` ajoute le flux (disposition et attribut) à l'état du pipeline et lie le tampon à la liaison 2 seulement si le programme le lit (`readsLightmapUv` : les programmes de la vue `uv2` et, depuis L7c-6, les variantes `OROSMO_LIGHTMAP`) |
| `mesh_builder.hpp` | `MeshBuilder::enableLightmapUvs(packMargin = 2, resolution = 64)` : UV2 **analytiques** des formes ajoutées ensuite (boîte : une chart par face, 3 × 2 pour un cube ; plan : le carré entier ; sphère : une demi-bande de latitude par chart, trapèze à la taille de la bande), rangées sur des étagères dans [0, 1]² à une même échelle (même densité de texels), `packMargin` texels entre deux charts à `resolution`, la moitié au bord ; `addVertex(vertex, lightmapUv)` (UV2 donnée) ; `lightmapUvs()` ; `build` remplit `MeshData::lightmapUvs`. Sans `enableLightmapUvs`, `build` donne exactement les données d'avant ; avec, la boîte et le plan gardent leurs sommets, la sphère dédouble ceux des bords de bandes |
| `shaders/rhi/mesh.vert`, `mesh_textured.vert`, `mesh_pbr.vert` | sous `OROSMO_LIGHTMAP` : `in vec2 aLightmapUv` (emplacement 11), recopiée en `out vec2 lightmapUv` (emplacement 11) |
| `shaders/rhi/debug_view.frag` | `OROSMO_DEBUG_VIEW 4` : rouge = u, vert = v, bleu 0,15, damier de 8 × 8 cases (facteur 1 ou 0,75) ; sans `OROSMO_LIGHTMAP` (maillage sans UV2) : gris violet (0,25 ; 0,1 ; 0,25) |

Vue de debug : `SceneRenderer::setDebugView(DebugView::kLightmapUv)` (nom `uv2`, démo : `--debug-view uv2`). Quatre programmes : avec ou
sans UV2, texturé ou non. Les UV2 des modèles viennent de `assets` (`generateLightmapUvs`, `.omesh` v2 ; `src/assets/README.md`).
Preuves et limites : `docs/STATUS.md` (M10 lot L7c-1), G1005 à G1009.

### Lightmaps : traceur CPU (M10 L7c-3 et L7c-4 : REN-16, A138)

Premiers morceaux des lightmaps (proposition A138, path tracing sur CPU) : la BVH, le traceur, la lumière directe (L7c-3) et la
lumière indirecte à plusieurs rebonds (L7c-4) en des points de surface. Code CPU seul, sans GPU ; `bakeLightmaps` (L7c-6) le chaîne
avec l'atlas (L7c-2) et le débruitage (L7c-5). Noms d'Unity (Progressive Lightmapper) pour les réglages, de glTF pour les
matériaux.

| En-tête | Rôle |
| --- | --- |
| `lightmap_settings.hpp` | `LightmapSettings` (`texelsPerUnit`, `maxAtlasSize`, `padding`, `directSamples`, `indirectSamples`, `environmentSamples`, `bounces`, `backfaceTolerance`, `denoise`, `seed`), `LightmapQuality::kPreview` (16 échantillons, 1 rebond) / `kMedium` (défaut : 64, 2 rebonds) / `kHigh` (256, 3 rebonds), `fromQuality`, `validate`. Le traceur lit `directSamples`, `environmentSamples`, `indirectSamples`, `bounces`, `backfaceTolerance` et `seed` ; les autres champs servent à L7c-2 et L7c-5 |
| `triangle_bvh.hpp` | `TriangleBvh::build(span<BvhTriangle>)` : BVH2 SAH binnée (16 cases × 3 axes, feuilles de 4), même arbre octet pour octet partout ; `closestHit` / `anyHit` (`BvhRay` : origine, direction, `tMax`, masque ; `BvhHit` : t, primitive, objet, barycentriques) ; disposition plate `nodes()` (32 octets) et `triangles()` (48 octets), lisible en GLSL telle quelle ; `bvhClosestHitBruteForce` (référence) |
| `lightmap_tracer.hpp` | `LightmapScene` (triangles monde avec objet, matériau et `uvs`, face avant dans le sens trigonométrique ; `LightmapMaterial` = `baseColor`, `baseColorTexture`, `emission`, `doubleSided` ; `LightmapTexture` RGB linéaire ; `LightmapLight` = `Light` + `sourceRadius` / `sourceAngle` de L4 ; `LightmapSky` = ambiante + SH de l'IBL) ; `LightmapTracer::bake(scene, points, settings, radiance[, validity])` (interface en données simples, règle 14) ; `CpuLightmapTracer(TaskSystem *)` ; briques : `lightmapDirect`, `lightmapIndirect` (→ `LightmapIndirect{radiance, valid}`), `lightmapAlbedo`, `lightmapRandom` (hachage sans état), `lightmapOffsetOrigin`, `lightmapBvhTriangles` |

**Valeur rendue** : irradiance / π dans la convention des lumières du moteur (celle des SH de L6 : une surface face à une lumière
d'intensité I reçoit I ; diffus = albédo × valeur). Next event estimation par lumière :

- ponctuelle, projecteur : atténuation fenêtrée et cône du temps réel, n·l ; ombre nette (`sourceRadius = 0`) ou douce (disque de
  `sourceRadius` face au point ; négatif : 0,1 m comme L4) ;
- directionnelle : n·l ; pénombre par le diamètre apparent `sourceAngle` (degrés ; négatif : 0,5357°, comme L4) ;
- rectangle, disque : facteur de forme exact du polygone coupé à l'horizon (le diffus LTC du temps réel, sans table) × fenêtre ;
  pénombre par des points tirés sur la vraie surface ;
- ciel : ambiante (et lumières `kAmbient`) + environnement en SH, occulté par `environmentSamples` rayons tirés selon le cosinus.

L'ombre est un rapport (« ratio estimator ») : valeur sans ombre exacte × part visible pondérée. Hors pénombre, le résultat est exact
et sans bruit ; une ombre totale donne exactement 0. Origine des rayons décalée de quelques ulps le long de la normale (Wächter et
Binder) contre l'acné.

**Rebonds** (L7c-4, `src/renderer/lightmap/lightmap_indirect.cpp`) : path tracing de `indirectSamples` chemins par point, au plus
`bounces` rebonds. Valeur d'un texel = direct (L7c-3) + indirect, toujours en irradiance / π.

- Chaque segment part selon le cosinus (le premier est stratifié). À chaque impact sur une face avant (ou d'un matériau
  `doubleSided`) : l'émission du matériau s'ajoute (radiance, comme `setGlow`) ; l'albédo (`baseColor` × texture bilinéaire répétée)
  multiplie le poids du chemin ; next event estimation de chaque lumière (un échantillon, mêmes fonctions que le direct) ; roulette
  russe à partir du 2e rebond (survie = max(poids), tirée par le hachage).
- Le dernier segment ne ramasse que l'émission et le ciel. Un segment qui s'échappe ramasse le ciel, sauf le premier (déjà dans
  le direct). Une face arrière d'un matériau simple face arrête le chemin.
- Chaque source n'est vue que par une stratégie (lumières : NEE ; émission et ciel des rebonds : segments) : ni double compte ni
  MIS. Dans une boîte fermée d'albédo ρ qui émet Le, N rebonds donnent Le (1 + ρ + … + ρᴺ) (test du four blanc).
- `bounces = 0` : aucun rayon indirect, exactement le direct de L7c-3 (l'émission des matériaux demande au moins un rebond, comme
  la lumière indirecte d'Unity).

**Texels invalides** (« Backface Tolerance » d'Unity, `backfaceTolerance` = 0,9) : si moins de 90 % des premiers segments qui
touchent une surface voient une face avant (ou `doubleSided`), le point est dans un objet. `bake` écrit alors 0 dans le masque
`validity` (1 sinon ; 0 aussi pour une normale nulle) et garde la radiance calculée, que la dilatation (L7c-5) remplacera. Le masque
ne dépend pas de `bounces` (mêmes premiers rayons, tirés aussi avec 0 rebond).

**Déterminisme** (règle 9) : nombres tirés par un hachage sans état (PCG hash sur graine, point, rebond, échantillon, dimension :
la même formule en GLSL refera les mêmes échantillons), échantillons stratifiés (grille m × m) ; chaque point écrit sa case ;
aucune fonction transcendante de la libm (sinus, cosinus, arc tangente en polynômes, `src/renderer/lightmap/lightmap_sampling.hpp`),
contrôlé par `tools/check_deterministic_math.py`. Les rebonds tirent leurs nombres sur (point, rebond ≥ 1, chemin, dimension) :
direction 0-1, roulette 2, NEE 3 + 2k. Mêmes octets avec 1 ou 8 threads ; deux sommes de contrôle figées dans le test (direct seul,
et rebonds avec matériaux, émission et texels invalides), vérifiées par la CI sur toutes les plateformes.

```cpp
LightmapScene scene;                                   // triangles monde, lumières, ciel
scene.lights.push_back({.light = rectLight({.position = {0, 4, 0}, .width = 1, .height = 1, .intensity = 5})});
core::TaskSystem tasks;
CpuLightmapTracer tracer(&tasks);
std::vector<glm::vec3> radiance(points.size());        // points : LightmapSurfacePoint (position, normale)
std::vector<std::uint8_t> validity(points.size());     // 1 valide, 0 dans un objet (dilatation, L7c-5)
auto ok = tracer.bake(scene, points, LightmapSettings::fromQuality(LightmapQuality::kMedium), radiance, validity);
```

Tests : `tests/renderer/lightmap_tracer_tests.cpp`, suite `lightmap/tracer` (sans GPU). Limites : G1010 à G1014, G1025 à G1029.

### Lightmaps : traceur GPU (M10 bis L14 : REN-16, EXT-03 ; A155)

Le même tracé que `CpuLightmapTracer` en compute (*Progressive GPU* d'Unity), par le tracé de rayons d'EXT-03
(`ray_query.glsl` : ray queries du pilote si le périphérique les a, sinon la BVH logicielle sur le GPU). Même interface
(`LightmapTracer::bake`), mêmes entrées, mêmes sorties (radiance, validité, indirect, variance), mêmes erreurs. Le CPU reste le
défaut : son fichier est le même à l'octet sur toutes les plateformes (règle 9).

| En-tête | Rôle |
| --- | --- |
| `lightmap_settings.hpp` | `Lightmapper` (`kCpu` défaut, `kGpu`, `kAuto`), `lightmapperName`, champ `LightmapSettings::lightmapper` (refusé par `validate` s'il est inconnu) |
| `lightmap_gpu_tracer.hpp` | `GpuLightmapTracer::create(RenderContext&, GpuLightmapTracerDesc)` (`kUnsupported` sans compute ou avec moins de `kLightmapGpuBindings` = 7 *storage buffers*), `bake`, `stats` (bilan cumulé : voie, appels, lots, temps), `resetStats` ; `GpuLightmapTracerDesc` (`allowHardware`, `raysPerDispatch`) ; `gpuLightmapperSupported(caps)`, `chooseLightmapper(wanted, caps)`, `makeLightmapTracer(settings, context, tasks)` → `LightmapTracerChoice` (`tracer`, `used`, `reason`) |

- **Mêmes chemins que le CPU** : `shaders/rhi/lightmap_trace.comp` porte le hachage PCG, les strates, les polynômes de sinus,
  cosinus et arc tangente, le décalage d'origine, le facteur de forme des polygones et la texture bilinéaire répétée ; les constantes
  de chaque lumière (cônes, disques en 16 côtés, soleils) et les grilles de strates sont calculées sur le CPU par les fonctions du
  traceur CPU. Bornes des rayons du CPU (0 < t < tMax) dans celles, fermées, de `ray_query.glsl` ; en voie matérielle, les touches
  à moins de 1e-5 × la taille de l'origine sont ignorées (le test de triangle du pilote n'est pas celui du CPU). Écart mesuré au
  CPU : 8,5e-7 relatif au plus par point (G1180).
- **Un seul appel de chaque fonction de tracé** (règle de G1155) : une machine à états (lumières, ciel, chemin, segment) fait un
  tour de boucle par rayon ; boucles bornées qui sortent par `break` (lavapipe de Mesa 25.2, G1176). La boucle principale est
  bornée par `maxSteps` (constante poussée) : `lightmapGpuStepBound`, le nombre exact de tours au pire pour un point, plus
  `kLightmapGpuStepMargin` (64). Un point qui l'atteint sort à 0 et invalide (variance -1 dans le tampon) ; le CPU le compte
  (`GpuLightmapTracerStats::stepLimitPoints`) et l'écrit au journal (revue de la PR #152, G1182).
- **Liaisons** : un programme à part (groupe 0) : les 4 d'EXT-03 (0 à 3), la scène (4, un tableau de mots : en-tête, ciel,
  lumières, matériaux, textures, triangles de 64 octets, texels), les points (5) et les sorties (6) ; constantes poussées de 68
  octets (lot, réglages, graine, strates, borne de la boucle).
- **Lots** : au plus `raysPerDispatch` rayons (4 194 304) par envoi, de 1 à 1 048 576 points (un point qui demande plus de rayons
  que `raysPerDispatch` fait un lot à lui seul) ; chaque lot est attendu et relu.
- **Choix** (`makeLightmapTracer`) : `kCpu` → CPU ; `kGpu` → GPU si possible, sinon CPU avec un avertissement (la raison) ;
  `kAuto` → pareil, message d'information. `Application` (`--bake-lighting`, `orosmo bake`) le prend dans les réglages
  (`--lightmapper cpu|gpu|auto` l'emporte) et refait sur le CPU une cuisson GPU qui échoue en route (G1185). La ligne
  « Lightmaps baked: … lightmapper gpu, N ms (GPU: scene and program …, trace …) » donne le traceur pris.
- **Déterminisme** : mêmes octets d'une cuisson GPU à l'autre sur une machine (lots ou non) ; d'un GPU à l'autre, les derniers bits
  peuvent changer (G1181).

```cpp
LightmapSettings settings = LightmapSettings::fromQuality(LightmapQuality::kMedium);
settings.lightmapper = Lightmapper::kGpu;               // ou kAuto ; kCpu (défaut) : mêmes octets partout
core::TaskSystem tasks;
LightmapTracerChoice choice = makeLightmapTracer(settings, &context, &tasks); // context : RenderContext ; nullptr : CPU
auto data = bakeLightmaps(std::move(input), *choice.tracer, &tasks);           // choice.used : le traceur pris
```

Tests : `tests/renderer/lightmap_gpu_tracer_tests.cpp` (suites `lightmap/tracer` pour le choix, `renderer/lightmap/gpu-tracer` :
GPU contre CPU sur les scènes de référence, déterminisme, repli, temps indicatif), `tests/renderer/lightmap_render_tests.cpp`
(rendu d'une pièce cuite sur GPU), `tests/app/simple_lightmap_tests.cpp` (API simple et `--lightmapper`). Limites : G1180 à G1189.

### Tracé de rayons : `RayTracingScene` et `ray_query.glsl` (M10 bis L7 : EXT-03, A139 Q10 et Q11)

Accès au tracé de rayons pour les plugins (ombres, occlusion ambiante, voxels, effets de l'auteur) sans toucher au cœur ni aux
backends (règle 14). Rien ne change tant qu'aucun plugin ne crée de `RayTracingScene` (règle 2). Ray queries seulement, ni pipeline
de ray tracing ni shader binding table (A139 Q11). Guide : site, « Avancé › Tracé de rayons ».

| En-tête | Rôle |
| --- | --- |
| `ray_tracing_scene.hpp` | `RayTracingScene::create(device, RayTracingSceneDesc)` : maillages (`addMesh` : une ou plusieurs `RayTracingGeometry`, ou un `MeshData`), instances (`addInstance` : maillage, transformation affine, `instanceId` sur 24 bits, masque sur 8 bits ; `setTransform`, `setInstance`, `removeInstance`), `commit(encoder)` (avant les commandes qui tracent), `shaderDefines()` (`OROSMO_RT_HARDWARE` ou `OROSMO_RT_SOFTWARE`), `appendBindings(entries, firstBinding)` et `bindingsRevision()` (refaire le groupe quand elle change), `stats()`, `softwareBvh()`. Repli : `RayTracingFallback::kSoftware` (défaut), `kDisable`, `kCustom` ; voie : `RayTracingMode` (`mode()`, `supported()`), choisie par `chooseRayTracingMode(caps, fallback, allowHardware)` |
| `ray_tracing_bvh.hpp` | `RayTracingBvh` : BVH à deux niveaux sur CPU (un `TriangleBvh` par maillage, repère du maillage ; `buildBoxBvh` sur les boîtes des instances), à plat pour des storage buffers (`nodes()`, `triangles()`, `instances()` : `RayTracingGpuInstance` de 112 octets, `header()`) ; parcours CPU identique au GLSL (`closestHit`, `anyHit` → `RayTracingHit`) ; `validateRayTracingGeometries`, `validateRayTracingTransform`, `rayTracingRows` (lignes 3 × 4 et inverse, écrite ici) |
| `triangle_bvh.hpp` | `buildBoxBvh(span<BvhBounds>)` → `BoxBvh` (nœuds, ordre des feuilles) : même construction que `TriangleBvh::build`, partagée (le code de L7c-3 est déplacé dans une fonction commune, octets inchangés) |
| `shaders/include/orosmo/ray_query.glsl` | `rtTraceClosest(origin, tMin, direction, tMax, cullMask, out RtHit)`, `rtTraceAny(...)`, `rtHitTriangle`, `rtHitNormal`, `rtHitPosition` ; `RtHit` = t, `instanceIndex`, `instanceId`, `geometry`, `primitive` (dans la géométrie), `barycentrics`, `triangle`. Liaisons `ORO_RT_SET` / `ORO_RT_BINDING` (0 / 0 par défaut, 4 réservées), pile `ORO_RT_STACK_SIZE` (64) |

**Voies** (`chooseRayTracingMode`, règle 11) : matérielle si `allowHardware`, `Capabilities::rayQuery` et `accelerationStructure`
(Vulkan créé avec `DeviceDesc::enableRayQuery`) : une BLAS par maillage (sommets et indices dans des tampons
`kAccelerationStructureInput`), une TLAS (capacité `instanceCapacity`, recréée deux fois plus grande au besoin), construite au
`commit`, ou mise à jour en place (`kUpdate`) quand seules des transformations ont changé. Sinon `fallback` : `kSoftware` si
`Capabilities::compute` et au moins 4 emplacements de storage buffers (OpenGL 4.3 compris), sinon `kDisabled` ; `kDisable` donne
`kDisabled` (avertissement unique, `supported()` faux : l'effet se retire) ; `kCustom` ne construit rien (le plugin a son propre
repli). Hors `supported()`, `addMesh`, `addInstance` et `commit` rendent `kUnsupported`, `shaderDefines()` et `appendBindings` rien.

**Disposition** (storage buffers, std430) : liaison +0 la TLAS (matériel) ou les nœuds des deux niveaux (logiciel : `BvhNode`,
32 octets ; les maillages d'abord, la TLAS à partir de `header.tlasRoot`) ; +1 les triangles (`BvhPackedTriangle`, 48 octets ;
logiciel : dans l'ordre des feuilles ; matériel : dans l'ordre des primitives, pour `rtHitTriangle`) ; +2 l'en-tête (`uvec4` :
racine de la TLAS, instances, nœuds, triangles) suivi des instances (lignes objet → monde et monde → objet, racine du maillage,
identifiant, masque, première géométrie ; logiciel : dans l'ordre des feuilles de la TLAS) ; +3 (matériel) le premier triangle de
chaque géométrie. Le parcours logiciel est celui des lightmaps (boîtes agrandies de 2 γ₃, inverse sûr de la direction,
Möller-Trumbore double face), en deux niveaux : rayon transformé dans le repère du maillage (même t), meilleur t partagé pour élaguer.

**Même résultat** : t, instance, géométrie, primitive (dans la géométrie, comme `rayQueryGetIntersectionPrimitiveIndexEXT`) et
barycentriques (poids de p1 et p2) sont les mêmes en matériel et en logiciel aux arrondis près. Triangles vus des deux côtés,
tous opaques (pas de test alpha) ; un triangle est vu pour `tMin <= t <= tMax`. `instanceIndex` et `triangle` sont internes (ils
changent d'une voie et d'un commit à l'autre). **Déterminisme** (règle 9) : la BVH logicielle donne les mêmes octets pour les mêmes
maillages et instances (inverse des transformations et boîtes en `+ - * /` sur des scalaires ; `tools/check_deterministic_math.py`
surveille `ray_tracing_bvh.*`) ; somme figée dans le test.

```cpp
auto scene = rd::RayTracingScene::create(device).value();      // kHardware, kSoftware ou kDisabled selon Capabilities
if (scene->supported()) {
    auto box = scene->addMesh(rd::MeshBuilder().addBox({0.5f, 0.5f, 0.5f}).build()).value();
    auto id = scene->addInstance({.mesh = box, .transform = model, .instanceId = 7}).value();
    // Shader : #include "orosmo/ray_query.glsl" juste après #version, compilé avec scene->shaderDefines().
    scene->commit(encoder);                                    // avant le dispatch, dans le même encodeur
    rhi::BindGroupDesc group;
    scene->appendBindings(group.entries, 0);                   // liaisons 0 à 3 ; celles du plugin à partir de 4
}
```

Tests : `tests/renderer/ray_tracing_tests.cpp`, suites `raytracing/bvh` (sans GPU) et `renderer/raytracing` (GPU). Limites :
G1105 à G1114.

### Lightmaps : atlas et texel G-buffer (M10 L7c-2 : REN-16, A138)

Deuxième sous-lot : où chaque instance statique range sa lightmap, et quel point de surface chaque texel représente. Code CPU,
sans GPU, déterministe (règle 9 : `tools/check_deterministic_math.py` couvre `src/renderer/lightmap/` et l'en-tête).

| En-tête / fichier | Rôle |
| --- | --- |
| `lightmap_atlas.hpp` | réglages : `texelsPerUnit`, `maxAtlasSize`, `padding` de `LightmapSettings` ; `LightmapAtlasInstance` (positions, normales, UV2, indices, `transform`, `lightmapScale`, `resolution`), `measureLightmapInstance` (aire monde, aire UV2), `lightmapRectSize`, `packLightmapAtlas`, `buildLightmapAtlas` → `LightmapAtlas` (`pageSize`, `pageCount`, `LightmapAtlasRect` : page, x, y, size, `scaleOffset`, `texelDensity`) ; `rasterizeLightmapGBuffer` → `LightmapGBuffer` ; `lightmapTexelDensityImage` |
| `src/renderer/lightmap/lightmap_atlas.cpp` | taille des carrés, packing **skyline** bottom-left maison |
| `src/renderer/lightmap/lightmap_gbuffer.cpp` | rastérisation conservative et sur-échantillonnée en espace UV2, vue « texel density » |

- **Taille** d'une instance : carré de ⌈`texelsPerUnit` × `lightmapScale` × √(aire monde / aire UV2)⌉ texels, borné à
  [1, `maxAtlasSize`] ; `resolution` > 0 l'impose. L'aire UV2 (part de [0, 1]² couverte par les charts) corrige les marges des UV2 :
  la densité obtenue (`texelDensity`) est `texelsPerUnit` × `lightmapScale`, arrondie au texel supérieur.
- **Packing** : carrés triés par taille décroissante (tri stable : à égalité, l'indice), placés au plus bas puis au plus à gauche de
  la ligne d'horizon (skyline) d'une page (first fit sur les pages, nouvelle page si besoin) ; `padding` texels entre deux carrés.
  Pages de même taille (tableau de textures) : la plus petite puissance de deux qui contient tout, au plus `maxAtlasSize`.
- **Sortie** : `scaleOffset` comme `unity_LightmapST` (UV de la page = UV2 × xy + zw), page ; ligne 0 = v nul.
- **Texel G-buffer** : chaque triangle marque les texels qu'il touche (séparation des axes, contact > 1/1000 de texel ; un triangle
  qui n'en touche aucun marque le texel de son centre) ; point du texel = point du triangle le plus proche du centre du texel (le plus
  proche des triangles gagne, égalité : le premier) ; position et normale interpolées en double (normale par l'inverse transposée,
  ou celle de la face sans normales) ; couverture par `subsamples`² sous-échantillons (4 × 4 par défaut, 8 × 8 au plus) ; objet =
  indice de l'instance ; `kLightmapTexelShared` et `sharedTexels` : texels touchés par deux charts d'une instance (marge des UV2
  trop faible à cette taille, G1008, G1036). `points` (`LightmapSurfacePoint` des texels valides, dans l'ordre page, ligne, colonne) est l'entrée de
  `LightmapTracer::bake` (L7c-3) ; une instance par tâche de `TaskSystem::parallelFor` : mêmes octets avec 1 ou N threads.
- **Vue de debug « texel density »** : image CPU d'une page (`lightmapTexelDensityImage`) : damier d'un texel teinté par le rapport
  densité / `texelsPerUnit` (bleu ≤ 0,5, vert = 1, rouge ≥ 2), magenta pour un texel partagé entre deux charts, gris sombre pour un
  texel vide. Pas encore dans la scène (G1037).

Preuves et limites : `docs/STATUS.md` (M10 lot L7c-2), G1035 à G1039. Tests : `tests/renderer/lightmap_atlas_tests.cpp`, suite
`lightmap/atlas` (sans GPU).

### Lightmaps : dilatation et débruitage (M10 L7c-5 : REN-16, A138)

Cinquième sous-lot : la finition des texels après le traceur. Code CPU, sans GPU, déterministe (règle 9 :
`tools/check_deterministic_math.py` couvre `src/renderer/lightmap/` et l'en-tête, signe du zéro compris).

| En-tête / fichier | Rôle |
| --- | --- |
| `lightmap_denoise.hpp` | `LightmapTexels` (radiance, indirect, variance, masque `valid`, rangés comme les pages) ; `lightmapTexels` (sorties du traceur → pages) ; `denoiseLightmap` (à-trous) ; `dilateLightmap` → `LightmapDilation` (passes, invalides remplis ou restants, texels de bord remplis) ; `finishLightmap` (les deux, dans cet ordre) |
| `lightmap_settings.hpp` | `denoise`, `denoiseIterations` (Preview 3, Medium 2 par défaut, High 1), `denoiseNormalPower` (128), `denoisePositionSigma` (0,2), `denoiseLuminanceSigma` (2) ; `padding` borne les passes de dilatation des bords |
| `lightmap_tracer.hpp` | `LightmapBakeTargets` : sorties de `LightmapTracer::bake` (`radiance`, `validity`, et pour L7c-5 `indirect` et `indirectVariance`) ; `LightmapIndirect::variance` (variance de la luminance de la moyenne des chemins) |
| `lightmap_atlas.hpp` | `LightmapGBuffer::charts` : chart de chaque texel dans son instance (0, 1… dans l'ordre du premier triangle ; `kLightmapNoChart`) |
| `src/renderer/lightmap/lightmap_denoise.cpp` | filtre, dilatation, `expNegative` (e^-x par carrés successifs, sans la libm) |

- **Frontière** : le couple (objet, chart). Ni le filtre ni la dilatation ne lisent un texel d'un autre couple, même collé dans la
  page : rien ne traverse une couture. Un texel partagé par deux charts (`kLightmapTexelShared`) n'est jamais une source.
- **Débruitage** (filtre maison, décision A138) : ondelettes à trous (Dammertz 2010) avec les poids d'arêtes de SVGF (Schied 2017) ;
  passe i : 5 × 5 texels distants de 2^i, noyau B3-spline, poids de normale max(0, n·n')^p, de plan exp(-|n·(x' - x)| / (σ |x' - x|))
  (sans unité : ne dépend pas de l'échelle), de luminance exp(-|l - l'| / (σ √g)) si la variance est connue (g : variance filtrée
  3 × 3) ; la variance suit (Σ w² V / (Σ w)²). Poids normalisés : la moyenne est gardée.
- **Indirect seul** : le direct de L7c-3 est exact et sans bruit hors de la pénombre (ombre par rapport) ; le filtrer flouterait les
  ombres nettes (rayon de 6 texels en Medium, 14 en Preview) sans rien gagner. Valeur finale : (radiance - indirect) + indirect débruité.
- **Dilatation** (Unity : « dilation ») : passes de Jacobi sur les 8 voisins (poids 2 par une arête, 1 par un coin). Un texel
  invalide (`backfaceTolerance`) prend la moyenne de ses voisins sûrs de la même chart, jusqu'au bout ; un texel vide (marge des UV2,
  `padding` entre rectangles) prend celle d'UNE chart voisine (la plus présente ; égalité : le plus petit couple), pendant `padding`
  passes au plus. Une valeur sûre n'est jamais réécrite ; une chart toute invalide garde ses valeurs (`invalidLeft`).
- **Ordre** : débruitage puis dilatation (la dilatation recopie des valeurs déjà débruitées dans les bords).

```cpp
std::vector<glm::vec3> radiance(n), indirect(n);
std::vector<std::uint8_t> validity(n);
std::vector<float> variance(n);
tracer.bake(scene, gbuffer.points, settings, {.radiance = radiance, .validity = validity, .indirect = indirect,
                                             .indirectVariance = variance});
auto texels = lightmapTexels(gbuffer, radiance, validity, indirect, variance);   // rangés dans les pages
auto report = finishLightmap(gbuffer, *texels, settings, &tasks);                // débruitage, puis dilatation
```

Preuves et limites : `docs/STATUS.md` (M10 lot L7c-5), G1055 à G1059. Tests : `tests/renderer/lightmap_denoise_tests.cpp`, suite
`lightmap/denoise` (sans GPU).

### Lightmaps : cuisson, fichier et rendu (M10 L7c-6 : REN-16, A138)

Sixième sous-lot : la chaîne complète jusqu'à l'écran, dans le renderer seulement (l'API simple, `Application` et `orosmo bake`
viennent en L7c-7, G1060). Noms d'Unity : « Baked Lightmaps », `unity_LightmapST` (`scaleOffset`), `Light.lightmapBakeType`.

| En-tête / fichier | Rôle |
| --- | --- |
| `lightmap.hpp` | `LightmapData` (pages RGBA16F, `objects` : page et `scaleOffset` par objet, `fingerprint`) ; `bakeLightmaps(LightmapBakeInput, tracer, tasks, report)` : atlas → G-buffer → traceur → `finishLightmap` → demi-flottants ; `LightmapBakeReport` ; `appendLightmapTriangles` (instance → triangles monde de la `LightmapScene`) ; `sampleLightmap` (référence CPU du shader) ; `lightmapHalf` / `lightmapHalfValue` ; `LightmapSceneFingerprint`, `lightmapSceneFingerprint`, `lightmapFingerprintMismatch` |
| `baked_lighting.hpp` | `BakedLighting::lightmaps` (`std::optional<LightmapData>`) ; « OGBL » **v2** (conteneur à sections de `core/container.hpp` : `OGIV`, `OGIR`, `LMPG`, `LMOB`, `SCNH` ; `LMDR` réservée) ; `encodeBakedLightingV1` (ancien format, pour les tests) ; `decodeBakedLighting` lit v1 et v2 |
| `lightmap_feature.hpp` | `LightmapFeature` (plugin `RenderFeature` « lightmap », règle 14) : `setData`, `clear`, `setEnabled`, `active`, `assign(mesh, objet)`, `objects`, `warnMismatch` ; `kLightmapBinding` (11) ; `applyLightmaps(feature, lights, data, empreinte)` : chargement ou repli |
| `mesh.hpp` | `Mesh::setLightmap(page, scaleOffset)`, `clearLightmap`, `hasLightmap`, `setLightmapProgram` (variante d'un programme imposé) ; `kModelBlockSize` 208 → **224** (`vec4 lightmapScaleOffset`) ; page + 1 dans les bits 24 à 31 de `info.y` |
| `render_feature.hpp`, `scene_renderer.hpp` | `RenderFeature::lightmapShaderDefines()` (vide par défaut), `SceneRenderer::lightmapShaderDefines()` : définitions de la variante des dessins **qui ont une lightmap** |
| `shaders/rhi/lightmap.glsl` | `orosmoLightmap(out value)` : `sampler2DArray` au groupe 0, liaison 11, UV de la page à l'emplacement 11 ; inclus par `mesh.frag` et `mesh_pbr.frag` sous `OROSMO_LIGHTMAP` |

**Contenu d'un texel** : irradiance / π en RGB linéaire (diffus = albédo × valeur, comme la grille de L6 et L7). Par mode de lumière
(`LightBakeRole`) : **Baked** = direct et rebonds ; **Mixed** = rebonds seulement (direct et ombre en temps réel, pas de
*shadowmask*, A138) ; **Realtime** = rien ; le ciel (ambiante comprise) et l'émission des matériaux : toujours. Avec une lumière
Mixed, le traceur passe deux fois (toutes les lumières cuites pour les rebonds, les Baked seules sans rebond pour le direct, G1064).

**Qui lit quoi, jamais les deux sur un pixel.** Un dessin dont le `Mesh` a une lightmap et un flux UV2 utilise la variante
`OROSMO_LIGHTMAP` de son programme : la lightmap **remplace** l'ambiante, la grille de sondes et le diffus de l'IBL (le reflet de
l'IBL reste : `iblShadeSpecular`). Tout autre dessin (objet dynamique, objet sans UV2, instances) garde le programme d'avant, octet
pour octet, et lit la grille de L7. Le direct des lumières Mixed et Realtime s'ajoute en temps réel ; les lumières Baked sont
éteintes dès que les données sont chargées (`BakedLightingState::kLoaded`).

**Variante par dessin** (choix, G1069) : un programme qui lit l'UV2 exige ce flux de chaque maillage ; `SceneRenderer` compile donc
la variante seulement pour les maillages concernés (`resolveProgram`, caches à part) et l'état du pipeline reçoit le flux par
`readsLightmapUv`. Sans données (ou `setEnabled(false)`) : ni liaison, ni définition, ni programme de plus, **image identique au
pixel près**.

**Modèles (M10 L7c-8).** Rien n'a changé dans le renderer : la place d'une lightmap voyage dans le bloc du modèle, copié à
chaque `drawMesh` (`recordModelSlice`), donc un même `Mesh` peut être dessiné plusieurs fois dans l'image avec des places
différentes. `assets::RenderModel` s'en sert (`setItemLightmaps` : `Mesh::setLightmap` avant chaque dessin, un par nœud et
primitive) et donne à ses maillages, dont le programme est imposé, leur variante par `Mesh::setLightmapProgram`
(`setLightmapDefines`, avec `LightmapFeature::lightmapShaderDefines()`). Voir `src/assets/README.md` et `src/app/README.md`.

**Empreinte et repli.** `lightmapSceneFingerprint(instances)` : par objet, hachage FNV-1a de la géométrie en espace objet (exact),
transformation (comparée à 1e-4 près : une rotation passe par la libm, un hachage refuserait une cuisson faite sur une autre
machine), `lightmapScale`, `resolution`. `applyLightmaps` compare l'empreinte du fichier à celle de la scène : égale → pages
envoyées, lumières en `kLoaded`, `true` ; différente → lightmaps retirées, **un** avertissement (`LOG_WARNING`, une fois par
plugin), lumières intactes, `false` : l'appelant garde les sondes de L7 (`applyBakedLighting`).

```cpp
// Cuisson (CPU, déterministe) : instances statiques avec UV2, scène complète pour les rayons.
LightmapBakeInput input{.instances = instances, .scene = scene, .lightRoles = roles,
                        .settings = LightmapSettings::fromQuality(LightmapQuality::kMedium)};
CpuLightmapTracer tracer(&tasks);
auto lightmaps = bakeLightmaps(std::move(input), tracer, &tasks);
BakedLighting baked{.lightmaps = std::move(*lightmaps)};            // + volume et sondes de reflet de GiBake
(void)saveBakedLighting("scene.oglight", baked);                    // « OGBL » v2

// Rendu : plugin ajouté au renderer, données comparées à la scène chargée.
auto *feature = static_cast<LightmapFeature *>(*renderer.addFeature(*LightmapFeature::create(context)));
auto loaded = loadBakedLighting("scene.oglight");
auto used = applyLightmaps(*feature, &lights, *loaded->lightmaps, lightmapSceneFingerprint(instances));
if (used && *used)
    for (std::uint32_t i = 0; i < meshes.size(); ++i)
        (void)feature->assign(*meshes[i], i);                       // Mesh::setLightmap(page, scaleOffset)
```

Preuves et limites : `docs/STATUS.md` (M10 lot L7c-6), G1060 à G1069. Tests : `tests/renderer/lightmap_bake_tests.cpp` (suite
`lightmap/bake`, sans GPU), `tests/renderer/lightmap_render_tests.cpp` (suite `renderer/lightmap/gpu`, OpenGL et Vulkan),
`tests/renderer/baked_lighting_tests.cpp` (cas « M10-L7c6 OGBL v2 »).

### Anticrénelage (M5 : REN-19)

Trois plugins du graphe (`antialiasing.hpp`, `src/renderer/post/antialiasing.cpp` et `taa.cpp`, shaders `shaders/rhi/post/fxaa.frag`,
`smaa_*.frag`, `taa_resolve.frag`), dérivés de `PostEffect` (même `PostContext`, activables par `setEnabled`, aucune passe une fois
désactivés). `AntiAliasing::select(mode)` active l'un et désactive les autres.

| Plugin | Passes | Entrées → sorties |
| --- | --- | --- |
| `TaaFeature` (`aa.taa`) | `aa.taa.resolve` (raster, deux ou trois sorties) | scène + AOV `motion` et `linear-depth` (`requiredAovs`), ou profondeur de la scène au lieu du second (`TaaSettings::sceneDepth`, G1436) + historique importé `aa.taa.history` / `aa.taa.info` (image précédente) → historique suivant (RGBA16F : couleur ; RGBA16F : profondeur gardée, mouvement, images accumulées), qui devient la couleur de scène (G1430). Dernier effet, sous Vulkan : `aa.taa` écrit aussi la sortie (G1492) |
| `FxaaFeature` (`aa.fxaa`) | `aa.fxaa` | scène (échantillonnage linéaire) → scène remplacée, ou sortie (G1433) |
| `SmaaFeature` (`aa.smaa`) | `aa.smaa.edges`, `aa.smaa.tiles`, `aa.smaa.weights`, `aa.smaa.blend`, `aa.smaa.copy` | scène → `aa.smaa.edges` (RG8) → `aa.smaa.tiles` (R8, un texel par carré de 8 pixels) → `aa.smaa.weights` (RGBA8) → `aa.smaa.blended` → scène ; à partir des poids, seulement les carrés qui ont un contour (G1434). Dernier effet : contours, poids, puis `aa.smaa` écrit toute la sortie, sans carrés (G1433) ; avec `SmaaSettings::onOutput`, la « scène » est la sortie, écrite par l'effet d'avant s'il le peut, et seuls les carrés y sont réécrits (G1491) |

**La couleur de scène passe d'un effet à l'autre sans copie** (G1341, G1430). `RenderFeature::sceneColorUse` dit ce qu'un plugin en fait :
rien, la lire, la remplacer (`nextSceneColor`), ou l'écrire sur place (défaut, prudent). Le TAA garde son résultat pour l'image
suivante : si la suite ne fait que le lire puis le remplace (bloom puis tonemapping), il donne sa texture telle quelle
(`RenderGraphBuilder::handOffSceneColor`) ; sinon la même passe l'écrit une seconde fois, dans la couleur de rechange du renderer. Une
passe de copie (`aa.*.copy`) ne reste que si la scène n'a pas de couleur de rechange au bon format.

**Ordre** (test « graph order ») : `scene` (+ transparents, 2D monde) → `aa.taa.*` → `post.auto-exposure` → `post.bloom.*` →
`post.tonemap` → `post.color-grading` → `aa.fxaa` / `aa.smaa.*` → `upscale` → superpositions. Choix retenu : le TAA travaille en
HDR **avant** l'exposition et le tonemapping (il accumule des valeurs de scène ; poids anti-lucioles `c / (1 + L)`, réversible) ;
FXAA et SMAA travaillent sur les valeurs affichées (contraste perceptuel). L'ordre entre plugins étant celui d'enregistrement :
`addTemporalAntiAliasing` avant `addPostEffects`, `addEdgeAntiAliasing` après (puis les superpositions). Tout s'exécute à la
résolution de rendu ; la mise à l'échelle suit.

```cpp
auto context = PostContext::create(device, library, pipelines, shaderDir);
if (!context) return std::unexpected(context.error());
auto taa = addTemporalAntiAliasing(renderer, *context);         // après les plugins de la scène
if (!taa) return std::unexpected(taa.error());
auto fx = addPostEffects(renderer, device, library, pipelines, shaderDir);
if (!fx) return std::unexpected(fx.error());
auto edge = addEdgeAntiAliasing(renderer, *context);
if (!edge) return std::unexpected(edge.error());
AntiAliasing aa = *edge;
aa.taa = *taa;
aa.select(AntiAliasingMode::kTaa);                               // ou kSmaa, kFxaa, kNone
// Programmes de maillage compilés avec renderer.aovShaderDefines() APRÈS l'enregistrement du TAA (mouvement, profondeur).
```

**TAA.** Jitter : la suite de Halton(2, 3) de `SceneRenderer` (16 positions, `setJitterSequenceLength`), demandée par
`TaaFeature::wantsJitter` (vrai seulement s'il est actif ; sinon, aucun jitter : image inchangée). Résolution : voisinage 3×3 en
YCoCg (couleurs compressées), mouvement du texel le plus proche (dilatation), reprojection `uv - mouvement`, rejet si aucune
profondeur de l'historique (3×3 autour du point reprojeté) n'est à moins de `depthTolerance` (10 %) de celle du pixel
(désocclusion, coupure de scène) ou si le mouvement diffère de plus de `motionTolerancePixels` (rejet progressif), écrêtage
par la variance (`clipGamma`, ∩ min/max ; `stableClip`, éteint : marge d'un pas de demi-flottant, G1495), poids de l'image courante `1 / n` (n ≤ `maxAccumulatedFrames` = 12, remis à 1 au
rejet). Historique propre au plugin (RGBA16F, double tampon) ; il est ignoré à la première image, après `resetHistory()`, un
changement de taille ou une image sautée (plugin désactivé). Celui de `SceneRenderer` (RGBA8, après les post-traitements, pour
les modes de mise à l'échelle) n'est pas utilisé : il ne convient pas à une accumulation HDR.

**SMAA 1x (M10 bis L6).** Les trois passes de la référence (Jimenez et al., 2012), réglages du préréglage « High » : détection
des contours de luminance (seuil 0,1, adaptation au contraste local × 2), poids de mélange, mélange du voisinage.
- **Diagonales** (`maxDiagonalSearchSteps` = 8, 0 : désactivées) : recherche des lignes de marches à 45° dans les deux sens
  (SMAASearchDiag1/2), contours croisés aux extrémités, aire sous la droite de reconstruction pour les 16 formes d'extrémités de
  `AreaTex.py` (moyenne de deux droites quand l'extrémité est ambiguë) ; un pixel sur une diagonale d'au moins 4 pixels saute le
  traitement horizontal et vertical.
- **Coins** (`cornerRounding` = 0,25, SMAA_CORNER_ROUNDING / 100 ; 1 : aucun traitement) : à l'extrémité la plus proche d'une ligne,
  si le contour croisé se prolonge (vrai coin), le mélange est réduit (SMAADetect*CornerPattern).
- **Seuil prédiqué** (`predication`, désactivé par défaut comme dans la référence) : la profondeur de la scène, ramenée en profondeur
  de vue (`FrameData::invProj`), donne les contours géométriques (écart relatif > `predicationThreshold` = 1 %) ; ailleurs le seuil
  vaut `threshold × predicationScale` (× 2), sur un contour géométrique `× (1 - predicationStrength)` (× 0,6). Il faut une
  profondeur échantillonnable (`SceneRenderer::setDepthAsTextureEnabled(true)`) ; sinon le seuil reste simple, sans erreur
  (`lastFramePredicated()`).

Variante analytique : la recherche le long des contours lit les texels un par un (pas de SearchTex), et les aires sont calculées
dans le shader par la construction géométrique qui produit AreaTex (orthogonales : formes L, Z, U, hauteur ±1/2 aux extrémités ;
diagonales : aire exacte de chaque cellule, là où `AreaTex.py` l'échantillonne en 30 × 30) : aucune table n'est embarquée (ni
provenance ni licence de données). Absents : modes T2x, S2x et 4x (G1040). Coût (horodatages GPU, image de 1080 × 1080 pleine de
contours, Intel Arc, GPU partagé) : environ 2 ms avant, 2 à 3 ms après ; détail dans `docs/STATUS.md`, « M10 bis lot L6 ».

**FXAA.** Algorithme « qualité » de FXAA 3.11 (T. Lottes), réécrit d'après sa description (aucun code de NVIDIA copié).

Démo : `apps/demo/bin/debug/main --aa none|fxaa|smaa|taa` (défaut `none` : aucun plugin, captures de référence inchangées) ;
combinable avec `--post`. Tests : `tests/renderer/antialiasing_tests.cpp` (suites `aa/names` et `renderer/aa`, chaque backend) :
arête en escalier lissée par FXAA et SMAA (horizontale et verticale, pixels intermédiaires comptés, zones unies intactes), ordre du
graphe, SMAA (M10 bis L6 : arête à 40° et à 50° plus proche d'une référence suréchantillonnée 8 × 8, arête à 45° au dégradé plus
doux, coins d'un carré gardés, seuil prédiqué, SMAA éteint sans effet, coût), convergence du TAA sur une image fixe (écart moyen entre images successives divisé par plus de 2) et arêtes lissées, rejet
de l'historique sur une coupure (profondeur) et sur `resetHistory`, traînée derrière un objet en mouvement bornée (au plus 4 pixels
à plus de 0,1 du fond hors de l'objet dilaté de 2 pixels ; mesuré : voir le rapport du test).

Limites : **MSAA absent** (le RHI n'a ni nombre d'échantillons dans `TextureDesc` / `GraphicsPipelineDesc`, ni résolution de cible ;
la règle de résolution des AOV, `aovResolveRule`, est prête). Le TAA ne reçoit pas de mouvement des objets qui n'écrivent pas
d'AOV (transparents, foules `anim::CrowdRenderer` : ils prennent le mouvement de ce qui est derrière eux, l'écrêtage limite la traînée ;
les instances l'écrivent depuis M10 bis L10),
l'historique est échantillonné en bilinéaire (léger flou en mouvement, pas de Catmull-Rom ni d'accentuation), et l'image courante
n'est pas « dé-jitterée ». La résolution dynamique est pilotée par `DynamicResolution` (M10 bis L4, section « Résolution
dynamique ») ; le TAA s'exécute à la résolution de rendu et son historique repart à chaque changement d'échelle (TAAU : lot L13).

### Dessin 2D (B5)

| En-tête | Rôle |
| --- | --- |
| `draw_list.hpp` | `DrawList` : liste de commandes **sans dépendance graphique** (rectangle, effacement partiel, série de glyphes MSDF, image de couche, début/fin de couche, découpage), coordonnées logiques en pixels, origine en haut. C'est ce que l'interface produit (`orosmo::ui::Ui::draw`) |
| `canvas_renderer.hpp` | `CanvasRenderer` : exécute une `DrawList` sur une texture du RHI : mélange alpha (comme l'ancien) pour les rectangles et glyphes, couches à couleur **prémultipliée** composées comme telles (pas de double alpha ; fond du conteneur derrière le contenu, alpha compris), découpages imbriqués par ciseau (calculés en flottants, bornés à la surface), atlas de glyphes mis en cache par identifiant, couches hors écran (défilement, mise à jour partielle ; une couche est gardée tant qu'elle est référencée, même masquée par le découpage, ou dessinée dans une couche gardée ; libérée sinon), un seul tampon d'instances et de sommets envoyé par liste (voir « Lots »). Erreurs : taille de couche non finie ou trop grande, erreur de l'encodeur pendant le rendu, couche manquante (kNotFound : l'appelant doit redemander une liste complète) |
| `shaders/rhi/ui_*.vert/frag` | rectangle (**instancié** : quad par `gl_VertexIndex`, données en attributs par instance), glyphes MSDF et images (sommets x, y, u, v + couleur ou teinte par sommet), image de couche (quad par `gl_VertexIndex`) : GLSL 450 |

**Lots (R2D-01, UI-02).** `render` regroupe les dessins avant de les exécuter. Entre deux changements d'état (`PushClip`, `PopClip`,
`BeginLayer`, `EndLayer`, `DrawLayerImage`, qui coupent le segment), les rectangles (et les effacements partiels) deviennent **un dessin
instancié**, et les séries de glyphes (même atlas, mêmes réglages MSDF) ou d'images (même image) **un seul dessin**, couleur et teinte étant des attributs
de sommet. Un dessin peut rejoindre un lot compatible plus ancien du segment seulement s'il ne recouvre (boîte englobante, intérieurs stricts)
aucun dessin des lots qu'il dépasse : l'ordre de recouvrement, donc le résultat, est celui de la liste. Le tampon (16 flottants par rectangle,
8 par sommet) est envoyé une fois par liste. `CanvasRenderer::stats()` donne, pour le dernier rendu, `drawCommands`, `batchedCommands` (dessins SANS lots) et `drawCalls`.
Limites : une couche affichée (`DrawLayerImage`) reste un dessin chacune ; un tri par matériau à `z` égal n'est pas fait (le dépassement ci-dessus s'y substitue). La taille logique de la liste est indépendante de
la taille de la cible (échelle d'interface, HiDPI). (La parité avec `ui.png` de l'ancien rendu était vérifiée par `parity_tests.cpp`, supprimé avec l'interface héritée.)

### Dessin 2D du monde (R2D-01, R2D-02, R2D-03)

| En-tête | Rôle |
| --- | --- |
| `camera2d.hpp` | `Camera2D` : orthographique, monde Y vers le haut, écran Y vers le bas, `zoom` = pixels par unité, rotation, `worldToScreen` / `screenToWorld` / `visibleBounds`. **Pixel parfait** : échelle entière (au moins 1), centre aligné sur la grille, rotation ignorée |
| `renderer2d.hpp` | `Renderer2D` : `material(texture)`, `begin(camera)`, `draw(Sprite)`, `line` / `polyline` / `rect` / `rectOutline` / `circle` / `circleOutline` / `polygon` (découpage en oreilles, concave accepté), `render(encoder, cible, ...)`. Tri par `z` croissant, puis type, puis matériau : **un appel de dessin par (z, type, matériau)** ; sprites instanciés (un quad par instance), formes en triangles colorés. Pixel parfait : filtrage au plus proche et sprites non tournés alignés sur les pixels |
| `shaders/rhi/sprite2d.*`, `shape2d.*` | GLSL 450 des sprites et des formes |

Texte : il passe par le chemin existant (`ui::TextRenderer` -> `DrawList` -> `CanvasRenderer::render` sur la même cible, après `Renderer2D::render`). Limites : à `z` égal les matériaux peuvent s'intercaler (donner des `z` différents pour un ordre précis) ; atlas = une texture par matériau (pas de tableau de textures) ; contours de formes sans anticrénelage ; le mélange 2D/3D (R2D-05) et plusieurs vues (R2D-06) sont décrits plus bas.

La scène est **toujours** dessinée dans sa propre cible, puis copiée vers la destination (1:1 sans échelle) : l'ancien « rendu direct à
l'écran » n'existe plus, ce qui supprime la profondeur du framebuffer par défaut. Parité vérifiée en M2 par `parity_tests.cpp` (supprimé avec l'ancien terrain) ; la capture de la démo est comparée à `docs/BASELINE/reference/` par la CI.

### Instancing, culling et LOD (M5 : REN-28, REN-30, REN-31)

Objets **génériques** (aucune notion de terrain) : un objet = des niveaux de détail (identifiants de maillage), un matériau, une boîte
locale, une transformation, une couleur. Tout ce qui se décide sur le CPU est testable sans GPU (suites `visibility/*`).

| En-tête | Rôle |
| --- | --- |
| `culling.hpp` | REN-30 : `Aabb` (fusion, transformation d'Arvo), `Frustum::fromMatrix` (Gribb-Hartmann, profondeur [0, 1] ; le plan lointain d'une projection reverse-Z infinie est omis), `CullView` (pyramide, œil, échelle de projection, `minScreenRadius` en pixels pour les petits objets, `maxDistance`), `projectedRadiusPixels`, `Bvh` (coupure médiane déterministe, `refit` pour les objets mobiles, `query` : un nœud entièrement dedans ou dehors est réglé en bloc), `cullLinear` (référence) |
| `lod.hpp` | REN-31 : `LodSettings` (distances de bascule, largeur de la bande de fondu, distance de rejet, biais), `selectLod` : un niveau, ou deux niveaux voisins en fondu avec des seuils de tramage `f` et `-f` qui couvrent chaque pixel **exactement une fois** (pas de trou, pas de double couverture ; mode `Dithered` de `docs/03`). `ditherKeeps` reproduit la règle du shader |
| `mesh.hpp` (API-26) | `Mesh::setInstancedProgram` / `instancedProgram` (programme de ses dessins instanciés, ex. la variante réceptrice d'ombres), `Mesh::localBounds` (boîte des sommets, pour le rejet des casters instanciés par vue) |
| `instance_batch.hpp` | REN-28 : `GpuInstance` (128 octets : modèle, matrice des normales calculée une fois par instance, seuil de tramage, couleur ; `normal[2].w` = indice d'historique depuis M10 bis L10), `InstanceBatchBuilder` : tri stable par clé (maillage, matériau), un lot = une clé ; `add(clé, instance, InstanceAovData)` (matrice précédente, identifiant d'objet), `aovData()` ; `GpuInstanceHistory` (80 octets) |
| `transform_history.hpp` | M10 bis L10 : `TransformHistory` (image du suivi, origine précédente du rendu relatif) et `TransformTrack::advance(monde, image)` (matrice de l'image précédente, partagée par `Mesh`, `ObjectSet` et l'application) |
| `object_set.hpp` | `ObjectSet` : objets (identifiants à génération), réglages de LOD partagés ; `prepare(view, out)` = culling BVH (reconstruite après ajout/retrait, réajustée après déplacement) + LOD + regroupement ; `VisibilityStats` |
| `instance_renderer.hpp` | `InstanceRenderer` : maillages et matériaux enregistrés par identifiant (**API-26** : `preparePipeline(info, maillage, matériau)` construit d'avance le pipeline d'un lot) ; `draw(scene, batches)` envoie toutes les instances de l'image dans **un** tampon de sommets à pas d'instance et enregistre **un `drawIndexed` par lot** (`firstInstance` = début du lot) dans `SceneRenderer` (`drawCustom`), joué dans la passe « scene » du graphe à sa place parmi les dessins, donc avant les post-traitements et avec la profondeur de la scène ; rendu relatif à la caméra (translations retranchées à l'envoi), fil de fer, `InstanceDrawStats` |
| `shaders/rhi/mesh_instanced.vert` | instance aux emplacements 8 à 15 ; à associer à `mesh.frag` compilé avec `OROSMO_INSTANCED` (tramage de Bayer 4×4 du LOD ; même éclairage que `mesh.frag`) |

Seul ajout à `SceneRenderer` : `sceneDrawInfo()` (formats de la cible, origine du rendu relatif à la caméra) et `drawCustom(rappel)`, un dessin externe enregistré et joué dans la passe « scene » (le rappel reçoit l'encodeur et le groupe 0).

Démo : `apps/demo/bin/debug/main --instances 10000` (défaut 0 : scène et captures inchangées) ; les statistiques sont journalisées.
Mesure (1280×720, vue par défaut) : 10 000 objets → 3 717 visibles (6 283 hors champ), 125 en fondu de LOD, **3 842 instances en
4 draw calls** (2 LOD × 2 matériaux) ; sans culling : 10 000 instances. Test BVH (10 000 boîtes) : 515 nœuds + 279 tests d'objets au lieu
de 10 000 tests linéaires.

Limites : un seul `InstanceRenderer::draw` par image et par instance de la classe (le tampon d'instances est réécrit à chaque appel) ;
imposteurs : n'importe quel maillage (un quad) peut servir de dernier niveau, mais pas de génération automatique (atlas, orientation
vers la caméra) ; un fondu croisé qui chevauche la bande de rejet n'est pas combiné (seul le dernier niveau s'efface) ; le tramage
désactive l'early-Z des fragments concernés. Le culling GPU et l'occlusion Hi-Z sont dans « Rendu piloté par le GPU » (REN-29).

### Rendu piloté par le GPU (M5 : REN-29)

| En-tête | Rôle |
| --- | --- |
| `object_set.hpp` | ajout : suivi des changements par emplacement (`changeCounter`, `slotChange`, `objectAtSlot`, `slotCount`) pour les miroirs |
| `gpu_scene.hpp` | `GpuScene` : **scène GPU persistante**, miroir d'un `ObjectSet` (un `GpuSceneObject` de 208 octets par emplacement : modèle, matrice des normales, couleur, boîte monde, LOD, matériau). `collect` (CPU, testable sans GPU) ne relit que les emplacements modifiés depuis la synchronisation précédente et les regroupe en plages (écart ≤ `kMergeGap`), gardées (`unsentRanges`) jusqu'à un envoi réussi ; `sync` envoie ces plages seulement (tout au premier envoi, sur croissance du tampon ou autre ensemble). `keyReferences` : nombre maximal d'instances par clé (maillage, matériau) |
| `gpu_driven.hpp` | `GpuDrivenFeature` (plugin « gpu-driven ») : `draw(scene, objects, GpuDrivenView, options)` synchronise la scène GPU et enregistre les dessins indirects ; `setOcclusion` / `resetOcclusion` ; lectures `readStats` (`GpuCullStats`), `readVisibility` (drapeaux par emplacement), `readCommandCounts`, `readHiz`. `enableGpuDriven` / `disableGpuDriven` |
| `shaders/rhi/gpu_cull.comp` | un fil par emplacement : pyramide, distance, taille à l'écran (mêmes formules que `culling.cpp`), PUIS occlusion Hi-Z (variante `OROSMO_HIZ`), puis `selectLod` (même code que `lod.cpp`) ; ajout atomique à la commande de la clé, instance écrite au format `GpuInstance` dans la plage de la commande ; compteurs en mémoire partagée |
| `shaders/rhi/hiz_build.comp` | Hi-Z R32F, chaîne de mips complète : niveau 0 = profondeur de la scène (`OROSMO_HIZ_FROM_DEPTH`), niveau i = minimum (le plus loin en reverse-Z) des texels couverts du niveau i - 1, bords impairs compris |

**Image** : `gpudriven.cull` (compute : copie des commandes modèles, remise à zéro des compteurs, copies des pools de géométrie si
besoin, un dispatch ; `addSceneInput` des commandes et des instances) -> `scene` (par (matériau, pool de géométrie) non vide, UN
`drawIndexedIndirect` à plusieurs commandes : multi-draw indirect ; mêmes programmes, matériaux, push constants et format d'instance
qu'`InstanceRenderer`, donc même image) -> `gpudriven.hiz` (compute, lit la profondeur finale de la scène). Commande = (maillage,
matériau), indice `matériau × maillages + rang du maillage` ; les maillages de même disposition sont copiés (copie GPU) dans un pool
commun, rangés par pool. La plage de chaque commande vaut `keyReferences` : elle ne déborde jamais (`overflow` compté et annulé sinon).

**Capacités** (règle 11) : `Capabilities::compute`, `indirectDraw`, `drawIndirectFirstInstance` (chaque commande lit sa plage du
tampon d'instances), 7 emplacements de stockage ; sinon `enableGpuDriven` renvoie
`kUnsupported` et la démo garde le culling CPU (`ObjectSet::prepare` + `InstanceRenderer::draw`). Sans `multiDrawIndirect`, le RHI
rejoue les commandes une par une.

Tests (`renderer/gpu-driven`, OpenGL et Vulkan, validation à 0) : scène GPU (plages modifiées seulement), capacités, **ensemble visible
identique au culling CPU** (2 000 objets : pyramide, petits objets, fondus et rejets de LOD, instances par clé), **image identique**
à `InstanceRenderer`, occlusion (5 objets cachés derrière un mur rejetés à l'image 2, aucun visible rejeté ; `resetOcclusion`).

Démo : `apps/demo/bin/debug/main --instances 100000 --gpu-driven on` (défaut off : captures inchangées) ; le journal compare
« GPU-driven » et « CPU culling » (visibles, instances, dessins), le Profiler mesure `RenderGraph/gpudriven.cull`,
`RenderGraph/gpudriven.hiz` et `RenderGraph/scene` (journal « Perf: »).
Mesure (headless 1280×720, vue par défaut, Intel Arc MTL / Mesa, build debug, 30 images) : 100 000 objets -> **30 215 dans la vue
sur le GPU comme sur le CPU**, 2 rejetés par la Hi-Z, 30 338 instances en 4 commandes non vides (2 appels multi-draw) contre 30 340
instances en 4 draw calls pour le CPU (les 2 objets occultés). Temps GPU moyens : OpenGL cull 5,5 ms, hiz 0,17 ms, scene 5,2 ms (CPU :
scene 9,2 ms) ; Vulkan cull 3,0 ms, hiz 1,4 ms, scene 4,7 ms (CPU : scene 6,0 ms). Validation Vulkan : 0 message.

Limites : **occlusion de l'image précédente** (Hi-Z construite après la scène de l'image N, testée à l'image N + 1 avec la
vue-projection de N) : un objet qui se découvre (caméra qui contourne un mur, occulteur qui bouge) manque UNE image (pas de seconde
passe « two-phase ») ; pas d'occlusion à la première image, après un redimensionnement ou `resetOcclusion` ; un coin derrière la
caméra ou une boîte hors de l'image précédente n'est jamais rejeté. Les occulteurs sont tout ce qui écrit la profondeur de la scène (les
dessins `drawMesh` et les instances GPU elles-mêmes). Plus de `kGpuSceneMaxLevels` (8) LOD : objet ignoré par le GPU ; ≤ 65 535 × 64
emplacements par dispatch ; une seule `draw` par image ; les pools sont copiés à l'enregistrement (`Mesh::updateVertices` ensuite n'est
pas vu). Le RHI n'a pas de `drawIndexedIndirectCount` (compte lu sur le GPU) : toutes les commandes (même vides) sont jouées. Les ombres (`ShadowFeature::addObjectCasters`) gardent le
culling CPU.
**AOV et debug (REN-21, REN-35)** : depuis M10 bis L10, les dessins GPU écrivent les AOV comme `InstanceRenderer` (section suivante) ; `--debug-view lod` repasse sur le culling CPU (seul à produire les
couleurs de LOD ; la Hi-Z est oubliée au retour) ; `--debug-view wireframe` ajoute le fil de fer aux instances (CPU et GPU) ; `--freeze-frustum` gèle aussi la vue du culling GPU (la Hi-Z garde la vue réelle de la caméra). Anticrénelage (REN-19) : le TAA lit
le mouvement et la profondeur ; les objets GPU écrivent les deux (M10 bis L10).

### Instances : AOV, définitions et vues de debug (M10 bis L10 : REN-21, REN-35, REN-41 ; G169, G170, A151)

Une instance (culling CPU `ObjectSet` + `InstanceRenderer`, ou culling GPU `GpuDrivenFeature`) donne la même image et les mêmes AOV
qu'un `Mesh` identique (test `renderer/instances-aov/gpu`, OpenGL et Vulkan).

| Élément | Rôle |
| --- | --- |
| `SceneDrawInfo` | ajout : `aovs`, `defines` (`SceneRenderer::shaderDefines()` : GI, forward+, AOV), `history` (`motionHistory()`), `debugView` |
| `InstanceRenderer::resolveProgram(matériau, info)` | programme du lot : vue de debug (`mesh_instanced.vert` + `debug_view.frag`, `OROSMO_INSTANCED`), sinon programme imposé du matériau, sinon programme par défaut compilé avec `info.defines` (cache par jeu de définitions) |
| `instancedGraphicsState(..., programme)` | cibles de couleur selon les sorties du programme (`aovColorTargets`) et état de la vue `overdraw` (`applyDebugViewState`) |
| `mesh_instanced.vert` (`OROSMO_INSTANCE_HISTORY`) | position précédente = `prevViewProj × histories[normal[2].w].previousModel × position` ; tampon de stockage du groupe 2, liaison 0 (`kInstanceHistoryGroup`, `kInstanceHistoryBinding`) ; identifiant d'objet en sortie plate |
| `ObjectDesc::objectId`, `VisibilityOptions::motionFrame` | `ObjectSet::prepare` suit chaque objet (`TransformTrack`) quand `motionFrame` est donné (`SceneRenderer::motionHistory().frame`) |
| `gpu_cull.comp` (`OROSMO_INSTANCE_HISTORY`, liaison 7) | le culling GPU suit chaque emplacement vivant (génération dans `boundsMax.w`, identifiant d'objet dans `boundsMin.w`) dans un tampon de 2 × capacité entrées : première moitié lue par le vertex shader, seconde moitié = suivi |

L'historique n'est lu que si l'AOV `motion` ou `object-id` est actif : sans AOV, le programme, le tampon d'instances et l'image
restent ceux d'avant. Capacité : `instanceHistorySupported(caps)` (OpenGL : `maxStorageBufferBindings` > 16, liaison plate 16) ;
sinon le programme par défaut est compilé avec `OROSMO_NO_INSTANCE_HISTORY` (mouvement de la caméra seul) et un programme imposé
qui lit l'historique est refusé (`kUnsupported`). L'application (`SceneRenderSystem`) suit ses entités instanciées par clé.
Limites : foules sans AOV (G1140), ni lightmap ni capture de GI pour les instances (G1141), capacités et plafond de 2^24 indices
(G1142), programmes imposés figés (G1143), coût du suivi GPU (G1144). Choix : A151.

### Ombres (M5 : REN-06, REN-07, REN-08 ; M10 : REN-09 ponctuelles et pénombre variable)

| En-tête | Rôle |
| --- | --- |
| `shadows.hpp` | sans GPU : `LightMobility`, `ShadowMode`, `CasterMobility`, `resolveShadowBehavior` (tableau ci-dessous), `cascadeSplits` (schéma pratique), `cameraShapeFrom` (forme de la caméra depuis `FrameData`, jitter ignoré), `fitCascade` (sphère de rayon constant + ancrage sur la grille de texels), `fitSpot`, `fitSphere`, `fitSphereFromPoint` (M10 L8 : ombre dédiée sous une lumière locale), faces d'ombre omnidirectionnelle (REN-09 : `pointFaceBasis`, `pointShadowFace`, `pointShadowTanHalf`, `fitPointFace`, `pointFaceNdc`, `pointShadowFacesForCone`), pénombre variable (M10 L4 : `pcssPerspectivePenumbra`, `pcssPerspectiveBlocker`, `pcssOrthoPenumbra`, `pcssOrthoHeight`, M10 L4b : `pcssPerspectiveLinearDepth`, `pcssAverageBlockerDepth` ; `pcssFilterRadius`, `vogelDiskSample`, `pointShadowGuardTexels`, `pointShadowGuardOf`, `pointShadowKernelBound`), cache des cascades (M10 bis L11 : `TileRect`, `cascadeCacheOffset`, `lightRegionView`, `cascadeCacheCell`, `cascadeCacheStrips`, `cascadeStripView`, `cascadeCacheDepthBias`, `cascadeCacheCopyDepth`), `atlasTileMatrix`, `ShadowAtlasAllocator` (tuiles carrées en puissances de deux, « buddy », déterministe), `ShadowHash` (64 bits, par mots de 8 octets) |
| `shadow_feature.hpp` | `ShadowFeature` (plugin `RenderFeature` « shadows ») : `setLights`, `setLightParams` (priorité, résolution, plans et fondu d'un projecteur ou d'une ponctuelle), `ShadowSettings` (taille d'atlas, cascades, portée, amortissement, budget, PCF, biais, `pointResolution`, `maxPointShadows`, PCSS : `softShadows`, `softSamples`, `softSearchSamples`, `softMaxRadius`, `softRotate` ; M10 bis L11 : `cascadeBlend`, `cascadeCacheTexels`, `contactShadows`, `contactLength`, `contactSteps`, `contactThickness`), `shaderDefines()` (`OROSMO_CONTACT_SHADOWS`), `LightShadowParams::sourceRadius` / `sourceAngle` et `pcssSourceRadius` (taille de la source, noms d'Unreal), casters `addMeshCaster(mesh, boîte, mobilité)`, `addObjectCasters(ObjectSet, InstanceRenderer, mobilité)` et **M10 L8c** `addSourceCaster(source, mobilité)` + `setSourceItems` (casters dessinés par leur propriétaire, `shadow_caster_source.hpp` : `ShadowCasterSource`, `ShadowSourceItem`, `shadowCasterState()` ; une foule, `anim::CrowdRenderer`), `receiverGroup` / `appendReceiverBindings`, `receiverProgram` / `instancedReceiverProgram`, `stats`, `lightStatus`, `gpuData`. **API-26** : programmes récepteurs partagés (une table par (définitions, instancié) : une forme ombrée de plus ne compile plus de programme ni de pipeline, `receiverVariantCount`) ; `prepareCasterPipelines(mesh)` (préchauffage des pipelines d'ombre, seul et instancié). **G1482** : les casters maillages sont préparés une fois par image (`FrameMesh` : matrice, boîte, empreinte, état) puis rejetés par vue ; ceux de mêmes tampons se suivent sans rien relier (matrice clip × modèle par instance, variante `OROSMO_SHADOW_MERGED` de `shadow_caster.vert`), en un appel à instances s'ils ont les mêmes sommets. Une lumière locale ne regarde que les casters à sa portée |
| `shaders/rhi/shadow_receiver.glsl` | `orosmoLightShadow(index, position, normale, vers la lumière, œil)` : rend 1 d'emblée si le dessin ne reçoit pas d'ombre (entrée `flat` `shadowFlags`, emplacement 9, déclarée par `shadow_flags.glsl`, inclus aussi par `mesh.frag`, `mesh_pbr.frag` et `debug_view.frag`, bit 0 : `Mesh::setReceivesShadows(false)` ou `setReceivesShadows(GpuInstance&, false)`, API-24) ; choix de la cascade (la plus fine qui contient le point, PCF compris), décalage normal, biais de pente en mètres, filtre, fondu ; projecteurs : profondeur recalculée depuis la distance ; ponctuelles et projecteurs larges (REN-09) : face du cube par l'axe dominant (`orosmoCubeFace`) ; **G1316** : une seule boucle sur les vues de la lumière et un seul filtre (`orosmoSlotShadow`, par rang de lumière), voir « Lecture des ombres » ; debug « cascades » (M10 bis G1043, macro `OROSMO_CASCADE_DEBUG`) : `orosmoDebugCascade` (index de la première cascade qui contient le point, repli sur l'image des casters mobiles ; -1 sinon) et `orosmoCascadeDebugColor` (rouge, vert, bleu, jaune, puis cycle), lus par `mesh.frag` pour la vue de debug `cascades`. Groupe 1, bindings 6 (atlas, échantillonneur de comparaison) et 7 (`ShadowReceiverData`, std140, vérifié par `static_assert`) |
| `shaders/rhi/shadow_caster*.vert`, `shadow_caster.frag`, `shadow_tile.*` | casters (maillage : clip × modèle en push constants ; instancié : `GpuInstance` aux emplacements 8 à 11) ; effacement et recopie d'une tuile (le RHI n'a pas de copie de texture à texture : `gl_FragDepth`) |

**Ombres dédiées et deux résolutions (API, lot 14).** `ShadowFeature::setCasterDedicated(caster, groupe, centre, rayon)` : les
casters d'un groupe ont, pour la lumière directionnelle ombrée, une tuile cadrée sur leur sphère (`fitSphere`, côté
`ShadowSettings::dedicatedResolution`) et quittent les cascades ; sans place, une ombre plus proche prend la tuile d'une
plus lointaine, qui reste dans les cascades (`ShadowStats::dedicatedDropped`) ; dès qu'une ombre dédiée ne trouve ni place
ni plus lointaine à qui prendre, les suivantes (plus lointaines, même taille) gardent l'ombre ordinaire sans autre
recherche (travail linéaire en nombre de demandes, même avec des milliers d'objets). L'image où un groupe gagne ou perd sa
tuile, les vues ordinaires de la lumière sont redessinées hors amortissement et budget (l'objet les quitte ou y revient la
même image que sa vue dédiée change : ni ombre double, ni ombre absente). **M10 L8** : une ombre dédiée par
objet ET par lumière ombrée qui l'atteint (G620) : sous un projecteur ou une ponctuelle, une perspective depuis la lumière cadrée
sur la sphère (`fitSphereFromPoint` : proche à la surface de la sphère, lointain à la portée de la lumière ; ombre ordinaire si
la lumière est dans la sphère, trop près d'elle ou si `spotNear` la coupe ; « trop près » dépend de la résolution, le cadre
ayant un bord de cinq texels : environ 1,16 rayon à 1024, 1,84 à 16), lue avec les autres vues de la
lumière (avec son fondu, dans la portée `spotNear` / `spotRange` de l'ombre comme l'ordinaire, et même hors de la tuile
ordinaire d'un projecteur, au bord du cône),
l'objet quittant les vues ordinaires de CETTE lumière (`servedFor`) ; les données sont rangées après celles du soleil
(`ShadowGpuData::atlas.w`, puis `points.y`, `params.w` = index de la lumière). Objets d'un `ObjectSet` :
`setObjectDedicated(caster, objet, groupe, centre, rayon)` (dessiné seul au niveau 0, écarté des lots ordinaires par
`VisibilityOptions::skipSlots` ; une inscription dont l'objet a quitté l'`ObjectSet` est oubliée, l'objet qui reprend son
emplacement reste ordinaire ; génération et maillage du niveau 0 entrent dans l'empreinte). Cache (G622) : une vue dédiée n'est redessinée que si son cadre, la lumière ou ses casters
(matrice, transparence, `setCasterRevision` pour des sommets déformés) changent ; jamais dessinée, elle est hors budget, ensuite
dans le budget (`ShadowStats::dedicatedUpdated`). Coût mesuré : `docs/STATUS.md`, « M10 lot L8 ». Une tuile ORDINAIRE plus petite que
la taille demandée (deux résolutions réduites par `fitRequestsInAtlas`, ou faute de place) est signalée au journal une fois
par changement de l'ensemble des réductions, quel que soit l'ordre des demandes (`warnShrunk`, `ShadowStats::shrunkViews`,
G623) ; une ombre dédiée n'est jamais réduite (sans place : `dedicatedDropped`, ombre ordinaire gardée). `LightShadowParams::splitMoving` : deux vues par cascade ou projecteur, casters fixes
gardés (`maxResolution`) et mobiles (`movingResolution`) ; les tailles sont réduites jusqu'à tenir dans l'atlas. Le récepteur
prend le minimum des visibilités ; données : `ShadowTileData` à la suite de `ShadowGpuData` (même atlas, mêmes liaisons).

**Lecture des ombres (G1316).** `ShadowGpuData` (`gpuData()`) décrit les vues publiées, par lumière ; `packShadowReceiver` en fait le bloc
envoyé au GPU, `ShadowReceiverData` (14 560 octets au plus, seules les vues utilisées sont envoyées) :

- `owners` : index de la lumière de chaque **rang** (0 la directionnelle, puis les projecteurs, puis les omnidirectionnelles ; -1 : aucune) ;
- `lights[rang]` : première vue, nombre de vues ordinaires (cascades puis casters mobiles, projecteur puis mobiles, une face de cube), ombres
  dédiées de cette lumière, à la suite les unes des autres, fondu, portée, et un **volume** qui contient toutes ses ombres dédiées (cylindre
  pour le soleil, cône pour une lumière locale) : un point dehors n'en lit aucune ;
- `views` : toutes les vues sous la même forme : trois lignes de matrice (u × w, v × w, profondeur), tuile, taille d'un texel, et de quoi passer
  d'une distance à la profondeur de l'atlas ; `faces` : une tuile par face de cube (la projection est faite par échange d'axes) ;
- `disk` : disque de Vogel de la recherche et du filtre, deux échantillons par vec4 (nombres d'échantillons arrondis au pair au-dessus).

`orosmoSlotShadow(rang, …)` parcourt les vues de la lumière dans **une** boucle et n'a qu'**un** filtre (PCSS ou PCF). Le compilateur du pilote
recopie une fonction à chaque appel : avant, huit copies du PCSS (cascade, fondu, casters mobiles, ombres dédiées, projecteur, face…), soit 62
boucles et 3 868 instructions en SIMD8 dans `shadow_half.comp` ; maintenant 6 boucles, environ 800 instructions, en SIMD16 (Intel, Mesa
26.1.6). La boucle avance du même pas pour tous les pixels : chaque vue est lue une fois par groupe de pixels, seule la face d'un cube
dépend du pixel. Les lumières à l'ombre complète s'arrêtent là. Le PCF (2r + 1)² se fait en (r + 1)² lectures bilinéaires de mêmes poids.
Un matériau à demi-résolution (`shadow_upsample.glsl`) calcule ses pixels de bord avant l'éclairage (`orosmoHalfShadowPrepare`).

**Vues inchangées (G1317).** `ShadowSettings::keepUnchangedViews` (faux par défaut, vrai dans l'API simple) : une vue d'une lumière en mode
`Dynamic` n'est pas redessinée si ni sa matrice, ni ses casters, ni leurs sommets (`Mesh::vertexRevision`, `setCasterRevision`, révision des
sources) n'ont changé ; mêmes empreintes que le mode `Cached`, même image. À laisser faux si un caster change sans que le renderer le sache
(tampon de sommets écrit par un shader sans `setCasterRevision`).

**Sources de casters (M10 L8c, G199, G940).** Un caster peut être dessiné par son propriétaire avec ses propres données sur le GPU
(`ShadowCasterSource`, `shadow_caster_source.hpp`) : le plugin ne connaît que des éléments (`ShadowSourceItem` : numéro, boîte monde,
révision, groupe et sphère d'ombre dédiée), donnés à chaque image par `setSourceItems`. Pour chaque vue, il garde les éléments
qu'elle voit (rejet par la boîte ; ceux d'une ombre dédiée dans leur vue seulement, comme `setCasterDedicated`), les ajoute à
l'empreinte (identifiant, numéro, révision : une source qui s'anime redessine les vues qu'elle touche, comme un caster `kMovable`),
puis appelle une fois par image `prepareShadowDraws(éléments de tous les dessins retenus, bout à bout)` (la source envoie ses
instances avant toute passe) et, dans la passe, `recordShadowDraws(encodeur, clip de la vue, premier, nombre)` (la source lie son
pipeline, base `shadowCasterState()`). Le renderer ne dépend de rien au-dessus de lui : `anim::CrowdRenderer` remplit l'interface
(palettes de la foule, variante profondeur seule de `mesh_pbr_crowd.vert`) et `app::SceneRenderSystem` l'inscrit. Coût mesuré :
`docs/STATUS.md`, « M10 lot L8c ».

`Light` porte `mobility` (défaut `kDynamic`) et `shadowMode` (défaut `kNone` : aucune lumière existante n'a d'ombre sans le demander).
`mesh.frag` multiplie la lumière directionnelle ET les projecteurs (`lightContribution`, donc en forward comme en forward+) par
`orosmoLightShadow` ; la pré-passe de profondeur (premier entier des push constants = 2) ne calcule aucun éclairage, donc ne lit pas les
ombres ; sans `OROSMO_SHADOWS` la fonction rend 1 (image identique au
pixel près, vérifié sur la capture de la démo).

**Comportement de chaque combinaison** (`resolveShadowBehavior`, testé sur CPU et sur GPU pour les 12 combinaisons) :

| Mobilité \ mode | `None` | `Baked` | `Dynamic` | `Cached` |
| --- | --- | --- | --- | --- |
| `Static` (rien ne change) | pas d'ombre | données cuites chargées (M10 L7) : **ni direct ni ombre en temps réel**, statut `kBaked` ; sans données : **repli `Cached`**, statut `kBakedFallback` (averti une fois) | toutes les casters redessinées à chaque mise à jour | fixe en cache, mobiles par-dessus |
| `Stationary` (couleur seule) | pas d'ombre | comme `Static` : `kBaked` avec données, sinon repli `Cached`, `kBakedFallback` | idem | idem |
| `Dynamic` (tout) | pas d'ombre | combinaison invalide : **repli `Dynamic`**, `kInvalidCombination` | idem | cache invalidé à chaque changement de la lumière |

Une lumière `Static` qui bouge ou change de couleur, ou `Stationary` qui bouge, est une **violation** : comptée
(`ShadowStats::mobilityViolations`), avertie dans le journal, et ses vues sont redessinées (l'ombre reste juste). Une lumière ponctuelle
est ombrée par six vues depuis M10 (REN-09, ci-dessous) ; une directionnelle au-delà de la première ombrée reste `kUnsupportedType`.

**Cascades (REN-07).** Une seule lumière directionnelle ombrée (la première), 1 à 4 cascades sur `[proche, maxDistance]`. Stabilité :
le rayon de la sphère d'une tranche ne dépend que de la tranche et du champ (pas de l'orientation), le centre et la profondeur sont
ancrés sur la grille de texels dans le repère de la lumière : un déplacement de la caméra décale la projection d'un nombre entier de
texels, un déplacement sous-texel ne change pas la matrice (test `fitCascade`). Les matrices sont calculées dans le monde puis ramenées
au repère des shaders (rendu relatif à la caméra compris). Fondu sur la dernière fraction (`fadeFraction`) de `maxDistance`.

**Atlas, budget, cache (REN-08).** Un atlas de profondeur (`atlasSize`²) et un cache de même taille. Chaque vue (cascade ou projecteur)
demande une tuile : servies par priorité de la lumière, directionnelle d'abord, cascades proches d'abord ; une vue moins prioritaire est
évincée au besoin, puis la taille est divisée par deux jusqu'à `minTileSize`, sinon la vue est abandonnée (`dropped`, et `kAtlasFull` si la
lumière n'a plus aucune vue). Projecteurs : résolution divisée par deux à chaque doublement de la distance au-delà de la portée, au plus
`maxSpotShadows`, plus de vue au-delà de `fadeEnd` (`kFaded`), fondu entre `fadeStart` et `fadeEnd`. Mises à jour : au plus
`maxViewUpdatesPerFrame` vues par image (jamais dessinées d'abord, puis priorité, puis la plus ancienne : pas de famine), une cascade `i`
au plus une image sur `cascadeUpdateInterval[i]` ; une vue reportée garde son contenu ET sa matrice (le récepteur reste cohérent).
Cache (`Cached`) : la géométrie fixe d'une vue est dessinée dans le cache quand la vue (matrice, tuile) ou la liste des casters fixes
(hachage des matrices) change ; sinon la tuile n'est recopiée sous les casters mobiles que si leur liste a changé ; si rien n'a bougé,
**rien n'est dessiné** (aucune passe). Culling par vue d'ombre (pyramide de la vue ; `ObjectSet::prepare` avec le LOD choisi depuis la
caméra), un `drawIndexed` instancié par lot.

**Passes du graphe** : `shadow.cache` (cache, s'il y a de la géométrie fixe à redessiner) puis `shadow.atlas`, avant `scene` ; aucune
passe quand rien n'est à mettre à jour.

**Mesures** (`ShadowStats`). Test `ShadowFeature cache` (2 cascades, une caster fixe, une mobile) : 1re image 2 redessins du cache +
2 recopies (2 passes) ; **image statique : 0 vue redessinée, 0 passe, 0 dessin** ; caster mobile déplacée : 2 recopies + 2 dessins
mobiles, 1 passe, cache non redessiné. Démo (`--shadows on`, 1280×720, 4 cascades, structure fixe, cristal et prismes mobiles,
animation en cours) : 1re image 4 redessins du cache, 2 passes, 19 dessins ; ensuite **0 redessin de la géométrie fixe**, 2 à 4 vues
recopiées par image (amortissement 1, 1, 2, 4), 1 passe, 7 à 15 dessins. En mode `Dynamic`, chaque vue due est redessinée entièrement à
chaque image même immobile (test des combinaisons).

Démo : `apps/demo/bin/debug/main --shadows on` (défaut `off` : captures inchangées) ; les compteurs sont journalisés (12 premières
images, puis toutes les 600). Capture : `make demo-capture` (`build/demo-capture/shadows`), référence
`docs/BASELINE/reference/scene-opengl-demo-shadows-1280x720.png`.

**Ponctuelles et projecteurs larges (M10 L1 : REN-09, G174).** Une lumière ponctuelle ombrée, ou un projecteur de demi-angle au-delà
de 85 degrés (`kMaxSpotShadowHalfAngle`, que `fitSpot` refuse toujours plutôt que de tronquer le cône), est dessinée en **six vues
perspectives dans l'atlas existant** (faces d'un cube : +X, -X, +Y, -Y, +Z, -Z ; `pointFaceBasis`, `fitPointFace`), une tuile par face,
comme un projecteur. Un projecteur large ne demande que les faces que son cône touche (`pointShadowFacesForCone` : 5 faces pour 86 à
125 degrés vers le bas). Le récepteur choisit la face par l'axe dominant de (point - lumière) (`pointShadowFace`),
projette avec la même base (`orosmoFaceSpace` ; `pointFaceNdc` en est la copie CPU, testée contre les matrices) et compare la profondeur le long de l'axe de
la face, recalculée comme pour un projecteur. Chaque face couvre un peu plus de 90 degrés (`pointShadowTanHalf` : une **bande de garde**
de `pcfRadius + 2` texels autour de la région dominante, le rayon maximal du noyau + 2 avec le PCSS de L4) : le PCF et la marge du récepteur ne sortent jamais de la tuile près des
arêtes du cube (ni fuite ni fausse ombre aux coutures, test des diagonales).

*Pourquoi six vues dans l'atlas plutôt qu'un cubemap* : tout le reste du plugin s'applique sans changement (allocateur buddy,
réduction des tailles pour tout faire tenir, budget de mises à jour, cache `Cached` par vue, recopie, culling par vue, casters instanciés,
transparents REN-39, statistiques), le groupe récepteur garde ses deux liaisons (6 et 7) et ses pipelines, et le RHI n'a besoin
d'**aucune capacité nouvelle** (pas de cubemap en cible de rendu, de vue par face ni de `samplerCubeShadow` à ajouter pour Vulkan ET
OpenGL ; règle 4 et 11 respectées sans repli à écrire). Le coût : six tuiles par lumière et un choix de face dans le shader ;
le filtrage ne traverse pas les arêtes (la bande de garde le rend inutile).

Réglages : `ShadowSettings::pointResolution` (côté d'une face, 512 par défaut ; réduit avec la distance comme un projecteur),
`maxPointShadows` (au plus `kMaxPointShadows` = 4, les plus prioritaires puis les plus proches ; les autres : `kAtlasFull`) ;
`LightShadowParams::spotNear` / `spotRange` (plans), `fadeStart` / `fadeEnd`, `priority`, `maxResolution` (par face) valent pour les
deux. Quand des faces de cubes sont demandées, les tailles sont réduites d'avance pour que toutes les vues tiennent dans l'atlas
(`fitRequestsInAtlas`, comme pour les deux résolutions). Les faces d'une même lumière sont **mises à jour la même image** (une seule
pose par lumière pour le récepteur) : la première prend sur le budget, les suivantes aussi tant qu'il en reste, puis le dépassent
(jusqu'à cinq vues). Données du récepteur : `ShadowGpuData::points`, `pointPosition`, `pointParams`, `pointFaceRect`,
`pointFaceParams`, envoyées dans `ShadowReceiverData::faces` (G1316). Statistique : `ShadowStats::pointFaces`.
Tests : `tests/renderer/shadow_tests.cpp`, cas `Point shadow faces` (bases, face dominante, vue = `lookAtRH`, projection du shader =
matrices, garde), `Point shadow faces for a wide spot`, `Point shadow atlas budget` (sans GPU) ; `Point light shadow: spheres all
around the light` (cinq boules autour de la lumière, ombres exactes dans les six faces, éclairé aux coutures, cache), `Point light shadow
in mesh.frag` (forward et forward+), `Wide spot shadow`, `Point light shadows: at most maxPointShadows` (OpenGL et Vulkan, validation à 0).

Limites : pas d'ombres de contact (écran ; il faudrait une pré-passe de profondeur) ; pas de fondu entre cascades (bascule nette) ;
une seule directionnelle ombrée ; ponctuelles : une seule image par face (pas de deux résolutions, `splitMoving` sans effet), au plus
quatre, et les plans `spotNear` / `spotRange` ne suivent pas la portée de la lumière (G922) : les objets au-delà de la portée ne sont toutefois pas dessinés dans ses vues (G1453), ni leur ombre lue à demi-résolution (G1451) ; `Baked` sans cuisson (REN-16) ;
le cache d'une cascade est redessiné dès que la caméra se déplace d'un texel (pas de défilement de la tuile) ; casters des deux faces
(pas de biais matériel : le RHI n'a pas de `depthBias`), biais dans le récepteur ; les casters `Mesh` à données d'instance propres sont
refusées ; LOD : les deux niveaux d'un fondu sont dessinés dans l'ombre (pas de tramage).

**Pénombre variable (M10 L4 : REN-09, PCSS).** `ShadowSettings::softShadows` (éteint par défaut : chaque vue garde le PCF de
`pcfRadius`, image identique à celle d'avant le lot) donne aux ombres un bord qui s'élargit avec la distance entre le bloqueur et le
récepteur et avec la taille de la source (*percentage-closer soft shadows*, Fernando 2005) : net au contact, flou loin de l'objet.
Toutes les vues le suivent : cascades et ombres dédiées du soleil (taille angulaire), projecteurs, faces de cube des ponctuelles et
projecteurs larges, lumières de surface (projecteur au centre, de la taille réelle du rectangle ou du disque : G910 en partie corrigé),
images des casters mobiles. Taille de la source (noms d'Unreal) : `LightShadowParams::sourceAngle`, diamètre apparent en degrés d'une
directionnelle (défaut `kDefaultSourceAngleDegrees` = 0,5357°, le soleil) ; `sourceRadius`, rayon en mètres sinon (défaut
`kDefaultSourceRadius` = 0,1 m ; une lumière de surface prend sa vraie taille : disque de même aire pour un rectangle) ; 0 : net
(`pcssSourceRadius`).

Algorithme (`orosmoSlotShadow`, `shadow_receiver.glsl`), PCSS classique depuis M10 L4b : (1) recherche des bloqueurs sur un disque de
rayon `wMax` = la pénombre que donnerait un bloqueur au début de la vue, bornée par `softMaxRadius` ; (2) **profondeur moyenne des
bloqueurs** ; (3) filtre de `softSamples` échantillons d'un disque de Vogel (spirale d'angle d'or, proche d'un disque de Poisson) de
rayon la pénombre de cette profondeur, au moins `pcfRadius`, tourné par pixel (bruit à gradient entrelacé, `softRotate`).
**L'atlas est lié deux fois** au groupe 1 : liaison 6 avec l'échantillonneur de comparaison (PCF et filtre), liaison 8
(`kShadowDepthBinding`, `orosmoShadowDepth`, M10 L4b) avec l'échantillonneur au plus proche sans comparaison de la recopie du cache
(`shadow.point`). Le groupe avait 8 liaisons jusqu'à L6 (`mesh_pbr.frag` prend 0 à 5, les ombres 6 et 7) ; depuis, 16 (`rhi::flatBinding` :
emplacement OpenGL 33 pour (1, 8) ; Vulkan : layout tiré de la réflexion). La recherche lit `softSearchSamples` + 1 profondeurs (le
premier échantillon est le point lui-même : un petit bloqueur juste au-dessus n'échappe pas à un disque large et peu échantillonné),
garde celles plus proches de la lumière que le récepteur et en fait la moyenne **dans l'atlas** (G1316) : la pénombre est proportionnelle à
l'écart de profondeur de l'atlas (`ShadowReceiverView::tile.w`), la moyenne des profondeurs donne donc la moyenne des pénombres
(`pcssPerspectivePenumbra`, `pcssOrthoPenumbra`) sans repasser en distance ; aucune : le point est éclairé, sans filtre. Avant L4b, faute de liaison libre, la recherche ne faisait que des comparaisons et prenait la pénombre **médiane** par
dichotomie (4 pas, `(softSearchSamples + 1) × 5` comparaisons bilinéaires) : `pcssMedianPenumbra` et `kPcssSearchSteps` sont retirés,
`pcssPerspectiveBlocker` et `pcssOrthoHeight` restent (inverses, pour les tests). Chaque échantillon est comparé à la profondeur du **plan
du récepteur** sous lui (gradient exact, tiré de la normale : la profondeur de l'atlas est affine en uv sur un plan ; pente bornée à 10) : un grand noyau
sur une pente ne s'ombre pas lui-même. Les échantillons sont bornés à la tuile ; sur une face de cube, le rayon est borné par la bande
de garde réelle de la face (`pointShadowGuardOf`, `pointShadowKernelBound` : garde − 1,5 texel), et la garde est élargie au rayon
maximal quand le PCSS est allumé (`pointShadowGuardTexels` : `ceil(softMaxRadius) + 2`, au plus le quart de la face) : le noyau ne lit
jamais la tuile voisine de l'atlas (pas de fuite aux arêtes). Aucune capacité optionnelle : comparaisons et boucles du cœur de
GLSL 4.3 et Vulkan 1.3 (règle 11 sans repli nécessaire). Données : `ShadowGpuData::soft`, `softSun`, `spotSource`,
`pointFaceParams[].w`.

**Taille de la source par lumière** : `ShadowFeature::setLightParams(index, {.sourceRadius = …})` ou `{.sourceAngle = …}` règle
**une** lumière ; deux lumières du même type gardent chacune la leur (cas « PCSS per light… » : deux projecteurs, 0,25 et 0,75 m,
deux pénombres dans la même image). API simple : `Entity::setSourceRadius` / `setSourceAngle` (ou `Scene::…`), par entité, jusqu'au
bloc des ombres (cas « M10-L4b source size per light… »). Défauts gardés (A135) : soleil 0,5357°, ponctuelles et projecteurs 0,1 m,
surfaces à leur vraie taille ; PCSS éteint par défaut.

Coût mesuré (cas « PCSS GPU cost », 1280 × 720, sol avec le vrai `mesh.frag`, soleil + projecteur + ponctuelle ombrés, Intel Arc,
binaire de tests en release) : voir `docs/STATUS.md`, « M10 lot L4 » et « M10 lot L4b ». API simple : `Game::setSoftShadows`,
`Scene::setSourceRadius` / `setSourceAngle`, `Entity::setSourceRadius` / `setSourceAngle` (`LightComponent::sourceRadius`, `sourceAngle`). Tests : `tests/renderer/pcss_tests.cpp`
(suites `shadows-pcss` sans GPU et `renderer/pcss` sur OpenGL et Vulkan). Limites : G950 (résolu par L4b) à G954, G980.

#### Ombres restantes : cache des cascades, fondu, ombres de contact (M10 bis L11 : REN-08, G156)

**Cache des cascades qui suit la caméra (G156).** Avant L11, la géométrie fixe d'une cascade était redessinée dès que la caméra
bougeait d'un texel (la matrice change, l'empreinte du cache aussi). Maintenant, pour une directionnelle dont la géométrie fixe est en
cache (`kCached`, image ordinaire), le cache est dessiné pour une **ancre** (la vue d'une image) avec les casters de sa **cellule**
(`cascadeCacheCell` : la vue élargie de `ShadowSettings::cascadeCacheTexels` texels de chaque côté et en profondeur, 32 par défaut,
0 : comportement d'avant). Tant que la vue de l'image reste dans la cellule, `cascadeCacheOffset(ancre, vue)` donne le décalage entier
(colonnes, rangées, profondeur en texels : les deux vues sont sur la même grille, `fitCascade` expose `lightCenter` et `lightHalf`)
et l'action est une recopie décalée (`shadow_tile.frag`, variante `OROSMO_SHADOW_COPY` : `texelFetch` au pixel + décalage, profondeur
+ `cascadeCacheDepthBias`, 1 hors de la source, le vide reste vide : `cascadeCacheCopyDepth`), puis les bandes entrantes
(`cascadeCacheStrips` : au plus deux rectangles, sans recouvrement) sont dessinées depuis la géométrie fixe dans un ciseau
(`cascadeStripView` pour le rejet ; dessins dans la vue de l'image : `CasterDraw::model` garde la matrice du modèle pour refaire
`clip × modèle` exactement), puis les mobiles par-dessus comme avant. L'ancre est refaite quand la vue sort de la cellule ou quand
l'empreinte de la géométrie fixe de la cellule change. Compteurs : `ShadowStats::cacheShifts` (recopies décalées), `stripRedraws`
(vues avec bandes) ; `staticRedraws` reste à 0 en glissant. Limites : G1145.

**Fondu entre cascades.** `ShadowSettings::cascadeBlend` (0 à 0,5, 0 par défaut : image inchangée) : fraction du demi-côté de la
tuile où une cascade se mélange à la suivante qui contient le point (`smoothstep` sur la distance au bord de la tuile, en uv de
l'atlas : `cascadeParams[c].w` et `cascadeMoving[c].params.w`), éclairé s'il n'y en a pas. Même chose pour l'image des casters
mobiles des deux résolutions ; marche avec le PCF et le PCSS (chaque cascade avec son filtre), dans la boucle des vues (`orosmoSlotShadow`,
variables `group` et `remaining`). Limites : G1146.

**Ombres de contact.** `ShadowSettings::contactShadows` (faux par défaut), `contactLength` (0,25 m), `contactSteps` (12),
`contactThickness` (0,15 m) : pour la directionnelle ombrée, une courte marche en espace écran vers la lumière ; le point est à l'ombre
si un pas passe derrière la profondeur de la scène de plus de deux pixels et de moins de l'épaisseur (`orosmoContactShadow`, quatre
lectures par tour, départ décalé par pixel ; seulement là où un peu de lumière passe encore). Le plugin ajoute
`OROSMO_CONTACT_SHADOWS` à `shaderDefines()` (les programmes compilés avec `SceneRenderer::shaderDefines()` déclarent l'échantillonneur
`orosmoContactDepth`, liaison `kContactDepthBinding` = 15 du groupe 0, ajoutée par `addFrameBinding`) ; sans la définition, le shader
et les octets de l'image sont ceux d'avant. La profondeur relue est celle de **l'image précédente** : la passe `shadow.contact.depth`
la recopie après la passe de scène (lecture de `sceneDepth`, qui doit être échantillonnable :
`SceneRenderer::setDepthAsTextureEnabled(true)`, sinon un avertissement et rien), et `contactMatrix` reprojette le point de cette
image dans le clip de la précédente (origine du rendu relatif à la caméra comprise). `ShadowStats::contactShadows` dit si elles
étaient actives. Limites : G1147, G1148 ; choix et proposition d'accès à la profondeur du prépassage : A152.

**Ombres de contact avant la scène (G1450).** Avec les ombres à demi-résolution (`halfResolution`), la marche se fait dans la profondeur de la
pré-passe de l'image en cours, avant la passe de scène, et le matériau n'en lit que le résultat (définition `OROSMO_CONTACT_MASK`) :
1. « shadow.contact.tiles » (`shadow_contact_tiles.comp`) : un texel par carré de `kContactTile` pixels, un plan de profondeur qui majore tous
   ses pixels. La profondeur reverse-Z est affine à l'écran sur un plan : deux carrés du même sol ont le même plan.
2. « shadow.contact.reach » (`shadow_contact_reach.comp`) : un carré plan dont rien ne dépasse, là où ses rayons passent, n'a aucun pixel
   caché. Un point qui cache un rayon est devant lui de plus du biais de la marche, et le rayon est devant le plan : ce point dépasse donc du
   plan de plus du biais. La marche y est sautée sans changer l'image.
3. « shadow.contact » (`shadow_contact.comp`) : la marche de `orosmoContactShadow` dans les autres carrés. Résultat : `shadow.contact.mask`, un bit par pixel, liaison `kContactMaskBinding` = 14 du groupe 0.

Plus de recopie de la profondeur, ni de retard d'une image. Un dessin mélangé ou transmissif, absent de la pré-passe, marche dans la
profondeur linéaire du repère à demi-résolution. Un dessin **opaque** absent de la pré-passe (`drawCustom` sans second rappel : foules,
objets pilotés par le GPU) n'y ferait pas d'ombre : dès qu'une image en contient un (`RenderFeature::observePrepass`), le plugin revient à
la profondeur de l'image précédente jusqu'au prochain `setSettings`.

Tests : `tests/renderer/shadow_cascade_contact_tests.cpp` (suites `renderer/shadow-cascades`, sans GPU, et
`renderer/shadow-cascades/gpu`, OpenGL et Vulkan). Démo : `--contact-shadows on`, `--cascade-blend 0.1`. Coût mesuré :
`docs/STATUS.md`, « M10 bis lot L11 ».

#### Ombres des transparents (M5 : REN-39)

Avant REN-39 un transparent n'était caster que s'il était enregistré par `addMeshCaster`, et alors il projetait une ombre **pleine**
(traité comme un opaque) ; sinon il ne projetait rien. Maintenant, `ShadowFeature::setCasterTransparency(id, {mode, alpha, cutoff})`
choisit, **par caster maillage** (donc par matériau), un `TransparentShadowMode` (`transparent_shadow.hpp`, sans GPU) :

| Mode | Texels écrits dans la carte d'ombre | Usage conseillé |
| --- | --- | --- |
| `kNone` | aucun (le caster n'est pas dessiné, ni dans l'empreinte du cache) | lueurs additives, particules |
| `kFull` (défaut) | tous : ombre pleine, `alpha` ignoré | verre très opaque, comportement d'avant REN-39 |
| `kMasked` | tous si `alpha >= cutoff`, sinon aucun (`discard`, même règle que `BlendMode::kMask`) | feuillage, grillages |
| `kDithered` | part ≈ `alpha`, trame de Bayer 4×4 (seuil `(m + 0,5) / 16`), `discard` | verre, fumée : ombre partielle |

`defaultTransparentShadowMode(BlendMode)` donne le conseil (opaque → pleine, masque → masquée, tramé / mélangé / prémultiplié /
transmission → tramée, additif → aucune) ; il n'est **jamais appliqué en silence** (un caster sans réglage reste en ombre pleine).
Le rejet est dans `shadow_caster.frag` (variante `OROSMO_SHADOW_ALPHA`, programme `shadow_caster.vert` + frag avec en push constants
clip × modèle puis `(alpha, seuil, mode)`, 80 octets) ; les modes `kNone` et `kFull` gardent le programme sans rejet.
La trame est calculée sur `gl_FragCoord` de l'atlas : **fixe dans l'espace de la carte**, donc stable dans le temps (aucune horloge,
aucun hasard), et le PCF du récepteur la lisse en une pénombre dont la part sombre vaut l'opacité. Précision : l'opacité est quantifiée
au seizième (`transparentShadowCoverage`), la part d'ombre mesurée sur l'image diffère d'au plus 0,12 de `alpha` (test, PCF 3×3, bords
exclus). Si la carte est très peu résolue (un texel de carte plus grand qu'un pixel et une trame visible), la trame se voit : c'est
la limite du tramage (pas de mélange temporel des ombres).

**Cache.** L'empreinte d'un caster (hachage) contient `mode`, `alpha` et `cutoff` pour `kMasked` / `kDithered` seulement : une opacité
animée d'un caster **fixe** redessine le cache de la vue, d'un caster **mobile** redessine les mobiles sur la recopie ; en `kFull`
ou `kNone` l'opacité est ignorée (rien n'est redessiné). Conseil : un caster dont l'opacité s'anime est `kMovable`, pour ne pas
redessiner toute la géométrie fixe à chaque image.
Limites : les casters d'un `ObjectSet` (instanciés) sont toujours en ombre pleine (`setCasterTransparency` répond `kUnsupported`) ;
une seule opacité par caster (pas de texture d'alpha par texel : le seuil et l'opacité sont par objet, comme dans `TransparentFeature`) ;
pas de couleur d'ombre (verre teinté : REN-38).
Démo : `--scene mixed --shadows on --transparent-shadow none|full|masked|dithered` (sans l'option : les vitres ne projettent rien,
captures de référence inchangées). Tests : `tests/renderer/transparent_shadow_tests.cpp` (suites `transparent-shadow` (CPU, `make demo-test-unit`) puis `renderer/transparent-shadow` (GPU),
OpenGL et Vulkan : aucune = éclairé, pleine = sombre, masquée au-dessus / au-dessous du seuil, tramée à 0,25 / 0,5 / 0,75, stabilité
image à image, invalidation du cache, validation à 0).

### Éclairage forward+ clusterisé et types de lumières (M5 : REN-04, REN-05)

| En-tête / fichier | Rôle |
| --- | --- |
| `forward_plus.hpp` | `ForwardPlusLighting` (plugin `RenderFeature` « forward-plus ») : passe compute `forwardplus.clusters` ; `ForwardPlusSettings` (grille 16×9×24 par défaut, budgets `maxLightsPerCluster` = 128 et `maxLights`, tranches exponentielles `nearDepth`/`farDepth`) ; `enableForwardPlus` / `disableForwardPlus` (plugin + pré-passe) ; `forwardPlusDefines` (variante de `mesh.frag`) ; listes dans l'ordre de la chaîne des lumières, surfaces à la fin (`kClusterAreaBit`, `kClusterUnshadowedBit`, `kClusterLocalBit`, `kClusterRankMask`, G1423, G1470) ; références CPU `lightRange`, `lightAttenuation`, `clusterSlice`, `spotLightTouchesBox` (M10 bis L6 : cône d'un projecteur contre une boîte, conservatif) ; `GpuClusterHeader` (std430, `static_assert`) ; debug `readClusterLightCounts`, `readClusterLights`, `readClusterStats` / `summarizeClusterCounts` |
| `shaders/include/orosmo/lights.glsl` | REN-05 : portée (`lightRange` : là où l'intensité atténuée tombe à 1/256), atténuation `1 / (a d² + b d + 1)` fenêtrée par `(1 - (d / portée)⁴)²` (nulle au-delà), cône de projecteur (`spotCone`, cosinus `outerCone` / `innerCone`), `localLightRadiance` (diffus + spéculaire Phong ; `localLightRadianceInRange` : portée déjà connue) |
| `shaders/rhi/light_block.glsl` | bloc `LightBlock` (groupe 0, binding 1), même disposition que `GpuLightHeader` + `GpuLight`. Parcours : `for (int i = lights.first; i < lights.size; i = lights.lights[i].next)` (saute les lumières vides ; parcourir tous les rangs reste juste, en ignorant le type 0) ; un shader qui traite les types 5 et 6 traite aussi le 7 (pavé) : `isAreaLight` et les fonctions de `area_lights.glsl` le font |
| `shaders/rhi/clusters.glsl` | bloc `ClusterGrid` (binding 3 : en-tête + nombre de lumières par cluster) et `ClusterLights` (binding 4 : indices) ; `clusterIndexAt`, `clusterLightCount`, `clusterLight`, `clusterHeatColor` |
| `shaders/rhi/light_clusters.comp` | un fil par cluster : boîte englobante en espace de vue (perspective ou orthographique), test sphère/boîte avec la portée de chaque lumière, dans l'ordre du tampon ; ambiantes et directionnelles dans tous les clusters ; projecteurs (M10 bis L6, G166) : en plus, cône contre la sphère englobante de la boîte (`spotLightTouchesBox`) |

**Types de lumières (REN-05).** Ambiante (en-tête et type 1), directionnelle (type 2, `direction` vers la lumière), ponctuelle
(type 3) et projecteur (type 4, `direction` = sens du faisceau, spéculaire en puissance 64 comme l'ancien shader) sont rendus par
`mesh.frag` (forward et forward+, aussi par la variante instanciée). Les ponctuelles et projecteurs étaient « réservés, non rendus »
avant M5 ; l'ancien shader (commenté) n'atténuait pas le spéculaire, qui l'est maintenant (sinon la portée serait infinie). Les
positions sont en coordonnées monde ; en rendu relatif à la caméra, les shaders les ramènent à l'origine de la caméra
(`FrameData::cameraWorldHigh/Low - cameraRelativeOrigin`). Dispositions std430 vérifiées par `static_assert` (`GpuLight`,
`GpuLightHeader`, `GpuClusterHeader`) et lues par le GPU dans un test. Lumières de surface (P2) : absentes.

**Image en forward+ (REN-04).** `enableForwardPlus(renderer, device, shaders, pipelines, dossier)` active la pré-passe de profondeur
de `SceneRenderer` et enregistre le plugin ; les maillages prennent la variante `forwardPlusDefines()` de `mesh.frag`. Ordre
(docs/03) : `depth-prepass` (raster : mêmes attachements que la scène, couleur masquée, profondeur écrite ; dessins de `drawMesh`
seulement, sans fil de fer ; premier entier des push constants à 2 : `mesh.frag` n'éclaire pas ces fragments) -> `forwardplus.clusters` (compute, groupe 0 de l'image) -> `scene` (profondeur chargée, test « plus
grand ou égal » sans écriture : chaque pixel n'est éclairé qu'une fois). Les tampons de clusters sont liés au groupe 0 par
`RenderGraphBuilder::addFrameBinding` (liaisons 3 et 4 ; 3 à 7 sont réservées aux plugins) et lus par la scène
(`addSceneInput(RgBuffer)`). Le forward et le forward+ évaluent chaque lumière par la même fonction et dans le même ordre ; une
lumière écartée d'un cluster n'apporte exactement rien (fenêtre de portée, et pour un projecteur le cône extérieur où `spotCone`
est nul) : **même image** (test : tolérance 8, en pratique identique). Culling (M10 bis L6, G166) : ponctuelles et projecteurs par
leur sphère de portée contre la boîte du cluster ; un projecteur ensuite par son cône (demi-angle `acos(outerCone)`) contre la
sphère englobante de la boîte (distance signée au cône, demi-espace derrière le sommet sous 90°), conservatif et comparé à la force
brute (`spotLightTouchesBox`) ; un cône inversé (`innerCone < outerCone`) garde la sphère seule. Un projecteur de 12° est listé
dans 113 clusters au lieu de 2567 pour sa sphère ; 64 projecteurs de 15° : 0,70 lumière par cluster en moyenne au lieu de 8,6
(mesures : `docs/STATUS.md`, « M10 bis lot L6 »). Compute absent ou moins de 5 emplacements de tampons de stockage : `supports` faux, `enableForwardPlus` renvoie
kUnsupported, l'application garde le forward (la démo le journalise).

**Budgets.** `maxLights` : seules les N premières lumières qui éclairent sont examinées, dans l'ordre du tampon, celles de surface en dernier. `maxLightsPerCluster` : un cluster liste au plus
N lumières (les premières dans l'ordre) ; `clusterCounts` garde le nombre réel, `readClusterStats().overflowingClusters` compte les
débordements (et la variante de debug les peint en magenta). Au-delà d'un budget, l'image du forward+ diffère du forward.

**Debug « lumières par cluster ».** Côté GPU : variante `forwardPlusDefines(true)` (`OROSMO_CLUSTER_DEBUG`) qui peint chaque fragment
selon le nombre de lumières de son cluster (bleu foncé : aucune ; bleu -> vert -> jaune -> rouge jusqu'au budget ; magenta :
débordement) ; c'est aussi la vue de debug `clusters` (`DebugView::kClusters`, M10 bis G1043 : la macro est ajoutée à
`SceneRenderer::shaderDefines()` tant que la vue est active ; sans forward+, image inchangée). Côté CPU (lecture synchrone) :
`readClusterLightCounts()` (un nombre par cluster c = x + X (y + Y z)), `readClusterLights(c)`, `readClusterStats()`.

Démo : `apps/demo/bin/release/main --headless --lighting forwardplus --lights 1000` (défaut `--lighting forward`, sans lumière
ponctuelle : captures de référence inchangées) ; `--lights N` place N ponctuelles déterministes (spirale de Fibonacci, hachage entier).
Le Profiler mesure `RenderGraph/depth-prepass`, `RenderGraph/forwardplus.clusters` et `RenderGraph/scene` (journal « Perf: »).

La pré-passe ne contient que les matériaux qui écrivent la profondeur (`blendModeState(mode).depthWrite` : opaques, masqués) ; un
maillage transparent (`Mesh::setAovMaterial`) teste la profondeur de la pré-passe sans y avoir écrit la sienne.

Limites : les dessins externes (`drawCustom`, donc `InstanceRenderer`) ne sont pas dans la pré-passe et la variante instanciée lit
toutes les lumières (même image, sans le gain du forward+) ; les clusters sont construits avec les lumières actives à `endFrame` (un
seul `LightManager` par image en forward+) ; pas de culling des clusters vides par la profondeur de la pré-passe (tous les clusters
sont remplis) ; test sphère/boîte conservateur pour les projecteurs (pas de test de cône) ; une case de grille est en NDC, donc sa
taille en pixels suit la résolution.

## Règles

- **Le périphérique survit aux objets** qui le référencent (pointeur non possédé) ; la destruction des handles est différée par le RHI.
- **Erreurs** : `Result<T>`, jamais d'exception. Une recréation qui échoue (`resize`, `reconfigure`, rechargement de shader) laisse
  l'objet dans son état précédent.
- **Repère** du RHI (A26) : les octets envoyés ou lus commencent par le **haut** de l'image, comme les fichiers ; `Image` et `readPixel*` utilisent
  l'origine en **haut**, avec retournement explicite.
- **Pas d'état global, pas de singleton** : ni `GraphicsRenderState`, ni `ShaderLibrary::Instance()`.

## Boîte à outils de shaders (REN-22) et modes de fusion (REN-37, données)

- `shaders/include/orosmo/` : `math.glsl` (constantes, `saturate`, `remap`, sRGB, base orthonormée), `noise.glsl` (PCG, bruit de valeur et
  de gradient, `fbm`), `coords.glsl` (uv/NDC, octaédrique, sphérique), `depth.glsl` (position depuis la profondeur, reverse-Z zéro-à-un,
  plan lointain fini ou infini), `pbr.glsl` (GGX, Smith corrélé, Schlick, `brdfGGX`), `shadow.glsl` (PCF sur `sampler2DShadow`, biais de pente).
  Pas d'atmosphère (A39). Inclusion : `#include "../include/orosmo/math.glsl"` relatif au shader (ex. `mesh.frag`), ou `"orosmo/math.glsl"`
  avec `shaders/include` dans `ShaderLibraryConfig::includeRoots`. Tests : `tests/renderer/shader_toolbox_tests.cpp` (compilation sur
  chaque backend, valeurs en compute GPU comparées à des références CPU).
- `blend_mode.hpp` : `BlendMode` (8 modes), `blendModeState`, `applyBlendMode(GraphicsPipelineDesc&, mode)`. Le rendu des transparents
  est dans `transparent_feature.hpp` (ci-dessous) ; la réfraction (REN-38) n'est pas là.

## Transparents triés (REN-32, REN-37 rendu)

`TransparentFeature` (`transparent_feature.hpp`) est un `RenderFeature` : sa passe `transparents` (raster, couleur et profondeur de la
scène en `kLoad`) s'exécute après `scene`. `submit(scene, mesh, TransparentMaterial)` dépose un objet (mode, opacité, seuil, priorité de
tri, décalage du centre) ; le pipeline vient de `blendModeState` (mélange, écriture de profondeur). Ordre fixe : (1) opaques, masqués,
tramés (profondeur écrite, ordre de dépôt) ; (2) `Blend` / `Premultiplied` / `Transmission` triés de l'arrière vers l'avant (distance du
centre à la caméra, priorité de matériau d'abord, égalité : ordre de dépôt) sans écriture de profondeur ; (3) `Additive` après les mélangés.
`sortTransparents` est pure (testée sans GPU). Shader : `mesh.frag` compilé avec `OROSMO_TRANSPARENT` (push constants : fil de fer,
opacité, seuil, mode ; `Mask`, `Dithered` par trame de Bayer 4x4, `Premultiplied` prémultiplie dans le shader). Tests :
`tests/renderer/transparency_tests.cpp` (une image de référence CPU par mode, tri, priorité, profondeur de la scène, OpenGL et Vulkan).
Limites : `MaskA2C` est **Partiel** (se comporte comme `Mask` : `rhi::GraphicsPipelineDesc` n'a pas de champ `alphaToCoverage` ni de MSAA ;
proposition : ajouter `bool alphaToCoverage` et un nombre d'échantillons au RHI) ; `Transmission` déposé ici se compose comme `Blend` (la réfraction des matériaux PBR transmissifs est faite par la passe
`transmission` de `SceneRenderer`, M10 bis L9) ; l'opacité et le seuil sont par objet, pas par texel.

## Transparence indépendante de l'ordre, OIT pondéré (REN-40, M10 bis L5)

`oit.hpp` : `TransparencyMode` (`kSorted` par défaut, `kWeightedBlended`), `OitPasses` (`kAuto`, `kSinglePass`, `kTwoPasses`),
`oitPassesFor(capabilities, requested)`, `oitWeight(viewDepth, alpha)` (équation 7 de McGuire et Bavoil 2013, même formule dans
`shaders/rhi/oit.glsl`), `oitComposite` (référence CPU d'un pixel), `kOitAccumulationFormat` (RGBA16F), `kOitRevealageFormat` (R16F),
`transparencyModeName` / `transparencyModeFromName`. Réglage : `SceneRenderer::setTransparencyMode` (lu par `TransparentFeature` au
premier `submit` de l'image). Désactivé (défaut) : mêmes passes, mêmes pipelines, mêmes octets. Activé : les objets `Blend`,
`Premultiplied`, `Transmission` sont accumulés (`mesh.frag` avec `OROSMO_OIT`), puis composés plein écran (`oit_resolve.frag`) ; passes
`transparents` (objets qui écrivent la profondeur, s'il y en a), `transparents.oit.accumulate`, `transparents.oit.revealage` (repli),
`transparents.oit.resolve`, `transparents.additive` (s'il y en a). Sans `Capabilities::independentBlend` (deux mélanges différents dans
un pipeline), l'accumulation se fait en deux passes d'une cible (même image, géométrie dessinée deux fois) ; `setOitPasses(kTwoPasses)`
force ce repli. `TransparentStats::weightedBlended`, `TransparentStats::oitPasses`. API simple : `Game::setTransparencyMode`. Tests :
`tests/renderer/oit_tests.cpp` (suite `renderer/oit`). Limites : G1100 à G1104.

## Vernis, tissu et parallaxe (REN-12b, M10 bis L8)

`material.hpp` : trois extensions du matériau PBR, chacune une variante par defines (un matériau qui ne les a pas garde ses bits,
ses defines, son programme et ses octets). Noms de glTF (`KHR_materials_clearcoat`, `KHR_materials_sheen`).

- **Vernis** (*clearcoat*) : `PbrMaterialDesc::clearcoat`, `PbrParams::clearcoat`, `clearcoatRoughness`, `clearcoatNormalScale` ;
  cartes `PbrMap::kClearcoat` (R), `kClearcoatRoughness` (G), `kClearcoatNormal`. Couche GGX de F0 0,04 (Smith corrélé) au-dessus
  de la base ; la base (émission comprise) est atténuée par `clearcoat × F(n_c·v)`. Énergie ≤ 1 par construction.
- **Tissu** (*sheen*) : `PbrMaterialDesc::sheen`, `PbrParams::sheenColor`, `sheenRoughness` ; cartes `kSheenColor` (RGB, sRGB),
  `kSheenRoughness` (A). Distribution « Charlie » (Estevez et Kulla 2017), visibilité de Kulla ; albédo directionnel par une formule
  ajustée (`sheenAlbedo` dans `pbr.glsl`, sans table ; écart à l'intégrale ≤ 0,04 vérifié, 0,032 mesuré, G1135) ; la base est multipliée par
  `1 − max(sheenColor) × E(n·v)`.
- **Parallaxe** (*parallax occlusion mapping*) : carte `kHeight` (R : 1 = surface, 0 = fond), `PbrParams::heightScale` (profondeur
  en unités d'UV, défaut 0,02), `parallaxMinSteps` (8) et `parallaxMaxSteps` (32) : nombre de pas selon l'angle (de face : min ; rasant :
  max), recherche linéaire puis une sécante (`shaders/include/orosmo/parallax.glsl`, `parallaxOcclusionUv`). Toutes les cartes du
  matériau sont lues aux UV décalées. Sans ombre propre ni *pixel depth offset* (G1136).

Liaisons du groupe 1 : 0 à 4 cartes de base, 5 bloc `MaterialBlock` (128 octets depuis L8 : trois `vec4` de plus), 6 à 8 ombres,
**9 à 14** cartes des extensions (`pbrMapBinding`), 15 transmission et épaisseur (M10 bis L9). Bits de variante 10 à 19 (`kPbrClearcoat` … `kPbrSheenRoughnessPacked`) ;
une carte de rugosité qui est la même texture que la carte de vernis (ou de couleur du tissu), comme dans les exemples de Khronos,
n'est pas liée deux fois (variante « packed »). Les deux couches reçoivent les lumières directes (directionnelle,
ponctuelle, spot, surface via les LTC : `layerLight`). Le vernis reçoit en plus les réflexions de l'environnement (`coatEnvironment` :
IBL préfiltrée + table BRDF, mêlée aux sondes de réflexion de la GI, ou la GI seule), pas l'éclairage diffus ; le tissu reçoit
l'irradiance diffuse (`layerDiffuse` : ambiante, grille GI et sondes cuites, lightmap, irradiance IBL).

**Budget de textures** : `pbrSampledTextureCount(features, extraDefines)` compte les textures lues par le fragment (12 au plus avant
L8, 18 avec tout) ; `fitPbrTextureLimit(features, extraDefines, limit)` retire d'abord la normale du vernis, puis la parallaxe ;
`PbrShaderCache::program` l'applique avec `rhi::Capabilities::maxSampledTexturesPerStage` (ou `setSampledTextureLimit`, pour les
tests) et avertit une fois. Les foules (`anim/crowd.cpp`) suivent la même règle. Tests : `tests/renderer/materials_advanced_tests.cpp`
(suites `renderer/materials-advanced` et `renderer/materials-advanced/gpu`). Limites : G1135 à G1139.

## Transmission et volume (REN-12c, M10 bis L9)

Verre, eau, plastique clair : `KHR_materials_transmission`, `KHR_materials_volume` et `KHR_materials_ior` par **réfraction en espace
écran** (*screen-space refraction*), comme Filament et le *Khronos glTF Sample Viewer*. Éteint par défaut : sans matériau transmissif,
les passes, les programmes et les octets sont ceux d'avant (aucune texture allouée).

- **Matériau** (`material.hpp`) : `PbrMaterialDesc::transmission` (vrai si le facteur de l'asset est > 0) ; `PbrParams::transmission`
  (*transmission factor*, [0, 1]), `ior` (indice de réfraction, ≥ 1, 1,5 par défaut), `thickness` (*thickness factor*, mètres dans
  l'espace de l'objet), `attenuationDistance` (0 = infinie), `attenuationColor` ; cartes `PbrMap::kTransmission` (canal R) et
  `kThickness` (canal G), **même liaison 15** du groupe 1 (une seule texture, G1162). Bits `kPbrTransmission`, `kPbrTransmissionMap`,
  `kPbrThicknessMap` ; defines `OROSMO_PBR_TRANSMISSION`, `OROSMO_PBR_TRANSMISSION_MAP`, `OROSMO_PBR_THICKNESS_MAP` ; bloc
  `MaterialBlock` de 160 octets (deux `vec4` : facteur, ior, épaisseur, distance ; couleur d'atténuation). `PbrMaterial::blend()` vaut
  `BlendMode::kTransmission` pour un matériau transmissif. Paramètres vérifiés (`kInvalidArgument`).
- **Passes** (`SceneRenderer`) : un dessin dont le mode lit la scène (`blendModeState(kTransmission).readsSceneColor`) n'est pas joué
  par la passe `scene`. Après elle, `transmission.copy` copie la couleur de la scène opaque dans `scene.transmission` (même format) :
  seulement le rectangle d'écran que les objets transmissifs peuvent lire (boîte projetée, agrandie de l'épaisseur du volume,
  `transmissionReadRect`), niveaux 0 et 1, quand tous sont lisses (niveau de mip sous 1 : rugosité sous 0,1 environ) et à sommets fixes ;
  sinon toute l'image et toute la chaîne de mips (`generateMips`) (G1340, `transmissionCopyArea()`). Elle est liée à la **liaison 12 du groupe 0** (`kTransmissionColorBinding`, `transmission.hpp`,
  échantillonneur trilinéaire borné au bord) ; puis `transmission` dessine ces objets de l'arrière vers l'avant (distance du centre à la
  caméra), mélange `SrcAlpha`, test de profondeur sans écriture, AOV en `Load`. `transmissionDrawCount()`, `transmissionColor()`.
- **Shader** (`shaders/include/orosmo/transmission.glsl`, appelé à **un seul endroit** de `mesh_pbr.frag`, `transmittedLight`, sous
  `#ifdef OROSMO_PBR_TRANSMISSION`) : rayon `refract(−v, n, 1/ior)` normalisé × épaisseur × échelle du modèle (`transmissionRay`, échelle
  passée par `mesh_pbr.vert`) ; point de sortie projeté par la vue-projection (`transmissionUv`) ; niveau de mip
  `log2(largeur) × rugosité × clamp(2·ior − 2, 0, 1)` (`transmissionLod`) ; Beer-Lambert `couleur^(distance / distance d'atténuation)`
  (`volumeAttenuation`) ; lumière transmise `t · (1 − metallic) · (1 − envBrdf) · atténuée · baseColor` (`transmissionEnvBrdf`,
  approximation de Karis) ; la base diffuse est multipliée par `1 − t`. Les ombres (`orosmoLightShadow`) gardent leur appel unique.
  Références CPU de même nom : `transmission.hpp` (`transmissionRay`, `transmissionLod`, `transmissionUv`, `volumeAttenuation`,
  `transmissionEnvBrdf`).
- **Éclairage du verre** (G1413) : le verre n'est pas dans la pré-passe, donc rien de la demi-résolution ne vaut pour lui. Dans cette
  variante, `mesh_pbr.frag` ne la lit pas ; il calcule la lumière transmise avant la boucle des lumières, et n'ombre une lumière que si elle
  vaut plus de 1/4096 de la lumière qui traverse et de celle des lampes de surface (seuil fixé avant la boucle, divisé par le nombre de lumières au-delà de quatre). Un verre entièrement transmissif (`transmission` 1) ne diffuse rien :
  l'éclairage global n'est pas lu, et une lumière de surface hors du cône du reflet est sautée (`areaLightOffMirror`). Même image à 1/255
  près ; la passe coûte trois fois moins dans la scène `lighting`.
- **OIT** (G1101) : en mode `kWeightedBlended`, un maillage `drawMesh` à matériau PBR `kBlend` / `kPremultiplied` est confié au
  premier plugin enregistré qui est un **receveur de transparents** (*transparent receiver*, M10 bis L20, A153 point 4 :
  `RenderFeature::receivesTransparents()` vrai, puis `RenderFeature::receiveTransparent(scene, mesh, mode)`), aujourd'hui
  `TransparentFeature` (variantes `OROSMO_OIT` 1, 2, 3 de `mesh_pbr.frag`, `SceneRenderer::pbrProgram`) ; le renderer ne connaît
  plus la classe du plugin (plus de `dynamic_cast`). En mode trié, ou sans receveur, rien ne change. Les verres restent dans la
  passe `transmission` (G1165). Un plugin à soi peut recevoir ces maillages :

  ```cpp
  struct MyTransparents final : renderer::RenderFeature
  {
      bool receivesTransparents() const noexcept override { return true; }
      core::Result<> receiveTransparent(renderer::SceneRenderer &scene, renderer::Mesh &mesh, renderer::BlendMode mode) override;
      // name(), declarePasses()...
  };
  ```
- **Assets** : `RenderModel` (`pbrMaterialDesc`) lit transmission, volume et ior du glTF et des fichiers d'objet ; formes de l'API
  simple (`spawnLayeredShape`). Les foules retirent les bits (G1164).

Tests : `tests/renderer/transmission_tests.cpp` (suites `renderer/transmission` et `renderer/transmission/gpu`), cas
`M10bis-L9 material.transmission…` de `tests/app/simple_materials_advanced_tests.cpp`. Limites : G1160 à G1169 (pas de réfraction
entre deux verres, REN-38).

## Mélange 2D/3D et plusieurs vues (R2D-05, R2D-06)

Décision : `Renderer2D::render` reste (même API, plus une surcharge à `Render2DOptions` : profondeur et matrice de vue-projection), mais il
est enveloppé dans des `RenderFeature` (`layer2d_feature.hpp`, `Layer2DFeature`, un `Renderer2D` par plugin). L'ordre fixe 3D opaque (passe
`scene`) -> 3D transparent -> 2D monde -> post-traitement -> 2D en superposition découle de l'ordre d'enregistrement avec `addFeature` :

| Mode | Passe | Détail |
| --- | --- | --- |
| `kWorld` | lit `scene.depth`, écrit `scene.color` | le plan 2D est placé dans le monde par `setPlaneTransform` et vu par la caméra 3D ; test de profondeur (reverse-Z, lecture seule). Dessiné après les transparents, qui n'écrivent pas la profondeur : un sprite derrière une vitre la recouvre. Rendu relatif à la caméra (REN-02) géré : le plan est ramené côté CPU dans le repère des maillages |
| `kOverlay` | écrit `output` | après la mise à l'échelle, en pixels de la sortie, sans profondeur |
| `kTexture` | avant `scene` | `setTextureSize`, `binding()` à donner à `Mesh::setTextures` ; shaders `mesh_textured.vert` + `mesh.frag` avec `OROSMO_TEXTURED` |

R2D-06 (`scene_view.hpp`) : `SceneView` = un `SceneRenderer` + une `Camera` + une texture de sortie (zone d'affichage) ; `render(encoder,
options, draw)` la rend. `ViewsFeature::place(vue, ViewRect)` compose des vues dans des zones de la sortie (écran partagé, incrustation,
passe `views`). Vue 3D dans l'interface : `CanvasRenderer::registerExternalImage(id, texture, sampler)` associe une `AtlasImage` sans pixels
(`newAtlasId`) à une texture du GPU, affichée par `ImageView` / `DrawImage` (le chemin de texture existant de l'UI). Les vues se rendent
avant l'`endFrame` de l'image principale. Tests : `tests/renderer/mixed_2d3d_tests.cpp`. Démo : `--scene mixed` (`apps/demo/src/scene/mixed_scene.*`).
Limites : le pixel parfait est sans effet avec une matrice 3D ; la copie de la sortie d'une vue vers une autre fenêtre n'est pas faite.

## Limites connues

- Texture 2D seulement (pas de tableau, cube, 3D côté façade ; le RHI les offre). Un échantillonneur par texture (pas de partage).
- `GpuTimer` : une mesure à la fois ; branché sur le `Profiler` par `ProfilerGpuTimerFactory` (A25), utilisé par le graphe (une mesure par passe).
- Graphe : textures transitoires 2D seulement (pas de tableau, cube, 3D ni MSAA) ; partage de mémoire seulement entre ressources de même
  description (pas d'alias d'une texture sur la mémoire d'une autre de format différent) ; les passes s'exécutent sur un seul encodeur
  (pas de files asynchrones). `FrameData` : la position de la caméra est un `float` côté `Camera` (la scission en double ne gagne rien
  tant que la caméra ne porte pas de `double`) .
- Pas d'optimisation des shaders (SPIR-V stable) ni de cache de pipelines natifs.
## Éclairage à demi-résolution (G1312, `half_lighting.hpp`)

Un plugin calcule une part de l'éclairage pour un pixel sur quatre, avant la passe de scène. Éteint tant qu'aucun plugin ne rend un
masque non nul dans `halfLightingTiles()` (ni `setHalfAreaLights`, étape 6) : ni passe, ni texture, ni définition de shader.

1. `beginFrame` lit les masques : la pré-passe de profondeur tourne alors toujours, écrit aussi l'AOV des normales (drapeau 3 des
   programmes de maillage) et la profondeur est échantillonnable.
2. « half.guide » (compute, `half_guide.comp`) écrit la tuile du repère : normale, profondeur linéaire, présence d'une surface.
3. `declareHalfLighting` de chaque plugin déclare sa passe : « gi.half » (`GiSettings::halfResolution`), « shadow.half »
   (`ShadowSettings::halfResolution`, une voie par lumière ombrée, quatre au plus : `shadow_half_common.glsl`). Elle suit la pré-passe et précède
   la scène ; ses autres entrées (données des sondes) sont ajoutées dans `declarePasses` par `graph().pass(nom)->readFinal(…)`.
4. Les matériaux appellent `orosmoHalfPrepare` puis `orosmoHalfRead` (`half_lighting.glsl`) : filtre bilinéaire des quatre voisins, gardés
   s'ils ont la même orientation et la profondeur que le plan du pixel aurait à leur place. Sous trois quarts du filtre (bord d'objet, angle entre
   deux murs, transparent, dessin hors de la pré-passe) : calcul entier. Les ombres le refont aussi quand les voisins diffèrent de plus
   de moitié (bord net). Les ombres de contact restent calculées par pixel.
5. `SceneRenderer::setHalfLightingEdges(HalfLightingEdges::kFast)` (G1315) retire ce calcul entier des programmes : plus court, donc plus
   rapide ; un pixel sans voisin valable prend le plus ressemblant. Les objets hors de la pré-passe le gardent (`OROSMO_OUTSIDE_PREPASS`), et
   les lumières de surface aussi (étape 6).
6. `SceneRenderer::setHalfAreaLights(true)` (G1380, G1470, éteint par défaut) ajoute la tuile des **lumières locales sans ombre** (« area.half »,
   `area_half.comp`, `half_lights.glsl`), sans plugin : lumières de surface, ponctuelles et projecteurs. Elle est demandée quand il y en a assez
   pour qu'elle rapporte (`setHalfAreaMinimum`, G1422) : 10 lumières de surface ou 32 ponctuelles, 3 ou 6 si une autre demi-résolution est déjà
   là, les deux sortes s'additionnant ; puis tant que leur nombre ne descend pas d'un quart sous ce seuil. `mesh.frag` la lit
   (`area_upsample.glsl`) et refait le calcul entier aux bords d'objets, là où elle change de plus de 6 % entre voisins (pied d'une lampe posée sur
   une surface), et là où la tuile dit qu'elle change trop vite pour être agrandie (alpha nul : lumière très proche, reflet étroit). Les
   lumières ombrées et `mesh_pbr.frag` (lobe selon la rugosité du pixel) gardent le calcul entier. En forward+, la tuile ne parcourt que les
   lumières du cluster de chaque pixel (G1423), et les seuils doublent.
7. À partir de 32 lumières de surface (`HalfAreaMinimum::edges`, G1471), ces pixels sont calculés par une passe à part, « area.edges »
   (`area_edges.comp`), dans une seconde rangée de tuiles (`kHalfEdgeTiles`) : une fois par pixel et regroupés, au lieu de l'être par chaque
   petit triangle qui les touche. Pas en forward+ (`HalfAreaMinimum::edgesClustered`). Les seuils d'acceptation sont dans `half_match.glsl`, communs aux deux.
8. Un pixel auxiliaire (hors du triangle, là pour les dérivées) ne refait jamais le calcul entier (`orosmoHalfHelper`, G1471).

Une texture RGBA16F à la liaison 13 du groupe 0 (`kHalfLightingBinding`), en tuiles côte à côte (repère, éclairage global, ombres, lumières
locales). Tests : `half_lighting_tests.cpp`, cas « G1312 » et « G1380 » de `gi_tests.cpp`, « G1400 » et « G1380 » de `simple_light_tests.cpp`.
Limite : G1313.
