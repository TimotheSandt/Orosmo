#include "orosmo/renderer/pipeline_cache.hpp"

#include <orosmo/core/log.hpp>

#include <cstdint>
#include <type_traits>

namespace orosmo::renderer
{

namespace
{
template <typename T> void put(std::string &key, const T &value)
{
    static_assert(std::is_trivially_copyable_v<T>);
    key.append(reinterpret_cast<const char *>(&value), sizeof(T));
}
std::uint64_t handleKey(rhi::PipelineHandle h) noexcept { return (std::uint64_t{h.index} << 32) | h.generation; }
// Les structures du RHI ont des octets de remplissage : on sérialise champ par champ, jamais l'objet entier.
void putBlend(std::string &key, const rhi::BlendState &b)
{
    put(key, b.enabled);
    put(key, b.srcColor);
    put(key, b.dstColor);
    put(key, b.colorOp);
    put(key, b.srcAlpha);
    put(key, b.dstAlpha);
    put(key, b.alphaOp);
}
} // namespace

// Une entrée par (programme, état) : l'identifiant de programme est unique dans le processus (ShaderLibrary), la révision n'est
// pas dans la clé. Aucune recherche n'a donc à parcourir la table.
template <typename Build> core::Result<rhi::PipelineHandle> PipelineCache::lookup(const ShaderProgram &program, Build &&build)
{
    auto it = entries_.find(key_);
    if (it != entries_.end() && (it->second.revision == program.revision() || it->second.failedRevision == program.revision()))
    {
        ++hits_;
        return it->second.pipeline; // à jour, ou dernière version utilisable d'une révision qui ne se lie pas
    }
    ++misses_;
    auto pipeline = build();
    if (!pipeline)
    {
        if (it == entries_.end())
        {
            return std::unexpected(pipeline.error());
        }
        // Rechargement qui ne se lie pas : on garde l'ancien pipeline (ShaderLibrary garde aussi ses anciens étages en cas d'échec).
        it->second.failedRevision = program.revision();
        lastError_ = pipeline.error();
        LOG_ERROR(1, "Pipeline rebuild failed for '", program.name(), "' (revision ", program.revision(),
                  "), keeping the previous one: ", pipeline.error().message);
        return it->second.pipeline;
    }
    const Entry built{*pipeline, program.revision(), 0, program.reflection().pushConstantSize};
    pushSizes_[handleKey(*pipeline)] = built.pushConstantSize;
    if (it != entries_.end())
    {
        pushSizes_.erase(handleKey(it->second.pipeline));
        device_.destroy(it->second.pipeline);
        it->second = built;
    }
    else
    {
        entries_.emplace(key_, built);
    }
    return *pipeline;
}

core::Result<rhi::PipelineHandle> PipelineCache::graphics(const ShaderProgram &program, const GraphicsState &state)
{
    if (program.isCompute())
    {
        return core::makeError(core::ErrorCode::kInvalidArgument, "PipelineCache::graphics: '" + program.name() + "' is a compute program");
    }
    std::string &key = key_;
    key.assign(1, 'g');
    put(key, program.id());
    put(key, state.vertexBuffers.size());
    for (const auto &b : state.vertexBuffers)
    {
        put(key, b.binding);
        put(key, b.stride);
        put(key, b.stepRate);
    }
    put(key, state.vertexAttributes.size());
    for (const auto &a : state.vertexAttributes)
    {
        put(key, a.location);
        put(key, a.binding);
        put(key, a.format);
        put(key, a.offset);
    }
    put(key, state.topology);
    put(key, state.raster.fill);
    put(key, state.raster.cull);
    put(key, state.raster.frontFace);
    put(key, state.depth.test);
    put(key, state.depth.write);
    put(key, state.depth.compare);
    put(key, state.colorTargets.size());
    for (const auto &t : state.colorTargets)
    {
        put(key, t.format);
        putBlend(key, t.blend);
        put(key, t.writeMask);
    }
    put(key, state.depthFormat);

    return lookup(program,
                  [&]() -> core::Result<rhi::PipelineHandle>
                  {
                      rhi::GraphicsPipelineDesc desc;
                      desc.vertex = program.vertex();
                      desc.fragment = program.fragment();
                      desc.vertexBuffers = state.vertexBuffers;
                      desc.vertexAttributes = state.vertexAttributes;
                      desc.topology = state.topology;
                      desc.raster = state.raster;
                      desc.depth = state.depth;
                      desc.colorTargets = state.colorTargets;
                      desc.depthFormat = state.depthFormat;
                      desc.debugName = state.debugName.empty() ? program.name() : state.debugName;
                      return device_.createGraphicsPipeline(desc);
                  });
}

core::Result<rhi::PipelineHandle> PipelineCache::compute(const ShaderProgram &program)
{
    if (!program.isCompute())
    {
        return core::makeError(core::ErrorCode::kInvalidArgument,
                               "PipelineCache::compute: '" + program.name() + "' is not a compute program");
    }
    std::string &key = key_;
    key.assign(1, 'c');
    put(key, program.id());
    return lookup(program,
                  [&]() -> core::Result<rhi::PipelineHandle>
                  {
                      rhi::ComputePipelineDesc desc;
                      desc.compute = program.compute();
                      desc.debugName = program.name();
                      return device_.createComputePipeline(desc);
                  });
}

std::uint32_t PipelineCache::pushConstantSize(rhi::PipelineHandle pipeline) const noexcept
{
    const auto found = pushSizes_.find(handleKey(pipeline));
    return found != pushSizes_.end() ? found->second : 0;
}

void PipelineCache::clear()
{
    for (auto &[key, entry] : entries_)
    {
        device_.destroy(entry.pipeline);
    }
    entries_.clear();
    pushSizes_.clear();
}

} // namespace orosmo::renderer
