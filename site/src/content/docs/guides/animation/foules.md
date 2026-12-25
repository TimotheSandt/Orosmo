---
title: "Foules instanciées"
description: "Afficher des centaines ou des milliers d'agents skinnés qui partagent un modèle glTF, avec un draw call par primitive."
sidebar:
  order: 3
---

Les noms des variables (`device`, `renderer`…) et les chemins de ressources des extraits sont expliqués dans les [conventions des exemples](/demarrer/premiere-application/#conventions-des-exemples).

`anim::CrowdRenderer` dessine beaucoup de copies d'un même modèle skinné, chacune avec sa propre pose. Le skinning se fait dans le vertex shader, avec une palette d'os par agent dans un tampon de stockage. Chaque primitive skinnée du modèle donne un seul draw call instancié pour tous les agents. Pour un seul personnage, voir plutôt [Animer un personnage](/guides/animation/squelettes/).

## Exemple minimal

Adapté de `apps/demo/src/scene/anim_scene.cpp` (`buildModels`, `updateCrowd`, `render`). Il suppose un `model` (glTF avec une peau et des clips, voir [Importer un modèle glTF](/guides/contenus/gltf/)) et les objets décrits dans les commentaires de l'extrait, avec les noms de [Lire la boucle d'une application](/demarrer/premiere-application/) (`device`, `shaders`, `pipelines`, `renderer`, `shaderDir`).

```cpp
#include <orosmo/anim/clip.hpp>
#include <orosmo/anim/crowd.hpp>
#include <orosmo/anim/pose.hpp>
#include <orosmo/assets/render_model.hpp>
#include <orosmo/assets/texture_cache.hpp>
#include <orosmo/renderer/material.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <memory>
#include <vector>

namespace an = orosmo::anim;
namespace as = orosmo::assets;
namespace rd = orosmo::renderer;

// Variables supposées (voir « Animer un personnage » pour les créer) :
//   as::Model model;                       as::TextureCache textures(device);
//   rd::PbrShaderCache pbr(shaders, shaderDir);   std::shared_ptr<rd::PbrDefaults> defaults;
//   std::vector<an::Clip> clips;           float time;   std::vector<float> speed, phase;   // un par agent

// Mise en place (une fois). Un RenderModel DÉDIÉ à la foule : sans `skinnable`.
auto render = as::RenderModel::create(device, model, textures, pbr, defaults, {});
if (!render) { /* ... */ }
auto crowdModel = std::make_unique<as::RenderModel>(std::move(*render));

if (!an::CrowdRenderer::supportedBy(device.capabilities())) { /* pas de foule sur ce périphérique */ }
auto crowdResult = an::CrowdRenderer::create(device, shaders, pipelines, shaderDir, model, *crowdModel);
if (!crowdResult) { /* crowdResult.error().message */ }
an::CrowdRenderer &crowd = **crowdResult;

constexpr std::size_t kAgents = 1000;
std::vector<orosmo::core::Mat4> worlds(kAgents);       // où est chaque agent
for (std::size_t i = 0; i < kAgents; ++i)              // une matrice monde par agent : ici une grille de 40 par 25, espacée de 1,5 m
    worlds[i] = glm::translate(glm::mat4(1.0f), glm::vec3(1.5f * float(i % 40), 0.0f, 1.5f * float(i / 40)));
std::vector<an::Pose> poses(kAgents, an::restPose(model));

// Chaque image.
for (std::size_t i = 0; i < kAgents; ++i) {
    float t = std::fmod(time * speed[i] + phase[i], clips[0].duration());   // un temps par agent
    (void)clips[0].sample(t, poses[i]);
}
(void)crowd.setAgents(worlds, poses);              // calcule les palettes, envoie les tampons
// ... renderer.beginFrame, renderer.setCamera ...
auto stats = crowd.draw(renderer);                    // un draw call par lot
// ... renderer.endFrame
```

Les `worlds` sont des matrices monde (position, rotation, échelle de chaque agent). Chaque agent a sa propre `Pose` : on peut échantillonner le même clip à des temps différents, ou des clips différents.

Pièges :

- Le `RenderModel` de la foule ne doit pas être celui d'un `SkinnedModel` : le skinning de la foule lit les sommets au repos. Pour un personnage principal et une foule du même fichier, créer deux `RenderModel` (c'est ce que fait la démo : `hero_` et `crowdModel_`).
- `crowdModel`, `shaders` et `pipelines` doivent survivre au `CrowdRenderer`.
- `setAgents` se rappelle à chaque image avant `draw` ; `draw` ne se rappelle qu'une fois par image, car les tampons sont réécrits au `setAgents` suivant.
- `draw` s'appelle entre `beginFrame`/`setCamera` et `endFrame`, comme les autres dessins.

### Depuis un AnimatedModel (depuis M8)

`an::CrowdRenderer::create(context, animatedModel)` reprend le modèle et les clips d'un
[`AnimatedModel`](/guides/animation/squelettes/#en-cinq-lignes--animatedmodel) ; chaque agent donne alors un indice de clip
et un temps, et la foule calcule les poses : `setAgents(worlds, clips, times)`. Le contexte et le modèle doivent vivre plus
longtemps que la foule. Même image qu'une foule construite à la main (`tests/anim/animated_model_tests.cpp`).

## Options

`CrowdRenderer::create` prend un `CrowdOptions` en dernier argument.

| Option | Type | Défaut | Effet |
|---|---|---|---|
| `extraDefines` | `std::vector<renderer::Define>` | vide | Définitions de shader du matériau, à faire correspondre à celles du reste de la scène : `forwardPlusDefines()` en forward+, `iblDefines()` avec l'IBL. Pas d'AOV. |

`create` rend `kUnsupported` sans les tampons de stockage lus par le vertex shader, et `kInvalidArgument` si le modèle n'a aucune primitive skinnée dessinée.

## Choisir setAgents ou setAgentPalettes

| Appel | Quand |
|---|---|
| `setAgents(worlds, poses)` | Cas général : une matrice et une pose par agent. Les palettes sont calculées ici, sur le CPU. |
| `setAgentPalettes(worlds, palettes)` | Palettes déjà calculées : `worlds.size() × jointCount()` matrices, agent par agent. Utile pour des agents à la même pose (on calcule une fois et on copie) ou pour calculer sur plusieurs fils. |
| `agentPalette(pose, out)` | Calcule la palette d'un agent (`jointCount()` matrices). Peut s'appeler depuis plusieurs fils. |

```cpp
std::vector<orosmo::core::Mat4> palettes(kAgents * crowd.jointCount());
for (std::size_t i = 0; i < kAgents; ++i) {            // boucle parallélisable
    std::span<orosmo::core::Mat4> out(palettes.data() + i * crowd.jointCount(), crowd.jointCount());
    (void)crowd.agentPalette(poses[i], out);
}
(void)crowd.setAgentPalettes(worlds, palettes);
```

Tailles refusées avec `kInvalidArgument`. Les calculs sont déterministes.

## Lire le résultat

| Appel | Effet |
|---|---|
| `agentCount()` | Nombre d'agents du dernier `setAgents`. |
| `jointCount()` | Os d'une palette d'agent (toutes les peaux du modèle à la suite). |
| `batchCount()` | Nombre de lots, donc de draw calls. |
| `draw(scene, wireframe = false)` | Rend un `CrowdDrawStats` : `drawCalls`, `instances` (agents × lots), `paletteBytes`. |

## Ombres (depuis M10 L8c)

La foule projette ses ombres elle-même, avec les palettes de `setAgents` : chaque agent inscrit dans le plugin d'ombres est
dessiné dans les vues d'ombre (cascades du soleil, projecteurs, lumières ponctuelles) par une variante « profondeur seule » du
même shader, en un appel instancié par lot et par vue. Rien n'est copié : un agent peut même avoir son ombre dédiée, cadrée
sur sa pose.

| Appel | Effet |
|---|---|
| `shadows->addSourceCaster(crowd, rd::CasterMobility::kMovable)` | Inscrit la foule comme source de casters (une fois). |
| `crowd.agentBounds(i)` | Boîte monde de l'agent `i` posé (os des primitives dessinées) : rejet par vue, cadre d'une ombre dédiée. |
| `crowd.agentRevision(i)` | Empreinte de l'agent (matrice, clip et temps, ou pose) : une autre valeur redessine ses vues. |
| `shadows->setSourceItems(id, items)` | Chaque image, après `setAgents` : un `rd::ShadowSourceItem` par agent qui projette. |

Exemple et détail : [Ombres](/guides/rendu-3d/ombres/#une-foule-depuis-m10-l8c). Avec `app::Application`, `castShadows = true`
sur les entités `kCrowd` suffit (faux par défaut : une foule ne projette rien tant qu'on ne le demande pas), et
`dedicatedRadius > 0` donne à un membre son ombre dédiée.

Limites : ombre pleine (les matériaux masqués ou tramés projettent une ombre pleine) ; boîtes calculées sur le CPU à chaque
image pour chaque agent qui projette ; les instances d'ombre sont réécrites pour chaque vue. Coût mesuré : [État du
projet](/projet/etat/).

La démo `--scene anim` dessine 1000 agents avec 2 primitives skinnées : 2 draw calls, 2000 instances. Pour la voir : `make all-debug` puis `apps/demo/bin/debug/main --scene anim`.

### Foule et ombres de contact

Une foule n'est pas dans la pré-passe de profondeur (*depth pre-pass*), ce qui ramène les [ombres de contact](/guides/rendu-3d/ombres/) à leur
ancienne méthode, plus chère. Vous pouvez l'y mettre :

```cpp
crowd->setDepthPrepass(true);          // une foule à vous
system.setCrowdDepthPrepass(true);     // toutes celles de SceneRenderSystem
```

Appelez l'une ou l'autre avant la première image où la foule est dessinée. Plus tard, redonnez aussi leurs réglages aux ombres, même identiques
(`shadows.setSettings(shadows.settings())`) : sinon, elles gardent l'ancienne méthode.

C'est éteint par défaut, parce que la foule est alors dessinée une fois de plus. Mesuré sur un Intel Arc intégré, en 1430 × 1683 : avec les
ombres de contact, l'image passe de 4,75 à 4,05 ms pour 100 membres et de 5,71 à 5,53 ms pour 1000. **Sans ombres de contact, vous y perdez**
environ 0,4 ms. L'image change un peu autour des membres.

## Niveaux de détail

Avec la scène à entités, les membres d'une foule (`DrawMode::kCrowd`) loin de la caméra peuvent être dessinés par un modèle plus
léger (ANIM-07) :

```cpp
auto modele = app.addAnimatedModel(std::move(personnage));      // clips « marche », « court »
auto loin = app.addAnimatedModel(std::move(personnageReduit));  // mêmes noms d'os sans clip, ou ses propres « marche », « court »
if (auto ok = app.sceneSystem().setCrowdLod(*modele, {{*loin, 30.0f}}); !ok) {
    LOG_WARNING(ok.error().message);   // distances, poignée périmée, ou niveau qui ne peut pas jouer les clips
}
```

Au `draw`, un membre à 30 m ou plus est dessiné par la foule du niveau (son `CrowdRenderer`, son ombre), avec le clip de même nom
et le même temps (les clips du niveau ont la durée de ceux du modèle : `AnimatedModel::useClipsOf`). Un membre revient au modèle
5 % en deçà de la distance. `SceneRenderStats::crowdLodAgents` compte les membres dessinés par un niveau réduit. `{}` retire les
niveaux.

## Coût

Mesuré sur un GPU intégré Intel Arc, pour un personnage de 10 147 sommets et 1000 agents (10,1 millions de sommets skinnés) : environ 15 ms par image sur OpenGL et sur Vulkan (`docs/PERF_OPENGL_VS_VULKAN.md`, section « M6 : skinning et foules »). Le coût est dominé par les sommets : pour 60 images par seconde sur ce GPU, viser environ un million de sommets skinnés par image. Le coût CPU des palettes n'a pas été mesuré.

## Limites

- Limites :
  - pas de culling par agent : tout le lot est dessiné ;
  - pas d'AOV ni de vecteurs de mouvement, donc pas de TAA ni de flou de mouvement sur la foule ;
  - les palettes sont calculées sur le CPU à chaque `setAgents` (pas d'évaluation des clips sur le GPU).
- Une normale est déformée par `mat3(modèle × palette)` : exact sans échelle non uniforme.
- Le pipeline instancié ne suit pas la face avant d'une transformation miroir.
- Les lots de la foule gardent l'ancien groupe de matériau après `RenderModel::rebuildMaterials` : recréer le `CrowdRenderer` après un changement de texture ou d'ombres.

## Voir aussi

- [Animer un personnage](/guides/animation/squelettes/)
- [Beaucoup d'objets : instancing et culling](/guides/rendu-3d/instancing-culling/)
- [Importer un modèle glTF](/guides/contenus/gltf/)
