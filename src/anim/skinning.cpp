#include "orosmo/anim/skinning.hpp"

#include "orosmo/renderer/material.hpp"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

namespace orosmo::anim
{

using core::ErrorCode;
using core::makeError;

namespace
{
core::Vec3 safeNormalize(const core::Vec3 &v)
{
    const float l = glm::length(v);
    return l > 1e-12f ? v / l : v;
}
} // namespace

void jointPalette(const assets::SkinData &skin, std::span<const core::Mat4> world, int meshNode, std::span<core::Mat4> palette)
{
    // Le nœud d'un maillage à peau est le plus souvent à l'origine du modèle : rien à inverser, et un produit de moins par os.
    const bool placed =
        meshNode >= 0 && static_cast<std::size_t>(meshNode) < world.size() && world[static_cast<std::size_t>(meshNode)] != core::Mat4(1.0f);
    const core::Mat4 toMesh = placed ? glm::inverse(world[static_cast<std::size_t>(meshNode)]) : core::Mat4(1.0f);
    for (std::size_t j = 0; j < skin.joints.size() && j < palette.size(); ++j)
    {
        const int node = skin.joints[j];
        const core::Mat4 jointWorld =
            node >= 0 && static_cast<std::size_t>(node) < world.size() ? world[static_cast<std::size_t>(node)] : core::Mat4(1.0f);
        const core::Mat4 inverseBind = j < skin.inverseBindMatrices.size() ? skin.inverseBindMatrices[j] : core::Mat4(1.0f);
        palette[j] = placed ? toMesh * jointWorld * inverseBind : jointWorld * inverseBind;
    }
}

std::vector<core::Mat4> jointPalette(const assets::SkinData &skin, std::span<const core::Mat4> world, int meshNode)
{
    std::vector<core::Mat4> palette(skin.joints.size(), core::Mat4(1.0f));
    jointPalette(skin, world, meshNode, palette);
    return palette;
}

core::Result<std::vector<float>> skinVertices(std::span<const float> rest, std::span<const glm::u16vec4> joints,
                                              std::span<const core::Vec4> weights, std::span<const core::Mat4> palette)
{
    constexpr std::size_t kStride = renderer::kPbrVertexFloats;
    const std::size_t count = joints.size();
    if (rest.size() != count * kStride || weights.size() != count)
    {
        return makeError(ErrorCode::kInvalidArgument, "skinVertices: vertex, joint and weight counts differ");
    }
    std::vector<float> out(rest.begin(), rest.end());
    for (std::size_t v = 0; v < count; ++v)
    {
        core::Mat4 m(0.0f);
        for (int k = 0; k < 4; ++k)
        {
            const std::size_t j = joints[v][k];
            if (j >= palette.size())
            {
                return makeError(ErrorCode::kInvalidArgument, "skinVertices: joint index " + std::to_string(j) + " beyond the palette");
            }
            m += palette[j] * weights[v][k];
        }
        const float *r = rest.data() + v * kStride;
        float *o = out.data() + v * kStride;
        const core::Vec3 p = core::Vec3(m * core::Vec4(r[0], r[1], r[2], 1.0f));
        const core::Vec3 n = safeNormalize(core::Mat3(m) * core::Vec3(r[3], r[4], r[5]));
        const core::Vec3 t = safeNormalize(core::Mat3(m) * core::Vec3(r[8], r[9], r[10]));
        o[0] = p.x;
        o[1] = p.y;
        o[2] = p.z;
        o[3] = n.x;
        o[4] = n.y;
        o[5] = n.z;
        o[8] = t.x;
        o[9] = t.y;
        o[10] = t.z;
    }
    return out;
}

bool SkinnedModel::supportedBy(const rhi::Capabilities &capabilities) noexcept
{
    return capabilities.compute && capabilities.maxStorageBufferBindings >= 4;
}

core::Result<SkinnedModel> SkinnedModel::create(rhi::Device &device, renderer::ShaderLibrary &library, renderer::PipelineCache &pipelines,
                                                const std::filesystem::path &shaderDirectory, const assets::Model &model,
                                                assets::RenderModel &render)
{
    if (!supportedBy(device.capabilities()))
    {
        return makeError(ErrorCode::kUnsupported, "SkinnedModel: compute shaders and 4 storage buffer bindings are required");
    }
    SkinnedModel out;
    out.pipelines_ = &pipelines;
    out.render_ = &render;
    out.parents_ = nodeParents(model);
    out.skins_ = model.skins;

    std::vector<char> seen(render.meshCount(), 0);
    for (const assets::RenderModel::Item &item : render.items())
    {
        const int skin = model.nodes[static_cast<std::size_t>(item.node)].skin;
        if (skin < 0 || seen[item.mesh] != 0)
        {
            continue;
        }
        const assets::RenderModel::MeshSource &src = render.meshSource(item.mesh);
        const assets::MeshPrimitive &prim = model.meshes[src.mesh].primitives[src.primitive];
        if (prim.joints.empty())
        {
            continue;
        }
        seen[item.mesh] = 1;
        const assets::SkinData &skinData = model.skins[static_cast<std::size_t>(skin)];
        Entry e;
        e.mesh = item.mesh;
        e.node = item.node;
        e.skin = skin;
        e.output = render.skinOutput(item.mesh);
        const std::string name = "skin." + model.meshes[src.mesh].name + "." + std::to_string(src.primitive);
        if (e.output == nullptr || e.output->palette().size() != skinData.joints.size())
        {
            return makeError(ErrorCode::kInvalidArgument, "SkinnedModel: " + name +
                                                              " vertex buffer does not match its primitive (the "
                                                              "render model was not created with `skinnable`)");
        }
        if (e.output->geometry().maxJoint() >= skinData.joints.size())
        {
            for (std::size_t v = 0; v < prim.joints.size(); ++v)
            {
                for (int k = 0; k < 4; ++k)
                {
                    if (prim.joints[v][k] >= skinData.joints.size())
                    {
                        return makeError(ErrorCode::kInvalidArgument, "SkinnedModel: " + name + " vertex " + std::to_string(v) +
                                                                          " uses joint " + std::to_string(prim.joints[v][k]) +
                                                                          " beyond its skin");
                    }
                }
            }
        }
        out.entries_.push_back(std::move(e));
    }
    // API-27 : le programme de calcul seulement s'il sert (pas pour un rocher, un arbre). G1460 : le même pour tous les modèles ; un
    // programme par modèle coûtait environ 90 ms par copie d'un personnage.
    if (!out.entries_.empty())
    {
        auto program = library.sharedCompute(shaderDirectory / "skin.comp");
        if (!program)
        {
            return std::unexpected(program.error());
        }
        out.program_ = *program;
    }
    return out;
}

std::size_t SkinnedModel::skinnedVertexCount() const noexcept
{
    std::size_t n = 0;
    for (const Entry &e : entries_)
    {
        n += e.output->geometry().vertexCount();
    }
    return n;
}

core::Result<> SkinnedModel::setPose(const Pose &pose)
{
    if (auto r = worldMatrices(parents_, pose, world_); !r)
    {
        return r;
    }
    for (Entry &e : entries_)
    {
        const std::span<core::Mat4> palette = e.output->palette();
        const Entry &first = entries_.front();
        if (&e != &first && e.skin == first.skin && e.node == first.node) // même peau, même nœud (primitives d'un maillage)
        {
            std::ranges::copy(first.output->palette(), palette.begin());
        }
        else
        {
            jointPalette(skins_[static_cast<std::size_t>(e.skin)], world_, e.node, palette);
        }
        e.output->palettePosed();
    }
    followBounds(false);
    return render_->exchangeNodeMatrices(world_);
}

void SkinnedModel::followBounds(bool dispatched) const noexcept
{
    for (const Entry &e : entries_)
    {
        // Sommets remplacés par l'application (`Mesh::updateVertices`) : boîte inconnue, jusqu'au prochain calcul s'ils sont à la place de
        // ce personnage, pour toujours si le maillage a depuis ses propres sommets.
        renderer::Mesh &mesh = render_->mesh(e.mesh);
        const bool own = mesh.vertexBuffer() == e.output->vertices()->handle() &&
                         mesh.vertexOffset() == static_cast<std::int32_t>(e.output->firstVertex());
        if (own && (dispatched || mesh.vertexBounds().valid()))
        {
            mesh.setDeformedBounds(e.output->bounds());
        }
    }
}

core::Result<> SkinnedModel::dispatch(rhi::CommandEncoder &encoder)
{
    const SkinnedModel *self = this;
    return dispatchAll(encoder, std::span(&self, 1));
}

core::Result<> SkinnedModel::dispatchAll(rhi::CommandEncoder &encoder, std::span<const SkinnedModel *const> models)
{
    // Un seul programme en pratique (celui de la bibliothèque du contexte) : les modèles d'une autre partent dans leur propre envoi.
    std::vector<const renderer::SkinnedGeometry::Output *> outputs;
    std::vector<char> done(models.size(), 0);
    for (std::size_t first = 0; first < models.size(); ++first)
    {
        if (done[first] != 0 || models[first]->entries_.empty())
        {
            continue;
        }
        const SkinnedModel &lead = *models[first];
        outputs.clear();
        for (std::size_t i = first; i < models.size(); ++i)
        {
            const SkinnedModel &model = *models[i];
            if (done[i] != 0 || model.program_ != lead.program_ || model.pipelines_ != lead.pipelines_)
            {
                continue;
            }
            done[i] = 1;
            for (const Entry &e : model.entries_)
            {
                outputs.push_back(e.output.get());
            }
        }
        if (auto r = renderer::SkinnedGeometry::dispatch(encoder, *lead.pipelines_, *lead.program_, outputs); !r)
        {
            return r;
        }
    }
    for (const SkinnedModel *model : models)
    {
        model->followBounds(true);
    }
    return {};
}

} // namespace orosmo::anim
