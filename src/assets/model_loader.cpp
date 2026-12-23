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

// Un chemin relatif désigne un autre fichier dès que le dossier courant change.
static std::filesystem::path absolutePath(const std::filesystem::path &file)
{
    std::error_code failed;
    std::filesystem::path absolute = std::filesystem::absolute(file, failed);
    return failed ? file : absolute;
}

ModelLoader::FileStamp ModelLoader::stampOf(const std::filesystem::path &file)
{
    FileStamp stamp{.file = absolutePath(file)};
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
    const std::filesystem::path key = absolutePath(path);
    if (const auto found = files_.find(key); found != files_.end())
    {
        if (auto live = found->second.model.lock();
            live && std::ranges::all_of(found->second.stamps, [](const FileStamp &stamp) { return stampOf(stamp.file) == stamp; }))
        {
            return live;
        }
    }
    // Le fichier et ses tampons sont datés avant leur lecture : changés pendant qu'ils sont lus, ils seront relus la prochaine fois.
    SharedFile file;
    auto loaded = loadGltf(path, [&file](const std::filesystem::path &read) { file.stamps.push_back(stampOf(read)); });
    if (!loaded)
    {
        return core::makeError(loaded.error().code, "ModelLoader: loading " + path.string() + ": " + loaded.error().message);
    }
    auto shared = std::make_shared<const Model>(std::move(*loaded));
    file.model = shared;
    std::erase_if(files_, [](const auto &entry) { return entry.second.model.expired(); });
    files_[key] = std::move(file);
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
