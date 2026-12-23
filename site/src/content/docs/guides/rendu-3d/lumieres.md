---
title: "Lumières et forward+"
description: "Ajouter des lumières ambiante, directionnelle, ponctuelles, projecteurs et lumières de surface (rectangle, disque), puis passer au forward+ clusterisé quand il y en a beaucoup."
sidebar:
  order: 3
  label: Lumières
---

Les noms des variables (`device`, `renderer`…) et les chemins de ressources des extraits sont expliqués dans les [conventions des exemples](/demarrer/premiere-application/#conventions-des-exemples).

Les lumières vivent dans un `rd::LightManager`, qui les range dans un tampon de stockage lu par les shaders. Le
`SceneRenderer` le lit par un pointeur donné à `setLights`. Par défaut chaque fragment parcourt toutes les lumières
(forward) ; avec beaucoup de lumières ponctuelles, le forward+ ne lui donne que celles de son cluster.

Les exemples suivent les noms de [Dessiner une scène](/guides/rendu-3d/scene/#noms-utilisés-dans-les-exemples) (`device`, `renderer`, `shaders`, `pipelines`, `shaderDir`, `lights`).

## Exemple minimal

```cpp
auto lightsResult = rd::LightManager::create(device);    // capacité initiale 16, le tampon grandit au besoin
if (!lightsResult) { /* erreur */ }
rd::LightManager &lights = *lightsResult;
lights.setAmbientLight({1.0f, 1.0f, 1.0f}, 0.35f);
lights.addLight(rd::directionalLight({0.6f, 0.8f, 0.5f} /* VERS la lumière */, {1.0f, 0.96f, 0.9f}, 0.85f));
lights.addLight(rd::pointLight({2.0f, 1.0f, 0.0f}, {1.0f, 0.5f, 0.2f}, 0.8f, 2.0f, 0.5f));
lights.addLight(rd::spotLight({0.0f, 4.0f, 0.0f}, {0.0f, -1.0f, 0.0f} /* sens du faisceau */, {0.2f, 1.0f, 0.3f}, 1.0f,
                               std::cos(glm::radians(25.0f)), std::cos(glm::radians(18.0f)), 0.1f, 0.1f));
if (auto r = lights.upload(); !r) { /* erreur */ }       // sans upload, le GPU garde l'ancien contenu
renderer.setLights(&lights);                              // pointeur gardé : `lights` doit vivre plus longtemps
```

La lumière directionnelle est celle du gabarit `orosmo init`
([`tools/engine-sdk/template/src/main.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/tools/engine-sdk/template/src/main.cpp)) ;
les deux autres sont adaptées de [`tests/renderer/forward_plus_tests.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/tests/renderer/forward_plus_tests.cpp).

## Fabriques à descripteur (depuis M8)

Une seule convention, et des unités lisibles : `direction` est toujours le sens de **propagation** de la lumière (du soleil
vers le sol, du projecteur vers ce qu'il éclaire), la portée en mètres remplace les coefficients d'atténuation, les angles
du projecteur sont des demi-angles en degrés. Les champs omis prennent leur valeur par défaut (blanc, intensité 1, portée
10 m, cône de 30° et 25°).

```cpp
lights.addLight(rd::directionalLight({.direction = {-0.6f, -0.8f, -0.5f}, .color = {1.0f, 0.96f, 0.9f}, .intensity = 0.85f}));
lights.addLight(rd::pointLight({.position = {2.0f, 1.0f, 0.0f}, .color = {1.0f, 0.5f, 0.2f}, .intensity = 0.8f, .range = 4.0f}));
lights.addLight(rd::spotLight({.position = {0.0f, 4.0f, 0.0f}, .direction = {0.0f, -1.0f, 0.0f}, .range = 8.0f,
                               .outerAngleDegrees = 25.0f, .innerAngleDegrees = 18.0f}));
```

Elles rendent une `Light` ordinaire : la même lumière que l'ancienne fabrique aux valeurs équivalentes, donc la même image
(test `A75.10 descriptor light factories give the same image…`). La portée donne une atténuation en carré inverse
(`a = (crête / (1/256) − 1) / portée²`, `b = 0`), ramenée à zéro à la portée ; une portée infinie veut dire « sans
atténuation ». La portée est le seuil où la lumière devient invisible : à mi-portée il n'en reste déjà que quelques pour
cent, donc une lampe qui doit éclairer franchement à 5 m demande une portée bien plus grande (ou plus d'intensité). `rd::lightDirection(light)` rend le sens de propagation quel que soit le type. Les fabriques d'origine
ci-dessous restent disponibles.

## Lumières de surface : rectangle et disque (depuis M10)

Un plafonnier, un écran, une fenêtre : la lumière vient d'une surface, pas d'un point, et les reflets en prennent la
forme. Deux formes : le rectangle et le disque.

```cpp
#include <orosmo/renderer/area_light.hpp>

lights.addLight(rd::rectLight({.position = {0.0f, 2.8f, 0.0f},     // centre
                               .direction = {0.0f, -1.0f, 0.0f},    // où va la lumière : la normale de la face qui éclaire
                               .widthAxis = {1.0f, 0.0f, 0.0f},     // sens de la largeur
                               .width = 2.0f, .height = 0.6f,       // mètres
                               .color = {1.0f, 0.95f, 0.85f}, .intensity = 3.0f, .range = 12.0f}));
lights.addLight(rd::diskLight({.position = {3.0f, 2.5f, 0.0f}, .direction = {0.0f, -1.0f, 0.0f}, .radius = 0.4f,
                               .intensity = 4.0f, .twoSided = false}));
```

- **Intensité** : celle d'un soleil. Une lumière de surface qui remplirait tout le ciel éclairerait une surface blanche mate
  comme `directionalLight` de même intensité au zénith ; une lumière plus petite ou plus loin éclaire en proportion de la
  part du ciel qu'elle couvre (son *facteur de forme*, entre 0 et 1). Agrandir la lumière éclaire donc davantage.
- **Une face** par défaut : rien derrière elle ; `.twoSided = true` éclaire des deux côtés.
- **Portée** : mesurée depuis la surface ; au-delà, la lumière n'apporte rien et le forward+ l'écarte des clusters (sphère
  de la portée autour de la lumière, et pour une lumière à une face, seulement devant elle).
- **Ombres** : avec le plugin d'ombres, celle d'un projecteur placé au centre, ouvert à 75° de l'axe. C'est une
  approximation : bord net, rien hors de ce cône ni derrière une lumière double face.
- **Coût** : une lampe sans ombre (`shadowMode` à `kNone`) coûte nettement moins. Si aucune lumière de surface de la scène n'a d'ombre, le
  shader les calcule à part, avant l'éclairage global et les ombres ; une seule lampe ombrée les ramène toutes dans la boucle commune.

Le calcul suit les *Linearly Transformed Cosines* (Heitz et al., 2016) : près de la lampe, le diffus est exact (facteur de forme
du polygone) ; au-delà d'environ trois fois sa demi-diagonale, un développement autour de son centre le remplace, à 1e-4 près pour un
facteur de forme de 0 à 1. Le reflet GGX utilise une table précalculée (`kLtcTable`, 32 × 32, générée par `tools/ltc_fit.py`). Un disque
est intégré comme un polygone de 16 côtés de même aire. Les deux programmes de maillage (`mesh.frag`, `mesh_pbr.frag`) les
rendent, en forward comme en forward+, sous Vulkan et OpenGL ; voir
[`tests/renderer/area_light_tests.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/tests/renderer/area_light_tests.cpp),
qui compare un plan éclairé par un rectangle au facteur de forme analytique.

## Objets lumineux qui éclairent (depuis M10)

Un objet qui luit (lueur `Mesh::setGlow`, émission d'un matériau PBR) peut éclairer les autres. Avec la façade d'application,
c'est un champ du composant :

```cpp
app::MeshRenderer lampe;                       // un maillage qui luit (glow), dessiné seul (kSingle)
lampe.glow = {3.0f, 2.4f, 1.6f, 0.0f};
lampe.emissiveLighting = true;                       // sa lueur éclaire les autres objets
lampe.emissiveShape = rd::GlowShape::kBox;         // la forme que ses lumières imitent (kAuto : d'après sa boîte et son aire)
```

`SceneRenderSystem` refait ces lumières à chaque `update` et les ajoute après celles des `LightComponent`. Sans la façade, la
conversion est une fonction pure :

```cpp
#include <orosmo/renderer/glow_light.hpp>

std::vector<rd::GlowSource> sources{{.shape = rd::GlowShape::kPlane, .transform = placement, .bounds = mesh.localBounds(),
                                     .emission = {3.0f, 3.0f, 3.0f}, .twoSided = true}};
std::vector<rd::Light> lumieres;
rd::GlowLightStats stats = rd::glowLights(sources, rd::kDefaultGlowLightBudget, lumieres);   // puis lights.addLights(lumieres)
```

- **Formes** : un plan ou un disque devient une lumière de surface par face qui émet, un cube une par face (tournées vers
  l'extérieur) ; une sphère, une ponctuelle de même aire en son centre (une sphère lambertienne éclaire exactement comme un point
  en son centre, en r² / d²) ; un autre maillage, un rectangle à deux faces s'il est plat, sinon une ponctuelle de même aire
  (`Mesh::localArea`) au centre de sa boîte.
- **Intensité** : l'émission (couleur × force) est l'intensité des lumières de surface : une surface blanche reçoit
  émission × facteur de forme. Une carte d'émission compte par sa couleur moyenne (`Texture::average`, formats RGBA8).
- **Pas d'auto-éclairage** : chaque lumière de surface n'éclaire que devant elle et est posée un peu devant la face qu'elle
  remplace ; l'objet est donc derrière toutes ses lumières. Ces lumières ne projettent pas d'ombre.
- **Dans l'ombre des autres lumières** : les ombres du soleil ou d'une lampe n'arrêtent pas la lumière d'un objet lumineux.
  L'ombre que le soleil donne de l'objet, sur le sol à côté de lui, reçoit donc sa lumière, autant que s'il n'y avait pas de
  soleil ; elle s'ajoute aussi au sol au soleil. Cette ombre reste visible tant que l'objet éclaire moins que le soleil à cet
  endroit, comme en vrai : il ne lui manque que le soleil. Dans la démo (`--scene lighting`), le cube orange fait passer le sol
  de son ombre d'une luminance de 44 à 94 (sur 255), le sol au soleil juste à côté de 133 à 163. Pour qu'elle s'efface, il faut
  une lueur plus forte que le soleil (`Glow` : force) ou un soleil plus faible.
- **Budget** : `glowLights` donne d'abord une lumière à chaque objet, du plus puissant au moins puissant, puis leur forme
  complète si le budget le permet, sinon une ponctuelle ; au-delà, plus rien (`GlowLightStats::reduced`, `dropped`).
  `SceneRenderSystem::setEmissiveLightBudget` règle ce budget (32 par défaut).
- **Un cube coûte une lumière** : ses six rectangles comptent dans le budget, mais le tampon du GPU les réunit en un pavé, et un pixel ne
  calcule que les faces tournées vers lui (trois au plus).

Voir [`tests/renderer/glow_light_tests.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/tests/renderer/glow_light_tests.cpp)
(apport nul sur les faces de l'objet, facteur de forme et r² / d²).

## Sens des champs, type par type

Avec les fabriques d'origine (et dans le champ `Light::direction`), `direction` n'a pas le même sens selon le type : c'est
le piège le plus courant, que les fabriques à descripteur évitent.

| Type (`LightType`) | Fabrique | `direction` | Autres champs |
|---|---|---|---|
| `kAmbient` | `ambientLight(couleur, force)` ou `setAmbientLight` | inutilisé | couleur × force partout. |
| `kDirectional` | `directionalLight(direction, couleur, force)` | de la surface **vers** la lumière : `{0, 1, 0}` = soleil au zénith | aucun. |
| `kPoint` | `pointLight(position, couleur, force, a, b)` | inutilisé | `position` en coordonnées monde ; atténuation `a`, `b`. |
| `kSpot` | `spotLight(position, direction, couleur, force, outerCone, innerCone, a, b)` | sens du **faisceau**, de la lumière vers la scène : `{0, -1, 0}` éclaire vers le bas | cônes en **cosinus**, atténuation `a`, `b`. |
| `kRect`, `kDisk` | `rectLight(desc)`, `diskLight(desc)` (`area_light.hpp`) | normale de la face qui **éclaire** (sens de propagation) | `axis` (sens de la largeur), `halfWidth`, `halfHeight` (disque : rayon), `twoSided` ; la portée est codée dans `a`, comme une ponctuelle. |

Unités et formules :

- l'atténuation vaut `1 / (a d² + b d + 1)` ; ce sont des coefficients, pas une portée en mètres. La portée est calculée :
  là où `couleur × force × 1,5 × atténuation` tombe sous 1/256 (`rd::lightRange(light)` donne cette distance) ; au-delà, la
  lumière n'apporte rien ;
- `outerCone` et `innerCone` sont des cosinus d'angles (`std::cos(glm::radians(deg))`), donc `outerCone < innerCone` :
  pleine lumière dans le cône intérieur, rien hors du cône extérieur, transition linéaire entre les deux ;
- `a = b = 0` : aucune atténuation, portée maximale (`rd::kLightMaxRange`).

Les champs `mobility` et `shadowMode` de `Light` servent aux [ombres](/guides/rendu-3d/ombres/) ; par défaut une lumière
ne projette pas d'ombre.

## Modifier une lumière

On ne modifie une lumière existante que par `setLight(index, light)`, puis `upload()`. `light(i)` et `lights()` sont en
lecture seule : changer une copie ne change rien au GPU.

```cpp
rd::Light sun = rd::directionalLight(sunDirection, sunColor, sunIntensity);
if (auto r = lights.setLight(0, sun); !r) { /* kOutOfRange : index périmé */ }
if (auto r = lights.upload(); !r) { /* erreur */ }
```

Adapté de `DemoScene::syncLights` ([`apps/demo/src/scene/demo_scene.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/apps/demo/src/scene/demo_scene.cpp)).
Autres appels : `addLights(vector)`, `removeLight(index)`, `removeLight(light)` (premier élément égal), `resetAmbientLight()`.

## Passer au forward+

Le forward+ ajoute une pré-passe de profondeur et une passe compute qui range les lumières par cluster (cases de l'écran ×
tranches de profondeur). Les maillages doivent être compilés avec `rd::forwardPlusDefines()`.

```cpp
bool forwardPlus = false;
auto enabled = rd::enableForwardPlus(renderer, device, shaders, pipelines, shaderDir);
if (enabled) forwardPlus = true;                 // plugin enregistré, pré-passe activée
else { /* kUnsupported : pas de compute ; on reste en forward */ }

// Ensuite seulement, compiler le programme de maillage :
std::vector<rd::Define> defines = forwardPlus ? rd::forwardPlusDefines() : std::vector<rd::Define>{};
auto program = shaders.loadGraphics(shaderDir / "mesh.vert", shaderDir / "mesh.frag", defines);
```

Adapté de `Game::init` ([`apps/demo/src/demo_game/game.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/apps/demo/src/demo_game/game.cpp)).
Pour les matériaux PBR, passez `rd::forwardPlusDefines()` en macros en plus de `PbrShaderCache::program`.
`rd::disableForwardPlus(renderer)` retire le plugin et la pré-passe ; les maillages doivent alors reprendre le programme sans
ces macros. Le forward et le forward+ donnent la même image tant que les budgets ne sont pas dépassés.

| Option (`ForwardPlusSettings`) | Type | Défaut | Effet |
|---|---|---|---|
| `gridX`, `gridY` | `uint32_t` | `16`, `9` | Cases de l'écran (en NDC, indépendantes de la résolution). |
| `gridZ` | `uint32_t` | `24` | Tranches de profondeur, exponentielles. |
| `maxLightsPerCluster` | `uint32_t` | `128` | Lumières listées par cluster ; les suivantes sont ignorées (les lumières de surface sont en fin de liste : elles manquent en premier). |
| `maxLights` | `uint32_t` | `65536` | Lumières examinées parmi celles qui éclairent, dans l'ordre du tampon, celles de surface en dernier. |
| `nearDepth` | `float` | `0.1` | Début de la tranche 1 (m). |
| `farDepth` | `float` | `500` | Fin de l'avant-dernière tranche ; la dernière va à l'infini. |

Les réglages se passent à `enableForwardPlus(..., settings)` ou plus tard à `ForwardPlusLighting::setSettings` (refusés si
invalides). Debug : `rd::forwardPlusDefines(true)` peint chaque fragment selon le nombre de lumières de son cluster
(magenta : débordement) ; `readClusterStats()` donne les mêmes chiffres côté CPU (lecture lente).

## Combien de lumières

Mesure de M5 avec 1000 lumières ponctuelles (debug -O1, GPU Intel), passe `scene` : forward 93,6 ms, forward+ 5,7 ms sous
OpenGL ; 37,5 ms puis 2,9 ms sous Vulkan (`docs/releases/M5.md`). Pour le reproduire :

```bash
apps/demo/bin/debug/main --lighting forwardplus --lights 1000
```

`--lights N` place N lumières ponctuelles déterministes ; sans `--lighting forwardplus`, la démo reste en forward.

## Limites

- Dans les clusters, un projecteur est traité comme une sphère (plus large que son cône).
- Lumières de surface : ombre approchée (projecteur au centre), disque intégré comme un polygone de 16 côtés, reflets des
  matériaux simples approchés, coût non mesuré (G910 à G915).
- Objets lumineux : lumières sans ombre, maillages quelconques approchés par une ponctuelle, motif d'une carte d'émission
  perdu, budget de 32 lumières (G930 à G934) ; l'ombre que leur donnent les autres lumières reste visible si leur lueur est
  plus faible que ces lumières (comportement juste, G1301).
- La première lumière de surface (ou le premier objet lumineux) ajoutée en cours de partie fait recompiler les programmes de maillage :
  tant qu'il n'y en a pas, leur calcul n'y est pas. Une image longue (190 à 320 ms mesurés) la première fois sur une machine, rien de visible ensuite. `renderer.keepAreaLights()` avant la première image l'évite (G1425).
- Pas d'éclairage précalculé (lightmaps).
- En forward+ : un seul `LightManager` par image, et les dessins externes (`drawCustom`, objets instanciés) ne passent pas
  par la pré-passe et lisent toutes les lumières.
- Forward et forward+ peuvent différer d'un pixel sur la démo (effet de la pré-passe de profondeur).

Détail et suivi : [État du projet](/projet/etat/).

## Voir aussi

- [Coût des effets](/guides/rendu-3d/cout-des-effets/)
- [Ombres](/guides/rendu-3d/ombres/)
- [Éclairage d'environnement et sondes](/guides/rendu-3d/environnement-ibl/)
- [Options de la démo](/reference/options-demo/)
