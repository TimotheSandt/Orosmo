---
title: Renderer, graphe de passes et plugins
description: Les objets du renderer et ce qu'ils possèdent, l'image de SceneRenderer, les règles de dépendance du graphe de passes, les plugins et leur ordre, les données par image (FrameRing, BatchArena).
sidebar:
  order: 3
---

`orosmo::renderer` (couche 3) se construit sur le RHI : ressources RAII, scène, graphe de passes et plugins. Il dépend de
`rhi`, `platform` et `core` seulement. Sources : [`src/renderer/README.md`](https://github.com/TimotheSandt/Orosmo/blob/dev/src/renderer/README.md),
`docs/03` §10 et §11.

## Les objets et ce qu'ils possèdent

| Objet | Rôle | Possession |
| --- | --- | --- |
| `GpuBuffer`, `Texture`, `RenderTarget` | tampon, texture 2D + échantillonneur, cibles couleur (MRT) + profondeur | RAII ; le périphérique doit leur survivre |
| `ShaderLibrary` | programmes GLSL 450, cache SPIR-V, rechargement à chaud (`pollHotReload`) | objet explicite, pas de singleton ; rend des `std::shared_ptr<ShaderProgram>` |
| `PipelineCache` | un pipeline par (programme, état fixe), reconstruit quand le programme change | objet explicite |
| `Mesh` | sommets, index, transformation, textures du groupe 1, constantes | RAII ; textures et groupe 1 non possédés |
| `LightManager` | lumières et leur tampon de stockage | valeur (`Result<LightManager>`) ; passé par pointeur à `setLights` |
| `SceneRenderer` | cible de scène, groupe 0, dessins, graphe de l'image, plugins | `std::unique_ptr` ; possède ses plugins |
| `RenderFeature` | plugin qui ajoute des passes | possédé par le `SceneRenderer` après `addFeature` |

Aucun de ces objets ne se « lie » à un état global : tout passe par des handles RHI, des groupes de liaison et des passes
explicites. L'ordre de destruction et les durées de vie sont détaillés dans
[RHI, durées de vie](/interne/rhi/#durées-de-vie-et-ordre-de-destruction).

## L'image de SceneRenderer

```cpp
auto encoder = device.createCommandEncoder();
(void)renderer.beginFrame(*encoder);             // l'encodeur doit vivre jusqu'à endFrame
(void)renderer.setCamera(camera);
(void)renderer.drawMesh(cube, camera);            // enregistre seulement
(void)renderer.endFrame({texture, format, size}); // construit et exécute le graphe de l'image
(void)device.submit(std::move(encoder));
```

Noms et types comme dans les [conventions des exemples](/demarrer/premiere-application/#conventions-des-exemples) : `device`, `renderer` et `cube` sont des références, comme dans ce tableau. Les `(void)` raccourcissent ; une vraie boucle teste chaque `Result`.

`drawMesh` enregistre le dessin : pipeline, constantes et transformation sont résolus à l'appel, mais le dessin est joué à
`endFrame`. Les tampons du maillage doivent donc rester valides jusque-là. Chaque dessin copie sa transformation dans sa
propre tranche de l'image (`recordModelSlice`, bloc de 208 octets, groupe 2 avec décalage dynamique) : un maillage dessiné
plusieurs fois dans l'image garde chaque pose.

`endFrame` déclare, dans cet ordre :

1. `depth-prepass`, seulement avec `setDepthPrepass(true)` ;
2. `scene` : couleur, vecteurs de mouvement, profondeur ; joue les dessins enregistrés ;
3. `upscale` (mode actif ou copie 1:1), `frame-generation`, `history` ;
4. les passes des plugins, dans l'ordre d'enregistrement par `addFeature` ;
5. `post.<nom>`, un par `IPostProcessPass`.

`upscale`, `frame-generation` et `history` lisent la scène avec `readFinal` : bien que déclarées avant les plugins, elles
s'exécutent après tout plugin qui réécrit la couleur de scène. Le cycle de vie : `beginFrame` (enregistrement), `endFrame`
(exécution ; un `beginFrame` y est refusé), puis nettoyage, que l'image réussisse ou non : dessins vidés,
`RenderFeature::frameEnded` de chaque plugin. Chaque passe est mesurée par le `Profiler` sous `RenderGraph/<passe>`.

Ces déclarations ne sont faites que lorsque le graphe doit être reconstruit. Le renderer garde le graphe compilé d'une image à
l'autre tant que sa clé ne change pas : plugins et post-traitements, modes de mise à l'échelle et de génération, formats et
tailles, AOV, profondeur, options d'effacement, état de l'historique et `RenderFeature::passSignature()` de chaque plugin. Les
ressources importées reçoivent alors les ressources GPU de l'image (`RenderGraph::setImportedTexture`). Un plugin sans
signature, une image en échec ou `setRenderGraphCaching(false)` font reconstruire le graphe ; `graphBuildCount()` compte les
reconstructions.

## Le graphe de passes

`RenderGraph` connaît des ressources nommées (textures et tampons, importés ou transitoires) et des passes `kRaster` (le
graphe ouvre la passe de rendu sur les attachements déclarés) ou `kGeneric` (la passe enregistre ce qu'elle veut : ses
propres passes, du calcul, des copies). Il déduit l'ordre des accès déclarés, écarte les passes inutiles, refuse les cycles
et réutilise les transitoires.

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
    .writeColor(bright);         // sortie : attachement
graph.addPass("bloom.apply", PassType::kGeneric, applyFn).read(bright).write(scene);   // réécrit la scène
```

Dans une passe, `ctx.texture(h)` et `ctx.buffer(h)` donnent la ressource GPU, `ctx.desc(h)` sa description, et
`graph.findTexture(nom)` retrouve une ressource déclarée par une autre passe.

### Règles de dépendance

Elles s'appliquent ressource par ressource ; l'ordre de déclaration ne compte qu'entre les accès à une même ressource.

- Les écrivains d'une ressource (`write`, `writeColor`, `writeDepth` ; une passe qui lit et écrit est un écrivain)
  s'exécutent dans leur ordre de déclaration. Un écrivain ne dépend du précédent (qui est alors gardé) que s'il consomme
  l'ancien contenu : attachement en `kLoad`, `write` générique, ou lecture dans la même passe. Un attachement en `kClear`
  ou `kDontCare` ne fait qu'ordonner : la passe écrasée est écartée si rien d'autre ne la lit.
- `read` voit la version laissée par le dernier écrivain déclaré avant la passe, et l'écrivain suivant attend cette
  lecture. Sans écrivain déclaré avant, la passe voit le contenu final.
- `readFinal` voit toujours le contenu final, après tous les écrivains de l'image, même déclarés plus tard.
- Une ressource importée sans écrivain est lue telle quelle (contenu d'avant l'image). Une ressource transitoire lue sans
  producteur par une passe gardée est refusée par `compile` (`kInvalidArgument`) : son contenu serait indéfini.

Sont gardées : les passes à effet de bord (`sideEffect`), celles qui écrivent une ressource importée, et tout ce dont elles
consomment les données. Un cycle est refusé avec le chemin des passes. À l'exécution, une passe en erreur arrête l'image :
l'erreur rendue est préfixée du nom de la passe.

Les usages d'une texture transitoire sont déduits des accès (attachement : `kRenderTarget`, lecture : `kSampled`) ; un
accès en stockage ou en copie se déclare dans `RgTextureDesc::usage`. Les transitoires non utilisées sont libérées après
`kTransientKeepFrames` images.

## Plugins de rendu

Le renderer ne connaît que l'interface `RenderFeature` : `name`, `supports(Capabilities)`, `prepare(FrameData)`,
`declarePasses(RenderGraphBuilder &)`, `frameEnded()`, et des options (`requiredAovs`, `wantsJitter`,
`postProcessesScene`). `RenderGraphBuilder` donne le graphe et les ressources connues (`sceneColor`, `sceneDepth`,
`motionVectors`, `output`, tailles), `addSceneInput` (une passe que la scène lit s'exécute avant elle et n'est jamais
écartée) et `addFrameBinding` (liaisons 3 à 7 du groupe 0).

| Plugin | Rôle |
| --- | --- |
| `ForwardPlusLighting` | éclairage forward+ en clusters (grille 16 × 9 × 24 par défaut, calcul), avec pré-passe de profondeur ; un projecteur n'entre que dans les clusters que son cône peut toucher (`spotLightTouchesBox`, test conservatif) |
| `ShadowFeature` | ombres en cascade (PCF), atlas, budget, cache, projecteurs, lumières ponctuelles (six vues dans l'atlas), pénombre variable (PCSS, `softShadows` : moyenne des bloqueurs lue dans l'atlas, lié deux fois au groupe 1 des matériaux, liaison 6 avec comparaison et liaison 8 sans, M10 L4b), ombres dédiées par objet sous chaque lumière ombrée (M10 L8), ombres des transparents ; M10 bis L11 : cache des cascades qui suit la caméra par recopie décalée (`cascadeCacheTexels`), fondu entre cascades (`cascadeBlend`), ombres de contact (`contactShadows` : profondeur de l'image précédente recopiée par la passe `shadow.contact.depth`, liaison 15 du groupe 0, définition `OROSMO_CONTACT_SHADOWS`) |
| `IblFeature` | éclairage par l'environnement et sondes |
| `TonemapFeature`, `BloomFeature`, `AutoExposureFeature`, `ColorGradingFeature`, `VignetteFeature` | HDR et post-traitements |
| `FxaaFeature`, `SmaaFeature`, `TaaFeature` | anticrénelage : FXAA, SMAA 1x complet (diagonales, coins arrondis, seuil prédiqué par la profondeur ; aires calculées dans le shader, sans les tables de la référence), TAA (jitter de Halton) |
| `GpuDrivenFeature` | rendu piloté par le GPU : scène GPU persistante, culling en calcul, occlusion Hi-Z, multi-draw indirect |
| `TransparentFeature` | transparents triés, 8 modes de fusion (`BlendMode`) ; OIT pondéré en option (`SceneRenderer::setTransparencyMode`, `oit.hpp`, M10 bis L5) : accumulation RGBA16F + révélation R16F, composition plein écran (`oit_resolve.frag`), repli en deux passes sans `Capabilities::independentBlend` |
| `Layer2DFeature`, `ViewsFeature` | 2D du monde (superposition ou texture), plusieurs vues |

### Enregistrement et ordre

`SceneRenderer::addFeature(std::unique_ptr<RenderFeature>)` rend un `Result<RenderFeature *>` : le pointeur n'est pas
possédé, le renderer garde le plugin. Pour appeler les fonctions propres au plugin, on convertit le pointeur :

```cpp
auto shadows = rd::ShadowFeature::create(device, shaders, pipelines, shaderDir);
if (!shadows) return std::unexpected(shadows.error());
auto added = renderer.addFeature(std::move(*shadows));      // kUnsupported si supports() est faux, kAlreadyExists si le nom est pris
if (!added) return std::unexpected(added.error());
auto *shadowFeature = static_cast<rd::ShadowFeature *>(*added);   // valide tant que le plugin est enregistré
```

Source : [`apps/demo/src/Game/Game.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/apps/demo/src/Game/Game.cpp).

L'ordre des passes des plugins est l'ordre des appels à `addFeature`, pas un ordre déclaré par le plugin. Ordre conseillé,
celui de `docs/03` §11 : ombres et éclairage, transparents et 2D du monde, post-traitements et anticrénelage, puis ce qui
écrit la sortie (interface, présentation). Un plugin qui doit passer après d'autres ajoutés plus tard est retiré
(`removeFeature(nom)`) puis réenregistré ; la démo le fait pour ses passes d'interface.

Un plugin qui écrit `resources().sceneColor` s'exécute avant la mise à l'échelle ; un plugin qui écrit
`resources().output` s'exécute après (interface, superpositions). C'est ainsi que la démo branche l'interface
(`CanvasRenderer`) et la présentation (passes `ui` et `present`).

## Données par image

`FrameData` (std140, 640 octets) est défini une seule fois pour le C++ et le GLSL (`shaders/rhi/frame_data.glsl`), avec des
`static_assert` sur la taille et les décalages : matrices (et inverses, et celles de l'image précédente), origine de la
caméra pour le rendu relatif (scindée en deux `float`), jitter, viewport, temps, soleil, exposition. Il est au groupe 0,
liaison 2.

### FrameRing

Les données réécrites à chaque image (`FrameData`, caméra, tranches de modèle, lignes de debug) partent en une seule
écriture, à `endFrame`, dans un `FrameRing` : un tampon `rhi::MemoryKind::kUpload` par image en vol
(autant que le périphérique : `rhi::Device::framesInFlight()`, 2 par défaut, de 1 à 3 par `DeviceDesc::framesInFlight`).
L'image `n` écrit la zone `n % framesInFlight` ; cette zone a été lue par l'image `n - framesInFlight`, que le RHI a déjà
attendue dans `beginFrame` / `present`. Aucune écriture ne vise donc une plage que le GPU lit encore.
`SceneRendererConfig::framesInFlight` peut rendre l'anneau plus profond, jamais moins que le périphérique.

`FrameRing::reserve` rend `true` quand le tampon de la zone a été recréé : les groupes de liaison qui le visent sont à
refaire. L'ancien tampon est détruit par destruction différée.

### BatchArena

Sur Vulkan, `updateBuffer` est un transfert soumis avant les commandes de l'encodeur : deux écritures au même endroit avant
`submit` donneraient à tous les dessins les données de la dernière. `BatchArena` donne donc à chaque envoi sa propre plage
(alignée sur 256 octets) tant que l'encodeur est le même, avec une zone par image en vol. Un nouvel encodeur
(`CommandEncoder::id()`) passe à la zone suivante ; un encodeur dont la zone a été reprise reçoit `kBusy`. Au plus
`framesInFlight` encodeurs distincts peuvent s'en servir entre deux fins d'image. Le dessin 2D (`Renderer2D`,
`CanvasRenderer`) s'en sert.

## Instancing, culling, LOD, 2D

`InstanceRenderer` et `ObjectSet` dessinent par instances (10 000 instances en 2 draw calls dans la démo), avec culling CPU
par frustum et BVH et choix du LOD avec fondu tramé. `GpuDrivenFeature` produit le même ensemble visible et la même image
sur le GPU (vérifié par les tests sur OpenGL et Vulkan). Depuis M10 bis L10, une instance écrit aussi les AOV (mouvement par sa
matrice de l'image précédente, `TransformTrack`), reçoit les définitions de la scène (GI, forward+) par `SceneDrawInfo::defines`
et suit les vues de debug : `InstanceRenderer::resolveProgram` choisit le programme de chaque lot, le vertex shader lit
l'historique dans un tampon de stockage du groupe 2 (indice dans `normal[2].w` de `GpuInstance`) et le culling GPU tient cet
historique par emplacement (`gpu_cull.comp`, liaison 7). En 2D : `Renderer2D` (lots de sprites, formes, lignes),
`Camera2D`, `CanvasRenderer` (listes de dessin de l'interface).

## Réflexions écran

`SsrFeature` (`post.ssr`, M10 L3) est un effet de post-traitement comme le bloom : il demande les AOV normales, matériau,
profondeur linéaire et albédo (`requiredAovs`, tant qu'il est enregistré), lie le groupe 0 de l'image (FrameData, et l'IBL si un
plugin déclaré avant lui l'y a mis : `RenderGraphBuilder::hasFrameBinding`) et déclare trois passes : `post.ssr.hiz` (pyramide de
la profondeur la plus proche, en compute, seulement en Hi-Z), `post.ssr.trace` (plein écran : rayon réfléchi, marche Hi-Z ou
linéaire, composition dans `post.ssr.out`) et `post.ssr.copy` (retour dans la scène). Les marches ont une référence CPU
(`ssrTraceLinear`, `ssrTraceHiZ`) testée sans GPU. Les maillages sans matériau PBR donnent leur rugosité et leur métal par
`Mesh::setSurface` (bits libres du bloc du modèle, lus par `mesh.frag` pour l'AOV matériau).

## Transparence indépendante de l'ordre

`TransparentFeature` lit `SceneRenderer::transparencyMode()` au premier `submit` de l'image (M10 bis L5, REN-40). En
`TransparencyMode::kSorted` (défaut), rien ne change : une passe `transparents`, mêmes pipelines, même signature de passes. En
`kWeightedBlended`, les objets `kBlend`, `kPremultiplied` et `kTransmission` prennent un pipeline d'accumulation (`mesh.frag` compilé
avec `OROSMO_TRANSPARENT` et `OROSMO_OIT` : 1 deux sorties, 2 accumulation seule, 3 révélation seule) et l'image déclare
`transparents` (objets qui écrivent la profondeur, s'il y en a), `transparents.oit.accumulate` (transitoires
`transparents.oit.accumulation` en RGBA16F, mélange ONE/ONE, et `transparents.oit.revealage` en R16F, mélange
ZERO/ONE_MINUS_SRC_COLOR ; profondeur testée, pas écrite), `transparents.oit.revealage` (repli), `transparents.oit.resolve`
(`blit.vert` + `oit_resolve.frag` : moyenne pondérée posée avec l'opacité 1 − révélation, pixels sans transparent rejetés) et
`transparents.additive`. Le poids est l'équation (7) de McGuire et Bavoil (2013), écrit deux fois : `oitWeight` (`oit.cpp`) et
`shaders/rhi/oit.glsl`, comparés par `tests/renderer/oit_tests.cpp`. Une organisation en une passe demande
`Capabilities::independentBlend` (deux cibles au mélange différent) ; sinon `oitPassesFor` choisit deux passes d'une cible
chacune (même image, géométrie dessinée deux fois). `TransparentFeature::setOitPasses(OitPasses::kTwoPasses)` force ce repli.

## Vernis, tissu et parallaxe du matériau PBR

M10 bis L8 (REN-12b) étend `PbrMaterial` sans nouveau plugin ni passe : trois variantes de `mesh_pbr.frag` par defines
(`OROSMO_PBR_CLEARCOAT`, `OROSMO_PBR_SHEEN`, `OROSMO_PBR_PARALLAX` et leurs cartes), bits `kPbrClearcoat` à
`kPbrSheenRoughnessPacked` (10 à 19). Sans ces bits, le texte du shader après préprocesseur est celui d'avant : le programme et les
octets de l'image ne changent pas (cas « no regression », démo comparée à l'octet). Groupe 1 : cartes de base 0 à 4, bloc 5
(128 octets : `clearcoat`, `sheen`, `parallax` en trois `vec4`), ombres 6 à 8, extensions 9 à 14 (`pbrMapBinding`), 15 libre.

Dans le fragment, `parallaxUv` décale d'abord les UV (toutes les cartes sont lues aux UV décalées ; dérivées prises avant toute
branche, `textureGrad` dans la boucle). Chaque lumière passe par `layerLight` (lobes de vernis et de tissu en plus du lobe de base),
les lumières diffuses (ambiante, GI, lightmap, irradiance IBL) par `layerDiffuse` (tissu × albédo). Composition finale :
`(base × (1 − max(sheenColor) × E) + tissu + émission) × (1 − vernis × F) + vernis direct + vernis d'environnement` ;
`coatEnvironment` lit l'IBL (cube préfiltré + table BRDF, mêlé aux sondes de GI) ou la GI seule. Fonctions dans la boîte à outils :
`pbr.glsl` (`brdfClearcoat`, `brdfSheen`, `sheenAlbedo`) et `parallax.glsl` (`parallaxOcclusionUv`), comparées à des références CPU
par `tests/renderer/materials_advanced_tests.cpp`.

Budget : `pbrSampledTextureCount` compte les textures du fragment ; `PbrShaderCache::program` applique `fitPbrTextureLimit` avec
`rhi::Capabilities::maxSampledTexturesPerStage` (OpenGL : `GL_MAX_TEXTURE_IMAGE_UNITS` ; Vulkan : le plus petit de
`maxPerStageDescriptorSampledImages` et `maxPerStageDescriptorSamplers`) : la normale du vernis, puis la parallaxe sont retirées,
un avertissement par cache. La clé du cache reste la variante demandée.

## Transmission et volume (verre)

M10 bis L9 (REN-12c) : `KHR_materials_transmission`, `volume` et `ior` par réfraction en espace écran. Le matériau ajoute la variante
`OROSMO_PBR_TRANSMISSION` (bits 20 à 22 : `kPbrTransmission`, `kPbrTransmissionMap`, `kPbrThicknessMap`), un bloc de 160 octets
(deux `vec4`) et la carte de la liaison 15 du groupe 1 (transmission en R, épaisseur en G). `PbrMaterial::blend()` vaut
`kTransmission`, dont l'état de pipeline a `readsSceneColor`.

`SceneRenderer::record` marque ces dessins (`SceneDraw::transmission`, distance² à la caméra). La passe `scene` les saute ; s'il y en
a dans l'image (`GraphKey::transmission`), `declareGraph` ajoute après `scene` : `transmission.copy` (générique : `FullscreenBlit::copy`
de `scene.color` dans la texture importée `scene.transmission`, même format, chaîne de mips complète, puis `generateMips`) et
`transmission` (raster : couleur, AOV et profondeur en `Load`, dessins triés de l'arrière vers l'avant). La copie est liée au groupe 0,
liaison 12 (`kTransmissionColorBinding`), par `featureFrameBindings_`, comme une entrée de plugin. Sans verre : ni texture, ni
passe, ni liaison (même signature de graphe).

Dans `mesh_pbr.frag`, un seul appel à `transmittedLight` (fonctions de `shaders/include/orosmo/transmission.glsl`) après la boucle
des lumières : rayon réfracté × épaisseur × échelle du modèle (sortie plate de `mesh_pbr.vert`), projection du point de sortie,
lecture de la copie au mip `log2(largeur) × rugosité × clamp(2·ior − 2, 0, 1)`, Beer-Lambert, pondération `t (1 − M)(1 − envBrdf)`.
Références CPU : `transmission.hpp` / `transmission.cpp`, comparées au GLSL par `tests/renderer/transmission_tests.cpp`.

OIT des matériaux PBR (G1101) : en `kWeightedBlended`, `drawMeshWith` confie un maillage PBR `kBlend` / `kPremultiplied` à la
première `TransparentFeature` (`dynamic_cast` sur les plugins) ; `TransparentFeature::submit` prend alors le programme PBR de la
variante `OROSMO_OIT` (`SceneRenderer::pbrProgram`) et la taille de constantes poussées du pipeline.

## Profondeur de champ et flou de mouvement

`DepthOfFieldFeature` (`post.dof`) et `MotionBlurFeature` (`post.motion-blur`), M10 bis L2 (REN-20a), sont deux `PostEffect`
enregistrés par `addCameraEffects` entre le TAA et `addPostEffects`, éteints par défaut. Ils lisent la **profondeur de la scène**
(D32F reverse-Z, linéarisée avec `FrameData::proj` dans `camera_effects_common.glsl`) plutôt que l'AOV de profondeur linéaire :
elle couvre tout ce qui écrit la profondeur de la scène. `addCameraEffects` rend donc la profondeur échantillonnable
(`SceneRenderer::setDepthAsTextureEnabled(true)`).

- **Profondeur de champ** : `post.dof.setup` (demi-résolution : couleur et cercle de confusion signé du plus proche des 2×2),
  `post.dof.tiles` et `post.dof.dilate` (cercle proche maximal par tuile de 16 pixels, étendu aux voisines), `post.dof.gather`
  (deux sorties : champ proche des échantillons nettement devant le pixel, en scatter-as-gather avec couverture ; champ du
  pixel, un fond plus loin borné), `post.dof.composite` (agrandissement bilatéral selon le cercle de confusion) et `post.dof.copy`. Le cercle de confusion vient d'une lentille mince ; `depthOfFieldCoc` est le seul endroit qui transforme les
  réglages physiques en paramètres de shader, ce qui laisse la place à un modèle simplifié.
- **Flou de mouvement** : `post.motion-blur.tiles-x` et `post.motion-blur.tiles` (TileMax séparable sur l'AOV `motion`),
  `post.motion-blur.neighbor` (NeighborMax 3×3), `post.motion-blur.reconstruct` (échantillons le long du vecteur du voisinage,
  parts tout ou rien selon la profondeur douce et les vitesses) et `post.motion-blur.copy`. Un voisinage immobile garde la couleur
  exacte du pixel.

Les références CPU (`thinLensCocDiameter`, `dofCocRadius`, `motionBlurVector`, `motionBlurTileMax`, `motionBlurNeighborMax`) sont
testées sans GPU ; `tests/renderer/camera_effects_tests.cpp` vérifie aussi sur OpenGL et Vulkan la netteté du plan au point, le
débordement du premier plan, l'image inchangée effets éteints ou scène immobile et la longueur de la traînée.

## Résolution dynamique

`DynamicResolution` (M10 bis L4, REN-20b) n'est pas un plugin : il reste hors du graphe et passe par `setRenderScale`, que
`beginFrame` lit pour dimensionner la cible de scène (sortie × échelle). Le reste existait : la passe `upscale` lit la scène à la
taille de rendu et écrit la sortie par le mode actif (`BilinearBlitUpscaleMode` par défaut, FSR1 ou TAAU) ; à l'échelle 1, la
mise à l'échelle est coupée et la passe fait une copie 1:1, d'où une image identique à l'octet, sauf pour un mode qui
tourne aussi à l'échelle native (`runsAtNativeScale()`, le TAAU : il continue d'accumuler son historique).

- **Filtre** : un niveau entier sur une grille (0 = `maxScale`, pas `scaleStep`, dernier = `minScale`), une moyenne glissante,
  une bande d'hystérésis [budget × (1 − `headroom`), budget], un niveau visé d'après un coût en échelle², des pas bornés
  (`maxStepsDown`, `maxStepsUp`) et un refroidissement. Aucune horloge ni hasard : testé sans GPU avec des temps simulés.
- **Mesure** : un anneau de `GpuTimer` (framesInFlight + 1) écrit deux horodatages autour de l'image, lus sans bloquer quelques
  images plus tard ; chaque mesure garde le niveau de son image et est écartée si le niveau a changé depuis.
- **Cibles** : refaites seulement au changement d'échelle (`RenderTarget::reconfigure`, graphe reconstruit car `renderSize` est
  dans sa clé, transitoires de la nouvelle taille ; la réserve garde les anciennes quelques images). Un viewport réduit dans une
  cible à `maxScale` éviterait ces allocations, mais chaque passe qui lit la scène devrait borner ses coordonnées (A140, G1051).

### FSR1

`Fsr1UpscaleMode` (`fsr1.hpp`, M10 bis L4b) est un `IUpscaleMode` simple, nommé « fsr1 » : la passe `upscale` lui donne la cible
de scène et la destination, il enregistre lui-même deux passes de rendu dans l'encodeur. EASU (`post/fsr1_easu.frag`) écrit une
texture intermédiaire à la taille de sortie, gardée par le mode et refaite seulement si la taille ou le format de sortie change ;
RCAS (`post/fsr1_rcas.frag`) écrit la destination. Les shaders sont le port GLSL 450 de la version 32 bits de `ffx_fsr1.h` et
des fonctions de `ffx_a.h` qu'elle appelle (`post/fsr1_common.glsl`), avec l'en-tête MIT d'AMD ; le C++ ne fait que calculer les
constantes (`fsr1EasuConstants`, formules de `FsrEasuCon`, recalculées quand une taille change ; `fsr1RcasSharpness`) et les
passer en push constants. Écarts du port (fragments au lieu du compute, position du pixel tirée de `uv`, lectures de RCAS bornées,
dénominateurs des limiteurs écartés de 0) : en tête des shaders. La passe `upscale` lit la scène avec `readFinal`, donc après
tonemapping et anticrénelage : l'ordre recommandé par AMD sans rien changer au graphe.

### TAAU

`TaauUpscaleMode` (`taau.hpp`, M10 bis L13) est un `IAdvancedUpscaleMode` nommé « taau » : la passe `upscale` lui donne la
couleur, la profondeur (si elle est échantillonnable), les vecteurs de mouvement et le jitter de l'image. Il garde son historique
(couleur RGBA16F et information RGBA16F : poids accumulé, mouvement), en double tampon **à la taille de sortie**, et enregistre
deux passes : `post/taau_resolve.frag` (une invocation par pixel de sortie, deux cibles) puis RCAS (`post/fsr1_rcas.frag`,
réutilisé) ou une copie vers la destination. La résolution prend les 3 × 3 pixels de rendu autour du pixel de sortie ; chaque
échantillon, au centre de son pixel décalé du jitter (`taauSampleOffset`), pèse exp(−2,29 d²) avec d en pixels de sortie
(`taauSampleWeight`) ; l'historique est reprojeté par le mouvement du pixel le plus proche de la caméra, lu en Catmull-Rom,
écarté si le mouvement diffère du sien, puis écrêté dans la boîte de variance YCoCg du voisinage ; le résultat est la moyenne
pondérée (poids d'historique borné). Trois ajouts à l'interface des modes (A147) : `IUpscaleMode::runsAtNativeScale` (le mode
tourne aussi à l'échelle 1), `IUpscaleMode::jitterSequenceLength(scale)` (ceil(`baseJitterPhases` / s²) phases, bornées par `maxJitterPhases` ; défauts 8 et 64, donc 64 à l'échelle 0,25 ; lue par `beginFrame`) et, pour un
mode qui garde son historique, `UpscaleInput::resetHistory` réduit à la demande `resetTemporalHistory` ou à une image précédente où le mode n'a pas tourné.

## Éclairage global par sondes

`GiFeature` (`gi`, M10 L6) est un plugin du graphe. Il demande au renderer de garder les dessins opaques de l'image
(`RenderFeature::wantsSceneGeometry`, `FrameResources::geometry` : maillage, programme, matériau, décalage du modèle) et les rejoue
dans ses propres vues : `gi.capture` (six faces basse résolution par sonde du budget, ciel puis géométrie avec
`gi_capture.vert/frag`, éclairage direct, ombres, grille précédente, émission), `gi.project` (compute : un groupe de travail par
sonde et par tâche, harmoniques sphériques d'ordre 2 et moments de distance octaédriques mélangés avec l'hystérésis),
`gi.reflection.capture` et `gi.reflection.filter` (carte octaédrique par sonde de reflet, un niveau par rugosité). Les données
sont des entrées de scène (`addSceneInput`) liées au groupe 0 (liaisons 8 à 10, d'où les 16 liaisons par groupe du RHI depuis
L6) ; les programmes de maillage les lisent avec `giDefines()` (`shaders/rhi/gi.glsl`). Les captures ne lisent pas la grille
qu'elles écrivent dans le graphe (lecture sans écrivain = contenu final, ce qui ferait un cycle) : la grille de l'image d'avant
est lue telle quelle. La référence CPU (`probe_volume.hpp` : placement, projection, hystérésis, interpolation, visibilité,
sérialisation) est testée sans GPU.

M10 L6b : les sondes du lot sont choisies par `ProbeScheduler` (`probe_scheduler.hpp`, sans GPU). Quand un plugin demande la
géométrie, le renderer résume chaque image dans une `SceneSignature` (un hachage par dessin capté avec ce que lisent les captures
seulement : transformation en repère monde pour qu'une caméra qui bouge ne compte pas, même en rendu relatif à la caméra, matériau,
mot `info` du bloc du modèle avec la lueur, pas les push constants du dessin ; un par lumière, et les compteurs
`RenderFeature::lightingRevision` de l'IBL et des ombres, qui n'avancent que si un réglage change vraiment : `setIntensity`,
`setProbes`, `setSettings`, `setLightParams` comparent avant et après, exactement ; `setEnvironment` compte toujours) et la donne
à `RenderFeature::observeScene` avant `prepare`. Un appelant qui réapplique les mêmes réglages à chaque image laisse donc les sondes endormies, et la caméra qui bouge aussi (testé).
En `kOnChange`, un résumé différent ouvre une phase ; elle se
ferme quand chaque sonde a eu ses `convergencePasses` captures, et les passes `gi.*` disparaissent du graphe (la signature de passes
compte la taille du lot, toujours pleine pendant une phase pour ne pas reconstruire le graphe). Choix du lot : d'abord les échéances
(EDF : le nombre minimal de sondes qui garde tenables toutes les échéances de `maxProbeAge`), puis le score (âge + 1) / (1 +
distance en cellules)², distance doublée derrière la caméra ; égalités départagées par l'indice. `GiBake` impose `kContinuous` et
l'ordre tour à tour.

M10 bis L12 : **plusieurs grilles** (8 volumes manuels, 4 cascades autour de la caméra). Toutes sont mises bout à bout dans le
tampon de la liaison 8 et l'atlas de la liaison 9 (le groupe 0 est plein) ; l'en-tête du tampon décrit chaque grille
(`GpuGiVolume` : origine, cellule, décalages, tailles, premier indice, décalage torique), dans l'ordre de lecture
(`readOrder` : la plus petite cellule d'abord, puis l'ordre d'ajout). `giIrradiance` boucle sur les grilles autour d'un seul
appel à `giVolumeIrradiance` (une copie de la fonction, G1155) et s'arrête au premier poids plein ; la première grille qui
contribue est prise telle quelle, ce qui garde l'image d'une grille unique identique à l'octet. Les cascades (`GiCascadeGrid`,
`gi_cascade.hpp`) suivent la caméra en double précision ; leurs sondes sont rangées en tore (`(c + scroll) mod n`), si bien
qu'un décalage d'une cellule ne copie rien : les sondes entrées sont mises à zéro sur le GPU et passées à
`ProbeScheduler::relocate`. Un seul ordonnanceur pour toutes les grilles captées (`rebuild` garde l'âge et les passes des sondes
qui restent quand une grille arrive ou part ; distance en cellules de la grille de chaque sonde). Ajouter ou retirer une grille
refait les deux ressources, en relisant le contenu déjà capté (G1170).

## Éclairage précalculé

M10 L7 (REN-16) réutilise `GiFeature` sans nouveau plugin (`baked_lighting.hpp`). `GiBake` règle le plugin pour cuire
(hystérésis 0, `dynamicUpdates`, sondes de reflet coupées pendant la grille), compte les sondes capturées (`GiStats::probeUpdates`,
`reflectionUpdates`) jusqu'aux `bounces` passes, puis relit le GPU (`readVolumeData`, `readReflectionProbe`) et rend au plugin ses
réglages. L'état des lumières est dans `LightManager` (`BakedLightingState`) : `resolveShadowBehavior(mobilité, mode, état)` dit si
une lumière éclaire (`ShadowBehavior::lights`) ; une lumière qui n'éclaire pas est écrite vide (type 0) dans le tampon des
lumières, et `ShadowFeature` ne lui donne aucune vue (statut `kBaked`). Le direct des lumières `Baked` est ajouté sur le CPU
(`addDirectLight` : lobe en harmoniques sphériques, visibilité par les moments de chaque sonde). Le chargement
(`applyBakedLighting`) passe par `setVolumesData` (tous les volumes du fichier, M10 bis L12) et `setReflectionProbeData` ; sans compute, `GiFeature` se crée en lecture seule
(`dynamicUpdates = false` : pas de programme de capture, textures sans `kStorage`). Fichier « OGBL » : `docs/FORMATS.md`.

## UV2 des lightmaps

M10 L7c-1 (premier sous-lot des lightmaps, A138) fait aller l'UV2 (`TEXCOORD_1`) jusqu'au GPU dans un **second flux de sommets** :
`MeshData::lightmapUvs`, un tampon à part (`Mesh::lightmapUvBuffer`), liaison 2, emplacement 11. Il n'est pas dans
`Mesh::vertexBuffers()` : ombres, captures, instances et transparents rejouent le maillage comme avant. `SceneRenderer::record`
ajoute la disposition et lie le tampon seulement pour un programme qui lit l'UV2 (`readsLightmapUv`), aujourd'hui ceux de la vue
de debug `uv2` et, depuis L7c-6, les variantes `OROSMO_LIGHTMAP`. Les shaders `mesh.vert`, `mesh_textured.vert` et `mesh_pbr.vert`
passent l'UV2 au fragment shader sous `OROSMO_LIGHTMAP`. Les UV2 viennent de `assets::generateLightmapUvs` (xatlas, overlay port
vcpkg `tools/vcpkg-ports/xatlas`), du glTF, ou de `MeshBuilder::enableLightmapUvs` (charts analytiques rangées sur des étagères).

## Atlas et texel G-buffer des lightmaps

M10 L7c-2 (deuxième sous-lot, A138), code CPU sans GPU (`lightmap_atlas.hpp`, `src/renderer/lightmap/`). `buildLightmapAtlas` donne
à chaque instance statique un carré de ⌈`texelsPerUnit` × `lightmapScale` × √(aire monde / aire UV2)⌉ texels (ou sa `resolution`),
rangé par un packing **skyline** bottom-left (taille décroissante, tri stable, `padding` texels entre deux carrés, plusieurs pages de
même taille, au plus `maxAtlasSize`) ; sortie : page et `scaleOffset` (comme `unity_LightmapST`). `rasterizeLightmapGBuffer`
rastérise les triangles en espace UV2, de façon **conservative** (tout texel touché, même par un triangle plus petit qu'un texel) et
**sur-échantillonnée** (couverture) : chaque texel reçoit la position et la normale du point du triangle le plus proche de son
centre, l'objet, la couverture ; `points` est l'entrée du traceur (`LightmapTracer::bake`). Mêmes octets avec 1 ou N threads.
`lightmapTexelDensityImage` dessine la vue « texel density » d'une page (damier teinté par la densité, magenta pour un texel partagé
entre deux charts).

## Dilatation et débruitage des lightmaps

M10 L7c-5 (cinquième sous-lot, A138), code CPU sans GPU (`lightmap_denoise.hpp`, `src/renderer/lightmap/lightmap_denoise.cpp`).
Après le traceur, `lightmapTexels` range les sorties par point (`LightmapBakeTargets` : `radiance`, `validity`, `indirect`,
`indirectVariance`) dans les pages de l'atlas, puis `finishLightmap` débruite et dilate :

- **frontière** : le couple (objet, chart) de chaque texel (`LightmapGBuffer::objects` et `charts`) ; ni le filtre ni la dilatation
  ne lisent un autre couple, même collé dans la page : rien ne traverse une couture ;
- **débruitage** (`denoiseLightmap`, filtre maison, pas d'OIDN) : ondelettes à trous comme SVGF (Schied 2017), noyau B3-spline 5 × 5
  aux pas 1, 2, 4…, poids de normale, d'écart au plan du texel et de luminance (variance des chemins du texel). Seul l'**indirect**
  est filtré : le direct est exact hors de la pénombre, le filtrer flouterait les ombres nettes. Réglages `denoise`,
  `denoiseIterations` (Preview 3, Medium 2, High 1), `denoiseNormalPower`, `denoisePositionSigma`, `denoiseLuminanceSigma` ;
- **dilatation** (`dilateLightmap`, « dilation » d'Unity) : un texel invalide (`backfaceTolerance`) prend la moyenne de ses voisins
  sûrs de sa chart ; un texel vide (bord, `padding`) celle d'une seule chart voisine, pendant `padding` passes au plus.

Le débruitage passe avant la dilatation (les bords reçoivent des valeurs déjà débruitées). Mêmes octets avec 1 ou N threads ; ni
`exp` ni autre fonction de la libm (e^-x écrit en polynôme et carrés successifs), somme de contrôle figée.

## Tracé de rayons

M10 bis L7 (EXT-03, A139 Q10) : `RayTracingScene` (`ray_tracing_scene.hpp`) et `RayTracingBvh` (`ray_tracing_bvh.hpp`), pour les
plugins et addons qui tracent des rayons. Rien n'est créé sans eux (règle 2). Voie choisie une fois par
`chooseRayTracingMode(caps, fallback, allowHardware)` :

- **matérielle** (`rayQuery` et `accelerationStructure`, Vulkan avec `enableRayQuery`) : une BLAS par maillage (sommets et
  indices dans des tampons `kAccelerationStructureInput`), une TLAS recréée deux fois plus grande quand elle déborde,
  construite au `commit` ou mise à jour en place (`kUpdate`) si seules des transformations ont changé ;
- **logicielle** (repli `kSoftware`, `compute` et 4 emplacements de storage buffers) : BVH à deux niveaux. Niveau bas : la
  `TriangleBvh` des lightmaps (SAH binnée, déterministe) de chaque maillage, dans son repère ; niveau haut : `buildBoxBvh`
  (même construction, sur les boîtes monde des instances). Nœuds des deux niveaux dans un seul tableau (maillages, puis TLAS à
  `header.tlasRoot`), triangles dans l'ordre des feuilles, instances dans l'ordre des feuilles de la TLAS avec leurs matrices
  objet → monde et inverse (lignes 3 × 4). Le shader transforme le rayon dans le repère du maillage (même t) et partage le
  meilleur t entre les niveaux ;
- **aucune** : `kDisable` (effet retiré, `supported()` faux, avertissement) ou `kCustom` (repli du développeur).

`shaders/include/orosmo/ray_query.glsl` donne la même interface aux deux voies (`rtTraceClosest`, `rtTraceAny`, `rtHitTriangle`,
`rtHitNormal`, `rtHitPosition`), choisie par `OROSMO_RT_HARDWARE` ou `OROSMO_RT_SOFTWARE` (`shaderDefines()`). Liaisons :
+0 TLAS ou nœuds, +1 triangles (logiciel : ordre des feuilles ; matériel : ordre des primitives), +2 en-tête et instances, +3
(matériel) premier triangle de chaque géométrie. `RayTracingBvh::closestHit` / `anyHit` refont le parcours GLSL sur le CPU
(référence des tests). Même résultat dans les deux voies aux arrondis près ; mêmes octets de BVH pour les mêmes entrées
(somme figée). Guide : [Tracé de rayons dans un plugin](/guides/avance/trace-de-rayons/).

## Lightmaps sur GPU

M10 bis L14 (EXT-03 branché sur les lightmaps, A155) : `GpuLightmapTracer` (`lightmap_gpu_tracer.hpp`,
`src/renderer/lightmap_gpu_tracer.cpp`, `shaders/rhi/lightmap_trace.comp`) est un second `LightmapTracer`, à côté de
`CpuLightmapTracer` ; `bakeLightmaps` ne change pas. Le fichier source est hors de `src/renderer/lightmap/` : il mesure son temps,
ce que `tools/check_deterministic_math.py` interdit dans ce dossier.

- **Choix** : `LightmapSettings::lightmapper` (`kCpu` par défaut, `kGpu`, `kAuto`) ; `makeLightmapTracer` lit `Capabilities`
  (`compute`, `maxStorageBufferBindings` ≥ 7) et rend `LightmapTracerChoice` (traceur, `used`, `reason`) ; sans ce qu'il faut, le
  CPU, avec un avertissement (`kGpu`) ou une information (`kAuto`). `Application` refait sur le CPU une cuisson GPU qui échoue.
- **Données** : la scène est un seul tableau de mots (en-tête, ciel, lumières, matériaux + un matériau par défaut, textures,
  triangles de 64 octets avec matériau résolu et UV, texels) : 6 *storage buffers* en tout (4 d'EXT-03, scène, points ; plus les
  sorties), sans liaison ajoutée à un groupe plein. Les constantes de chaque lumière (polygone d'un disque, cônes, angle d'un
  soleil, fenêtre de portée) et les grilles de strates (m, 1/m) sont calculées par le CPU avec les fonctions du traceur CPU
  (`lightmap_lights.hpp`), pour que le GPU n'ait pas à les refaire autrement.
- **Shader** : un thread par point (`local_size_x = 64`). Machine à états : phases lumières, ciel, chemin, segment, suivant ;
  chaque tour de boucle prépare au plus un rayon, tracé par **le** seul appel à `rtTraceAny` ou à `rtTraceClosest` (le pilote
  copierait la fonction de parcours à chaque appel : règle de G1155). Boucles bornées qui sortent par `break`, sans
  `continue` (lavapipe de Mesa 25.2, G1176). La boucle principale s'arrête au plus tard après `maxSteps` tours (constante
  poussée) : le nombre exact de tours au pire pour un point (`lightmapGpuStepBound` : lumières × (échantillons + 2) + 1 pour
  le direct, échantillons du ciel + 2, et par chemin 1 + (rebonds + 1) + rebonds × (3 × lumières + 2)), plus 64. Un point qui
  l'atteint (scène corrompue, NaN, erreur du shader) sort à 0 et invalide au lieu de faire tourner le GPU jusqu'au délai de
  garde du pilote (*TDR*) ; le CPU le compte (`stepLimitPoints`) et l'écrit au journal. Bornes des rayons : celles du CPU (0 < t < tMax) dans l'intervalle fermé de
  `ray_query.glsl` (plus petit flottant normal, flottant juste sous tMax) ; en voie matérielle, 1e-5 × la taille de l'origine,
  le test de triangle du pilote n'étant pas celui du CPU (sans cela, les texels au pied d'un mur posé sur le sol devenaient
  invalides).
- **Lots** : au plus `raysPerDispatch` rayons par envoi (rayons d'un point estimés d'après les réglages) ; constantes poussées de
  68 octets (premier point, nombre, réglages, graine, strates, borne de la boucle) ; sorties `vec4` (radiance et validité,
  indirect et variance ; variance -1 pour un point arrêté par la borne).
- **Écart au CPU** : 8,5e-7 relatif au plus par point sur les scènes de référence (Intel Arc ; llvmpipe et lavapipe de Mesa 25.2.8 ;
  OpenGL, Vulkan logiciel et matériel). Seuils des tests : 1e-4 pour 99 % des points.

## Lightmaps : cuisson, fichier et rendu

M10 L7c-6 (sixième sous-lot, A138) relie les morceaux, dans le renderer seulement (`lightmap.hpp`, `lightmap_feature.hpp`,
`baked_lighting.hpp`, `shaders/rhi/lightmap.glsl`) ; l'API simple et `orosmo bake` suivent en L7c-7.

- **Cuisson** : `bakeLightmaps` chaîne `buildLightmapAtlas` → `rasterizeLightmapGBuffer` → `LightmapTracer::bake` →
  `finishLightmap`, puis convertit en demi-flottants (`lightmapHalf`, arrondi au plus proche pair, écrit à la main). Résultat :
  `LightmapData` (pages RGBA16F de même côté, au plus 255 ; par objet, page et `scaleOffset` ; empreinte). Un texel vaut
  irradiance / π. Lumière `Baked` : direct et rebonds ; `Mixed` : rebonds seuls, par deux passes du traceur (toutes les lumières
  cuites pour les rebonds, les `Baked` sans rebond pour le direct) ; `Realtime` : rien.
- **Fichier** : « OGBL » v2, sur le conteneur à sections de `core/container.hpp` (CRC par section, `minReader`). Sections `OGIV`,
  `OGIR`, `LMPG` (une par page), `LMOB`, `SCNH` ; `LMDR` réservée. La version 1 reste lue ; `encodeBakedLightingV1` l'écrit pour les
  tests. Détail : `docs/FORMATS.md`.
- **Rendu** : `LightmapFeature` est un plugin (`RenderFeature`). Avec des données, il ajoute au groupe 0 la liaison 11
  (`sampler2DArray`, une couche par page, filtre bilinéaire, sans mip) et donne `OROSMO_LIGHTMAP` par
  `RenderFeature::lightmapShaderDefines`. `SceneRenderer` compile cette variante **par dessin** : seulement pour un `Mesh` qui a
  une lightmap (`Mesh::setLightmap`) et un flux UV2, parce qu'un programme qui lit l'emplacement 11 l'exige de chaque maillage.
  Les autres dessins gardent leur programme, octet pour octet.
- **Bloc du modèle** : `ModelBlock` passe de 208 à 224 octets (`vec4 lightmapScaleOffset`) ; la page + 1 est dans les bits 24 à
  31 de `info.y`, que le fragment shader reçoit déjà (`shadowFlags`). 0 : pas de lightmap.
- **Shaders** : `orosmoLightmap()` remplace l'ambiante, la grille de sondes et le diffus de l'IBL (le reflet de l'IBL reste,
  `iblShadeSpecular`). Un fragment lit la lightmap ou la grille, jamais les deux.
- **Empreinte et repli** : `SCNH` garde par objet un hachage FNV-1a de la géométrie en espace objet, la transformation, l'échelle
  et la résolution. La transformation est comparée à 1e-4 près et non hachée : une rotation passe par `sin` et `cos` de la libm,
  qui diffèrent d'un ulp entre plateformes. `applyLightmaps` refuse une scène différente : un avertissement, une fois par plugin,
  et les objets lisent les sondes.

Tests : `lightmap/bake` (CPU, somme figée), `renderer/lightmap/gpu` (OpenGL et Vulkan, contre la référence CPU `sampleLightmap`,
écart de 0 à 1/255). Limites : G1060 à G1069.

## Limites

Absents : ombres d'horizon, réfraction entre deux verres (vernis, tissu et parallaxe existent depuis M10 bis L8 ; transmission et volume par réfraction en espace écran depuis M10 bis L9), GI par voxels ou par rayons (l'éclairage global par sondes existe ; le tracé de rayons est accessible aux plugins, M10 bis L7), lightmaps (l'éclairage précalculé par sondes existe ; les UV2 vont déjà au GPU, M10 L7c-1 ; les lightmaps sont cuites et rendues par le renderer depuis M10 L7c-6, sans branchement à l'API simple, ni instancing, ni compression),
transparence indépendante de l'ordre exacte (listes chaînées par pixel, moments : seul l'OIT pondéré existe, M10 bis L5) ; ciel, brouillard, eau, particules et occlusion ambiante sont prévus comme modules
installables (M13). Le graphe n'a que des transitoires 2D (pas de tableau, cube, 3D ni MSAA) et tout s'exécute sur
un seul encodeur (pas de file asynchrone). Détail : [État du projet](/projet/etat/) et `docs/GAPS.md`.

## Voir aussi

- [Écrire un plugin de rendu](/guides/avance/plugin-de-rendu/)
- [Tracé de rayons dans un plugin](/guides/avance/trace-de-rayons/)
- [RHI](/interne/rhi/)
- [Dessiner une scène](/guides/rendu-3d/scene/)
