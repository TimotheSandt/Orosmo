---
title: "Objets et groupes en fichiers"
description: "Décrire un objet (maillage, texture, niveaux de détail, ombres) et un groupe d'objets dans des fichiers JSON, puis les compiler en .asset pour la version finale."
sidebar:
  order: 4
---

Un **objet** décrit tout ce qu'il faut pour le placer dans un jeu : le maillage, la texture, les niveaux de détail et les réglages d'ombre. Un **groupe** réunit plusieurs objets, avec des valeurs communes. Les deux s'écrivent dans des fichiers JSON ; le développeur ne règle plus ces choses ligne par ligne dans le code. Les fichiers ne contiennent aucune logique : ils décrivent, le jeu décide.

Ce guide présente les fichiers et leur compilation. Dans un jeu de l'API simple, un appel suffit pour les lire (voir
[Les lire depuis le jeu](#les-lire-depuis-le-jeu)) ; les structures de données et les lecteurs sont dans
`include/orosmo/assets/object_desc.hpp`, `object_asset.hpp` et `object_open.hpp` (sans GPU).

## Où ranger les fichiers

Les sources vont dans un dossier `assets/` à la racine du projet (réglable : `ASSETS_DIR` dans `config.mk`). Les noms se terminent par `.object.json` pour un objet et `.group.json` pour un groupe. Les chemins écrits dans un fichier sont relatifs à ce fichier, avec `/` partout ; `..` ne peut pas sortir de `assets/`, et les chemins absolus ou avec lettre de lecteur sont refusés.

```text
assets/
  scene.group.json
  props/
    quad.object.json
    quad.glb
    quad_lod.glb
    tex.png
```

## Un objet

```json
{
  "version": 1,
  "name": "quad",
  "mesh": "quad.glb",
  "material": { "texture": "tex.png", "textureMode": "override", "tint": [1, 1, 1, 1],
                "glow": { "color": [1, 0.6, 0.2], "strength": 3, "emissiveLighting": false },
                "clearcoat": { "factor": 1, "roughnessFactor": 0.05 },
                "parallax": { "heightMap": "quad_height.png", "heightScale": 0.02 } },
  "scale": [1, 1, 1],
  "lod": [ { "mesh": "quad_lod.glb", "distance": 20 } ],
  "autoLod": { "ratios": [0.25], "distances": [60] },
  "shadow": {
    "cast": true,
    "mode": "ordinary",
    "importance": "normal",
    "maxDistance": 50,
    "static": false,
    "receive": true,
    "lod": [ { "mesh": "quad_shadow.glb", "distance": 15 } ]
  }
}
```

| Champ | Sens | Équivalent de l'API simple |
| --- | --- | --- |
| `version` | Version du schéma (obligatoire, `1`). Un fichier plus récent que le moteur est refusé avec un message clair. | |
| `name` | Nom de l'objet (par défaut le nom du fichier). | |
| `mesh` ou `shape` | Un fichier glTF, ou une forme simple : `cube`, `sphere`, `plane`. L'un des deux, jamais les deux. | `model(...)`, `cube`... |
| `material.texture` | Image de couleur de base (PNG, JPG, TGA, BMP). | `Shape::texture` |
| `material.textureMode` | `override` (défaut) : la texture de l'objet remplace celle de chaque matériau du glTF. `fallback` : texture de secours, utilisée seulement par les matériaux qui n'en ont pas. | |
| `material.tint` | Couleur multipliée à celle de chaque matériau. | `Shape::color` |
| `material.glow` | API-40, facultatif. L'objet luit : `color` (trois nombres ≥ 0, blanc si absent) fois `strength` (≥ 0, 1 si absent), deux champs fusionnés chacun avec le groupe. Une forme luit par-dessus sa couleur ; un modèle : remplace l'émission de ses matériaux (sans `glow`, l'émission du glTF luit telle quelle). N'éclaire pas les autres objets. | `Shape::glow`, `Entity::setGlow` |
| `material.glow.emissiveLighting` | M10 bis, facultatif (défaut `false`). `true` : la lueur (ou l'émission des matériaux d'un modèle) éclaire aussi les autres objets. Seul, il ne donne pas de lueur à l'objet. | `Entity::setEmissiveLighting`, `Glow::emissiveLighting` |
| `material.clearcoat` | M10 bis, facultatif. Vernis (`KHR_materials_clearcoat`) : `factor` (0 à 1), `roughnessFactor` (0 à 1). Dessiné depuis M10 bis L8 (formes et modèles), voir [Matériaux PBR](/guides/rendu-3d/materiaux-pbr/#vernis-clearcoat). | |
| `material.sheen` | M10 bis, facultatif. Reflet de tissu (`KHR_materials_sheen`) : `colorFactor` (trois nombres de 0 à 1), `roughnessFactor` (0 à 1). Dessiné depuis M10 bis L8, voir [Matériaux PBR](/guides/rendu-3d/materiaux-pbr/#tissu-sheen). | |
| `material.transmission` | M10 bis, facultatif. Lumière qui traverse (`KHR_materials_transmission`) : `factor` (0 à 1). Dessiné depuis M10 bis L9 (formes et modèles ; 0 = forme ordinaire), voir [Matériaux PBR](/guides/rendu-3d/materiaux-pbr/#transmission-et-volume-verre). | |
| `material.volume` | M10 bis, facultatif. Épaisseur et absorption (`KHR_materials_volume`) : `thicknessFactor` (≥ 0), `attenuationDistance` (> 0, infinie si absente), `attenuationColor` (trois nombres de 0 à 1). Dessiné depuis M10 bis L9 avec `transmission` (sans transmission, sans effet). | |
| `material.ior` | M10 bis, facultatif. Indice de réfraction (`KHR_materials_ior`), ≥ 1 (1,5 par défaut). Dévie l'image vue à travers un objet transmissif (M10 bis L9). | |
| `material.parallax` | M10 bis, facultatif, **fichiers d'objet seulement** (aucune extension glTF ne porte de carte de hauteur). Relief simulé (parallax occlusion mapping) : `heightMap` (image de hauteur, obligatoire dès qu'un champ est donné), `heightScale` (≥ 0, 0,02 par défaut), `parallaxMinSteps` et `parallaxMaxSteps` (1 à 256, 8 et 32 par défaut, min ≤ max). `heightScale` est une profondeur en unités de texture (0,02 : 2 % de la largeur de l'image) ; blanc = surface, noir = fond. Dessiné depuis M10 bis L8, voir [Matériaux PBR](/guides/rendu-3d/materiaux-pbr/#parallaxe-parallax-occlusion-mapping). | |
| `scale` | Taille de l'objet. | `ModelDesc::scale` |
| `lod[]` | Autres maillages à partir d'une distance (strictement croissante). | `setLod` |
| `autoLod` | Niveaux fabriqués par simplification du maillage de base : `ratios` (part des triangles gardée, décroissante), `distances` (même nombre), `error` (facultatif). | `setLod` |
| `shadow.cast`, `shadow.static` | L'objet projette une ombre ; il ne bouge pas. | `setCastShadows`, `setStatic` |
| `shadow.receive` | L'objet reçoit les ombres (défaut : oui) ; `false` : aucune ombre ne l'assombrit, il projette toujours la sienne. Facultatif : un fichier qui ne le dit pas (écrit avant) reçoit. | `setShadow(Shadow::NoReceive)` |
| `shadow.mode` | `ordinary` ou `dedicated`. | `setShadow` |
| `shadow.importance` | `hero`, `normal`, `minor`. Appliquée d'abord : `mode` et `maxDistance` écrits à côté l'emportent. | `setShadowImportance` |
| `shadow.maxDistance` | Distance maximale de l'ombre, en mètres (`0` : pas de limite). | `setShadowMaxDistance` |
| `shadow.lod[]`, `shadow.autoLod` | Maillages plus simples pour l'ombre, comme `lod` et `autoLod`. | `setShadowLod` |
| `defaultAnimation` | Modèle animé : l'animation jouée quand rien d'autre ne joue, en boucle (facultatif ; l'objet seulement, pas les `defaults` d'un groupe). | `setDefaultAnimation` |
| `defaultAnimationFade` | Son fondu d'entrée, en secondes (facultatif, `0` par défaut). | 3e argument de `setDefaultAnimation` |
| `animationEndPose` | Fin d'un clip joué une fois sans animation par défaut : `hold` (la dernière pose, défaut) ou `rest` (la pose de repos). | `setAnimationEndPose` |
| `generateLightmapUvs` | `true` : les maillages du modèle sans second jeu d'UV (`TEXCOORD_1`) en reçoivent un, déplié pour les *lightmaps* (M10 L7c-8 ; facultatif, `false` par défaut ; aussi dans les `defaults` d'un groupe). Fait une fois par `orosmo build-assets` et gardé dans le `.asset` ; en développement, à la lecture du fichier. Sans effet sur une forme (elle a ses UV2) et sur un modèle animé. | `ModelDesc::generateLightmapUvs` (pour `model`) |

Un champ **absent** n'est pas défini : le moteur choisit (un plan, par exemple, ne projette pas d'ombre). `null` est refusé. Un champ inconnu est ignoré avec un avertissement.

Les réglages `clearcoat`, `sheen`, `transmission`, `volume` et `ior` portent les noms des extensions glTF de Khronos, sans le préfixe de l'extension (`clearcoatRoughnessFactor` devient `clearcoat.roughnessFactor`). Chacun **remplace** la valeur de chaque matériau du modèle (comme `tint`) ; un matériau qui n'a pas l'extension la reçoit avec les valeurs par défaut de Khronos pour le reste. Les cartes de ces extensions viennent du glTF. Ces réglages sont lus, vérifiés, compilés et chargés. Depuis M10 bis L8, `clearcoat`, `sheen` et `parallax` sont dessinés (formes et modèles) ; `transmission`, `volume` et `ior` ne le sont pas encore (lot L9) : l'image est la même avec ou sans eux.

### Texture d'un glTF : remplacer ou compléter

Par défaut, `material.texture` **remplace** la couleur de base de tous les matériaux du glTF. Avec `"textureMode": "fallback"`, la texture ne sert qu'aux matériaux qui n'en ont pas : un glTF qui a déjà ses textures les garde, un glTF sans texture reçoit celle-ci. Sans `material.texture`, le glTF garde les siennes. Cela se fait sur les données du modèle, le rendu n'a pas changé.

### Niveaux de détail : `lod` et `autoLod` ensemble

`lod` (fichiers) et `autoLod` (simplification) sont réunis puis **triés par distance**. Deux niveaux à la même distance sont refusés. Si la simplification ne peut pas atteindre un ratio, ce niveau et les suivants sont abandonnés avec un avertissement. `autoLod` n'est pas pris en charge pour un objet animé. Une forme simple n'a pas de niveaux de détail.

## Un groupe

```json
{
  "version": 1,
  "name": "decor",
  "position": [100, 0, 0],
  "defaults": { "shadow": { "mode": "ordinary", "maxDistance": 40, "importance": "minor" } },
  "objects": [
    "props/quad.object.json",
    { "ref": "props/cube.object.json", "position": [3, 0, 0], "rotation": [0, 45, 0], "scale": [2, 2, 2] }
  ],
  "groups": [ { "ref": "details.group.json", "position": [0, 0, 10] } ]
}
```

- **Priorité, champ par champ** : la valeur de l'objet, sinon celle de `defaults` du groupe, sinon celle du groupe qui le contient, sinon le défaut du moteur. Un objet qui écrit `shadow.maxDistance` mais pas `shadow.mode` garde sa distance et prend le mode du groupe. Un **tableau** (`lod`, `ratios`...) n'est pas mélangé : celui de l'objet remplace celui du groupe en entier. `name`, `mesh` et `shape` ne peuvent pas figurer dans `defaults`.
- **Placement** : un groupe est à (0, 0, 0) par défaut. Chaque objet y est placé et mis à l'échelle **relativement aux autres** par son entrée (`position`, `rotation` en degrés, `scale`) ; les autres réglages d'un objet se font dans son propre fichier. L'emplacement du groupe lui-même (`position`, `rotation`, `scale` à la racine du fichier) est facultatif, et le jeu peut le donner dans son code : **le code l'emporte**, champ par champ (`entryWorldTransform`).
- **Groupes imbriqués** : `groups` inclut d'autres groupes (huit niveaux au plus). Un groupe qui se contient lui-même, directement ou non, est refusé avec la chaîne dans le message. Le groupe le plus proche d'un objet l'emporte sur celui qui le contient.

## Développement et version finale

- **En développement** (`make debug`, `make dev`) rien n'est compilé : le jeu lit les JSON, les glTF et les images tels quels (`loadObjectSource`, `loadGroupSource`).
- **En version finale** (`make release`, ou `orosmo build-assets`) tout `assets/` est compilé en fichiers **`.asset`**, un seul suffixe pour les objets et les groupes. La sortie est rangée **en miroir** de la source sous `bin/release/assets/` (à côté du programme et de `res/`) : `assets/props/quad.object.json` donne `bin/release/assets/props/quad.asset`.

```bash
orosmo build-assets          # compile assets/ (toujours en release) ; code de retour 1 si un fichier est en erreur
make release                 # le programme, puis les assets
make assets                  # même chose que orosmo build-assets, depuis make
```

Un objet compilé contient ses maillages cuits (`.omesh`, quantifiés, avec leurs niveaux), ses textures en KTX2 (UASTC et zstd) et ses réglages (depuis M10 bis, aussi les extensions de matériau : un moteur plus ancien refuse un tel fichier et demande de recompiler ; un fichier plus ancien reste lu). Un objet **animé** (peaux ou animations) embarque le glTF d'origine, car le format de maillage cuit ne conserve pas les animations. Un **groupe** compilé est un index : chaque objet reste un fichier séparé (l'empreinte et la taille de chacun sont notées, un objet recompilé sans son groupe est détecté). Un objet que le groupe change dans sa géométrie ou ses textures (par exemple une teinte commune) est compilé en variante `objet.<empreinte>.asset`.

La compilation donne **les mêmes octets** pour les mêmes sources, sur la même plateforme : pas de date, pas de chemin, tout est écrit en petit-boutiste. Un fichier est signé par des sommes de contrôle (CRC-32) : un fichier tronqué ou abîmé est refusé (`kParse`), un fichier écrit par un moteur plus récent aussi (`kVersionMismatch`, avec la consigne de recompiler).

## Erreurs

Chaque erreur nomme le fichier et le champ fautif :

```text
error: props/quad.object.json: shadow.lod[1].distance: expected a number [kParse]
error: scene.group.json: group cycle: a.group.json -> b.group.json -> a.group.json [kInvalidArgument]
```

Les autres fichiers sont compilés malgré tout ; l'outil rend le code 1 s'il y a eu une erreur.

## Les lire depuis le jeu

Avec l'API simple (`<orosmo/orosmo.hpp>`), un objet ou un groupe se crée par son **nom** : son chemin dans `assets/`, sans
extension (`props/quad`, `scene`). Le même code lit les JSON en debug et en dev, et les `.asset` en version finale.

```cpp
Entity quad = object("props/quad", {.position = {0, 0, -5}});    // props/quad.object.json ou props/quad.asset
Group decor = loadGroup("scene");                                // scene.group.json ou scene.asset
Group autre = loadGroup("scene", {.position = Vec3{0, 0, -20}}); // le code l'emporte sur l'emplacement du fichier
```

- **Ce que règle le fichier d'un objet est son choix** (comme `setShadow` dans le code) : il l'emporte sur son groupe.
- Les **`defaults` du groupe** (ombre : `cast`, `static`, `receive`, `mode`, `importance`, `maxDistance`) deviennent les réglages du
  `Group` rendu : `decor.setShadow(...)` les change ensuite pour tous les objets qui ne les ont pas écrits eux-mêmes. Les
  `defaults` qui touchent la géométrie (niveaux de détail, matériau, échelle) sont fusionnés dans chaque objet.
- Le groupe est à (0, 0, 0) si ni le fichier ni le code ne le placent ; ses objets y sont placés par leur entrée.
  `decor.setPosition(...)` le déplace ensuite d'un bloc. Des groupes imbriqués donnent un seul `Group`.
- **Dossier** : en version finale, `assets/` à côté du programme (`bin/release/assets/`) ; en debug et dev, le dossier `assets/`
  du projet. `game.setAssetDirectory(...)` et `game.setAssetFiles(AssetFiles::Sources | Compiled)` les imposent.
- **Erreurs** (fichier absent, JSON invalide, version trop récente, `.asset` non compilé) : le message nomme le fichier et le
  dossier, l'appel rend une poignée vide et le jeu s'arrête.

```text
group "scene": props/ghost.object.json: cannot read .../assets/props/ghost.object.json
object "props/arbre": props/arbre.asset not found in .../bin/release/assets (compile the assets : orosmo build-assets, or make release)
```

L'exemple complet du paquet (`examples/complet`, dossier `assets/`) le montre : `scenes/menu.hpp` et `scenes/balle.hpp`.

## Lire un fichier compilé depuis son code

```cpp
#include <orosmo/assets/object_asset.hpp>

namespace as = orosmo::assets;

auto bytes = as::fileBytesReader("bin/release/assets")("props/quad.asset");
auto object = as::loadObject(*bytes, "props/quad.asset");
if (!object) { /* object.error().message nomme le fichier */ }
// object->model : maillage de base ; object->lod, object->shadowLod : niveaux triés, prêts pour setLod / setShadowLod.
```

Sans l'API simple, `orosmo::assets::openObject(dossier, "props/quad", AssetFiles::kCompiled)` et `openGroup` donnent les mêmes
structures, depuis les sources ou les fichiers compilés.

Voir aussi : [Cuire les maillages](/guides/contenus/cuisson/), [Niveaux de détail](/guides/rendu-3d/lod/).
