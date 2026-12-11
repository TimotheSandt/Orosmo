// REN-20b (M10 bis L4, noyau) : résolution dynamique (dynamic resolution). Un contrôleur choisit, d'après le temps GPU mesuré et
// un budget, l'échelle de rendu de `SceneRenderer` (`setRenderScale`) dans [minScale, maxScale] ; la scène est rendue à
// échelle × taille de sortie puis remise à la taille de sortie par le mode de mise à l'échelle actif (passe « upscale » du graphe :
// `BilinearBlitUpscaleMode` par défaut, ou FSR1 : `Fsr1UpscaleMode`, fsr1.hpp, M10 bis L4b). Noms d'Unreal (`r.DynamicRes.*`) et d'Unity
// (`DynamicResolutionHandler`, `ScalableBufferManager`) : `targetFrameTimeMs`, `minScale`, `maxScale`, `scaleStep`.
//
// Le filtre est déterministe (aucune horloge, aucun hasard : mêmes temps donnés, mêmes échelles, règle 9) et testable sans GPU :
//   - échelles en grille : niveau 0 = maxScale, niveau k = maxScale − k · scaleStep, le dernier = minScale. Le niveau est un entier :
//     aucune dérive de flottant, et l'échelle maxScale (souvent 1) est atteinte exactement ;
//   - moyenne glissante des `historyFrames` derniers temps ; aucune décision tant qu'elle n'est pas pleine ;
//   - hystérésis : on descend si la moyenne dépasse le budget, on remonte seulement si elle est sous budget × (1 − headroom) ; entre
//     les deux, rien ne change. Le niveau visé suppose un coût proportionnel au nombre de pixels (échelle²) et vise le milieu de la
//     bande, budget × (1 − headroom / 2) ;
//   - pas bornés : au plus `maxStepsDown` niveaux en descente (réagir vite à une surcharge), `maxStepsUp` en remontée (prudent) ;
//   - refroidissement : après un changement, la moyenne est vidée et les `cooldownFrames` temps suivants sont ignorés (les
//     mesures GPU arrivent avec quelques images de retard : elles décrivent encore l'ancienne échelle).
//
// Désactivé par défaut (`setEnabled`) : `beginFrame` ne touche alors ni au renderer ni à l'encodeur, l'image ne change pas
// (règle 2). À l'échelle 1, `SceneRenderer::setRenderScale(1)` coupe la mise à l'échelle : copie 1:1, image identique à l'octet.
//
// Mesure (règle 11) : `attachGpuTimer` lit `Capabilities::timestampQueries` ; sans elles, kUnsupported, et l'application peut
// donner un autre temps (CPU, par exemple) à `update`. Avec elles, un anneau de minuteries GPU (`GpuTimer`, framesInFlight + 1)
// mesure tout ce qui est enregistré entre `beginFrame` et `endFrame`, lu sans bloquer aux images suivantes ; un temps mesuré à un
// autre niveau que le niveau courant est écarté.
//
// Ordre dans l'image :
//     dynamic.beginFrame(renderer, encoder);   // mesures terminées → filtre → setRenderScale ; début de la mesure
//     renderer.beginFrame(encoder);  ...dessins...  renderer.endFrame(output);
//     dynamic.endFrame(encoder);               // fin de la mesure
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/gpu_timer.hpp"
#include "orosmo/rhi/device.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace orosmo::renderer
{

class SceneRenderer;

struct DynamicResolutionSettings
{
    // Budget de temps GPU d'une image, en millisecondes (Unreal `r.DynamicRes.FrameTimeBudget`). Fini et > 0.
    float targetFrameTimeMs = 1000.0f / 60.0f;
    // Bornes de l'échelle de rendu par axe (Unity `minScale` / `maxScale`, Unreal Min/MaxScreenPercentage / 100), dans (0, 1],
    // minScale ≤ maxScale.
    float minScale = 0.5f;
    float maxScale = 1.0f;
    // Pas de la grille des échelles et plus petit changement, dans [0,01 ; 1].
    float scaleStep = 0.05f;
    // Taille de la moyenne glissante (Unreal `r.DynamicRes.HistorySize`), dans [1, 120].
    std::uint32_t historyFrames = 8;
    // Bande d'hystérésis (Unreal `r.DynamicRes.TargetedGPUHeadRoomPercentage` / 100), dans [0 ; 0,5].
    float headroom = 0.1f;
    // Temps ignorés après un changement d'échelle, dans [0, 600].
    std::uint32_t cooldownFrames = 3;
    // Niveaux franchis au plus par décision, en descente et en remontée, dans [1, 100].
    std::uint32_t maxStepsDown = 4;
    std::uint32_t maxStepsUp = 1;
};

struct DynamicResolutionStats
{
    std::uint64_t samples = 0;         // temps acceptés dans la moyenne
    std::uint64_t ignoredSamples = 0;  // refroidissement, ou mesure GPU d'un autre niveau
    std::uint64_t rejectedSamples = 0; // non finis ou ≤ 0
    std::uint64_t increases = 0;       // changements vers une plus grande échelle
    std::uint64_t decreases = 0;       // changements vers une plus petite échelle
    std::uint64_t skippedMeasures = 0; // images non mesurées (toutes les minuteries encore en vol)
    double averageMs = 0.0;            // dernière moyenne glissante complète (0 avant la première)
};

class DynamicResolution
{
  public:
    // Contrôleur aux réglages donnés, au niveau 0 (maxScale), désactivé. kInvalidArgument si un réglage est hors bornes.
    static core::Result<DynamicResolution> create(const DynamicResolutionSettings &settings = {});
    static core::Result<> validate(const DynamicResolutionSettings &settings);

    DynamicResolution(DynamicResolution &&) noexcept = default;
    DynamicResolution &operator=(DynamicResolution &&) noexcept = default;
    DynamicResolution(const DynamicResolution &) = delete;
    DynamicResolution &operator=(const DynamicResolution &) = delete;
    ~DynamicResolution();

    // Nouveaux réglages : refusés (kInvalidArgument, rien ne change) s'ils sont hors bornes ; sinon l'échelle courante est
    // ramenée (bornée) au niveau de la nouvelle grille d'échelle égale ou juste inférieure, et la moyenne est vidée.
    core::Result<> setSettings(const DynamicResolutionSettings &settings);
    const DynamicResolutionSettings &settings() const noexcept { return settings_; }

    void setEnabled(bool enabled) noexcept { enabled_ = enabled; }
    bool enabled() const noexcept { return enabled_; }

    // ── Filtre (CPU, sans GPU) ──────────────────────────────────────────────────────────────────────────────────────
    // Donne le temps GPU d'une image (ms) et rend l'échelle à utiliser. Un temps non fini ou ≤ 0 est rejeté (échelle inchangée).
    float update(double frameTimeMs) noexcept;
    float scale() const noexcept { return scaleOfLevel(level_); }
    std::uint32_t level() const noexcept { return level_; }
    std::uint32_t levelCount() const noexcept { return lastLevel_ + 1; }
    float scaleOfLevel(std::uint32_t level) const noexcept;
    // Retour au niveau 0 (maxScale), moyenne vidée, statistiques gardées.
    void reset() noexcept;
    const DynamicResolutionStats &stats() const noexcept { return stats_; }

    // ── Branchement sur le rendu ────────────────────────────────────────────────────────────────────────────────────
    // Minuteries GPU de l'image (framesInFlight + 1 ; 0 : celui du périphérique). kUnsupported sans
    // `Capabilities::timestampQueries`, kInvalidArgument si une minuterie ne peut être créée.
    core::Result<> attachGpuTimer(rhi::Device &device, std::uint32_t framesInFlight = 0);
    bool hasGpuTimer() const noexcept { return !slots_.empty(); }
    // Avant `SceneRenderer::beginFrame`. Activé : lit les mesures terminées (dans l'ordre, sans bloquer) et les donne au filtre,
    // pose l'échelle sur le renderer (la première fois, son échelle et sa mise à l'échelle sont gardées), commence la mesure.
    // Désactivé : rien, sauf la première image après une désactivation, qui rend au renderer l'échelle gardée.
    void beginFrame(SceneRenderer &renderer, rhi::CommandEncoder &encoder);
    // Après `SceneRenderer::endFrame`, dans le même encodeur : fin de la mesure commencée par `beginFrame`.
    void endFrame(rhi::CommandEncoder &encoder);

  private:
    struct TimerSlot
    {
        std::unique_ptr<GpuTimer> timer;
        bool pending = false;    // commencée, pas encore lue
        std::uint32_t level = 0; // niveau de l'image mesurée
        std::uint64_t frame = 0; // image de beginFrame (abandon d'une mesure jamais terminée)
    };

    explicit DynamicResolution(const DynamicResolutionSettings &settings);
    void configure(const DynamicResolutionSettings &settings);
    void clearHistory() noexcept;
    void collectGpuTimes();
    std::uint32_t levelAtOrBelow(double scale) const noexcept; // plus petit niveau dont l'échelle est ≤ scale (ou le dernier)

    DynamicResolutionSettings settings_;
    bool enabled_ = false;
    std::uint32_t level_ = 0;
    std::uint32_t lastLevel_ = 0;
    std::vector<double> history_; // anneau des derniers temps
    std::uint32_t historyCount_ = 0;
    std::uint32_t historyHead_ = 0;
    std::uint32_t cooldown_ = 0;
    DynamicResolutionStats stats_;

    // Renderer piloté : échelle et mise à l'échelle d'avant la première image activée, rendues à la désactivation.
    bool applied_ = false;
    float savedScale_ = 1.0f;
    bool savedUpscaling_ = false;

    rhi::Device *device_ = nullptr;
    std::vector<TimerSlot> slots_;
    std::uint32_t nextSlot_ = 0;
    bool measuring_ = false;
    std::uint64_t frame_ = 0;
};

} // namespace orosmo::renderer
