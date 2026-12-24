// Entry function named by module.json, called by Application::create through addons/addons.cpp.
#include <orosmo/app/module.hpp>

#include <cstdio>
#include <filesystem>

namespace tint
{
orosmo::core::Result<> registerModule(orosmo::app::ModuleContext &module)
{
    if (!std::filesystem::exists(module.shaderPath("tint.frag")) || !std::filesystem::exists(module.resourcePath("tint.txt")))
        return orosmo::core::makeError(orosmo::core::ErrorCode::kNotFound, "its files were not copied");
    std::printf("module: %s started\n", module.name().c_str());
    std::fflush(stdout);
    return {};
}
} // namespace tint
