---
title: "Anticrénelage"
description: "Choisir FXAA, SMAA ou TAA, les enregistrer dans le bon ordre et connaître leurs contraintes ; échelle de rendu."
sidebar:
  order: 8
  label: Anticrénelage
---

Les noms des variables (`device`, `renderer`…) et les chemins de ressources des extraits sont expliqués dans les [conventions des exemples](/demarrer/premiere-application/#conventions-des-exemples).

Trois techniques sont des plugins du graphe, comme les post-traitements : FXAA et SMAA lissent les contours de l'image
affichée, le TAA accumule les images successives grâce à un léger décalage de la caméra (jitter) et aux vecteurs de
mouvement. Une seule est active à la fois, choisie par `rd::AntiAliasing::select`.

Les exemples suivent les noms de [Dessiner une scène](/guides/rendu-3d/scene/#noms-utilisés-dans-les-exemples) (`device`, `renderer`, `shaders`, `pipelines`, `shaderDir`, `lights`).

## Exemple minimal

FXAA ou SMAA seuls :

```cpp
auto context = rd::PostContext::create(device, shaders, pipelines, shaderDir);
if (!context) { /* erreur */ }
auto edge = rd::addEdgeAntiAliasing(renderer, *context);   // FXAA et SMAA enregistrés, désactivés
if (!edge) { /* erreur */ }
rd::AntiAliasing aa = *edge;
if (auto r = aa.select(rd::AntiAliasingMode::kSmaa); !r) { /* erreur */ }   // ou kFxaa, kNone
```

Dans la démo :

```bash
apps/demo/bin/debug/main --aa smaa          # none (défaut), fxaa, smaa ou taa ; combinable avec --post
```

## Ordre d'enregistrement

Le TAA travaille sur la scène HDR, avant l'exposition et le tonemapping ; FXAA et SMAA travaillent sur les valeurs
affichées, après. L'ordre des passes étant l'ordre d'enregistrement :

1. plugins de la scène (ombres, transparents, 2D dans le monde) ;
2. `addTemporalAntiAliasing` ;
3. `addPostEffects` ;
4. `addEdgeAntiAliasing` ;
5. superpositions (interface).

```cpp
auto context = rd::PostContext::create(device, shaders, pipelines, shaderDir);
if (!context) return std::unexpected(context.error());
auto taa = rd::addTemporalAntiAliasing(renderer, *context);        // après les plugins de la scène
if (!taa) return std::unexpected(taa.error());
auto fx = rd::addPostEffects(renderer, device, shaders, pipelines, shaderDir);
if (!fx) return std::unexpected(fx.error());
auto edge = rd::addEdgeAntiAliasing(renderer, *context);
if (!edge) return std::unexpected(edge.error());
rd::AntiAliasing aa = *edge;
aa.taa = *taa;
if (auto r = aa.select(rd::AntiAliasingMode::kTaa); !r) return r;
```

Source : `src/renderer/README.md` (§ Anticrénelage) et `Game::createPostEffects`
([`apps/demo/src/demo_game/game.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/apps/demo/src/demo_game/game.cpp)).
`select` renvoie `kUnsupported` si la technique demandée n'est pas enregistrée.

## TAA : sorties auxiliaires et programmes

Le TAA lit deux sorties auxiliaires (AOV) de la scène : le mouvement (`Aov::kMotion`) et la profondeur linéaire
(`Aov::kLinearDepth`). Les programmes de maillage doivent les écrire, donc être compilés avec `aovShaderDefines()` une fois
ces AOV connus du renderer. Deux façons :

- enregistrer le TAA d'abord, puis compiler les programmes (le plugin les exige par `requiredAovs`, même désactivé) ;
- ou, comme la démo, déclarer les AOV avant de compiler, puis enregistrer le TAA plus tard :

```cpp
for (const rd::Aov aov : rd::AovSet{rd::Aov::kMotion, rd::Aov::kLinearDepth}.list())
    if (auto r = renderer.declareAov(aov); !r) { /* kUnsupported : pas assez de cibles */ }
auto program = shaders.loadGraphics(shaderDir / "mesh.vert", shaderDir / "mesh.frag", renderer.aovShaderDefines());
```

:::caution
Un objet qui n'écrit pas l'AOV de mouvement (transparent qui ne le demande pas, foule `CrowdRenderer`) prend le
mouvement de ce qui est derrière lui et peut laisser une traînée. Les objets instanciés et pilotés par le GPU l'écrivent
depuis M10 bis L10 : la démo accepte `--aa taa` avec `--instances`.
:::

Le jitter est la suite de Halton(2, 3) du `SceneRenderer`, appliquée seulement quand le TAA est actif (16 positions,
`setJitterSequenceLength`). Après une coupure de scène ou une téléportation, appelez `taa->resetHistory()` ; c'est fait
tout seul à la première image, après un changement de taille et après une image où le plugin était désactivé.

## Réglages

| Option (`FxaaSettings`) | Type | Défaut | Effet |
|---|---|---|---|
| `edgeThreshold` | `float` | `0.125` | Contraste local minimal (relatif à la luminance maximale du voisinage). |
| `edgeThresholdMin` | `float` | `0.0312` | Contraste minimal absolu (zones sombres). |
| `subpixel` | `float` | `0.75` | Force du lissage sous-pixel ; 0 : aucun. |

| Option (`SmaaSettings`) | Type | Défaut | Effet |
|---|---|---|---|
| `threshold` | `float` | `0.1` | Contraste de luminance minimal d'un contour. |
| `localContrastFactor` | `float` | `2` | Ignore un contour plus faible que (contraste voisin maximal / facteur). |
| `maxSearchSteps` | `uint32_t` | `16` | Texels cherchés de chaque côté le long d'un contour, 1 à 64. |
| `maxDiagonalSearchSteps` | `uint32_t` | `8` | Pixels cherchés de chaque côté le long d'une diagonale ; 0 : pas de détection des diagonales (au plus 20). |
| `cornerRounding` | `float` | `0.25` | Part du lissage gardée sur un vrai coin (SMAA_CORNER_ROUNDING / 100) ; 1 : coins lissés comme des lignes. |
| `predication` | `bool` | `false` | Seuil guidé par la profondeur (predicated thresholding) ; demande `renderer.setDepthAsTextureEnabled(true)`, sinon ignoré. |
| `predicationThreshold` | `float` | `0.01` | Écart relatif de profondeur qui fait un contour géométrique. |
| `predicationScale` | `float` | `2` | Seuil hors contour géométrique : `threshold × predicationScale`. |
| `predicationStrength` | `float` | `0.4` | Sur un contour géométrique : seuil × `predicationScale` × (1 - `predicationStrength`). |
| `onOutput` | `bool` | `false` | Vrai, et dernier effet de l'image : corrige sur place l'image déjà affichable, seulement là où il y a un contour. Moins cher ; un contour dont le contraste tombe juste au seuil peut basculer. |

| Option (`TaaSettings`) | Type | Défaut | Effet |
|---|---|---|---|
| `maxAccumulatedFrames` | `uint32_t` | `12` | Images accumulées au plus (poids minimal 1 / N), 2 à 64. |
| `clipGamma` | `float` | `1` | Écrêtage de l'historique : moyenne ± gamma × écart type du voisinage. |
| `clampHistory` | `bool` | `true` | Faux : aucun écrêtage (debug). |
| `depthTolerance` | `float` | `0.1` | Écart relatif de profondeur toléré avant de rejeter l'historique. |
| `motionTolerancePixels` | `float` | `2` | Écart de mouvement (pixels) au-delà duquel l'historique est rejeté progressivement. |
| `sceneDepth` | `bool` | `false` | Vrai : lit la profondeur de la scène au lieu de l'AOV `kLinearDepth`, qui n'est plus demandé. Un peu moins cher ; l'image change dans une foule, que l'AOV ne voit pas. À régler avant de charger les programmes de maillage. Démo : `--taa-scene-depth on`. |
| `stableClip` | `bool` | `false` | Vrai : l'arrondi de l'historique ne trouble plus l'écrêtage. Bords mieux lissés, un peu moins cher sur les surfaces unies ; des pixels de bord changent. Démo : `--taa-stable-clip on`. |

Chaque plugin expose `settings()` en référence : `aa.smaa->settings().threshold = 0.05f;`.

## Échelle de rendu

`renderer.setRenderScale(0.5f)` rend la scène à la moitié de la taille de sortie, puis l'agrandit par le mode de mise à
l'échelle actif. Deux modes sont fournis : `rd::BilinearBlitUpscaleMode` (`"bilinear-blit"`, actif par défaut), une copie
bilinéaire, `rd::Fsr1UpscaleMode` (`"fsr1"`, [plus bas](#fsr1--agrandissement-plus-net)) et `rd::TaauUpscaleMode`
(`"taau"`, [plus bas](#taau--agrandissement-temporel)). Les effets et l'anticrénelage s'exécutent à la résolution de rendu,
avant l'agrandissement.

`IUpscaleMode` et `IAdvancedUpscaleMode` permettent d'écrire son propre mode (`registerUpscaleMode`,
`setActiveUpscaleMode(nom)`).

### Résolution dynamique

`rd::DynamicResolution` (M10 bis L4, `orosmo/renderer/dynamic_resolution.hpp`) règle l'échelle de rendu toute seule pour tenir
un budget de temps GPU par image : quand une image coûte trop cher, la scène est rendue plus petite, puis agrandie à la taille
de l'écran ; quand il reste de la marge, l'échelle remonte. Il est désactivé par défaut. Les noms viennent d'Unreal et d'Unity.

```cpp
auto dynamic = rd::DynamicResolution::create({.targetFrameTimeMs = 16.6f, .minScale = 0.5f, .maxScale = 1.0f});
if (!dynamic) { /* réglage hors bornes : dynamic.error() (kInvalidArgument) */ }
if (auto timer = dynamic->attachGpuTimer(device); !timer)
{
    // kUnsupported : pas de minuteries GPU sur ce périphérique ; donner soi-même un temps par image à dynamic->update(ms)
}
dynamic->setEnabled(true);

// Chaque image, autour du renderer :
dynamic->beginFrame(renderer, *encoder);   // lit les mesures terminées et pose l'échelle
(void)renderer.beginFrame(*encoder);
// ... dessins ...
(void)renderer.endFrame(output);
dynamic->endFrame(*encoder);               // fin de la mesure de cette image
```

| Option (`DynamicResolutionSettings`) | Type | Défaut | Effet |
|---|---|---|---|
| `targetFrameTimeMs` | `float` | `16.67` | Budget de temps GPU d'une image (ms). |
| `minScale` / `maxScale` | `float` | `0.5` / `1` | Bornes de l'échelle de rendu par axe, dans `(0, 1]`. |
| `scaleStep` | `float` | `0.05` | Écart entre deux échelles permises, 0,01 à 1. |
| `historyFrames` | `uint32_t` | `8` | Nombre d'images moyennées avant de décider. |
| `headroom` | `float` | `0.1` | Marge : l'échelle ne remonte que sous budget × (1 − marge), 0 à 0,5. |
| `cooldownFrames` | `uint32_t` | `3` | Mesures ignorées après un changement (elles décrivent encore l'ancienne échelle). |
| `maxStepsDown` / `maxStepsUp` | `uint32_t` | `4` / `1` | Pas franchis au plus par décision : descente rapide, remontée prudente. |

Pourquoi l'image ne « pompe » pas : la décision porte sur une moyenne de plusieurs images, il faut sortir d'une bande autour du
budget pour changer, et chaque changement est suivi d'une pause. Le calcul ne dépend que des temps donnés : mêmes temps, mêmes
échelles. À l'échelle 1, l'image est exactement celle d'un rendu sans contrôleur. L'agrandissement est par défaut une copie
bilinéaire ; FSR1 ou le TAAU (ci-dessous) la remplacent si l'application le demande. L'historique du TAA repart à chaque
changement d'échelle ; celui du TAAU, gardé à la taille de l'écran, traverse les changements d'échelle.

### Dans l'API simple et la démo

Sans écrire de boucle (REN-20) :

```cpp
game.setUpscaler(Upscaler::Fsr1, 0.75f);   // scène rendue aux trois quarts, agrandie par FSR1 ; Bilinear par défaut
game.setUpscaler(Upscaler::Taau, 0.5f);    // TAAU, avant run (les formes écrivent leur mouvement)
game.setDynamicResolution(16.6f);          // l'échelle suit le temps GPU (de 0,5 à 1) ; disableDynamicResolution()
game.setDynamicResolution(8.0f, 0.7f);     // budget de 8 ms, jamais sous 70 %
```

Rien ne change sans appel : `Upscaler::Bilinear` à l'échelle 1 donne l'image d'avant. L'échelle va de 0,25 à 1, le budget de
0 à 1000 ms (exclu, puis inclus) ; hors bornes, l'appel est refusé avec un message. Avec la résolution dynamique allumée,
l'échelle de `setUpscaler` est remplacée par la sienne, et revient quand on l'éteint ; l'agrandissement reste celui de
`setUpscaler`. Sans minuteries GPU, le contrôleur lit le temps de l'image entière. Une `app::Application` a les mêmes
réglages (`setUpscaler`, `setDynamicResolution`), et tout jeu accepte `--upscale bilinear|fsr1|taau`, `--render-scale S` et
`--dynamic-resolution MS`, qui l'emportent sur ses réglages. Démo : `--upscale`, `--render-scale` et
`--dynamic-resolution 16.6` ([Options de la démo](/reference/options-demo/#rendu)) ; la résolution dynamique y pilote
l'échelle du menu de la scène.

### FSR1 : agrandissement plus net

AMD FidelityFX Super Resolution 1 (FSR1, M10 bis L4b) agrandit l'image en deux passes, à la place de la copie bilinéaire :

- **EASU** (Edge Adaptive Spatial Upsampling) : un filtre de Lanczos approché qui s'oriente et s'étire le long des contours, puis
  se borne aux couleurs des 4 pixels voisins (pas de halo) ;
- **RCAS** (Robust Contrast Adaptive Sharpening) : une accentuation qui prend le plus fort renfort possible sans sortir de la plage
  des couleurs, à la taille de sortie.

Les shaders sont portés du code d'AMD (licence MIT, mention dans `THIRD_PARTY_NOTICES.md`). FSR1 s'applique après le tonemapping
et l'anticrénelage, avant l'interface, comme le recommande AMD : rien à régler dans l'ordre des effets. Il n'est jamais actif par
défaut.

```cpp
#include <orosmo/renderer/fsr1.hpp>

auto fsr = rd::enableFsr1(*renderer, *context);   // crée, enregistre et active le mode « fsr1 »
if (!fsr) { /* fsr.error() : shader introuvable, réglage refusé... */ }
(*fsr)->setSettings({.sharpness = 0.5f});          // facultatif : un peu moins net que le défaut
renderer->setRenderScale(0.77f);                   // ou la résolution dynamique ci-dessus

renderer->setActiveUpscaleMode("bilinear-blit");   // retour à la copie bilinéaire
```

| Option (`Fsr1Settings`) | Type | Défaut | Effet |
|---|---|---|---|
| `sharpness` | `float` | `0.2` | Atténuation de RCAS en *stops*, comme chez AMD : 0 = le plus net, chaque unité divise le renfort par deux (0 à 20). |
| `sharpen` | `bool` | `true` | Faux : EASU seul, sans RCAS. |

Avec la résolution dynamique, les constantes d'EASU sont recalculées à chaque changement d'échelle ; à l'échelle 1, la mise à
l'échelle est coupée et l'image est identique à celle d'un rendu sans FSR1.

### TAAU : agrandissement temporel

Le TAAU (*temporal anti-aliasing upsampling*, M10 bis L13) agrandit **et** anticrénèle à la fois, en réutilisant les images
précédentes, comme le « TAAU » d'Unreal :

- la caméra est décalée d'une fraction de pixel à chaque image (*jitter*, suite de Halton) : chaque image voit la scène à un
  endroit un peu différent ;
- chaque image ajoute ses échantillons à un **historique à la taille de l'écran** ; un échantillon compte d'autant plus qu'il tombe
  près du centre d'un pixel de l'écran. Après quelques dizaines d'images, une scène rendue à 50 % retrouve des détails proches d'une
  image plein écran ;
- l'historique suit le mouvement (vecteurs de mouvement de la scène), est écarté là où un objet découvre le fond (désocclusion) et
  ramené dans les couleurs du voisinage courant (*variance clipping*), ce qui évite les traînées.

Il **remplace le TAA** : ne pas activer les deux (le moteur l'écrit une fois dans le journal). FXAA et SMAA deviennent inutiles.
Il n'est jamais actif par défaut.

```cpp
#include <orosmo/renderer/taau.hpp>

auto taau = rd::enableTaau(*renderer, *context);  // crée, enregistre, active « taau » ; vecteurs de mouvement et profondeur demandés
if (!taau) { /* taau.error() : shader introuvable, réglage refusé... */ }
renderer->setRenderScale(0.5f);                    // ou la résolution dynamique ci-dessus
renderer->resetTemporalHistory();                  // à une coupure de caméra ou une téléportation
(*taau)->setSettings({.sharpen = true});           // facultatif : renfort de netteté (RCAS de FSR1)
```

Les programmes de maillage chargés à la main doivent l'être **après** `enableTaau`, **avec** les définitions du renderer
(`library.loadGraphics(vert, frag, renderer->shaderDefines())` : sans `OROSMO_AOV_MOTION`, le chargement réussit mais le
mouvement n'est pas écrit et le TAAU le lit nul) ; ceux que le
renderer résout lui-même suivent tout seuls.

| Option (`TaauSettings`) | Type | Défaut | Effet |
|---|---|---|---|
| `maxAccumulatedWeight` | `float` | `16` | Poids maximal de l'historique : plus grand, image plus stable mais plus lente à réagir (2 à 256). |
| `clipGamma` | `float` | `1` | Largeur de la boîte de couleurs du voisinage (écarts types) où l'historique est ramené (0 à 8). |
| `clampHistory` | `bool` | `true` | Faux : pas de ramenage (debug). |
| `motionTolerancePixels` | `float` | `2` | Écart de mouvement (pixels de l'écran) au-delà duquel l'historique est écarté (désocclusion). |
| `sharpen` / `sharpness` | `bool` / `float` | `false` / `0.5` | Renfort de netteté RCAS après l'accumulation, en *stops* comme FSR1. |
| `stableClip` | `bool` | `false` | Comme `TaaSettings::stableClip`. |
| `baseJitterPhases` / `maxJitterPhases` | `uint32_t` | `8` / `64` | Longueur de la suite de jitter : 8 / échelle², bornée (32 à 50 %). |

L'historique est gardé à la taille de l'écran : un changement d'échelle (résolution dynamique) ne le remet pas à zéro. À
l'échelle 1, le TAAU tourne encore et sert alors d'anticrénelage temporel à la taille de l'écran. Dans la démo :
`--upscale taau --render-scale 0.5` (aussi `--upscale fsr1`).

## Limites

- Le SMAA est le SMAA 1x complet de Jimenez et al. (diagonales, coins, seuil guidé par la profondeur), calculé sans les tables
  précalculées de la référence ; les modes T2x, S2x et 4x n'existent pas. Une arête exactement à 45° est mélangée à 25 %
  (dégradé plus doux) comme dans la référence ; une arête proche de 45° (40°, 50°) est nettement plus juste qu'avant.
- Pas de MSAA (*multisample anti-aliasing*), et il n'est pas prévu : le RHI n'a pas de cibles multi-échantillons, et le TAA
  et le SMAA couvrent l'anticrénelage (limite justifiée, G159).
- Le TAA n'utilise pas de filtre Catmull-Rom et ne retire pas le jitter de l'image courante ; les objets sans vecteurs de
  mouvement peuvent laisser une traînée.
- FSR1 est porté en version 32 bits, en shaders de fragments (pas de variante 16 bits ni compute, G1080) ; il attend une image
  tonemappée (G1082). Les cibles sont refaites à chaque changement d'échelle
  (G1051).
- Le TAAU travaille, comme FSR1, sur l'image tonemappée : les effets (bloom, tonemapping, profondeur de champ...) tournent à la
  résolution de rendu (G1116). Les objets sans vecteurs de mouvement (rendu GPU-driven) traînent ; les instances écrivent
  leur mouvement depuis M10 bis L10. Pas de masque réactif
  pour les transparents ou les particules (G1117).

Détail et suivi : [État du projet](/projet/etat/).

## Voir aussi

- [HDR et post-traitement](/guides/rendu-3d/post-traitement/)
- [Dessin et vues de debug](/guides/rendu-3d/debug-visuel/) (AOV)
- [Instancing et culling](/guides/rendu-3d/instancing-culling/)
