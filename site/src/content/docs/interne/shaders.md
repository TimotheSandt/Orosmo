---
title: Pipeline de shaders
description: GLSL 450 source unique, compilation SPIR-V, réflexion, traduction pour OpenGL, cache et rechargement à chaud.
sidebar:
  order: 4
---

Page pour les contributeurs. Pour écrire un shader, voir [Écrire et recharger des shaders](/guides/avance/shaders/) ; les conventions de
liaison et les définitions sont dans [Conventions GLSL](/reference/conventions-glsl/). Sources : `docs/03` §5,
`src/rhi/README.md` (« Pipeline de shaders »), `src/rhi/shader_compiler.cpp`.

## Source unique en GLSL 450

Les shaders sont écrits **une fois**, en GLSL 450 « style Vulkan » : `layout(set = N, binding = M)`,
`layout(push_constant)`, `gl_VertexIndex`, `#include`, textures combinées (`sampler2D`). Ils sont dans `shaders/rhi/`
(maillages, ombres, clusters, culling GPU, 2D, interface, `post/` pour les post-traitements) et la boîte à outils partagée
dans `shaders/include/orosmo/` (`math.glsl`, `coords.glsl`, `depth.glsl`, `lights.glsl`, `shadow.glsl`, `noise.glsl`,
`pbr.glsl`), incluse par `#include "orosmo/math.glsl"`.

## Chaîne de compilation

```text
GLSL 450 ──shaderc──▶ SPIR-V ──SPIRV-Cross (réflexion)──▶ liaisons, push constants, taille de groupe, sorties
                         │
                         ├──▶ Vulkan : SPIR-V utilisé tel quel
                         └──▶ OpenGL : GLSL 430 régénéré par SPIRV-Cross, liaison = set × 8 + binding,
                                       push constants dans l'UBO 24
```

La réflexion refuse une liaison hors des 3 groupes × 8, des textures et échantillonneurs séparés, ou des ressources qui se
chevauchent. Le choix « SPIRV-Cross plutôt que `GL_ARB_gl_spirv` » vient du minimum OpenGL 4.3 ; `GL_ARB_gl_spirv` pourra
s'ajouter derrière `Capabilities::spirvShaders`.

## Variantes

Les variantes d'un shader sont choisies par macros de préprocesseur (`OROSMO_SHADOWS`, `OROSMO_FORWARD_PLUS`,
`OROSMO_TRANSPARENT`, AOV…), sélectionnées par l'application ou le plugin qui en a besoin ; la liste est dans
[Conventions GLSL](/reference/conventions-glsl/). Chaque combinaison est un programme distinct : le renderer doit être configuré
(plugins, AOV, vue de debug) avant la compilation des programmes de maillage.

Le compilateur du pilote copie (*inline*) chaque fonction à chaque appel. Une grande fonction partagée, comme
`orosmoLightShadow` (`shadow_receiver.glsl` : cascades, projecteurs, ponctuelles, ombres douces, ombres dédiées), n'est appelée
qu'à un seul endroit par shader : la radiance de chaque genre de lumière est calculée d'abord, l'ombre est multipliée une fois à
la fin. Trois appels triplaient le temps de liaison d'un programme récepteur (environ 110 ms au lieu de 35 ms sous OpenGL,
Mesa), payé à la première image d'une scène (G1155).

Même règle à l'intérieur : `orosmoSlotShadow` parcourt toutes les vues d'ombre d'une lumière dans une seule boucle et n'écrit son filtre
qu'une fois (G1316). Le C++ leur donne à toutes la même forme (`packShadowReceiver`). Un programme court tient aussi dans moins de
registres : sur Intel, le compilateur peut alors traiter 16 pixels à la fois au lieu de 8.

## Cache et rechargement à chaud

- **`ShaderCache`** : clé = hachage du source *prétraité* (includes et macros développés) + étage + version du cache ; en
  mémoire puis sur disque (`<dossier>/<hash>.spv`, écriture atomique par renommage ; un fichier corrompu est recompilé).
- **Cache de pipelines** Vulkan sur disque (un fichier d'un autre GPU est ignoré). Pas de cache de pipelines natifs pour OpenGL.
- **Rechargement à chaud** (`ShaderHotReloader`, `ShaderLibrary::pollHotReload`) : surveille le fichier et ses
  `#include`, recompile, et l'appelant recrée le pipeline ; si la compilation échoue, l'ancien pipeline est gardé. L'application
  doit appeler `ShaderLibrary::pollHotReload` une fois par image : la démo ne le fait pas.

## Garantie

Aucune différence de comportement selon le backend n'est acceptable pour un même shader : les tests tournent sur les deux
backends, et des images de référence comparent OpenGL et Vulkan (`make demo-vulkan-check`).
