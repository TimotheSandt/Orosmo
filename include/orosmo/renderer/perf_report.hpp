// M10 bis L15 : rapport de performance (--perf-report) : temps CPU et GPU de chaque passe du graphe (médiane, 95e centile), durée
// des images, dessins par image, mémoire comptée par le RHI par catégorie, résolution, API et pilote. Mesures relevées image après
// image par `PerfRecorder`, écrites en JSON par `writePerfReport` (clés et ordre fixes : deux lancements ne diffèrent que par les
// valeurs mesurées). Aucun appel d'API graphique : temps CPU des passes (`RenderGraph::lastPassTimings`), temps GPU du Profiler
// (minuteries GPU installées par l'application), compteurs du RHI (`Device::stats`, `Device::memoryStats`).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/core/profiler.hpp"
#include "orosmo/rhi/device.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace orosmo::renderer
{

class RenderGraph;

// Statistiques d'une suite de mesures (millisecondes, ou nombres pour les dessins).
struct PerfStatistic
{
    std::size_t samples = 0;
    double median = 0.0;
    double p95 = 0.0;
    double min = 0.0;
    double max = 0.0;
    double mean = 0.0;
};
PerfStatistic perfStatistic(std::vector<double> samples);

struct PerfPassReport
{
    std::string name;    // nom de la passe dans le graphe (sans le préfixe du Profiler)
    PerfStatistic cpuMs; // enregistrement des commandes de la passe sur le processeur
    PerfStatistic gpuMs; // minuterie GPU de la passe (samples 0 sans minuteries GPU)
};

// Ce qui décrit l'exécution, posé par le programme (pas mesuré).
struct PerfReportInfo
{
    std::string program; // "demo", "game"...
    std::string scene;   // nom de la scène ("default", "lighting"...)
    rhi::Backend backend = rhi::Backend::kVulkan;
    std::string device; // Capabilities::deviceName
    std::string driver; // Capabilities::driverVersion
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool headless = false;
    bool vsync = false;
    // Réglages du lancement (nom, valeur), dans l'ordre donné par le programme ; `report` met en tête `framesInFlight`, lu sur le
    // périphérique.
    std::vector<std::pair<std::string, std::string>> options;
};

struct PerfReport
{
    PerfReportInfo info;
    std::uint64_t totalFrames = 0;
    std::uint64_t warmupFrames = 0;
    std::uint64_t measuredFrames = 0;
    bool gpuTimers = false; // minuteries GPU actives à chaque image mesurée ; faux : `gpuMs` vides
    PerfStatistic frameMs;  // durée de chaque image (de début à début, attente comprise)
    PerfStatistic cpuMs;    // travail du processeur de chaque image (durée moins l'attente du GPU et de la vsync)
    PerfStatistic drawCalls;
    PerfStatistic dispatches;
    std::vector<PerfPassReport> passes; // ordre de première exécution
    rhi::MemoryStats memory;            // relevée à la fin de la dernière image mesurée
};

// Une image terminée, donnée au recorder après sa soumission.
struct PerfFrame
{
    double frameMs = 0.0;   // durée de l'image
    double waitMs = 0.0;    // part bloquée (attente du GPU, vsync) ; 0 si inconnue
    bool gpuTimers = false; // minuteries GPU actives pendant cette image (Profiler)
};

// Une passe exécutée pendant l'image (forme de `RenderGraph::PassTiming`) : clé du Profiler et temps d'enregistrement CPU.
struct PerfPassTiming
{
    core::Profiler::Key key;
    std::chrono::nanoseconds cpu{0};
};

// Relevé image après image. Les `warmupFrames` premières images ne comptent pas (compilation des pipelines, premiers envois) ;
// les mesures GPU des passes sont prises au Profiler (`Profiler::SampleCount` / `RecentSamples`) dès qu'elles arrivent, quelques
// images après leur passe, et rattachées à l'image qui les a produites (les mesures arrivent dans l'ordre des exécutions) : celle
// d'une image de mise en route ne compte pas, même arrivée pendant une image mesurée ; `report` reprend celles arrivées après la
// dernière image. Coût : quelques lectures de compteurs par passe et par image, seulement quand un rapport est demandé.
class PerfRecorder
{
  public:
    // Relève les compteurs du Profiler et, si `device` est donné, ses compteurs de commandes (sinon partis de 0 : les commandes
    // d'avant le recorder comptent dans la première image) : à créer avant la première image relevée.
    explicit PerfRecorder(std::uint64_t warmupFrames, const rhi::Device *device = nullptr);

    // `graph` : graphe exécuté pour cette image (nul : pas de passes) ; `device` : compteurs de commandes.
    void recordFrame(const PerfFrame &frame, const RenderGraph *graph, const rhi::Device &device);
    // Même chose avec les passes données une à une ; `profilePrefix` est retiré de leurs noms.
    void recordFrame(const PerfFrame &frame, std::span<const PerfPassTiming> passes, std::string_view profilePrefix,
                     const rhi::Device &device);
    std::uint64_t frames() const noexcept { return frames_; }
    std::uint64_t measuredFrames() const noexcept { return frames_ > warmupFrames_ ? frames_ - warmupFrames_ : 0; }
    std::uint64_t warmupFrames() const noexcept { return warmupFrames_; }
    // Rapport des images mesurées ; la mémoire est relevée maintenant (`device.memoryStats()`).
    PerfReport report(PerfReportInfo info, const rhi::Device &device) const;

  private:
    struct PassSamples
    {
        core::Profiler::Key key;
        std::string name;
        std::vector<double> cpuMs;
        std::vector<double> gpuMs;
        std::uint64_t gpuCount = 0;              // `Profiler::SampleCount` déjà pris
        std::deque<std::uint64_t> pendingFrames; // images dont la mesure GPU n'est pas encore arrivée, dans l'ordre
    };
    PassSamples &pass(const core::Profiler::Key &key, std::size_t prefixLength);
    // Lit les mesures arrivées pour `p` et garde celles des images mesurées.
    void collectGpu(PassSamples &p) const;

    std::uint64_t warmupFrames_ = 0;
    std::uint64_t frames_ = 0;
    bool gpuEveryFrame_ = true;
    std::vector<double> frameMs_;
    std::vector<double> cpuMs_;
    std::vector<double> drawCalls_;
    std::vector<double> dispatches_;
    std::uint64_t lastDrawCalls_ = 0;
    std::uint64_t lastDispatches_ = 0;
    std::vector<PassSamples> passes_;
    std::unordered_map<std::string, std::uint64_t> countsBefore_; // `Profiler::SampleCounts` avant l'image en cours
};

// Texte JSON du rapport (UTF-8, clés et ordre fixes, nombres arrondis au dix-millième).
std::string toJson(const PerfReport &report);
// Refuse (kInvalidArgument) un chemin vide, un dossier, ou un fichier dont le dossier n'existe pas : à appeler au lancement, avant de
// rendre la moindre image.
core::Result<> checkPerfReportPath(const std::filesystem::path &path);
// Écrit le rapport (fichier remplacé) ; kIo si le fichier ne peut pas être écrit.
core::Result<> writePerfReport(const std::filesystem::path &path, const PerfReport &report);

} // namespace orosmo::renderer
