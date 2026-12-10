---
title: "Éclairage global par sondes"
description: "Faire rebondir la lumière (un sol blanc rosit près d'un mur rouge) avec une grille de sondes d'irradiance, et refléter la scène avec des sondes de reflet."
sidebar:
  order: 4.5
  label: Éclairage global
---

Les noms des variables (`device`, `renderer`…) et les chemins de ressources des extraits sont expliqués dans les [conventions des exemples](/demarrer/premiere-application/#conventions-des-exemples).

`rd::GiFeature` (M10) ajoute l'**éclairage global** dynamique, sans matériel de ray tracing : la lumière qui touche un objet
rebondit sur ce qui l'entoure. Un sol blanc près d'un mur rouge rosit, la lumière d'une lampe atteint les coins qu'elle ne voit
pas, un objet lumineux éclaire ses voisins. Deux outils, avec les noms des logiciels 3D :

- une **grille d'irradiance** (*Irradiance Volume* de Blender, *Light Probe Group* d'Unity, *Volumetric Lightmap* d'Unreal) :
  une boîte remplie de sondes régulièrement espacées. Chaque sonde regarde la scène dans six directions et retient la lumière
  qui lui arrive ; les objets dans la boîte reçoivent celle des sondes autour d'eux au lieu de l'ambiante ;
- des **sondes de reflet** (*Reflection Probe* d'Unity, *Reflection Cubemap* de Blender) : une image de toute la scène vue d'un
  point, floutée selon la rugosité ; ce qui brille dans leur boîte reflète la vraie pièce au lieu du ciel, même hors de l'écran.

Rien n'est ajouté sans demande, et sans grille ni sonde de reflet l'image ne change pas.

## Exemple minimal

```cpp
#include <orosmo/renderer/gi_feature.hpp>

auto gi = rd::GiFeature::create(context);                    // refusé (kUnsupported) sans compute shaders
if (!gi)
    return;
(*gi)->setVolume({.boxMin = {-4, 0, -4}, .boxMax = {4, 3, 4}, .spacing = 1.0f}); // 9 × 4 × 9 sondes
(*gi)->addReflectionProbe({.position = {0, 1.5f, 0}, .boxMin = {-4, 0, -4}, .boxMax = {4, 3, 4}});
renderer.addFeature(std::move(*gi));   // après ShadowFeature et IblFeature, avant SsrFeature
```

Avec la façade : `app.enableGlobalIllumination()` (puis `app.globalIllumination()->setVolume(...)`). Avec l'API simple :

```cpp
int main(int argc, char **argv)
{
    Game game("Pièce", argc, argv);
    game.enableGlobalIllumination(GlobalIlluminationQuality::Medium); // avant run : Low, Medium (défaut) ou High
    // ...
}

void start() override
{
    irradianceVolume({-4, 0, -4}, {4, 3, 4}, 1.0f);   // la pièce, une sonde par mètre
    reflectionProbe({0, 1.5f, 0}, {8, 3, 8});          // au centre, une boîte de 8 × 3 × 8 m
}
```

## Comment ça marche

- **Placement** : les sondes sont aux coins de cellules régulières, de `boxMin` à `boxMax`, l'écart réel ne dépassant jamais
  `spacing` ; même grille sur toutes les machines. 32 768 sondes au plus.
- **Captures** : à chaque image, `probesPerFrame` sondes (8 par défaut) voient la scène en six vues de `captureResolution`²
  pixels (16 par défaut) : le ciel (ambiante, environnement de l'IBL), puis les objets éclairés par les lumières (avec leurs
  ombres), par la grille de l'image précédente (rebonds multiples, qui s'ajoutent d'un passage à l'autre) et par leur émission.
  Une grille de N sondes est renouvelée en N / `probesPerFrame` images.
- **Stockage** : par sonde, l'irradiance en harmoniques sphériques d'ordre 2 (comme l'IBL) et les **moments de distance**
  (comme DDGI) dans une petite carte octaédrique. Une sonde n'éclaire un point que si elle le « voit » (test de Chebyshev) : la
  lumière ne passe pas à travers un mur épais.
- **Hystérésis** : chaque capture se mélange à l'ancienne valeur (`hysteresis` 0,85 : 85 % gardés) ; la lumière suit ce qui
  bouge en quelques passages, sans scintiller.
- **Lecture** : les matériaux par défaut et PBR remplacent leur ambiante (et le diffus de l'IBL) par la grille dans la boîte,
  avec un fondu sur une demi-cellule au-delà. Les sondes de reflet remplacent le reflet de l'IBL dans leur boîte (avec une
  correction de parallaxe) ; les [réflexions écran](/guides/rendu-3d/post-traitement/) s'en servent pour les rayons perdus.

## Réglages

`rd::GiSettings` (par `create` ou `setSettings`) : `intensity`, `probesPerFrame` (1 à 64), `captureResolution` (4 à 64),
`hysteresis`, `normalBias` et `viewBias` (décalages qui évitent les taches, en part de la plus petite cellule),
`depthSharpness`, `dynamicUpdates` (faux : plus aucune capture, données chargées) ; pour les reflets : `reflectionSize`,
`reflectionMipLevels`, `reflectionCaptureResolution`, `reflectionSamples`, `reflectionProbesPerFrame` (0 ou 1).
`setEnabled(false)` éteint tout (image d'avant) ; `invalidate()` recapture tout ; `stats()` dit ce qui a été capturé.

## Sauvegarder et charger

Les données d'une grille ou d'une sonde de reflet, une à une (pour tout cuire en plusieurs rebonds et en un seul fichier, voir
[Éclairage précalculé](/guides/rendu-3d/eclairage-precalcule/)) :

```cpp
auto volume = gi->readVolumeData();                    // attend le GPU
rd::saveIrradianceVolume("piece.ogiv", *volume);       // format « OGIV » v1
auto probe = gi->readReflectionProbe(probeId);
rd::saveReflectionProbe("piece-reflet.ogir", *probe);  // format « OGIR » v1

auto loaded = rd::loadIrradianceVolume("piece.ogiv");  // std::expected : fichier absent, tronqué, d'une autre version
gi->setVolumeData(*loaded);
```

## Coût

Mesuré sur Intel Arc (Mesa, release), 8 sondes × 6 vues × 16² et 6 objets : Vulkan, captures 0,21 ms, projection 0,65 ms, une
sonde de reflet 0,12 ms plus 0,7 à 1,4 ms de préfiltrage ; OpenGL, captures 4 à 6 ms. Le coût grandit avec le nombre
d'objets (chaque vue les redessine) et le budget de sondes par image, pas avec la taille de la grille.

## Limites

- Sondes fixes : un mur plus mince qu'environ un cinquième de l'écart laisse passer un peu de lumière.
- Seuls les objets dessinés un par un sont vus par les sondes (pas les instances, le rendu piloté par le GPU ni `heightPlane`) ;
  l'API simple dessine donc chaque forme seule quand l'éclairage global est demandé.
- Les sondes captent le diffus ; les rebonds arrivent en quelques images.
- Une grille à la fois ; 8 sondes de reflet au plus, une capturée par image, coutures légères entre les faces.
- Compute shaders exigés pour capturer (des données cuites se lisent sans eux) ; Metal non vérifié.

Détail et suivi : [État du projet](/projet/etat/).

## Voir aussi

- [Éclairage précalculé](/guides/rendu-3d/eclairage-precalcule/)
- [Environnement (IBL)](/guides/rendu-3d/environnement-ibl/)
- [Lumières](/guides/rendu-3d/lumieres/)
- [HDR et post-traitement](/guides/rendu-3d/post-traitement/)
