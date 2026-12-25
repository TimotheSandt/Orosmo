// Dessins regroupés (G1462) : juste avant l'envoi de l'image, les dessins enregistrés qui ne diffèrent que par leur bloc du modèle et
// leur premier sommet (copies d'un modèle, personnages d'un même fichier, maillage dessiné plusieurs fois) se suivent sans rien relier :
// un seul appel à instances s'ils ont les mêmes sommets, sinon un appel chacun.
// Leurs blocs sont déjà à la suite dans l'anneau de l'image : le vertex shader les lit dans la même mémoire, en table
// (OROSMO_DRAW_TABLE), chaque instance donnant le numéro de sa ligne.
#include "orosmo/renderer/scene_renderer.hpp"

#include "orosmo/core/log.hpp"

#include <algorithm>
#include <cstring>
#include <span>

namespace orosmo::renderer
{

namespace
{
// En dessous, rien ne change : ni l'ordre des dessins, ni leurs programmes (la variante à table se compile au premier regroupement).
constexpr std::uint32_t kMergeFrom = 8;
constexpr std::uint32_t kRowBinding = 3;   // liaison de sommets : numéro de ligne, un par instance
constexpr std::uint32_t kRowLocation = 12; // `drawRow` de mesh.vert, mesh_textured.vert, mesh_pbr.vert
constexpr std::size_t kMaxMergeSources = 512;

GraphicsState withRow(GraphicsState state)
{
    state.vertexBuffers.push_back({.binding = kRowBinding, .stride = sizeof(std::uint32_t), .stepRate = rhi::VertexStepRate::kInstance});
    state.vertexAttributes.push_back({.location = kRowLocation, .binding = kRowBinding, .format = rhi::VertexFormat::kUint1, .offset = 0});
    state.debugName += ".merged";
    return state;
}

template <typename T> std::uint64_t append(std::vector<std::byte> &bytes, std::span<const T> values)
{
    const std::uint64_t offset = alignUp(bytes.size(), 16);
    bytes.resize(offset + values.size_bytes(), std::byte{0});
    std::memcpy(bytes.data() + offset, values.data(), values.size_bytes());
    return offset;
}
} // namespace

core::Result<> SceneRenderer::mergeDraws()
{
    plays_.clear();
    mergedDraws_.clear();
    baseVertices_.clear();
    mergedCount_ = 0;
    if (!mergeSupported_ || !mergeDraws_ || draws_.size() < kMergeFrom)
    {
        return {};
    }
    // Suites de dessins opaques : l'ordre n'y change pas l'image (test de profondeur). Un dessin externe, des lignes ou un mélangé
    // séparent deux suites et gardent leur place ; un transmissif est joué par une autre passe.
    for (std::size_t i = 0; i < draws_.size();)
    {
        std::size_t last = i;
        while (last < draws_.size() && (draws_[last].mergeable || draws_[last].transmission))
        {
            ++last;
        }
        if (auto r = mergeRun(i, last); !r)
        {
            return r;
        }
        for (; last < draws_.size() && !draws_[last].mergeable && !draws_[last].transmission; ++last)
        {
            plays_.push_back({.draw = static_cast<std::uint32_t>(last)});
        }
        i = last;
    }
    if (mergedDraws_.empty())
    {
        plays_.clear(); // rien à regrouper : l'ordre d'enregistrement
    }
    return {};
}

core::Result<> SceneRenderer::mergeRun(std::size_t first, std::size_t last)
{
    struct Group
    {
        std::uint32_t lead = 0;
        std::uint32_t count = 0;
        std::uint32_t head = 0; // premier et dernier dessins de la chaîne `next`
        std::uint32_t tail = 0;
        std::int32_t merged = -1; // dans mergedDraws_
    };
    constexpr std::uint32_t kEnd = 0xFFFFFFFFu;
    const auto same = [this](std::uint32_t a, std::uint32_t b)
    {
        const SceneDraw &x = draws_[a];
        const SceneDraw &y = draws_[b];
        return x.pipeline == y.pipeline && x.prepassPipeline == y.prepassPipeline && x.textureGroup == y.textureGroup &&
               x.vertexBuffer == y.vertexBuffer && x.indexBuffer == y.indexBuffer && x.lightmapUvBuffer == y.lightmapUvBuffer &&
               x.vertexOffset == y.vertexOffset && x.count == y.count && x.lights == y.lights && x.pushSize == y.pushSize &&
               std::ranges::equal(std::span(pushBytes_).subspan(x.pushOffset, x.pushSize),
                                  std::span(pushBytes_).subspan(y.pushOffset, y.pushSize));
    };
    const auto hashOf = [this](std::uint32_t d)
    {
        const SceneDraw &draw = draws_[d];
        std::uint64_t h = 0;
        for (const std::uint32_t v : {draw.pipeline.index, draw.textureGroup.index, draw.vertexBuffer.index, draw.indexBuffer.index})
        {
            h = (h ^ v) * 0x9E3779B97F4A7C15ull;
            h ^= h >> 32;
        }
        return h;
    };
    std::vector<Group> groups;
    std::vector<std::uint32_t> next(last - first, kEnd);
    std::vector<std::uint32_t> groupOf(last - first, 0);
    std::unordered_multimap<std::uint64_t, std::uint32_t> byHash;
    for (std::size_t i = first; i < last; ++i)
    {
        const auto d = static_cast<std::uint32_t>(i);
        std::uint32_t found = kEnd;
        if (draws_[i].culled)
        {
            groupOf[i - first] = kEnd; // hors champ (G1483) : ni groupe, ni dessin
            continue;
        }
        if (draws_[i].mergeable)
        {
            // Les primitives d'un modèle se suivent, puis recommencent pour la copie suivante : le groupe est souvent parmi les derniers.
            for (std::size_t k = 0; k < 4 && k < groups.size() && found == kEnd; ++k)
            {
                const auto g = static_cast<std::uint32_t>(groups.size() - 1 - k);
                found = draws_[groups[g].lead].mergeable && same(groups[g].lead, d) ? g : kEnd;
            }
            if (found == kEnd)
            {
                const std::uint64_t hash = hashOf(d);
                const auto [from, to] = byHash.equal_range(hash);
                for (auto it = from; it != to && found == kEnd; ++it)
                {
                    found = same(groups[it->second].lead, d) ? it->second : kEnd;
                }
                if (found == kEnd)
                {
                    byHash.emplace(hash, static_cast<std::uint32_t>(groups.size()));
                }
            }
        }
        groupOf[i - first] = found == kEnd ? static_cast<std::uint32_t>(groups.size()) : found;
        if (found == kEnd)
        {
            groups.push_back({.lead = d, .count = 1, .head = d, .tail = d});
            continue;
        }
        Group &group = groups[found];
        next[group.tail - first] = d;
        group.tail = d;
        ++group.count;
    }
    // Seuls les groupes retenus bougent, à la place de leur premier dessin ; les autres dessins gardent la leur.
    for (std::uint32_t g = 0; g < groups.size(); ++g)
    {
        Group &group = groups[g];
        if (group.count < kMergeFrom)
        {
            continue;
        }
        const SceneDraw &lead = draws_[group.lead];
        auto merged = mergePipelines(lead);
        if (!merged)
        {
            return std::unexpected(merged.error());
        }
        if (merged->pipeline.isNull())
        {
            continue; // vertex shader sans table
        }
        merged->draw = group.lead;
        merged->count = group.count;
        std::vector<std::uint32_t> rows;
        rows.reserve(group.count);
        merged->firstBase = static_cast<std::uint32_t>(baseVertices_.size());
        for (std::uint32_t d = group.head; d != kEnd; d = next[d - first])
        {
            const SceneDraw &draw = draws_[d];
            merged->sameVertices = merged->sameVertices && draw.baseVertex == lead.baseVertex;
            baseVertices_.push_back(draw.baseVertex);
            rows.push_back(draw.modelOffset / static_cast<std::uint32_t>(modelSliceStride_));
        }
        merged->rows = append<std::uint32_t>(ringBytes_, rows);
        mergedCount_ += group.count;
        group.merged = static_cast<std::int32_t>(mergedDraws_.size());
        mergedDraws_.push_back(*merged);
    }
    for (std::size_t i = first; i < last; ++i)
    {
        const std::uint32_t g = groupOf[i - first];
        const auto d = static_cast<std::uint32_t>(i);
        if (g == kEnd)
        {
            continue;
        }
        if (groups[g].merged < 0 || groups[g].lead == d)
        {
            plays_.push_back({.draw = d, .merged = groups[g].merged});
        }
    }
    return {};
}

// Pipelines à table du dessin `lead` ; nuls si son vertex shader ne lit pas la table.
core::Result<SceneRenderer::MergedDraws> SceneRenderer::mergePipelines(const SceneDraw &lead)
{
    MergedDraws merged;
    const auto found = mergeSources_.find({lead.pipeline, lead.prepassPipeline});
    if (found == mergeSources_.end() || found->second.refused)
    {
        return merged;
    }
    MergeSource &source = found->second;
    auto program = library_.variant(source.program, {"OROSMO_DRAW_TABLE", "1"});
    if (!program || std::ranges::none_of((*program)->reflection().bindings, [](const rhi::ReflectedBinding &b)
                                         { return b.set == 2 && b.binding == 0 && b.type == rhi::BindingType::kStorageBuffer; }))
    {
        source.refused = true; // shader d'un jeu : ses dessins restent un par un
        if (!program)
        {
            LOG_WARNING("SceneRenderer: draws of '", source.program->name(), "' are not merged: ", program.error().message);
        }
        return merged;
    }
    // Programme rechargé qui ne se lie plus : le dessin a gardé son dernier pipeline valable, la variante à table n'en a pas. Un par un.
    const auto refuse = [&source](const core::Error &error)
    {
        source.refused = true;
        LOG_WARNING("SceneRenderer: draws of '", source.program->name(), "' are not merged: ", error.message);
        return MergedDraws{};
    };
    auto pipeline = pipelines_.graphics(**program, source.state);
    if (!pipeline)
    {
        return refuse(pipeline.error());
    }
    if (!lead.prepassPipeline.isNull())
    {
        auto prepass = pipelines_.graphics(**program, source.prepassState);
        if (!prepass)
        {
            return refuse(prepass.error());
        }
        merged.prepassPipeline = *prepass;
    }
    merged.pipeline = *pipeline;
    return merged;
}

void SceneRenderer::noteMergeSource(SceneDraw &draw, const std::shared_ptr<ShaderProgram> &program, const GraphicsState &state)
{
    if (mergeSources_.contains({draw.pipeline, draw.prepassPipeline}))
    {
        draw.mergeable = true;
        return;
    }
    if (mergeSources_.size() >= kMaxMergeSources)
    {
        mergeSources_.clear(); // pipelines d'anciennes définitions (rechargement, réglages) : ceux de l'image reviennent à mesure
    }
    MergeSource source{.program = program, .state = withRow(state), .prepassState = {}, .refused = false};
    if (!draw.prepassPipeline.isNull())
    {
        source.prepassState = withRow(depthPrepassState(state, prepassFlag(), aovLayout_.index(Aov::kNormals)));
        source.prepassState.debugName += ".prepass";
    }
    mergeSources_.emplace(PipelinePair{draw.pipeline, draw.prepassPipeline}, std::move(source));
    draw.mergeable = true;
}

void SceneRenderer::playMerged(rhi::CommandEncoder &e, const MergedDraws &merged, bool prepass)
{
    const SceneDraw &draw = draws_[merged.draw];
    e.setPipeline(prepass ? merged.prepassPipeline : merged.pipeline);
    e.setBindGroup(0, frameGroup_);
    if (!draw.textureGroup.isNull())
    {
        e.setBindGroup(1, draw.textureGroup);
    }
    e.setBindGroup(2, modelTableGroup_);
    pushDrawConstants(e, draw, prepass);
    e.setVertexBuffer(0, draw.vertexBuffer, draw.vertexOffset);
    if (!draw.lightmapUvBuffer.isNull())
    {
        e.setVertexBuffer(Mesh::kLightmapUvBinding, draw.lightmapUvBuffer);
    }
    e.setVertexBuffer(kRowBinding, ring_.buffer(), merged.rows);
    e.setIndexBuffer(draw.indexBuffer, rhi::IndexType::kUint32);
    if (merged.sameVertices)
    {
        e.drawIndexed(draw.count, merged.count, 0, draw.baseVertex);
        return;
    }
    // Premiers sommets différents (personnages, formes d'une réserve) : une commande par dessin, sans rien relier entre elles. Pas de
    // commandes indirectes : un GPU Intel (Xe-LPG, Mesa 26.1.6) s'est bloqué deux fois sur treize avec elles, cause non prouvée (G1462).
    for (std::uint32_t i = 0; i < merged.count; ++i)
    {
        e.drawIndexed(draw.count, 1, 0, baseVertices_[merged.firstBase + i], i);
    }
}

} // namespace orosmo::renderer
