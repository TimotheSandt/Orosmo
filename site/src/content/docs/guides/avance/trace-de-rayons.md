---
title: "Tracé de rayons dans un plugin"
description: "Tracer des rayons depuis un plugin ou un addon (ombres, occlusion ambiante, voxels) avec RayTracingScene et ray_query.glsl : matériel (ray queries Vulkan) ou logiciel (compute, OpenGL compris), même résultat, sans toucher au cœur."
sidebar:
  order: 4
  label: Tracé de rayons
---

Un plugin de rendu, ou un addon (voxels, effets de ray tracing), peut lancer des rayons (« ray tracing ») dans ses propres
shaders sans modifier le renderer ni les backends. Il lui faut deux choses :

- **`RayTracingScene`** (C++, `orosmo/renderer/ray_tracing_scene.hpp`) : la scène de rayons, faite de maillages et d'instances ;
- **`ray_query.glsl`** (GLSL, `shaders/include/orosmo/ray_query.glsl`) : les fonctions de tracé `rtTraceClosest` et `rtTraceAny`.

Le moteur choisit seul la voie selon les capacités du périphérique (`Capabilities`) :

| Voie | Quand | Comment |
| --- | --- | --- |
| Matérielle (`kHardware`) | Vulkan créé avec `DeviceDesc::enableRayQuery`, et `Capabilities::rayQuery` vrai | une BLAS (bottom-level acceleration structure) par maillage et une TLAS (top-level) du RHI, ray queries (`GL_EXT_ray_query`) |
| Logicielle (`kSoftware`) | sinon, par défaut, s'il y a du compute et des storage buffers (OpenGL 4.3, Vulkan sans ray tracing) | une BVH à deux niveaux construite sur le processeur, rangée dans des storage buffers et parcourue en GLSL |
| Aucune (`kDisabled`, `kCustom`) | selon le repli demandé | l'effet se retire, ou le plugin fait autre chose |

Les deux premières voies donnent **le même résultat** : même distance `t`, même instance, même géométrie, même triangle, mêmes
coordonnées barycentriques, aux arrondis près (vérifié par les tests contre une référence en double précision). Seule la vitesse
change. Seules les ray queries existent : ni pipeline de ray tracing, ni shader binding table.

## Repli quand le matériel manque

Le développeur décide une fois, à la création, ce qui se passe sans ray queries matérielles (`RayTracingFallback`) :

- `kSoftware` (défaut) : tracé logiciel en compute, même structure, même fonction de tracé ;
- `kDisable` : l'effet se retire ; `supported()` est faux et le rendu continue sans lui (un avertissement est journalisé) ;
- `kCustom` : le plugin a son propre repli (par exemple un effet en espace écran) ; la scène ne construit rien et `mode()` vaut
  `kCustom`.

`chooseRayTracingMode(caps, fallback)` donne le même choix sans rien créer (utile pour décider d'avance).

## Côté C++

```cpp
#include <orosmo/renderer/ray_tracing_scene.hpp>
#include <orosmo/renderer/mesh_builder.hpp>

namespace rd = orosmo::renderer;
namespace rhi = orosmo::rhi;

// À la création du plugin.
auto created = rd::RayTracingScene::create(device, {.fallback = rd::RayTracingFallback::kSoftware});
std::unique_ptr<rd::RayTracingScene> rays = std::move(*created);
if (!rays->supported())
    return; // kDisabled : l'effet se retire ; kCustom : votre repli

// Maillages : positions (et indices) copiées ; un MeshData de MeshBuilder convient.
const rd::RayTracingMeshId box = rays->addMesh(rd::MeshBuilder().addBox({0.5f, 0.5f, 0.5f}).build()).value();
const rd::RayTracingMeshId ground = rays->addMesh(groundData).value();

// Instances : un maillage placé dans le monde, un identifiant libre (24 bits) et un masque (8 bits).
rays->addInstance({.mesh = ground, .instanceId = 0});
const rd::RayTracingInstanceId crate = rays->addInstance({.mesh = box, .transform = crateMatrix, .instanceId = 1}).value();

// Programme : votre shader, compilé avec les définitions de la scène (OROSMO_RT_HARDWARE ou OROSMO_RT_SOFTWARE).
auto program = shaders.loadCompute(shaderDir / "my_shadows.comp", rays->shaderDefines());
```

À chaque image (ou quand quelque chose a bougé) :

```cpp
rays->setTransform(crate, newMatrix);       // mise à jour légère : seule la TLAS est refaite

rays->commit(encoder);                      // AVANT les commandes qui tracent, dans le même encodeur, hors passe
if (rays->bindingsRevision() != myRevision) // tampon agrandi ou TLAS recréée : refaire le groupe de liaison
{
    rhi::BindGroupDesc group;
    rays->appendBindings(group.entries, 0); // liaisons 0 à 3 (ORO_RT_BINDING = 0)
    group.entries.push_back({.binding = 4, .type = rhi::BindingType::kStorageImage, .texture = output});
    myGroup = *device.createBindGroup(group);
    myRevision = rays->bindingsRevision();
}
encoder.bindComputePipeline(pipeline);
encoder.setBindGroup(0, myGroup);
encoder.dispatch(...);
```

`commit` ne fait rien quand rien n'a changé. En matériel, il construit les BLAS des nouveaux maillages puis la TLAS (ou la met à
jour en place si seules des transformations ont changé) ; en logiciel, il construit les BVH sur le processeur et les envoie.

## Côté GLSL

`ray_query.glsl` s'inclut **juste après `#version`** (la version matérielle pose une directive `#extension`, qui doit précéder tout
code). Il occupe 4 liaisons consécutives à partir de `ORO_RT_BINDING` dans le groupe `ORO_RT_SET` (0 et 0 par défaut) : définissez
ces macros avant l'`#include` pour les déplacer.

```glsl
#version 460
#include "orosmo/ray_query.glsl"
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 4, rgba8) uniform writeonly image2D shadowMask;

void main()
{
    vec3 position = ...; // point de la surface
    vec3 normal = ...;
    vec3 toSun = ...;
    // Ombre : un rayon vers le soleil ; tout triangle touché avant tMax suffit.
    bool shadowed = rtTraceAny(position + normal * 1e-3, 0.0, toSun, 1000.0, 0xFFu);

    // Plus proche impact : t, instance, triangle, barycentriques, normale.
    RtHit hit;
    if (rtTraceClosest(position, 0.0, reflect(-view, normal), 100.0, 0xFFu, hit))
    {
        vec3 p = rtHitPosition(position, reflect(-view, normal), hit);
        vec3 n = rtHitNormal(hit);   // normale géométrique, espace monde
        uint who = hit.instanceId;   // l'identifiant donné à addInstance
    }
    imageStore(shadowMask, ivec2(gl_GlobalInvocationID.xy), vec4(shadowed ? 0.0 : 1.0));
}
```

| Fonction | Rôle |
| --- | --- |
| `bool rtTraceClosest(origin, tMin, direction, tMax, cullMask, out RtHit hit)` | impact le plus proche avec `tMin <= t <= tMax` |
| `bool rtTraceAny(origin, tMin, direction, tMax, cullMask)` | vrai si un triangle est touché (ombres, occlusion ambiante) ; s'arrête au premier |
| `void rtHitTriangle(hit, out p0, out p1, out p2)` | sommets du triangle touché, espace monde |
| `vec3 rtHitNormal(hit)` | normale géométrique unitaire, sens donné par l'ordre des sommets |
| `vec3 rtHitPosition(origin, direction, hit)` | `origin + t * direction` |

`RtHit` contient `t` (en longueurs de `direction`, unitaire ou non), `instanceId`, `geometry` (rang de la géométrie dans le
maillage), `primitive` (rang du triangle dans sa géométrie), `barycentrics` (point = (1 − u − v) p0 + u p1 + v p2), et deux champs
internes (`instanceIndex`, `triangle`) qui servent aux aides et changent d'une voie à l'autre. Une instance n'est vue que si
`(masque & cullMask) != 0`. Les triangles sont vus des deux côtés et tous opaques.

Le même fichier marche en compute et en fragment. La version logicielle garde une pile de 64 entrées par niveau
(`ORO_RT_STACK_SIZE`), assez pour la profondeur maximale des BVH du moteur.

## Exemple : ombres et occlusion ambiante

Les tests du moteur rendent en compute une petite scène (sol, deux boîtes, une sphère de 16 384 triangles) : rayon primaire par
`rtTraceClosest`, ombre du soleil par `rtTraceAny`, occlusion ambiante par 16 rayons courts sur l'hémisphère. Sans rayons
d'ombre et d'occlusion, puis avec :

![Avant : éclairage direct seul](../../../../assets/captures/rt-logiciel-avant.webp)

![Après : ombres et occlusion ambiante par rayons (tracé logiciel)](../../../../assets/captures/rt-logiciel-apres.webp)

Code complet : `tests/renderer/ray_tracing_tests.cpp`, cas « ray-traced sun shadows and ambient occlusion ». Lancer
`OROSMO_RT_IMAGE_DIR=/tmp/rt apps/demo/bin/tests/tests -tc='*ray-traced sun shadows*'` écrit les images (avant, après) de chaque
voie disponible.

## Ce que le plugin ne fait pas

- Il n'appelle aucune API graphique : tout passe par le RHI (règle 4). Les structures d'accélération matérielles, les tampons et
  les barrières sont gérés par `RayTracingScene` et le RHI.
- Il ne lit pas `Capabilities` pour décider à la place du moteur : `mode()` et `supported()` disent ce qui a été choisi.
- Il ne modifie pas `ray_query.glsl` : définir les macros `ORO_RT_SET`, `ORO_RT_BINDING` (ou `ORO_RT_STACK_SIZE`) avant l'`#include`
  suffit.

## Activer la voie matérielle

Elle se demande au démarrage, à un seul endroit au choix :

| Qui demande | Comment |
| --- | --- |
| un jeu de l'API simple | `game.enableHardwareRayTracing();` avant `run` |
| un [addon](/reference/manifeste-module/) | `"deviceFeatures": ["rayQuery"]` dans son `module.json` : le jeu n'a rien à écrire |
| un programme avec `Application` | `settings.hardwareRayTracing = true;` |
| un programme qui crée son [périphérique](/guides/application/peripherique/) | `DeviceDesc::enableRayQuery = true` |

Sans demande, sous OpenGL, ou sur une carte qui n'a pas de ray tracing, la voie logicielle est prise : le résultat est le même, plus lent. Le jeu démarre
dans tous les cas.

Limites connues : `docs/GAPS.md`, G1105 à G1114 (pas de test alpha, maillages immuables, mémoire des triangles doublée en
logiciel, etc.).
