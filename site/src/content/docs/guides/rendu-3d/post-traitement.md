---
title: "HDR et post-traitement"
description: "Passer la scène en HDR et ajouter tonemapping, bloom, exposition automatique, étalonnage par LUT et vignettage."
sidebar:
  order: 7
  label: HDR et post-traitement
---

Les noms des variables (`device`, `renderer`…) et les chemins de ressources des extraits sont expliqués dans les [conventions des exemples](/demarrer/premiere-application/#conventions-des-exemples).

Chaque effet de post-traitement est un plugin du graphe de passes (`rd::PostEffect`), activable à l'exécution par
`setEnabled`. Ils s'exécutent après les passes de la scène, à la résolution de rendu, avant la mise à l'échelle et
l'interface. `rd::addPostEffects` les crée tous les cinq, dans l'ordre conseillé.

Les exemples suivent les noms de [Dessiner une scène](/guides/rendu-3d/scene/#noms-utilisés-dans-les-exemples) (`device`, `renderer`, `shaders`, `pipelines`, `shaderDir`, `lights`).

## Exemple minimal

```cpp
auto fx = rd::addPostEffects(renderer, device, shaders, pipelines, shaderDir); // cinq effets, tous désactivés
if (!fx) { /* erreur */ }
fx->tonemap->setEnabled(true);
fx->tonemap->settings().tonemapper = rd::Tonemapper::kAces;
fx->bloom->setEnabled(true);
fx->bloom->settings().threshold = 0.8f;
fx->bloom->settings().intensity = 0.15f;
if (auto r = fx->sync(renderer); !r) { /* erreur */ }  // scène en RGBA16F au prochain beginFrame
```

Adapté de `Game::createPostEffects` ([`apps/demo/src/Game/Game.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/apps/demo/src/Game/Game.cpp)).
Dans la démo :

```bash
apps/demo/bin/debug/main --scene mixed --post full     # none (défaut), hdr, bloom ou full
```

`hdr` = tonemapping ACES ; `bloom` = en plus le bloom ; `full` = en plus l'exposition automatique, une LUT chaude calculée
et le vignettage.

![Vallée low poly au coucher du soleil : halo du soleil, reflet sur la rivière, fenêtres et lanternes qui fleurissent](../../../../assets/captures/vallee-crepuscule.webp)

Capture de la démo avec `--scene valley-dusk --shadows on --post full` : le ciel, le soleil, les fenêtres et les lanternes
dépassent 1 en HDR et fleurissent par le bloom ; l'exposition automatique et la LUT chaude font le reste.

`PostEffects::sync` met la scène en `kRGBA16Float` seulement si un effet HDR est actif (exposition automatique, bloom,
tonemapping) et la remet en `kRGBA8Unorm` sinon. Appelez-le après chaque changement d'activation.

## Couleur : linéaire, sRGB et image trop sombre

Les shaders de maillage (`mesh.frag`, `mesh_pbr.frag`) écrivent une couleur linéaire, et rien ne la convertit en sRGB avant
l'écran : le backbuffer OpenGL est linéaire (le backend coupe la conversion sRGB). La seule conversion est
`TonemapSettings::encodeSrgb`, vraie par défaut. Conséquence : sans `TonemapFeature`, un modèle PBR dont les textures sont
correctement chargées en sRGB s'affiche plus sombre et plus contrasté que dans un visualiseur glTF, sans aucune erreur.

Pour une image juste :

1. charger les textures de couleur (couleur de base, émission) en sRGB et les cartes de données en linéaire
   (`assets::TextureRole`, voir [Matériaux PBR](/guides/rendu-3d/materiaux-pbr/)) ;
2. passer la scène en HDR ;
3. ajouter `TonemapFeature`, qui expose, compresse et encode en sRGB.

Sans `addPostEffects`, le tonemapping seul s'installe ainsi :

```cpp
(void)renderer.setSceneColorFormat(rhi::Format::kRGBA16Float);          // scène HDR
auto post = rd::PostContext::create(device, shaders, pipelines, shaderDir);
if (!post) { /* erreur */ }
auto tonemap = rd::TonemapFeature::create(*post);                         // activé, encodeSrgb = true
if (!tonemap) { /* erreur */ }
(void)renderer.addFeature(std::move(*tonemap));                          // après les plugins de la scène, avant l'interface
```

:::note
La démo écrit des couleurs de sommets pensées en sRGB et les traite comme linéaires : avec `--post`, son image est donc
plus claire qu'en `--post none`. Ce n'est pas le comportement à reproduire avec des matériaux PBR.
:::

Les couleurs de l'interface (thèmes JSON, `#rrggbb`) ne passent pas par ce chemin : elles sont écrites telles quelles.

## Tonemapping

| Option (`TonemapSettings`) | Type | Défaut | Effet |
|---|---|---|---|
| `tonemapper` | `Tonemapper` | `kAces` | `kClamp` (bornage seul), `kAces`, `kAgx`, `kReinhardExtended`. |
| `exposureEv` | `float` | `0` | Compensation en EV (× 2^ev), multipliée par `FrameEnvironment::exposure` (défaut 1). |
| `whitePoint` | `float` | `4` | Luminance qui devient le blanc (Reinhard étendu seulement). |
| `encodeSrgb` | `bool` | `true` | Sortie encodée en sRGB ; faux : sortie linéaire. |
| `useAutoExposure` | `bool` | `true` | Multiplie par l'exposition de `AutoExposureFeature` si elle est active. |

`rd::parseTonemapper("aces")` accepte `clamp`, `aces`, `agx` et `reinhard`. L'exposition globale se règle aussi par
`renderer.setFrameEnvironment(env)` avec `env.exposure`.

## Bloom

| Option (`BloomSettings`) | Type | Défaut | Effet |
|---|---|---|---|
| `threshold` | `float` | `1` | Luminance à partir de laquelle un pixel rayonne. |
| `knee` | `float` | `0.5` | Douceur du seuil. |
| `intensity` | `float` | `0.08` | Part du bloom ajoutée à la scène. |
| `radius` | `float` | `1` | Rayon du filtre d'agrandissement (texels). |
| `maxLuminance` | `float` | `64` | Luminance maximale prise en compte (évite les points scintillants). |
| `levels` | `uint32_t` | `5` | Niveaux de réduction, 1 à 8. |

## Exposition automatique

Mesure un histogramme de luminance en compute. `fx->autoExposure` est nul si le périphérique n'a pas de compute ; les
autres effets marchent sans lui. L'adaptation lit la durée de l'image donnée par `renderer.setDeltaTime(dt)` ; sans cet
appel (durée 0), l'exposition saute directement à la valeur visée.

| Option (`AutoExposureSettings`) | Type | Défaut | Effet |
|---|---|---|---|
| `minLog2`, `maxLog2` | `float` | `-10`, `6` | Plage de luminance mesurée (log2). |
| `key` | `float` | `0.18` | Gris moyen visé : exposition = key / luminance moyenne. |
| `minEv`, `maxEv` | `float` | `-6`, `6` | Bornes de l'exposition. |
| `adaptationSpeed` | `float` | `1.5` | Vitesse d'adaptation par seconde ; `<= 0` : immédiat. |

`resetAdaptation()` part de l'exposition visée à l'image suivante (changement de scène). `readExposure()` lit l'état
(bloquant, pour le debug).

## Étalonnage par LUT

```cpp
std::string text;                                  // contenu d'un fichier .cube, lu par votre code
auto lut = rd::parseCubeLut(text);                 // LUT_3D_SIZE N, 2 à 256 ; LUT 1D refusée
if (!lut) { /* kInvalidArgument ou kUnsupported */ }
if (auto r = fx->colorGrading->setLut(*lut); !r) { /* valeurs hors [0, 1] : l'ancienne LUT reste */ }
fx->colorGrading->setStrength(0.8f);               // 0 : image inchangée, 1 : LUT entière (défaut)
fx->colorGrading->setEnabled(true);
```

La LUT de départ est l'identité 16³ ; `rd::identityLut(size)` en crée une à modifier par le code (la démo calcule ainsi sa
LUT chaude). L'étalonnage travaille sur les valeurs affichées, après le tonemapping, et n'exige pas de scène HDR.

## Vignettage

| Option (`VignetteSettings`) | Type | Défaut | Effet |
|---|---|---|---|
| `intensity` | `float` | `0.35` | Assombrissement maximal (1 : noir dans les coins). |
| `radius` | `float` | `0.55` | Distance normalisée où l'assombrissement commence. |
| `softness` | `float` | `0.45` | Largeur de la transition. |
| `roundness` | `float` | `1` | 1 : cercle ; 0 : ellipse qui suit le cadre. |

## Réflexions écran

`rd::SsrFeature` (M10 L3, `orosmo/renderer/ssr.hpp`) reflète ce qui est à l'image sur les surfaces lisses : pour chaque pixel
dont la rugosité est sous `maxRoughness`, le rayon réfléchi est suivi dans l'image (profondeur linéaire et normales des sorties
auxiliaires de la scène) et la couleur trouvée remplace le reflet de l'environnement. Il ne fait pas partie de `addPostEffects` :
on le crée à part, après l'IBL et avant le bloom et le tonemapping.

```cpp
auto post = rd::PostContext::create(context);                   // RenderContext du programme
auto ssr = rd::SsrFeature::create(*post);
(*ssr)->settings().steps = rd::ssrStepsFor(rd::SsrQuality::kHigh); // 16, 32 (défaut) ou 64 pas par rayon
(*ssr)->settings().intensity = 1.0f;
renderer.addFeature(std::move(*ssr));                           // après IblFeature, avant BloomFeature et TonemapFeature
floor.setSurface(0.05f, 1.0f);                                  // maillage par défaut : rugosité, métal (un PbrMaterial a les siens)
```

| Option (`SsrSettings`) | Type | Défaut | Effet |
| --- | --- | --- | --- |
| `steps` | `uint32_t` | `32` | Pas (marche linéaire) ou itérations (Hi-Z) par rayon, 1 à 256. |
| `intensity` | `float` | `1` | 0 : aucun effet ; 1 : la réflexion trouvée remplace celle de l'environnement. |
| `maxRoughness` | `float` | `0.5` | Rugosité à partir de laquelle rien n'est reflété (le défaut des maillages sans matériau est 0,5). |
| `roughnessFadeStart` | `float` | `0.3` | Réflexion entière jusqu'ici, puis elle s'éteint jusqu'à `maxRoughness`. |
| `maxDistance` | `float` | `50` | Longueur du rayon (unités du monde). |
| `thickness` | `float` | `0.5` | Épaisseur supposée d'une surface : derrière, le rayon passe. |
| `edgeFade` | `float` | `0.1` | Part de l'image, depuis chaque bord, où la réflexion s'efface. |
| `preferHiZ` | `bool` | `true` | Marche par pyramide de profondeur (compute) ; sans compute ou à `false`, marche linéaire. |

Un rayon qui sort de l'image, va trop loin ou ne touche rien laisse le pixel tel quel : avec l'IBL, le matériau garde le reflet de
l'environnement. Désactivé (`setEnabled(false)`), l'effet ne déclare aucune passe et l'image ne change pas ; tant qu'il est
enregistré, la scène écrit les quatre sorties auxiliaires qu'il lit (normales, matériau, profondeur linéaire, albédo).
Seul ce qui est à l'image est reflété, sans flou selon la rugosité ; les objets instanciés n'y participent pas
([État du projet](/projet/etat/), G910 à G915).

## Ordre des effets

L'ordre des passes est l'ordre d'enregistrement. `addPostEffects` enregistre : exposition automatique, bloom, tonemapping,
étalonnage, vignettage. Enregistrez-le après les plugins qui complètent la scène (transparents, 2D dans le monde), après le
TAA, et avant FXAA ou SMAA et l'interface (voir [Anticrénelage](/guides/rendu-3d/anticrenelage/)). La démo retire puis
réenregistre son plugin d'interface (`removeFeature`) pour qu'il reste le dernier.

## Limites

- Pas de profondeur de champ, de flou de mouvement ni de mise à l'échelle du type FSR.
- Chaque effet qui relit la scène recopie son résultat (une copie plein écran par effet).
- L'exposition automatique mesure toute l'image, sans pondération au centre.
- Pas de sortie HDR vers l'écran (PQ, scRGB).

Détail et suivi : [État du projet](/projet/etat/).

## Voir aussi

- [Anticrénelage](/guides/rendu-3d/anticrenelage/)
- [Textures](/guides/contenus/textures/)
- [Options de la démo](/reference/options-demo/)
