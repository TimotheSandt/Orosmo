#include <orosmo/app/module.hpp>

#include <utility>

namespace orosmo::app
{
namespace
{
// Initialisée à la compilation : `setProjectModules` est appelée pendant l'initialisation des variables d'un autre fichier.
constinit std::span<const ModuleEntry> gProjectModules{};
} // namespace

std::span<const ModuleEntry> projectModules() noexcept { return gProjectModules; }

bool detail::setProjectModules(std::span<const ModuleEntry> modules) noexcept
{
    gProjectModules = modules;
    return true;
}

ModuleContext::ModuleContext(Application &app, std::string name, std::filesystem::path directory)
    : app_(app), name_(std::move(name)), directory_(std::move(directory))
{
}

void ModuleContext::onUpdate(UpdateCallback callback)
{
    onUpdate_ = callback ? std::make_shared<UpdateCallback>(std::move(callback)) : nullptr;
}
void ModuleContext::onRender(RenderCallback callback)
{
    onRender_ = callback ? std::make_shared<RenderCallback>(std::move(callback)) : nullptr;
}
void ModuleContext::onExit(std::function<void(Application &)> callback)
{
    onExit_ = callback ? std::make_shared<std::function<void(Application &)>>(std::move(callback)) : nullptr;
}

} // namespace orosmo::app
