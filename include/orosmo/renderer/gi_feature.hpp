// M10 L6 (REN-15, seconde moitié) : éclairage global dynamique par sondes, sans matériel de ray tracing (option A de l'auteur,
// 2026-12-09), en plugin du graphe de passes (RenderFeature « gi »).
//
// Grille d'irradiance (probe_volume.hpp) : à chaque image d'une phase de mise à jour, `GiSettings::probesPerFrame` sondes
// (choisies par `ProbeScheduler`, M10 L6b : d'abord près de la caméra, avec un âge maximum ; ou tour à tour) capturent la scène en six vues basse résolution (« gi.capture ») : ciel (ambiante, plus l'environnement de l'IBL s'il est
// enregistré avant ce plugin), puis la géométrie opaque de l'image (`FrameResources::geometry`, rejouée avec gi_capture.vert/frag)
// éclairée en diffus par les lumières directes (ombres comprises pour les dessins récepteurs, si les ombres sont enregistrées avant
// ce plugin), par la grille de l'image précédente (rebonds multiples, progressifs) et par son émission (lueur `setGlow`,
// émission PBR : un objet lumineux éclaire ce qui l'entoure). « gi.project » (compute) projette ces vues en harmoniques
// sphériques et en moments de distance et les mélange dans la grille avec une hystérésis. Coût réparti sur plusieurs images :
// une grille de N sondes est entièrement renouvelée en N / probesPerFrame images.
//
// M10 L6b, mise à jour hybride (`GiSettings::updateMode`, A136 point 5) : en kOnChange (défaut), rien n'est capturé tant que la scène
// captée ne change pas (résumé `SceneSignature` donné par le renderer : dessins, lumières, IBL, ombres ; plus `setVolume`,
// `setSettings`, `invalidate`) ; un changement ouvre une phase qui capture `probesPerFrame` sondes par image jusqu'à ce que chacune
// ait été capturée `convergencePasses` fois, puis chaque sonde de reflet une fois, et le plugin se rendort (coût de capture nul).
// kContinuous : l'ancien comportement, sans fin.
//
// Sondes de reflet : une par image au plus (`reflectionProbesPerFrame`), capturée de même (« gi.reflection.capture », faces
// plus fines, mips) puis préfiltrée par rugosité dans sa couche (« gi.reflection.filter »).
//
// Lecture par les matériaux (règle 4 : tout passe par le RHI ; shaders/rhi/gi.glsl, programmes compilés avec `giDefines()`,
// ajoutées d'office par `shaderDefines()` aux maillages résolus par le renderer) : groupe 0, liaisons 8 (grille et sondes de
// reflet, SSBO), 9 (visibilité) et 10 (reflets). mesh.frag : l'ambiante devient l'irradiance de la grille dans la grille (repli
// sur l'ambiante dehors, fondu sur une demi-cellule) ; un maillage réglé par `Mesh::setSurface` y reçoit aussi le reflet des
// sondes. mesh_pbr.frag : ambiante et diffus de l'IBL remplacés de même ; avec l'IBL, le cube préfiltré est remplacé par les
// sondes de reflet dans leurs boîtes. L'effet SSR enregistré après ce plugin tient compte des sondes de reflet (rayon perdu).
//
// Capacités (règle 11) : compute (projection et préfiltrage) pour capturer ; sans lui (M10 L7, G965), seules des données chargées
// ou cuites sont lues (`GiSettings::dynamicUpdates` faux, sinon `create` rend kUnsupported et `addFeature` refuse). Désactivé
// (`setEnabled(false)`) ou sans grille ni sonde de reflet : aucun changement d'image, aucune capture.
//
// Ordre d'enregistrement : après `ShadowFeature` (les captures lisent l'atlas d'ombres de l'image) et `IblFeature` (le ciel des
// captures et le repli lisent l'IBL), avant `SsrFeature`.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/gpu_buffer.hpp"
#include "orosmo/renderer/pipeline_cache.hpp"
#include "orosmo/renderer/probe_scheduler.hpp"
#include "orosmo/renderer/probe_volume.hpp"
#include "orosmo/renderer/render_context.hpp"
#include "orosmo/renderer/render_feature.hpp"
#include "orosmo/renderer/shader_library.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace orosmo::renderer
{

inline constexpr std::uint32_t kGiDataBinding = 8;
inline constexpr std::uint32_t kGiVisibilityBinding = 9;
inline constexpr std::uint32_t kGiReflectionBinding = 10;
inline constexpr std::uint32_t kMaxGiProbesPerFrame = 64;

// En-tête std430 de la liaison kGiDataBinding (shaders/rhi/gi.glsl, gi_project.comp), suivi de 9 vec4 par sonde de la grille.
struct alignas(16) GpuGiHeader
{
    glm::vec4 volumeOrigin{0.0f}; // xyz : sonde (0, 0, 0), repère des shaders ; w : intensité (0 : pas de grille)
    glm::vec4 volumeCell{0.0f};   // xyz : cellule ; w : décalage le long de la normale (m)
    glm::vec4 volumeBias{0.0f};   // x : décalage vers l'observateur (m) ; y : demi-cellule (fondu) ; zw : 1 / taille de l'atlas
    glm::ivec4 volumeCounts{0};   // xyz : sondes par axe ; w : nombre de sondes
    glm::vec4 reflection{0.0f};   // x : sondes de reflet ; y : dernier niveau ; z : intensité
    std::array<glm::vec4, kMaxReflectionProbes> reflectionPosition{}; // xyz : point de capture ; w : couche
    std::array<glm::vec4, kMaxReflectionProbes> reflectionBoxMin{};   // w : fondu (m)
    std::array<glm::vec4, kMaxReflectionProbes> reflectionBoxMax{};   // w : 1 une fois capturée ou chargée
};
static_assert(sizeof(GpuGiHeader) == 16 * (5 + 3 * kMaxReflectionProbes), "GiData std430 : vec4 seulement");

struct GiSettings
{
    float intensity = 1.0f;               // multiplie l'irradiance de la grille
    std::uint32_t captureResolution = 16; // côté d'une face de capture d'une sonde de la grille (texels, 4 à 64)
    std::uint32_t probesPerFrame = 8;     // budget : sondes de la grille capturées par image (1 à kMaxGiProbesPerFrame)
    float hysteresis = 0.85f;             // part de l'ancienne valeur gardée à chaque capture (0 : aucune mémoire)
    float normalBias = 0.2f;              // décalage du point lu le long de la normale, en part de la plus petite cellule
    float viewBias = 0.3f;                // décalage vers l'observateur, même unité
    float depthSharpness = 50.0f;         // netteté du lobe des moments de distance
    float nearPlane = 0.05f;              // plan proche des captures (m)
    bool dynamicUpdates = true;           // faux : plus aucune capture (données chargées ou précalculées, L7)
    // M10 L6b (A136 points 5 et 7). Mise à jour : kOnChange (hybride, défaut) ou kContinuous (L6, sans fin). Même image convergée.
    GiUpdateMode updateMode = GiUpdateMode::kOnChange;
    // kOnChange : captures de chaque sonde après un changement avant de se rendormir (rebonds et hystérésis convergés). 0 : déduit
    // de `hysteresis` pour que l'écart restant tombe sous 1/256 du changement (72 à 0,85 ; 20 à 0,5 ; 8 à 0) ; au plus 1000.
    std::uint32_t convergencePasses = 0;
    // D'abord les sondes proches de la caméra (et devant elle), avec la garantie `maxProbeAge` ; faux : tour à tour (L6, cuisson).
    bool prioritizeCamera = true;
    // Images au plus entre deux captures d'une sonde pendant une phase (120 : 2 s à 60 images/s) ; relevé à
    // ceil(sondes / probesPerFrame) s'il est plus petit (intenable sinon). Dans [1, kMaxProbeAgeLimit = 65535], sinon refusé.
    std::uint32_t maxProbeAge = 120;
    // Sondes de reflet.
    float reflectionIntensity = 1.0f;
    std::uint32_t reflectionSize = 128;             // côté de la carte octaédrique d'une sonde (niveau 0)
    std::uint32_t reflectionMipLevels = 6;          // niveaux de rugosité (bornés par la chaîne complète)
    std::uint32_t reflectionCaptureResolution = 64; // côté d'une face capturée
    std::uint32_t reflectionSamples = 64;           // échantillons GGX par texel du préfiltrage
    std::uint32_t reflectionProbesPerFrame = 1;     // 0 : aucune capture de reflet ; 1 (au plus) : une sonde par image

    bool operator==(const GiSettings &) const = default; // comparaison exacte (M10 L6b : setSettings ne réveille que sur un vrai changement)
};

struct GiStats
{
    std::uint32_t probesCaptured = 0;      // sondes de la grille capturées à la dernière image
    std::uint32_t reflectionsCaptured = 0; // sondes de reflet capturées à la dernière image
    std::uint32_t drawsReplayed = 0;       // dessins rejoués par face à la dernière image
    std::uint64_t probeUpdates = 0;        // depuis la création
    std::uint64_t reflectionUpdates = 0;   // M10 L7 : sondes de reflet capturées depuis la création
    std::uint32_t framesPerSweep = 0;      // images pour capturer toute la grille une fois
    // M10 L6b.
    bool updating = false;             // une phase de mise à jour continue à l'image suivante (grille ou sondes de reflet)
    std::uint32_t pendingProbes = 0;   // sondes de la grille qui attendent encore des captures dans la phase
    std::uint32_t largestProbeGap = 0; // dernière image : plus grand écart (images) entre deux captures d'une sonde prise
    std::uint32_t maxProbeAge = 0;     // âge maximum garanti (maxProbeAge relevé au besoin)
    std::uint32_t convergencePasses = 0; // passages par sonde après un changement (kOnChange)
    std::uint64_t wakeups = 0;         // changements détectés depuis la création (une phase ouverte ou relancée chacun)
};

class GiFeature final : public RenderFeature
{
  public:
    static constexpr const char *kName = "gi";
    using ReflectionProbeId = std::uint32_t;

    // kUnsupported sans compute si `dynamicUpdates` est vrai (sans compute : données cuites seulement, M10 L7) ;
    // kInvalidArgument pour des réglages hors bornes.
    static core::Result<std::unique_ptr<GiFeature>> create(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                                           std::filesystem::path shaderDirectory, const GiSettings &settings = {});
    static core::Result<std::unique_ptr<GiFeature>> create(const RenderContext &context, const GiSettings &settings = {})
    {
        return create(context.device(), context.library(), context.pipelines(), context.shaderDirectory(), settings);
    }
    ~GiFeature() override;
    GiFeature(const GiFeature &) = delete;
    GiFeature &operator=(const GiFeature &) = delete;

    std::string name() const override { return kName; }
    bool supports(const rhi::Capabilities &capabilities) const noexcept override
    {
        return capabilities.compute || !settings_.dynamicUpdates;
    }
    bool wantsSceneGeometry() const noexcept override;
    std::vector<Define> shaderDefines() const override;
    core::Result<> prepare(const FrameData &frame) override;
    core::Result<> declarePasses(RenderGraphBuilder &builder) override;
    std::optional<std::uint64_t> passSignature() const override;
    void frameEnded() noexcept override;
    // M10 L6b : un résumé différent de celui de l'image précédente ouvre (ou relance) une phase de mise à jour.
    void observeScene(const SceneSignature &signature) noexcept override;

    // ── Grille d'irradiance (une à la fois) ────────────────────────────────────────────────────────────────────────
    // Nouvelle grille vide (sondes capturées ensuite) ; erreurs de IrradianceVolumeLayout::create.
    core::Result<> setVolume(const IrradianceVolumeDesc &desc);
    // Contenu complet (chargé ou précalculé) ; kInvalidArgument s'il est incohérent.
    core::Result<> setVolumeData(const IrradianceVolumeData &data);
    void clearVolume();
    const IrradianceVolumeLayout *volume() const noexcept { return volume_ ? &*volume_ : nullptr; }
    // Contenu de la grille sur le GPU (lecture synchrone : attend le GPU), à sauvegarder (saveIrradianceVolume). kNotFound sans grille.
    core::Result<IrradianceVolumeData> readVolumeData();

    // ── Sondes de reflet (kMaxReflectionProbes au plus) ────────────────────────────────────────────────────────────
    core::Result<ReflectionProbeId> addReflectionProbe(const ReflectionProbeDesc &desc);
    // Contenu chargé ou précalculé : `size` et `mipLevels` doivent être ceux du plugin (kInvalidArgument), kNotFound.
    core::Result<> setReflectionProbeData(ReflectionProbeId id, const ReflectionProbeData &data);
    core::Result<ReflectionProbeData> readReflectionProbe(ReflectionProbeId id);
    void removeReflectionProbe(ReflectionProbeId id);
    std::size_t reflectionProbeCount() const noexcept;
    // M10 L7 : identifiants des sondes de reflet posées, dans l'ordre de leurs couches.
    std::vector<ReflectionProbeId> reflectionProbeIds() const;

    // ── Réglages ───────────────────────────────────────────────────────────────────────────────────────────────────
    const GiSettings &settings() const noexcept { return settings_; }
    // Réglages hors bornes refusés (kInvalidArgument) ; une autre taille de reflet recrée les reflets (à recapturer). Sans compute,
    // `dynamicUpdates` vrai est refusé (kUnsupported).
    core::Result<> setSettings(const GiSettings &settings);
    void setEnabled(bool enabled) noexcept;
    bool enabled() const noexcept { return enabled_; }
    // Faux : périphérique sans compute, aucune capture possible (données cuites seulement, M10 L7).
    bool canCapture() const noexcept { return compute_; }
    // Recapture tout (grille depuis la première sonde, reflets), sans effacer ce qui est déjà capturé. M10 L6b : ouvre une phase
    // de mise à jour (kOnChange), comme un changement détecté ; à appeler après un changement que le résumé ne voit pas (G995).
    void invalidate() noexcept;
    // M10 L6b : ordonnanceur des captures (âges, passages ; tests).
    const ProbeScheduler &scheduler() const noexcept { return scheduler_; }
    const GiStats &stats() const noexcept { return stats_; }
    // En-tête envoyé (positions relatives à l'origine des shaders du dernier `prepare`).
    GpuGiHeader gpuHeader() const noexcept;

    rhi::BufferHandle dataBuffer() const noexcept { return data_.handle(); }
    rhi::TextureHandle visibilityTexture() const noexcept { return visibility_; }
    rhi::TextureHandle reflectionTexture() const noexcept { return reflections_; }
    std::uint32_t reflectionMipLevels() const noexcept { return reflectionLevels_; }

  private:
    struct ReflectionSlot
    {
        ReflectionProbeId id = 0;
        ReflectionProbeDesc desc;
        bool used = false;
        bool ready = false; // capturée ou chargée au moins une fois
        bool fresh = false; // M10 L6b : capturée depuis la dernière capture de la grille (kOnChange : rien à refaire)
    };

    GiFeature(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines, std::filesystem::path shaderDirectory,
              const GiSettings &settings);
    core::Result<> createResources();
    core::Result<> createReflectionTexture();
    core::Result<> resizeVolumeResources(const IrradianceVolumeLayout &layout);
    core::Result<> uploadVolume(const IrradianceVolumeData &data);
    core::Result<std::shared_ptr<ShaderProgram>> captureProgram(std::uint32_t variant);
    // Pipeline de capture d'un dessin (nul : dessin que la capture ne sait pas rejouer, ignoré).
    core::Result<rhi::PipelineHandle> capturePipeline(const SceneGeometryDraw &draw);
    core::Result<> recordCapture(RenderPassContext &ctx, std::span<const glm::vec3> probes, std::uint32_t size);
    core::Result<> recordProjection(RenderPassContext &ctx, RgTexture atlas);
    core::Result<> recordReflectionFilter(RenderPassContext &ctx, RgTexture atlas);
    core::Result<> writeHeader();
    core::Result<rhi::BindGroupHandle> frameGroup(const rhi::BindGroupDesc &desc);
    std::uint32_t batchSize() const noexcept;
    ProbeScheduleSettings scheduleSettings() const noexcept;
    void wake() noexcept;
    bool capturesVolume() const noexcept;
    bool capturesReflection() const noexcept;
    rhi::TextureUsage storageUsage() const noexcept;
    glm::vec3 relative(const glm::vec3 &world) const noexcept;
    void release() noexcept;

    rhi::Device &device_;
    ShaderLibrary &library_;
    PipelineCache &pipelines_;
    std::filesystem::path shaderDirectory_;
    GiSettings settings_;
    bool compute_ = true; // le périphérique a le compute (sinon : données cuites seulement)
    bool enabled_ = true;

    std::optional<IrradianceVolumeLayout> volume_;
    GpuBuffer data_;                // en-tête + harmoniques des sondes
    rhi::TextureHandle visibility_; // atlas RGBA16F
    glm::uvec2 visibilitySize_{0};
    rhi::TextureHandle reflections_; // tableau 2D RGBA16F, une couche par sonde de reflet, niveaux de rugosité
    std::uint32_t reflectionLevels_ = 1;
    rhi::SamplerHandle linearSampler_;    // visibilité, captures
    rhi::SamplerHandle mipSampler_;       // reflets, captures de reflet (trilinéaire)
    GpuBuffer projectParams_;             // ProjectBlock (gi_project.comp)
    std::vector<GpuBuffer> filterParams_; // FilterBlock par niveau (gi_reflection_filter.comp)

    std::shared_ptr<ShaderProgram> projectProgram_;
    std::shared_ptr<ShaderProgram> filterProgram_;
    std::array<std::shared_ptr<ShaderProgram>, 2> skyPrograms_; // [avec IBL]
    std::map<std::uint32_t, std::shared_ptr<ShaderProgram>> capturePrograms_;
    bool iblPresent_ = false; // l'IBL a ajouté ses liaisons au groupe 0 avant ce plugin (variantes OROSMO_IBL)
    bool shadowAtlas_ = false;

    std::array<ReflectionSlot, kMaxReflectionProbes> reflectionSlots_{};
    ReflectionProbeId nextReflectionId_ = 1;

    // Image en cours (lu par les passes à l'exécution).
    glm::dvec3 shaderOrigin_{0.0};
    bool headerDirty_ = true;
    ProbeScheduler scheduler_;              // M10 L6b : sondes de la grille capturées à chaque image
    std::optional<SceneSignature> scene_;   // résumé de la dernière image observée
    bool sceneChanged_ = true;              // changement détecté, pas encore pris en compte par `prepare`
    std::vector<bool> captured_;            // par sonde : déjà capturée ou chargée (sinon sa première capture est sans hystérésis)
    std::vector<std::uint32_t> batch_;      // sondes capturées à cette image
    std::vector<glm::vec3> batchPositions_; // leurs positions (repère des shaders)
    std::uint32_t reflectionCursor_ = 0;
    std::optional<std::uint32_t> reflectionSlot_; // couche capturée à cette image
    std::vector<rhi::BindGroupHandle> frameGroups_;
    GiStats stats_;
};

// Définitions des matériaux qui lisent l'éclairage global (comme iblDefines) ; données d'office par `GiFeature::shaderDefines`.
std::vector<Define> giDefines();

} // namespace orosmo::renderer
