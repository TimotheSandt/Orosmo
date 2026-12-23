#include "orosmo/assets/model_loader.hpp"

#include <algorithm>
#include <system_error>
#include <utility>

namespace orosmo::assets
{

core::Result<ModelLoader> ModelLoader::create(const renderer::RenderContext &context)
{
    auto defaults = renderer::PbrDefaults::create(context.device());
    if (!defaults)
    {
        return std::unexpected(defaults.error());
    }
    ModelLoader out;
    out.device_ = &context.device();
    out.textures_ = std::make_unique<TextureCache>(context.device());
    out.geometry_ = std::make_unique<GeometryCache>();
    out.shaders_ = std::make_unique<renderer::PbrShaderCache>(context);
    out.defaults_ = std::move(*defaults);
    return out;
}

core::Result<Model> ModelLoader::load(const std::filesystem::path &path) const
{
    auto loaded = loadGltf(path);
    if (!loaded)
    {
        return core::makeError(loaded.error().code, "ModelLoader: loading " + path.string() + ": " + loaded.error().message);
    }
    return loaded;
}

ModelLoader::FileStamp ModelLoader::stampOf(const std::filesystem::path &file)
{
    FileStamp stamp{.file = file};
    std::error_code failed;
    stamp.time = std::filesystem::last_write_time(file, failed);
    if (failed)
    {
        stamp.time = {};
    }
    stamp.size = std::filesystem::file_size(file, failed);
    if (failed)
    {
        stamp.size = 0;
    }
    return stamp;
}

core::Result<std::shared_ptr<const Model>> ModelLoader::loadShared(const std::filesystem::path &path)
{
    if (const auto found = files_.find(path); found != files_.end())
    {
        if (auto live = found->second.model.lock();
            live && std::ranges::all_of(found->second.stamps, [](const FileStamp &stamp) { return stampOf(stamp.file) == stamp; }))
        {
            return live;
        }
    }
    // Le fichier est daté avant sa lecture : changé pendant qu'il est lu, il sera relu la prochaine fois (ses tampons, dont il donne
    // les noms, sont datés juste après la leur).
    SharedFile file;
    file.stamps.push_back(stampOf(path));
    std::vector<std::filesystem::path> buffers;
    auto loaded = loadGltf(path, buffers);
    if (!loaded)
    {
        return core::makeError(loaded.error().code, "ModelLoader: loading " + path.string() + ": " + loaded.error().message);
    }
    for (const std::filesystem::path &buffer : buffers)
    {
        file.stamps.push_back(stampOf(buffer));
    }
    auto shared = std::make_shared<const Model>(std::move(*loaded));
    file.model = shared;
    std::erase_if(files_, [](const auto &entry) { return entry.second.model.expired(); });
    files_[path] = std::move(file);
    return shared;
}

core::Result<RenderModel> ModelLoader::createRenderModel(const Model &model, const RenderModelOptions &options)
{
    if (options.geometry != nullptr)
    {
        return RenderModel::create(*device_, model, *textures_, *shaders_, defaults_, options);
    }
    RenderModelOptions shared = options;
    shared.geometry = geometry_.get();
    return RenderModel::create(*device_, model, *textures_, *shaders_, defaults_, shared);
}

} // namespace orosmo::assets
