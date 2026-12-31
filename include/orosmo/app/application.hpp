// Façade d'application (A75.1, reste d'A75.9 ; A79 lot L13) : une couche mince et FACULTATIVE au-dessus de l'API bas niveau,
// qui reste disponible. Elle possède et relie ce qu'un programme créait à la main : fenêtre, périphérique (avec repli Vulkan ->
// OpenGL), contexte de rendu (bibliothèque de shaders, cache de pipelines), renderers de scène et 2D, lumières, ombres et
// tonemapping facultatifs, chargeur de modèles (caches de textures et de programmes), police et `ui::Ui`, `sim::Simulation`,
// module de jeu facultatif, le système de rendu des composants de la scène (`SceneRenderSystem`) et l'hôte de la vue `.cui` racine
// (`ViewHost`, rechargée à chaud en développement : `setView`, A79 lot L14).
//
//     int main(int argc, char **argv)
//     {
//         return orosmo::app::Application::main(argc, argv, {.title = "Cube"}, [](orosmo::app::Application &app) {
//             auto cube = app.addMesh(orosmo::renderer::MeshBuilder(orosmo::renderer::MeshLayout::kColored).addBox({1, 1, 1}));
//             if (!cube) return orosmo::core::Result<>(std::unexpected(cube.error()));
//             app.spawn(orosmo::app::MeshRenderer{.mesh = *cube});
//             app.spawn(orosmo::app::LightComponent{.direction = {-0.6f, -0.8f, -0.5f}});
//             app.onUpdate([](orosmo::app::Application &, const orosmo::app::FrameTime &time) { ... time.dt ... });
//             return orosmo::core::Result<>();
//         });
//     }
//
// Une image (`frame`, appelée par `run`), dans cet ordre :
//   0. événements de la fenêtre, manettes relues, puis `onFrameStart(app, temps)` (avant la simulation : `steps` pas encore connu) ;
//   1. delta d'image réel BORNÉ (`maxFrameDelta`, `core::FrameTimer`), ou fixe (un pas de
//      simulation) sans fenêtre ou en capture, sauf horloge fournie (`settings.clock`) : même image d'une exécution à l'autre ;
//   2. module de jeu (`GameModule::update` : rechargement à chaud en développement), puis `Simulation::advance` (pas fixe ; sauf
//      `pauseSimulation`) ;
//   3. `onUpdate(app, temps)` ; 4. `ViewHost::update` (vue reconstruite après un `.cui` enregistré), `Ui::update` puis
//      `onUi(app, temps)` ;
//   5. rendu : système de la scène (`update` : lecteurs des modèles animés arrêtés par `pauseAnimations`, caméra active,
//      `dispatch` hors passe), programmes des maillages suivis remis sur les définitions de la scène (`followSceneDefines`), `beginFrame`,
//      `setCamera`, dessins des composants, `onRender(app, image)` (dessins en plus, dans la passe de la scène), `endFrame`, interface,
//      présentation.
// Les rappels reçoivent le pas de temps borné et le pas fixe (`FrameTime`, reste d'A75.9).
//
// Erreurs : `std::expected` (règle 10). Un rappel `onRender` qui échoue, ou une image qui échoue (y compris `beginFrame` ou
// `present` du périphérique, perte comprise ; seul kBusy est toléré), arrête `run` (code d'échec). À la destruction, les rappels
// (et leurs captures) sont libérés avant le module de jeu et le périphérique.
// Ordre de vie : un état lié par l'interface doit vivre plus longtemps que l'application (le déclarer avant elle). Pour une vue
// installée par `setView(cui::Vue{.state = &state})`, rien d'autre ne suffit : l'hôte la reconstruit après un rechargement,
// même si `ui().setRoot(nullptr)` l'a retirée. Pour une vue construite à la main (`cui::build...(ui, state)`),
// `ui().setRoot(nullptr)` permet de libérer l'état plus tôt. L'hôte de la vue est détruit avant le module de jeu (dont la
// bibliothèque a pu construire l'arbre) et avant l'interface.
#pragma once

#include <orosmo/app/game_api.hpp>
#include <orosmo/app/game_context.hpp>
#include <orosmo/app/game_module.hpp>
#include <orosmo/app/render_components.hpp>
#include <orosmo/app/scene_render_system.hpp>
#include <orosmo/app/view_host.hpp>
#include <orosmo/core/error.hpp>
#include <orosmo/core/system.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/camera_effects.hpp>
#include <orosmo/renderer/dynamic_resolution.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/lightmap_settings.hpp>
#include <orosmo/renderer/material.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/rhi/device.hpp>
#include <orosmo/scene/entity.hpp>
#include <orosmo/scene/transform.hpp>
#include <orosmo/sim/simulation.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace orosmo::platform
{
class Window;
class Gamepads;
} // namespace orosmo::platform
namespace orosmo::renderer
{
class SceneRenderer;
class RenderFeature;
class ShadowFeature;
class SsrFeature;
class GiFeature;
class LightmapFeature;
struct GiSettings;
struct GiBakeSettings;
} // namespace orosmo::renderer
namespace orosmo::ui
{
class Ui;
namespace debug
{
class DebugTools;
}
} // namespace orosmo::ui
namespace orosmo::assets
{
class ModelLoader;
struct Model;
} // namespace orosmo::assets
namespace orosmo::anim
{
struct AnimatedModelOptions;
}

namespace orosmo::app
{

class Application;
class ModuleContext;

// Logique de jeu facultative (`GameModule`), démarrée par `create` sur la simulation et les actions de l'interface. Deux sources,
// choisies dans le programme (pas dans le moteur : la version finale ne lie ainsi ni `platform::DynamicLibrary` ni le code de
// rechargement, GAME-07) :
//   - `GameSource::fromApi(orosmoGameApi())` : table liée dans l'exécutable (version finale, `OROSMO_GAME_STATIC`) ;
//   - `GameSource::fromLibrary("game")` : bibliothèque dynamique rechargée à chaud (développement). Chemin relatif : depuis le
//     dossier de l'exécutable ; sans extension : celle de la plate-forme (.dll, .dylib, .so).
// `defaultGame()` (orosmo/app/default_game.hpp) choisit selon `OROSMO_GAME_STATIC`.
struct GameSource
{
    using Starter = std::function<core::Result<GameModule>(const GameTargets &)>;
    Starter start;
    // Échec du démarrage du jeu : vrai = `create` échoue ; faux (défaut) = journalisé, l'application tourne sans jeu.
    bool required = false;

    static GameSource fromApi(const OrosmoGameApi *api)
    {
        return {.start = [api](const GameTargets &targets) { return GameModule::fromApi(api, targets); }};
    }
    static GameSource fromLibrary(std::filesystem::path library, bool watch = true)
    {
        return {.start = [library = std::move(library), watch](const GameTargets &targets)
                { return GameModule::load({.path = resolveGameLibrary(library), .targets = targets, .watch = watch}); }};
    }
    // `library` relatif -> dossier de l'exécutable ; extension de la plate-forme ajoutée s'il n'en a pas.
    static std::filesystem::path resolveGameLibrary(std::filesystem::path library)
    {
        if (!library.has_extension())
        {
#if defined(_WIN32)
            library += ".dll";
#elif defined(__APPLE__)
            library += ".dylib";
#else
            library += ".so";
#endif
        }
        return library.is_absolute() ? library : core::system::executablePath().parent_path() / library;
    }
};

// API-40 : bloom de la scène (`Application::setBloom`).
enum class BloomMode : std::uint8_t
{
    kOff,  // aucun (défaut) : ni effet ni changement de format, image identique au pixel
    kAuto, // seulement aux images où quelque chose de visible brille (`SceneRenderStats::glowing`)
    kOn,   // toujours
};

// M10 L7b : qualité de la cuisson de l'éclairage (`--bake-quality`, `orosmo bake --quality`) ; `bakeSettings` donne les réglages.
enum class BakeQuality : std::uint8_t
{
    kLow,    // 2 rebonds, faces de 16² : un aperçu rapide
    kMedium, // 4 rebonds, faces de 32² : les réglages par défaut de `renderer::GiBakeSettings`
    kHigh,   // 8 rebonds, faces de 64² : la version finale
};

// REN-20 (A162 point 10) : mise à l'échelle de la scène vers la taille de sortie (`Application::setUpscaler`, --upscale). Noms d'Unity
// (URP « Upscaling Filter » : Bilinear, FidelityFX Super Resolution 1.0) et d'Unreal (TAAU, « Temporal Anti-Aliasing Upsample »).
enum class Upscaler : std::uint8_t
{
    kBilinear, // défaut : agrandissement bilinéaire (`renderer::BilinearBlitUpscaleMode`) ; à l'échelle 1, copie 1:1, image inchangée
    kFsr1,     // AMD FSR1 (renderer/fsr1.hpp) : EASU puis RCAS, contours plus nets que le bilinéaire
    kTaau,     // TAAU (renderer/taau.hpp) : suréchantillonnage temporel ; anticrénèle aussi à l'échelle 1 ; écrit le mouvement
};

// REN-20 : bornes communes des réglages des effets de caméra et de la mise à l'échelle (API simple, `parseArguments`, démo). Hors
// bornes ou non fini : kInvalidArgument, message qui nomme le réglage.
inline constexpr float kMinRenderScale = 0.25f; // échelle de rendu par axe, de 0,25 à 1
inline constexpr float kMinAperture = 0.7f;     // ouverture (f-stop) de 0,7 à 32, comme la caméra physique d'Unity HDRP
inline constexpr float kMaxAperture = 32.0f;
inline constexpr float kMaxFocalLength = 1000.0f; // focale (mm) : 0 (déduite du champ de vision) ou de 1 à 1000
inline constexpr float kMaxFrameBudgetMs = 1000.0f;
// Profondeur de champ : mise au point (m, > 0), ouverture (f-stop), focale (mm ; 0 : déduite du champ de vision de la caméra).
core::Result<renderer::DepthOfFieldSettings> depthOfFieldSettings(float focusDistance, float aperture, float focalLength = 0.0f);
// Flou de mouvement : intensité = fraction de l'intervalle entre deux images pendant laquelle l'obturateur est ouvert (0 à 1 ;
// 0,5 : obturateur à 180°), `renderer::MotionBlurSettings::shutter`.
core::Result<renderer::MotionBlurSettings> motionBlurSettings(float intensity);
// Résolution dynamique : budget GPU d'une image (ms, > 0 et au plus 1000) et plus petite échelle (0,25 à 1) ; la plus grande est 1.
core::Result<renderer::DynamicResolutionSettings> dynamicResolutionSettings(float targetFrameTimeMs, float minScale = 0.5f);
core::Result<> checkRenderScale(float renderScale);

// Usine de périphérique (défaut : `rhi::createDevice`) ; un test la remplace pour provoquer un échec de backend.
using DeviceFactory = std::function<core::Result<std::unique_ptr<rhi::Device>>(const rhi::DeviceDesc &)>;

struct ApplicationSettings
{
    std::string title = "Orosmo";
    int width = 1280;
    int height = 720;

    // Backend voulu ; Vulkan qui ne démarre pas passe à OpenGL si `backendFallback` (pas de repli depuis OpenGL ni Metal).
    rhi::Backend backend = rhi::Backend::kVulkan;
    bool backendFallback = true;
    // Sans fenêtre : rendu hors écran de `width` × `height` (un GPU est quand même demandé).
    bool headless = false;
    bool validation = true;     // couches de validation Vulkan / GL_KHR_debug
    bool syncValidation = true; // avec `validation`, Vulkan : celle de synchronisation en plus, chère (`rhi::DeviceDesc::syncValidation`)
    bool vsync = false;
    // Vrai : toujours en fenêtre (`WindowState::kWindowed`). Faux : état par défaut de `platform::Window` (en fenêtre si le moteur
    // est construit en debug, plein écran sinon).
    bool windowed = false;
    DeviceFactory createDevice;

    // Dossier des ressources (shader/rhi, fonts, themes). Vide : « res » s'il contient shader/rhi (construction de
    // développement), sinon le dossier courant (paquet installé, ressources à côté de l'exécutable).
    std::filesystem::path resourceDirectory;
    // Shaders du moteur ; vide : `resourceDirectory / "shader/rhi"`.
    std::filesystem::path shaderDirectory;
    // API-26 : SPIR-V compilés gardés sur disque (`renderer::ShaderLibraryConfig::cacheDirectory`) : une variante de shader n'est
    // compilée (GLSL -> SPIR-V) qu'une fois par machine, les lancements suivants la relisent. Dossier vide : la variable
    // d'environnement `OROSMO_SHADER_CACHE_DIR` si elle est donnée, sinon `<données utilisateur>/Orosmo/shader_cache` (à côté du
    // cache de pipelines Vulkan, `pipeline_cache`). Fichier illisible ou corrompu : recompilé. `shaderCache = false` : en mémoire
    // seulement.
    bool shaderCache = true;
    std::filesystem::path shaderCacheDirectory;

    std::array<float, 4> clearColor{0.10f, 0.13f, 0.18f, 1.0f};
    // Une manette navigue dans l'interface (croix, stick, A, B, LB / RB : `ui::GamepadNavigator`). Faux par défaut : en jeu,
    // la croix et A servent au jeu et ne doivent pas activer un bouton de l'affichage. `setGamepadNavigation` le change.
    bool gamepadNavigation = false;

    // A170 : demande les ray queries matérielles à la création du périphérique (`rhi::DeviceDesc::enableRayQuery`) : `RayTracingScene` et
    // les shaders d'un plugin s'en servent, aucun effet du moteur ne s'allume. Demande, pas exigence : sans carte ou pilote qui les a (et
    // toujours sous OpenGL), l'application démarre et `Capabilities::rayQuery` reste faux (tracé logiciel). Un addon la fait aussi par
    // `"deviceFeatures": ["rayQuery"]` de son module.json. Faux par défaut : périphérique inchangé.
    bool hardwareRayTracing = false;

    bool shadows = false; // plugin d'ombres (ShadowFeature) : `castShadows` des composants
    bool hdr = false;     // couleur de scène RGBA16F + tonemapping (TonemapFeature)
    // G1346 : `readOutput` peut être appelé : l'image est composée dans une texture à part, recopiée dans la fenêtre. Faux : en fenêtre
    // (Vulkan, sans capture), la scène et l'interface sont dessinées droit dans l'image de la fenêtre, une copie plein écran de
    // moins, et `readOutput` est refusé. Sans effet ailleurs.
    bool readableOutput = true;

    // Interface : police (relative à `resourceDirectory`) et thème ; `ui = false` : ni police ni `Ui` (`ui()` interdit).
    bool ui = true;
    std::filesystem::path font = "fonts/Roboto-Regular.ttf";
    unsigned fontSize = 48;
    std::filesystem::path theme = "themes/dark.json";

    sim::SimulationSettings simulation{};
    std::optional<GameSource> game; // voir GameSource
    // M11 (MOD-01) : modules du projet (`addons/`, app/module.hpp) que `create` ne démarre pas : le programme appelle `startModule`.
    // Un module qui dépend de l'un d'eux doit y être aussi.
    std::vector<std::string> manualModules;
    // Hôte de la vue racine (`setView`, avec `ui`) : `views.game` est remplacé par le module de jeu de l'application. Développement
    // (`OROSMO_CUI_RELOADABLE`) : `.cui` observés et commande de construction, voir `ViewHostSettings` et `defaultViews()`.
    ViewHostSettings views{};

    // Journal de `main` (relatif au dossier de l'exécutable) ; vide : fichier horodaté du dossier de données de l'application.
    std::filesystem::path logFile;

    // Delta d'image réel borné (A75.9) ; horloge (défaut : `core::SteadyClock`, ou `ManualClock` d'un test).
    core::Nanoseconds maxFrameDelta = std::chrono::milliseconds(250);
    const core::IClock *clock = nullptr;

    // Arrêt de `run` : après `frames` images (0 : jusqu'à la fermeture de la fenêtre ; sans fenêtre et sans capture :
    // `kDefaultHeadlessFrames`).
    std::uint32_t frames = 0;
    // Capture : après `captureFrames` images, scene.png (scène seule) et ui.png (image composée) dans ce dossier, puis arrêt.
    // Un `frames` non nul plus petit que `captureFrames` arrête sans capture : `run` rend faux.
    std::filesystem::path captureDirectory;
    std::uint32_t captureFrames = 3;
    // M10 L7 (REN-16) : --bake-lighting. Vrai : l'application cuit l'éclairage précalculé dès que `bakeLighting` est appelé (l'API
    // simple l'appelle pour `Scene::bakedLighting`), écrit le fichier puis s'arrête ; sans fenêtre, aucune limite d'images
    // implicite. Si rien n'est cuit après `kBakeStartFrames` images, échec (`run` rend faux).
    bool bakeLighting = false;
    static constexpr std::uint32_t kBakeStartFrames = 60;
    // M10 L7b : --bake-quality low|medium|high : réglages de la cuisson de `bakeLighting(file)` (voir `bakeSettings`).
    BakeQuality bakeQuality = BakeQuality::kMedium;
    // M10 L7c-7 : vrai si --bake-quality est sur la ligne de commande : la qualité des lightmaps est alors celle de l'option
    // (`lightmapQuality`), à la place des réglages donnés par le programme (`Application::setLightmapSettings`).
    bool bakeQualityGiven = false;
    // M10 bis L14 : --lightmapper cpu|gpu|auto : traceur des lightmaps (`LightmapSettings::lightmapper`), à la place de celui des
    // réglages du programme ; vide : celui du programme (CPU par défaut).
    std::optional<renderer::Lightmapper> lightmapper;

    // M10 L9 : temps GPU de chaque passe du graphe de l'image, relevés par le Profiler sous `RenderGraph/<passe>`
    // (`renderer::ProfilerGpuTimerFactory`, installé à la création, retiré à la destruction ; `core::Profiler::Process` après
    // chaque image). Sans `Capabilities::timestampQueries` : un avertissement, les passes sont mesurées sur le CPU. Le fournisseur
    // du Profiler est unique : si une autre application l'a déjà installé, celle-ci le lui laisse (avertissement) et n'a pas de
    // minuteries GPU. Faux par défaut.
    bool gpuTimings = false;

    // M10 bis L15 : --perf-report FICHIER : rapport de performance (`renderer::PerfReport`, JSON) écrit quand la boucle s'arrête
    // (limite `frames`, `quit`, fenêtre fermée pendant `frame`, fin de `run`) ou par `writePerfReport`. Les `perfWarmupFrames` premières
    // images ne comptent pas. Force `gpuTimings` (sauf `perfGpuTimings` faux). Chemin vérifié par `create` (dossier existant, pas un
    // dossier). Vide : aucun relevé, rien de mesuré en plus.
    std::filesystem::path perfReport;
    std::uint32_t perfWarmupFrames = 60;
    // Avec `perfReport` : minuteries GPU allumées (`gpuTimings` forcé). Faux : `gpuTimings` gardé tel quel (temps CPU seuls si
    // faux) ; le rapport dit ce qui a été mesuré (`gpuTimers`).
    bool perfGpuTimings = true;
    std::string perfScene;                                        // nom de la scène dans le rapport ; vide : `title`
    std::vector<std::pair<std::string, std::string>> perfOptions; // réglages écrits dans le rapport (nom, valeur)

    // REN-20 (A162 point 10) : effets de caméra et mise à l'échelle donnés par la ligne de commande. Absents : ceux du programme
    // (`Application::setDepthOfField`, `setMotionBlur`, `setDynamicResolution`, `setUpscaler`). Donnés : appliqués par `create` et
    // ils l'emportent ensuite sur ceux du programme (un appel du programme qui éteint l'effet le laisse allumé).
    std::optional<renderer::DepthOfFieldSettings> depthOfField; // --dof D,N[,F] : mise au point (m), ouverture, focale (mm)
    std::optional<float> motionBlur;                            // --motion-blur S : intensité (fraction de l'obturateur), 0 à 1
    std::optional<float> dynamicResolution;                     // --dynamic-resolution MS : budget GPU d'une image (ms)
    std::optional<Upscaler> upscaler;                           // --upscale bilinear|fsr1|taau
    std::optional<float> renderScale;                           // --render-scale S : échelle de rendu, 0,25 à 1

    static constexpr std::uint32_t kDefaultHeadlessFrames = 3;
};

// Options de la ligne de commande comprises par `parseArguments` : --api vulkan|opengl, --strict-backend, --headless,
// --size WxH, --frames N, --capture DIR, --capture-frames N, --bake-lighting (M10 L7), --bake-quality low|medium|high (M10 L7b),
// --lightmapper cpu|gpu|auto (M10 bis L14), --perf-report FICHIER (M10 bis L15), --dof D,N[,F], --motion-blur S,
// --dynamic-resolution MS, --upscale bilinear|fsr1|taau, --render-scale S (REN-20), --help. Rend faux pour --help (rien d'autre n'est lu
// après) ; kInvalidArgument (message qui nomme l'option) pour une option inconnue ou une valeur invalide. Un dossier de capture relatif est
// rendu absolu par rapport au dossier courant (avant le changement de dossier de `main`).
core::Result<bool> parseArguments(ApplicationSettings &settings, int argc, const char *const *argv);
std::string usage(std::string_view program);
// M10 L7b : réglages de cuisson d'une qualité (`GiBakeSettings` : rebonds, résolution des captures).
renderer::GiBakeSettings bakeSettings(BakeQuality quality);
// M10 L7c-7 : préréglage des lightmaps d'une qualité de cuisson : low → Preview, medium → Medium, high → High (A138).
renderer::LightmapQuality lightmapQuality(BakeQuality quality) noexcept;

// M10 L7d : chemin connu d'une lumière, pour le keyframed bake (`Application::bakeLighting(file, settings, path)`) : une ligne
// brisée parcourue à vitesse constante (abscisse curviligne) : t = 0 au premier point, 1 au dernier ; un aller-retour est le même
// chemin parcouru de 0 à 1 puis de 1 à 0. Noms : « Follow Path » de Blender (Offset Factor), `SplineAnimate.NormalizedTime`
// d'Unity.
struct BakedLightPath
{
    scene::Entity light = scene::kNullEntity; // entité avec `LightComponent`, en mode Baked ou Mixed
    std::vector<core::DVec3> points;          // repère de `World::setPositionNow` (celui du parent de l'entité), 2 au moins
    std::uint32_t keyframes = 5;              // positions cuites (t = k / (keyframes - 1)), 2 à renderer::kMaxBakedKeyframes
    // kInvalidArgument : moins de 2 points, point non fini, chemin de longueur nulle, keyframes hors bornes.
    core::Result<> validate() const;
    // Point du chemin à t (borné à [0, 1]) : `pathPosition(points, t)`.
    core::DVec3 positionAt(double t) const noexcept;
};
// M10 L7d : point d'une ligne brisée à t ∈ [0, 1] (borné), à vitesse constante ; le premier point (ou 0) sans longueur ou pour NaN.
core::DVec3 pathPosition(std::span<const core::DVec3> points, double t) noexcept;

// Temps fourni aux rappels (A75.9).
struct FrameTime
{
    double dt = 0.0;                  // delta d'image borné (s) : animations, caméra, interface
    double fixedStep = 0.0;           // pas fixe de la simulation (s)
    int steps = 0;                    // pas de simulation joués à cette image
    double alpha = 0.0;               // fraction du pas suivant écoulée (interpolation)
    std::uint64_t frame = 0;          // numéro de l'image (0 pour la première)
    std::uint64_t simulationStep = 0; // pas de simulation joués depuis le début
};

// Image en cours de rendu, pour `onRender` : dessins en plus dans la passe de la scène (`scene.drawMesh(...)`, entre `setCamera` et
// `endFrame`).
struct RenderFrame
{
    renderer::SceneRenderer &scene;
    const renderer::Camera &camera;
    rhi::CommandEncoder &encoder;
    rhi::Extent2D size;
};

using UpdateCallback = std::function<void(Application &, const FrameTime &)>;
using UiCallback = std::function<void(Application &, const FrameTime &)>;
using RenderCallback = std::function<core::Result<>(Application &, RenderFrame &)>;
using SetupCallback = std::function<core::Result<>(Application &)>;

class Application
{
  public:
    // Crée tout (fenêtre, périphérique avec repli, renderers, interface, simulation, jeu). Erreurs : celles de la création qui a
    // échoué, message qui la nomme ; kUnsupported si le backend ne démarre pas sans repli possible.
    static core::Result<std::unique_ptr<Application>> create(ApplicationSettings settings);

    // Programme complet : `parseArguments`, dossier courant = celui de l'exécutable, journal, `create`, `setup`, `run`, fin de la
    // fenêtre, journal écrit. Rend le code de sortie (EXIT_SUCCESS / EXIT_FAILURE ; --help : succès).
    static int main(int argc, char **argv, ApplicationSettings settings, const SetupCallback &setup = {});

    Application(const Application &) = delete;
    Application &operator=(const Application &) = delete;
    ~Application();

    // ── Boucle ────────────────────────────────────────────────────────────────
    // Images jusqu'à `quit`, la fermeture de la fenêtre, `frames` ou la capture. Faux si une image ou la capture a échoué.
    bool run();
    // Une image (ordre en tête du fichier), même après un arrêt demandé (`run` ne la rappelle plus). Faux : arrêt demandé
    // (`quit`, `frames` ou capture atteints, fenêtre fermée : alors rien n'est rendu) ; erreur : image ratée.
    core::Result<bool> frame();
    void quit() noexcept;
    bool quitting() const noexcept;

    void onUpdate(UpdateCallback callback);
    void onUi(UiCallback callback);
    void onRender(RenderCallback callback);
    // Début d'image, avant les pas de simulation (échantillonner des entrées, changer de scène).
    void onFrameStart(UpdateCallback callback);
    // Fin de `run`, avant la destruction (l'application existe encore).
    void onExit(std::function<void(Application &)> callback);

    // ── Modules et addons (app/module.hpp) ────────────────────────────────────
    // Démarre un module de `ApplicationSettings::manualModules`, hors d'une image. kNotFound : aucun module de ce nom dans le
    // programme ; kAlreadyExists : déjà démarré ; kInvalidArgument : une de ses dépendances ne l'est pas ; sinon l'erreur de sa
    // fonction d'entrée (il n'est alors pas démarré, et un nouvel essai est permis).
    core::Result<> startModule(std::string_view name);
    bool moduleStarted(std::string_view name) const noexcept;
    // Modules démarrés, dans l'ordre. Un module n'en part jamais : la liste ne fait que grandir.
    std::span<const std::unique_ptr<ModuleContext>> modules() const noexcept;

    // Arrête l'avance de la simulation (`steps` = 0) ; le rendu et les rappels continuent.
    void pauseSimulation(bool paused) noexcept;
    bool simulationPaused() const noexcept;
    // Arrête les lecteurs des modèles animés `kSingle` (pose figée, avancés de 0 s par le système de la scène) ; les foules
    // (`kCrowd`) suivent le `time` de leurs composants, que le jeu fait avancer.
    void pauseAnimations(bool paused) noexcept;
    bool animationsPaused() const noexcept;
    // API-40 : bloom (REN-18, `renderer::BloomFeature`), décidé avant chaque image. Créé la première fois qu'il sert (avec `hdr`,
    // le tonemapping de la création est alors refait après lui, mêmes réglages). Sans `hdr`, la scène passe en RGBA16F, suivie
    // d'un tonemapping « clamp » sans sRGB (couleurs inchangées, bornées à [0, 1]) seulement aux images où il est actif ; sinon
    // elle reste en RGBA8, sans effet de plus.
    void setBloom(BloomMode mode) noexcept;
    BloomMode bloom() const noexcept;
    bool bloomActive() const noexcept; // appliqué à la dernière image
    // M11 : ajoute un plugin qui modifie l'image de la scène (brouillard, effet plein écran) AVANT le bloom et le tonemapping, refaits
    // après lui avec les mêmes réglages : avec `hdr`, il travaille sur les couleurs linéaires. `scene().addFeature` l'ajouterait
    // après eux. Erreurs de `SceneRenderer::addFeature` (kUnsupported : capacités ; kAlreadyExists : nom pris).
    core::Result<renderer::RenderFeature *> addSceneFeature(std::unique_ptr<renderer::RenderFeature> feature);
    // M10 L3 : réflexions écran (REN-15, `renderer::SsrFeature`). Créées et enregistrées au premier appel, hors d'une image, AVANT
    // le bloom et le tonemapping (s'ils existent déjà, ils sont refaits après elles, mêmes réglages, même état) ; rendues
    // DÉSACTIVÉES (`setEnabled(true)` les montre, `settings()` les règle). Tant qu'elles sont enregistrées, la passe de scène écrit
    // les AOV qu'elles lisent (normales, matériau, profondeur linéaire, albédo), allumées ou non. `removeReflections` les retire.
    core::Result<renderer::SsrFeature *> enableReflections();
    void removeReflections();
    renderer::SsrFeature *reflections() noexcept; // nul sans `enableReflections`
    // REN-20 (A162 point 10) : profondeur de champ (`renderer::DepthOfFieldFeature`). Créée et enregistrée au premier appel qui
    // l'allume, hors d'une image, APRÈS l'éclairage global et les réflexions écran et AVANT le flou de mouvement, le bloom et le
    // tonemapping (refaits après elle, mêmes réglages, même état) ; la profondeur de la scène devient échantillonnable. Réglages
    // donnés : allumée avec eux ; nullopt : éteinte (gardée, sans passe : image inchangée). --dof (`ApplicationSettings::depthOfField`)
    // l'emporte. kUnsupported sans deux cibles couleur (règle 11) ; kInvalidArgument : réglages hors bornes (`depthOfFieldSettings`).
    core::Result<> setDepthOfField(std::optional<renderer::DepthOfFieldSettings> settings);
    renderer::DepthOfFieldFeature *depthOfField() noexcept; // nul tant qu'elle n'a pas été allumée
    // REN-20 : flou de mouvement par objet (`renderer::MotionBlurFeature`), même enregistrement (après la profondeur de champ).
    // Tant qu'il est enregistré, la passe de scène écrit les vecteurs de mouvement (allumé ou non) : l'API simple dessine alors chaque
    // forme seule. --motion-blur l'emporte (seul `shutter` vient de l'option). kInvalidArgument : `shutter` hors de [0, 1].
    core::Result<> setMotionBlur(std::optional<renderer::MotionBlurSettings> settings);
    renderer::MotionBlurFeature *motionBlur() noexcept; // nul tant qu'il n'a pas été allumé
    // REN-20 : mise à l'échelle de la scène (`Upscaler`) et échelle de rendu (0,25 à 1). FSR1 et TAAU sont créés au premier appel qui
    // les choisit (`renderer::enableFsr1`, `enableTaau` : ce dernier demande les vecteurs de mouvement, à faire avant les maillages),
    // puis activés (`SceneRenderer::setActiveUpscaleMode`). Défaut : kBilinear à l'échelle 1, image inchangée. Avec la résolution
    // dynamique allumée, l'échelle est la sienne (celle-ci revient quand elle s'éteint). --upscale et --render-scale l'emportent,
    // chacun pour sa part. kInvalidArgument : échelle hors bornes ; kUnsupported : mode refusé par le renderer (l'ancien reste).
    core::Result<> setUpscaler(Upscaler upscaler, float renderScale);
    Upscaler upscaler() const noexcept;
    float renderScale() const noexcept; // celle de `setUpscaler` (la résolution dynamique pose la sienne sur `scene()`)
    // REN-20 : résolution dynamique (`renderer::DynamicResolution`) : l'échelle de rendu suit le temps GPU de l'image (minuteries
    // GPU, `Capabilities::timestampQueries` ; sans elles, un avertissement et le temps de l'image mesuré sur le CPU : le delta réel
    // borné en fenêtre ; EXCEPTION, sans fenêtre ou en capture, le pas fixe de `frame` (étape 1), pour que les captures restent
    // identiques d'une exécution à l'autre : l'échelle n'y suit donc pas la charge). Réglages donnés : allumée avec eux ; nullopt :
    // éteinte, l'échelle de `setUpscaler` revient. --dynamic-resolution l'emporte (seul le budget vient de l'option). kInvalidArgument :
    // réglages refusés par `DynamicResolution::validate`.
    core::Result<> setDynamicResolution(std::optional<renderer::DynamicResolutionSettings> settings);
    const renderer::DynamicResolution *dynamicResolution() const noexcept; // nul tant qu'elle n'a pas été allumée

    // M10 L6 : éclairage global par sondes (REN-15, `renderer::GiFeature`). Créé et enregistré au premier appel, hors d'une image,
    // ALLUMÉ : sans grille d'irradiance (`GiFeature::setVolume`) ni sonde de reflet (`addReflectionProbe`), l'image ne change pas.
    // Placé avant les réflexions écran (refaites après lui, mêmes réglages, même état) pour qu'elles lisent ses sondes de reflet.
    // Refusé (kUnsupported) sans compute. Ensuite, les dessins de la scène y sont rejoués à chaque image : l'API simple dessine
    // alors chaque forme seule (pas d'instances, que les captures ne voient pas). `removeGlobalIllumination` le retire.
    core::Result<renderer::GiFeature *> enableGlobalIllumination();
    core::Result<renderer::GiFeature *> enableGlobalIllumination(const renderer::GiSettings &settings);
    void removeGlobalIllumination();
    renderer::GiFeature *globalIllumination() noexcept; // nul sans `enableGlobalIllumination`
    // M10 L7 (REN-16) : éclairage précalculé (renderer/baked_lighting.hpp), en sondes cuites.
    // Chargement d'un fichier « OGBL » : sa grille et ses sondes de reflet vont dans l'éclairage global (ajouté s'il manque, sans
    // capture : pas besoin du compute), qui ne capture plus ; les lumières Baked n'éclairent plus en temps réel. Rend les
    // identifiants des sondes de reflet ajoutées (à retirer par l'appelant). kNotFound sans fichier ; erreurs de lecture ; rien
    // n'est changé en cas d'erreur de lecture.
    // M10 L7c-7 : ses lightmaps (v2) vont au plugin `lightmaps()` (ajouté s'il manque) si l'empreinte de la scène (objets qui
    // reçoivent une lightmap, à cet instant, dans l'ordre canonique) est la leur : chaque objet lit alors la sienne
    // (`MeshRenderer::lightmapIndex`). Sinon repli : un avertissement, les objets lisent la grille de sondes comme les objets
    // dynamiques (`renderer::applyLightmaps`), jamais une lightmap fausse. Un fichier sans grille ni sonde de reflet n'ajoute pas
    // l'éclairage global.
    core::Result<std::vector<std::uint32_t>> loadBakedLighting(const std::filesystem::path &file);
    // M10 L7d : keyframed bake chargé : les `keyframes` fichiers de `file` (`renderer::bakedKeyframePath` : salle.k0.oglight…),
    // mélangés selon `setBakedLightingBlend` (les deux keyframes voisines, sur le processeur, renvoyées au plugin à l'image
    // suivante quand t change). Mêmes erreurs que `loadBakedLighting`, kNotFound si une keyframe manque.
    core::Result<std::vector<std::uint32_t>> loadBakedLighting(const std::filesystem::path &file, std::uint32_t keyframes);
    // M10 L7d : position t ∈ [0, 1] de la lumière sur son chemin (borné ; NaN ignoré). Gardée sans keyframes chargées (appliquée au
    // chargement), y compris après `clearBakedLighting` : un nouveau chargement part du dernier t demandé. Le blend est refait à
    // l'image suivante, seulement si t a changé.
    void setBakedLightingBlend(float t) noexcept;
    float bakedLightingBlend() const noexcept;
    std::uint32_t bakedKeyframes() const noexcept; // keyframes chargées (0 : aucune)
    // Retour au temps réel : lumières Baked de nouveau allumées, captures rendues si l'éclairage global a été demandé dynamique
    // (`enableGlobalIllumination` avec `dynamicUpdates`), grille retirée. Les sondes de reflet restent (à retirer par l'appelant).
    void clearBakedLighting();
    // Cuisson de la grille et des sondes de reflet posées dans l'éclairage global (`renderer::GiBake`), une image après l'autre ;
    // à la fin, écrit `file` (« OGBL », dossiers créés) et, avec `ApplicationSettings::bakeLighting`, arrête l'application.
    // kUnsupported sans éclairage global capable de capturer ; kInvalidArgument sans grille ni sonde de reflet ; kBusy pendant
    // une autre cuisson. Les erreurs de fin (écriture) font échouer `run`.
    // Pendant la cuisson (quelques images), les lumières Realtime ne sont pas envoyées : appelée dans une partie fenêtrée,
    // l'écran les perd le temps de la cuisson (G974 ; prévu pour `--bake-lighting --headless`).
    // `ApplicationSettings::bakeQuality` (--bake-quality ; défaut : les réglages par défaut de `renderer::GiBakeSettings`).
    // Avec la variable d'environnement `ORS_PROGRESS=1` (posée par `orosmo bake`), le fichier écrit est aussi annoncé sur la
    // sortie standard : `@@ors baked <ms> <chemin absolu>`.
    //
    // M10 L7c-7 (lightmaps, A138) : la même cuisson cuit aussi les lightmaps des objets qui contribuent
    // (`MeshRenderer::contributeGI`, maillage `kSingle` fait par `addMesh` d'un `MeshBuilder` avec UV2), sur le CPU
    // (`renderer::bakeLightmaps`), avec la scène et les lumières (Mixed, Baked) du moment de l'appel ; le fichier passe alors en
    // « OGBL » v2 avec ses pages (`BakedLighting::lightmaps`). Sans objet qui reçoit une lightmap, rien ne change (mêmes octets
    // qu'avant). Avec des objets qui en reçoivent, ni grille ni sonde de reflet n'est exigée : sans elles (ou sans éclairage
    // global), seules les lightmaps sont cuites, tout de suite (pas d'image de plus). Réglages : `lightmapSettings`.
    core::Result<> bakeLighting(const std::filesystem::path &file);
    core::Result<> bakeLighting(const std::filesystem::path &file, const renderer::GiBakeSettings &settings);
    // M10 L7d : keyframed bake : la lumière `path.light` est posée à chaque keyframe (`World::setPositionNow`, t = k / (N − 1)),
    // deux images passent (ombres refaites), puis la scène est cuite à partir d'une grille vide (`GiBakeSettings::startEmpty`) dans
    // `renderer::bakedKeyframePath(file, k)` ; les autres lumières restent fixes. Chaque fichier est annoncé (`@@ors baked`,
    // avec `ORS_PROGRESS=1`) ; avec `ApplicationSettings::bakeLighting`, l'application s'arrête après la dernière keyframe.
    // kInvalidArgument : chemin invalide, entité sans lumière ou lumière Realtime (rien d'elle n'est cuit) ; autres erreurs comme
    // `bakeLighting(file, settings)`.
    core::Result<> bakeLighting(const std::filesystem::path &file, const renderer::GiBakeSettings &settings, const BakedLightPath &path);
    bool bakingLighting() const noexcept;
    // M10 L7c-7 : réglages des lightmaps des prochaines cuissons. Par défaut le préréglage de `ApplicationSettings::bakeQuality`
    // (Medium, `lightmapQuality`) ; donnés ici, ils servent tels quels, sauf si --bake-quality est sur la ligne de commande
    // (`ApplicationSettings::bakeQualityGiven`) : le préréglage de l'option l'emporte, sauf `texelsPerUnit` et `lightmapper` gardés.
    // M10 bis L14 : --lightmapper (`ApplicationSettings::lightmapper`) remplace `lightmapper`. Hors bornes
    // (`LightmapSettings::validate`) : refusés, journal.
    void setLightmapSettings(const renderer::LightmapSettings &settings);
    renderer::LightmapSettings lightmapSettings() const;
    // M10 L7c-7 : plugin des lightmaps de la scène (créé au premier chargement de données qui en ont) ; nul sinon.
    renderer::LightmapFeature *lightmaps() noexcept;

    // ── Scène ─────────────────────────────────────────────────────────────────
    scene::World &world() noexcept;
    sim::Simulation &simulation() noexcept;
    const RenderComponentTypes &components() const noexcept;
    // Caméra de l'image (remplacée par la caméra active de la scène si une entité porte `CameraComponent`).
    renderer::Camera &camera() noexcept;

    // Entité avec ce composant et cette transformation locale.
    scene::Entity spawn(const MeshRenderer &component, const scene::Transform &transform = {});
    scene::Entity spawn(const LightComponent &component, const scene::Transform &transform = {});
    scene::Entity spawn(const CameraComponent &component, const scene::Transform &transform = {});
    scene::Entity spawn(const AnimatedModelComponent &component, const scene::Transform &transform = {});

    // ── Ressources (poignées des composants) ─────────────────────────────────
    core::Handle<renderer::Mesh> addMesh(renderer::Mesh mesh);
    core::Result<core::Handle<renderer::Mesh>> addMesh(const renderer::MeshData &data);
    core::Result<core::Handle<renderer::Mesh>> addMesh(const renderer::MeshBuilder &builder);
    // Maillage avec un matériau créé par `createMaterial` ; kInvalidArgument si `builder` n'est pas en `MeshLayout::kPbr`.
    core::Result<core::Handle<renderer::Mesh>> addMesh(const renderer::MeshBuilder &builder, const renderer::PbrMaterialDesc &material);
    // Matériau PBR avec les textures par défaut du chargeur de modèles ; récepteur d'ombres si `shadows`.
    core::Result<std::shared_ptr<renderer::PbrMaterial>> createMaterial(const renderer::PbrMaterialDesc &desc);
    renderer::Mesh *mesh(core::Handle<renderer::Mesh> handle) noexcept;
    // G1295 : le maillage `handle` a pour programmes imposés les variantes réceptrices d'ombres compilées avec les définitions de
    // la scène (`ShadowFeature::receiverProgramWith(scene().shaderDefines())`, la variante instanciée et, avec des lightmaps,
    // celle de `scene().lightmapShaderDefines()`), comme les formes de l'API simple. Ces définitions changent pendant le jeu
    // (éclairage global allumé ou éteint, sorties auxiliaires, ombres de contact...) : avant chaque rendu (étape 5, avant
    // `beginFrame`), quand elles ont changé, l'application donne à chaque maillage suivi les variantes des définitions courantes ;
    // sans cela, un programme compilé pour un plugin éteint lirait des liaisons que le groupe 0 de l'image ne fournit plus (refusé
    // par Vulkan, liaison périmée lue sans erreur par OpenGL). Les programmes en place à l'inscription sont ceux que l'appelant
    // déclare suivre (posez les variantes réceptrices AVANT l'appel ; un programme à vous posé avant l'inscription est donc suivi, et
    // remplacé au prochain changement). Ensuite, seul le programme que l'application a posé (même objet ; ou la variante avec
    // lightmap posée par `loadBakedLighting`) est remplacé : un programme posé depuis par d'autres (matériau, `Mesh::setProgram`)
    // reste tel quel, même s'il est la variante des définitions courantes ; une nouvelle inscription reprend les programmes du
    // moment. Les maillages retirés des ressources sont oubliés à l'image suivante. Sans `shadows` : rien n'est fait.
    // Erreur : kNotFound (maillage inconnu) seulement. Une variante qui ne compile pas pour les maillages déjà suivis est journalisée
    // (l'inscription continue) ; à l'image, elle fait échouer une seule image, puis n'est retentée qu'au changement suivant.
    core::Result<> followSceneDefines(core::Handle<renderer::Mesh> handle);
    // Modèle animé (glTF), chargé par le chargeur de l'application (textures et programmes partagés) ; matériaux récepteurs
    // d'ombres si `shadows`. Le lecteur se pilote par `animatedModel(h)->play(...)`.
    core::Result<core::Handle<anim::AnimatedModel>> loadAnimatedModel(const std::filesystem::path &path);
    core::Result<core::Handle<anim::AnimatedModel>> loadAnimatedModel(const std::filesystem::path &path,
                                                                      const anim::AnimatedModelOptions &options);
    core::Result<core::Handle<anim::AnimatedModel>> addAnimatedModel(assets::Model model);
    // G1461 : des données partagées avec d'autres copies, sans les recopier.
    core::Result<core::Handle<anim::AnimatedModel>> addAnimatedModel(std::shared_ptr<const assets::Model> model);
    anim::AnimatedModel *animatedModel(core::Handle<anim::AnimatedModel> handle) noexcept;
    SceneResources &resources() noexcept;
    // Chemin d'une ressource : `resourceDirectory / relative`.
    std::filesystem::path resourcePath(const std::filesystem::path &relative) const;

    // ── Interface : vue racine ────────────────────────────────────────────────
    // Installe la vue `.cui` (structure générée, `HudView.gen.h`) comme racine de l'interface, par l'hôte `views()` : en
    // développement (`OROSMO_CUI_RELOADABLE`) avec un module de jeu, construite par la bibliothèque de jeu et reconstruite quand
    // un `.cui` est enregistré ; sinon (version finale, ou bibliothèque de jeu absente), la vue liée dans l'exécutable. Erreurs de
    // `ViewHost::setRoot` ; kUnsupported sans interface (`settings.ui`).
    template <class View> core::Result<> setView(View view);
    // Hôte de la vue racine ; `views()` sans interface : assertion (ENGINE_ASSERT).
    ViewHost &views() noexcept;

    // ── Couches d'interface par-dessus la racine ──────────────────────────────
    // Une `Ui` de plus (même police et thème), dessinée après la racine, dans l'ordre d'ajout : un affichage qui reste quelle que
    // soit la vue en dessous (compteur d'images…). Elle ne reçoit ni souris, ni clavier, ni manette. kUnsupported sans interface ;
    // kBusy pendant une mise à jour de l'interface. L'hôte rendu vit jusqu'à `removeOverlay` ou la fin de l'application.
    core::Result<ViewHost *> addOverlay();
    // Faux si `overlay` n'est pas (ou plus) une couche de cette application, ou pendant la mise à jour d'une couche.
    bool removeOverlay(ViewHost *overlay);
    // `Ui` d'une couche (nul si inconnue).
    ui::Ui *overlayUi(const ViewHost *overlay) noexcept;

    // ── Outils de debug du moteur (orosmo/ui/debug_tools.hpp, API-25) ─────────
    // Créés au premier appel (police et thème de l'application), fermés ; ils inspectent `world()` et l'interface racine. Ouverts
    // (`debugTools()->open()`, ou `toggle()` sur une touche choisie par le programme), ils passent avant l'interface à chaque
    // image : la souris et le clavier qu'ils prennent ne vont pas à l'interface (le programme lit `wantsMouse` /
    // `wantsKeyboard` pour ses propres entrées), et ils sont dessinés au-dessus de tout, couches comprises. Fermés, ils ne font
    // rien. kUnsupported sans interface ; kBusy pendant une mise à jour de l'interface.
    core::Result<ui::debug::DebugTools *> enableDebugTools();
    // Détruits (hors de la mise à jour de l'interface ; faux sinon) ; vrai aussi s'il n'y en avait pas.
    bool disableDebugTools();
    ui::debug::DebugTools *debugTools() noexcept; // nul s'ils ne sont pas créés

    // ── Sous-systèmes (API bas niveau) ────────────────────────────────────────
    rhi::Device &device() noexcept;
    rhi::Backend backend() const noexcept;
    // Vrai si Vulkan n'a pas démarré et que l'application est passée à OpenGL.
    bool fellBack() const noexcept;
    const renderer::RenderContext &renderContext() const noexcept;
    renderer::SceneRenderer &scene() noexcept;
    // M10 L9 : vrai si les passes sont mesurées par des minuteries GPU : `ApplicationSettings::gpuTimings`, horodatages, le
    // fournisseur de cette application installé dans le Profiler (pas celui d'une autre) et `core::Profiler::GpuTimingsEnabled()`
    // (éteint : faux, mesures CPU ; rallumé : vrai de nouveau).
    bool gpuTimingsActive() const noexcept;
    // M10 bis L15 : écrit maintenant le rapport de `ApplicationSettings::perfReport` (images mesurées jusqu'ici). Appelé de
    // lui-même à l'arrêt de la boucle, si des images ont été relevées depuis la dernière écriture (un appel pendant la boucle
    // n'empêche pas d'écrire les suivantes à l'arrêt) ; un second appel réécrit le fichier. kUnsupported sans `perfReport` ; kIo
    // si l'écriture échoue.
    core::Result<> writePerfReport();
    renderer::ShadowFeature *shadows() noexcept; // nul sans `shadows`
    renderer::LightManager &lights() noexcept;
    SceneRenderSystem &sceneSystem() noexcept;
    // Chargeur de modèles de l'application, créé au premier appel (erreurs de `ModelLoader::create`).
    core::Result<assets::ModelLoader *> modelLoader();
    // Interface (`settings.ui`) ; `ui()` sans interface : assertion (ENGINE_ASSERT) et comportement indéfini.
    bool hasUi() const noexcept;
    ui::Ui &ui() noexcept;
    platform::Window *window() noexcept; // nul sans fenêtre
    void setGamepadNavigation(bool enabled) noexcept;
    bool gamepadNavigation() const noexcept;
    // Manettes de l'application, relues à chaque image avec une fenêtre ; `simulate` marche aussi sans fenêtre (tests).
    platform::Gamepads &gamepads() noexcept;
    GameModule *game() noexcept; // nul sans jeu
    const ApplicationSettings &settings() const noexcept;

    // Taille de l'image de la dernière image rendue (fenêtre : tampon d'image ; sans fenêtre ou en capture : width × height).
    rhi::Extent2D outputSize() const noexcept;
    // Image composée (scène + interface) de la dernière image rendue, lue sur le GPU. kNotFound avant la première image ; kUnsupported
    // si elle a été dessinée droit dans la fenêtre (`ApplicationSettings::readableOutput` faux).
    core::Result<renderer::Image> readOutput();
    std::uint64_t frameIndex() const noexcept;

    struct Impl;

  private:
    core::Result<> startProjectModules();
    core::Result<> canSetView() const;
    explicit Application(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

template <class View> core::Result<> Application::setView(View view)
{
    if (auto ready = canSetView(); !ready)
        return ready;
#if defined(OROSMO_CUI_RELOADABLE)
    // Sans jeu, ou jeu lié statiquement (`GameSource::fromApi`) : rien d'où recharger, la vue liée dans l'exécutable.
    if (game() == nullptr || !game()->hotReloadable())
        return views().setLinkedRoot(std::move(view));
#endif
    return views().setRoot(std::move(view));
}

} // namespace orosmo::app
