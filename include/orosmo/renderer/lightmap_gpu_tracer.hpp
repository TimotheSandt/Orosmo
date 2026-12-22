// M10 bis L14 (REN-16, EXT-03, G1012) : traceur GPU des lightmaps (« Progressive GPU » d'Unity). Il réalise `LightmapTracer` en
// compute (shaders/rhi/lightmap_trace.comp) avec le tracé de rayons d'EXT-03 (`RayTracingScene`, ray_query.glsl) : ray queries
// matérielles si `Capabilities` les donne, sinon la BVH logicielle sur GPU (la même `TriangleBvh` que le CPU).
//
// Mêmes données que `CpuLightmapTracer` (lightmap_tracer.hpp) : direct de chaque lumière et ciel occulté, rebonds, texels invalides,
// part indirecte et sa variance ; mêmes formules, mêmes nombres aléatoires (`lightmapRandom`, PCG hash refait en GLSL), même ordre
// des échantillons. Les valeurs diffèrent au dernier bit (division et racine du GPU, contraction en FMA) : un rayon rasant peut
// changer de côté et un chemin bifurquer, d'où un écart mesuré et borné par les tests (tests/renderer/lightmap_gpu_tracer_tests.cpp,
// docs/STATUS.md « M10 bis lot L14 ») plutôt que les mêmes octets. Sur une même machine (même pilote), deux cuissons donnent les
// mêmes octets : chaque point est calculé par un seul fil, sans atomique ni somme partagée.
//
// Le CPU reste le défaut (`LightmapSettings::lightmapper` = kCpu) : lui seul donne les mêmes octets sur toutes les plateformes
// (règle 9). `makeLightmapTracer` choisit le traceur selon le réglage et `Capabilities` (règle 11), avec repli propre sur le CPU.
//
// Travail : un fil par point (64 par groupe), points envoyés par lots dont le nombre de rayons est borné (`raysPerDispatch`), un
// envoi et une lecture par lot (pas de long dispatch qui ferait expirer le pilote). Un seul appel à `rtTraceClosest` et à
// `rtTraceAny` dans le shader (règle de G1155) : une machine à états avance d'un rayon par tour de boucle.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/lightmap_tracer.hpp"
#include "orosmo/renderer/ray_tracing_scene.hpp"
#include "orosmo/rhi/capabilities.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace orosmo::core
{
class TaskSystem;
}

namespace orosmo::renderer
{

class RenderContext;
class ShaderProgram;

// Storage buffers du shader : 4 liaisons du tracé de rayons (0 à 3, ray_query.glsl) puis la scène (4), les points (5) et les sorties
// (6) dans le groupe 0. OpenGL : emplacements plats 0 à 6.
inline constexpr std::uint32_t kLightmapGpuBindings = kRayTracingBindingCount + 3;

// Vrai si le GPU peut cuire : compute et au moins `kLightmapGpuBindings` emplacements de storage buffers (pur, testé avec des
// capacités simulées).
bool gpuLightmapperSupported(const rhi::Capabilities &caps) noexcept;

// Borne de la boucle du shader (revue de la PR #152) : nombre exact de tours de la machine à états de lightmap_trace.comp pour
// un point, au pire (chaque tour fait avancer un compteur : lumière, échantillon, chemin ou rebond). `lights` lumières :
//   direct  L × (directSamples + 2) + 1   (préparation, échantillons, somme de chaque lumière ; fin des lumières)
//   ciel    environmentSamples + 2        (préparation, échantillons, somme)
//   chemins indirectSamples × (1 + (bounces + 1) + bounces × (3 L + 2)) + 1 si `needIndirect` (ouverture, segments, NEE d'un
//           échantillon par lumière et roulette à chaque impact ; fin des chemins), sinon 0.
// Le traceur pousse cette borne plus `kLightmapGpuStepMargin` (au plus 2^32 - 1) : un point qui l'atteint (scène corrompue, NaN
// qui bloquerait une phase, erreur du shader) s'arrête au lieu de tourner jusqu'au délai de garde du pilote (TDR), et sort
// invalide ; le CPU le voit (`GpuLightmapTracerStats::stepLimitPoints`, avertissement au journal).
std::uint64_t lightmapGpuStepBound(std::uint64_t lights, const LightmapSettings &settings, bool needIndirect) noexcept;
inline constexpr std::uint64_t kLightmapGpuStepMargin = 64;

// Traceur choisi (pur) : kCpu -> kCpu ; kGpu et kAuto -> kGpu si `caps` (non nul) le permet, sinon kCpu.
Lightmapper chooseLightmapper(Lightmapper wanted, const rhi::Capabilities *caps) noexcept;

struct GpuLightmapTracerDesc
{
    // Faux : jamais les ray queries matérielles (BVH logicielle sur GPU), même disponibles (mesures, pilote à éviter : G1095).
    bool allowHardware = true;
    // Rayons estimés par lot (un envoi au GPU) : borne la durée d'un dispatch. Au moins un point par lot (un point qui demande
    // plus de rayons que cela fait un lot à lui seul).
    std::uint64_t raysPerDispatch = std::uint64_t{1} << 22;
    // Tours au plus de la boucle du shader par point ; 0 : `lightmapGpuStepBound` + `kLightmapGpuStepMargin` (tests : borne
    // exacte, borne trop courte, ou 2^32 - 1, l'ancienne boucle sans borne réaliste).
    std::uint32_t maxSteps = 0;
};

// Bilan cumulé des appels à `bake` depuis la création ou `resetStats` (journal, tests, mesures). `bakeLightmaps` appelle le
// traceur deux fois quand une lumière est Mixed (rebonds de toutes, puis direct des Baked seules) : le bilan compte les deux.
struct GpuLightmapTracerStats
{
    RayTracingMode mode = RayTracingMode::kDisabled; // kHardware ou kSoftware (dernier appel)
    std::uint32_t bakes = 0;                         // appels à `bake` avec au moins un point
    std::uint32_t dispatches = 0;                    // lots envoyés
    std::uint64_t sceneBytes = 0;                    // tampon de la scène (lumières, matériaux, triangles, textures ; dernier appel)
    double buildMs = 0.0;                            // CPU : scène de rayons (BVH ou BLAS), tampon de la scène, programme
    double traceMs = 0.0;                            // envoi, calcul et lecture des lots (horloge du CPU)
    std::uint32_t maxSteps = 0;                      // borne de la boucle du shader poussée (dernier appel)
    std::uint64_t stepLimitPoints = 0;               // points arrêtés par cette borne, rendus invalides (0 attendu)
};

class GpuLightmapTracer final : public LightmapTracer
{
  public:
    // kUnsupported sans `gpuLightmapperSupported(context.device().capabilities())`. Le programme est compilé à la première
    // cuisson (selon la voie, matérielle ou logicielle). Le contexte doit survivre au traceur.
    static core::Result<std::unique_ptr<GpuLightmapTracer>> create(RenderContext &context, const GpuLightmapTracerDesc &desc = {});
    ~GpuLightmapTracer() override;
    GpuLightmapTracer(const GpuLightmapTracer &) = delete;
    GpuLightmapTracer &operator=(const GpuLightmapTracer &) = delete;
    GpuLightmapTracer(GpuLightmapTracer &&) = delete;
    GpuLightmapTracer &operator=(GpuLightmapTracer &&) = delete;

    // Mêmes entrées, mêmes sorties et mêmes erreurs que `CpuLightmapTracer::bake` ; en plus, les erreurs du GPU (création des
    // tampons, compilation, envoi). Synchrone : rend la main quand tout est lu.
    using LightmapTracer::bake;
    core::Result<> bake(const LightmapScene &scene, std::span<const LightmapSurfacePoint> points, const LightmapSettings &settings,
                        const LightmapBakeTargets &targets) override;

    const GpuLightmapTracerStats &stats() const noexcept { return stats_; }
    void resetStats() noexcept { stats_ = {}; }

  private:
    GpuLightmapTracer(RenderContext &context, const GpuLightmapTracerDesc &desc) : context_(context), desc_(desc) {}
    core::Result<std::shared_ptr<ShaderProgram>> program(const RayTracingScene &rays);

    RenderContext &context_;
    GpuLightmapTracerDesc desc_;
    std::shared_ptr<ShaderProgram> program_;
    RayTracingMode programMode_ = RayTracingMode::kDisabled;
    GpuLightmapTracerStats stats_{};
};

// Traceur de la cuisson selon `settings.lightmapper` (M10 bis L14) : `CpuLightmapTracer` sur `tasks` pour kCpu ; pour kGpu et
// kAuto, un `GpuLightmapTracer` si `context` est donné et que le GPU le permet, sinon le CPU avec un message (avertissement pour
// kGpu, information pour kAuto). `used` : le traceur rendu.
struct LightmapTracerChoice
{
    std::unique_ptr<LightmapTracer> tracer;
    Lightmapper used = Lightmapper::kCpu;
    std::string reason; // pourquoi le CPU a remplacé le GPU (vide sinon)
};
LightmapTracerChoice makeLightmapTracer(const LightmapSettings &settings, RenderContext *context, core::TaskSystem *tasks,
                                        const GpuLightmapTracerDesc &desc = {});

} // namespace orosmo::renderer
