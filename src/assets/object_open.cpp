// API-22 : objet ou groupe par son nom logique, depuis les sources JSON ou les `.asset` compilés (voir object_open.hpp).
#include "orosmo/assets/object_open.hpp"

#include <algorithm>
#include <system_error>

namespace orosmo::assets
{

using core::ErrorCode;
using core::makeError;
namespace fs = std::filesystem;

namespace
{

bool endsWith(std::string_view s, std::string_view suffix)
{
    return s.size() > suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

// Le dossier d'assets existe : sinon un seul message qui le dit, plutôt que « introuvable » pour chaque objet.
core::Result<> checkRoot(const fs::path &root, AssetFiles files)
{
    std::error_code ec;
    if (fs::is_directory(root, ec))
        return {};
    return makeError(ErrorCode::kNotFound,
                     "the assets folder " + root.generic_string() + " does not exist" +
                         (files == AssetFiles::kCompiled ? " (compile the assets : orosmo build-assets, or make release)" : ""));
}

// Message d'une lecture ratée : le fichier cherché, le dossier et, pour un fichier compilé absent, comment le produire.
core::Error explain(const core::Error &error, const std::string &file, const fs::path &root, AssetFiles files)
{
    std::error_code ec;
    std::string message;
    if (error.code == ErrorCode::kNotFound && !fs::exists(root / fs::path(file), ec))
    {
        message = file + " not found in " + root.generic_string();
        if (files == AssetFiles::kCompiled)
            message += " (compile the assets : orosmo build-assets, or make release)";
    }
    else // les lecteurs nomment déjà le fichier fautif (le groupe ou l'un de ses objets)
        message = error.message.find(file) == std::string::npos ? file + ": " + error.message : error.message;
    if (error.code == ErrorCode::kVersionMismatch && files == AssetFiles::kCompiled && message.find("recompile") == std::string::npos)
        message += " (recompile the assets with this engine : orosmo build-assets)";
    return core::Error{error.code, std::move(message), error.where};
}

std::string lastPart(const std::string &stem)
{
    const std::size_t slash = stem.rfind('/');
    return slash == std::string::npos ? stem : stem.substr(slash + 1);
}

} // namespace

core::Result<std::string> assetStem(std::string_view name)
{
    std::string text(name);
    std::replace(text.begin(), text.end(), '\\', '/');
    for (const std::string_view suffix : {std::string_view(".object.json"), std::string_view(".group.json"), std::string_view(".asset")})
        if (endsWith(text, suffix))
        {
            text.resize(text.size() - suffix.size());
            break;
        }
    if (text.empty())
        return makeError(ErrorCode::kInvalidArgument, "empty asset name");
    auto joined = joinAssetPath("root", text); // relatif à la racine : `..` qui en sort et chemins absolus refusés
    if (!joined)
        return makeError(ErrorCode::kInvalidArgument, "asset name \"" + std::string(name) + "\": " + joined.error().message);
    if (joined->empty())
        return makeError(ErrorCode::kInvalidArgument, "asset name \"" + std::string(name) + "\" names no file");
    return *joined;
}

core::Result<LoadedObject> openObject(const fs::path &root, std::string_view name, AssetFiles files)
{
    auto stem = assetStem(name);
    if (!stem)
        return std::unexpected(stem.error());
    if (auto there = checkRoot(root, files); !there)
        return std::unexpected(there.error());
    if (files == AssetFiles::kSources)
    {
        const std::string file = *stem + ".object.json";
        auto resolved = resolveObjectFile(file, fileReader(root.generic_string()));
        if (!resolved)
            return std::unexpected(explain(resolved.error(), file, root, files));
        auto loaded = loadObjectSource(*resolved, root);
        if (!loaded)
            return std::unexpected(explain(loaded.error(), file, root, files));
        return loaded;
    }
    const std::string file = *stem + ".asset";
    auto bytes = fileBytesReader(root)(file);
    if (!bytes)
        return std::unexpected(explain(bytes.error(), file, root, files));
    auto loaded = loadObject(*bytes, file);
    if (!loaded)
        return std::unexpected(explain(loaded.error(), file, root, files));
    return loaded;
}

core::Result<OpenedGroup> openGroup(const fs::path &root, std::string_view name, AssetFiles files)
{
    auto stem = assetStem(name);
    if (!stem)
        return std::unexpected(stem.error());
    if (auto there = checkRoot(root, files); !there)
        return std::unexpected(there.error());
    OpenedGroup out;
    if (files == AssetFiles::kSources)
    {
        const std::string file = *stem + ".group.json";
        auto loaded = loadGroupSource(file, root);
        if (!loaded)
            return std::unexpected(explain(loaded.error(), file, root, files));
        out.name = loaded->group.name;
        out.placement = loaded->group.placement;
        out.defaults = shadowParamsOf(loaded->group.defaults.shadow);
        for (std::size_t i = 0; i < loaded->group.entries.size(); ++i)
        {
            const ResolvedEntry &e = loaded->group.entries[i];
            out.entries.push_back(OpenedEntry{e.path, loaded->objects[i], shadowParamsOf(e.standalone), e.local});
        }
    }
    else
    {
        const std::string file = *stem + ".asset";
        auto bytes = fileBytesReader(root)(file);
        if (!bytes)
            return std::unexpected(explain(bytes.error(), file, root, files));
        auto loaded = loadGroup(*bytes, fileBytesReader(root), file);
        if (!loaded)
            return std::unexpected(explain(loaded.error(), file, root, files));
        out.name = loaded->index.name;
        out.placement = loaded->index.placement;
        out.defaults = loaded->index.defaults;
        for (std::size_t i = 0; i < loaded->index.entries.size(); ++i)
        {
            const GroupIndexEntry &e = loaded->index.entries[i];
            out.entries.push_back(OpenedEntry{e.asset, loaded->objects[i], e.own, e.local});
        }
    }
    if (out.name.empty())
        out.name = lastPart(*stem);
    return out;
}

} // namespace orosmo::assets
