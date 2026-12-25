# anim

Couche 5 de `docs/03` §1 : animation. Archive : `libanim.a` (`src/anim/`), API publique `include/orosmo/anim/`. Dépend de `assets`,
`renderer`, `rhi` et `core`. Namespace `orosmo::anim`. Créé en M6 (lot E, `docs/05`, A70). Tout est déterministe : aucune horloge,
aucun aléa ; le temps vient de l'appelant.

| En-tête | Rôle |
| --- | --- |
| `pose.hpp` | `Transform` (TRS), `Pose` (une transformation par nœud du `assets::Model`) ; `restPose`, `nodeParents`, `worldMatrices` ; `blend` / `blendPoses` (slerp, masque par nœud) ; couches additives `additiveDelta` / `applyAdditive` (poids, masque) — ANIM-02 |
| `clip.hpp` | `Clip` : animation glTF (translation, rotation, échelle ; STEP, LINEAR avec slerp, CUBICSPLINE de glTF), `sample` dans une pose, événements nommés (`addEvent`, `collectEvents` avec bouclage) ; `advanceClipTime` (`LoopMode::kOnce` / `kLoop`) — ANIM-02 ; **ANIM-07** `data()`, `remapped(nœuds, nombre)` (le même clip pour un autre modèle : pistes posées sur d'autres nœuds, celles des os absents retirées ; même durée, mêmes événements), `stretched(durée)` (même courbe sur une autre durée : clés et événements multipliés, tangentes CUBICSPLINE divisées) |
| `state_machine.hpp` | `StateMachine` : états (clip, boucle, vitesse), transitions par booléen, déclencheur consommé et/ou fin de clip, fondu enchaîné, événements (`takeEvents`) — ANIM-02 |
| `curves.hpp` | `Curve<T>` (float, vec2, vec3, vec4 ; palier, linéaire, Hermite cubique) ; `PropertyAnimation` : courbes nommées liées à des fonctions qui posent la valeur (caméra, lumière, matériau, transformation) — ANIM-03 |
| `animated_model.hpp` | `AnimatedModel` (M8-L12a, A75.2) : un glTF animé en une fabrique (`create(context, path)`, chargeur propre ou partagé, ou modèle en mémoire) ; lecteur `play`, `crossFade` (même calcul que `StateMachine`), `update`, `setPose` ; **API-39** `finished` (clip joué une fois arrivé au bout), `stop(seconds)` (fondu vers la pose de repos), `setSpeed` / `setLoop` (en place), `setPaused` / `paused`, `playOptions`, `playback` / `setPlayback` (`Playback` : l'état entier, fondu compris, par noms de clips : niveaux de détail) ; **API-39 lot 2** couches par-dessus le clip du corps (couche 0) : `playLayer(n, clip, fondu, LayerOptions)`, `stopLayer`, `layerClip`, `layerTime`, `layerFinished`, `layerInTransition`, `setLayerSpeed`, `setLayerLoop`, `layers`, `freeLayer`, `layerStack` ; `stop` les arrête toutes, `setPose` aussi, `Playback::layers` les porte ; `dispatch`, `draw`, `setTransform` ; skinning en compute ou repli CPU (`SkinningPath`, `forceCpuSkinning`) ; `rebuild` et `reloadChanged` (textures) ; **M10 bis L20** `setMaterial(index, assets::MaterialData)` (matériau changé dans les données du modèle, donc gardé par `rebuild`, et posé tout de suite par `RenderModel::setMaterial`) et `addTexture(assets::ImageData)` (verre de l'API simple) ; **M10 L8** `poseBounds` (boîte de la pose actuelle, repère du modèle) et `poseHash` (empreinte de la pose : révision des casters d'ombre) ; **ANIM-07** niveaux de détail : `useClipsOf(base)` → `LevelClips` (`own`, `stretched`, `shared`) : le niveau peut jouer chaque clip de `base` par son nom, à la même durée : (b) ses propres clips aux mêmes noms, étirés à la durée de ceux de `base` (`Clip::stretched`), ou (a) ceux de `base` posés sur ses nœuds de mêmes noms (`Clip::remapped` ; squelette compatible : chaque os du niveau existe dans `base` sous ce nom et pend au même parent, il peut en avoir moins) ; sinon kInvalidArgument qui nomme les clips et les os en cause, et rien ne change ; le changement de niveau passe ensuite par `playback` / `setPlayback` |
| `pose_bounds.hpp` | **M10 L8 (G621)** `poseBoundsParts` (une boîte par (nœud du maillage, os), sommets qu'il influence dans son repère au repos, avec les bornes de la somme de leurs poids ; une par nœud non skinné) et `poseBounds` (réunion des boîtes posées par les matrices monde d'une pose : contient tout sommet déformé, poids non normalisés compris : le skinning ne divise pas par leur somme) ; cadre de l'ombre dédiée d'un modèle animé |
| `layers.hpp` | **API-39 lot 2** `LayerStack` : couches d'animation par-dessus une pose de base, numérotées à partir de 1 et posées dans l'ordre ; chaque couche joue un clip (`LayerOptions` : `PlayOptions`, `LayerBlend::kReplace` / `kAdditive` (différence à la première image du clip), `weight`, `LayerBones::kAll` / `kAnimated` (`Clip::animatedNodes`), `only` : ces nœuds et leurs descendants) ; fondu d'entrée, de sortie et dans une couche par clip (`LayerClip::part`, jamais de saut ; remplacements mélangés au prorata) ; `play`, `stop`, `stopAll`, `advance`, `apply`, `playback` / `setPlayback` (`LayerPlayback`, une couche dont le modèle n'a pas le clip reste inerte, gardée par son nom), `playing`, `freeLayer` (API-41 : `freeLayer(from)`, à partir d'un numéro), `finished`, `setSpeed`, `setLoop` (A125) |
| `crowd.hpp` | `CrowdRenderer` : foules instanciées, skinning dans le vertex shader (`shaders/rhi/mesh_pbr_crowd.vert`) avec une palette par agent, un draw call par primitive skinnée pour tous les agents ; `setAgents` (matrices + poses) ou `setAgentPalettes` (palettes déjà calculées) — ANIM-04 ; `create(context, animatedModel)` (son `RenderModel` au repos, les clips du modèle) et `setAgents(worlds, clips, times)` — A75.11 ; **M10 L8c (G199, G940)** source de casters d'ombre (`renderer::ShadowCasterSource`) : `agentBounds(i)` (boîte monde de l'agent posé, des os qui influencent les lots dessinés), `agentRevision(i)` (empreinte : matrice et clip/temps, ou pose, ou palette), `prepareShadowDraws` / `recordShadowDraws` (variante profondeur seule de `mesh_pbr_crowd.vert`, `OROSMO_CROWD_SHADOW` : mêmes palettes, un appel instancié par lot et par vue, aucune copie du modèle) ; **G1484** `setDepthPrepass` (éteint par défaut) : la foule entre dans la pré-passe de profondeur de l'image |
| `skinning.hpp` | `SkinnedModel` : skinning GPU en compute (`shaders/rhi/skin.comp`, 4 os par sommet, palette en tampon de stockage ; le programme de calcul n'est chargé que si le modèle a des maillages à peau, API-27, G703) qui écrit le tampon de sommets d'un `assets::RenderModel` créé avec `skinnable` ; **G1461** : les copies d'un modèle partagent sommets au repos, influences et tampon déformé (`renderer::SkinnedGeometry`) ; `setPose` écrit la palette, `dispatch` l'envoie, `SkinnedModel::dispatchAll` et `AnimatedModel::dispatchAll` les regroupent (un dispatch par primitive commune) ; `jointPalette`, `skinVertices` (référence CPU) — ANIM-01 ; **G1480** : la boîte des sommets déformés suit la pose (`Mesh::setDeformedBounds`), pour le rejet hors champ de la scène, des ombres et des sondes |

Exemple (M8-L12a, cinq lignes ; `context` : `renderer::RenderContext`) :

```cpp
auto hero = orosmo::anim::AnimatedModel::create(*context, "hero.gltf");
(*hero)->play("walk");
// chaque image :
(*hero)->update(dt);
(*hero)->dispatch(encoder);          // avant beginFrame du SceneRenderer (rien en repli CPU)
(*hero)->draw(scene, camera);
auto crowd = orosmo::anim::CrowdRenderer::create(*context, **hero);   // foule du même modèle
crowd->get()->setAgents(worlds, clipIndices, times);
```

Exemple bas niveau (toujours disponible) :

```cpp
auto clip = orosmo::anim::Clip::fromModel(model, 0);                 // première animation du glTF
orosmo::anim::StateMachine sm(orosmo::anim::restPose(model));
sm.addState({"walk", &*clip});
sm.start("walk");
// chaque image :
sm.update(dt);
skinned.setPose(sm.pose());   // matrices des nœuds + palettes
skinned.dispatch(encoder);    // avant beginFrame du SceneRenderer, dans la même soumission
render.draw(scene, camera);
```

Limites : pas de cibles de forme, d'IK ni de mouvement de racine (ANIM-05, P2) ; un maillage GPU dessiné par plusieurs nœuds
skinnés est déformé pour le premier seulement ; normales et tangentes déformées par mat3(palette) (exact sans échelle non uniforme
dans les os) ; pendant un fondu de la machine à états, aucune autre transition n'est évaluée. Foules : pas de culling par agent dans la passe de scène (G199) ; ombres
par `ShadowFeature::addSourceCaster(crowd, mobilité)` et un `ShadowSourceItem` par agent qui projette (M10 L8c : rejet par vue,
cache par `agentRevision`, ombre dédiée d'un agent cadrée sur `agentBounds`). Voir `docs/GAPS.md` (G198, G199).

Limites d'`AnimatedModel` : pas d'événements de clip (G251 ; utiliser `StateMachine` + `setPose`) ; même règle « premier nœud » que `SkinnedModel` (G250).

Niveaux de détail d'un modèle animé (ANIM-07) : un niveau réduit devient un niveau de `base` par `useClipsOf`, puis chaque
changement de niveau reprend l'état entier du lecteur montré (`level->setPlayback(shown->playback())` : clip, temps, vitesse,
boucle, fondu, pause, couches). Les clips étant à la même durée, le même temps est aussi le même temps normalisé : la fin d'un clip
joué une fois et la phase d'une boucle ne dépendent pas de la distance à la caméra. L'API simple (`oro::Entity::setLod`) et les
foules (`app::SceneRenderSystem::setCrowdLod`) s'en servent ; tests : `tests/anim/animated_lod_tests.cpp`.

```cpp
auto far = orosmo::anim::AnimatedModel::create(*context, loader, "hero_far.glb");
if (auto ok = (*far)->useClipsOf(**hero); !ok) LOG_WARNING(ok.error().message);   // os ou clips en cause
// au changement de niveau :
(*far)->setPlayback((*hero)->playback());
```

Démo : `apps/demo --scene anim` (`apps/demo/src/scene/anim_scene.cpp`) joue un personnage glTF généré avec `AnimatedModel` (fondus `crossFade`) et une foule de 1000 agents créée depuis lui (depuis M8-L12a ; avant : `StateMachine` + `SkinnedModel` + second `RenderModel`) ; coût mesuré dans `docs/PERF_OPENGL_VS_VULKAN.md` (« M6 : skinning et foules »).
