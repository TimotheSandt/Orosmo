// --scene lighting (M10 L9) : la scène de l'éclairage avancé de M10, rendue par l'API simple (`oro::Game` attaché à une
// `app::Application`), qui relie déjà chaque effet (A148). Une boîte ouverte en haut et devant (murs rouge et vert, sol brillant),
// un néon et un disque lumineux (L2), une lampe ponctuelle ombrée (L1), un soleil large (pénombre variable, L4), un cube qui
// luit et éclaire (L5), une grille de sondes et une sonde de reflet (L6), des réflexions écran (L3), un tabouret à ombre dédiée
// (L8) et, si demandé, l'éclairage précalculé et les lightmaps (L7). Chaque effet est allumé par défaut et s'éteint seul par
// son option (`LightingEffects`, launch_options.hpp) : même caméra, mêmes objets, seul l'effet change (captures avec et sans comparables).
#pragma once

#include "launch_options.hpp"
#include "ui/performance_stats.hpp"

#include <orosmo/app/application.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/gi_feature.hpp>
#include <orosmo/rhi/types.hpp>

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <utility>
#include <string>
#include <vector>

namespace demo
{

inline constexpr const char *kLightingSceneName = "lighting";
// Budget GPU (ms) de la résolution dynamique allumée par la touche 8 : 60 images par seconde, un peu de marge pour l'interface.
inline constexpr float kDefaultDynamicResolutionMs = 15.0f;

// Réglages de la scène, lus par son `start` (`Game::data<LightingSetup>()`).
struct LightingSetup
{
    LightingEffects effects{};
    // Fichier de l'éclairage précalculé (absolu), écrit par `bake`, lu avec `effects.bakedLighting`.
    std::filesystem::path bakedFile;
    // --bake-lighting : la scène est cuite dans `bakedFile` (sondes et lightmaps), puis le programme s'arrête.
    bool bake = false;
    std::optional<orosmo::renderer::Lightmapper> lightmapper; // --lightmapper (M10 bis L14) : traceur de la cuisson ; vide : kCpu
    // Touches 1 à 7 (fenêtre) : chaque effet s'allume ou s'éteint pendant le jeu ; réflexions et éclairage global sont alors
    // créés même éteints (leurs passes restent dans le graphe : pas pour mesurer leur coût).
    bool liveToggles = false;
    oro::ShadowQuality shadowQuality = oro::ShadowQuality::High;
    // Panneau de performances (vue ui/views/performance_view.cui, thème hud.json) : montré si `hud` (l'application doit avoir
    // `settings.ui`). Niveau de départ `hudLevel` (--hud), Ctrl+F passe au suivant. Minuteries GPU selon `gpuTimings` : `kAuto`
    // les allume aux niveaux full et graph seulement (comme les autres scènes), `kOn` toujours, `kOff` jamais.
    bool hud = false;
    HudLevel hudLevel = HudLevel::kFull;
    GpuTimingsMode gpuTimings = GpuTimingsMode::kAuto;
    bool vsync = false; // affiché par le panneau (cadence)
    std::optional<float> dynamicResolutionMs; // allumée au départ, avec ce budget GPU (startingDynamicResolutionMs) ; vide : touche 8 seulement
    // Allumée d'office (pas demandée par --dynamic-resolution) : seulement si le GPU sait se mesurer. Sans horodatages, l'intervalle
    // entre deux images compte aussi l'attente de la vsync, et l'échelle descendrait pour rien.
    bool dynamicResolutionNeedsGpuTimer = false;
    oro::Game *game = nullptr; // posé par `prepareLightingGame`
};

// Mesures du panneau propres à cette scène : l'API simple ne découpe pas le temps CPU comme la démo (pas de Profiler « CPU/… »),
// et l'attente (vsync, GPU) est comprise dans le dessin.
struct LightingHudSample
{
    double updateMs = 0.0;       // `FrameStats::updateMilliseconds`
    double drawMs = 0.0;         // `FrameStats::drawMilliseconds` (interface, dessin et attente de l'écran)
    double intervalMs = 0.0;     // intervalle moyen entre deux images (1000 / FPS moyen)
    std::optional<double> gpuMs; // somme des passes du graphe (minuteries GPU) ; absente sans minuteries
    bool vsync = false;
    bool dynamicResolution = false;
    std::uint32_t drawCalls = 0;
    std::uint32_t instances = 0;
    std::uint32_t shadowDrawCalls = 0;
    std::uint32_t lights = 0;
    std::optional<orosmo::renderer::GiStats> gi; // absente sans éclairage global
    std::string build;                           // « release » ou « debug, graphics validation requested »
};

// Ce qui borne l'image, estimé : le GPU quand ses passes prennent au moins 85 % de l'intervalle, sinon la vsync (avec) ou le
// CPU (sans). Sans minuteries GPU : « n/d ».
std::string frameLimitText(double intervalMs, std::optional<double> gpuMs, bool vsync);
// Remplace les lignes du panneau que la démo remplit avec ses propres mesures (image, GPU, CPU, dessins, objets, effets).
void writeLightingHudText(PerformanceText &text, const LightingHudSample &sample, const LightingEffects &effects);

// Ajoute la scène « lighting » au jeu et règle ce qui se décide avant `run` / `attach` (ombres, réflexions, éclairage global,
// éclairage précalculé, bloom). `game` doit vivre plus longtemps que l'application qui le porte.
void prepareLightingGame(oro::Game &game, const LightingSetup &setup);

// Lancement depuis la démo : options de la ligne de commande déjà lues.
struct LightingRun
{
    orosmo::rhi::Backend backend = orosmo::rhi::Backend::kVulkan;
    bool backendFallback = true;
    bool headless = false;
    int width = 1280;
    int height = 720;
    bool vsync = true;
    std::uint32_t frames = 10;         // sans fenêtre : images rendues (capture : la dernière)
    std::string captureDirectory;      // non vide : <dossier>/scene.png après `frames` images
    bool gpuTimings = false;           // temps GPU de chaque passe, médiane de la seconde moitié des images
    // Panneau de performances (--ui off : aucun) ; montré seulement en fenêtre, hors capture, cuisson et --perf-report.
    bool hud = true;
    HudLevel hudLevel = HudLevel::kFull;
    GpuTimingsMode gpuTimingsMode = GpuTimingsMode::kAuto; // --gpu-timings
    // M10 bis L15 : --perf-report : rapport écrit par l'application (`ApplicationSettings::perfReport`) après `perfFrames` images.
    std::string perfReport;
    std::uint32_t perfFrames = 0;
    std::vector<std::pair<std::string, std::string>> perfOptions;
    std::optional<float> dynamicResolutionMs; // --dynamic-resolution
    LightingSetup setup{};
};

// Budget de la résolution dynamique au départ : celui de --dynamic-resolution, sinon kDefaultDynamicResolutionMs quand la scène se
// joue en fenêtre, sinon rien (captures, cuisson, sans fenêtre, --perf-report, --gpu-timings on : pleine résolution).
std::optional<float> startingDynamicResolutionMs(const LightingRun &run);

// Temps d'une passe du graphe de l'image (ms, GPU ou CPU : `TimerSource`), sur les images mesurées : médiane et 10e centile.
// Sur un GPU partagé, les autres travaux ne font qu'allonger une image : le 10e centile approche le coût au repos.
struct PassTime
{
    std::string name;
    double medianMs = 0.0;
    double lowMs = 0.0;
};

// Centile `fraction` (0 à 1, au plus proche rang inférieur ; vide : 0). `medianOf` : fraction 0,5.
double percentileOf(std::vector<double> values, double fraction);
double medianOf(std::vector<double> values);
// Source des temps : minuteries GPU, ou CPU (repli sans `Capabilities::timestampQueries`, ou minuteries GPU coupées).
enum class TimerSource : std::uint8_t
{
    kGpu,
    kCpu,
};
// Ligne « Perf: pass timers source=gpu|cpu », puis « Perf: pass <nom> gpuMedianMs=<ms> gpuLowMs=<ms> » (clés `cpu…` pour des
// temps CPU), puis les totaux. tools/lighting_costs.py ne lit que les temps GPU et refuse une sortie de temps CPU.
void printPassTimes(std::ostream &out, const std::vector<PassTime> &passes, TimerSource source);

// Lance la scène (fenêtre, ou sans fenêtre : `frames` images), écrit la capture, journalise les temps des passes. Code de sortie.
int runLightingDemo(const LightingRun &run);

} // namespace demo
