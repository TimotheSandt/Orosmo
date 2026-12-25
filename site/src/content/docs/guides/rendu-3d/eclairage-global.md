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
- **Captures** : pendant une mise à jour (voir plus bas), `probesPerFrame` sondes par image (8 par défaut) voient la scène en six vues de `captureResolution`²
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

## Quand les sondes se mettent à jour

Par défaut (`updateMode = rd::GiUpdateMode::kOnChange`, mode **hybride**), les sondes ne travaillent que lorsque quelque chose
change : une lumière ou l'ambiante, un objet capté qui bouge, change de matériau, de lueur ou d'émission, apparaît ou disparaît,
l'environnement de l'IBL, les réglages des ombres. Le moteur compare à chaque image un petit résumé de la scène (un nombre par
objet et par lumière, la caméra n'y entre pas). Après un changement, les sondes sont recapturées quelques-unes par image jusqu'à
ce que la lumière soit stable (`convergencePasses` captures par sonde ; 0, le défaut, le déduit de l'hystérésis), puis chaque
sonde de reflet une fois, et tout se rendort : **une scène immobile ne coûte plus aucune capture**. `kContinuous` recapture sans
fin (comportement d'avant). Les deux modes donnent la même image une fois la lumière stable.

Pendant une mise à jour, les sondes **proches de la caméra** passent d'abord (`prioritizeCamera`, vrai par défaut), celles devant
elle avant celles derrière, sans que les autres attendent trop : aucune sonde ne reste plus de `maxProbeAge` images (120, soit
2 s à 60 images/s) sans capture. L'ordre suit la caméra mais reste reproductible : même trajet, même résultat.

Le moteur ne voit pas tout : une texture ou un maillage réécrits sur place, l'ombre d'une foule d'instances. Après un tel
changement, appelez `gi->invalidate()`.

```cpp
rd::GiSettings settings;                        // kOnChange, priorité caméra, maxProbeAge 120
settings.updateMode = rd::GiUpdateMode::kContinuous;  // pour une scène qui bouge tout le temps
settings.maxProbeAge = 60;                      // retard borné à 1 s à 60 images/s
gi->setSettings(settings);
if (!gi->stats().updating) { /* rien n'est capturé */ }
```

## Plusieurs grilles

Depuis M10 bis, une scène peut avoir **jusqu'à 8 volumes** placés à la main (*Light Probe Group* d'Unity, plusieurs
*Irradiance Volume* dans Blender) et, en option, **jusqu'à 4 cascades** de sondes qui suivent la caméra (les cascades de
SDFGI dans Godot, les volumes qui « défilent » de DDGI). Les volumes couvrent la scène fixe : une grande boîte peu dense pour
la salle, une petite boîte serrée autour d'un endroit qui compte (un bureau, un couloir étroit). Les cascades donnent des
rebonds fins près du joueur partout où il va, même hors des boîtes.

```cpp
auto hall = gi->addVolume({.boxMin = {-8, 0, -8}, .boxMax = {8, 4, 8}, .spacing = 1.0f});    // la salle
auto desk = gi->addVolume({.boxMin = {-1, 0, -1}, .boxMax = {1, 1.5f, 1}, .spacing = 0.25f}); // le bureau, plus fin
gi->setCascades({.count = 3, .spacing = 0.5f, .scale = 2.0f, .probesPerAxis = 8});          // autour de la caméra
// plus tard : gi->removeVolume(*desk); gi->setCascades({});  (count 0 : éteintes)
```

**Qui l'emporte** là où les grilles se chevauchent : la **plus fine** (le plus petit écart entre sondes), puis la première
ajoutée à écart égal (les volumes avant les cascades). Au bord d'une grille, un **fondu sur une demi-cellule** passe à la
suivante, sans couture ; hors de toutes, l'ambiante comme avant. Une seule grille donne exactement l'image d'avant.

**Les cascades** : `count` boîtes cubiques de `probesPerAxis` sondes (4 à 16) centrées sur la caméra, la plus fine espacée de
`spacing`, chacune `scale` fois plus large que la précédente. Quand la caméra franchit une cellule, la cascade se décale d'une
cellule : les sondes déjà capturées restent, seules celles qui entrent sont capturées (deux fois), en priorité puisqu'elles
entourent la caméra. Elles sont **éteintes par défaut**, ne sont pas cuites et s'arrêtent quand des données précalculées sont
chargées (sauf `keepWithBakedData`) ; coupées, leurs sondes ne comptent plus dans la limite de 32 768.

**Budget** : toutes les grilles partagent le même `probesPerFrame` et la même priorité caméra. Ajouter ou retirer une grille
relit le GPU (quelques millisecondes) : à faire au chargement d'un niveau, pas à chaque image.

Avec l'API simple, `irradianceVolume` appelé avec **une autre boîte ajoute un volume** (la même boîte change son écart,
`spacing` 0 retire tout), et `probeCascades()` allume les cascades (leur nombre suit la qualité de
`enableGlobalIllumination` : 2, 3 ou 4) :

```cpp
void start() override
{
    irradianceVolume({-8, 0, -8}, {8, 4, 8}, 1.0f);     // la salle
    irradianceVolume({-1, 0, -1}, {1, 1.5f, 1}, 0.25f); // le bureau : un second volume, plus fin
    probeCascades();                                    // des sondes qui suivent la caméra
}
```

La démo les montre (après `make all-debug`) : `apps/demo/bin/debug/main --scene lighting --gi-volumes on --gi-cascades on`.

## Réglages

`rd::GiSettings` (par `create` ou `setSettings`) : `intensity`, `probesPerFrame` (1 à 64), `captureResolution` (4 à 64),
`hysteresis`, `normalBias` et `viewBias` (décalages qui évitent les taches, en part de la plus petite cellule),
`depthSharpness`, `dynamicUpdates` (faux : plus aucune capture, données chargées), `updateMode`, `convergencePasses`,
`prioritizeCamera`, `maxProbeAge` (1 à 65 535 images) ; pour les reflets : `reflectionSize`,
`reflectionMipLevels`, `reflectionCaptureResolution`, `reflectionSamples`, `reflectionProbesPerFrame` (0 ou 1).
`setEnabled(false)` éteint tout (image d'avant) ; `invalidate()` recapture tout ; `stats()` dit ce qui a été capturé
(`probesCaptured`, `updating`, `pendingProbes`, `largestProbeGap`, `wakeups`, `grids`, `probesScrolled`…).
`rd::GiCascadeSettings` (par `setCascades`) : `count` (0 à 4, 0 par défaut), `spacing`, `scale`, `probesPerAxis`,
`keepWithBakedData`.

## Sauvegarder et charger

Les données d'une grille ou d'une sonde de reflet, une à une (pour tout cuire en plusieurs rebonds et en un seul fichier, voir
[Éclairage précalculé](/guides/rendu-3d/eclairage-precalcule/)) :

```cpp
auto volume = gi->readVolumeData();                    // attend le GPU (le premier volume ; readVolumeData(id) pour un autre)
rd::saveIrradianceVolume("piece.ogiv", *volume);       // format « OGIV » v1
auto probe = gi->readReflectionProbe(probeId);
rd::saveReflectionProbe("piece-reflet.ogir", *probe);  // format « OGIR » v1

auto loaded = rd::loadIrradianceVolume("piece.ogiv");  // std::expected : fichier absent, tronqué, d'une autre version
gi->setVolumeData(*loaded);
```

## Coût

Mesuré sur Intel Arc (Mesa, release), 8 sondes × 6 vues × 16² et 6 objets : Vulkan, captures 0,21 ms, projection 0,65 ms, une
sonde de reflet 0,12 ms plus 0,7 à 1,4 ms de préfiltrage ; OpenGL, captures 4 à 6 ms. Le coût grandit avec le nombre
d'objets (chaque vue les redessine) et le budget de sondes par image, pas avec la taille de la grille. Il ne court que pendant
une mise à jour : scène immobile, **0 ms** (aucune passe de capture) en mode hybride.

## Limites

- Sondes fixes : un mur plus mince qu'environ un cinquième de l'écart laisse passer un peu de lumière.
- Seuls les objets dessinés un par un sont vus par les sondes (pas les instances, le rendu piloté par le GPU ni `heightPlane`) ;
  l'API simple dessine donc chaque forme seule quand l'éclairage global est demandé.
- Les sondes captent le diffus ; les rebonds arrivent en quelques images. Une grille neuve est au repos après 8 captures par
  sonde (environ 2 s pour 125 sondes à 8 par image et 60 images/s), un changement de lumière après 14 (environ 4 s) : il se
  fond en sept captures, sans saut visible, puis les rebonds se terminent.
- Les sondes gardent les ombres vues de la caméra de leur dernière mise à jour (cascades du soleil).
- 8 volumes et 4 cascades au plus, 32 768 sondes en tout ; les cascades ne sont pas cuites ; une caméra qui bouge sans cesse
  garde les cascades en mise à jour. 8 sondes de reflet au plus, une capturée par image, coutures légères entre les faces.
- Compute shaders exigés pour capturer (des données cuites se lisent sans eux) ; Metal non vérifié.

Détail et suivi : [État du projet](/projet/etat/).

## Voir aussi

- [Coût des effets](/guides/rendu-3d/cout-des-effets/)
- [Éclairage précalculé](/guides/rendu-3d/eclairage-precalcule/)
- [Environnement (IBL)](/guides/rendu-3d/environnement-ibl/)
- [Lumières](/guides/rendu-3d/lumieres/)
- [HDR et post-traitement](/guides/rendu-3d/post-traitement/)
