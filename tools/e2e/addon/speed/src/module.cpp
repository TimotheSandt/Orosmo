// make addon-cost (MOD-10): the same effect from the engine or from this addon, chosen by the variable ADDON_COST.
//   engine: orosmo::renderer::BloomFeature, compiled in the engine;
//   addon:  orosmo::bloom_copy::BloomFeature, its copy compiled here (include/bloom_copy.hpp and src/bloom.cpp, written by
//           tools/addon_cost.py), with its own shaders and the callback at each frame that an addon has;
//   both:   the two in the same run, in turns of 16 frames (the names of their passes differ);
//   none:   neither.
#include <bloom_copy.hpp>

#include <orosmo/app/module.hpp>
#include <orosmo/renderer/post_effects.hpp>
#include <orosmo/renderer/render_context.hpp>
#include <orosmo/renderer/shader_library.hpp>

#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace app = orosmo::app;
namespace core = orosmo::core;
namespace rd = orosmo::renderer;

namespace
{
app::ModuleContext *gModule = nullptr;

template <typename Bloom> core::Result<Bloom *> addBloom(app::Application &application)
{
    auto post = rd::PostContext::create(application.renderContext());
    if (!post)
        return std::unexpected(post.error());
    auto made = Bloom::create(std::move(*post));
    if (!made)
        return std::unexpected(made.error());
    (*made)->settings().threshold = 0.2f;
    (*made)->settings().intensity = 0.4f;
    auto added = application.addSceneFeature(std::move(*made));
    if (!added)
        return std::unexpected(added.error());
    return static_cast<Bloom *>(*added);
}
} // namespace

namespace orosmo::bloom_copy
{
core::Result<std::shared_ptr<rd::ShaderProgram>> ownProgram(const std::string &fragment)
{
    const rd::RenderContext &context = gModule->app().renderContext();
    return context.library().loadGraphics(context.shaderDirectory() / "blit.vert", gModule->shaderPath(fragment));
}
} // namespace orosmo::bloom_copy

namespace bloom_cost
{
core::Result<> registerModule(app::ModuleContext &module)
{
    gModule = &module;
    const char *const asked = std::getenv("ADDON_COST");
    const std::string_view variant = asked != nullptr ? asked : "none";
    if (variant == "none")
        return {};
    if (variant == "engine")
    {
        auto added = addBloom<rd::BloomFeature>(module.app());
        return added ? core::Result<>() : std::unexpected(added.error());
    }
    if (variant != "addon" && variant != "both")
        return core::makeError(core::ErrorCode::kInvalidArgument, "ADDON_COST is engine, addon, both or none");
    auto added = addBloom<orosmo::bloom_copy::BloomFeature>(module.app());
    if (!added)
        return std::unexpected(added.error());
    if (variant == "both")
    {
        auto native = addBloom<rd::BloomFeature>(module.app());
        if (!native)
            return std::unexpected(native.error());
        module.onUpdate(
            [copy = *added, native = *native, frame = 0u](app::Application &, const app::FrameTime &) mutable
            {
                const bool copied = (frame++ / 16) % 2 == 1;
                copy->setEnabled(copied);
                native->setEnabled(!copied);
            });
        return {};
    }
    module.onUpdate([bloom = *added](app::Application &, const app::FrameTime &) { bloom->settings().intensity = 0.4f; });
    return {};
}
} // namespace bloom_cost
