// REN-28 : regroupement des instances, sans dépendance graphique. Chaque instance (matrice du modèle, couleur, seuil de tramage du
// LOD) est rangée sous sa clé (maillage, matériau) ; `build` les trie par clé (ordre stable : celui des ajouts dans une clé) et
// produit un tableau contigu au format GPU plus la liste des lots : un lot = une clé = UN draw call instancié.
#pragma once

#include <glm/glm.hpp>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace orosmo::renderer
{

// Disposition d'une instance dans le tampon de sommets (pas d'instance), lue par shaders/rhi/mesh_instanced.vert aux emplacements
// kInstanceFirstLocation à kInstanceFirstLocation + 7 : quatre colonnes du modèle, trois colonnes de la matrice des normales
// (inverse transposée, w de la première = seuil de tramage du LOD, voir lod.hpp), couleur multipliée à celle des sommets.
struct GpuInstance
{
    glm::vec4 model[4];
    glm::vec4 normal[3];
    glm::vec4 color;
};
static_assert(sizeof(GpuInstance) == 128, "GpuInstance : 8 vec4 sans remplissage");
static_assert(offsetof(GpuInstance, model) == 0 && offsetof(GpuInstance, normal) == 64 && offsetof(GpuInstance, color) == 112,
              "GpuInstance : offsets lus par mesh_instanced.vert et écrits par gpu_cull.comp");

// Emplacements des attributs d'instance : après ceux du maillage (8 au plus), jusqu'au minimum garanti de 16 (GL et Vulkan).
inline constexpr std::uint32_t kInstanceFirstLocation = 8;
inline constexpr std::uint32_t kInstanceAttributeCount = 8;

struct InstanceKey
{
    std::uint32_t mesh = 0;
    std::uint32_t material = 0;
    auto operator<=>(const InstanceKey &) const = default;
};

struct InstanceBatch
{
    InstanceKey key;
    std::uint32_t firstInstance = 0; // index dans instances()
    std::uint32_t instanceCount = 0;
};

// M10 bis L10 (G169) : ce qu'une instance donne aux AOV en plus de son GpuInstance : son modèle (monde) de l'image précédente
// (AOV kMotion ; `hasPrevious` faux : immobile, le modèle courant) et son identifiant d'objet (AOV kObjectId ; 0 = aucun objet).
// Comme pour un maillage (`TransformTrack`, transform_history.hpp), c'est à l'appelant de suivre l'objet d'une image à l'autre.
struct InstanceAovData
{
    glm::mat4 previousModel{1.0f};
    std::uint32_t objectId = 0;
    bool hasPrevious = false;
};

// Historique d'une instance sur le GPU (std430, `InstanceHistory` de shaders/rhi/mesh_instanced.vert et gpu_cull.comp) : modèle de
// l'image précédente, relatif à l'origine de l'image précédente comme `prevModel` du bloc d'un maillage ; `info.x` = identifiant
// d'objet. Le vertex shader le lit à l'indice `normal[2].w` de son GpuInstance (un flottant exact jusqu'à 2^24), écrit par
// InstanceRenderer (rang de l'instance) ou par gpu_cull.comp (emplacement de l'objet).
struct GpuInstanceHistory
{
    glm::mat4 previousModel{1.0f};
    std::uint32_t info[4]{};
};
static_assert(sizeof(GpuInstanceHistory) == 80, "GpuInstanceHistory : un mat4 et un uvec4 (std430)");
inline constexpr std::uint32_t kInstanceHistoryGroup = 2;   // groupe du tampon d'historique (liaison 0) des programmes instanciés
inline constexpr std::uint32_t kInstanceHistoryBinding = 0;
// Plus grand rang lisible dans `normal[2].w` (entiers exacts d'un flottant 32 bits).
inline constexpr std::uint32_t kMaxInstanceHistoryIndex = 1u << 24;

// Instance prête pour le GPU : matrice des normales calculée ici (une fois par instance, pas par sommet).
GpuInstance makeGpuInstance(const glm::mat4 &model, const glm::vec4 &color = glm::vec4(1.0f), float dither = 0.0f) noexcept;
// API-24 : l'instance reçoit-elle les ombres (défaut : oui) ? `normal[1].w` vaut 1 quand elle n'en reçoit pas (mesh_instanced.vert,
// recopié tel quel par gpu_cull.comp) ; même pipeline pour toutes les instances.
inline void setReceivesShadows(GpuInstance &instance, bool receives) noexcept { instance.normal[1].w = receives ? 0.0f : 1.0f; }
inline bool receivesShadows(const GpuInstance &instance) noexcept { return instance.normal[1].w == 0.0f; }

class InstanceBatchBuilder
{
  public:
    void clear() noexcept;
    void reserve(std::size_t instances);
    void add(InstanceKey key, const GpuInstance &instance);
    void add(InstanceKey key, const glm::mat4 &model, const glm::vec4 &color = glm::vec4(1.0f), float dither = 0.0f)
    {
        add(key, makeGpuInstance(model, color, dither));
    }
    // M10 bis L10 : avec ses données d'AOV (modèle précédent, identifiant). Les instances ajoutées sans elles ont les valeurs par
    // défaut (immobiles, identifiant 0).
    void add(InstanceKey key, const GpuInstance &instance, const InstanceAovData &aov);
    // Trie par clé et forme les lots. Après `build`, `instances()` est dans l'ordre des lots ; un nouvel `add` invalide le résultat
    // (il faut rappeler `build`).
    void build();

    bool built() const noexcept { return built_; }
    std::size_t size() const noexcept { return keys_.size(); }
    std::span<const GpuInstance> instances() const noexcept { return sorted_; }
    std::span<const InstanceBatch> batches() const noexcept { return batches_; }
    // Données d'AOV dans l'ordre de `instances()` après `build` ; vide si aucune instance n'en a reçu (toutes immobiles, sans
    // identifiant).
    std::span<const InstanceAovData> aovData() const noexcept { return sortedAov_; }

  private:
    std::vector<InstanceKey> keys_;
    std::vector<GpuInstance> pending_;
    std::vector<std::uint32_t> order_;
    std::vector<GpuInstance> sorted_;
    std::vector<InstanceBatch> batches_;
    std::vector<InstanceAovData> pendingAov_; // vide tant qu'aucune instance n'a de données d'AOV ; sinon une par instance
    std::vector<InstanceAovData> sortedAov_;
    bool built_ = false;
};

} // namespace orosmo::renderer
