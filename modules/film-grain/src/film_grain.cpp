#include <film_grain/film_grain.hpp>

#include <orosmo/app/module.hpp>
#include <orosmo/renderer/post_effects.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/texture.hpp>
#include <orosmo/scene/world.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>

namespace app = orosmo::app;
namespace core = orosmo::core;
namespace rd = orosmo::renderer;
namespace rhi = orosmo::rhi;

namespace
{

class FilmGrainFeature final : public rd::PostEffect
{
  public:
    static core::Result<std::unique_ptr<FilmGrainFeature>> create(const app::ModuleContext &module)
    {
        const rd::RenderContext &context = module.app().renderContext();
        auto post = rd::PostContext::create(context);
        if (!post)
            return std::unexpected(post.error());
        std::unique_ptr<FilmGrainFeature> feature(new FilmGrainFeature(std::move(*post)));
        auto program = context.library().loadGraphics(context.shaderDirectory() / "blit.vert", module.shaderPath("film_grain.frag"));
        if (!program)
            return std::unexpected(program.error());
        feature->program_ = std::move(*program);
        auto grain = rd::Texture::fromFile(context.device(), module.resourcePath("grain.png"), rd::FilterMode::kNearest);
        if (!grain)
            return std::unexpected(grain.error());
        feature->grain_ = std::move(*grain);
        return feature;
    }

    static constexpr const char *kName = "film-grain";
    std::string name() const override { return kName; }
    bool needsHdr() const noexcept override { return false; }
    // Le grain est celui de l'image affichée : après le bloom et le tonemapping, même créés plus tard.
    bool staysAfterOthers() const noexcept override { return true; }

    void set(const film_grain::FilmGrain &settings) noexcept
    {
        settings_.intensity = std::isfinite(settings.intensity) ? std::clamp(settings.intensity, 0.0f, 1.0f) : 0.0f;
        settings_.size = std::isfinite(settings.size) ? std::max(settings.size, 1.0f) : 1.0f;
        setEnabled(settings_.intensity > 0.0f);
    }

    core::Result<> prepare(const rd::FrameData &frame) override
    {
        // Règle 9 : le décalage ne dépend que du numéro de l'image, `time.z` (multiplicateurs premiers, sans périodicité visible). Exact
        // jusqu'à 2^24 images, 77 heures à 60 images par seconde ; ensuite, le grain change une image sur deux.
        const auto number = static_cast<std::uint32_t>(std::max(frame.time.z, 0.0f));
        const auto step = [&](std::uint32_t factor, std::uint32_t size)
        { return static_cast<float>((number * factor) % std::max(size, 1u)); };
        offset_ = {step(73u, grain_.width()), step(151u, grain_.height())};
        return {};
    }

  private:
    explicit FilmGrainFeature(std::shared_ptr<rd::PostContext> context) : PostEffect(std::move(context)) {}

    // La passe lit les réglages et le décalage quand elle s'exécute : le graphe est gardé d'une image à l'autre.
    std::optional<std::uint64_t> declareSignature() const override { return 1; }

    core::Result<> declare(rd::RenderGraphBuilder &builder) override
    {
        const rd::RgTexture scene = builder.resources().sceneColor;
        const rhi::BlendState doubled{true,
                                      rhi::BlendFactor::kDstColor,
                                      rhi::BlendFactor::kSrcColor,
                                      rhi::BlendOp::kAdd,
                                      rhi::BlendFactor::kZero,
                                      rhi::BlendFactor::kOne,
                                      rhi::BlendOp::kAdd};
        builder.graph()
            .addPass(name(), rd::PassType::kRaster,
                     [this, scene, doubled](rd::RenderPassContext &ctx) -> core::Result<>
                     {
                         auto pipeline = fullscreenPipeline(*program_, ctx.desc(scene).format, doubled);
                         if (!pipeline)
                             return std::unexpected(pipeline.error());
                         rhi::BindGroupDesc desc;
                         desc.entries.push_back({.binding = 0,
                                                 .type = rhi::BindingType::kSampledTexture,
                                                 .texture = grain_.handle(),
                                                 .sampler = context_->nearestSampler()});
                         desc.debugName = name();
                         auto group = frameGroup(desc);
                         if (!group)
                             return std::unexpected(group.error());
                         const glm::vec4 params(offset_, settings_.intensity, settings_.size);
                         ctx.encoder().setPipeline(*pipeline);
                         ctx.encoder().setBindGroup(1, *group);
                         ctx.encoder().setPushConstants(std::as_bytes(std::span(&params, 1)));
                         ctx.encoder().draw(3);
                         return {};
                     })
            .writeColor(scene, rhi::LoadOp::kLoad);
        return {};
    }

    std::shared_ptr<rd::ShaderProgram> program_;
    rd::Texture grain_;
    film_grain::FilmGrain settings_;
    glm::vec2 offset_{0.0f};
};

} // namespace

namespace film_grain
{

core::Result<> registerModule(app::ModuleContext &module)
{
    app::Application &application = module.app();
    auto type = application.world().registerComponent<FilmGrain>(kComponent);
    if (!type)
        return std::unexpected(type.error());
    auto made = FilmGrainFeature::create(module);
    if (!made)
        return std::unexpected(made.error());
    (*made)->set({});
    auto added = application.scene().addFeature(std::move(*made));
    if (!added)
        return std::unexpected(added.error());
    module.onUpdate(
        [type = *type](app::Application &self, const app::FrameTime &)
        {
            // Cherché à chaque image : le jeu peut l'avoir retiré (`removeFeature`).
            auto *const feature = dynamic_cast<FilmGrainFeature *>(self.scene().findFeature(FilmGrainFeature::kName));
            if (feature == nullptr)
                return;
            FilmGrain settings;
            self.world().view(type).each([&](orosmo::scene::Entity, const FilmGrain &grain) { settings = grain; });
            feature->set(settings);
        });
    return {};
}

} // namespace film_grain
