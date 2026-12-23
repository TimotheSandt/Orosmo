// M10 L6 (REN-15, seconde moitié) : éclairage global dynamique par sondes, sans matériel de ray tracing (option A de l'auteur,
// 2026-12-09), en plugin du graphe de passes (RenderFeature « gi »).
//
// Grille d'irradiance (probe_volume.hpp) : à chaque image d'une phase de mise à jour, `GiSettings::probesPerFrame` sondes
// (choisies par `ProbeScheduler`, M10 L6b : d'abord près de la caméra, avec un âge maximum ; ou tour à tour) capturent la scène en six vues
// basse résolution (« gi.capture ») : ciel (ambiante, plus l'environnement de l'IBL s'il est enregistré avant ce plugin), puis la géométrie
// opaque de l'image (`FrameResources::geometry`, rejouée avec gi_capture.vert/frag) éclairée en diffus par les lumières directes (ombres
// comprises pour les dessins récepteurs, si les ombres sont enregistrées avant ce plugin), par la grille de l'image précédente (rebonds
// multiples, progressifs) et par son émission (lueur `setGlow`, émission PBR : un objet lumineux éclaire ce qui l'entoure). « gi.project »
// (compute) projette ces vues en harmoniques sphériques et en moments de distance et les mélange dans la grille avec une hystérésis. Coût
// réparti sur plusieurs images : une grille de N sondes est entièrement renouvelée en N / probesPerFrame images.
//
// M10 L6b, mise à jour hybride (`GiSettings::updateMode`, A136 point 5) : en kOnChange (défaut), rien n'est capturé tant que la scène
// captée ne change pas (résumé `SceneSignature` donné par le renderer : dessins, lumières, IBL, ombres ; plus `setVolume`,
// `setSettings`, `invalidate`) ; un changement ouvre une phase qui capture `probesPerFrame` sondes par image jusqu'à ce que chacune
// ait été capturée `convergencePasses` fois, puis chaque sonde de reflet une fois, et le plugin se rendort (coût de capture nul).
// kContinuous : l'ancien comportement, sans fin.
//
// Sondes de reflet : une par image au plus (`reflectionProbesPerFrame` ; kOnChange : aussitôt après un changement de la scène, puis une
// image sur huit tant que seule la grille avance, G1332), capturée de même (« gi.reflection.capture », faces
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
// M10 bis L12 (A139 Q14 à Q16, G966) : plusieurs grilles. Jusqu'à kMaxGiVolumes volumes manuels (`addVolume`, « Light Probe
// Group » d'Unity) et kMaxGiCascades cascades qui suivent la caméra par défilement (`setCascades`, gi_cascade.hpp ; désactivées
// par défaut). Leurs sondes sont mises bout à bout dans le même tampon (liaison 8) et le même atlas de visibilité (liaison 9) :
// aucune liaison de plus. À la lecture, la grille la plus fine l'emporte, à égalité l'ordre d'ajout (les volumes avant les
// cascades), avec un fondu d'une demi-cellule hors de sa boîte vers la suivante. Un seul budget de captures par image
// (`probesPerFrame`) pour toutes les grilles, priorité caméra comprise ; une cascade qui défile ne recapture que les tranches qui
// entrent. Les cascades sont coupées quand les grilles ne sont plus capturées (`dynamicUpdates` faux : données cuites chargées),
// sauf `GiCascadeSettings::keepWithBakedData`. Une seule grille : même image qu'avant (L6, octet pour octet).
//
// Ordre d'enregistrement : après `ShadowFeature` (les captures lisent l'atlas d'ombres de l'image) et `IblFeature` (le ciel des
// captures et le repli lisent l'IBL), avant `SsrFeature`.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/bind_group_cache.hpp"
#include "orosmo/renderer/gi_cascade.hpp"
#include "orosmo/renderer/gpu_buffer.hpp"
#include "orosmo/renderer/mesh.hpp"
#include "orosmo/renderer/pipeline_cache.hpp"
#include "orosmo/renderer/probe_scheduler.hpp"
#include "orosmo/renderer/probe_volume.hpp"
#include "orosmo/renderer/render_context.hpp"
#include "orosmo/renderer/render_feature.hpp"
#include "orosmo/renderer/shader_library.hpp"
#include "orosmo/renderer/state_order.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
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

// M10 bis L12 : une grille dans l'en-tête (GiVolume de shaders/rhi/gi_common.glsl), dans l'ordre de lecture.
struct alignas(16) GpuGiVolume
{
    glm::vec4 origin{0.0f}; // xyz : sonde logique (0, 0, 0), repère des shaders ; w : intensité (0 : grille ignorée)
    glm::vec4 cell{0.0f};   // xyz : cellule ; w : décalage le long de la normale (m)
    glm::vec4 bias{0.0f};   // x : décalage vers l'observateur (m) ; y : demi-cellule (fondu) ; zw : 0
    glm::ivec4 counts{0};   // xyz : sondes par axe ; w : première sonde dans le tampon et l'atlas
    glm::ivec4 scroll{0};   // xyz : décalage torique (cascade) ; 0 pour un volume manuel
};
static_assert(sizeof(GpuGiVolume) == 80, "GiVolume std430 : 5 vec4");
// Revue de la PR #148 : chaque champ à sa place std430 (GiVolume de gi_common.glsl : vec4, vec4, vec4, ivec4, ivec4).
static_assert(offsetof(GpuGiVolume, cell) == 16 && offsetof(GpuGiVolume, bias) == 32 && offsetof(GpuGiVolume, counts) == 48 &&
                  offsetof(GpuGiVolume, scroll) == 64,
              "GiVolume std430 : champs de 16 octets dans l'ordre du GLSL");

// En-tête std430 de la liaison kGiDataBinding (shaders/rhi/gi.glsl, gi_project.comp), suivi de 9 vec4 par sonde, grilles bout à
// bout (M10 bis L12).
struct alignas(16) GpuGiHeader
{
    glm::vec4 volumeInfo{0.0f}; // x : grilles (ordre de lecture) ; y : 0 ; zw : 1 / taille de l'atlas de visibilité
    glm::vec4 reflection{0.0f}; // x : sondes de reflet ; y : dernier niveau ; z : intensité
    std::array<glm::vec4, kMaxReflectionProbes> reflectionPosition{}; // xyz : point de capture ; w : couche
    std::array<glm::vec4, kMaxReflectionProbes> reflectionBoxMin{};   // w : fondu (m)
    std::array<glm::vec4, kMaxReflectionProbes> reflectionBoxMax{};   // w : 1 une fois capturée ou chargée
    std::array<GpuGiVolume, kMaxGiGrids> volumes{};
};
static_assert(sizeof(GpuGiHeader) == 16 * (2 + 3 * kMaxReflectionProbes) + sizeof(GpuGiVolume) * kMaxGiGrids,
              "GiData std430 : vec4 et GiVolume seulement");
static_assert(offsetof(GpuGiHeader, volumes) == 16 * (2 + 3 * kMaxReflectionProbes) && sizeof(GpuGiHeader) % 16 == 0,
              "GiData std430 : grilles après les sondes de reflet, harmoniques alignées sur 16 octets");

struct GiSettings
{
    float intensity = 1.0f;               // multiplie l'irradiance de la grille
    std::uint32_t captureResolution = 16; // côté d'une face de capture d'une sonde de la grille (texels, 4 à 64)
    std::uint32_t probesPerFrame = 8;     // budget : sondes de la grille capturées par image (1 à kMaxGiProbesPerFrame)
    // Part de l'ancienne valeur gardée à chaque capture (0 : aucune mémoire). kOnChange (G1330) : règle seulement le pas du fondu d'un
    // changement, 1 - hysteresis par capture (ProbeScheduler::fadeHysteresis).
    float hysteresis = 0.85f;
    float normalBias = 0.2f;      // décalage du point lu le long de la normale, en part de la plus petite cellule
    float viewBias = 0.3f;        // décalage vers l'observateur, même unité
    float depthSharpness = 50.0f; // netteté du lobe des moments de distance
    float nearPlane = 0.05f;      // plan proche des captures (m)
    bool dynamicUpdates = true;   // faux : plus aucune capture (données chargées ou précalculées, L7)
    // M10 L6b (A136 points 5 et 7). Mise à jour : kOnChange (hybride, défaut) ou kContinuous (L6, sans fin). Même image convergée.
    GiUpdateMode updateMode = GiUpdateMode::kOnChange;
    // kOnChange : captures de chaque sonde après un changement avant de se rendormir (rebonds et hystérésis convergés). 0 : déduit
    // de `hysteresis` pour que l'écart restant tombe sous 1/256 du changement (14 à 0,85 ; 9 à 0,5 ; 8 à 0 et pour une sonde jamais
    // capturée) ; au plus 1000. Donné : la valeur d'avant a disparu à la dernière capture, même s'il y en a moins que le fondu n'en veut.
    std::uint32_t convergencePasses = 0;
    // D'abord les sondes proches de la caméra (et devant elle), avec la garantie `maxProbeAge` ; faux : tour à tour (L6, cuisson).
    bool prioritizeCamera = true;
    // Images au plus entre deux captures d'une sonde pendant une phase (120 : 2 s à 60 images/s) ; relevé à
    // ceil(sondes / probesPerFrame) s'il est plus petit (intenable sinon). Dans [1, kMaxProbeAgeLimit = 65535], sinon refusé.
    std::uint32_t maxProbeAge = 120;
    // G1312 : irradiance de la grille calculée pour un pixel sur quatre avant la scène, puis agrandie en suivant les surfaces (calcul
    // entier aux bords des objets et pour les transparents). Trois à quatre fois moins cher ; la lumière indirecte varie lentement, la
    // différence ne se voit pas. Demande le compute ; la pré-passe de profondeur tourne alors toujours (half_lighting.hpp).
    bool halfResolution = false;
    // Sondes de reflet.
    float reflectionIntensity = 1.0f;
    std::uint32_t reflectionSize = 128;             // côté de la carte octaédrique d'une sonde (niveau 0)
    std::uint32_t reflectionMipLevels = 6;          // niveaux de rugosité (bornés par la chaîne complète)
    std::uint32_t reflectionCaptureResolution = 64; // côté d'une face capturée
    std::uint32_t reflectionSamples = 64;           // échantillons GGX par texel du préfiltrage
    std::uint32_t reflectionProbesPerFrame = 1;     // 0 : aucune capture de reflet ; 1 (au plus) : une sonde par image

    bool operator==(const GiSettings &) const =
        default; // comparaison exacte (M10 L6b : setSettings ne réveille que sur un vrai changement)
};

struct GiStats
{
    std::uint32_t probesCaptured = 0;      // sondes de la grille capturées à la dernière image
    std::uint32_t reflectionsCaptured = 0; // sondes de reflet capturées à la dernière image
    std::uint32_t drawsReplayed = 0;       // dessins que les captures savent rejouer, à la dernière capture
    std::uint32_t drawsRecorded = 0;       // dessins enregistrés par toutes les faces de l'image : seulement ceux que la face voit
    std::uint64_t probeUpdates = 0;        // depuis la création
    std::uint64_t reflectionUpdates = 0;   // M10 L7 : sondes de reflet capturées depuis la création
    std::uint32_t framesPerSweep = 0;      // images pour capturer toute la grille une fois
    // M10 L6b.
    bool updating = false;               // une phase de mise à jour continue à l'image suivante (grille ou sondes de reflet)
    std::uint32_t pendingProbes = 0;     // sondes de la grille qui attendent encore des captures dans la phase
    std::uint32_t largestProbeGap = 0;   // dernière image : plus grand écart (images) entre deux captures d'une sonde prise
    std::uint32_t maxProbeAge = 0;       // âge maximum garanti (maxProbeAge relevé au besoin)
    std::uint32_t convergencePasses = 0; // passages par sonde après un changement (kOnChange)
    std::uint64_t wakeups = 0;           // changements détectés depuis la création (une phase ouverte ou relancée chacun)
    // M10 bis L12.
    std::uint32_t grids = 0;              // grilles lues (volumes manuels et cascades actives)
    std::uint32_t probesScrolled = 0;     // dernière image : sondes de cascade entrées par défilement (à recapturer)
    std::uint64_t scrolledProbeTotal = 0; // depuis la création
};

class GiFeature final : public RenderFeature
{
  public:
    static constexpr const char *kName = "gi";
    static constexpr const char *kHalfPass = "gi.half"; // G1312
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
    bool leavesSceneColor() const noexcept override { return true; }
    bool supports(const rhi::Capabilities &capabilities) const noexcept override
    {
        return capabilities.compute || !settings_.dynamicUpdates;
    }
    bool wantsSceneGeometry() const noexcept override;
    std::vector<Define> shaderDefines() const override;
    core::Result<> prepare(const FrameData &frame) override;
    core::Result<> declarePasses(RenderGraphBuilder &builder) override;
    std::uint32_t halfLightingTiles() const noexcept override; // G1312
    core::Result<> declareHalfLighting(RenderGraphBuilder &builder, const HalfLightingTargets &targets) override;
    std::optional<std::uint64_t> passSignature() const override;
    void frameEnded() noexcept override;
    // M10 L6b : un résumé différent de celui de l'image précédente ouvre (ou relance) une phase de mise à jour.
    void observeScene(const SceneSignature &signature) noexcept override;

    // ── Grilles d'irradiance ───────────────────────────────────────────────────────────────────────────────────────
    // L6 (une grille) : `setVolume` / `setVolumeData` remplacent tous les volumes manuels par celui-ci ; `volume()` et
    // `readVolumeData()` désignent le premier volume manuel ; `clearVolume` les retire tous. Erreurs de IrradianceVolumeLayout::create.
    core::Result<> setVolume(const IrradianceVolumeDesc &desc);
    // Contenu complet (chargé ou précalculé) ; kInvalidArgument s'il est incohérent.
    core::Result<> setVolumeData(const IrradianceVolumeData &data);
    void clearVolume();
    const IrradianceVolumeLayout *volume() const noexcept;
    // Contenu de la grille sur le GPU (lecture synchrone : attend le GPU), à sauvegarder (saveIrradianceVolume). kNotFound sans grille.
    core::Result<IrradianceVolumeData> readVolumeData();

    // M10 bis L12 : volumes manuels, kMaxGiVolumes au plus (kOutOfRange au-delà, ou plus de kMaxIrradianceProbes sondes en tout).
    // Un volume ajouté attend ses captures (les autres grilles gardent leurs données, relues sur le GPU si besoin).
    using VolumeId = std::uint32_t;
    core::Result<VolumeId> addVolume(const IrradianceVolumeDesc &desc);
    core::Result<VolumeId> addVolumeData(const IrradianceVolumeData &data);
    // Contenu complet d'un volume (même boîte et même espacement : envoyé tel quel ; autre grille : le volume est remplacé à sa
    // place). kNotFound, kInvalidArgument.
    core::Result<> setVolumeData(VolumeId id, const IrradianceVolumeData &data);
    // Tous les volumes manuels remplacés d'un coup par ceux-ci (données cuites : un seul rangement, aucune relecture du GPU) ; les
    // mêmes grilles dans le même ordre sont envoyées à leur place. Rend les identifiants dans l'ordre de `volumes`. kOutOfRange au-delà
    // de kMaxGiVolumes, kInvalidArgument pour des données incohérentes.
    core::Result<std::vector<VolumeId>> setVolumesData(std::span<const IrradianceVolumeData> volumes);
    void removeVolume(VolumeId id);
    // Volumes manuels dans l'ordre d'ajout.
    std::vector<VolumeId> volumeIds() const;
    std::size_t volumeCount() const noexcept;
    const IrradianceVolumeLayout *volume(VolumeId id) const noexcept;
    core::Result<IrradianceVolumeData> readVolumeData(VolumeId id);
    // Sondes des volumes manuels (sans les cascades).
    std::uint32_t volumeProbeCount() const noexcept;

    // M10 bis L12 : cascades autour de la caméra (désactivées par défaut, `count` 0). Réglages hors bornes refusés
    // (kInvalidArgument, validateCascades) ; kOutOfRange si les sondes dépassent kMaxIrradianceProbes avec les volumes.
    core::Result<> setCascades(const GiCascadeSettings &settings);
    const GiCascadeSettings &cascades() const noexcept { return cascadeSettings_; }
    // Cascades rangées, lues et capturées maintenant : `count` > 0, compute, et grilles capturées (`dynamicUpdates`) ou
    // `keepWithBakedData`. Inactives, elles ne sont pas rangées (leurs sondes ne comptent pas dans kMaxIrradianceProbes). Plugin
    // éteint (setEnabled(false)) : rangées mais ni lues ni défilées, le recentrage reprend au retour.
    bool cascadesActive() const noexcept;
    // Placement de la cascade k (0 : la plus fine) ; nul sans cascade k.
    const GiCascadeGrid *cascade(std::uint32_t k) const noexcept;
    // Grilles lues dans l'ordre de lecture (premier = prioritaire) : volumes manuels puis cascades actives, triés par plus petite
    // cellule (tri stable). Indices : 0 à volumeCount() − 1 pour les volumes (ordre d'ajout), puis volumeCount() + k pour la
    // cascade k.
    std::vector<std::uint32_t> readOrder() const;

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
    // M10 bis L12 : une grille (volume manuel ou cascade), rangée à partir de `first` dans le tampon et l'atlas.
    struct Grid
    {
        std::uint64_t uid = 0;   // unique, pour suivre ses sondes d'un rangement à l'autre
        VolumeId id = 0;         // volume manuel ; 0 pour une cascade
        std::uint32_t level = 0; // cascade : 0 la plus fine
        bool cascade = false;
        std::optional<IrradianceVolumeLayout> layout; // volume manuel
        GiCascadeGrid grid;                           // cascade
        std::uint32_t first = 0;
        std::uint32_t probeCount() const noexcept { return cascade ? grid.probeCount() : layout->probeCount(); }
        glm::uvec3 counts() const noexcept { return cascade ? glm::uvec3(grid.probesPerAxis()) : layout->counts(); }
        glm::vec3 cellSize() const noexcept { return cascade ? glm::vec3(grid.spacing()) : layout->cellSize(); }
        float minCellSize() const noexcept { return cascade ? grid.spacing() : layout->minCellSize(); }
        float maxVisibilityDistance() const noexcept { return 1.5f * glm::length(cellSize()); }
        glm::dvec3 boxMin() const noexcept { return cascade ? grid.boxMin() : glm::dvec3(layout->desc().boxMin); }
        glm::dvec3 probePosition(std::uint32_t local) const noexcept
        {
            return cascade ? grid.probePosition(local) : glm::dvec3(layout->probePosition(local));
        }
    };
    // Contenu brut d'une grille dans son ordre de rangement : 9 vec4 par sonde (w du premier : état), moments 8 × 8 par sonde.
    struct GridContent
    {
        std::vector<glm::vec4> sh;
        std::vector<glm::vec2> moments;
    };
    // Plage de l'ordonnanceur occupée par une grille capturée.
    struct ScheduledRange
    {
        std::uint64_t uid = 0;
        std::uint32_t start = 0;
        std::uint32_t count = 0;
    };

    struct ReflectionSlot
    {
        ReflectionProbeId id = 0;
        ReflectionProbeDesc desc;
        bool used = false;
        bool ready = false;  // capturée ou chargée au moins une fois
        bool fresh = false;  // M10 L6b : capturée depuis la dernière capture de la grille (kOnChange : rien à refaire)
        bool changed = true; // la scène a changé depuis sa capture (G1332) : à reprendre dès que possible
    };

    GiFeature(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines, std::filesystem::path shaderDirectory,
              const GiSettings &settings);
    core::Result<> createResources();
    core::Result<> createReflectionTexture();
    core::Result<> updateFilterSamples();
    std::optional<std::uint32_t> chooseReflection(bool gridUpdating) noexcept;
    // M10 bis L12 : grilles rangées de nouveau (bout à bout), contenu de chacune : `contents[i]` s'il est donné, sinon celui
    // d'avant (relu sur le GPU s'il y a des captures), sinon vide.
    core::Result<> storeGrids(std::vector<Grid> grids, std::vector<std::optional<GridContent>> contents);
    core::Result<std::vector<std::optional<GridContent>>> readContents(std::span<const Grid> grids);
    // Tampon et atlas des grilles (revue de la PR #148 : créés sans être installés, installés après le dernier envoi).
    struct VolumeResources
    {
        GpuBuffer data;
        rhi::TextureHandle visibility;
        glm::uvec2 size{0};
    };
    core::Result<> resizeVolumeResources(std::uint32_t probeCount);
    core::Result<VolumeResources> createVolumeResources(std::uint32_t probeCount);
    void installVolumeResources(VolumeResources &&resources) noexcept;
    // Grilles retirées ; si le rangement échoue, retirées de la liste seulement (les autres gardent leur place).
    void dropGrids(const std::function<bool(const Grid &)> &drop, const char *what);
    core::Result<> uploadGrid(const Grid &grid, const GridContent &content);
    core::Result<> uploadGrid(GpuBuffer &data, rhi::TextureHandle visibility, const Grid &grid, const GridContent &content);
    static GridContent contentOf(const IrradianceVolumeData &data);
    static GridContent emptyContent(const Grid &grid);
    static Grid manualGrid(std::uint64_t uid, VolumeId id, const IrradianceVolumeLayout &layout);
    core::Result<IrradianceVolumeData> readGrid(const Grid &grid);
    core::Result<> rebuildCascades();
    // Ordonnanceur refait sur les grilles capturées (état gardé par grille ; `freshUid` : grille dont les sondes repartent à zéro).
    void rebuildSchedule(std::uint64_t freshUid = 0);
    core::Result<> scrollCascades(const glm::dvec3 &camera);
    bool capturesGrid(const Grid &grid) const noexcept;
    const Grid *findVolume(VolumeId id) const noexcept;
    core::Result<std::shared_ptr<ShaderProgram>> captureProgram(std::uint32_t variant);
    // Pipeline de capture d'un dessin (nul : dessin que la capture ne sait pas rejouer, ignoré).
    core::Result<rhi::PipelineHandle> capturePipeline(const SceneGeometryDraw &draw);
    core::Result<> recordCapture(RenderPassContext &ctx, std::span<const glm::vec3> probes, std::uint32_t size);
    core::Result<> collectCaptureDraws(const FrameResources &frame);
    core::Result<> recordProjection(RenderPassContext &ctx, RgTexture atlas);
    core::Result<> recordReflectionFilter(RenderPassContext &ctx, RgTexture atlas);
    core::Result<> writeHeader();
    core::Result<rhi::BindGroupHandle> frameGroup(const rhi::BindGroupDesc &desc);
    std::uint32_t batchSize() const noexcept;
    ProbeScheduleSettings scheduleSettings() const noexcept;
    void wake() noexcept;
    float captureHysteresis(std::uint32_t probe, std::uint32_t passes) noexcept;
    bool capturesVolume() const noexcept;
    bool capturesReflection() const noexcept;
    rhi::TextureUsage storageUsage() const noexcept;
    glm::vec3 relative(const glm::vec3 &world) const noexcept;
    glm::vec3 relative(const glm::dvec3 &world) const noexcept;
    void release() noexcept;

    rhi::Device &device_;
    ShaderLibrary &library_;
    PipelineCache &pipelines_;
    std::filesystem::path shaderDirectory_;
    GiSettings settings_;
    bool compute_ = true; // le périphérique a le compute (sinon : données cuites seulement)
    bool enabled_ = true;

    std::vector<Grid> grids_; // M10 bis L12 : volumes manuels (ordre d'ajout) puis cascades (la plus fine d'abord)
    std::uint64_t nextGridUid_ = 1;
    VolumeId nextVolumeId_ = 1;
    GiCascadeSettings cascadeSettings_{};
    std::vector<ScheduledRange> scheduled_;      // grilles dans l'ordonnanceur, dans l'ordre de ses sondes
    std::vector<std::uint32_t> scheduledProbes_; // sonde de l'ordonnanceur → indice de rangement (grilles bout à bout)
    std::vector<std::uint32_t> entered_;         // tampon : sondes entrées par défilement
    GpuBuffer data_;                             // en-tête + harmoniques des sondes
    rhi::TextureHandle visibility_;              // atlas RGBA16F
    glm::uvec2 visibilitySize_{0};
    rhi::TextureHandle reflections_; // tableau 2D RGBA16F, une couche par sonde de reflet, niveaux de rugosité
    std::uint32_t reflectionLevels_ = 1;
    rhi::SamplerHandle linearSampler_;    // visibilité, captures
    rhi::SamplerHandle mipSampler_;       // reflets, captures de reflet (trilinéaire)
    GpuBuffer projectParams_;             // ProjectBlock (gi_project.comp)
    std::vector<GpuBuffer> filterParams_; // FilterBlock par niveau (gi_reflection_filter.comp)
    // Échantillons du préfiltrage, niveaux bout à bout : refaits quand le nombre de niveaux, d'échantillons ou la taille des captures
    // change.
    struct FilterLevel
    {
        std::uint32_t first = 0;
        std::uint32_t count = 0;
        float inverseWeight = 0.0f;
    };
    GpuBuffer filterSamples_;
    std::vector<FilterLevel> filterLevels_;
    std::array<std::uint32_t, 3> filterKey_{}; // niveaux, échantillons, côté d'une face

    std::shared_ptr<ShaderProgram> projectProgram_;
    std::shared_ptr<ShaderProgram> halfProgram_; // gi_half.comp, chargé à la première image à demi-résolution (G1312)
    std::shared_ptr<ShaderProgram> filterProgram_;
    std::array<std::shared_ptr<ShaderProgram>, 2> skyPrograms_; // [avec IBL]
    std::map<std::uint32_t, std::shared_ptr<ShaderProgram>> capturePrograms_;
    // G1481 : dessins de l'image que les captures rejouent, rangés par état (pipeline, matériau, tampons), faits une fois par image.
    struct CaptureState
    {
        rhi::PipelineHandle pipeline;
        rhi::BindGroupHandle material;
        rhi::BufferHandle vertices;
        rhi::BufferHandle indices;
        bool operator==(const CaptureState &) const = default;
        std::size_t hash() const noexcept { return hashHandles({pipeline.index, material.index, vertices.index, indices.index}); }
    };
    struct CaptureDraw
    {
        Aabb bounds;
        std::uint32_t state = 0; // dans captureStates_
        std::uint32_t indexCount = 0;
        std::int32_t baseVertex = 0;
        std::uint32_t modelOffset = 0;
    };
    // Pipeline de capture déjà trouvé pour une sorte de dessin de l'image.
    struct CaptureMemo
    {
        std::shared_ptr<const VertexLayouts> layouts;
        bool albedoMap = false;
        bool pbrMaterial = false;
        bool shadows = false;
        rhi::FrontFace frontFace{};
        rhi::PipelineHandle pipeline;
    };
    bool captureCollected_ = false;
    bool captureTable_ = false; // blocs des modèles lus en table (FrameResources::modelTable)
    StateOrder<CaptureState> captureStates_;
    std::vector<CaptureDraw> captureDraws_;
    std::vector<CaptureDraw> captureUnsorted_;
    std::vector<CaptureMemo> captureMemos_;
    std::array<std::vector<std::uint32_t>, 6> captureFaces_; // par face de la sonde en cours : dessins qu'elle peut voir
    GpuBuffer rowNumbers_;    // 0, 1, 2… : numéro de ligne, lu par instance (l'instance d'un dessin commence à sa ligne)
    bool iblPresent_ = false; // l'IBL a ajouté ses liaisons au groupe 0 avant ce plugin (variantes OROSMO_IBL)
    bool shadowAtlas_ = false;

    std::array<ReflectionSlot, kMaxReflectionProbes> reflectionSlots_{};
    ReflectionProbeId nextReflectionId_ = 1;

    // Image en cours (lu par les passes à l'exécution).
    glm::dvec3 shaderOrigin_{0.0};
    bool headerDirty_ = true;
    ProbeScheduler scheduler_;            // M10 L6b : sondes de la grille capturées à chaque image
    std::optional<SceneSignature> scene_; // résumé de la dernière image observée
    bool sceneChanged_ = true;            // changement détecté, pas encore pris en compte par `prepare`
    std::vector<bool> captured_;          // par sonde (rangement) : déjà capturée ou chargée (sinon première capture sans hystérésis)
    std::vector<std::uint16_t> fades_;    // par sonde (rangement) : captures depuis le dernier changement (G1330, kNoFade : aucun fondu)
    std::vector<std::uint32_t> batchStorage_; // M10 bis L12 : indices de rangement des sondes du lot
    std::vector<std::uint32_t> batch_;        // sondes capturées à cette image (indices de l'ordonnanceur)
    std::vector<glm::vec3> batchPositions_;   // leurs positions (repère des shaders)
    std::uint32_t reflectionCursor_ = 0;
    std::uint32_t reflectionWait_ = 0;            // images depuis la dernière capture de reflet
    std::optional<std::uint32_t> reflectionSlot_; // couche capturée à cette image
    BindGroupCache frameGroups_;
    GiStats stats_;
};

// Définitions des matériaux qui lisent l'éclairage global (comme iblDefines) ; données d'office par `GiFeature::shaderDefines`.
std::vector<Define> giDefines();

} // namespace orosmo::renderer
