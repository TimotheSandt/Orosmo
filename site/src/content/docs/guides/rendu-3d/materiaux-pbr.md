---
title: "Matériaux PBR"
description: "Créer un PbrMaterial (couleur, métal, rugosité, normale, occlusion, émission), vernis, tissu, parallaxe, transmission et volume (verre), ses variantes de shader et ses instances."
sidebar:
  order: 2
  label: Matériaux PBR
---

Les noms des variables (`device`, `renderer`…) et les chemins de ressources des extraits sont expliqués dans les [conventions des exemples](/demarrer/premiere-application/#conventions-des-exemples).

Un `rd::PbrMaterial` décrit une surface au modèle métal/rugosité de glTF : couleur de base, métal, rugosité, carte de
normales, occlusion et émission. Il possède son bloc de paramètres et son groupe de liaison (groupe 1) ; il se lie à un
`rd::Mesh` aux sommets PBR et se dessine par `SceneRenderer::drawMesh`. Les modèles glTF créent leurs matériaux tout seuls
(`assets::RenderModel`) ; cette page sert à les créer à la main ou à les modifier.

Les exemples suivent les noms de [Dessiner une scène](/guides/rendu-3d/scene/#noms-utilisés-dans-les-exemples) (`device`, `renderer`, `shaders`, `pipelines`, `shaderDir`, `lights`), plus `namespace as = orosmo::assets;`.

## Exemple minimal

```cpp
auto defaults = rd::PbrDefaults::create(device);            // textures neutres, une fois pour tous les matériaux
rd::PbrShaderCache pbr(shaders, shaderDir);            // un programme par variante
as::TextureCache textures(device);

auto albedo = textures.load(GET_RESOURCE_PATH("textures/brique.png"), {.role = as::TextureRole::kColor}); // couleur : sRGB
if (!defaults || !albedo) { /* erreur */ }

rd::PbrMaterialDesc desc;
desc.name = "brique";
desc.params.metallic = 0.0f;
desc.params.roughness = 0.8f;
desc.maps[static_cast<std::size_t>(rd::PbrMap::kBaseColor)] = *albedo;

auto material = rd::PbrMaterial::create(device, desc, *defaults);
if (!material) { /* erreur */ }
auto program = pbr.program((*material)->features());   // variante : « carte de couleur présente »
if (!program) { /* erreur */ }

// `mesh` : rd::MeshData avec attributeSizes = kPbrVertexAttributeSizes (16 flottants par sommet)
mesh.setProgram(*program);
mesh.setMaterialGroup((*material)->group());                  // non possédé : garder `material` vivant
mesh.setAovMaterial({(*material)->blend(), {}});
```

Le code suit ce que fait `assets::RenderModel::create`
([`src/assets/render_model.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/src/assets/render_model.cpp)).

## Sommets PBR

Un maillage PBR a 16 flottants par sommet, dans cet ordre (`rd::kPbrVertexAttributeSizes` = `{3, 3, 2, 4, 4}`) :
position, normale, uv, tangente (w = signe de la bitangente), couleur. Si vous partez d'une `assets::MeshPrimitive`,
`assets::pbrVertices(primitive)` remplit ce tableau et calcule les normales et tangentes absentes.

## Description et cartes

`PbrMaterialDesc::maps` a une case par `rd::PbrMap`. Une case vide (pointeur nul) reçoit la texture neutre de
`PbrDefaults` : blanc pour la couleur, l'occlusion et le métal/rugosité (seuls les facteurs comptent), normale plate.

| Carte (`PbrMap`) | Liaison | Contenu | Rôle à donner au `TextureCache` |
|---|---|---|---|
| `kBaseColor` | 0 | couleur de base, alpha | `TextureRole::kColor` (sRGB) |
| `kMetallicRoughness` | 1 | B = métal, G = rugosité | `TextureRole::kData` (linéaire) |
| `kNormal` | 2 | normale en espace tangent | `TextureRole::kNormal` |
| `kOcclusion` | 3 | R = occlusion | `TextureRole::kData` |
| `kEmissive` | 4 | émission | `TextureRole::kColor` (sRGB) |
| `kClearcoat` | 9 | R = force du vernis | `TextureRole::kData` |
| `kClearcoatRoughness` | 10 | G = rugosité du vernis | `TextureRole::kData` |
| `kClearcoatNormal` | 11 | normale du vernis | `TextureRole::kNormal` |
| `kSheenColor` | 12 | couleur du tissu | `TextureRole::kColor` (sRGB) |
| `kSheenRoughness` | 13 | A = rugosité du tissu | `TextureRole::kData` |
| `kHeight` | 14 | R = hauteur (1 surface, 0 fond) | `TextureRole::kData` |
| `kTransmission` | 15 | R = part transmise | `TextureRole::kData` |
| `kThickness` | 15 | G = épaisseur (même texture que `kTransmission`) | `TextureRole::kData` |

La liaison 5 porte le bloc de paramètres ; 6 à 8 sont réservées aux ombres. Les huit dernières cartes ne sont liées que si
l'extension est active (voir [Vernis, tissu et parallaxe](#vernis-tissu-et-parallaxe) et
[Transmission et volume](#transmission-et-volume-verre)) ; transmission et épaisseur partagent la liaison 15. Une texture de couleur chargée en linéaire
(ou une carte de données en sRGB) ne provoque aucune erreur : l'image est seulement fausse.

| Option (`PbrMaterialDesc`) | Type | Défaut | Effet |
|---|---|---|---|
| `name` | `std::string` | `"material"` | Nom (journal, debug). |
| `params` | `PbrParams` | voir ci-dessous | Facteurs du matériau. |
| `maps` | `array<shared_ptr<const Texture>, 13>` | vides | Cartes ; vide = texture neutre (cartes de base) ou pas de carte (extensions). |
| `clearcoat` | `bool` | `false` | Active le vernis (variante `OROSMO_PBR_CLEARCOAT`). |
| `sheen` | `bool` | `false` | Active le tissu (variante `OROSMO_PBR_SHEEN`). |
| `transmission` | `bool` | `false` | Active la transmission (verre, variante `OROSMO_PBR_TRANSMISSION`, mode `kTransmission`). |
| `blend` | `BlendMode` | `kOpaque` | `kOpaque`, `kMask` ou `kBlend` (modes alpha de glTF). |
| `doubleSided` | `bool` | `false` | Normale retournée sur les faces arrière. Pensez à `mesh.setCullMode(rhi::CullMode::kNone)`. |
| `unlit` | `bool` | `false` | Couleur de base seule, sans éclairage. |

| Option (`PbrParams`) | Type | Défaut | Effet |
|---|---|---|---|
| `baseColorFactor` | `glm::vec4` | `(1, 1, 1, 1)` | Multiplie la carte de couleur (linéaire). |
| `metallic` | `float` | `1` | Facteur de métal. |
| `roughness` | `float` | `1` | Facteur de rugosité. |
| `normalScale` | `float` | `1` | Force de la carte de normales. |
| `occlusionStrength` | `float` | `1` | Force de l'occlusion. |
| `emissive` | `glm::vec3` | `(0, 0, 0)` | Émission linéaire (facteur × force). |
| `alphaCutoff` | `float` | `0.5` | Seuil de `kMask`. |
| `clearcoat` | `float` | `0` | Force du vernis (`clearcoatFactor`). |
| `clearcoatRoughness` | `float` | `0` | Rugosité du vernis. |
| `clearcoatNormalScale` | `float` | `1` | Force de la normale du vernis. |
| `sheenColor` | `glm::vec3` | `(0, 0, 0)` | Couleur du tissu (linéaire). |
| `sheenRoughness` | `float` | `0` | Rugosité du tissu (0,05 au moins dans le shader). |
| `heightScale` | `float` | `0.02` | Profondeur de la parallaxe, en unités de texture. |
| `parallaxMinSteps`, `parallaxMaxSteps` | `uint32_t` | `8`, `32` | Pas de la recherche, de face et en vue rasante (1 à 256). |
| `transmission` | `float` | `0` | Part de lumière qui traverse la surface (`transmissionFactor`, 0 à 1). |
| `ior` | `float` | `1.5` | Indice de réfraction (*IOR*, 1 au moins ; eau 1,33, verre 1,5, diamant 2,4). |
| `thickness` | `float` | `0` | Épaisseur traversée, en mètres de l'objet (`thicknessFactor` ; 0 = paroi mince, sans déviation). |
| `attenuationDistance` | `float` | `0` | Distance où la lumière garde `attenuationColor` (0 = pas d'absorption). |
| `attenuationColor` | `glm::vec3` | `(1, 1, 1)` | Couleur du verre dans la masse (Beer-Lambert). |

Les valeurs par défaut sont celles de glTF (métal 1, rugosité 1) : un matériau créé sans réglage ressemble à du métal brut.

## Variantes de shader

Chaque combinaison de cartes présentes et de modes est une variante : `desc.features()` renvoie des bits `rd::PbrFeature`
(`kPbrBaseColorMap`, `kPbrNormalMap`, `kPbrAlphaMask`, `kPbrDoubleSided`, `kPbrUnlit`, `kPbrShadows`…), et
`rd::pbrDefines(features)` les traduit en macros `OROSMO_PBR_*`. `PbrShaderCache::program(features, extraDefines)` compile
`mesh_pbr.vert` + `mesh_pbr.frag` une fois par couple (variante, macros en plus) et rend ensuite le même programme.

Les macros en plus viennent des autres systèmes, à assembler vous-même avant de compiler :

```cpp
std::vector<rd::Define> extra = forwardPlusOn ? rd::forwardPlusDefines() : std::vector<rd::Define>{};
const auto aov = renderer.aovShaderDefines();     // après avoir installé TAA, modes de debug, AOV
extra.insert(extra.end(), aov.begin(), aov.end());
const auto ibl = rd::iblDefines();                 // seulement si un IblFeature est installé
extra.insert(extra.end(), ibl.begin(), ibl.end());
auto program = pbr.program((*material)->features(), extra);
```

Pour qu'un matériau reçoive les ombres, passez le plugin à la création : `rd::PbrMaterial::create(device, desc,
*defaults, shadows)` ajoute le bit `kPbrShadows` et les liaisons 6 et 7 (voir [Ombres](/guides/rendu-3d/ombres/)).

## Vernis, tissu et parallaxe

Trois extensions du matériau, aux noms de glTF (Blender les exporte) : le **vernis** (*clearcoat*), le **reflet de tissu**
(*sheen*) et le **relief simulé** (*parallax occlusion mapping*). Chacune est une variante de shader : un matériau qui ne les
a pas garde exactement le programme et l'image d'avant. Un modèle glTF qui porte `KHR_materials_clearcoat` ou
`KHR_materials_sheen` les reçoit tout seul ; un fichier d'objet les règle par `material.clearcoat`, `material.sheen` et
`material.parallax` ([Objets et groupes](/guides/contenus/objets-et-groupes/)).

![Quatre sphères rouges : sans extension, avec vernis (deux petits reflets nets en plus), avec tissu (bord rosé), avec les deux.](../../../../assets/captures/materiaux-vernis-tissu.webp)

### Vernis (clearcoat)

Une couche transparente et brillante par-dessus la surface : carrosserie, bois laqué, plastique verni. Elle reflète comme
un diélectrique (réflexion de 4 % de face, plus en vue rasante) et assombrit d'autant ce qu'il y a dessous.

```cpp
rd::PbrMaterialDesc desc;
desc.params.baseColorFactor = {0.6f, 0.05f, 0.05f, 1.0f};
desc.params.metallic = 0.0f;
desc.params.roughness = 0.6f;                  // peinture mate...
desc.clearcoat = true;
desc.params.clearcoat = 1.0f;                  // ...sous un vernis
desc.params.clearcoatRoughness = 0.08f;        // presque lisse : reflets nets
auto coated = rd::PbrMaterial::create(device, desc, *defaults);   // la variante est fixée ici : régler `desc` avant
if (!coated) { /* erreur */ }
auto coatedProgram = pbr.program((*coated)->features());         // variante « vernis »
```

Un matériau copie sa description à la création : changer `desc` ensuite ne le modifie pas. Chaque exemple ci-dessous
crée donc un nouveau matériau et prend le programme de sa variante, à lier au maillage comme dans l'[exemple
minimal](#exemple-minimal).

La couche a sa propre rugosité et, si `kClearcoatNormal` est donnée, sa propre normale (un vernis lisse sur un bois
veiné). Elle reçoit les lumières directes et reflète l'environnement (IBL) et les sondes de réflexion de l'éclairage global ; l'éclairage diffus (ambiante, lightmaps) ne la touche pas.

### Tissu (sheen)

L'éclat doux des étoffes en vue rasante (velours, satin, feutre) : une couleur qui apparaît surtout sur les bords de l'objet.

```cpp
desc.sheen = true;
desc.params.sheenColor = {1.0f, 0.75f, 0.7f};  // bord rosé
desc.params.sheenRoughness = 0.4f;             // 0 : éclat serré au bord ; 1 : diffus
auto velvet = rd::PbrMaterial::create(device, desc, *defaults);   // vernis et tissu (desc a encore le vernis)
auto velvetProgram = pbr.program((*velvet)->features());
```

La base est atténuée de la part que le tissu renvoie, de sorte qu'un objet ne renvoie jamais plus de lumière qu'il n'en reçoit.
Le tissu reçoit les lumières directes et l'irradiance diffuse : ambiante, irradiance de l'IBL, grille d'éclairage global et lightmaps.

### Parallaxe (parallax occlusion mapping)

Un relief simulé dans le shader à partir d'une carte de hauteur : briques, pavés, planches. La géométrie reste plate ;
les cartes du matériau sont lues plus loin le long du regard, là où le rayon touche le relief.

```cpp
desc.clearcoat = false;                                       // relief seul, sans les couches précédentes
desc.sheen = false;
desc.maps[std::size_t(rd::PbrMap::kBaseColor)] = bricks;
desc.maps[std::size_t(rd::PbrMap::kHeight)] = bricksHeight;   // blanc = surface, noir = fond ; TextureRole::kData
desc.params.heightScale = 0.03f;                              // 3 % de la largeur de l'image
desc.params.parallaxMinSteps = 8;                             // de face
desc.params.parallaxMaxSteps = 32;                            // en vue rasante
auto relief = rd::PbrMaterial::create(device, desc, *defaults);
auto reliefProgram = pbr.program((*relief)->features());      // variante « parallaxe »
```

![Un sol de briques vu en biais : à gauche plat, à droite avec parallaxe, les joints du fond sont cachés par les briques.](../../../../assets/captures/materiaux-parallaxe.webp)

Il n'y a pas d'activation à part : la carte `kHeight` suffit. Une profondeur de 0 donne la même image qu'un matériau sans
carte de hauteur. Le relief ne projette pas d'ombre sur lui-même et la silhouette de l'objet reste celle de la géométrie.

### Coût et nombre de textures

Mesures indicatives : Intel Arc intégré (Mesa), GPU partagé avec d'autres travaux, image de 1024 × 1024 entièrement
couverte par un sol, deux lumières directionnelles ; temps de l'image entière, le plus court de 6 images et de 4 passages
(d'un passage à l'autre, le même cas varie jusqu'à 5 fois : ces chiffres ne sont pas des budgets).

| Variante | OpenGL | Vulkan |
|---|---|---|
| sans extension | 0,53 ms | 0,66 ms |
| vernis | 0,60 ms | 0,77 ms |
| tissu | 0,77 ms | 0,93 ms |
| vernis et tissu | 0,79 ms | 1,04 ms |
| parallaxe (8 à 32 pas) | 0,70 ms | 0,78 ms |
| les trois | 1,00 ms | 2,81 ms |

Un matériau avec toutes les cartes lit jusqu'à 18 textures dans le fragment (12 au plus avant ces extensions). Quand
`rhi::Capabilities::maxSampledTexturesPerStage` ne suffit pas, `PbrShaderCache` retire d'abord la normale du vernis, puis
la parallaxe, et l'écrit une fois dans le journal ; `rd::fitPbrTextureLimit` donne le même calcul à l'avance. Une carte de
rugosité qui est la même texture que la carte de vernis (ou de couleur du tissu), comme dans les exemples de Khronos,
n'est comptée et liée qu'une fois.

## Transmission et volume (verre)

Verre, eau, plastique clair : la lumière **traverse** la surface. Noms de glTF : `KHR_materials_transmission`
(*transmission*), `KHR_materials_volume` (*thickness*, *attenuation*) et `KHR_materials_ior` (*IOR*) ; dans Blender,
*Transmission* et *IOR* du Principled BSDF. Un modèle glTF qui les porte les reçoit tout seul ; un fichier d'objet les
règle par `material.transmission`, `material.volume` et `material.ior` ([Objets et groupes](/guides/contenus/objets-et-groupes/)).

![Une sphère devant un mur en damier : opaque, puis en verre (le damier vu à travers est agrandi et dévié), en verre teinté bleu, en verre dépoli (flou).](../../../../assets/captures/materiaux-transmission.webp)

```cpp
rd::PbrMaterialDesc desc;
desc.name = "verre";
desc.transmission = true;                        // variante OROSMO_PBR_TRANSMISSION, mode kTransmission
desc.params.baseColorFactor = {1, 1, 1, 1};
desc.params.metallic = 0.0f;
desc.params.roughness = 0.05f;                   // 0 = net ; plus rugueux = verre dépoli (image floue)
desc.params.transmission = 1.0f;                 // toute la lumière non réfléchie traverse
desc.params.ior = 1.5f;                          // verre
desc.params.thickness = 0.3f;                    // 30 cm de verre dans l'axe de la vue : décale l'image
desc.params.attenuationColor = {0.3f, 0.9f, 0.4f};
desc.params.attenuationDistance = 0.5f;          // vert après 50 cm de verre
auto glass = rd::PbrMaterial::create(device, desc, *defaults);
mesh.setMaterial(*glass);                        // le renderer lit blend() == kTransmission
```

Adapté de [`tests/renderer/transmission_tests.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/tests/renderer/transmission_tests.cpp).

**Comment ça marche** (*screen-space refraction*, comme Filament et le visualiseur de Khronos) : après les objets opaques,
le renderer copie l'image de la scène dans une texture avec ses mips (passe `transmission.copy`), puis dessine les verres,
du plus loin au plus proche (passe `transmission`). Pour chaque pixel du verre, le shader suit le rayon réfracté
(`refract`, loi de Snell) sur l'épaisseur donnée, projette son point de sortie à l'écran et lit la copie à cet endroit ; plus
le verre est rugueux, plus le mip lu est flou. La couleur du volume suit la loi de Beer-Lambert : `couleur^(distance /
attenuationDistance)`. La réflexion de la surface reste celle d'un diélectrique (F0 = 0,04).

Un verre lisse (rugosité sous 0,1 environ) dont les sommets ne sont pas animés ne fait copier que le rectangle d'écran qu'il
peut lire : son coût suit sa taille à l'écran. Un verre dépoli ou animé fait copier toute l'image et tous ses mips.

Sans matériau transmissif dans l'image, ni la copie ni la passe n'existent : l'image et son coût sont ceux d'avant.
Une transmission de 0 donne exactement l'image d'un matériau ordinaire.

Mesures indicatives (Intel Arc intégré, Mesa, GPU partagé ; 1024 × 1024, une plaque de verre qui couvre l'image ; image
entière, le plus court de plusieurs images) :

| Image | OpenGL | Vulkan |
|---|---|---|
| sphère opaque | 0,58 ms | 0,64 ms |
| sphère de verre (copie, mips, passe) | 1,01 ms | 1,38 ms |
| verre dépoli | 0,99 ms | 1,36 ms |

Sans verre à l'écran, rien de tout cela n'est payé. La copie avec ses mips coûte une texture de la taille de l'image (plus
un tiers), gardée tant que la taille ne change pas.

**Limites** (le verre de l'écran n'est pas un tracé de rayons) : le verre ne montre que les objets **opaques** derrière lui,
pas un autre verre ni les transparents ; un rayon qui sort de l'image lit le bord ; l'épaisseur est un réglage, pas celle de
l'objet ; les lumières vues à travers le verre ne font pas de reflet transmis ; l'ombre d'un verre est celle d'un objet
mélangé (pleine si son alpha vaut 1). Les cartes `kTransmission` (R) et `kThickness` (G) doivent être la même texture,
comme dans les exemples de Khronos : sinon l'épaisseur vient du seul facteur (avertissement dans le journal).

## Métal sans environnement

Une lumière ambiante n'éclaire que la part diffuse : `couleur × (1 − métal) × occlusion`. Un métal pur (`metallic = 1`,
la valeur par défaut de glTF) ne renvoie donc rien sous l'ambiante seule ; il n'a que les reflets des lumières
directionnelles, ponctuelles et projecteurs, et paraît presque noir ailleurs (vérifié par `tests/assets/pbr_tests.cpp`).

Pour qu'un métal ait des reflets partout, ajoutez un éclairage d'environnement, même uniforme, et compilez les matériaux
avec `rd::iblDefines()` :

```cpp
auto created = rd::IblFeature::create(device, shaders, pipelines, shaderDir);   // demande le compute
if (created) {
    auto added = renderer.addFeature(std::move(*created));
    auto *ibl = added ? static_cast<rd::IblFeature *>(*added) : nullptr;
    if (ibl) (void)ibl->setEnvironment(rd::uniformEquirect(glm::vec3(0.3f)));       // ciel gris uniforme
}
```

Voir [Éclairage d'environnement et sondes](/guides/rendu-3d/environnement-ibl/).

## Instances

Une instance partage les textures et la variante d'un matériau, avec ses propres paramètres (son tampon, son groupe).
Elle ne coûte pas de nouveau programme.

```cpp
rd::PbrParams params = (*material)->params();
params.baseColorFactor = {0.0f, 0.0f, 1.0f, 1.0f};
auto blue = (*material)->instantiate(params, "brique-bleue");
mesh.setMaterialGroup((*blue)->group());

params.baseColorFactor = {0.0f, 1.0f, 0.0f, 1.0f};
(void)(*blue)->setParams(params);                 // en place : les images en vol gardent l'ancienne valeur
```

Adapté de [`tests/assets/pbr_tests.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/tests/assets/pbr_tests.cpp)
(cas des instances).

:::caution
`PbrMaterial::rebuild(shadows)` (après un changement d'atlas d'ombres) détruit l'ancien groupe. Chaque maillage qui l'a
reçu doit recevoir `material->group()` et, si la réception d'ombres change, le programme de `material->features()`
avant son prochain dessin. `RenderModel::rebuildMaterials` le fait pour un modèle glTF.
:::

## Limites

- Les variantes sont des macros de préprocesseur compilées une par une : le RHI n'a pas de constantes de spécialisation.
- Le verre ne réfracte que la scène opaque : pas de réfraction entre deux verres, ni des transparents dessinés après lui ; l'épaisseur est un réglage, pas l'épaisseur réelle de l'objet ; les lumières vues à travers le verre ne font pas de reflet transmis. Le reflet de tissu utilise une approximation de son albédo (écart ≤ 0,04 avec l'intégrale, 0,032 mesuré) ; la parallaxe n'a ni ombre propre ni silhouette.
- Pas de réglage de vernis, de tissu, de parallaxe ni de transmission dans l'API simple (`Entity`) : seulement par fichier d'objet ou glTF.
- Les objets instanciés (`InstanceRenderer`, `ObjectSet`) et le rendu piloté par le GPU n'utilisent pas `PbrMaterial`.
- Un seul jeu d'UV ; tangentes calculées par triangle ; les primitives glTF transparentes ne sont pas triées.
- Le `Mesh` ne garde pas son matériau : détruire le matériau rend le dessin invalide sans erreur à l'appel.

Détail et suivi : [État du projet](/projet/etat/).

## Voir aussi

- [Charger un glTF](/guides/contenus/gltf/)
- [Textures](/guides/contenus/textures/)
- [Éclairage d'environnement](/guides/rendu-3d/environnement-ibl/)
- [HDR et post-traitement](/guides/rendu-3d/post-traitement/) (pourquoi un modèle PBR paraît sombre sans tonemapping)
