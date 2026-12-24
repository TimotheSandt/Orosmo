#include <block_field/block_field.hpp>

#include <orosmo/app/module.hpp>
#include <orosmo/renderer/aov.hpp>
#include <orosmo/renderer/bind_group_cache.hpp>
#include <orosmo/renderer/culling.hpp>
#include <orosmo/renderer/gpu_buffer.hpp>
#include <orosmo/renderer/pipeline_cache.hpp>
#include <orosmo/renderer/render_context.hpp>
#include <orosmo/renderer/render_feature.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shader_library.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/scene/world.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace app = orosmo::app;
namespace core = orosmo::core;
namespace rd = orosmo::renderer;
namespace rhi = orosmo::rhi;

namespace
{

constexpr std::uint32_t kMaxSide = 1024; // a million columns: 32 MiB, 16384 groups of the culling (65535 at most in one dispatch)
constexpr std::uint64_t kColumnBytes = 16;

// The push constants of the shaders, same layout.
struct ColumnsPush
{
    std::uint32_t side;
    std::uint32_t seed;
    float height;
};
struct CullPush
{
    std::array<glm::vec4, 6> planes;
    glm::vec4 origin;
    std::uint32_t count;
};

template <typename T> std::span<const std::byte> bytesOf(const T &value) { return std::as_bytes(std::span(&value, 1)); }

class BlockFieldFeature final : public rd::RenderFeature
{
  public:
    // Everything the addon needs is asked first: without it, the module is left out and the game runs without the field.
    static bool supportedBy(const rhi::Capabilities &capabilities) noexcept
    {
        return capabilities.compute && capabilities.indirectDraw && capabilities.maxStorageBufferBindings >= 3;
    }

    static core::Result<std::unique_ptr<BlockFieldFeature>> create(const app::ModuleContext &module)
    {
        const rd::RenderContext &context = module.app().renderContext();
        if (!supportedBy(context.device().capabilities()))
            return core::makeError(core::ErrorCode::kUnsupported, "needs compute shaders and indirect draws");
        std::unique_ptr<BlockFieldFeature> feature(new BlockFieldFeature(module.app(), module.shaderPath("columns.vert")));
        auto columns = context.library().loadCompute(module.shaderPath("columns.comp"));
        if (!columns)
            return std::unexpected(columns.error());
        auto cull = context.library().loadCompute(module.shaderPath("cull.comp"));
        if (!cull)
            return std::unexpected(cull.error());
        feature->columnsProgram_ = std::move(*columns);
        feature->cullProgram_ = std::move(*cull);
        return feature;
    }

    static constexpr const char *kName = "block-field";
    std::string name() const override { return kName; }
    // Looked for at each frame: the game may have removed the feature (SceneRenderer::removeFeature).
    static BlockFieldFeature *of(app::Application &application)
    {
        return dynamic_cast<BlockFieldFeature *>(application.scene().findFeature(kName));
    }
    bool supports(const rhi::Capabilities &capabilities) const noexcept override { return supportedBy(capabilities); }

    // The field to show from now on. Cheap: called at each frame, it only notes what changed.
    void set(block_field::Field field) noexcept
    {
        field.side = std::min(field.side, kMaxSide);
        field.height = std::isfinite(field.height) ? std::clamp(field.height, 0.0f, 1000.0f) : 0.0f;
        dirty_ = dirty_ || !(field == field_);
        field_ = field;
    }

    // In the pass of the scene (ModuleContext::onRender): records the draw. What it reads is written before, by the pass of declarePasses.
    core::Result<> draw(app::RenderFrame &frame)
    {
        drawn_ = false;
        if (field_.side == 0)
            return {};
        if (auto made = keepBuffers(); !made)
            return made;
        auto info = frame.scene.sceneDrawInfo();
        if (!info)
            return std::unexpected(info.error());

        const rd::Frustum frustum = rd::CullView::fromMatrices(frame.camera.viewMatrix(), frame.camera.projectionMatrix(), 1.0f).frustum;
        const auto planes = frustum.planes();
        std::ranges::copy(planes, cullPush_.planes.begin());
        cullPush_.origin = glm::vec4(info->cameraOrigin, static_cast<float>(planes.size()));
        cullPush_.count = columnCount();

        // The shadows of the scene, received like any mesh does: a definition of the shader, and the group that it reads.
        const rd::ShadowFeature *shadows = app_->shadows();
        const rhi::BindGroupHandle shadowGroup = shadows != nullptr ? shadows->receiverGroup() : rhi::BindGroupHandle{};
        std::vector<rd::Define> defines = info->defines;
        if (!shadowGroup.isNull())
            defines.emplace_back("OROSMO_SHADOWS", "1");
        auto pipeline = drawPipeline(*info, std::move(defines));
        if (!pipeline)
            return std::unexpected(pipeline.error());
        const std::vector<std::byte> push(context_->pipelines().pushConstantSize(*pipeline)); // zeros: neither wireframe nor pre-pass
        drawn_ = true;
        return frame.scene.drawCustom(
            [pipeline = *pipeline, push, shadowGroup, visible = visible_.handle(),
             command = command_.handle()](rhi::CommandEncoder &encoder, rhi::BindGroupHandle frameGroup) -> core::Result<>
            {
                encoder.setPipeline(pipeline);
                encoder.setBindGroup(0, frameGroup);
                if (!shadowGroup.isNull())
                    encoder.setBindGroup(1, shadowGroup);
                if (!push.empty())
                    encoder.setPushConstants(push);
                encoder.setVertexBuffer(0, visible);
                encoder.drawIndirect(command, 0, 1);
                return {};
            });
    }

    // Same value: the graph of the previous frame is kept, declarePasses is not called again.
    std::optional<std::uint64_t> passSignature() const override
    {
        if (!drawn_)
            return 0;
        return rd::mixPassSignature(rd::mixPassSignature(rd::mixPassSignature(1, columns_.handle()), visible_.handle()), command_.handle());
    }

    core::Result<> declarePasses(rd::RenderGraphBuilder &builder) override
    {
        if (!drawn_)
            return {};
        rd::RenderGraph &graph = builder.graph();
        const auto import = [&graph](const char *name, const rd::GpuBuffer &buffer)
        { return graph.importBuffer(name, buffer.handle(), {.size = buffer.size(), .usage = buffer.desc().usage}); };
        const rd::RgBuffer columns = import("block-field.columns", columns_);
        const rd::RgBuffer visible = import("block-field.visible", visible_);
        const rd::RgBuffer command = import("block-field.command", command_);
        graph.addPass("block-field.cull", rd::PassType::kGeneric, [this](rd::RenderPassContext &ctx) { return compute(ctx); })
            .write(columns)
            .write(visible)
            .write(command);
        // The scene reads them: the pass goes before it.
        builder.addSceneInput(visible);
        builder.addSceneInput(command);
        return {};
    }

    void frameEnded() noexcept override { groups_.frameEnded(); }

  private:
    BlockFieldFeature(app::Application &application, std::filesystem::path vertexShader)
        : app_(&application), context_(&application.renderContext()), vertexShader_(std::move(vertexShader))
    {
    }

    std::uint32_t columnCount() const noexcept { return field_.side * field_.side; }

    // The buffers live as long as the field keeps its size; nothing is sent from the processor afterwards.
    core::Result<> keepBuffers()
    {
        const std::uint64_t size = columnCount() * kColumnBytes;
        if (columns_.valid() && columns_.size() == size)
            return {};
        rhi::Device &device = context_->device();
        auto columns =
            rd::GpuBuffer::create(device, {.size = size, .usage = rhi::BufferUsage::kStorage, .debugName = "block-field.columns"});
        if (!columns)
            return std::unexpected(columns.error());
        auto visible = rd::GpuBuffer::create(
            device, {.size = size, .usage = rhi::BufferUsage::kStorage | rhi::BufferUsage::kVertex, .debugName = "block-field.visible"});
        if (!visible)
            return std::unexpected(visible.error());
        const rhi::DrawIndirectCommand none{.vertexCount = 36, .instanceCount = 0, .firstVertex = 0, .firstInstance = 0};
        auto start = rd::GpuBuffer::create(
            device, {.size = sizeof none, .usage = rhi::BufferUsage::kCopySrc, .debugName = "block-field.command.start"}, bytesOf(none));
        if (!start)
            return std::unexpected(start.error());
        auto command =
            rd::GpuBuffer::create(device, {.size = sizeof none,
                                           .usage = rhi::BufferUsage::kStorage | rhi::BufferUsage::kIndirect | rhi::BufferUsage::kCopyDst,
                                           .debugName = "block-field.command"});
        if (!command)
            return std::unexpected(command.error());
        columns_ = std::move(*columns);
        visible_ = std::move(*visible);
        start_ = std::move(*start);
        command_ = std::move(*command);
        dirty_ = true;
        return {};
    }

    // The columns are drawn by the fragment shader of the engine's meshes, compiled for what the scene needs in this frame.
    core::Result<rhi::PipelineHandle> drawPipeline(const rd::SceneDrawInfo &info, std::vector<rd::Define> defines)
    {
        if (drawProgram_ == nullptr || drawDefines_ != defines)
        {
            auto program = context_->library().loadGraphics(vertexShader_, context_->shaderDirectory() / "mesh.frag", defines);
            if (!program)
                return std::unexpected(program.error());
            drawProgram_ = std::move(*program);
            drawDefines_ = std::move(defines);
        }
        rd::GraphicsState state;
        state.vertexBuffers = {{.binding = 0, .stride = kColumnBytes, .stepRate = rhi::VertexStepRate::kInstance}};
        state.vertexAttributes = {{.location = 0, .binding = 0, .format = rhi::VertexFormat::kFloat4, .offset = 0}};
        state.depth = {.test = true, .write = true, .compare = rhi::CompareOp::kGreater}; // reversed depth: 1 near, 0 far
        state.depthFormat = info.depthFormat;
        rd::aovColorTargets(state.colorTargets, rd::AovLayout(info.aovs), info.colorFormats.front(), info.aovs,
                            drawProgram_->reflection().colorOutputs);
        state.debugName = "block-field";
        return context_->pipelines().graphics(*drawProgram_, state);
    }

    // Before the pass of the scene.
    core::Result<> compute(rd::RenderPassContext &ctx)
    {
        rhi::CommandEncoder &encoder = ctx.encoder();
        const auto storage = [](std::uint32_t binding, const rd::GpuBuffer &buffer)
        { return rhi::BindGroupEntry{.binding = binding, .type = rhi::BindingType::kStorageBuffer, .buffer = buffer.handle()}; };
        const auto run = [&](const rd::ShaderProgram &program, const rhi::BindGroupDesc &desc, std::span<const std::byte> push,
                             std::uint32_t x, std::uint32_t y) -> core::Result<>
        {
            auto pipeline = context_->pipelines().compute(program);
            if (!pipeline)
                return std::unexpected(pipeline.error());
            auto group = groups_.get(ctx.device(), desc);
            if (!group)
                return std::unexpected(group.error());
            encoder.bindComputePipeline(*pipeline);
            encoder.setBindGroup(0, *group);
            encoder.setPushConstants(push);
            encoder.dispatch(x, y, 1);
            return {};
        };

        if (dirty_)
        {
            const ColumnsPush push{.side = field_.side, .seed = field_.seed, .height = field_.height};
            const std::uint32_t tiles = (field_.side + 7) / 8;
            if (auto made = run(*columnsProgram_, {.entries = {storage(0, columns_)}, .debugName = "block-field.columns"}, bytesOf(push),
                                tiles, tiles);
                !made)
                return made;
            dirty_ = false;
        }
        encoder.copyBuffer(start_.handle(), command_.handle(), {.size = start_.size()}); // no instance yet
        return run(*cullProgram_,
                   {.entries = {storage(0, columns_), storage(1, visible_), storage(2, command_)}, .debugName = "block-field.cull"},
                   bytesOf(cullPush_), (columnCount() + 63) / 64, 1);
    }

    app::Application *app_;
    const rd::RenderContext *context_;
    std::filesystem::path vertexShader_;
    std::shared_ptr<rd::ShaderProgram> columnsProgram_;
    std::shared_ptr<rd::ShaderProgram> cullProgram_;
    std::shared_ptr<rd::ShaderProgram> drawProgram_;
    std::vector<rd::Define> drawDefines_;
    rd::GpuBuffer columns_; // written once
    rd::GpuBuffer visible_; // those the camera sees, written at each frame
    rd::GpuBuffer start_;   // the draw command without any instance
    rd::GpuBuffer command_; // the draw command, counted by the GPU
    rd::BindGroupCache groups_;
    block_field::Field field_{.side = 0};
    CullPush cullPush_{};
    bool dirty_ = true;
    bool drawn_ = false;
};

} // namespace

namespace block_field
{

core::Result<> registerModule(app::ModuleContext &module)
{
    app::Application &application = module.app();
    auto made = BlockFieldFeature::create(module);
    if (!made)
        return std::unexpected(made.error());
    auto type = application.world().registerComponent<Field>(kComponent);
    if (!type)
        return std::unexpected(type.error());
    auto added = application.scene().addFeature(std::move(*made));
    if (!added)
        return std::unexpected(added.error());
    module.onUpdate(
        [type = *type](app::Application &self, const app::FrameTime &)
        {
            Field field;
            self.world().view(type).each([&](orosmo::scene::Entity, const Field &chosen) { field = chosen; });
            if (auto *feature = BlockFieldFeature::of(self))
                feature->set(field);
        });
    module.onRender(
        [](app::Application &self, app::RenderFrame &frame)
        {
            auto *feature = BlockFieldFeature::of(self);
            return feature != nullptr ? feature->draw(frame) : core::Result<>();
        });
    return {};
}

} // namespace block_field
