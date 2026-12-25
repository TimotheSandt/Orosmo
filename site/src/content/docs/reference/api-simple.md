---
title: API simple (oro)
description: Toutes les fonctions de l'API simple d'Orosmo (Game, Scene, Entity, Group, son, ombres, fils), avec leur signature, leur rôle et ce qui se passe en cas d'erreur.
sidebar:
  order: 10
---

Toutes les fonctions de l'API simple (`oro`), avec leur signature et leur comportement. Pour apprendre pas à pas : le guide
[API simple](/guides/application/api-simple/). Signatures : `include/orosmo/app/simple.hpp` et `simple_audio.hpp` ; état du
lot 28 (sons joués par leur nom avec `playSound`, salves de sons, transitions de scène), du lot 31 (`random`, `after`,
`Sound::onEnd`) du lot 35 (`Random`, `repeat`, version finale du jeu), du lot 38 (`Timer`, noms lisibles des fichiers de préchargement) et de l'API-39, lots 1 et 2 (animation : `play` une fois, `Animation`, arrêts ; couches : `playOn`, `playOver`, `.layer`, `.keep`, `.bones`) et de l'API-41 (animation par défaut, `AnimationEndPose`, `playWhile`, nouveaux numéros des couches).

Conventions de ce document :
- **[FP]** : fil principal seulement. L'appel fait depuis un fil qui tourne seul (`every`, `startThread`, `Service`) est refusé :
  le jeu s'arrête en debug et en dev, la version finale le note une fois (`Game::setStrictThreads`).
- **[S]** : membre `protected` de `Scene` (donc appelable dans une scène ou un `Monitor`, pas depuis `main`). **[S, FP]** : les deux.
- `Position` = `glm::dvec3` (double, mètres) ; `Vec3` = `glm::vec3` (float) ; `Vec2` = `glm::vec2`.

---

## Sommaire

1. [Démarrer : `Game` et `main`](#1-démarrer--game-et-main)
2. [Cycle d'une scène et ordre dans une image](#2-cycle-dune-scène-et-ordre-dans-une-image)
3. [Changer de scène, menus, vues `.cui`](#3-changer-de-scène-menus-vues-cui)
4. [Entrées et actions](#4-entrées-et-actions)
5. [Objets : formes, modèles, `Entity`](#5-objets--formes-modèles-entity)
6. [Groupes : `Group`](#6-groupes--group)
7. [Niveaux de détail : `setLod`, `setShadowLod`, `mesh`, `MeshBuilder`](#7-niveaux-de-détail)
8. [Ombres](#8-ombres)
9. [Lumières et caméra](#9-lumières-et-caméra) ; [calcul sur le GPU : `compute`, `GpuBuffer`, `GpuImage`](#calcul-sur-le-gpu-api-42)
10. [Son](#10-son)
11. [Objets et groupes en fichiers](#11-objets-et-groupes-en-fichiers)
12. [Données entre scènes et sauvegarde](#12-données-entre-scènes-et-sauvegarde)
13. [`Service`](#13-service)
14. [`Monitor`](#14-monitor)
15. [Fils : `every`, `startThread`, `parallelFor`, `onMainThread`, messages](#15-fils) ; [attendre dans le jeu : `after`, `repeat`](#attendre-dans-le-jeu--after-lot-31-et-repeat-lot-35)
16. [Statistiques : `frameStats`, `physicsStats`](#16-statistiques--framestats-physicsstats) ; [performances : appels de dessin](#performances--appels-de-dessin)
17. [Accès avancé : `app()`](#17-accès-avancé--app)
18. [Erreurs : que se passe-t-il quand un appel échoue](#18-erreurs)

---

## 1. Démarrer : `Game` et `main`

Un seul en-tête : `#include <orosmo/orosmo.hpp>` (il inclut `orosmo/app/simple.hpp`), puis `using namespace oro;`.

```cpp
#include <orosmo/orosmo.hpp>
using namespace oro;

struct Level : Scene
{
    Entity player;
    void start() override { player = cube({.color = Color::orange}); sunLight({-0.6f, -0.8f, -0.5f}); }
    void update(float dt) override { if (keyDown(Key::Left)) position(player).x -= 2.0f * dt; }
};

int main(int argc, char **argv)
{
    Game game("Mon jeu", argc, argv);
    game.addScene<Level>("level");
    return game.run("level");
}
```

### Construction

| Signature | Rôle |
| --- | --- |
| `explicit Game(std::string title, int argc = 0, char **argv = nullptr, GameBuild build = detail::kGameBuildHere)` | Jeu avec les réglages par défaut (`simpleSettings(title)`). `argc`/`argv` donnent les options de ligne de commande. `build` : à laisser de côté (lot 35, voir plus bas). |
| `explicit Game(orosmo::app::ApplicationSettings settings, int argc = 0, char **argv = nullptr, GameBuild build = detail::kGameBuildHere)` | Jeu avec des réglages complets de la façade : seule porte pour vsync, plein écran, HDR, API graphique, couleur de fond, thème, police… |
| `GameBuild build() const noexcept` | Lot 35 : `GameBuild::Final` si le **jeu** est compilé en version finale (`NDEBUG` : `make release`, `orosmo build --release`), `GameBuild::Debug` en debug et dev. |
| `static orosmo::app::ApplicationSettings simpleSettings(std::string title)` | `defaultSettings(title)` sans bibliothèque de jeu rechargée si le projet n'a pas de `src/game/`. Point de départ pour modifier un réglage. |

Réglages qui n'ont **pas** de setter sur `Game` (passer par `ApplicationSettings`) :

```cpp
auto s = Game::simpleSettings("Mon jeu");
s.vsync = true;          // défaut false
s.windowed = true;       // défaut false : en fenêtre si le moteur est construit en debug, PLEIN ÉCRAN sinon
s.hdr = true;            // couleur RGBA16F + tonemapping
s.backend = orosmo::rhi::Backend::kOpenGL;   // défaut Vulkan, repli OpenGL (backendFallback)
s.theme = "themes/light.json";
Game game(std::move(s), argc, argv);
```

**Version du jeu (lot 35)** : l'argument par défaut `build` est évalué là où le `Game` est fait (le `main` du jeu), selon
`NDEBUG` de ce fichier (`detail::kGameBuildHere`, une constante propre à chaque unité de traduction) : c'est la version du
**jeu**, pas celle du moteur lié. La version finale refuse `--desync-delay` / `--desync-seed` même avec
`setDebugTools(true)`. Le passer à la main sert aux tests (un jeu final qui passe `GameBuild::Debug` coupe ce refus exprès).
Décision : A120 §1 ; limite : G800.

Options de ligne de commande lues par `run` (`src/app/application.cpp`) : `--api vulkan|opengl|metal`, `--strict-backend`,
`--headless`, `--size WxH`, `--frames N`, `--capture DIR`, `--capture-frames N`, `--help`. **Pas de `--vsync`** dans un jeu
(celle-là est propre à `apps/demo`).

### Réglages du jeu (avant `run`)

| Signature | Rôle / contraintes |
| --- | --- |
| `template <class S> Game &addScene(std::string name)` | Déclare une scène ; elle est **construite à chaque entrée**, détruite à la sortie. Un nom déjà pris est remplacé sans message. Appelle `S::actions(Actions&)` et `S::sounds(Sounds&)` si la scène en a. |
| `Game &addScene(std::string name, std::function<std::unique_ptr<Scene>()> make, const void *type = nullptr, Actions actions = {}, Sounds sounds = {})` | Forme bas niveau (fabrique à soi). |
| `Game &setWindowSize(int width, int height)` | Taille de la fenêtre (défaut 1280 × 720). `--size` l'emporte s'il est donné. |
| `Game &setPhysicsRate(int stepsPerSecond)` | Pas de `fixedUpdate` par seconde, borné à 1..1000, défaut 60. Au plus 100 ms de pas rattrapés par image (min 8 pas). |
| `Game &enableShadows(ShadowQuality quality = ShadowQuality::High)` | Active le plugin d'ombres (voir §8). Sans lui, tous les réglages d'ombre ne font rien. |
| `Game &setSoftShadows(bool on = true)` / `bool softShadows() const noexcept` | M10 L4. Ombres douces (PCSS, comme « Soft Shadows » d'Unity) : le bord s'élargit avec la distance entre l'objet et l'ombre et avec la taille de la lumière (`setSourceRadius`, `setSourceAngle`). Éteintes par défaut ; échantillons selon la qualité (`Low` 8 + 4, `Medium` 12 + 6, `High` 16 + 8) ; à tout moment, après `enableShadows` (sinon avertissement). |
| `Game &setShadowHalfResolution(bool on)` / `bool shadowHalfResolution() const noexcept` | G1314. Ombres calculées pour un pixel sur quatre, puis agrandies en suivant les surfaces (« Half Resolution » d'Unity HDRP) : bien plus rapide avec les ombres douces, pénombres un peu plus granuleuses, bords nets inchangés. À tout moment, avec `enableShadows` ; éteint par défaut ; sans effet sans compute. |
| `Game &setAreaLightHalfResolution(bool on)` / `bool areaLightHalfResolution() const noexcept` | G1380, G1470. Lumières **sans ombre** (`areaLight`, `diskLight`, objets lumineux qui éclairent, `pointLight`, `spotLight`) calculées pour un pixel sur quatre, puis agrandies en suivant les surfaces : plus rapide, différence invisible. Une lampe ombrée reste calculée pour chaque pixel (`setShadow(Shadow::NoCast)` lui retire son ombre ; sans `enableShadows`, aucune n'en a). Sert seulement à partir de 10 lampes de surface ou 32 ponctuelles et projecteurs sans ombre, 3 ou 6 avec une autre demi-résolution, le double en forward+ (les deux sortes s'additionnent) ; une fois en service, le reste jusqu'à un quart sous ce seuil : en dessous, le calcul à chaque pixel est moins cher. À tout moment ; allumé par défaut ; sans effet sans compute. |
| `Game &enableReflections(ReflectionQuality quality = ReflectionQuality::Medium)` | M10 L3. Réflexions écran sur ce qui brille (`Shape::roughness`, `setRoughness`, voir §9). Avant `run` (chaque forme est alors dessinée seule). `ReflectionQuality` : `Low` 16, `Medium` 32, `High` 64 pas par rayon. Désactivées sans cet appel. |
| `Game &setReflections(bool on)` / `Game &setReflectionStrength(float strength)` / `bool reflections() const noexcept` | M10 L3. Montrées ou non, force (1 par défaut, 0 : aucune, négative refusée) ; à tout moment, après `enableReflections`. |
| `Game &enableGlobalIllumination(GlobalIlluminationQuality quality = GlobalIlluminationQuality::Medium)` | M10 L6. Éclairage global par sondes dans les boîtes de `Scene::irradianceVolume` et sondes de reflet de `Scene::reflectionProbe` (voir §9). Avant `run` (chaque forme est alors dessinée seule). `GlobalIlluminationQuality` : `Low` 4 sondes par image, vues de 8 × 8 ; `Medium` 8, 16 × 16 ; `High` 16, 16 × 16. M10 L6b : les sondes ne sont recapturées qu'après un changement (lumière, forme qui bouge, matériau), d'abord près de la caméra, puis plus rien quand la lumière est stable (scène immobile : aucune capture). Désactivé sans cet appel ; compute shaders exigés (avertissement sans eux). |
| `Game &setGlobalIllumination(bool on)` / `bool globalIllumination() const noexcept` | M10 L6. Montré ou non, à tout moment après `enableGlobalIllumination` ; les formes déjà créées suivent (G1295). |
| `Game &setGlobalIlluminationHalfResolution(bool on)` / `bool globalIlluminationHalfResolution() const noexcept` | G1312. Éclairage global calculé pour un pixel sur quatre, puis agrandi en suivant les surfaces (« Half Resolution » d'Unity HDRP) : plus rapide, différence invisible. À tout moment, avec `enableGlobalIllumination` ou `enableBakedLighting` ; éteint par défaut ; sans effet sans compute. |
| `Game &setHalfResolutionEdges(HalfResolutionEdges edges)` / `HalfResolutionEdges halfResolutionEdges() const noexcept` | G1315. Bords de ce qui est calculé à demi-résolution : `Exact` (défaut, contours calculés en entier) ou `Fast` (un peu plus rapide, petites marches sur les ombres fines). À tout moment. |
| `Game &enableBakedLighting(BakedLightingQuality quality = BakedLightingQuality::Medium)` / `bool bakedLighting() const noexcept` | M10 L7. Éclairage précalculé (*Baked Global Illumination* d'Unity) : chaque scène lit le fichier de `Scene::bakedLighting` à son démarrage, sans capture (compute shaders non exigés). Avant `run`. Le fichier se fait avec `orosmo bake` dans le projet (toutes les scènes, M10 L7b), ou en lançant le jeu avec `--bake-lighting` (*Generate Lighting* d'Unity, *Build Lighting* d'Unreal) : la première scène est cuite, le fichier écrit, puis le programme s'arrête. Désactivé sans cet appel (`bakedLighting` et `setLightMode` ne changent rien). Voir [Éclairage précalculé](/guides/rendu-3d/eclairage-precalcule/). |
| `BakedLightingQuality` (argument d'`enableBakedLighting`) | M10 L7c-7. Qualité des *lightmaps* des objets qui contribuent (`Entity::setContributeGI`), préréglages du *Progressive Lightmapper* d'Unity : `Preview` (5 texels/m, 16 échantillons, 1 rebond), `Medium` (10, 64, 2 ; le défaut), `High` (20, 256, 3). `--bake-quality low\|medium\|high` (et `orosmo bake --quality`) l'emporte pour une cuisson, en gardant les texels par mètre du jeu. |
| `orosmo::renderer::LightmapSettings &lightmapSettings() noexcept` | M10 L7c-7. Tous les réglages des lightmaps (`texelsPerUnit`, `directSamples`, `indirectSamples`, `environmentSamples`, `bounces`, `denoise`…), tirés de la qualité de `enableBakedLighting` ; à changer avant la cuisson (hors bornes : refusé à la cuisson, message). M10 bis L14 : `lightmapper` (`orosmo::renderer::Lightmapper::kCpu` par défaut, `kGpu`, `kAuto`) fait le calcul sur le GPU ([Cuire sur le GPU](/guides/rendu-3d/eclairage-precalcule/#cuire-sur-le-gpu-lightmapper)) ; `--lightmapper cpu\|gpu\|auto` donné au jeu (ou à `orosmo bake`) l'emporte. |
| `Game &setLightmapper(Lightmapper lightmapper)` / `Lightmapper lightmapper() const noexcept` | M10 bis L20 (A155 point 6). Qui cuit les lightmaps, sans écrire `orosmo::renderer::` : `Lightmapper::Cpu` (le défaut, sur le processeur), `Gpu` (sur la carte graphique ; sans compute : le CPU, avec un avertissement), `Auto` (le GPU s'il peut). Règle `lightmapSettings().lightmapper` ; gardé par un `enableBakedLighting` appelé après (même pour une écriture à la main de `lightmapSettings().lightmapper`) ; `--lightmapper` l'emporte. Noms d'Unity (*Lighting Settings › Lightmapper*). |
| `Game &setPerfReport(const std::string &path)` / `const std::string &perfReport() const noexcept` | M10 bis (A157 point 7). Rapport de performance de la démo (`--perf-report`) : écrit en JSON à l'arrêt de la boucle (limite `--frames` sans fenêtre, `quit`, fenêtre fermée) ; le chemin est rendu absolu et vérifié de suite (`renderer::checkPerfReportPath` ; un chemin qui ne peut être rendu absolu, faute de dossier courant, est refusé aussi : refusé, journalisé, le jeu continue sans rapport) ; vide : aucun rapport. `--perf-report` sur la ligne de commande l'emporte (comme `--lightmapper` sur `setLightmapper`). Minuteries GPU allumées pour le rapport, sauf `ApplicationSettings::perfGpuTimings` mis à faux à la main. Avant `run` : appelé pendant que l'application tourne, refusé et journalisé, `perfReport()` inchangé. Voir [Rapport de performance](/guides/noyau/rapport-de-performance/). |
| `Game &setPerfWarmupFrames(int frames)` / `int perfWarmupFrames() const noexcept` | M10 bis (A157 point 7). Images du rapport non mesurées (compilation des pipelines, premiers envois) : 60 par défaut, 0 à 100000 (0 : chaque image mesurée) ; hors bornes : refusé (journalisé), la valeur précédente est gardée. Avant `run` : appelé pendant que l'application tourne, refusé et journalisé, `perfWarmupFrames()` inchangé. |
| `Game &setTransparencyMode(TransparencyMode mode)` / `TransparencyMode transparencyMode() const noexcept` | M10 bis L5 (REN-40). Mélange des objets transparents de la passe des transparents (`renderer::TransparentFeature`). `TransparencyMode::Sorted` (défaut) : triés de l'arrière vers l'avant, rien ne change. `TransparencyMode::WeightedBlended` : transparence indépendante de l'ordre, pondérée (*Order-Independent Transparency* d'Unreal) : des objets qui se croisent se mélangent de la même façon quel que soit l'ordre, plusieurs couches deviennent une moyenne pondérée par la distance (approchée). À tout moment. Les matériaux transparents des modèles (glTF `BLEND`, maillages PBR `kBlend` / `kPremultiplied`) sont aussi concernés : en `WeightedBlended`, le renderer les confie au premier plugin receveur de transparents (M10 bis L9 et L20, G1101) ; les verres (transmission) gardent leur passe à eux. Voir [Transparence](/guides/rendu-3d/transparence/#transparence-indépendante-de-lordre-oit). |
| `Game &setDepthOfField(float focusDistance, float aperture = 2.8f, float focalLength = 0.0f)` / `Game &disableDepthOfField()` / `bool depthOfField() const noexcept`, `float focusDistance()`, `aperture()`, `focalLength()` | REN-20 (A162 point 10). Profondeur de champ (*depth of field* de la caméra physique d'Unity et d'Unreal, de Blender) : nette à `focusDistance` mètres (au-delà de 0), floue devant et derrière, d'autant plus que l'ouverture (*f-stop*, 0,7 à 32) est petite et la focale (mm, 1 à 1000) longue ; `focalLength` 0 : celle du champ de vision de la caméra. Éteinte par défaut ; à tout moment. Une caméra par scène (`placeCamera`) : le réglage est celui du jeu. Hors bornes : refusé, message, rien ne change. `--dof D,N[,F]` l'emporte. Voir [Post-traitement](/guides/rendu-3d/post-traitement/#profondeur-de-champ-et-flou-de-mouvement). |
| `Game &setMotionBlur(float intensity = 0.5f)` / `Game &disableMotionBlur()` / `bool motionBlur() const noexcept`, `float motionBlurIntensity()` | REN-20. Flou de mouvement de ce qui bouge à l'écran : `intensity` de 0 à 1 est la part de l'intervalle entre deux images où l'obturateur reste ouvert (0,5 : 180°, *Motion Blur Amount* d'Unreal). Éteint par défaut. **Avant `run`** : les formes écrivent alors leur mouvement et sont dessinées une par une (après : celles déjà créées ne sont pas floutées, message). `--motion-blur S` l'emporte. |
| `Game &setDynamicResolution(float targetFrameMs, float minScale = 0.5f)` / `Game &disableDynamicResolution()` / `bool dynamicResolution() const noexcept`, `float targetFrameMs()`, `minRenderScale()` | REN-20. Résolution dynamique (*Dynamic Resolution* d'Unity, `r.DynamicRes` d'Unreal) : la scène est rendue plus petite quand une image coûte plus de `targetFrameMs` (au-delà de 0, jusqu'à 1000) au GPU, jusqu'à `minScale` (0,25 à 1), puis remonte jusqu'à 1 ; agrandie par l'`Upscaler` de `setUpscaler`. Minuteries GPU, sinon le temps de l'image. Allumée, elle remplace l'échelle de `setUpscaler`, qui revient quand on l'éteint. `--dynamic-resolution MS` l'emporte (le budget). |
| `Game &setUpscaler(Upscaler upscaler, float renderScale = 1.0f)` / `Upscaler upscaler() const noexcept` / `float renderScale() const noexcept` | REN-20. Scène rendue à `renderScale` de la taille de la fenêtre (0,25 à 1) et ramenée par `Upscaler::Bilinear` (défaut ; à l'échelle 1, image inchangée), `Fsr1` (AMD FSR1, contours plus nets) ou `Taau` (suréchantillonnage temporel, anticrénèle aussi à l'échelle 1 ; **avant `run`**). Noms d'Unity (URP *Upscaling Filter*) et d'Unreal (TAAU). `--upscale` et `--render-scale` l'emportent. Voir [Anticrénelage](/guides/rendu-3d/anticrenelage/#dans-lapi-simple-et-la-démo). |
| `Game &setShadowMaxDistance(float metres) noexcept` | Distance d'ombre par défaut de chaque scène qui n'en fixe pas ; 0 : aucune. |
| `Game &setRandomSeed(std::uint64_t seed)` | Graine de `Color::random()` et de `random(min, max)` (un seul générateur ; un `oro::Random` a sa propre graine). |
| `Game &setSmoothing(bool smooth) noexcept` | Lissage de l'affichage entre deux pas (défaut : oui). |
| `Game &setThreadCount(unsigned count) noexcept` | Fils prêts pour `parallelFor` (défaut : cœurs − 1). Avant la première boucle. |
| `Game &setStrictActions(bool strict) noexcept` | Action inconnue = arrêt du jeu (défaut : oui en debug/dev, non en version finale). |
| `Game &setStrictThreads(bool strict) noexcept` | Même choix pour un appel du moteur depuis un fil seul. |
| `Actions &actions() noexcept` | Actions communes à toutes les scènes (§4). |
| `Sounds &sounds() noexcept` | Sons déclarés communs à toutes les scènes et monitors (§10) ; leurs fichiers sont lus par `run` / `attach`. |
| `template <class S, class... Args> S &addService(Args &&...args)` | Service construit tout de suite, démarré par `run` (§13). |
| `template <class M> Game &addMonitor()` | Monitor construit au démarrage (§14). |
| `Game &setAssetDirectory(std::filesystem::path directory)` / `Game &setAssetFiles(AssetFiles files) noexcept` | Fichiers d'objets et de groupes (§11). |
| `Game &setWarmUp(bool on) noexcept` / `bool warmUp() const noexcept` | Préchauffage des formes au début de chaque scène et monitor (défaut : oui, §16). |
| `template <class T> T &data()` | Mêmes objets que `Scene::data<T>()`, à préparer avant `run` (§12). |
| Son : `createSoundCategory`, `setVolume`, `volumeOf`, `setSoundsAfterDestroy`, `mixer()`, `setManualSoundRendering`, `occlusionsComputed` | §10. |

### Lancer et piloter

| Signature | Rôle |
| --- | --- |
| `int run(const std::string &firstScene)` | Ouvre la fenêtre, démarre services, monitors puis la première scène ; tourne jusqu'à `quit` ou la fermeture. Rend le code de sortie (`EXIT_FAILURE` si une erreur a arrêté le jeu, ou si `firstScene` n'existe pas). |
| `orosmo::core::Result<> attach(orosmo::app::Application &application, const std::string &firstScene)` / `void detach()` | Pour un programme qui conduit sa propre boucle, et pour les tests. `detach` avant de détruire l'application. |
| `const std::string &error() const noexcept` | Vide si tout va bien, sinon la première erreur. |
| `const std::string &sceneName() const noexcept`, `Scene *scene() noexcept`, `const ApplicationSettings &settings() const noexcept` | Lecture de l'état. |
| `void simulateKey(Key key, bool down) noexcept` | Tient une touche comme le joueur, dès l'image suivante (tests). |
| `template <class T> void publish(T value)` / `template <class T> T read() const` | Tableau de messages (§15). |

### Couleurs

`struct Color { float r, g, b, a; }` avec `Color::white, black, grey, red, green, blue, yellow, orange, purple, brown` et
`static Color random()` (couleur vive, suite identique d'un lancement à l'autre ; sûre depuis tout fil).

### Nombres au hasard (lot 31)

Fonctions libres de `oro` (pas de [S] : partout, aussi `main`, un `Service`, un fil).

| Signature | Rôle |
| --- | --- |
| `template <std::integral T> T random(T min, T max)` (pas `bool`) | Entier de `min` à `max`, **les deux compris** : `random(1, 6)`. Sans biais (tirages rejetés, rarement plus d'un). |
| `template <std::floating_point T> T random(T min, T max)` (`float`, `double`) | Réel de `min` compris à `max` **exclu** : `random(20.0f, 60.0f)` ; `random(a, a)` rend `a`. 24 bits (`float`) ou 53 bits (`double`) par tirage. |

Les deux bornes ont le même type (`random(0, 1.0f)` ne compile pas). `min > max` : échangées. Borne réelle infinie ou NaN :
`min`. Le générateur est celui de `Color::random()` (PCG32, `orosmo/core/random.hpp`), un pour le programme, sous verrou : sûr
depuis tout fil, la même suite à chaque partie et sur toutes les plateformes pour la même graine (`Game::setRandomSeed`, 1
par défaut) ; conversion propre au moteur, pas de `std::uniform_*_distribution` (règle 9). Plusieurs fils qui tirent ensemble
se partagent la suite dans l'ordre d'arrivée. Côté moteur, il n'est pas remis à zéro par un rechargement des scènes : la suite
continue. Preuve : `tests/app/simple_timer_tests.cpp` (premiers nombres de la graine 42 figés).

### Une suite à soi : `Random` (lot 35)

| Signature | Rôle |
| --- | --- |
| `explicit Random(std::uint64_t seed) noexcept` | Une suite à soi : les nombres de la suite partagée après `Game::setRandomSeed(seed)`, sans la décaler ni être décalée par elle. |
| `Random()` | Graine = un tirage de la suite partagée : deux objets ainsi faits diffèrent, tout reste le même à chaque partie ; la suite partagée avance d'un tirage. |
| `template <std::integral T> T random(T min, T max)` (pas `bool`) / `template <std::floating_point T> T random(T min, T max)` (`float`, `double`) | Exactement les surcharges, bornes et conversions de la fonction libre : entiers dans `[min, max]`, réels dans `[min, max)`. |
| `Color color()` | Le tirage de `Color::random()` (couleur vive). |
| `bool operator==(const Random &, const Random &)` | Même état : mêmes nombres à venir. |

Une valeur : copiable, la copie continue de la même façon. **Pas de verrou** : un objet partagé entre fils demande un verrou à
soi (ou un objet par fil). PCG32 (`orosmo/core/random.hpp`), ni `rand` ni horloge (règle 9). Pas de `state()` ni de choix du
flux (G803). Décision : A117, A120 §3.

---

## 2. Cycle d'une scène et ordre dans une image

```cpp
struct Niveau : Scene
{
    void start() override;               // une fois à l'entrée : créer objets, lumières, caméra (PAS dans le constructeur)
    void desyncStart() override;         // lot 32 : juste après start, même image : ce qui peut arriver plus tard (rien n'attend)
    void fixedUpdate(float dt) override; // à rythme fixe (60/s par défaut) : mouvements, collisions, règles
    void update(float dt) override;      // une fois par image : caméra, effets, interface
    void stop() override;                // une fois avant la destruction (changement de scène, fin du jeu) ; pas si start n'a pas eu lieu
    void loading(const SceneProgress &p, float dt) override; // lot 28 : lancée par WhileLoading::StartAnyway, avant son start
    void onSceneReady(std::string_view scene) override;       // lot 28 : une scène préparée par prepareScene est prête
};
```

Le constructeur d'une scène ne doit appeler aucun appel du moteur (`app()` y déclenche une assertion).

### Ordre exact dans une image (`Application::frame` + rappels de `Game::attach`)

1. **Début d'image** (`onFrameStart`) : places exactes remises (fin du lissage précédent) → lecture clavier, souris, manette →
   prise des demandes `onMainThread` → préparations (lot 27) et ce que `desyncStart` a demandé (lot 32 : fait, puis arrivé) → `onSceneReady` des scènes devenues prêtes (lot 28) → **changement
   de scène demandé ou attente qui finit** (stop de l'ancienne, `start` puis `desyncStart` de la nouvelle ; voir `WhileLoading`) → exécution des
   demandes `onMainThread` (celles de la scène quittée sont jetées) → `then` / `onError` des travaux de `background` finis (lot 37, dans l'ordre des appels) → rythme de physique de la scène appliqué → lecture des actions.
2. Bibliothèque de jeu rechargeable (`src/game/`), si le projet en a une.
3. **`fixedUpdate` 0 à n fois** (selon le temps écoulé) : la scène, puis chaque monitor, puis à la fin du pas les attentes
   d'`after` et de `repeat` arrivées à leur heure (lots 31 et 35). Un appui ou un relâché est vu par exactement un pas.
4. Places affichées « entre deux pas » (lissage), statistiques d'images.
5. Scène ou monitor rechargé remplacé par sa nouvelle version (lot 29), puis **`update(dt)`** : la scène (ou son `loading(progress, dt)`
   tant qu'une scène lancée tout de suite attend), puis chaque monitor. `dt` réel, borné à 250 ms.
6. Transformations recalculées, caméra appliquée, choix des niveaux de détail et distances d'ombre, son (places, obstacles) ;
   `Sound::onEnd` des sons vus finis (lot 31).
7. Interface (`.cui`) mise à jour, puis rendu.

Démarrage : `run` → services démarrés → monitors construits et `start()` → première scène construite et `start()`.
À chaque changement de scène : fils de la scène arrêtés → `stop()` → attente du GPU → vue retirée → objets, maillages, modèles,
niveaux et groupes détruits → **tous les sons arrêtés** (ceux des monitors aussi) → caméra remise à (0, 2, 6) regardant l'origine.

### Rythme de la physique

| Signature | Rôle |
| --- | --- |
| `void setPhysicsRate(int stepsPerSecond)` [S, FP] | Pour cette scène seulement (1..1000) ; la suivante repart au rythme du jeu. Hors de `start`, à l'image suivante. Partie non rejouable (G600). |

### Lissage

Entre deux pas, `update` et l'écran voient chaque objet entre son ancienne et sa nouvelle place ; `fixedUpdate` voit toujours la
place exacte. Les règles du jeu vont donc dans `fixedUpdate`. Ce que `update` écrit par `setPosition`/`setScale`/`setRotation`
reste (une écriture par la référence `position(e)` égale à la valeur affichée n'est pas distinguée, G625).

| Signature | Rôle |
| --- | --- |
| `void teleport(Entity entity, Position where)` [S, FP] | Déplace sans glisser jusque-là. Aussi `Entity::teleport(Position)`. |

---

## 3. Changer de scène, menus, vues `.cui`

| Signature | Rôle / contraintes |
| --- | --- |
| `void changeScene(std::string name, SceneChange change = {})` [S, FP] | Au **début de l'image suivante**, jamais au milieu du code de la scène. Nom inconnu : le jeu s'arrête (« no scene named »). Scène pas prête : selon `change.whileLoading` (voir « Changer vers une scène pas prête » plus bas) ; par défaut, la scène actuelle continue jusqu'à ce qu'une scène en préparation soit prête. Une nouvelle demande avant le changement remplace la précédente. |
| `void changeSceneWhenReady(std::string name)` [S, FP] | Lot 28 : la prépare si elle ne l'est pas, la scène actuelle continue, changement à l'image où elle est prête (en échec : changement, la scène lit ses fichiers). |
| `bool sceneReady(std::string_view name) const` [S] ; `bool Game::sceneReady(std::string_view) const` | `sceneProgress(name).ready()`. |
| `const std::string &loadingTarget() const` [S] ; `Game::loadingTarget()` | La scène qu'un changement attend (lue par une scène de chargement, un monitor ; une scène lancée tout de suite : son propre nom) ; vide sinon. |
| `void quit()` [S, FP] | Fin du jeu (la scène reçoit `stop()`). |
| `const std::string &sceneName() const` [S] | Nom de la scène courante. |
| `template <class View> void showView(View view)` [S] | Affiche une vue `.cui` (affichage en jeu ; la manette reste au jeu). Dans un `Monitor` : par-dessus tout, sans entrées. |
| `template <class View> void showMenu(View view)` [S] | Même chose, et la manette navigue entre les widgets (croix/stick, A, B). Dans un monitor, pas de navigation. |
| `void hideView()` [S] | Retire la vue. |

Le principe (règle 12) : la vue `.cui` **décrit**, la scène **décide**. Un bouton appelle une fonction C++ de l'état qui note la
demande ; la scène la traite dans `update`.

```cpp
// MenuView.cui
view MenuView {
    @Mutable var state: MenuState
    Overlay { Panel {
        Label("\(state.record)").variant("caption")
        Button("Jouer").onClick(state.jouerBalle).id("balle")
    } }
}
// menu_state.hpp
struct MenuState { std::string record; std::string demande; void jouerBalle() { demande = "balle"; } };
// scenes/menu.hpp
#include "MenuView.gen.h"          // généré à la compilation depuis MenuView.cui
void start() override { showMenu(cui::MenuView{.state = &etat}); }
void update(float) override { if (!etat.demande.empty()) changeScene(etat.demande); etat.demande.clear(); }
```

L'état peut être un membre de la scène : la vue est retirée avant la destruction de la scène.

### Préparer une scène à l'avance (lot 27)

Une scène déclare ce qu'elle utilisera dans `static void preload(Preload &p)`, appelée par `addScene<S>` (comme `actions` et
`sounds`). Préparée (`prepareScene`), elle démarre sans lire de fichier ; non préparée, rien ne change.

| Signature | Rôle / contraintes |
| --- | --- |
| `Preload &Preload::model(const std::string &path, int copies = 1)` | Un glTF, trouvé comme `model(path)` et les niveaux `mesh(path)`. `copies` : modèles faits d'avance (chaque appel `model` fait le sien) ; au-delà, faits depuis le fichier déjà lu. |
| `Preload &Preload::object(const std::string &name, int copies = 1)` | Comme `object(name)` (ses niveaux de détail et ceux de son ombre compris). |
| `Preload &Preload::group(const std::string &name, int copies = 1)` | Comme `loadGroup(name)`. |
| `Preload &Preload::texture(const std::string &path)` | Comme `Shape::texture`. |
| `Preload &Preload::sound(const std::string &file)` | Comme `playSound` / `playMusic`. Les sons de `static void sounds` sont ajoutés sans le dire ; ceux déjà lus (sons communs) sont sautés. |
| `const std::vector<Preload::Item> &Preload::items() const` | Ce qui est listé, dans l'ordre ; un nom deux fois : une fois, avec le plus grand `copies`. |
| `Game &Game::prepareScene(const std::string &scene)` [FP] ; `void prepareScene(const std::string &name)` [S, FP] | Lance la préparation : un fil lit et décode (glTF, JSON et `.asset`, images PNG/JPG/KTX2, sons) ; le fil principal fait le reste au début de chaque image. Déjà en préparation ou prête : rien. Après un échec : recommence. Scène inconnue, ou jeu pas encore lancé (`run` / `attach`) : journalisé, rien. Plusieurs scènes peuvent se préparer ; une seule avance à la fois sur le fil principal (celle que `changeScene` attend d'abord). |
| `SceneProgress Game::sceneProgress(std::string_view scene) const` ; `SceneProgress sceneProgress(std::string_view name) const` [S] | `state` (`PrepareState::None`, `Preparing`, `Ready`, `Failed`), `fraction` (0 à 1, ne fait que croître, 1 quand prête), `done` / `total` (étapes : chaque élément lu puis fait, et le préchauffage), `current` (ce qui est lu ou fait), `error` (le message, avec le fichier et le dossier), `ready()`. |
| `void Game::dropPreparedScene(std::string_view scene)` [FP] ; même nom sur `Scene` [S, FP] | Arrête le fil (même en pleine lecture) et libère ce qui a été fait. |
| `Game &Game::setPrepareBudget(float milliseconds)` ; `float prepareBudget() const` | Temps du fil principal donné aux préparations à chaque image (4 ms par défaut, 0 : une étape par image). Au moins une étape par image ; une étape (un modèle, une texture) peut durer plus. |
| `LoadStats Game::loadStats() const` | Depuis `attach` : `fromFiles` (modèles, objets, groupes, textures, sons lus depuis leur fichier par le fil principal), `fromPreparation` (pris d'une préparation à la place), `preparations` ; lot 32 : `arrivedLate` (demandés dans `desyncStart`, faits à leur arrivée, comptés aussi dans `fromPreparation`), `soundsSkipped` (sons demandés hors de `desyncStart` avant l'arrivée de leur fichier : pas joués), `loadedNow` (faits par `loadNow`) ; lot 37 : `backgroundStarted`, `backgroundDone`, `backgroundCancelled`, `backgroundFailed`. |

Ce qui est fait : les modèles (`addAnimatedModel`, autant que `copies`, niveaux de détail compris), les textures (dans le cache
de textures, les images décodées par le fil), les sons (dans le cache des sons), puis le préchauffage des formes
(`Game::setWarmUp`). La scène le prend à son démarrage, avant `start` : `model`, `object`, `loadGroup`, `setLod` / `setShadowLod`
avec `mesh("fichier")`, `Shape::texture` et les sons le trouvent. Ce qu'elle n'a pas pris reste tant qu'elle vit (un objet créé
plus tard en profite) et est libéré à sa fin. Une scène préparée et jamais lancée garde tout jusqu'à `dropPreparedScene` ou la
fin du jeu. Une préparation n'est jamais une erreur du jeu : un fichier manquant donne `Failed` et un avertissement ; `changeScene`
vers cette scène charge alors comme sans préparation (et l'erreur arrête le jeu comme avant). Limites : G699 à G703.

### Changer vers une scène pas prête (lot 28)

```cpp
enum class WhileLoading : std::uint8_t { Default, Stay, LoadingScene, StartAnyway };
struct SceneChange {
    WhileLoading whileLoading = WhileLoading::Default; // Default : le choix du jeu
    std::string loadingScene{};                        // à la place de celle du jeu ; donnée seule : LoadingScene
};
changeScene("balle", {.loadingScene = "chargement"});
changeScene("niveau", {.whileLoading = WhileLoading::StartAnyway});
```

| Signature | Rôle / contraintes |
| --- | --- |
| `Game &Game::setLoadingScene(std::string scene)` ; `const std::string &loadingScene() const` | La scène de chargement du jeu (une scène de `addScene`) ; choisit aussi `LoadingScene` par défaut. Vide : aucune (`Stay`). Avant ou après `run` / `attach`. Inconnue au moment de s'en servir : le jeu s'arrête (« no loading scene named »). |
| `Game &Game::setWhileLoading(WhileLoading)` ; `WhileLoading whileLoading() const` | Le défaut de `changeScene` (`Default` : `Stay`, ou `LoadingScene` si une scène de chargement est réglée). |
| `virtual void loading(const SceneProgress &progress, float dt)` | Scène lancée avec `StartAnyway` : à chaque image à la place d'`update`, jusqu'à ce qu'elle soit prête ; pas de `fixedUpdate`. Ce qu'elle crée reste. |
| `virtual void onSceneReady(std::string_view scene)` | Une fois, au début de l'image où la préparation de `scene` devient prête, sur la scène en cours (si elle a démarré) et les monitors, avant le changement de scène. Pas appelé en cas d'échec. |

Seulement pour une scène qui a quelque chose à préparer (un `preload` non vide, une partie `start` apprise (lots 33 et 36), ou des sons
déclarés pas encore lus) et qui
n'est pas prête ; sinon (rien à préparer, prête, en échec), le changement est immédiat quel que soit le mode.

| Mode | Pendant la préparation | Prépare d'office |
| --- | --- | --- |
| `Stay` (défaut sans réglage) | la scène actuelle continue ; changement à l'image où c'est prêt | non (une scène non préparée démarre tout de suite et lit ses fichiers, G706) ; `changeSceneWhenReady` : oui |
| `LoadingScene` | la scène de chargement (scène ordinaire, démarrée tout de suite ; déjà affichée : elle reste) lit `loadingTarget()` et `sceneProgress(loadingTarget())` ; le moteur part dès que c'est prêt | oui |
| `StartAnyway` | la scène est faite, son `start` attend ; `loading(progress, dt)` à chaque image ; `Monitor::currentScene()` nul | oui |

Cas : un changement demandé pendant l'attente (par la scène de chargement aussi) la remplace, la scène attendue reste préparée ;
préparation en échec : l'attente finit, la scène démarre en lisant ses fichiers (un fichier manquant arrête le jeu, comme
avant) ; une scène quittée avant son `start` ne reçoit pas `stop` ; la première scène (`run`) démarre toujours tout de suite.
Limites : G705, G706. Décisions : A112.

### Ce qui peut arriver plus tard : `desyncStart` (lot 32)

```cpp
struct Niveau : Scene
{
    void start() override { plane({}); joueur = model("joueur.glb"); }        // l'essentiel : attendu
    void desyncStart() override { arbre = model("arbre.glb"); loadGroup("rochers"); playMusic("vent.ogg"); } // rien n'attend
};
```

`desyncStart` est appelée juste après `start`, dans la même image, quelle que soit la façon dont la scène a démarré (`run`,
`changeScene`, une attente `WhileLoading` qui finit, `--reload-scene restart`). Pas pour un `Monitor`. Ce qu'elle demande et
dont le fichier n'est pas encore là (lu par une scène d'avant, préparé par `preload`) est lu par un fil, puis fait sur le fil
principal dans le budget de `setPrepareBudget`, une chose après l'autre dans l'ordre des appels (`need` en tête).

| Appel dans `desyncStart` | Ce qui se passe |
| --- | --- |
| `model(path)`, `object(name)`, forme avec `texture` | Un objet rendu tout de suite, à sa place, invisible et sans ombre (seulement une place) ; son maillage (et sa texture) est greffé sur ce même objet à l'arrivée. Place, échelle, rotation, nom, groupe, sons dessus : tout de suite. `setVisible`, `setActive` (lot 34 ; `active()` dit déjà ce qu'il sera), `setInstanced`, `setShadow`, `setShadowImportance`, `setShadowMaxDistance`, `setLod`, `setShadowLod`, `play` (rend `true`), `setAcoustic`, `removeAcoustic`, `inherit` : gardés, faits dans l'ordre à l'arrivée. L'échelle du fichier d'un objet multiplie celle de l'objet à l'arrivée. Une forme texturée attend sa texture entière (pas de couleur unie d'abord). |
| `loadGroup(name)` | Le `Group` tout de suite, vide et sans nom ; ses objets, son nom et ses `defaults` à l'arrivée. Les réglages posés entre-temps l'emportent sur les `defaults` ; un `move` / `setPosition` entre-temps est appliqué aux objets arrivés. Détruit ou dissous entre-temps : rien n'arrive. |
| `playSound`, `playSoundAt`, `playSoundOn`, `playMusic` d'un fichier | `Sound` vide ; joué avec les mêmes options à l'arrivée de son fichier (sur l'objet s'il existe encore). Les sons déclarés sont lus avant `start`. |
| hors de `desyncStart`, un son qui n'est pas encore arrivé | Pas joué, `Sound` vide, `LoadStats::soundsSkipped` ; en debug, une ligne une fois par son. |

| Signature [S] | Rôle |
| --- | --- |
| `bool ready(Entity object) const` ; `bool ready(const Group &group) const` ; `bool ready(const std::string &sound) const` | Vrai quand il est arrivé (objet avec son maillage, groupe rempli, son lu) ; vrai aussi pour ce que `desyncStart` n'a pas demandé. `sound` : un nom déclaré ou un fichier. |
| `bool desyncReady() const` | Tout ce que `desyncStart` a demandé est arrivé. Une valeur à lire (pas de rappel ; `onSceneReady` ne sert pas à cela). |
| `bool need(Entity)` ; `need(const Group &)` ; `need(const std::string &sound)` | `ready` ; sinon le passe en tête de la file (lu puis fait avant les autres). Le délai de débogage s'applique encore. |
| `void loadNow(Entity)` ; `loadNow(const Group &)` ; `loadNow(const std::string &sound)` | Lu (s'il ne l'est pas) et fait tout de suite sur le fil principal, arrivé au retour : l'image l'attend. Ignore le délai de débogage (`never` compris). Debug : `LOG_INFO` « <nom> loaded by force at picture N, X ms ». `LoadStats::loadedNow`. |

Lecture trop tôt (debug, outils de debug actifs) : `animations(objet)`, `Group::members`, `Group::name`, `find(nom)` qui ne
trouve rien pendant qu'un groupe attend : `LOG_WARNING` qui nomme l'objet, l'appel et l'image, une fois par (objet, appel) ; à la
première image après `desyncStart`, il conseille de le créer dans `start()`.

Quitter la scène arrête la lecture et libère ce qui a été fait sans être pris : rien n'arrive ensuite. Erreur de lecture ou de
fabrication : un avertissement ; à l'arrivée, le fichier est relu sur le fil principal et l'erreur arrête le jeu comme `model`.
Rechargement (lot 29) : `keep` garde ce qui attend (les réglages gardés sont du code du moteur, pas de la bibliothèque de jeu) ;
`restart` refait `start` puis `desyncStart`.

**Délai de débogage** (options de lancement seulement ; refusées avec un message dans la **version finale du jeu**
(`Game::build()`, lot 35), même si le jeu a gardé ses outils de debug (`setDebugTools(true)`), et en debug si les outils de
debug sont coupés (`setDebugTools(false)`) ; lues à `attach`, rappelées par `--help`) :

| Option | Effet |
| --- | --- |
| `--desync-delay S` | Tout ce que `desyncStart` demande arrive S secondes après elle (au plus tôt ; s'il est fait plus tard, à ce moment-là) ; lot 37 : de même pour `inBackground` et le `then` de `background`, comptés depuis leur appel. |
| `--desync-delay A..B` | Un délai tiré pour chaque appel entre A et B secondes : l'ordre d'arrivée change. |
| `--desync-seed N` | La graine du tirage (1 par défaut) : la même graine, le même ordre, sur toutes les plateformes (splitmix64, ni `rand` ni horloge). |
| `--desync-delay never` | Rien n'arrive, sauf par `loadNow`. |

Une valeur fausse arrête `run` avant la fenêtre. Le temps compté est celui des `update` (`dt`). Limites : G760 à G764, G800.
Décision : A116, A120 §2.

### Charger et calculer en arrière-plan depuis `update` (lot 37)

```cpp
inBackground([&] { boss = object("ennemis/boss"); playSound("rugissement.ogg"); });   // règles de desyncStart, ici
background([](oro::Loader &load) { return load.model("voiture_rouge.glb"); })          // sur un fil de la réserve
    .then([this](oro::Loaded voiture) { car = object(voiture); })                       // fil principal, une image plus tard au plus tôt
    .onError([](const std::string &message) { /* sans onError : le jeu s'arrête */ });
```

| Signature [S] | Rôle |
| --- | --- |
| `void inBackground(const std::function<void()> &code)` | `code` tourne tout de suite sur le fil principal ; ce qu'il demande suit les règles de `desyncStart` (tableau ci-dessus) : objets rendus invisibles et remplis à l'arrivée, réglages gardés, sons joués à l'arrivée, `ready` / `need` / `loadNow` / `desyncReady`, arrêt en quittant la scène, `--desync-delay` (compté depuis l'appel). Même lecture que `desyncStart` (`Game::collectFrom`, un fil, budget `setPrepareBudget`). Depuis `update`, `fixedUpdate`, `start`, `desyncStart`, un rappel du fil principal. Pas appris par le préchargement après `start`. Un `Monitor` ou une scène pas démarrée (`loading`, `stop`) : `code` fait comme d'habitude, `LOG_WARNING` une fois. Refusé depuis un fil. |
| `template <class W> Background<T> background(W work)` | `work(Loader &)` ou `work()` sur un fil de la réserve (`Game::setBackgroundThreads`, 2 par défaut ; les fils sont ceux de `Workers` : le moteur y est refusé). `T` : ce que rend `work` (`void` permis). Annulé en quittant la scène (le travail en cours est attendu avant que la scène parte) et au rechargement des scènes ; celui d'un `Monitor` continue. Refusé depuis un fil, ou avant `start` : un `Job` vide. |
| `Background<T> &Background<T>::then(F code)` | `code(T)` (`code()` si `void`) au début d'une image après celle de l'appel, sur le fil principal, quand `work` a fini ; plusieurs à la même image : dans l'ordre des appels de `background`. Jamais après `cancel`, la fin de la scène ou un rechargement. À poser dans la même image que `background`. |
| `Background<T> &Background<T>::onError(std::function<void(const std::string &)> code)` | Travail en échec (exception lancée, `Loaded` rendu qui n'est pas `ok()`) : `code(message)` à la place de `then`. Sans `onError` : le jeu s'arrête avec le message (comme `model` d'un fichier absent). `LoadStats::backgroundFailed`. |
| `void Job::cancel() const` ; `bool done() const` ; `bool cancelled() const` | Annule (pas commencé : ne commence pas ; en cours : `Loader::stopRequested()` vrai, résultat jeté). `done` : `then` / l'erreur traités, ou annulé. Un `Job` vide est `done`. |
| `Loaded Loader::model(path, copies = 1)` ; `object(name, copies = 1)` ; `group(name, copies = 1)` ; `texture(path)` ; `sound(file)` ; `bool stopRequested() const` | Sur le fil du travail : lit et décode comme `model`, `object`, `loadGroup`, une forme texturée, `playMusic` (mêmes chemins, dossier d'assets et type de fichiers de l'appel), rien du moteur. Échec : un `Loaded` pas `ok()` et une ligne dans le journal. |
| `bool Loaded::ok() const` ; `const std::string &error() const` ; `const std::string &name() const` ; `Preload::Kind kind() const` | Ce qui a été lu (une valeur partagée entre ses copies). |
| `Entity object(const Loaded &, const ModelDesc & = {})` ; `Entity model(const Loaded &, const ModelDesc & = {})` ; `Group loadGroup(const Loaded &, const Placement & = {})` ; `void use(const Loaded &)` | Fil principal : fait ce qui a été lu dans la scène (modèles faits d'avance selon `copies`, images au cache, texture, son ; `Game::adopt` par les mêmes étapes qu'une préparation), puis l'appel de même nom sans relire le fichier. `object` prend aussi un modèle lu. `use` : une texture (`cube({.texture = loaded.name()})`), un son (`playSound(loaded.name())`), ou d'avance. Un `Loaded` pas `ok()` ou d'une autre sorte : le jeu s'arrête avec le message. |
| `Game &Game::setBackgroundThreads(unsigned)` ; `unsigned backgroundThreads() const` | Fils de la réserve, 1 à 64 (défaut 2), faits au premier travail, arrêtés par `detach`. Ni ceux des boucles parallèles ni ceux de lecture de `desyncStart` / `prepareScene` (A122). |
| `LoadStats::backgroundStarted`, `backgroundDone`, `backgroundCancelled`, `backgroundFailed` | Travaux lancés, `then` appelés, annulés, en échec. |

Le `then` d'un travail capture le plus souvent `this` : il n'est jamais appelé pour une scène partie, ni après un rechargement
(le code et la valeur du travail sont jetés sur le fil principal avant ; `reloaded()` relance). Limites : G820 à G829. Décision :
A122.

### Préchargement appris en jouant (lots 33 et 36)

En debug et dev, ce que la scène en cours charge est noté (`model`, `object`, `loadGroup`, forme avec `texture`, niveaux
`mesh("fichier")`, `playSound` / `playMusic` d'un fichier ; pas les sons déclarés ni ce que chargent les `Monitor`), dans l'ordre de
première utilisation, **seulement dans `start`** (`loading` d'une scène `StartAnyway` compris) **et dans `desyncStart`** : la fin de
`start` ferme la passe (rien de `update`, `fixedUpdate` ni des rappels ; ce qui arrive plus tard d'un `desyncStart` n'est pas
compté deux fois). À la sortie de la scène (et à la fin du jeu), son fichier est relu, fusionné et réécrit s'il change :
`assets/preload/<scène>.preload.json` du projet (`Game::assetDirectory`). Toute version le lit à `attach` : le debug lit le
JSON, la version finale `preload/<scène>.preload.asset` (compilé par `orosmo-assets`).

| Signature | Rôle / contraintes |
| --- | --- |
| `Game &Game::setLearnPreload(bool on)` ; `bool learnPreload() const` | Apprendre et affiner. Défaut : `OROSMO_PRELOAD` du `config.mk` du projet (mot `learn`) en debug et dev, relu à `attach` (`config.mk`, puis `config.local.mk`, l'environnement d'abord pour `?=`) ; jamais quand le jeu lit les `.asset` (version finale). Avant `run` / `attach`. |
| `Game &Game::relearn(std::string_view scene)` ; `Game &Game::relearnAll()` | La prochaine fin de la scène (de chaque scène jouée : `relearnAll`) remplace ce qui a été appris, copies comprises, une fois, même si l'apprentissage est coupé. Debug et dev du jeu seulement (`build()` puis outils de debug, comme `--desync-delay`) : sinon un avertissement. Scène inconnue : avertissement. Options : `--relearn <scène>`, `--relearn all`. Contrairement à `testScenes`, la partie se joue normalement. |
| `Game &Game::testScenes(int pictures = 120)` ; `bool testingScenes() const` | Test automatique : la première scène de `run` / `attach`, puis les autres par nom, chacune `pictures` images sans entrée (changement en `Stay`) ; chacune réapprise ; écrit les fichiers, puis quitte (`run` rend 0 si aucune scène n'a échoué). Une scène qui ne démarre pas en `10 × pictures + 600` images est sautée (avertissement). Option : `--test-scenes` (`make test-scenes`). |
| `Game &Game::testNewScenes(int pictures = 120)` | La même chose pour les seules scènes sans fichier ; aucune : quitte à la première image. Option : `--test-new-scenes` (`make release`). |
| `Game &Game::setPrepareDesyncBudget(float ms)` ; `float prepareDesyncBudget() const` | Temps du fil principal donné à chaque image à la partie `desyncStart` d'une scène préparée d'avance, une fois le reste prêt et tant qu'elle n'est pas la scène courante. Défaut 1 ms ; 0 : rien de plus jusqu'au début de la scène. Les fichiers sont lus par le fil de la préparation quel que soit ce budget. |
| `Preload Game::learnedPreload(std::string_view scene) const` | Ce qui a été appris pour la scène, partie `start` puis partie `desyncStart` (lu dans le fichier si le jeu n'est pas lancé). |
| `bool Game::sceneAnalysed(std::string_view scene) const` ; `std::vector<std::string> scenesNotAnalysed() const` | La scène a son fichier (des listes vides comptent) ; celles de `addScene` qui n'en ont pas, par nom. |
| `std::filesystem::path Game::learnedPreloadFile(std::string_view scene) const` | `assetDirectory() / "preload" / "<scène>.preload.json"` (sources) ou `.preload.asset` (version finale, `bin/release/assets/` ; l'ancien nom `%XX` si le nouveau manque) ; vide pour un nom refusé (lot 38). |
| `SceneProgress::desyncTotal`, `desyncDone` | La partie `desyncStart` apprise : ses éléments et ceux déjà faits ; `ready()`, `fraction`, `done`, `total` ne la comptent pas. |
| options `--list-scenes`, `--bake-scene <scène>` | M10 L7b, pour `orosmo bake`. `--list-scenes` : le nom de chaque scène, un par ligne (ordre alphabétique), puis rend 0 (en debug, après le chargement de la bibliothèque de jeu). `--bake-scene <scène>` : `--bake-lighting` avec cette scène au lieu de la première ; elle est cuite dans son fichier, puis le jeu s'arrête ; une scène qui ne déclare aucun fichier fait échouer le jeu dès sa première image ; scène inconnue : refusée. Avec `ORS_PROGRESS=1`, des lignes `@@ors scene <nom>`, `@@ors baked <ms> <fichier>`, `@@ors bake-none <scène>`. |
| option `--check-preload` | Sans fenêtre : nomme sur la sortie d'erreur les scènes jamais analysées et les fichiers d'aucune scène, sinon « preload: the N scenes were analysed », puis rend 0. Lancée par `make release`. |

**Nom du fichier** (lot 38 ; `orosmo/assets/preload_asset.hpp`) : le **nom de la scène**, tel quel : `level` →
`level.preload.json`, `Niveau été` → `Niveau été.preload.json`. Règle des noms de scène :

| Signature | Rôle |
| --- | --- |
| `core::Result<> orosmo::assets::checkSceneName(std::string_view scene)` | Refuse (`kInvalidArgument`, message qui dit quoi changer) : vide ou plus de 200 octets (`kMaxSceneNameBytes`) ; pas de l'UTF-8 ; un de `/ \ : * ? " < > | %` (`kRefusedInSceneNames`) ou un caractère de contrôle ; point ou espace au début ; point ou espace à la fin ; nom réservé de Windows en toute casse avant le premier point (CON, PRN, AUX, NUL, COM1 à COM9, LPT1 à LPT9, COM¹ à COM³, LPT¹ à LPT³, CONIN$, CONOUT$). |
| `core::Result<> checkSceneNames(std::span<const std::string> scenes)` | Chaque nom, et deux noms égaux à la casse près (`sceneNameKey` : lettres ASCII, latines, grecques, cyrilliques) ; une ligne par problème. Appelée par `Game::run` (avant la fenêtre), `Game::attach` et le rechargement de la bibliothèque du jeu (version refusée, l'ancien code continue). |
| `std::string preloadFileStem(std::string_view scene)` ; `std::optional<std::string> sceneOfPreloadStem(std::string_view stem)` | Le nom lui-même (vide / `nullopt` s'il est refusé). |
| `std::string legacyPreloadFileStem(std::string_view)` ; `std::optional<std::string> sceneOfLegacyPreloadStem(std::string_view)` | L'ancienne forme (lots 36 et 37 : `%XX` hors `a-z 0-9 - _`, `Boss 2` → `%42oss%202`). Le debug renomme ces fichiers une fois (avertissement) ; la version finale lit l'ancien `.preload.asset` si le nouveau manque ; `orosmo-assets` compile un ancien source sous le nouveau nom (avertissement). |
| `std::filesystem::path utf8Path(std::string_view)` ; `std::string utf8Name(const std::filesystem::path &)` | Chemin d'un nom UTF-8 et nom UTF-8 d'un chemin (sous Windows, sans la page de code). |

**Fichier** (`writePreloadSource`, `parsePreloadSource`) : `{"version": 1, "about": "...", "scene": "<scène>", "start": [...],
"desyncStart": [...]}`, éléments `{"kind": "model|object|group|texture|sound", "name": "...", "copies": N}` dans l'ordre de
priorité. Seuls `version` et les éléments utiles sont obligatoires (`copies` : 1) ; une clé inconnue, ou un `scene` différent du
nom du fichier (scène renommée), est une erreur. Illisible ou d'une autre version : un avertissement, réécrit depuis la partie.
`.preload.asset` : le conteneur des `.asset` (`kind` 3, section `PREL`), voir `docs/FORMATS.md` du dépôt.

**Fusion** (`detail::mergeLearned`, `orosmo/app/simple_learn.hpp`) : les deux parties sont celles de la partie jouée (ordre et
liste : ce qui n'a pas servi est retiré). Si plus d'**un tiers** des éléments diffère entre le fichier et la partie, ou après
`relearn`, la partie remplace tout, copies comprises (« changed too much » ou « learned again ») ; sinon `copies` est le plus
grand des deux. Fichier supprimé à la main : la fin de scène suivante repart de rien (« was deleted »). Au démarrage en debug,
un fichier de `assets/preload/` qui n'est celui d'aucune scène est signalé.

**Préparation** : `prepareScene` prend d'abord la partie `start` apprise (un fichier disparu est sauté), puis `static void preload`
(un élément des deux : une fois, le plus grand `copies`), puis les sons déclarés : c'est ce qui est attendu (`Ready`, 
`onSceneReady`). La partie `desyncStart` suit : lue par le fil de la préparation, faite dans `setPrepareDesyncBudget` ; au début de
la scène, ce qui reste passe à la lecture de `desyncStart` (lu avant même `start`, dans l'ordre appris), et un appel de
`desyncStart` trouve son élément en route ou prêt. Une scène qui n'est pas préparée (première scène, `Stay`) lit aussi sa partie
`desyncStart` apprise en arrière-plan dès son début. Une scène « a quelque chose à préparer » si sa partie `start` apprise ou son
`preload` n'est pas vide : `LoadingScene`, `StartAnyway` et `changeSceneWhenReady` l'attendent ; `Stay` ne prépare rien de lui-même.

**Ancien fichier** : `assets/preload.learned.json` (lot 33) est converti une fois au démarrage d'un programme qui lit les sources :
chaque scène dans son fichier (ce qui était noté pour `update` est oublié ; un fichier déjà là l'emporte), puis il est supprimé,
avec un avertissement. `orosmo-assets` ne le copie plus.

**Réglage du projet** (`config.mk`) : `OROSMO_PRELOAD ?= learn test` (mots `learn`, `test`, `off`). `make test-scenes` construit le
debug et lance `bin/debug/main --test-scenes --headless` (toutes les scènes) ; `make release` (jeu de l'API simple seulement)
lance d'abord `--test-new-scenes` si `test` est là (un échec : un avertissement), compile les fichiers en `.preload.asset`
(`orosmo-assets --preload-only`, aussi `orosmo build-assets`), puis `--check-preload`. Limites : G780 à G785, G810 à G819.
Décisions : A118, A121.

### Modifier les scènes en direct (lot 29)

En debug et dev, les scènes et `Monitor` listés par `OROSMO_SCENES` dans `src/game/scenes.cpp` sont compilés dans la
bibliothèque de jeu (`bin/<type>/game.so`), reconstruite (`make game BUILD_TYPE=<type>`, lancé par le programme) et rechargée
sans fermer le programme ; en version finale (`OROSMO_GAME_STATIC`), la même liste est liée dans l'exécutable, sans code de
rechargement. En-tête : `orosmo/app/simple_reload.hpp` (inclus par `orosmo/orosmo.hpp`).

| Signature | Rôle / contraintes |
| --- | --- |
| `OROSMO_SCENES(list) { list.addScene<S>("nom"); list.addMonitor<M>(); }` | Dans **un seul** fichier de `src/game/` : la liste des scènes et des monitors (`SceneList::addScene`, `addMonitor`, comme sur `Game`). |
| `ProjectScenes projectScenes()` ; `Game &Game::addScenes(const ProjectScenes &scenes)` | Dans `main`, avant `run` / `attach` : `game.addScenes(projectScenes())`. `ProjectScenes::fromLibrary` vaut vrai en debug et dev. Sans bibliothèque chargée au lancement : erreur « build it (`make`) ». |
| `OROSMO_KEEP(champ, ...)` | Dans une scène, un monitor ou une structure : les champs relus par nom après un rechargement gardé. Types : `bool`, entiers, réels, `enum class`, `std::string`, `Vec2`/`Vec3`/`Vec4`, `Position`, `Quat`, `Color`, `Entity`, `Group`, `std::atomic`, `std::vector` / `std::array` / `std::optional` de ces types, structures à `OROSMO_KEEP`. Autre type : erreur de compilation. |
| `virtual void Scene::reloaded()` | Appelée après un rechargement gardé (valeurs relues) : relancer les fils (`every`, `startThread`), arrêtés avant le remplacement, les attentes d'`after` et de `repeat` et les `Sound::onEnd`, oubliés (lots 31 et 35). |
| `Game &Game::setHotReload(HotReload when)` ; `HotReload hotReload() const` | `HotReload::Manual` (défaut : touche, commande `reload` de la console, `make game` à la main), `Auto` (un fichier de `src/` enregistré : construction après 1 s sans changement, une à la fois, une seule de plus si des fichiers changent pendant la construction), `Off`. L'option `--reload auto\|manual\|off` l'emporte. |
| `Game &Game::setReloadScene(ReloadScene how)` ; `ReloadScene reloadScene() const` | `ReloadScene::KeepState` (défaut : valeurs, objets et vues gardés) ou `Restart` (`stop` puis `start`, `data<T>()` reste). L'option `--reload-scene keep\|restart` l'emporte. |
| `Game &Game::setReloadKey(Key key)` | Touche qui demande une construction (F5 par défaut) ; le jeu ne voit pas cet appui. |
| `void Game::reloadNow()` | Comme la touche. |
| `ReloadStats Game::reloadStats() const` | `builds`, `failedBuilds`, `reloads`, `failedReloads`, `kept`, `restarted`, `lastBuildMilliseconds`, `lastReloadMilliseconds`, `lastTotalMilliseconds`, `lastError`, `lastMessages`. |

Rechargement gardé : la nouvelle version est construite à la place de l'ancienne (chaque scène réserve 1,5 fois sa taille plus
256 octets), juste avant `update` ; les objets, lumières, caméra et vue de la scène restent ; actions et sons déclarés sont repris
du nouveau code ; les demandes `onMainThread` en attente de l'ancienne version sont retirées. Un champ nouveau ou de type changé
prend sa valeur par défaut, un champ disparu est signalé (`lastMessages`). Relance à la place (message) : pas d'`OROSMO_KEEP`
sur l'une des deux versions, classe renommée, vue montrée qui pointe vers un champ qui n'a plus la même place, ou scène trop
grande pour sa place alors qu'une vue y pointe. Erreur de compilation ou bibliothèque invalide : l'ancien code continue, erreur
affichée en haut à droite et écrite au journal. Chaque version chargée le reste jusqu'à la fin du jeu. Limites : G720 à G729.

---

## 4. Entrées et actions

### Entrées brutes [S]

| Signature | Rôle |
| --- | --- |
| `bool keyDown(Key key) const` | Tenue. |
| `bool keyPressed(Key key) const` / `bool keyReleased(Key key) const` | Vrai une fois, au changement ; dans `fixedUpdate`, vu par un seul pas. |
| `bool mouseDown(Mouse button) const` / `bool mousePressed(Mouse button) const` | `Mouse::Left, Right, Middle`. Pas de `mouseReleased`. |
| `Vec2 mousePosition() const` | En pixels ; (0, 0) sans fenêtre. |
| `bool padDown(Pad button) const` / `bool padPressed(Pad button) const` | Noms Xbox : `A, B, X, Y, LB, RB, Back, Start, Guide, LeftStick, RightStick, Up, Right, Down, Left`. Pas de `padReleased`. |
| `Vec2 leftStick() const` / `Vec2 rightStick() const` | −1..1, **y positif vers le bas**, zéro dans la zone morte ; zéro sans manette. |

`Key` : `A`..`Z`, `Num0`..`Num9`, `F1`..`F12`, `Left, Right, Up, Down`, `Space, Enter, Escape, Tab, Backspace`,
`Shift, Control, Alt` (les deux côtés). `Key::kCount` (et les autres `kCount`) ne sont pas des entrées : rien ne se passe.
Quand un champ de texte de l'interface a le clavier, le jeu ne le voit pas.

### Actions

Ce que le joueur veut faire, séparé des touches. Une scène (ou un monitor) les déclare dans une **fonction statique**
appelée par `addScene` / `addMonitor` :

```cpp
static void actions(Actions &a)
{
    a.add("sauter", {Key::Space, Pad::A});
    a.add("piece", {Mouse::Left, Pad::X});
    a.axis("gauche-droite", Stick::LeftX);
    a.axis("gauche-droite", Key::Left, Key::Right);   // même axe, au clavier aussi
}
```

| Signature (`Actions`) | Rôle |
| --- | --- |
| `Actions &add(const std::string &name, std::initializer_list<Input> inputs)` | Action bouton (déclare ou remplace les entrées) ; une entrée quelconque la déclenche. `Input` se construit implicitement depuis `Key`, `Mouse` ou `Pad`. |
| `Actions &axis(const std::string &name, Stick stick)` | Axe −1..1 d'un stick (`Stick::LeftX, LeftY, RightX, RightY` ; Y positif vers le bas). |
| `Actions &axis(const std::string &name, Input negative, Input positive)` | Axe par deux entrées. Plusieurs formes sur un même nom : la plus forte gagne. |

| Signature (lecture, [S]) | Rôle |
| --- | --- |
| `bool pressed(std::string_view action) const` | Vient d'être appuyée : vrai une fois par appui (un seul pas dans `fixedUpdate`). |
| `bool held(std::string_view action) const` | Tenue : vrai tant que l'action dure. |
| `bool released(std::string_view action) const` | Vient d'être relâchée : vrai une fois (un seul pas dans `fixedUpdate`). |
| `float value(std::string_view action) const` | Axe : −1..1 ; bouton : 0 ou 1. |
| `void bind(const std::string &action, std::initializer_list<Input> inputs)` [FP] | Change les entrées en jeu (menu d'options) : l'action de la scène si elle a ce nom, sinon la commune. |

- Actions communes : `game.actions().add("retour", {Key::Escape, Pad::Start})` ; une action de scène de même nom la masque.
- Nom inconnu : arrêt du jeu en debug/dev, message une fois et action jamais vraie en version finale (`setStrictActions`).
- Une action déjà tenue au moment de sa déclaration n'est pas « appuyée » (`pressed` reste faux).
- Noms changés le 2026-12-05 (avant 1.0, sans alias) : `started` → `pressed`, `active` → `held`, `ended` → `released`. La touche qui a demandé un changement de scène n'agit
  pas une seconde fois dans la nouvelle.
- `Service` : `pressed`, `held` et `released` (`pressed` / `released` : « appuyée / relâchée depuis mon `update` précédent »),
  nom inconnu = faux.

---

## 5. Objets : formes, modèles, `Entity`

### Créer [S, FP]

```cpp
struct Glow      { Color color = Color::white; float strength = 0; bool emissiveLighting = false; };   // emissiveLighting : M10 L5, voir setEmissiveLighting
struct Shape     { Vec3 position{0}; Vec3 size{1}; Color color = Color::white; std::string texture{}; Glow glow{}; std::optional<float> roughness{}; std::optional<float> metallic{}; GpuImage image{}; };
struct ModelDesc { Vec3 position{0}; Vec3 scale{1}; bool generateLightmapUvs = false; };   // generateLightmapUvs : M10 L7c-8
```

`ModelDesc::generateLightmapUvs` (M10 L7c-8, *Generate Lightmap UVs* d'Unity) : à la lecture du fichier, chaque maillage du modèle
sans second jeu d'UV (`TEXCOORD_1`) en reçoit un, déplié pour les lightmaps ; un maillage qui a le sien le garde. À demander pour
que `setContributeGI()` donne ses lightmaps à un modèle dont le fichier n'a pas ces UV. Un maillage que le dépliage refuse (tous
ses triangles dégénérés, fréquent dans les exports glTF) reste sans ces UV, sans lightmap, avec un avertissement qui le nomme ; les
autres maillages du modèle ont les leurs. Le dépliage est refait à chaque lecture ;
vaut pour `model` (un fichier d'objet le demande lui-même : `"generateLightmapUvs": true`) ; sans effet sur un modèle animé.

| Signature | Rôle |
| --- | --- |
| `Entity cube(const Shape &shape = {})` | Cube (`size` = taille complète en mètres). Projette une ombre par défaut. |
| `Entity sphere(const Shape &shape = {})` | Sphère. Projette par défaut. |
| `Entity plane(const Shape &shape = {})` | Plan horizontal (sol) ; utilise `size.x` et `size.z`. Ne projette pas par défaut. |
| `Entity model(const std::string &path, const ModelDesc &desc = {})` | glTF (`.gltf`, `.glb`) avec textures et animations ; chaque appel fait sa propre copie, animée à part. |
| `Entity model(orosmo::assets::Model data, const ModelDesc &desc = {})` | Modèle construit ou chargé par le programme (inclure `<orosmo/assets/model.hpp>`). |
| `Entity object(const std::string &name, const ModelDesc &desc = {})` | Objet décrit par un fichier (§11). |
| `Group group(std::string name)` | Groupe (§6). |

`Shape::roughness` (0 miroir, 1 mat) et `Shape::metallic` (M10 L3, non réglés : le matériau par défaut) : voir `Entity::setRoughness`.
`Shape::texture` : PNG, JPEG ou KTX2, teinté par `color`. Chemins relatifs : depuis le programme, puis ses ressources.
Aucune rotation à la création (ni `Shape` ni `ModelDesc`) : `cube({...}).setRotation({0, 45, 0})`.

### Animations (API-39) [S, FP]

**Rupture (API-39)** : `play(e, clip)` **bouclait**, il joue maintenant **une fois** ; l'ancienne forme
`play(e, clip, bool loop, float speed)` est retirée : `play(e, c, true, s)` s'écrit `play(e, c).loop().speed(s)` (A123 §2).

| Signature | Rôle |
| --- | --- |
| `Animation play(Entity model, const std::string &clip, float fadeSeconds = 0.0f)` | Joue le clip une fois depuis son début sur tout le corps (couche 1), à la place de ce qu'il montrait : coupe nette, ou fondu de `fadeSeconds` depuis ce qui était montré ; l'animation par défaut (couche 0) se met en pause et reprend à la fin, là où elle était, avec le même fondu ; les couches 2 et plus descendent dans le même fondu, sauf les clips de `.keep(...)` ; avec `.layer(n)`, seule la couche `n` est remplacée. À la fin, sans animation par défaut : la dernière pose est tenue, ou la pose de repos (`setAnimationEndPose`). Lève une pause. Faux (`!play(...)`, message) : pas un modèle de la scène, clip absent, fondu négatif. |
| `Animation playOn(Entity model, const std::string &clip, float fadeSeconds = 0.0f)` | Joue le clip sur les seuls os qu'il anime (`.bones({...})` : moins), par-dessus ce que joue le modèle : le reste du corps continue. Plus petite couche libre à partir de 2 (`.layer(n)` : celle-là). Monte en `fadeSeconds` ; joué une fois, à sa fin il descend dans le même temps et sa couche redevient libre (`onEnd` : `Finished`). Faux : comme `play`. |
| `Animation playOver(Entity model, const std::string &clip, float weight, float fadeSeconds = 0.0f)` | Ajoute le clip par-dessus ce que joue le modèle : ce qu'il bouge depuis sa première image, fois `weight` (0 : rien, 1 : tel que fait ; négatif ou non fini : refusé, faux). Couche, fin et `.bones` : comme `playOn`. |
| `bool stopAnimation(Entity model, const std::string &clip, float fadeSeconds = 0.0f)` | Arrête `clip` par son nom, sur toutes les couches où il joue : le corps vers la pose de repos du modèle (celle de son fichier), une couche vers rien, tout de suite ou par fondu. Clip qui ne joue pas : faux, rien de fait, une ligne en version de debug du jeu. |
| `bool stopAnimations(Entity model, float fadeSeconds = 0.0f)` | Arrête ce que joue le modèle, toutes les couches ; même pose de repos. Faux : rien ne jouait. API-41 : sauf l'animation par défaut, qui reprend (faux si elle seule jouait). |
| `bool setDefaultAnimation(Entity model, const std::string &clip, float fadeSeconds = 0.0f)` | API-41 : l'animation jouée quand rien d'autre ne joue (couche 0), en boucle, fondu d'entrée `fadeSeconds`. Mise en pause par `play`, reprise à sa fin là où elle était. Même clip : rien ne change ; `""` la retire (fondu vers le repos) ; `stopAnimation` sur son nom l'arrête et la retire. Faux (message) : pas un modèle de la scène, clip absent. Fichier : `"defaultAnimation"`, `"defaultAnimationFade"`. |
| `std::string defaultAnimation(Entity model) const` | API-41 : son nom ; vide : aucune. |
| `PlayRule playWhile(Entity model, const std::string &clip, std::function<bool()> condition, float fadeSeconds = 0.0f)` | API-41 : tant que `condition` est vraie, joue `clip` en boucle sur la couche 1 (les couches 2 et plus continuent), fondu `fadeSeconds` ; fausse : le clip s'arrête avec ce fondu, l'animation par défaut reprend (sans elle : pose de repos). Voir `PlayRule` plus bas. Faux (message) : pas un modèle, clip absent, pas de condition, fondu négatif. |
| `void setAnimationEndPose(Entity model, AnimationEndPose pose)` / `AnimationEndPose animationEndPoseOf(Entity model) const` | API-41 : fin d'un `play` joué une fois sans animation par défaut : `HoldLastPose` (défaut, la dernière pose) ou `RestPose` (fondu du `play` vers la pose de repos). Aussi `Entity::setAnimationEndPose`, `Group::setAnimationEndPose`, `"animationEndPose": "hold"` / `"rest"`. |
| `std::string animation(Entity model) const` | Clip que montre tout le corps : celui de `play` (couche 1 ; un clip joué une fois et fini compris), sinon l'animation par défaut ; vide : aucun, ou fondu vers le repos. Modèle en attente (`desyncStart`) : le clip demandé. |
| `std::string animation(Entity model, int layer) const` | Clip de la couche `layer` (API-41 : 0 l'animation par défaut, même en pause ; 1 le clip de `play`) ; vide : aucun, ou en train de descendre. Modèle en attente : le clip demandé avec `.layer(layer)`. |
| `float animationTime(Entity model) const` | Temps du clip joué, en secondes (0 : aucun). |
| `void pauseAnimation(Entity model)` / `void resumeAnimation(Entity model)` / `bool animationPaused(Entity model) const` | Pause : ni le temps ni un fondu n'avancent. |
| `std::vector<std::string> animations(Entity model)` | Noms des clips. |

`class Animation` (rendue par `play`, `playOn`, `playOver` ; 24 octets, se copie et se garde) : réglages **chaînés**, `const`, qui rendent la poignée.

| Méthode | Rôle |
| --- | --- |
| `Animation loop(bool loop = true) const` | En boucle (`loop(false)` : une fois). |
| `Animation speed(float speed) const` | Vitesse (1 : telle que faite ; 0 : immobile ; négative : à l'envers ; non finie : refusée, message). |
| `Animation onEnd(std::function<void()> code) const` | Une fois, à la fin naturelle d'un clip joué une fois (jamais en boucle, ni après un arrêt ou un autre `play`). |
| `Animation onEnd(std::function<void(AnimationEnd why)> code) const` | À chaque fin : `AnimationEnd::Finished`, ou `Stopped` (`stopAnimation`, `stopAnimations`, autre `play`, modèle détruit, clip absent à l'arrivée). |
| `Animation layer(int layer) const` | Ne remplace que la couche `layer` (`play` : 1 ou plus, 0 est l'animation par défaut ; `playOn` / `playOver` : 2 ou plus ; sinon refusé, message). |
| `Animation keep(const Clips &...clips) const` | `play` sans `.layer` : arrête tout sauf ces clips (`keep("respire", "regard")`) ; un clip gardé sur la couche 1 est remplacé quand même ; l'animation par défaut n'est jamais arrêtée par `play`. Sur `playOn` / `playOver` : rien à garder (message en debug). |
| `Animation bones(std::vector<std::string> bones) const` | `playOn` / `playOver` : seulement ces os et ceux qui sont dessous, parmi ceux que le clip anime. Os absent : la lecture est défaite, faux, message. Sur `play` : refusé (message). |
| `explicit operator bool() const` | La lecture a été acceptée (`if (!play(...))`). `bool ok = play(...)` ne compile pas : `static_cast<bool>` ou `auto`. |
| `Entity model() const` | Le modèle. |

- **Chaîne** : dans l'image du `play`, chaque réglage refait la lecture depuis ce que montrait le modèle avant, avec tous les
  réglages déjà donnés : l'ordre ne change rien, la pose est calculée une fois, après `update`. Plus tard, `loop` et `speed`
  changent la lecture en place (temps gardé) ; `layer`, `keep` et `bones` ne font plus rien (une ligne en debug). Un réglage refait
  aussi les lectures suivantes du même modèle dans cette image. Poignée remplacée (même couche, ou `play` sans `keep`) ou arrêtée :
  rien (une ligne en debug) ; scène partie : avertissement.
- **`onEnd`** : fil principal, après `update` de la scène et des moniteurs, au plus une image après la fin ; une fois. Oublié au
  changement de scène, au rechargement des scènes (`reloaded()` le repose) et à `detach`.
- **Niveaux de détail** (ANIM-07) : chacun joue le clip du même nom, au même temps ; fondu, pause, couches et fin suivent d'un
  niveau à l'autre (un seul `onEnd`). Un niveau a ses clips aux mêmes noms (étirés à la durée de ceux du modèle) ou reprend ceux
  du modèle sur un squelette aux mêmes noms d'os ; sinon `setLod` le refuse. Seul le modèle dessiné avance : caché ou inactif, il
  ne finit pas son clip (G832).
- **`desyncStart`** : `play`, ses réglages, la pause et les arrêts demandés avant l'arrivée du modèle sont faits à son arrivée.
- **Couches** (lot 2 ; numéros de l'API-41) : 0 l'animation par défaut, 1 `play` (les deux sont le corps entier), 2 et plus
  `playOn` / `playOver`, posées dessus dans l'ordre de leurs numéros. Avant l'API-41 : 0 était `play` et les couches libres
  partaient de 1.
  Dans une couche, un nouveau clip monte pendant que l'ancien descend de là où il en était : pas de saut. Une pause vaut pour
  toutes les couches ; tout `play`, `playOn` ou `playOver` la lève. Les niveaux de détail portent les couches (un niveau sans
  le clip d'une couche la garde, sans effet).
- Manques : G830 à G838, G850 à G856, G870 à G879 ; décisions A123, A125 et A127.

`class PlayRule` (API-41, rendue par `playWhile` ; se copie et se garde) :

| Méthode | Rôle |
| --- | --- |
| `PlayRule priority(int priority) const` | Parmi les règles du modèle dont la condition est vraie, la plus haute priorité gagne (défaut 0 ; à égalité, la première déclarée). Changeable plus tard : prise à l'image suivante. |
| `PlayRule speed(float speed) const` | Vitesse du clip (aussi pendant qu'il joue). |
| `void stop() const` | Retire la règle ; son clip, s'il jouait par elle, s'arrête à l'image suivante (ou une autre règle prend la main). |
| `bool playing() const` | Sa condition était vraie à la dernière image et son clip joue par elle. |
| `explicit operator bool() const` | La règle existe encore (ni `stop()`, ni modèle détruit, ni scène partie, ni rechargement). |
| `Entity model() const` | Le modèle. |

- **Moment** : chaque image, sur le fil principal, après `update` de la scène et des moniteurs et après les `onEnd` dus,
  avant que les modèles avancent. Conditions demandées par priorité décroissante puis ordre de déclaration, jusqu'à la première
  vraie. D'une règle à l'autre : fondu direct (celui de la règle qui gagne) ; même clip : il continue.
- **`play` explicite** : il l'emporte tant qu'il joue (conditions non demandées) ; à sa fin, les règles sont demandées avant de
  revenir à l'animation par défaut. Un arrêt du clip d'une règle encore vraie ne dure qu'une image.
- **Non demandées** : objet inactif, modèle en pause, modèle en attente de son fichier. **Retirées** : objet détruit, scène
  quittée, rechargement des scènes (la condition est du code du jeu ; redonnez-les dans `reloaded()`, elles reprennent le clip
  en cours s'il est le même).

### `Entity` : la poignée chaînable

`class Entity : public orosmo::scene::Entity` : l'identifiant du moteur (`index`, `generation`, `==`, `std::hash`) plus un lien
vers sa scène ; 24 octets, se copie et se garde. **Tous les setters sont `const` et rendent l'objet par valeur.**

```cpp
const Entity sun = sunLight({-0.5f, -0.8f, -0.4f}).setShadow(Shadow::Cached).setShadowResolution(2048);
balles.push_back(sphere({.color = Color::orange}).setShadow(Shadow::Dynamic));   // pas push_back(...).setShadow(...)
```

| Méthode | Équivalent `Scene` | Rôle |
| --- | --- | --- |
| `Entity setPosition(Position where) const` | `setPosition(e, p)` | Place l'objet et le recalcule tout de suite. |
| `Entity teleport(Position where) const` | `teleport(e, p)` | Place sans lissage. |
| `Entity setScale(Vec3 scale) const` / `Entity setScale(float uniform) const` | `setScale(e, …)` | Facteur de taille (1 : tel que créé). |
| `Entity setRotation(Vec3 degrees) const` | `setRotation(e, d)` | Rotation absolue, degrés autour de X, puis Y, puis Z. |
| `Entity rotate(Vec3 degrees) const` | `rotate(e, d)` | Tourne davantage, autour des axes du monde. |
| `Entity setVisible(bool visible) const` | `setVisible(e, v)` | Caché : ni dessiné ni ombre ; garde sa place. Sans effet sur une lumière. |
| `Entity setAnimationEndPose(AnimationEndPose pose) const` / `AnimationEndPose animationEndPose() const` | `setAnimationEndPose(e, p)` / `animationEndPoseOf(e)` | API-41 : modèles ; fin d'un `play` sans animation par défaut (`HoldLastPose`, défaut ; `RestPose`). |
| `Entity setActive(bool active) const` | `setActive(e, a)` | Lot 34. Inactif : gardé dans la scène sans effet (voir plus bas) ; `true` le reprend là où il était. Formes, modèles et (API-40) lumières : une lumière inactive n'éclaire plus et ne projette plus d'ombre, ses réglages restent. |
| `Entity setGlow(Color color, float strength = 1.0f) const` | `setGlow(e, c, s)` | API-40. L'objet luit (couleur × force). Forme : par-dessus sa couleur, dessinée seule tant qu'elle luit ; modèle : **remplace** l'émission de ses matériaux (`setGlow(Color::black, 0)` l'éteint). Force négative : refusée. |
| `Entity removeGlow() const` | `removeGlow(e)` | API-40. Plus de lueur à soi : un modèle luit de nouveau comme ses matériaux le disent. |
| `Entity setEmissiveLighting(bool lights = true) const` / `bool emissiveLighting() const` | `setEmissiveLighting(e, b)` / `emissiveLightingOf(e)` | M10 L5 (REN-43). Le seul réglage : la lueur (ou l'émission des matériaux d'un modèle) éclaire aussi les autres objets, par des lumières que le moteur pose à chaque image (plan : ses faces, cube : ses six faces, sphère : son centre, modèle : ses parties qui luisent). Force = lueur × aire ; suit l'objet ; caché ou inactif : rien. Pas d'auto-éclairage, pas d'ombre ; au plus 32 lumières en tout (les moins lumineuses ramenées à une ponctuelle, puis rien). Formes et modèles ; refusé ailleurs (message). Défaut : non. |
| `Entity setLightMode(LightMode mode) const` | `setLightMode(e, m)` | M10 L7. Lumières : ce qu'elle donne à l'éclairage précalculé (noms d'Unity, `Light.lightmapBakeType`) : `LightMode::Realtime` (défaut ; *Movable* d'Unreal) rien de cuit ; `Mixed` (*Stationary*) direct et ombre en temps réel, ses rebonds cuits ; `Baked` (*Static*) tout cuit : une fois le fichier chargé, ni lumière ni ombre en temps réel (aucun coût), sa lumière vient des sondes (douce, sans ombre nette). Sans fichier chargé, une lumière `Baked` éclaire en temps réel (avec ses ombres, repli `Cached`). Refusé sur autre chose qu'une lumière (message). |
| `Entity setContributeGI(bool contributes = true) const` / `bool contributeGI() const` | `setContributeGI(e, c)` / `contributeGIOf(e)` | M10 L7c-7. *Contribute Global Illumination* d'Unity (sa case *Static*) : la cuisson voit l'objet (il fait de l'ombre aux lumières `Mixed` et `Baked`, leur lumière rebondit sur lui) et il reçoit une *lightmap* (ombres nettes, rebonds, ciel), lue à la place des sondes une fois `bakedLighting` chargé. L'objet devient `Shadow::Static` s'il n'a pas choisi son mode d'ombre ; il ne doit plus bouger (scène changée : repli, un message). Cubes, sphères et plans, texturés ou non, dessinés seuls avec leur propre maillage (UV2). M10 L7c-8 : modèles fixes aussi (`model`, `object` d'un fichier qui donne un maillage) : chaque maillage dessiné du modèle est cuit à sa place et reçoit sa lightmap s'il a des UV2 (`TEXCOORD_1` du fichier, `ModelDesc::generateLightmapUvs`, ou `"generateLightmapUvs"` du fichier d'objet) ; sans UV2, il fait de l'ombre et renvoie la lumière sans lightmap (message) ; un modèle animé (*skin* ou animation) est refusé (message). `setReceiveGI`, `setLightmapScale` et `setLightmapResolution` valent pour chaque maillage du modèle. |
| `Entity setReceiveGI(ReceiveGI receive) const` | `setReceiveGI(e, r)` | M10 L7c-7. *Receive Global Illumination* d'Unity : `ReceiveGI::Lightmaps` (défaut) sa lightmap ; `LightProbes` les sondes, comme un objet mobile (il fait toujours de l'ombre et rebondit dans la cuisson). |
| `Entity setLightmapScale(float scale) const` | `setLightmapScale(e, s)` | M10 L7c-7. *Scale In Lightmap* d'Unity : texels par mètre de cet objet × `scale` (2 : plus net). Plus de 0, fini. |
| `Entity setLightmapResolution(std::uint32_t texels) const` | `setLightmapResolution(e, t)` | M10 L7c-7. *Overridden Light Map Res* d'Unreal : une lightmap de `texels` × `texels` quelle que soit sa taille ; 0 : selon sa surface (défaut). Au plus 16384. |
| `Entity setBakedPath(std::vector<Position> points, int keyframes = 5) const` | `setBakedPath(e, points, keyframes)` | M10 L7d. *Keyframed bake* : une lumière `Baked` ou `Mixed` qui suit toujours le même chemin (aller-retour compris ; *Follow Path* de Blender, `SplineAnimate` d'Unity). `points` : une ligne brisée parcourue à vitesse constante (repère de `setPosition`) ; la cuisson pose la lumière à `keyframes` endroits (2 à 64 : t = 0, 1/(keyframes − 1)… 1) et écrit un fichier par keyframe, nommé d'après `bakedLighting` (`salle.k0.oglight`, `salle.k1.oglight`…). Une par scène (une autre lumière : le chemin passe à elle). La lumière est posée au début du chemin. Refusé (message) : moins de 2 points, chemin sans longueur, keyframes hors bornes, autre chose qu'une lumière. |
| `Entity setPathPosition(float t) const` | `setPathPosition(e, t)` | M10 L7d. Position sur le chemin de `setBakedPath` : t de 0 (premier point) à 1 (dernier), borné. La lumière y est posée et l'éclairage cuit est le mélange (*blend*) des deux keyframes voisines, envoyé à l'image suivante (seulement si t change). Même t, même lumière, à l'aller comme au retour. Ignoré pendant la cuisson ; sans chemin : un message, une fois. |
| `Entity setRoughness(float roughness) const` | `setRoughness(e, r)` | M10 L3. Avec `Game::enableReflections` : `roughness` 0 miroir à 1 mat (non réglée : celle du matériau par défaut). Cubes, sphères et plans sans texture ; un modèle ou une forme texturée garde son matériau (message). Valeur bornée à [0, 1], non finie refusée. |
| `Entity setMetallic(float metallic) const` | `setMetallic(e, m)` | M10 L3. `metallic` 0 à 1 : un métal reflète dans sa propre couleur. Mêmes limites que `setRoughness`. |
| `Entity setTransmission(float factor, float ior = 1.5f) const` | `setTransmission(e, f, ior)` | M10 bis L20 (A153 point 5). Verre (*transmission*, *IOR* de glTF et de Blender) : part de lumière qui traverse, 0 opaque à 1 clair (bornée), et indice de réfraction (1 ou plus ; 1,5 le verre, 1,33 l'eau). Tous les matériaux PBR de l'objet : ceux d'un modèle (et de ses niveaux de `setLod` déjà donnés), celui d'une forme texturée ou d'un fichier d'objet ; une forme sans texture prend un matériau PBR à elle (dessinée seule, rugosité 0,05 sauf `setRoughness` avant) et le garde. Forme qui contribue aux lightmaps sans texture, lumière : refusé (message). Non fini : refusé. |
| `Entity setVolume(float thickness, Color attenuationColor = {1, 1, 1}, float attenuationDistance = 0.0f) const` | `setVolume(e, t, c, d)` | M10 bis L20. Verre épais (*KHR_materials_volume*) : épaisseur en mètres dans le repère de l'objet (0 : paroi fine), couleur gardée après `attenuationDistance` mètres de traversée (0 : rien n'est perdu). Vu seulement avec `setTransmission`. Mêmes objets que `setTransmission`. |
| `Entity setTransmissionTexture(const std::string &path) const` | `setTransmissionTexture(e, path)` | M10 bis L20. Masque sur la transmission (*transmissionTexture* de glTF, canal R multiplié par le facteur) : noir opaque, blanc transmissif ; image PNG, JPEG ou KTX2 (chemin comme `Shape::texture`), lue comme donnée. Sans `setTransmission` avant, un facteur nul devient 1 (après `setTransmission`, même 0, il reste) ; chemin vide : masque retiré, facteur et volume inchangés. Sur un modèle, remplace sa carte de transmission (et sa carte d'épaisseur si elle était dans une autre image, G1162). Image absente ou illisible : refusé avant tout changement (message) ; le même fichier n'est lu qu'une fois. |
| `Entity setSpotAngle(float degrees) const` | `setSpotAngle(e, d)` | API-40, projecteurs. Demi-ouverture (de l'axe au bord), entre 0 et 180 exclus ; le bord garde sa douceur. |
| `Entity setSpotSoftness(float softness) const` | `setSpotSoftness(e, s)` | API-40, projecteurs. Bord : 0 net, 1 fondu depuis l'axe ; 0,2 par défaut. |
| `Entity setLightSize(float width, float height) const` | `setLightSize(e, w, h)` | M10, lumières de surface. Taille en mètres, plus de 0 : rectangle `width` × `height`, disque de diamètre `width` (`height` non lu). Sinon refusé (avertissement). |
| `Entity setTwoSided(bool twoSided) const` | `setTwoSided(e, b)` | M10, lumières de surface. `true` : éclaire des deux côtés ; `false` (défaut) : seulement là où va `direction`. |
| `Entity setInstanced(bool instanced) const` | `setInstanced(e, i)`, `bool instancedOf(e) const` | Cubes, sphères, plans : dessinés avec les autres formes du même genre en un appel (défaut) ou seuls (`false`). Modèles et formes texturées : toujours seuls, `true` refusé (avertissement). §16. |
| `Entity setShadow(Shadow flags) const` | `setShadow(e, f)` | Drapeaux d'ombre (§8). |
| `Entity setShadowImportance(ShadowImportance importance) const` | `setShadowImportance(e, i)` | `Hero`/`Normal`/`Minor` (§8). |
| `Entity setShadowResolution(std::uint32_t pixels) const` | idem | Lumières. |
| `Entity setShadowResolution(ShadowResolution pixels) const` | idem | Lumières, deux images (§8). |
| `Entity setShadowPriority(int priority) const` | idem | Lumières. |
| `Entity setSourceRadius(float metres) const` | `setSourceRadius(e, m)` | M10 L4, ponctuelles, projecteurs, lumières de surface (« Source Radius » d'Unreal). Rayon de **cette** lumière pour les ombres douces : 0,1 m par défaut, sa vraie taille pour une surface ; 0 : ombre nette ; négatif : par défaut ; non fini : refusé. Réglage par entité : deux lampes du même type peuvent avoir deux tailles (test « M10-L4b source size per light… »). |
| `Entity setSourceAngle(float degrees) const` | `setSourceAngle(e, d)` | M10 L4, soleil (« Source Angle » d'Unreal). Diamètre apparent en degrés de **ce** soleil : 0,5357 par défaut (le vrai soleil) ; plus grand, ombres plus floues ; 0 : nette. |
| `Entity setShadowMaxDistance(float metres) const` | `setShadowMaxDistance(e, m)` | Formes et modèles ; 0 : sans limite. |
| `Entity setLod(std::vector<DetailLevel> levels) const` | `bool setLod(e, l)` | Modèles (§7). |
| `Entity setShadowLod(std::vector<DetailLevel> levels) const` | `bool setShadowLod(e, l)` | Formes et modèles (§7). |
| `Group group() const` | — | Son groupe (un `Group` vide s'il n'en a pas). |
| `Entity inherit(GroupSetting setting) const` / `Entity inherit() const` | — | Rend un réglage (ou tous) au groupe (§6). |
| `bool exists() const` | `exists(e)` | L'objet existe encore. |
| `Position position() const` | `positionOf(e)` | **Copie** (attention : `Scene::position(e)` rend une référence). |
| `Vec3 scale() const` | `scaleOf(e)` | Échelle. |
| `Vec3 rotation() const` | `rotationOf(e)` | Degrés ; peut différer du triplet donné (même rotation). |
| `bool visible() const` | `visibleOf(e)` | Ce que `setVisible` a demandé, même inactif. |
| `bool active() const` | `activeOf(e)` | Faux après `setActive(false)` (le sien ou celui de son groupe) ; faux pour un objet détruit. |
| `void destroy() const` | `destroy(e)` | Détruit l'objet et ce qui lui est rattaché. |

Règles de la poignée :
- Scène partie (changement, fin du jeu) : chaque setter **écrit un avertissement, ne fait rien** et rend l'objet ; `exists()` est faux.
  Le numéro de scène est vérifié, même si le lien a été réutilisé.
- `Entity` fait d'un `orosmo::scene::Entity` brut : ne connaît aucune scène, setters sans effet (avertissement) ; utiliser les
  appels de `Scene`.
- Ne doit pas survivre à son `Game` (G662).

**Inactif (`setActive(false)`, lot 34, A119).** Caché et sans ombre (comme `setVisible(false)`) ; ses sons en pause, y compris
ceux lancés sur lui ensuite (`playSoundOn` rend un `Sound` en pause), que `resumeSounds`, `resumeSoundsOf` et `Sound::resume`
ne relancent pas ; plus un obstacle pour le son ; animation figée (`play` demandé pendant ce temps repart de 0 au retour).
Gardés : place, réglages, groupe, nom, obstacle, niveaux de détail. Listé par `objects()` (`ObjectInfo::active`), `find`, F12
(console `objects` : « (inactive) » ; Entities : « boss (model, inactive) »). `setActive(true)` : dessiné si `visible()`, sons
repris (sauf ceux mis en pause par le jeu), animation au même temps. Détruit inactif : ses sons s'arrêtent (`SoundEnd::Stopped`),
quel que soit `AfterDestroy`. Le code du jeu n'est pas arrêté (`fixedUpdate` le déplace encore) ; l'API simple n'a pas de
physique à elle. Rien sur les objets accrochés par `app().world().setParent` (G790). Une lumière inactive (API-40, A126) :
ni lumière, ni ombre, ni place dans l'atlas des ombres ; intensité, couleur et réglages d'ombre gardés ; F12 la dit inactive.

### Lire, écrire, détruire depuis la scène [S, FP]

| Signature | Rôle / contraintes |
| --- | --- |
| `Position &position(Entity entity)` | Lecture-écriture : `position(joueur).x += 1`. **Ne pas garder la référence** (créer ou détruire un objet la déplace). Objet absent : avertissement et référence factice. Marque l'objet comme déplacé. |
| `Position positionOf(Entity entity) const` | Copie, rien n'est marqué ; plusieurs fils peuvent lire tant qu'aucun n'écrit. |
| `void setPosition(Entity entity, Position where)` | Place et recalcule tout de suite. |
| `Position &scale(Entity entity)` | Lecture-écriture de l'échelle (type `Position`, soit un `dvec3`). |
| `Vec3 scaleOf(Entity entity) const` | |
| `void setScale(Entity entity, Vec3 scale)` / `void setScale(Entity entity, float uniform)` | |
| `void setRotation(Entity entity, Vec3 degrees)` / `Vec3 rotationOf(Entity entity) const` / `void rotate(Entity entity, Vec3 degrees)` | |
| `void setVisible(Entity entity, bool visible)` / `bool visibleOf(Entity entity) const` | |
| `void setActive(Entity entity, bool active)` / `bool activeOf(Entity entity) const` | Lot 34 : gardé sans effet, et de retour (`Entity::setActive`). |
| `void setInstanced(Entity shape, bool instanced)` / `bool instancedOf(Entity shape) const` | Forme dessinée avec les autres de son genre (défaut) ou seule (lot 26, §16). |
| `void destroy(Entity entity)` | Avec ses enfants (`app().world().setParent`), et libère modèles, niveaux, textures, réglages ; il quitte son groupe ; ses sons suivent `setSoundsAfterDestroy`. Peut attendre le GPU si l'objet a des niveaux (G612). |
| `bool exists(Entity entity) const` | |

Coût : `position`/`setPosition`/`positionOf` sont bon marché. Créer une forme ne crée ni maillage, ni programme, ni pipeline
(lot 26 : un maillage unité par genre et par scène, préparé au début de la scène, §16) ; une forme `setInstanced(false)` fait
un maillage par taille et couleur ; un modèle par appel de `model`.

---

## 6. Groupes : `Group`

Un ensemble d'objets **d'une même scène** avec des réglages communs (rien à voir avec `oro::Scene`).

```cpp
Group decor = group("decor");                                   // même nom -> même groupe ; "" -> un nouveau à chaque fois
decor.setShadow(Shadow::Static).setShadowMaxDistance(60.0f);    // pour tous ses objets
decor.plane({.size = {12, 1, 12}, .color = Color::green});      // créé dans le groupe
decor.cube({.position = {3, 0.75f, -1}}).setShadow(Shadow::Dedicated);   // son choix : le groupe n'y touche plus
decor.add(vieilArbre);                                          // un objet de la scène fait ailleurs
```

| Signature | Rôle |
| --- | --- |
| `Group() noexcept` / `explicit operator bool() const` | Poignée vide ; vrai si le groupe existe. |
| `std::string name() const` | |
| `Entity cube(const Shape &shape = {}) const`, `sphere`, `plane` | Créés dans le groupe. |
| `Entity model(const std::string &path, const ModelDesc &desc = {}) const` / `Entity model(orosmo::assets::Model data, const ModelDesc &desc = {}) const` | |
| `Entity object(const std::string &name, const ModelDesc &desc = {}) const` | Objet de fichier créé dans ce groupe. |
| `bool add(Entity object) const` | Objet de cette scène fait ailleurs ; faux (et message) pour un objet d'une autre scène ou absent. L'ajouter à un autre groupe le **déplace**. |
| `bool remove(Entity object) const` | Il garde ce qu'il a. |
| `bool contains(Entity object) const` / `std::vector<Entity> members() const` | |
| `Group setShadow(Shadow flags) const` | `Cast, NoCast, Static, Dynamic, Ordinary, Dedicated, Hero, Normal, Minor`. |
| `Group setShadowMaxDistance(float metres) const` | 0 : sans limite. |
| `Group setLod(std::vector<DetailLevel> levels) const` | Modèles ; chaque objet charge ses propres niveaux. |
| `Group setShadowLod(std::vector<DetailLevel> levels) const` | Formes et modèles. |
| `Group setVisible(bool visible) const` | |
| `Group setAnimationEndPose(AnimationEndPose pose) const` | API-41 : `setAnimationEndPose` de chaque modèle qui n'a pas choisi lui-même. |
| `Group setActive(bool active) const` / `bool active() const` | Lot 34 : `setActive` de chaque membre qui n'a pas choisi lui-même ; ses lumières aussi (API-40). `active()` : ce que le groupe définit (vrai s'il ne définit rien). |
| `Group setContributeGI(bool contributes = true) const` | M10 L7c-7 : `setContributeGI` de chaque forme qui n'a pas choisi elle-même ; une forme ajoutée ensuite le prend. M10 L7c-8 : et de chaque modèle fixe du groupe (un modèle animé est passé, sans message). |
| `Group unset(GroupSetting setting) const` | Le groupe ne définit plus ce réglage ; les objets **gardent** leur valeur du moment. |
| `Group move(Position delta) const` | Décale chaque objet (sauf ceux accrochés à un autre objet du groupe, qui le suivent). |
| `Group setPosition(Position where) const` / `Position position() const` | Origine du groupe ((0, 0, 0) pour `group`, emplacement de `loadGroup`) ; la changer déplace tout de la différence. |
| `void destroy() const` | Objets (et leurs enfants) et groupe. |
| `void dissolve() const` | Le groupe seulement ; les objets restent tels quels. |
| `friend bool operator==(const Group &, const Group &)` | Même groupe (pas deux homonymes de scènes différentes). |

`GroupSetting` : `Cast, Static, Dedicated, ShadowDistance, ShadowLod, Lod, Visible, Receive, Active, AnimationEndPose` (API-41), `ContributeGI` (M10 L7c-7).

`setVisible` et `setActive` sont deux réglages à part : un membre est dessiné s'il est visible **et** actif. Le groupe qui
cache ses membres ne les rend pas inactifs, et l'inverse ; chacun suit la règle « l'objet l'emporte » de son côté.

**Priorité objet > groupe.** Un réglage du groupe est « défini ou non » (`std::optional` interne) ; ce qu'il ne définit pas,
l'objet le garde. Ce qu'un objet règle lui-même (par `Entity::setXxx`, `Scene::setXxx(e, …)`, un drapeau d'ombre, ou son fichier
`.object.json`) **lui appartient** et l'emporte sur le groupe, maintenant et plus tard. `objet.inherit(GroupSetting::Visible)`
(ou `inherit()` pour tout) le rend au groupe : la valeur du groupe s'applique s'il en définit une.

Limites : un seul niveau (pas de groupe dans un groupe), un groupe par objet, pas de rotation ni d'échelle de groupe après coup
(G661). Lumières : acceptées par `add`, mais visibilité sans effet et ombres non réglées par le groupe. Un `Group` dont le
groupe est parti (avec sa scène) ne fait rien et écrit un message. [FP] pour tous les appels.

---

## 7. Niveaux de détail

```cpp
struct MeshSource  { std::string file{}; std::shared_ptr<const orosmo::assets::Model> data{}; };
inline MeshSource mesh(std::string file);
MeshSource mesh(orosmo::assets::Model data);
struct DetailLevel { MeshSource mesh; float distance = 0.0f; };
```

| Signature | Rôle |
| --- | --- |
| `bool setLod(Entity model, std::vector<DetailLevel> levels)` [S, FP] | Ce qui est **dessiné** loin de la caméra. Modèles seulement (une forme : refus). Distances croissantes ; `{}` retire. Faux (et message) si refusé. Modèle animé (ANIM-07) : chaque niveau joue les clips du modèle, au même temps : ses propres clips aux mêmes noms (étirés à la même durée), ou ceux du modèle sur un squelette aux mêmes noms d'os (moins d'os permis, mêmes parents) ; sinon refusé, le message nomme les clips et les os en cause, les niveaux d'avant restent (faux quand le modèle est là ; un modèle qui attend son fichier, `desyncStart` : vrai, vérifié à son arrivée, le refus seulement écrit au journal). Même règle pour `setShadowLod` d'un modèle animé. |
| `bool setShadowLod(Entity object, std::vector<DetailLevel> levels)` [S, FP] | Ce qui **projette l'ombre** loin de la caméra ; formes et modèles, avec `enableShadows()`. Indépendant de `setLod`. |
| `Entity::setLod` / `Entity::setShadowLod`, `Group::setLod` / `Group::setShadowLod` | Mêmes effets, chaînés (l'échec est seulement écrit). |

```cpp
heros.setLod({{mesh("heros_moyen.glb"), 20.0f}, {mesh("heros_loin.glb"), 60.0f}});
heros.setShadowLod({{mesh("heros_ombre.glb"), 10.0f}});
heros.setLod({});   // retire
```

- Le niveau est posé à la place, la rotation et l'échelle de l'objet : pour une forme, il doit avoir la taille de `Shape::size`.
- Un niveau joue les clips de même nom ; sans le clip, il reste au repos ; un fondu n'est pas repris (G614).
- Bascule nette, distance mesurée de la caméra à l'origine de l'objet, pas de taille à l'écran (G613).
- **Coût** : chaque objet charge ses propres niveaux (un modèle par niveau et par objet, G612) : à demander dans `start`, pas à
  chaque image. Retirer ou remplacer des niveaux attend le GPU.

### Fabriquer un maillage avec `MeshBuilder`

`orosmo::renderer::MeshBuilder` (déjà inclus par `orosmo.hpp`) construit sommets et triangles :
`addVertex`, `addTriangle`, `addQuad`, `addBox(halfExtents, color, center)`, `addPlane(size, color, center, uvScale)`,
`addSphere(const glm::vec3 &radii, const glm::vec4 &color = glm::vec4(1.0f), const glm::vec3 &center = glm::vec3(0.0f), std::uint32_t rings = 16, std::uint32_t segments = 24)`,
puis `vertices()` / `indices()`. **Il n'existe pas de passage direct `MeshBuilder` → `mesh()`** : il faut recopier dans un
`orosmo::assets::Model`, comme `sphereModel` de l'exemple (`scenes/balle.hpp`) :

```cpp
#include <orosmo/assets/model.hpp>
inline orosmo::assets::Model sphereModel(oro::Color color, std::uint32_t rings, std::uint32_t segments)
{
    namespace as = orosmo::assets;
    orosmo::renderer::MeshBuilder builder;
    builder.addSphere(glm::vec3(0.5f), glm::vec4(1.0f), glm::vec3(0.0f), rings, segments); // diamètre 1 m
    as::MeshPrimitive primitive;
    for (const auto &v : builder.vertices())
    { primitive.positions.push_back(v.position); primitive.normals.push_back(v.normal); primitive.uv0.push_back(v.uv); }
    primitive.indices = builder.indices();
    primitive.material = 0;
    as::Model model;
    model.meshes.push_back({"sphere", {primitive}});
    model.materials.push_back({});
    model.materials.back().baseColorFactor = {color.r, color.g, color.b, color.a};
    model.materials.back().metallicFactor = 0.0f;
    model.nodes.resize(1); model.nodes[0].mesh = 0;
    model.scenes.push_back({"scene", {0}}); model.defaultScene = 0;
    return model;
}

Group bornes = group("bornes");
bornes.setLod({{mesh(sphereModel(Color::red, 8, 12)), 12.0f}, {mesh(sphereModel(Color::red, 4, 6)), 25.0f}})
      .setShadowLod({{mesh(sphereModel(Color::red, 4, 6)), 10.0f}});
bornes.model(sphereModel(Color::red, 24, 48), {.position = {0, 0.5f, -10}});
balle.setShadowLod({{mesh(sphereModel(Color::white, 6, 8)), 20.0f}});   // une forme : son ombre seulement
```

Dans un fichier d'objet, `lod[]` et `autoLod` (simplification automatique) font la même chose sans code (§11).

---

## 8. Ombres

Rien ne marche sans `game.enableShadows(...)` dans `main` : le soleil (`sunLight`) projette alors, cubes et sphères projettent,
toutes les formes reçoivent.

### Qualité (`ShadowQuality`, `src/app/simple.cpp` `shadowSettings`)

| | `High` (défaut) | `Medium` | `Low` |
| --- | --- | --- | --- |
| Cascades / résolution d'une cascade | 4 / 1024 | 3 / 512 | 2 / 256 |
| Réserve (atlas) | 4096 | 2048 | 1024 |
| Ombre dédiée | 1024 | 512 | 256 |
| Portée des ombres du soleil | 80 m | 60 m | 40 m |
| Filtrage PCF | rayon 1 | rayon 1 | aucun |
| Vues redessinées par image au plus | 8 | 6 | 4 |

### Drapeaux `Shadow` (combinés avec `|`)

Règle : **seul ce qui est nommé change**. Deux contraires dans un appel, ou un drapeau qui ne convient pas à l'objet : **l'appel
entier est refusé** (message), rien ne change. `Shadow::None` ne change rien. `has(Shadow set, Shadow flags)` teste.

| Drapeau | Pour | Effet précis |
| --- | --- | --- |
| `Cast` / `NoCast` | formes, modèles, lumières | Projette une ombre ou non (lumière : elle produit des ombres ou non). Défaut : cubes et sphères oui, plans non. |
| `Receive` | formes, modèles | Accepté, ne fait rien (tout objet reçoit déjà). |
| `NoReceive` | — | **Toujours refusé** (G660) : le moteur n'a pas de réception par objet. |
| `Static` / `Dynamic` | **formes** seulement | Ne bouge pas : une lumière `Cached` dessine son ombre une fois et la garde ; avec deux résolutions, elle va dans l'image fine. Refusé sur un modèle ou une lumière. |
| `Cached` / `Uncached` | **lumières** | Cache : seul ce qui bouge est redessiné à chaque image. Refusé sur une forme. |
| `Dedicated` / `Ordinary` | formes, modèles | Ombre dans une image à soi, cadrée sur l'objet, bien plus nette (résolution fixée par la qualité, jamais réduite), sous chaque lumière ombrée qui l'atteint : soleil, projecteurs, ponctuelles (M10 L8). Réglage par objet, même si le maillage est partagé. |
| `Hero` | formes, modèles | = `Dedicated`, sans distance propre (celle de la scène reste). |
| `Normal` | formes, modèles | = `Ordinary`, sans distance propre. |
| `Minor` | formes, modèles | = `Ordinary`, pas d'ombre au-delà de 15 m. |

Dans un même appel, le réglage prêt (`Hero`/`Normal`/`Minor`) passe d'abord : `Minor | Dedicated` est dédiée avec la distance
de `Minor`. Deux réglages prêts ensemble : refus. `setShadow` ou `setShadowMaxDistance` appelés ensuite l'emportent.

Ombres dédiées : pas de limite de nombre, avertissement au-delà de 8 ; quand l'atlas est plein (environ 12 en `High`, 13 en
`Medium`, 14 en `Low`, moins avec des projecteurs ombrés ; une image par objet ET par lumière), les plus loin de la caméra gardent
l'ombre ordinaire. Le cadre suit la pose d'un modèle animé ou de son modèle d'ombre (`setShadowLod`). Une image dédiée n'est
redessinée que si l'objet, sa pose, la lumière ou le cadre change, et entre alors dans le budget de mises à jour ; coût mesuré
dans `docs/STATUS.md` (« M10 lot L8 »). Une taille demandée (`setShadowResolution`, `.fixed`, `.moving`) réduite pour tenir dans
l'atlas est signalée au journal, une fois par changement.

### Appels d'ombre

| Signature | Rôle |
| --- | --- |
| `void setShadow(Entity object, Shadow flags)` [S, FP] | Drapeaux (forme non chaînée). |
| `void setShadowImportance(Entity object, ShadowImportance importance)` [S, FP] | `ShadowImportance::Hero, Normal, Minor` : identique aux drapeaux. |
| `void setShadowResolution(Entity light, std::uint32_t pixels)` [S, FP] | Au plus tant de pixels de côté (puissance de deux, ≥ 64) ; 0 : celle de la qualité. |
| `void setShadowResolution(Entity light, ShadowResolution pixels)` [S, FP] | `{.fixed = 4096, .moving = 1024}` : le décor `Static` dans une image fine gardée, le reste redessiné dans une plus grossière. 0 : celle de la qualité ; les deux à 0 : une seule image. **Réduit en silence** pour tenir dans l'atlas (`High` : 4096 → 2048 près, 1024 loin ; G623). |
| `void setShadowPriority(Entity light, int priority)` [S, FP] | Plus haut : servie d'abord quand la place ou le budget manque. |
| `void setSourceRadius(Entity light, float metres)` / `void setSourceAngle(Entity sun, float degrees)` [S, FP] | M10 L4 : taille de la lumière `light` (ou du soleil `sun`) seule pour `game.setSoftShadows(true)` ; les autres lumières gardent la leur (voir `Entity`). |
| `void setShadowMaxDistance(Entity object, float metres)` [S, FP] | Distance propre de l'objet (0 : sans limite), l'emporte sur celle de la scène. |
| `void setShadowMaxDistance(float metres)` [S, FP] | Tous les objets de la scène sans distance propre. |
| `bool setShadowLod(Entity object, std::vector<DetailLevel> levels)` [S, FP] | §7. |
| Anciens : `void setCastShadows(Entity shape, bool casts)`, `void setStatic(Entity shape, bool fixed = true)`, `void setShadowCached(Entity light, bool cached = true)` | = `Cast`/`NoCast`, `Static`/`Dynamic`, `Cached`/`Uncached`. Toujours là. |

Hiérarchie des distances : objet (`Entity`/`Scene::setShadowMaxDistance(e, m)`, fichier) > groupe > scène
(`setShadowMaxDistance(m)`) > jeu (`game.setShadowMaxDistance`) > portée de la qualité.

```cpp
game.enableShadows(ShadowQuality::Medium);
const Entity soleil = sunLight({-0.5f, -0.8f, -0.4f}).setShadow(Shadow::Cached).setShadowResolution({.fixed = 4096, .moving = 1024});
plane({.size = {12, 1, 12}}).setShadow(Shadow::Static);          // reçoit seulement, dessiné une fois
heros.setShadow(Shadow::Hero);
caillou.setShadow(Shadow::Minor);
```

---

## 9. Lumières et caméra

| Signature | Rôle |
| --- | --- |
| `Entity sunLight(Vec3 direction, Color color = Color::white, float intensity = 0.85f)` [S, FP] | Lumière directionnelle ; `direction` va du soleil vers le sol. Projette des ombres si `enableShadows`. |
| `Entity pointLight(Vec3 position, Color color = Color::white, float intensity = 1.0f, float range = 10.0f)` [S, FP] | Lumière ponctuelle ; se déplace par `setPosition(lampe, …)`. Avec `enableShadows`, projette une ombre (six faces) si on le demande : `setShadow(Shadow::Cast)` ; au plus quatre. |
| `Entity ambientLight(float intensity, Color color = Color::white)` [S, FP] | Lumière ambiante. |
| `Entity spotLight(Vec3 position, Vec3 direction, float angleDegrees = 30.0f, Color color = Color::white, float intensity = 1.0f, float range = 10.0f)` [S, FP] | API-40. Projecteur : un cône depuis `position` vers `direction`, `angleDegrees` = demi-ouverture ; bord adouci (`setSpotSoftness`, 0,2). Projette une ombre si `enableShadows` (au-delà de 85° : comme une ponctuelle), avec `setShadow`, `setShadowResolution`, `setShadowPriority`. |
| `void setSpotAngle(Entity spot, float degrees)` / `void setSpotSoftness(Entity spot, float softness)` | API-40 : `Entity::setSpotAngle`, `Entity::setSpotSoftness`. |
| `Entity areaLight(Vec3 position, Vec3 direction, float width, float height, Color color = Color::white, float intensity = 1.0f, float range = 10.0f)` | M10 (REN-42). Lumière de surface rectangulaire `width` × `height` (m), centrée sur `position`, qui éclaire là où va `direction` (une face). Force : celle d'un `sunLight` si elle remplissait tout le ciel ; plus petite ou plus loin, en proportion de la part du ciel qu'elle couvre. Largeur horizontale (selon x si elle regarde droit en haut ou en bas) ; tournée avec l'objet. Ombre d'un projecteur au centre (75°) si `enableShadows`. Taille ≤ 0 : 1 m (avertissement). |
| `Entity diskLight(Vec3 position, Vec3 direction, float radius, Color color = Color::white, float intensity = 1.0f, float range = 10.0f)` | M10 (REN-42). La même, en disque de rayon `radius` (m). |
| `void setLightSize(Entity light, float width, float height)` / `void setTwoSided(Entity light, bool twoSided)` | M10 : `Entity::setLightSize`, `Entity::setTwoSided`. |
| `void setGlow(Entity object, Color color, float strength = 1.0f)` / `void removeGlow(Entity object)` | API-40 : `Entity::setGlow`, `Entity::removeGlow`. |
| `void setEmissiveLighting(Entity object, bool lights = true)` / `bool emissiveLightingOf(Entity object) const` | M10 L5 : `Entity::setEmissiveLighting`, `Entity::emissiveLighting`. |
| `void setRoughness(Entity shape, float roughness)` | M10 L3 : `Entity::setRoughness`. |
| `void setTransmission(Entity object, float factor, float ior = 1.5f)` / `void setVolume(Entity object, float thickness, Color attenuationColor = {1, 1, 1}, float attenuationDistance = 0.0f)` / `void setTransmissionTexture(Entity object, const std::string &path)` | M10 bis L20 : `Entity::setTransmission`, `Entity::setVolume`, `Entity::setTransmissionTexture`. |
| `void setMetallic(Entity shape, float metallic)` | M10 L3 : `Entity::setMetallic`. |
| `void irradianceVolume(Vec3 from, Vec3 to, float spacing = 1.0f)` | M10 L6. Grille d'irradiance (*Irradiance Volume*, *Light Probe Group*) : la boîte de `from` à `to` remplie de sondes à `spacing` m au plus l'une de l'autre (même grille sur toutes les machines) ; dedans, la lumière rebondit (un sol blanc près d'un mur rouge rosit), dehors l'ambiante comme avant. M10 bis L12 : jusqu'à 8 par scène, un appel avec une autre boîte **en ajoute une** (la même boîte change son écart ; `spacing` 0 les retire toutes) ; où elles se chevauchent, la plus fine l'emporte (la première donnée à écart égal), avec un fondu d'une demi-cellule. 32 768 sondes au plus en tout (sinon avertissement, rien ne change). Avec `game.enableGlobalIllumination()`. |
| `void probeCascades(bool on = true)` | M10 bis L12. Sondes qui suivent la caméra (cascades de SDFGI dans Godot, volumes qui défilent de DDGI) : 2, 3 ou 4 boîtes de sondes centrées sur la caméra (selon la qualité de `enableGlobalIllumination`), plus fines près d'elle, qui se décalent d'une cellule à la fois et ne capturent que les sondes qui entrent. La lumière rebondit autour de la caméra même hors des `irradianceVolume` ; dans un volume plus fin, le volume l'emporte. Éteint par défaut ; avec `game.enableGlobalIllumination()` (compute shaders). Pas cuites : coupées quand `bakedLighting` est chargé. |
| `void reflectionProbe(Vec3 position, Vec3 size)` | M10 L6. Sonde de reflet (*Reflection Probe*) en `position`, boîte de `size` m centrée sur elle : ce qui brille dedans (`roughness` bas) reflète la scène vue de là, même hors de l'écran. 8 par scène au plus ; une rafraîchie par image pendant une mise à jour, aucune quand rien ne change. Avec `game.enableGlobalIllumination()`. |
| `void bakedLighting(std::string file)` | M10 L7. Fichier de l'éclairage précalculé de la scène (*Lighting Data Asset* d'Unity), relatif au dossier des assets (`game.assetDirectory()`) ou absolu. Avec `game.enableBakedLighting()`, lu au démarrage de la scène : la lumière de `irradianceVolume` et `reflectionProbe` en vient, sans capture. Fichier absent : message, et la scène comme sans lui. Vide : aucun. |
| `void setLightMode(Entity light, LightMode mode)` | M10 L7 : `Entity::setLightMode`. |
| `void lightmapResolution(float texelsPerMetre)` | M10 L7c-7. Texels par mètre des lightmaps de la scène (*Lightmap Resolution* d'Unity), à la place de ceux de la qualité (10 en Medium) ; `setLightmapScale` le multiplie par objet. Plus de 0 et au plus 1000 ; 0 : ceux de la qualité. |
| `void setContributeGI(Entity object, bool contributes)` / `setReceiveGI` / `setLightmapScale` / `setLightmapResolution` / `bool contributeGIOf(Entity object) const` | M10 L7c-7 : `Entity::setContributeGI`, `setReceiveGI`, `setLightmapScale`, `setLightmapResolution`, `contributeGI`. |
| `void setBakedPath(Entity light, std::vector<Position> points, int keyframes = 5)` / `void setPathPosition(Entity light, float t)` | M10 L7d : `Entity::setBakedPath`, `Entity::setPathPosition`. |
| `void placeCamera(Vec3 position, Vec3 lookingAt)` [S, FP] | Place la caméra (pas une `Entity`). Remise à (0, 2, 6) → origine à chaque changement de scène. |

Réflexions (M10 L3) : `game.enableReflections()` avant `run`, puis `roughness` / `setRoughness` sur les formes. Seul ce qui est à l'image
est reflété (rien de ce qui est hors du cadre, derrière la caméra ou caché), et la réflexion s'éteint près des bords (G916 à G921) ;
avec une `reflectionProbe` et `game.enableGlobalIllumination()`, un rayon perdu prend le reflet de la sonde.

Éclairage global (M10 L6) : `game.enableGlobalIllumination()` avant `run`, puis `irradianceVolume` (plusieurs, M10 bis L12),
`probeCascades` et `reflectionProbe` dans la scène ; les objets lumineux (`setGlow`) éclairent leurs voisins par la grille. Voir [Éclairage global](/guides/rendu-3d/eclairage-global/)
(limites : G960 à G968, G1170 à G1179).

Éclairage précalculé (M10 L7) : `game.enableBakedLighting()` avant `run`, `bakedLighting("lighting/scene.oglight")` et
`setLightMode(LightMode::Baked)` dans la scène ; `orosmo bake` (M10 L7b) cuit toutes les scènes qui déclarent un fichier, ou le
jeu lancé avec `--bake-lighting` écrit le fichier de la première ; ensuite le jeu le relit sans capture. Lightmaps (M10 L7c-7) :
`setContributeGI()` sur les formes fixes ; elles sont cuites dans le même fichier, sans grille de sondes s'il n'y en a pas, et
relues au démarrage de la scène (repli si la scène a changé). Une lumière sur un chemin connu (M10 L7d) :
`setBakedPath(points, keyframes)` puis `setPathPosition(t)` en jeu ; ses keyframes sont des sondes seules, sans lightmap (G1077).
Voir [Éclairage précalculé](/guides/rendu-3d/eclairage-precalcule/) (limites : G970 à G977, G1000 à G1004, G1045 à G1049,
G1070 à G1077).

Pas de changement de direction du soleil, pas de lecture de la caméra (position, angle de vue)
dans l'API simple : `app().camera()` (§17). Les lumières sont détruites avec la scène.

```cpp
lampe = pointLight({0, 2, 0}, Color::yellow, 1.5f, 6.0f);
const Position moi = positionOf(joueur);
const Vec3 ici{float(moi.x), float(moi.y), float(moi.z)};   // Position (double) -> Vec3 (float) à la main
placeCamera(ici + Vec3{0, 9, 8}, ici);
setPosition(lampe, {moi.x, 2.0, moi.z});
```

### Calcul sur le GPU (API-42)

En-tête `orosmo/app/simple_compute.hpp` (inclus par `orosmo.hpp`). Guide et exemple d'érosion :
[Calcul sur le GPU](/guides/application/calcul-gpu/).

| Signature | Rôle |
| --- | --- |
| `Compute compute(const std::string &path, const std::vector<std::pair<std::string, std::string>> &defines = {})` [S, FP] | Compute shader GLSL 450 de `assets/` (ou chemin absolu). Erreur de compilation : `fichier:ligne` au journal, `Compute` vide (`ok()` faux, `error()`), le jeu continue. Rechargé à chaud en debug et dev. |
| `GpuBuffer gpuBuffer<T>(std::size_t count)` [S, FP] | `count` éléments de `T` (copiable bit à bit), à zéro. |
| `GpuImage gpuImage(std::uint32_t w, std::uint32_t h, GpuFormat format = GpuFormat::RGBA8)` [S, FP] | Image 2D de stockage, à zéro. `GpuFormat` : `R32F`, `RG32F`, `RGBA16F`, `RGBA8`, `R32UI`. |
| `Entity heightPlane(const GpuImage &heights, const HeightPlane &plane = {})` [S, FP] | Grille déplacée par le canal rouge de l'image (`size.y` par unité), normales recalculées, éclairée, sans ombre. `HeightPlane` : `position`, `size`, `color`, `colors` (image), `resolution`. |
| `Effect addEffect(const std::string &path, defines = {})` [S, FP] | Calcul sur l'image de la scène, avant l'interface, dans l'ordre des appels. Slot 0 : `sampler2D` (l'image) ; slot 1 : `image2D` (`OROSMO_EFFECT_FORMAT`, le résultat) ; slots 2 à 7 au jeu. `Effect::remove()`. |
| `bool computeAvailable() const` [S] | Le périphérique a le calcul et les tampons de stockage (`Capabilities`) ; sinon les appels ci-dessus refusent avec un message. |
| `Compute::bind(slot, tampon)`, `bind(slot, image)`, `set(nom, valeur)`, `params(const T &)` | `set = 0`, slots 0 à 7. Paramètres par nom dans le bloc `push_constant` (nombre, `Vec2`, `Vec3`, `Vec4` ; 128 octets au plus), lus au moment du `run`. Chaînables. |
| `Compute::run(gx, gy = 1, gz = 1)`, `runOver(w, h = 1, d = 1)` | Mis en file **dans l'ordre des appels**, joué à l'image en cours après `update`, avant le dessin de la scène ; barrières posées par le moteur. |
| `GpuBuffer::write(valeurs, first = 0)`, `GpuImage::write(valeurs)` | `std::span` ou `std::vector` ; données copiées tout de suite, envoyées dans l'ordre des appels. |
| `read([](std::span<const T> v) { … })` | Asynchrone : rappel une fois, sur le fil principal, au début de l'image `F + framesInFlight + 1` (3 images plus tard par défaut). Oublié au rechargement du code et à la sortie de la scène. |
| `swap(a, b)` | Ping-pong : échange les ressources de deux tampons (ou images) de même taille et format ; les copies des poignées, les formes et les plans suivent. |
| `Shape::image` | Une `GpuImage` comme texture d'une forme (`cube`, `sphere`, `plane`), sans repasser par le CPU. |

Vie : tout est libéré à la sortie de la scène (ce qu'un `Monitor` crée vit avec lui) ; les poignées sont gardables par
`OROSMO_KEEP`. Résultats float non identiques au bit près d'un GPU à l'autre : entiers ou virgule fixe pour un résultat
identique partout.

---

## 10. Son

Fichiers WAV, MP3, FLAC, OGG ; chemins relatifs depuis le programme, puis ses ressources. Sans carte son (CI, `--headless`),
tout marche en silence et les sons avancent au temps des images. **Un fichier illisible arrête le jeu.** Tous les appels sont
[S, FP] (un `Service` ou un fil ne joue pas de son, G644).

### Jouer

| Signature | Rôle |
| --- | --- |
| `Sound playSound(const std::string &sound)` ; `Sound playSound(const std::string &sound, const SoundOptions &options)` | Non placé, entendu pareil partout. |
| `Sound playSoundAt(const std::string &sound, Position where)` ; `(..., Position where, const SoundOptions &options)` | Placé en 3D (plus faible au loin, gauche/droite). |
| `Sound playSoundOn(const std::string &sound, Entity object)` ; `(..., Entity object, const SoundOptions &options)` | Part de l'objet et le suit. |
| `Sound playMusic(const std::string &file, const SoundOptions &options = {})` | Un fichier ; non placé, en boucle, mix `Music`. |

`sound` (lot 28) : le nom d'un son déclaré (scène ou monitor, puis commun) est cherché d'abord, joué avec ses règles ; sinon c'est
un fichier. Ni l'un ni l'autre : message une fois, `Sound` vide, le jeu continue. Un fichier qui existe mais ne se lit pas : arrêt
du jeu avec son nom. Des options données avec un nom déclaré remplacent, champ par champ, celles de la déclaration (un champ à sa
valeur par défaut ne remplace rien, G704) ; les règles restent.

```cpp
struct SoundOptions {
    std::string_view category{};   // une catégorie de createSoundCategory : elle décide du mix
    std::optional<Mix> mix{};      // défaut Effects (playMusic : Music)
    float volume = 1.0f;           // 1 : tel qu'enregistré
    std::optional<bool> loop{};    // défaut : une fois (playMusic : en boucle)
    float fadeIn = 0.0f;           // secondes
    float distance = 2.0f;         // sons placés : plein volume jusque-là, moitié à chaque doublement
    float range = 0.0f;            // sons placés : muet au-delà (0 : sans limite)
    std::optional<AfterDestroy> afterDestroy{};   // pour playSoundOn
};
inline constexpr SoundOptions Loop{.loop = true};   // playSoundOn("moteur.wav", voiture, Loop)
```

`Sound` (copiable, à garder ou ignorer ; une fois fini, chaque appel ne fait rien) : `bool playing() const`,
`explicit operator bool() const`, `void setVolume(float)`, `float volume() const`, `void pause()`, `void resume()`,
`bool paused() const`, `void stop()`, `void fadeOut(float seconds)`, `std::string file() const`, `std::string category() const`,
`orosmo::scene::Entity object() const`.

### Fin d'un son : `onEnd` (lot 31)

| Signature | Rôle |
| --- | --- |
| `Sound &Sound::onEnd(std::function<void()> code)` | `code` une fois quand le son a été joué **jusqu'au bout tout seul** ; pas s'il est arrêté ; jamais pour un son en boucle. Rend le `Sound` (chaînable). |
| `Sound &Sound::onEnd(std::function<void(SoundEnd why)> code)` | `code` à **chaque** fin, avec la raison : `SoundEnd::Finished` (joué jusqu'au bout) ou `SoundEnd::Stopped` (`stop`, `fadeOut`, `stopSounds...`, coupé par le `maxVoices` d'un son déclaré ou par un `AfterDestroy`, même si la limite dépasse ce qui restait). |

[FP]. Appelé sur le fil principal, à l'étape 6 de l'image (après `update` de la scène et des monitors, avant le dessin), à la
première image qui voit le son fini : au plus une image après son dernier échantillon (sans carte son, dans l'image même où
il finit). Plusieurs dans une image : dans l'ordre où les sons ont été joués. Un second `onEnd` remplace le premier ; sur un
`Sound` vide ou déjà vu fini : rien. **Oublié sans être appelé** : au changement de scène (tous les sons s'arrêtent, ceux des
monitors aussi), au rechargement des scènes (code de l'ancienne bibliothèque, règle 13 ; à reposer dans `reloaded()`), à
`detach` ; il ne s'exécute donc jamais après la destruction de la scène qui l'a posé.

```cpp
void lancerMusique()   // musique à intervalles aléatoires
{
    playMusic("sons/theme.ogg", {.loop = false}).onEnd([this] { after(random(20.0f, 60.0f), [this] { lancerMusique(); }); });
}
```

Pour toute la partie : dans un `Monitor` qui regarde `playing()` à chaque image (son `onEnd` serait oublié au changement de
scène), voir le [guide](/guides/application/api-simple/#fin-dun-son).

### Volumes, catégories, gestion de groupe

`Mix` : `Master, Music, Effects, Voice`. Volumes de 0 à 4 (1 : tel qu'enregistré), **du jeu entier** (restent d'une scène à
l'autre) ; aussi sur `Game` depuis `main`.

| Signature | Rôle |
| --- | --- |
| `void createSoundCategory(std::string_view name, Mix parent = Mix::Effects)` | Rappelée : le volume reste. |
| `void setVolume(Mix mix, float volume)` / `void setVolume(std::string_view category, float volume)` | |
| `float volumeOf(Mix mix) const` / `float volumeOf(std::string_view category) const` | 0 : pas de telle catégorie. |
| `std::vector<Sound> playingSounds() const` / `(std::string_view category)` / `(Mix mix)` / `playingSoundsOf(Entity object)` | En pause comprises ; `Master` : tous. |
| `stopSounds()`, `stopSounds(std::string_view)`, `stopSounds(Mix)`, `stopSoundsOf(Entity)` | |
| `pauseSounds(...)`, `pauseSoundsOf(Entity)` | Ceux en cours seulement ; un son lancé après s'entend. Coupure sans fondu (G645). |
| `resumeSounds(...)`, `resumeSoundsOf(Entity)` | Pas ceux d'un objet inactif (lot 34) : ils reprennent avec lui. |
| `void setSoundsVolumeOf(Entity object, float volume)` | Ses sons, présents et à venir. |
| `void setSoundsAfterDestroy(Entity object, AfterDestroy after)` | `AfterDestroy{bool keep = true; float maxSeconds = 0}` ; jeu < objet < son : le plus précis gagne. `game.setSoundsAfterDestroy(...)` pour le jeu. |

### Auditeur et obstacles

| Signature | Rôle |
| --- | --- |
| `void setListener(Position position, Vec3 direction)` / `void listenWithCamera()` | Auditeur = caméra par défaut ; `setListener` vaut jusqu'à la fin de la scène. |
| `void setAcoustic(Entity object, Acoustic acoustic)` / `void removeAcoustic(Entity object)` | Obstacle : `Acoustic::Concrete, Wood, Glass, Cloth` ou `{.transmission, .muffle}`. Les autres objets ne comptent pas ; un objet caché compte ; un objet inactif (lot 34) ne compte pas, et compte de nouveau une fois actif. |
| `void setAcousticShape(Entity object, AcousticShape shape)` | `Box` (défaut) ou `Sphere`, à la taille de l'objet. |
| `void setAcousticShape(Entity object, MeshSource mesh)` | Triangles d'un maillage (`mesh("statue_simple.glb")`). |

Obstacles calculés sur un fil à part, au plus 30 fois par seconde, 5 rayons, sans écho ni Doppler (G642, G643).

### Ce qui s'arrête

**Un changement de scène arrête tous les sons, y compris ceux des monitors** (A103.5), et oublie leurs `onEnd` : une musique
commune doit être relancée par chaque scène, ou par un monitor qui regarde `playing()`. Fichiers lus en entier en mémoire au premier appel, sur le fil principal (~23 Mo par minute de stéréo, G640).

### Sons déclarés (lot 23)

Comme les actions : une scène (ou un monitor) déclare ses sons par un nom dans une **fonction statique** appelée par `addScene` /
`addMonitor`, puis les joue par ce nom. Sons communs : `game.sounds().add(...)` ; un son de la scène du même nom masque le commun
(un monitor voit les siens puis les communs).

```cpp
static void sounds(Sounds &s)
{
    s.add("rebond", "sons/rebond.ogg", {.volume = 0.6f, .cooldown = 0.05f, .radius = 1.0f, .maxVoices = 8, .maxPerCooldown = 3});
}
// joué par son nom (lot 28) : playSound("rebond"), playSoundAt("rebond", position), playSoundOn("rebond", objet)
```

| Signature | Rôle |
| --- | --- |
| `Sounds &Sounds::add(const std::string &name, const std::string &file, const SoundDesc &desc = {})` | Déclare (ou remplace) un son. Nom ou fichier vide : message, rien. |
| `playSound`, `playSoundAt`, `playSoundOn` (voir « Jouer ») [S, FP] | Un nom déclaré est cherché d'abord (scène ou monitor, puis commun) ; joué avec ses règles. |
| `SoundStats soundStats(std::string_view sound) const` [S, FP] | Ce que sont devenus ses lancements ; zéro pour un nom inconnu. |

```cpp
enum class WhenFull : std::uint8_t { StopOldest, Refuse };
struct SoundDesc {
    std::string category{};                       // comme SoundOptions (gardée : une std::string)
    std::optional<Mix> mix{};
    float volume = 1.0f;
    std::optional<bool> loop{};
    float fadeIn = 0.0f;
    float distance = 2.0f;
    float range = 0.0f;
    std::optional<AfterDestroy> afterDestroy{};
    float cooldown = 0.0f;                        // secondes du jeu
    float radius = 0.0f;                          // mètres ; 0 : où qu'il soit
    int maxVoices = 0;                            // 0 : sans limite
    int maxPerCooldown = 1;                       // lot 28 : lancements acceptés ensemble (moins de 1 : 1)
    WhenFull whenFull = WhenFull::StopOldest;
};
struct SoundStats { std::uint64_t played, tooSoon, tooMany, cut; std::uint64_t ignored() const noexcept; };
```

- **Anti-répétition** : ignoré (`tooSoon`) si `maxPerCooldown` lancements (1 par défaut) ont été acceptés il y a moins de
  `cooldown` secondes, chacun à moins de `radius` mètres ; un son non placé est proche de tous. Dix lancements au même endroit dans
  la même image avec `maxPerCooldown = 3` : trois joués, sept dans `tooSoon`. Temps **du jeu** (pas de la physique, plus la part du pas suivant dans `update`), pas l'horloge.
- **Voix** : au plus `maxVoices` de ce nom à la fois. Plein : `StopOldest` coupe le plus ancien (fondu de 10 ms, compté dans
  `cut`), `Refuse` ignore le nouveau (`tooMany`).
- **Fichiers lus au démarrage** de la scène (communs et monitors : à `run` / `attach`) : un fichier absent arrête le jeu à ce
  moment, avec le nom du son.
- **Ni nom déclaré ni fichier existant** : message une fois par nom, `Sound` vide, le jeu continue.
- Comptes et historique d'une scène : remis à zéro à chaque entrée ; ceux des sons communs et des monitors : pour tout le jeu.
- `play(modèle, "clip", fondu)` est l'animation (§5) ; `play` / `playAt` / `playOn` du lot 23 sont devenus `playSound` /
  `playSoundAt` / `playSoundOn` (lot 28).

Avancé (`Game`) : `orosmo::audio::Mixer &mixer() noexcept`, `Game &setManualSoundRendering(bool manual = true) noexcept`
(le programme rend lui-même le son : aucune carte ouverte), `std::uint64_t occlusionsComputed() const noexcept`.

---

## 11. Objets et groupes en fichiers

Un objet se décrit dans `assets/` du projet (maillage ou forme, texture, niveaux, ombres) et se crée par son **nom** = chemin dans
`assets/` sans extension.

| Signature | Rôle |
| --- | --- |
| `Entity object(const std::string &name, const ModelDesc &desc = {})` [S, FP] | `object("props/rocher")` lit `props/rocher.object.json` (debug, dev) ou `props/rocher.asset` (version finale). `desc` place ; son `scale` **multiplie** celle du fichier. |
| `Group loadGroup(const std::string &name, const Placement &where = {})` [S, FP] | `loadGroup("rochers")` : `rochers.group.json` ou `rochers.asset`. Crée **un groupe neuf et de nouveaux objets à chaque appel**, nommé comme le fichier (`group(nom)` trouve le premier). |
| `Entity Group::object(const std::string &name, const ModelDesc &desc = {}) const` | Objet de fichier dans un groupe du code. |
| `Game &setAssetFiles(AssetFiles files) noexcept` / `AssetFiles assetFiles() const noexcept` | `Auto` (défaut : JSON en debug/dev, `.asset` en version finale, selon `NDEBUG` de `libapp`), `Sources`, `Compiled`. Pas de repli silencieux. |
| `Game &setAssetDirectory(std::filesystem::path directory)` / `std::filesystem::path assetDirectory() const` | Dossier : celui donné ; sinon `Compiled` : `assets/` à côté du programme (`bin/release/assets`) ; `Sources` : `<projet>/assets` (deux niveaux au-dessus de `bin/<type>/`), sinon `assets/` du dossier courant. Linux seul vérifié (G666). |

```cpp
struct Placement { std::optional<Vec3> position{}; std::optional<Vec3> rotation{}; std::optional<Vec3> scale{}; };
Entity rocher = object("props/rocher", {.position = {4.5f, 0.3f, -3.0f}, .scale = Vec3{0.8f}});
Group rochers = loadGroup("rochers");                                    // à l'emplacement du fichier
Group ailleurs = loadGroup("rochers", {.position = Vec3{3, -0.8f, -1}}); // le code l'emporte, champ par champ
rochers.setPosition(rochers.position() + Position{0, 0, -1});
```

Règles :
- Ce que le fichier d'un objet règle (ombre, distance, niveaux…) est **son choix** : il l'emporte sur le groupe, comme un
  `setShadow` dans le code ; `inherit()` le rend au groupe.
- Les `defaults` d'ombre d'un fichier de groupe (`cast`, `static`, `mode`, `importance`, `maxDistance`) deviennent les **réglages
  du `Group`** rendu. Les `defaults` qui touchent la géométrie (`lod`, `autoLod`, matériau, échelle) sont fusionnés dans chaque
  objet.
- Chaque objet est placé, tourné et mis à l'échelle relativement au groupe ; le groupe est à (0, 0, 0) si ni le fichier ni le
  code ne le placent. Groupes imbriqués : aplatis en un seul `Group` (G665).
- Une forme de fichier est créée de taille 1 puis mise à l'échelle : `scale()` rend l'échelle du fichier.
- Relus à **chaque appel**, sans cache (cent rochers = cent lectures et cent copies GPU, G663) ; pas de rechargement à chaud.

### Schéma JSON (résumé)

Objet (`*.object.json` ; les commentaires `//` et les `a|b` ne sont là que pour la lecture, le JSON réel n'en a pas) :

```json
{ "version": 1, "name": "rocher",
  "mesh": "rocher.glb",                  // ou "shape": "cube" | "sphere" | "plane" (l'un des deux)
  "material": { "texture": "pierre.png", "textureMode": "override|fallback", "tint": [1, 1, 1, 1],
                "glow": { "color": [1, 0.6, 0.2], "strength": 3 } },          // API-40, facultatif
  "scale": [1, 1, 1],
  "lod": [ { "mesh": "rocher_loin.glb", "distance": 25 } ],
  "autoLod": { "ratios": [0.5], "distances": [12], "error": 0.01 },
  "shadow": { "cast": true, "static": false, "mode": "ordinary|dedicated", "importance": "hero|normal|minor",
              "maxDistance": 50, "lod": [ ... ], "autoLod": { ... } } }
```

Groupe (`*.group.json`) :

```json
{ "version": 1, "name": "rochers", "position": [-4.5, 0, -8], "rotation": [0, 0, 0], "scale": [1, 1, 1],
  "defaults": { "shadow": { "maxDistance": 50, "mode": "ordinary" } },
  "objects": [ "props/a.object.json",
               { "ref": "props/rocher.object.json", "position": [0, 0.3, 0], "rotation": [0, 40, 0], "scale": [1.6, 1.6, 1.6] } ],
  "groups":  [ { "ref": "details.group.json", "position": [0, 0, 10] } ] }
```

- Chemins relatifs au fichier, `/` partout ; `..` ne sort pas de `assets/` ; chemins absolus refusés.
- Champ absent : non défini (le moteur choisit) ; `null` refusé ; champ inconnu : avertissement.
- Pas de lumière dans ces fichiers (G866) : les lumières se créent par le code.
- Priorité champ par champ : objet > `defaults` du groupe le plus proche > groupe qui le contient > moteur ; un tableau remplace
  en entier. `name`, `mesh`, `shape` interdits dans `defaults`. Entrées : seulement `position`, `rotation`, `scale`. Huit niveaux
  d'imbrication au plus, cycles refusés.
- `importance` appliquée d'abord, `mode` et `maxDistance` l'emportent. `autoLod` interdit pour un objet animé.

### Compiler pour la version finale

```bash
make release           # le programme, puis assets/ -> bin/release/assets/ (.asset, en miroir)
orosmo build-assets    # compile assets/ seul (toujours en release) ; code 1 si un fichier est en erreur
make assets            # idem depuis make
```

Un `.asset` contient maillages cuits (`.omesh`), textures KTX2 (UASTC + zstd), réglages ; un objet animé embarque son glTF. Un
groupe compilé est un index. Mêmes octets pour mêmes sources sur la même plateforme (G651 : entre plateformes, non vérifié).
Compilation non incrémentale (G653). Un index de groupe du lot 21 doit être recompilé pour avoir `own`/`defaults` (G667).

---

## 12. Données entre scènes et sauvegarde

| Signature | Rôle |
| --- | --- |
| `template <class T> T &data()` [S] / `Game::data<T>()` | Un objet de type `T` qui survit aux changements de scène, créé (par `T{}`) au premier usage ; toujours le même. Rapide (une clé par nom de type et taille, sans RTTI : la même dans l'exécutable et dans chaque version de la bibliothèque de jeu, G725) : appelable à chaque pas. **Non gardé contre les fils** (G610) : seulement depuis le fil principal. |

```cpp
struct Sauvegarde { int record = 0; void charger(); bool enregistrer() const; };
game.data<Sauvegarde>().charger();                   // dans main, avant run
void stop() override { data<Sauvegarde>().record = std::max(data<Sauvegarde>().record, score); }
```

Sauvegarde sur disque : **aucun appel dédié** dans l'API simple ; c'est du C++ ordinaire (fichier texte dans l'exemple
`sauvegarde.hpp`), ou un `Service` qui écrit sur son fil (`sauvegarde_auto.hpp`). La sauvegarde d'une scène entière passe par
`app()` (G602).

---

## 13. `Service`

Un travail à côté du jeu, sur **son propre fil**, de `run` à la fin du jeu. Ne touche jamais aux scènes ni au moteur.

```cpp
struct SauvegardeAuto : Service
{
    void start() override { setInterval(1.0f); }
    void update() override { const int s = read<ScoreEnCours>().score; /* écrire */ }
    void stop() override { /* dernière écriture */ }
};
game.addService<SauvegardeAuto>();    // plusieurs possibles, même du même type ; arguments du constructeur passés
```

| Signature | Rôle |
| --- | --- |
| `virtual void start()` / `virtual void update()` / `virtual void stop()` | Sur le fil du service ; `update` encore et encore, `interval` secondes d'écart. |
| `Service &setInterval(float seconds)` | Défaut 0,1 s ; au moins 0,001 s. |
| `template <class T> void publish(T value)` / `template <class T> T read() const` (protégés) | Tableau de messages. |
| `std::string sceneName() const` | Nom de la scène courante. |
| `bool held(std::string_view action) const` / `bool pressed(std::string_view action) const` / `bool released(std::string_view action) const` | État des actions à la dernière image ; `pressed` / `released` : depuis l'`update` précédent du service, même très court. |

Arrêté après la scène (`detach`) : il voit ce que `stop()` de la scène a publié. Pas de son (G644).

---

## 14. `Monitor`

Une scène qu'on ne quitte jamais : construite au démarrage, `start()` avant la première scène, son `fixedUpdate` et son `update`
passent **après** ceux de la scène à chaque image. Peut tout ce qu'une scène peut (ses objets survivent aux changements de scène).
Sa vue (`showView`) est dessinée **au-dessus** de celle de la scène, **sans entrées** (G606). Tourne sur le fil principal : un
traitement long retient l'image.

| Signature | Rôle |
| --- | --- |
| `Scene *currentScene() const` (protégé) | La scène courante (null entre deux scènes). |
| `template <class S> S *currentScene() const` | Seulement si elle est de type `S` (sans RTTI). |

```cpp
struct Compteur : Monitor
{
    FpsState etat;
    void start() override { showView(cui::FpsView{.state = &etat}); }
    void update(float) override { etat.images = std::format("{:.0f} images/s", frameStats().average); }
};
game.addMonitor<Compteur>();
```

Ses sons sont arrêtés à chaque changement de scène comme les autres (A103.5). Il peut déclarer ses sons
(`static void sounds`, §10) ; leurs comptes valent pour tout le jeu.

---

## 15. Fils

### Fils d'une scène [S]

| Signature | Rôle / contraintes |
| --- | --- |
| `void startThread(std::function<void(const StopSignal &signal)> code)` | `code` une fois sur son fil ; regarder `signal.requested()` ou `while (signal.wait(0.1f))`. |
| `Timer every(float seconds, std::function<void()> code)` | `code` répété sur son fil, `seconds` d'écart (≥ 0,001 s, secondes de l'horloge, pas du jeu) ; **le premier appel a lieu après `seconds`**. Pour du code qui touche au moteur, voir `after`. Lot 38 : jusqu'à `Timer::stop()` (aucun appel ne commence ensuite ; celui en cours n'est pas attendu) ou l'arrêt des fils de la scène. |
| `Timer every(float seconds, std::function<void(const Timer &self)> code)` | Lot 38 : la même, le code reçoit son `Timer` pour s'arrêter lui-même (le membre qui garde le `Timer` est écrit après le retour d'`every` : le fil ne doit pas le lire). |

Arrêtés et attendus **avant** `stop()`. `StopSignal` : `bool requested() const`, `bool wait(float seconds) const` (vrai tant que
le fil doit continuer). `Workers` (`start`, `stopAll`) est la même mécanique, disponible pour soi.

Un fil qui tourne seul n'écrit que les membres de la scène qu'il est seul à écrire, des `std::atomic`, `publish`, ou demande au
fil principal :

| Signature | Rôle |
| --- | --- |
| `void onMainThread(std::function<void()> code)` [S] | Sûr depuis tout fil : `code` sur le fil principal **au début de l'image suivante** ; jeté si la scène est partie. |
| `template <class T> void publish(T value)` / `template <class T> T read() const` [S] | Une valeur par type, copiée sous verrou ; `T{}` si rien n'a été publié. Sûrs partout (aussi `Game`, `Service`). |

```cpp
every(1.0f, [this] {
    const Position cible = chercherChemin();
    onMainThread([this, cible] { position(ennemi) = cible; });
});
```

Ce que la garde refuse depuis un fil seul (liste de `allowedHere` dans `simple.cpp`) : création d'objets, lumières, caméra,
`position`/`positionOf`/`setPosition`/échelle/rotation/visibilité, ombres, niveaux, groupes, `changeScene`, `quit`, `bind`,
`setPhysicsRate`, boucles parallèles, sons. **Non gardés** (G610) : lectures d'entrées, `data<T>()`, `app()`, un `std::thread`
créé à la main.

### Attendre dans le jeu : `after` (lot 31) et `repeat` (lot 35)

| Signature | Rôle / contraintes |
| --- | --- |
| `Timer after(float seconds, std::function<void()> code)` [S, FP] | `code` **une fois**, sur le fil principal, dans `seconds` de temps de jeu. `seconds` < 0 ou NaN : 0. Annulation : `Timer::stop()` (lot 38). Refusé depuis un fil : un `Timer` vide. |
| `Timer repeat(float seconds, std::function<void()> code)` [S, FP] | `code` **toutes les `seconds`** de temps de jeu, la première fois dans `seconds`, avec les règles d'`after`. Grille fixe (appel + k × `seconds`, sans dérive) ; une fois par pas au plus (plus court qu'un pas, 0 compris : à chaque pas, heures manquées sautées, jamais rattrapées). `seconds` < 0 ou NaN : 0. Arrêt : `Timer::stop()` (lot 38). |
| `Timer repeat(float seconds, std::function<void(const Timer &self)> code)` [S, FP] | Lot 38 : la même, le code reçoit son `Timer`. |

**`Timer`** (lot 38, A124) : rendu par `after`, `repeat` et `every` ; l'ignorer est permis (pas de `[[nodiscard]]`). Les copies
nomment la même minuterie ; un `Timer{}` (ou un appel refusé) est fini.

| Signature | Rôle |
| --- | --- |
| `void Timer::stop() const` | Aucun appel ne commence après son retour ; un appel en cours finit normalement (pour `every`, il n'est pas attendu). Sûr depuis tout fil, à tout moment : après la fin, après le départ de la scène ou un rechargement (sans effet), depuis le code de la minuterie (`repeat` ne revient plus). |
| `bool done() const noexcept` | Plus rien ne viendra : `after` exécuté, arrêtée sans appel en cours, scène quittée, rechargement des scènes. |
| `bool stopped() const noexcept` | `stop()` demandé avant la fin. |
| `explicit operator bool() const noexcept` | `!done()` : elle peut encore tourner. |

```cpp
Timer vagues = repeat(5.0f, [this] { lancerVague(); });
vagues.stop();                                               // plus de vague
every(0.5f, [this](const Timer &self) { if (++bips == 10) self.stop(); });
```

Temps de jeu : celui des pas de la physique. `code` tourne à la fin du premier pas qui atteint son heure (étape 3 de l'image,
après `fixedUpdate` de la scène puis des monitors ; les attentes de la scène, puis celles de chaque monitor) : précis à un pas
(1/60 s par défaut), indépendant du nombre d'images par seconde, le même à chaque partie. Depuis `start` ou `update`,
`after(0, ...)` tourne à la fin du pas suivant ; depuis `fixedUpdate`, à la fin de ce pas. Plusieurs dues au même pas : par heure,
puis dans l'ordre des appels (`after` et `repeat` mêlés ; une répétition garde la place de son appel). `code` peut tout ce que
peut `fixedUpdate` (objets, sons, `changeScene`, un autre `after`). Les répétitions suivent les mêmes règles.
**Oubliées sans être exécutées** : quand la scène est quittée (y compris celles demandées dans `stop()`), et au rechargement
gardé ou relancé des scènes (à reposer dans `reloaded()`) ; celles d'un monitor continuent d'une scène à l'autre. Depuis un
fil qui tourne seul : refusé comme les autres appels [FP]. Un `Timer` gardé après l'oubli (scène quittée, rechargement ; par
exemple dans `data<T>()`) est fini : `done()` vrai, `stop()` sans effet. `Timer` n'est pas un type de `OROSMO_KEEP` (G841).

### Boucles parallèles que l'image attend [S, FP]

| Signature | Rôle |
| --- | --- |
| `void parallelFor(std::size_t count, const std::function<void(std::size_t)> &fn, std::size_t grain = 0)` | Petits paquets pris au fur et à mesure (coûts inégaux). `grain` 0 : choisi (environ 4 paquets par fil), et moins de 8 éléments sont faits sur place. |
| `void parallelForEven(std::size_t count, const std::function<void(std::size_t)> &fn, std::size_t parts = 0)` | Parts égales d'un coup (éléments bon marché, coût égal) ; `parts` 0 : une par fil. |

Depuis `update` ou `fixedUpdate`. Dans `fn` : `position`, `setPosition`, `positionOf` pour des objets **différents**, aucun
ancêtre d'un autre de la boucle ; rien créé ni détruit pendant la boucle (règle écrite, **non vérifiée** : un `cube()` dans `fn`
n'est pas refusé) ; partages à protéger (`std::atomic`). Pas de son depuis `fn` : le noter, le jouer dans `update` (exemple
`balle.hpp`). Gain non mesuré (G609).

---

## 16. Statistiques : `frameStats`, `physicsStats`

`FrameStats frameStats() const` [S] :

```cpp
struct FrameStats {
    double fps, average, min, max, milliseconds, low1, updateMilliseconds, drawMilliseconds;
    std::uint32_t drawCalls, instances, shadowDrawCalls; // lot 26
};
```

`fps` (dernière image), `average`, `min`, `max` (images par seconde), `milliseconds` (durée de la dernière image), `low1`
(images par seconde du 1 % le plus lent : saccades). Lot 23 : `updateMilliseconds` (`update` de la scène et des monitors) et
`drawMilliseconds` (interface, dessin et attente de l'écran), de l'image précédente. Sans fenêtre, tout est nul sauf `low1` et ces
deux durées. Pas de temps GPU (G607).
`PhysicsStats physicsStats() const` [S] (lot 23) : la physique suit-elle ?

```cpp
struct PhysicsStats {
    int rate;                    // pas par seconde demandés
    double stepsPerSecond;       // joués, sur la dernière seconde du jeu
    double stepsPerFrame;        // en moyenne par image
    int stepsLastFrame;
    double stepMilliseconds;     // durée moyenne d'un pas : fixedUpdate de la scène et des monitors
    double stepMaxMilliseconds;  // le plus long
    double physicsMilliseconds;  // tous les pas de la dernière image, systèmes du moteur compris
    std::uint64_t droppedSteps;  // pas dus et abandonnés depuis le démarrage (au plus max(8, rythme / 10) par image)
    double lagMilliseconds;      // temps dû pas encore joué (moins d'un pas)
};
```

`stepsPerSecond` sous `rate`, ou `droppedSteps` qui monte : la physique ne suit pas. Sinon, comparer `updateMilliseconds` et
`drawMilliseconds`. Bas niveau : `core::FixedStepper::droppedSteps()`, `sim::Simulation::droppedSteps()`.

Sur cette machine, le vsync limite tout à environ 30 images/s (COSMIC) : mesurer sans vsync.

### Performances : appels de dessin

Lot 26 (A110, `src/app/simple.cpp`, `src/app/scene_render_system.cpp`).

- **Ce qui est instancié** : les cubes, sphères et plans sans texture. Une scène (ou un monitor) a un maillage unité par genre ;
  chaque forme est une instance qui porte sa taille et sa couleur (`app::MeshRenderer::size`, `color`, `DrawMode::kInstanced`).
  Toutes les formes d'un genre sont dessinées en **un** appel, et leurs ombres en un appel par genre et par vue d'ombre (cascade,
  projecteur), chacune à sa place. Une forme `Shadow::NoReceive` reste dans le même appel.
- **Ce qui ne l'est pas** : les modèles (un appel par maillage du modèle), les formes texturées, les formes créées quand des AOV
  sont demandés (G692), les formes `setInstanced(false)`. Une forme à ombre dédiée (`ShadowImportance::Hero`) est instanciée dans
  la scène, mais son ombre reste un dessin à elle (G698).
- **`Shadow::Static`** : les formes fixes forment un lot figé, refait seulement quand une forme fixe est ajoutée, retirée ou
  déplacée ; tant que rien ne change, l'ombre d'une lumière `Shadow::Cached` n'est pas redessinée. Pas de fusion des maillages (G697).
- **`setInstanced(false)`** : la forme a son propre maillage, à sa taille et sa couleur, et un appel à elle (programme et pipeline
  restent partagés). Utile pour un test ou une forme à comparer aux autres.
- **Préchauffage** (`Game::setWarmUp`, défaut : oui) : au début de chaque scène et monitor, les trois maillages unité, leur
  pipeline et ceux de leurs ombres sont prêts avant la première forme. Ajouter une forme en jouant ne compile rien. Les modèles ne
  sont pas préchauffés (G694).
- **Cache des shaders** : les SPIR-V compilés sont gardés dans `<données utilisateur>/Orosmo/shader_cache` (Linux :
  `~/.local/share/Orosmo/shader_cache`) ; autre dossier : `OROSMO_SHADER_CACHE_DIR`, ou `app::ApplicationSettings::shaderCacheDirectory`
  (`shaderCache = false` : en mémoire seulement). Le premier lancement sur une machine compile encore (G693).

Compteurs de `frameStats()` (image précédente) :

| Champ | Compte |
| --- | --- |
| `drawCalls` | appels de dessin de la scène : un par genre de forme instanciée, un par forme seule, un par maillage de modèle, un par foule |
| `instances` | formes dessinées par les appels instanciés |
| `shadowDrawCalls` | appels des vues d'ombre redessinées (0 quand aucune ombre n'a eu à être redessinée) |

Le profileur des outils de debug (F12) les affiche : `Draw calls: 2 (101 instanced objects)   shadows: 4`. Mesures (tests
`API-26 a hundred shadowed balls` et `API-26 adding shadowed shapes`, OpenGL et Vulkan) : 100 balles et un sol donnaient 101
appels et 400 appels d'ombre ; maintenant 2 appels (101 instances) et 4 appels d'ombre. L'image où l'on ajoute une balle ombrée
prenait 120 à 270 ms (gel) ; maintenant moins de 7 ms.

---

## 17. Accès avancé : `app()`

`orosmo::app::Application &app()` [S] : la façade complète (matériaux PBR, `world()`, `camera()`, `resources()`,
`setParent`, `shadows()`, sauvegarde de scène…). Pas dans le constructeur (assertion). Non gardé contre les fils (G610).

```cpp
app().world().setParent(enfant, parent);        // destroy(parent) prendra l'enfant
app().camera().lookAt({0, 0, 0});
```

Les objets créés par `app()` directement ne sont pas suivis par la scène (pas détruits avec elle, pas de lissage, pas de groupe).
Un `Entity` fait d'un identifiant brut ne connaît pas sa scène : utiliser les appels de `Scene` avec lui.

---

## 18. Erreurs

Principe (A100) : **aucune erreur à vérifier**. Un appel qui échoue écrit un message ; s'il est grave, le jeu s'arrête avec ce
message (`Game::fail` : journal + `stderr`, `Application::quit`, `Game::error()` le garde, `run` rend `EXIT_FAILURE`). Ni
exception ni état global.

| Situation | Effet |
| --- | --- |
| `run("x")` avec une scène inconnue | Message sur `stderr`, `run` rend `EXIT_FAILURE` sans ouvrir de fenêtre. |
| `changeScene` vers un nom inconnu, ou une scène de chargement inconnue | Arrêt du jeu. |
| Fichier de modèle, de texture ou de son illisible | Poignée vide (son : `Sound` vide) et **arrêt du jeu** avec le nom du fichier. Son : un fichier **absent** (et qui n'est pas un nom déclaré) est seulement signalé une fois (lot 28). |
| `object` / `loadGroup` : fichier absent, JSON invalide, version trop récente, `.asset` non compilé | Poignée vide, message (fichier, dossier, « lancez `orosmo build-assets` ») et arrêt (G664 : pas de variante « essayer »). |
| `showView` / `showMenu` refusé | Arrêt du jeu. |
| Action inconnue | Arrêt en debug/dev ; message une fois et faux en version finale. |
| Appel du moteur depuis un fil seul | Refusé (ne fait rien) ; arrêt en debug/dev, message une fois en version finale. |
| Drapeaux d'ombre contraires ou inadaptés, `NoReceive` | Appel entier refusé, message, rien ne change. |
| `setLod` sur une forme, niveaux refusés | `Scene::setLod` rend `false` + message ; `Entity::setLod` écrit seulement. |
| `play` d'un clip absent | `false` + message. |
| `Group::add` d'un objet d'une autre scène | `false` + message. |
| Setter d'un `Entity` / `Group` dont la scène est partie, ou d'un `Entity` brut | Avertissement, rien ne change, l'objet est rendu tel quel. |
| `position(e)` / `scale(e)` d'un objet détruit | Avertissement, référence vers une valeur factice (l'écriture est perdue). |
| `setPhysicsRate` hors de 1..1000 | Borné en silence. |
| Son déclaré : fichier illisible | **Arrêt du jeu** au démarrage de la scène (commun : `attach` échoue). |
| `playSound` : ni nom déclaré ni fichier existant | Message une fois, `Sound` vide, le jeu continue. |
| Son déclaré ignoré par ses règles | `Sound` vide, compté dans `soundStats`. |
