// make addon-cost (MOD-10): 400 boxes, on which the module bloom-copy adds the bloom (ADDON_COST). Without tonemapping: it would take
// the last pass of the bloom that comes just before it, and only of that one.
#include <orosmo/app/application.hpp>
#include <orosmo/app/render_components.hpp>
#include <orosmo/renderer/mesh_builder.hpp>

#include <expected>

int main(int argc, char **argv)
{
    namespace app = orosmo::app;
    namespace rd = orosmo::renderer;
    app::ApplicationSettings settings;
    settings.title = "addon cost";
    settings.ui = false;
    settings.validation = false;
    return app::Application::main(
        argc, argv, settings,
        [](app::Application &application) -> orosmo::core::Result<>
        {
            auto box = application.addMesh(rd::MeshBuilder(rd::MeshLayout::kColored).addBox({0.6f, 0.6f, 0.6f}, {1.0f, 0.7f, 0.3f, 1.0f}));
            if (!box)
                return std::unexpected(box.error());
            for (int i = 0; i < 400; ++i)
                application.spawn(app::MeshRenderer{.mesh = *box}, {.position = {(i % 20) - 9.5, (i / 20) - 9.5, -14.0}});
            return {};
        });
}
