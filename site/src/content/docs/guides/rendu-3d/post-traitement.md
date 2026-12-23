---
title: "HDR et post-traitement"
description: "Passer la scène en HDR et ajouter tonemapping, bloom, exposition automatique, étalonnage par LUT, vignettage, profondeur de champ et flou de mouvement."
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

Adapté de `Game::createPostEffects` ([`apps/demo/src/demo_game/game.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/apps/demo/src/demo_game/game.cpp)).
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
| `steps` | `uint32_t` | `32` | Pas par rayon (marche linéaire), 1 à 256 ; la marche Hi-Z en fait deux itérations par pas (`ssrHiZIterations`). |
| `intensity` | `float` | `1` | 0 : aucun effet ; 1 : la réflexion trouvée remplace celle de l'environnement. |
| `maxRoughness` | `float` | `0.5` | Rugosité à partir de laquelle rien n'est reflété (le défaut des maillages sans matériau est 0,5). |
| `roughnessFadeStart` | `float` | `0.3` | Réflexion entière jusqu'ici, puis elle s'éteint jusqu'à `maxRoughness`. |
| `maxDistance` | `float` | `50` | Longueur du rayon (unités du monde). |
| `thickness` | `float` | `0.5` | Épaisseur supposée d'une surface : un point touché s'efface de la moitié de l'épaisseur à l'épaisseur derrière la surface vue (`ssrThicknessFade`) ; au-delà, le rayon passe. |
| `edgeFade` | `float` | `0.1` | Part de l'image, depuis chaque bord, où la réflexion s'efface. |
| `preferHiZ` | `bool` | `true` | Marche par pyramides de profondeur la plus proche et la plus lointaine (compute) ; sans compute ou à `false`, marche linéaire. |
| `guideSpacing` | `uint32_t` | `1` | Rayons guides (Hi-Z) : 2, 4 ou 8, un rayon complet tous les 2, 4 ou 8 pixels, les autres partent près du point que leurs voisins ont touché. Moins cher ; un objet très fin peut manquer dans le reflet. 1 : aucun. |

Un rayon qui sort de l'image, va trop loin ou ne touche rien laisse le pixel tel quel : avec l'IBL, le matériau garde le reflet de
l'environnement. Désactivé (`setEnabled(false)`), l'effet ne déclare aucune passe et l'image ne change pas ; tant qu'il est
enregistré, la scène écrit les deux sorties auxiliaires qu'il lit (normales, réflectance) ; il lit aussi la profondeur de la scène.
La couleur touchée est lue en bilinéaire et moyennée sur le cône du reflet (`ssrConeRadius` : rugosité² × longueur du rayon à
l'écran, au plus 8 pixels, neuf lectures fixes, sans bruit) ; la confiance s'efface aussi quand le rayon revient vers la caméra
(`ssrTowardCameraFade`). Seul ce qui est à l'image est reflété ; ce qu'il peut et ne peut pas refléter :
[Éclairage avancé](/guides/rendu-3d/eclairage-avance/#ce-que-les-réflexions-écran-reflètent) ([État du projet](/projet/etat/),
G916 à G921, G1298 à G1300).

## Profondeur de champ et flou de mouvement

`rd::DepthOfFieldFeature` et `rd::MotionBlurFeature` (M10 bis L2, `orosmo/renderer/camera_effects.hpp`) imitent un appareil
photo. Ils sont éteints par défaut et ne font pas partie de `addPostEffects` : `rd::addCameraEffects` les crée tous les deux,
**après** le TAA et **avant** `addPostEffects`.

Dans l'API simple (REN-20), sans écrire `orosmo::renderer::` :

```cpp
game.setDepthOfField(5.0f, 1.4f);       // mise au point à 5 m, f/1.4, focale du champ de vision de la caméra
game.setDepthOfField(5.0f, 2.8f, 85.0f); // la même chose avec un objectif de 85 mm
game.setMotionBlur(0.5f);               // avant run : obturateur ouvert la moitié de l'image (180°)
game.disableDepthOfField();             // et disableMotionBlur()
```

Ils sont éteints par défaut, réglables à tout moment (le flou de mouvement avant `run`, pour que les formes écrivent leur
mouvement), et les valeurs hors bornes sont refusées avec un message : mise au point au-delà de 0 m, ouverture de 0,7 à 32,
focale 0 (champ de vision) ou de 1 à 1000 mm, intensité du flou de 0 à 1. Le programme d'une `app::Application` passe par
`Application::setDepthOfField` et `setMotionBlur` ; tout jeu accepte `--dof D,N[,F]` et `--motion-blur S`, qui l'emportent
sur ses réglages. La démo a les mêmes options : `--dof 6,2.8` ou `--motion-blur 0.5`
([Options de la démo](/reference/options-demo/#rendu)).

```cpp
auto post = rd::PostContext::create(context);                   // RenderContext du programme
auto taa = rd::addTemporalAntiAliasing(renderer, *post);        // facultatif
auto camera = rd::addCameraEffects(renderer, *post);            // rend aussi la profondeur de la scène lisible
auto fx = rd::addPostEffects(renderer, device, shaders, pipelines, shaderDir);

rd::DepthOfFieldSettings &dof = camera->depthOfField->settings();
dof.focusDistance = 5.0f;   // mise au point à 5 m
dof.aperture = 1.4f;        // f/1.4 : beaucoup de flou
camera->depthOfField->setEnabled(true);
camera->motionBlur->setEnabled(true);  // obturateur ouvert la moitié de l'image (shutter 0,5)
```

**Profondeur de champ (depth of field).** Le flou suit une lentille mince (thin lens) : un point à la distance z fait sur le
capteur un disque, le cercle de confusion (circle of confusion), dont le diamètre vaut `A · f · |z − S| / (z · (S − f))`, avec
la mise au point S, la focale f et la pupille A = f / N. Devant la mise au point, le premier plan flou déborde sur ce qui est
derrière lui ; derrière, le fond se fond sans baver sur un objet net. Le flou est calculé à demi-résolution.

| Option (`DepthOfFieldSettings`) | Type | Défaut | Effet |
| --- | --- | --- | --- |
| `focusDistance` | `float` | `10` | Distance de mise au point (m), le long de l'axe de la vue. |
| `aperture` | `float` | `2.8` | Ouverture en f-stop (N) : plus petite, plus de flou. |
| `focalLength` | `float` | `0` | Focale (mm). 0 : déduite du champ de vision de la caméra et de `sensorHeight`. |
| `sensorHeight` | `float` | `24` | Hauteur du capteur (mm) ; 24 : plein format. |
| `maxCocRadius` | `float` | `16` | Rayon de flou maximal (pixels), 1 à 64. |
| `sampleCount` | `uint32_t` | `48` | Échantillons par pixel de demi-résolution, 8 à 128. |

Comme en photo, un grand angle a beaucoup de netteté : avec un champ de vision de 70° (focale de 17 mm), même f/1.4 floute peu.
Un champ de vision étroit (16°, soit 85 mm) ou une `focalLength` explicite donnent un flou marqué.

**Flou de mouvement (motion blur).** Par objet : chaque pixel est flouté le long de son déplacement depuis l'image précédente
(vecteurs de mouvement de la scène), multiplié par `shutter`. Un objet qui avance de 20 pixels par image laisse une traînée de
10 pixels avec `shutter` = 0,5, centrée sur sa position. Caméra et scène immobiles : image inchangée.

| Option (`MotionBlurSettings`) | Type | Défaut | Effet |
| --- | --- | --- | --- |
| `shutter` | `float` | `0.5` | Part de l'intervalle entre deux images où l'obturateur est ouvert (0,5 : 180°), 0 à 1. |
| `maxBlurPixels` | `float` | `32` | Longueur maximale de la traînée (pixels), 2 à 128. |
| `sampleCount` | `uint32_t` | `16` | Échantillons le long du mouvement, 4 à 64. |

Les objets instanciés (culling CPU ou GPU) écrivent leur vecteur de mouvement depuis M10 bis L10 et sont floutés comme les autres ;
les foules (`CrowdRenderer`) ne le sont pas encore (G1140). Le ciel n'est pas flouté par
une rotation de la caméra (G1031).

## Ordre des effets

L'ordre des passes est l'ordre d'enregistrement. `addPostEffects` enregistre : exposition automatique, bloom, tonemapping,
étalonnage, vignettage. L'étalonnage et le vignettage placés juste après le tonemapping sont appliqués dans sa passe : ils ne coûtent
presque rien, tant qu'aucun plugin qui touche à la scène ne s'intercale. Enregistrez-le après les plugins qui complètent la scène (transparents, 2D dans le monde), après le
TAA et des effets de caméra (`addCameraEffects`), et avant FXAA ou SMAA et l'interface (voir
[Anticrénelage](/guides/rendu-3d/anticrenelage/)). La démo retire puis
réenregistre son plugin d'interface (`removeFeature`) pour qu'il reste le dernier.

## Limites

- L'agrandissement par défaut est une copie bilinéaire ; FSR1 se choisit à part ([FSR1](/guides/rendu-3d/anticrenelage/#fsr1--agrandissement-plus-net)).
  Aucun effet ne s'exécute après la mise à l'échelle (grain de film, G1083). Une seule caméra par scène dans l'API simple : la
  profondeur de champ est réglée pour le jeu, pas par caméra. Profondeur de champ : bokeh circulaire seulement, sans points lumineux étalés (G1030).
- Sur une scène HDR, un effet remplace la scène sans recopie, et le tonemapping ajoute lui-même le bloom ; sur une scène RGBA8, chaque
  effet qui relit la scène recopie encore son résultat (une copie plein écran par effet), sauf la profondeur de champ et, caméra immobile,
  le flou de mouvement, qui n'écrivent que les parties floues ou en mouvement.
- L'exposition automatique mesure l'image entière, sans pondération au centre. Elle lit un pixel sur quelques-uns, répartis régulièrement
  (au moins 256 par côté) : l'exposition obtenue est la même à une fraction de pour cent près.
- Pas de sortie HDR vers l'écran (PQ, scRGB).

Détail et suivi : [État du projet](/projet/etat/).

## Voir aussi

- [Coût des effets](/guides/rendu-3d/cout-des-effets/)
- [Anticrénelage](/guides/rendu-3d/anticrenelage/)
- [Textures](/guides/contenus/textures/)
- [Options de la démo](/reference/options-demo/)
