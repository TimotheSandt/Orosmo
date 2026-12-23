// Skinning GPU de plusieurs copies d'une même géométrie (G1461). Les sommets au repos et les influences sont communs ; chaque
// personnage a une place (`Output`) dans un tampon de sommets commun, où le compute (shaders/rhi/skin.comp) écrit ses sommets
// déformés, et ses matrices d'os dans une palette commune. Mille personnages font alors un envoi et un dispatch, et leurs dessins
// lisent le même tampon (`Mesh::setVertexSource`, décalage de sommet).
//
// Les places viennent de blocs dont la taille double (1, 1, 2, 4…, au plus 64 Mio) : un tampon déjà lié n'est jamais remplacé, un
// personnage seul ne prend que la sienne. Une place rendue est reprise par le prochain personnage.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/culling.hpp"
#include "orosmo/renderer/gpu_buffer.hpp"
#include "orosmo/renderer/pipeline_cache.hpp"
#include "orosmo/renderer/shader_library.hpp"
#include "orosmo/rhi/device.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace orosmo::renderer
{

// Influences d'un sommet, comme skin.comp et mesh_pbr_crowd.vert les lisent.
struct SkinInfluence
{
    std::uint32_t joints[4];
    float weights[4];
};
static_assert(sizeof(SkinInfluence) == 32);

inline constexpr std::uint32_t kSkinWorkgroupSize = 64; // fils par groupe de skin.comp, un par sommet

class SkinnedGeometry : public std::enable_shared_from_this<SkinnedGeometry>
{
    struct Block;

  public:
    // Place d'un personnage. Détruite, sa place est libre ; elle garde la géométrie et son tampon vivants.
    class Output
    {
      public:
        ~Output();
        Output(const Output &) = delete;
        Output &operator=(const Output &) = delete;

        const std::shared_ptr<GpuBuffer> &vertices() const noexcept;
        std::uint32_t firstVertex() const noexcept;
        // Matrices des os de ce personnage, à écrire avant `dispatch` (envoyées par lui).
        std::span<glm::mat4> palette() const noexcept;
        // G1480 : boîte (repère du maillage) de ses sommets tels qu'un dessin de l'image les lit : ceux du dernier `dispatch` de sa place,
        // et ceux de sa palette si elle a changé depuis (`palettePosed`, à appeler après l'avoir écrite). Non valide : inconnue (poids
        // négatifs ou non finis). Un `dispatch` dont l'encodeur n'est jamais envoyé est à refaire avant de dessiner : la boîte le croit
        // fait.
        void palettePosed() noexcept;
        Aabb bounds() const noexcept;
        const SkinnedGeometry &geometry() const noexcept { return *geometry_; }

      private:
        friend class SkinnedGeometry;
        Output(std::shared_ptr<SkinnedGeometry> geometry, Block &block, std::uint32_t slot)
            : geometry_(std::move(geometry)), block_(&block), slot_(slot)
        {
        }
        std::shared_ptr<SkinnedGeometry> geometry_;
        Block *block_;
        std::uint32_t slot_;
    };

    // `rest` : sommets PBR au repos (usage kStorage), `restVertices` : leurs octets, `influences` : un par sommet, `jointCount` :
    // matrices par personnage. kInvalidArgument si les tailles ne concordent pas.
    static core::Result<std::shared_ptr<SkinnedGeometry>> create(rhi::Device &device, std::shared_ptr<GpuBuffer> rest,
                                                                 std::span<const std::byte> restVertices,
                                                                 std::span<const SkinInfluence> influences, std::uint32_t jointCount,
                                                                 std::string name);
    ~SkinnedGeometry();
    SkinnedGeometry(const SkinnedGeometry &) = delete;
    SkinnedGeometry &operator=(const SkinnedGeometry &) = delete;

    // Place pour un personnage de plus, remplie des sommets au repos (`restVertices`, les octets de `rest`).
    core::Result<std::shared_ptr<Output>> acquire(std::span<const std::byte> restVertices);

    // Envoie les palettes et enregistre le skinning des places données (hors passe de rendu), une fois par suite de places du même
    // bloc. `program` : skin.comp.
    static core::Result<> dispatch(rhi::CommandEncoder &encoder, PipelineCache &pipelines, const ShaderProgram &program,
                                   std::span<const Output *const> outputs);

    std::uint32_t vertexCount() const noexcept { return vertexCount_; }
    std::uint32_t jointCount() const noexcept { return jointCount_; }
    std::uint32_t maxJoint() const noexcept { return maxJoint_; } // plus grand indice d'os lu par un sommet
    std::size_t outputCount() const noexcept;
    std::size_t blockCount() const noexcept { return blocks_.size(); }

  private:
    struct Block
    {
        std::uint32_t rank = 0;
        std::shared_ptr<GpuBuffer> vertices;
        GpuBuffer palettes;
        std::vector<glm::mat4> matrices; // miroir des palettes
        rhi::BindGroupHandle group;
        std::vector<bool> used;
        std::uint32_t free = 0;
        std::vector<char> wanted; // travail de `dispatch` : places demandées ; vide en dehors
        std::vector<Aabb> drawn;  // G1480, par place : boîte des sommets du dernier dispatch, et celle de la palette
        std::vector<Aabb> posed;
    };
    Aabb deformedBounds(std::span<const glm::mat4> palette) const noexcept;
    SkinnedGeometry() = default;
    core::Result<Block *> addBlock();

    rhi::Device *device_ = nullptr;
    std::string name_;
    std::shared_ptr<GpuBuffer> rest_;
    GpuBuffer influences_;
    std::uint32_t vertexCount_ = 0;
    std::uint32_t jointCount_ = 0;
    std::uint32_t maxJoint_ = 0;
    // G1480 : boîte des sommets au repos que chaque os déplace, et bornes de la somme des poids d'un sommet.
    struct JointBox
    {
        std::uint32_t joint = 0;
        Aabb box;
    };
    std::vector<JointBox> jointBoxes_; // vide : boîte inconnue
    float minWeights_ = 1.0f;
    float maxWeights_ = 1.0f;
    Aabb restBounds_ = Aabb::empty();
    std::vector<std::unique_ptr<Block>> blocks_;
};

} // namespace orosmo::renderer
