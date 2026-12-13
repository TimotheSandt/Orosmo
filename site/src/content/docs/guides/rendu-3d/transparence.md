---
title: "Objets transparents et modes de fusion"
description: "Dessiner des objets transparents triés avec TransparentFeature, choisir le bon BlendMode, ou passer à la transparence indépendante de l'ordre (OIT pondéré)."
sidebar:
  order: 6
  label: Transparence
---

Les noms des variables (`device`, `renderer`…) et les chemins de ressources des extraits sont expliqués dans les [conventions des exemples](/demarrer/premiere-application/#conventions-des-exemples).

Un objet transparent se dessine après les opaques, sans écrire la profondeur, et les objets mélangés doivent être triés
de l'arrière vers l'avant. `rd::TransparentFeature` fait ce tri : on lui dépose les objets de l'image, il les dessine dans
une passe `transparents` juste après la passe `scene`.

Les exemples suivent les noms de [Dessiner une scène](/guides/rendu-3d/scene/#noms-utilisés-dans-les-exemples) (`device`, `renderer`, `shaders`, `pipelines`, `shaderDir`, `lights`).

## Exemple minimal

```cpp
// Une fois : le plugin, après les ombres et avant les post-traitements
auto created = rd::TransparentFeature::create(device, shaders, pipelines, shaderDir);
if (!created) { /* erreur */ }
auto added = renderer.addFeature(std::move(*created));
if (!added) { /* erreur */ }
auto *transparents = static_cast<rd::TransparentFeature *>(*added);

// À chaque image, entre setCamera et endFrame
const rd::TransparentMaterial glass{.mode = rd::BlendMode::kBlend, .alpha = 0.45f};
for (rd::Mesh &pane : panes) {
    if (auto r = transparents->submit(renderer, pane, glass); !r) { /* erreur */ }
}
if (auto r = transparents->submit(renderer, glow, {.mode = rd::BlendMode::kAdditive, .alpha = 0.6f}); !r) { /* erreur */ }
```

Adapté de `MixedScene` ([`apps/demo/src/Scene/mixed_scene.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/apps/demo/src/Scene/mixed_scene.cpp)).
Dans la démo :

```bash
apps/demo/bin/debug/main --scene mixed
```

![Scène mixte de la démo : vitres colorées transparentes devant la structure, avec post-traitements](../../../../assets/captures/scene-post-traitement.webp)

Capture de la démo avec `--scene mixed --post full` : trois vitres triées et une lueur additive.

Les maillages déposés utilisent la disposition de `mesh.vert` (position, normale, couleur : `attributeSizes = {3, 3, 3}`) ;
le plugin remplace leur programme par le sien (`mesh.frag` compilé avec `OROSMO_TRANSPARENT`). Les dépôts valent pour une
seule image : on redépose chaque image. Un même maillage peut être déposé plusieurs fois avec des poses différentes.

## Modes de fusion

| `BlendMode` | Formule ou effet | Profondeur écrite | Trié |
|---|---|---|---|
| `kOpaque` | aucun mélange | oui | non |
| `kMask` | pixel rejeté si `alpha < cutoff` | oui | non |
| `kMaskA2C` | comme `kMask` aujourd'hui (pas d'alpha-to-coverage) | oui | non |
| `kDithered` | part de pixels gardés ≈ `alpha`, trame 4×4 | oui | non |
| `kBlend` | `src × a + dst × (1 − a)` | non | oui |
| `kAdditive` | `src × a + dst`, dessiné après les mélangés | non | à part, après les mélangés |
| `kPremultiplied` | `src + dst × (1 − a)` | non | oui |
| `kTransmission` | verre : réfracte la scène opaque avec un `PbrMaterial` transmissif ([Transmission et volume](/guides/rendu-3d/materiaux-pbr/#transmission-et-volume-verre)) ; sinon composé comme `kBlend` | non | oui |

`rd::blendModeState(mode)` donne l'état de pipeline d'un mode ; `rd::blendModeName` et `rd::blendModeFromName` font la
conversion avec les noms `"opaque"`, `"mask"`, `"mask_a2c"`, `"dithered"`, `"blend"`, `"additive"`, `"premultiplied"`,
`"transmission"`.

## Réglages d'un dépôt

| Option (`TransparentMaterial`) | Type | Défaut | Effet |
|---|---|---|---|
| `mode` | `BlendMode` | `kBlend` | Mode de fusion. |
| `alpha` | `float` | `1` | Opacité (mélange), part de pixels gardés (`kDithered`), valeur comparée au seuil (`kMask`). |
| `cutoff` | `float` | `0.5` | Seuil de `kMask` et `kMaskA2C`. |
| `priority` | `int32_t` | `0` | L'emporte sur la distance : petite valeur dessinée d'abord, donc dessous. |
| `centerOffset` | `glm::vec3` | `(0, 0, 0)` | Centre de tri, relatif à `Mesh::position` (grands objets). |

## Ordre de dessin

Dans la passe `transparents`, l'ordre est fixe :

1. `kOpaque`, `kMask`, `kMaskA2C`, `kDithered` : dans l'ordre de dépôt, profondeur écrite ;
2. `kBlend`, `kPremultiplied`, `kTransmission` : priorité, puis de l'arrière vers l'avant (distance du centre de l'objet à
   la caméra), sans écriture de profondeur ;
3. `kAdditive` : après les mélangés (priorité puis distance, pour un ordre stable), sans écriture de profondeur.

Le tri se fait par objet, pas par triangle : deux grands objets qui se croisent peuvent s'afficher dans le mauvais ordre.
`priority` ou `centerOffset` corrigent les cas fixes. `drawOrder()` rend l'ordre de la dernière image et `stats()` les
compteurs (`submitted`, `blended`, `additive`, `drawCalls`).

## Transparence indépendante de l'ordre (OIT)

Le tri par objet ne règle pas tout : deux vitres qui se croisent, ou un grand objet qui en traverse un autre, sont dessinés dans
un seul ordre, juste d'un côté du croisement et faux de l'autre. La transparence indépendante de l'ordre (*order-independent
transparency*, OIT) donne la même image quel que soit l'ordre de dessin. Orosmo en a la version pondérée (*weighted blended OIT*,
McGuire et Bavoil, 2013), comme l'option « OIT » d'Unreal. Elle est **désactivée par défaut** : sans l'appel suivant, l'image est
la même qu'avant, octet pour octet.

```cpp
renderer.setTransparencyMode(rd::TransparencyMode::kWeightedBlended); // kSorted : retour au tri
```

Dans l'API simple : `game.setTransparencyMode(TransparencyMode::WeightedBlended)`.

Le mode est lu au premier dépôt de l'image. Il change le rendu des objets `kBlend`, `kPremultiplied` et `kTransmission` ; les
autres modes gardent leur place : les objets qui écrivent la profondeur sont dessinés avant, les additifs après.

![Trois vitres qui se croisent : à gauche triées (l'ordre de dépôt décide, une moitié est fausse), à droite OIT pondéré (même image dans les deux ordres)](../../../../assets/captures/transparence-oit.webp)

À gauche, le tri : les trois plans ont le même centre, l'ordre de dépôt décide et chaque moitié de l'image a un plan dessiné
dans le mauvais ordre (l'image change si on inverse les dépôts). À droite, l'OIT pondéré : même image dans les deux ordres.

### Comment ça marche

1. **Accumulation.** Chaque fragment ajoute sa couleur prémultipliée × poids et son alpha × poids dans une cible RGBA16F
   (mélange `ONE, ONE`), et multiplie la *révélation* (la part du fond encore visible) par `1 − alpha` dans une cible R16F
   (mélange `ZERO, ONE_MINUS_SRC_COLOR`). La profondeur des opaques est testée, pas écrite.
2. **Composition.** Une passe plein écran pose la moyenne pondérée `accum.rgb / accum.a` sur la couleur opaque avec l'opacité
   `1 − révélation`.

Le poids suit l'équation (7) de l'article, avec `z` la profondeur en espace vue (en mètres) :

```text
w(z, α) = α · clamp(10 / (1e-5 + (|z| / 5)² + (|z| / 200)⁶), 0,01, 3000)
```

Le plus proche compte davantage dans la moyenne. Une couche seule donne exactement `src × a + dst × (1 − a)` (le poids se
simplifie) ; plusieurs couches donnent une moyenne pondérée, une approximation : une vitre presque opaque devant une autre ne la
cache pas aussi bien qu'avec le tri.

### Sans independentBlend

L'accumulation écrit deux cibles avec deux mélanges différents dans la même passe, ce qui demande
`Capabilities::independentBlend` (toujours vrai en OpenGL 4.3, lu dans le pilote en Vulkan). Sans elle, le renderer fait
l'accumulation en deux passes d'une cible chacune : même image, géométrie dessinée deux fois. On peut forcer ce repli pour
mesurer : `transparents->setOitPasses(rd::OitPasses::kTwoPasses)`. `transparents->stats().oitPasses` dit ce qui a servi.

### Coût

Deux cibles de plus à la taille de rendu (8 + 2 octets par pixel), une passe plein écran de composition. Mesure indicative
(Intel Arc, 640 × 360, 16 plans plein écran, image entière) : triés 0,37 ms, OIT pondéré 0,52 ms, repli en deux passes 0,69 ms
en Vulkan ; 0,45, 0,56 et 0,79 ms en OpenGL.

## Transparents dessinés par drawMesh

Un maillage dessiné par `SceneRenderer::drawMesh` peut aussi être mélangé : `mesh.setAovMaterial({rd::BlendMode::kBlend, {}})`
pose le mode de fusion de son pipeline. Il n'est alors pas trié (ordre des `drawMesh`) et son shader doit écrire l'alpha
(variante PBR `kPbrAlphaBlend`). C'est ce que fait `assets::RenderModel` pour les matériaux glTF `BLEND`.

Avec l'OIT pondéré (`setTransparencyMode(kWeightedBlended)`) et une `TransparentFeature` ajoutée au renderer, un tel maillage
(matériau PBR posé par `mesh.setMaterial`, mode `kBlend` ou `kPremultiplied`) n'est plus dessiné dans la passe de scène :
`drawMesh` le confie au premier plugin **receveur de transparents** (*transparent receiver*, depuis M10 bis L20) :
`TransparentFeature` en est un, et l'accumule avec ses propres dépôts (variante `OROSMO_OIT` du shader PBR). En mode trié, ou
sans receveur, rien ne change. Les verres (matériaux transmissifs) restent dans leur passe à eux, triés de l'arrière vers
l'avant.

Un plugin à soi devient receveur en répondant vrai à `receivesTransparents()` et en écrivant `receiveTransparent` ; le
renderer ne connaît pas sa classe. Attention : `drawMesh` appelle le receveur **avant** le `prepareTransform` habituel du
maillage. Le receveur lit donc lui-même `scene.sceneDrawInfo()`, appelle `mesh.prepareTransform(info->cameraOrigin)` puis
`scene.recordModelSlice(mesh)`, et vérifie chaque résultat (comme `TransparentFeature::submit`) :

```cpp
struct MesTransparents final : rd::RenderFeature
{
    std::string name() const override { return "mes-transparents"; }
    orosmo::core::Result<> declarePasses(rd::RenderGraphBuilder &builder) override;
    bool receivesTransparents() const noexcept override { return true; }
    orosmo::core::Result<> receiveTransparent(rd::SceneRenderer &scene, rd::Mesh &mesh, rd::BlendMode mode) override
    {
        auto info = scene.sceneDrawInfo();
        if (!info)
            return std::unexpected(info.error());
        // la tranche de l'image porte le bloc de transformation au GPU : à préparer avant de l'enregistrer
        if (auto prepared = mesh.prepareTransform(info->cameraOrigin); !prepared)
            return std::unexpected(prepared.error());
        auto slice = scene.recordModelSlice(mesh);
        if (!slice)
            return std::unexpected(slice.error());
        // garder `mesh` (sa géométrie, son matériau) et `*slice` (sa transformation) pour ses passes
        return {};
    }
};
```

Par défaut un transparent n'écrit aucune sortie auxiliaire (AOV : normales, identifiant, mouvement). Le deuxième champ de
`AovMaterial` les demande explicitement, par exemple pour la sélection à la souris :

```cpp
mesh.setAovMaterial({rd::BlendMode::kBlend, rd::AovSet{rd::Aov::kObjectId}});
```

## Limites

- `kMaskA2C` se comporte comme `kMask` : l'alpha-to-coverage demande le MSAA, que le moteur n'a pas (limite justifiée, G171). `kTransmission` ne réfracte qu'avec un
  `PbrMaterial` transmissif, et seulement la scène opaque : pas de réfraction entre deux verres ni à travers les transparents.
- OIT : seule la version pondérée existe (approchée : moyenne pondérée de plusieurs couches) ; pas de listes chaînées par
  pixel ni de version à moments. Les transparents de `drawMesh` n'y passent qu'avec une `TransparentFeature` ajoutée au renderer.
- Les foules (`CrowdRenderer`) n'écrivent pas de sorties auxiliaires (G1140) ; les objets instanciés en écrivent depuis
  M10 bis L10, comme un maillage seul.
- L'opacité et le seuil sont par objet, pas par texel ; les primitives glTF transparentes ne sont pas triées.

Détail et suivi : [État du projet](/projet/etat/).

## Voir aussi

- [Ombres des transparents](/guides/rendu-3d/ombres/)
- [Mélanger 2D et 3D](/guides/rendu-2d/melange-2d-3d/)
- [HDR et post-traitement](/guides/rendu-3d/post-traitement/)
