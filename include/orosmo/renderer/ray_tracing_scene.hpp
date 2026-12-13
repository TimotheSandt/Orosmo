// EXT-03 (M10 bis L7, A139 Q10) : scène de rayons du renderer, pour les plugins qui tracent des rayons (ombres, occlusion
// ambiante, voxels, effets de l'auteur) sans toucher au cœur ni aux backends (règle 14). Créée par le plugin qui en a besoin :
// sans `RayTracingScene`, rien ne change (règle 2).
//
// Une scène de rayons est faite de maillages (triangles, copiés à l'ajout) et d'instances (un maillage placé dans le monde, avec
// un identifiant et un masque). `commit(encoder)` envoie les changements au GPU ; un shader inclut
// `shaders/include/orosmo/ray_query.glsl`, compilé avec `shaderDefines()`, et lie `appendBindings(...)` dans un groupe :
// `rtTraceClosest` / `rtTraceAny` donnent alors le même résultat, quelle que soit la voie choisie :
//   - matérielle (kHardware) : BLAS par maillage et TLAS du RHI (ray queries, `Capabilities::rayQuery`, Vulkan avec
//     `DeviceDesc::enableRayQuery`) ;
//   - logicielle (kSoftware) : BVH à deux niveaux (ray_tracing_bvh.hpp) dans des storage buffers, parcourue en GLSL (compute ou
//     fragment ; marche partout où il y a compute et storage buffers : OpenGL 4.3, Vulkan sans ray queries) ;
//   - aucune : effet retiré (kDisabled, `supported()` faux, avec un message) ou code de repli du développeur (kCustom).
// Le choix suit `Capabilities` (règle 11), une fois, à la création : `chooseRayTracingMode`.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/ray_tracing_bvh.hpp"
#include "orosmo/rhi/device.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace orosmo::renderer
{

struct MeshData;

// Que faire quand les ray queries matérielles manquent (OpenGL, Metal, carte sans ray tracing, périphérique créé sans
// `enableRayQuery`) : décidé une fois par le développeur (docs/05, EXT-03).
enum class RayTracingFallback : std::uint8_t
{
    kSoftware, // tracé logiciel en compute (même structure, même fonction de tracé) ; défaut
    kDisable,  // l'effet se retire : `supported()` faux, le rendu continue sans lui
    kCustom,   // le développeur a son propre repli : la scène ne construit rien, `mode()` vaut kCustom
};

enum class RayTracingMode : std::uint8_t
{
    kHardware,
    kSoftware,
    kDisabled,
    kCustom,
};

const char *rayTracingModeName(RayTracingMode mode) noexcept;

// Choix de la voie (pur, testé avec des capacités simulées) : matérielle si `allowHardware` et `rayQuery` et
// `accelerationStructure` ; sinon selon `fallback` : kSoftware demande `compute` et au moins 4 emplacements de storage buffers
// (sinon kDisabled), kDisable donne kDisabled, kCustom donne kCustom.
RayTracingMode chooseRayTracingMode(const rhi::Capabilities &caps, RayTracingFallback fallback, bool allowHardware = true) noexcept;

// Liaisons occupées dans le groupe du shader, à partir de ORO_RT_BINDING : 4 réservées (le matériel en lie 4, le logiciel 3).
inline constexpr std::uint32_t kRayTracingBindingCount = 4;

struct RayTracingSceneDesc
{
    RayTracingFallback fallback = RayTracingFallback::kSoftware;
    // Faux : jamais la voie matérielle, même disponible (comparaisons, mesures, contournement d'un pilote : G1095).
    bool allowHardware = true;
    // Instances réservées d'avance par la TLAS matérielle (elle est recréée, plus grande, au besoin : `bindingsRevision` change).
    std::uint32_t instanceCapacity = 64;
    std::string debugName = "raytracing";
};

struct RayTracingMeshId
{
    std::uint32_t value = ~0u;
    bool valid() const noexcept { return value != ~0u; }
    friend bool operator==(RayTracingMeshId, RayTracingMeshId) = default;
};

struct RayTracingInstanceId
{
    std::uint32_t value = ~0u;
    bool valid() const noexcept { return value != ~0u; }
    friend bool operator==(RayTracingInstanceId, RayTracingInstanceId) = default;
};

struct RayTracingInstanceDesc
{
    RayTracingMeshId mesh{};
    glm::mat4 transform{1.0f};    // objet -> monde, affine et inversible
    std::uint32_t instanceId = 0; // libre, 24 bits au plus : rendu par `RtHit::instanceId`
    std::uint8_t mask = 0xFF;     // vue par un rayon si (mask & cullMask) != 0
};

struct RayTracingStats
{
    std::uint32_t meshes = 0;
    std::uint32_t instances = 0;
    std::uint32_t triangles = 0;
    std::uint32_t nodes = 0;            // logiciel : nœuds des deux niveaux
    std::uint64_t gpuBytes = 0;         // tampons de la scène (hors mémoire interne des structures matérielles)
    double lastMeshBuildMs = 0.0;       // CPU : construction des BVH (logiciel) ou préparation des BLAS (matériel) au dernier commit
    double lastInstanceBuildMs = 0.0;   // CPU : TLAS logicielle ou instances matérielles au dernier commit
    std::uint64_t commits = 0;
};

class RayTracingScene
{
  public:
    // Choisit la voie selon `device.capabilities()` et `desc`. Ne crée aucune ressource GPU avant le premier `commit`. kDisabled
    // est journalisé une fois (avertissement). Le périphérique doit survivre à la scène.
    static core::Result<std::unique_ptr<RayTracingScene>> create(rhi::Device &device, const RayTracingSceneDesc &desc = {});
    ~RayTracingScene();
    RayTracingScene(const RayTracingScene &) = delete;
    RayTracingScene &operator=(const RayTracingScene &) = delete;

    RayTracingMode mode() const noexcept { return mode_; }
    // Vrai pour kHardware et kSoftware : `rtTraceClosest` est utilisable.
    bool supported() const noexcept { return mode_ == RayTracingMode::kHardware || mode_ == RayTracingMode::kSoftware; }

    // Maillage (une ou plusieurs géométries : `RtHit::geometry`). Copié ; immuable ensuite. kUnsupported sans `supported()`.
    core::Result<RayTracingMeshId> addMesh(std::span<const RayTracingGeometry> geometries, std::string_view name = {});
    // Positions de `MeshData` (attribut 0, 3 flottants au moins) et ses indices (vides : non indexé).
    core::Result<RayTracingMeshId> addMesh(const MeshData &data);

    // Instances : kInvalidArgument (maillage inconnu, transformation refusée, identifiant > 24 bits), kNotFound (instance retirée).
    core::Result<RayTracingInstanceId> addInstance(const RayTracingInstanceDesc &desc);
    core::Result<> setTransform(RayTracingInstanceId instance, const glm::mat4 &transform);
    core::Result<> setInstance(RayTracingInstanceId instance, const RayTracingInstanceDesc &desc);
    core::Result<> removeInstance(RayTracingInstanceId instance);

    // Envoie les changements, à appeler AVANT les commandes qui tracent dans le même encodeur (hors passe). Matériel : BLAS des
    // nouveaux maillages, puis TLAS (construite, ou mise à jour en place si seules les transformations ont changé). Logiciel :
    // BVH des nouveaux maillages et TLAS construites sur CPU, envoyées par `updateBuffer`. Sans changement : rien.
    core::Result<> commit(rhi::CommandEncoder &encoder);

    // Définitions du shader (OROSMO_RT_HARDWARE ou OROSMO_RT_SOFTWARE) ; vide sans `supported()`.
    std::vector<std::pair<std::string, std::string>> shaderDefines() const;
    // Entrées du groupe de liaison, à partir de `firstBinding` (= ORO_RT_BINDING du shader), dans l'ordre de ray_query.glsl.
    // Valides après un `commit` ; à refaire quand `bindingsRevision()` change (tampon agrandi, TLAS recréée). Rien sans
    // `supported()`.
    void appendBindings(std::vector<rhi::BindGroupEntry> &entries, std::uint32_t firstBinding = 0) const;
    std::uint64_t bindingsRevision() const noexcept { return bindingsRevision_; }

    const RayTracingStats &stats() const noexcept { return stats_; }
    // Logiciel : la BVH envoyée au GPU (tests, outils) ; vide dans les autres voies.
    const RayTracingBvh &softwareBvh() const noexcept { return bvh_; }

  private:
    struct Impl;
    RayTracingScene(rhi::Device &device, const RayTracingSceneDesc &desc, RayTracingMode mode);
    core::Result<> commitHardware(rhi::CommandEncoder &encoder);
    core::Result<> commitSoftware();
    core::Result<> validateInstance(const RayTracingInstanceDesc &desc) const;

    rhi::Device &device_;
    RayTracingSceneDesc desc_;
    RayTracingMode mode_;
    std::unique_ptr<Impl> impl_;
    RayTracingBvh bvh_;
    RayTracingStats stats_{};
    std::uint64_t bindingsRevision_ = 0;
};

} // namespace orosmo::renderer
