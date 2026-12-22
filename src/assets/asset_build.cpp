#include "orosmo/assets/asset_build.hpp"

#include "orosmo/assets/preload_asset.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>

namespace orosmo::assets
{

namespace fs = std::filesystem;
using core::ErrorCode;

namespace
{

bool endsWith(const std::string &s, const char *suffix)
{
    const std::string x = suffix;
    return s.size() >= x.size() && s.compare(s.size() - x.size(), x.size(), x) == 0;
}

// Écrit `bytes` sous `out/rel` sauf s'ils y sont déjà ; vrai s'il a fallu écrire.
core::Result<bool> writeIfChanged(const fs::path &path, const std::vector<std::byte> &bytes)
{
    std::error_code ec;
    if (fs::is_regular_file(path, ec) && fs::file_size(path, ec) == bytes.size())
    {
        std::ifstream in(path, std::ios::binary);
        std::vector<char> old((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (old.size() == bytes.size() && std::equal(old.begin(), old.end(), reinterpret_cast<const char *>(bytes.data())))
            return false;
    }
    fs::create_directories(path.parent_path(), ec);
    if (ec)
        return core::makeError(ErrorCode::kIo, "cannot create " + path.parent_path().string() + ": " + ec.message());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    file.close();
    if (!file)
        return core::makeError(ErrorCode::kIo, "cannot write " + path.string());
    return true;
}

// API-42 : sources GLSL des programmes de calcul (`Scene::compute`, `addEffect`), compilées par le jeu à leur chargement (cache SPIR-V).
// M10 L7b : l'éclairage précalculé (`*.oglight`, écrit par `orosmo bake` dans assets/), lu tel quel par le jeu final.
bool isCopiedAsIs(const std::string &rel)
{
    return endsWith(rel, ".comp") || endsWith(rel, ".glsl") || endsWith(rel, ".vert") || endsWith(rel, ".frag") ||
           endsWith(rel, ".oglight");
}

} // namespace

core::Result<BuildReport> buildAssets(const BuildOptions &o)
{
    std::error_code ec;
    if (!fs::is_directory(o.root, ec))
        return core::makeError(ErrorCode::kNotFound, "assets folder not found: " + o.root.string());
    std::vector<std::string> sources;
    std::vector<std::string> shaders;  // API-42 : copiés tels quels (M10 L7b : et `*.oglight`)
    std::vector<std::string> preloads; // API-36 : `preload/<scène>.preload.json`
    std::vector<std::string> strayPreloads;
    const std::string preloadSuffix(kPreloadSourceSuffix);
    for (fs::recursive_directory_iterator it(o.root, fs::directory_options::skip_permission_denied, ec), end; it != end && !ec;
         it.increment(ec))
    {
        if (!it->is_regular_file(ec))
            continue;
        const std::string rel = it->path().lexically_relative(o.root).generic_string();
        if (endsWith(rel, preloadSuffix.c_str()))
        {
            if (it->path().parent_path() == o.root / kPreloadFolder) // API-38 : le nom en UTF-8 (le nom de la scène)
                preloads.push_back(std::string(kPreloadFolder) + "/" + utf8Name(it->path()));
            else
                strayPreloads.push_back(rel);
        }
        else if (!o.preloadOnly && (endsWith(rel, ".object.json") || endsWith(rel, ".group.json")))
            sources.push_back(rel);
        else if (!o.preloadOnly && isCopiedAsIs(rel))
            shaders.push_back(rel);
    }
    if (ec)
        return core::makeError(ErrorCode::kIo, "cannot read " + o.root.string() + ": " + ec.message());
    std::sort(sources.begin(), sources.end());
    std::sort(shaders.begin(), shaders.end());
    std::sort(preloads.begin(), preloads.end());
    std::sort(strayPreloads.begin(), strayPreloads.end());

    BuildReport report;
    const ReadText read = fileReader(o.root.generic_string());
    const auto storeAt = [&](const fs::path &path, const std::string &rel, const std::vector<std::byte> &bytes, const std::string &source)
    {
        auto changed = writeIfChanged(path, bytes);
        if (!changed)
            report.failures.push_back({source, changed.error()});
        else
            (*changed ? report.written : report.unchanged).push_back(rel);
    };
    const auto store = [&](const std::string &rel, const std::vector<std::byte> &bytes, const std::string &source)
    { storeAt(o.out / fs::path(rel), rel, bytes, source); };
    for (const std::string &src : sources)
    {
        if (endsWith(src, ".object.json"))
        {
            auto object = resolveObjectFile(src, read, &report.warnings);
            if (!object)
            {
                report.failures.push_back({src, object.error()});
                continue;
            }
            auto bytes = compileObject(*object, o.root, o.compile);
            if (!bytes)
                report.failures.push_back({src, bytes.error()});
            else
                store(assetPathFor(src), *bytes, src);
        }
        else
        {
            auto group = resolveGroup(src, read, &report.warnings);
            if (!group)
            {
                report.failures.push_back({src, group.error()});
                continue;
            }
            auto compiled = compileGroup(*group, o.root, o.compile);
            if (!compiled)
            {
                report.failures.push_back({src, compiled.error()});
                continue;
            }
            store(assetPathFor(src), compiled->group, src);
            for (const CompiledFile &f : compiled->objects)
                store(f.path, f.bytes, src);
        }
    }
    // API-42 : les sources des shaders, copiées en miroir (le jeu final les compile à leur chargement, puis les lit du cache) ;
    // M10 L7b : l'éclairage précalculé (`*.oglight`) aussi.
    for (const std::string &src : shaders)
    {
        std::ifstream in(o.root / fs::path(src), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!in && !in.eof())
        {
            report.failures.push_back({src, core::makeError(ErrorCode::kIo, "cannot read " + src).error()});
            continue;
        }
        const auto *first = reinterpret_cast<const std::byte *>(text.data());
        store(src, std::vector<std::byte>(first, first + text.size()), src);
    }
    // API-36 : le préchargement de chaque scène, compilé ; ce qui reste de scènes disparues, retiré. API-38 : le fichier porte le
    // nom de la scène ; un nom refusé (`checkSceneName`) ou deux noms égaux à la casse près sont des erreurs ; un ancien nom `%XX`
    // (API-36) est compilé sous le nouveau nom, avec un avertissement (le programme de debug le renomme).
    struct PreloadSource
    {
        std::string src;   // `preload/<fichier>` (UTF-8)
        std::string scene; // le nom de la scène
    };
    std::vector<PreloadSource> scenes;
    const std::string preloadPrefix = std::string(kPreloadFolder) + "/";
    for (const std::string &src : preloads)
    {
        const std::string file = src.substr(preloadPrefix.size());
        const std::string stem = file.substr(0, file.size() - preloadSuffix.size());
        if (const auto old = sceneOfLegacyPreloadStem(stem))
        {
            const bool newThere = std::ranges::find(preloads, preloadPrefix + *old + preloadSuffix) != preloads.end();
            if (newThere)
                report.warnings.push_back(src + ": the old name (%XX, before API-38) of scene " + *old + ", whose file " + *old +
                                          preloadSuffix + " is there too : ignored (delete it)");
            else if (auto checked = checkSceneName(*old); !checked)
                report.failures.push_back(
                    {src, core::makeError(ErrorCode::kInvalidArgument, src +
                                                                           ": the old name (%XX) of a scene whose name is "
                                                                           "refused now : " +
                                                                           checked.error().message)
                              .error()});
            else
            {
                report.warnings.push_back(src + ": the old name (%XX, before API-38) of scene " + *old + " : compiled as " + *old +
                                          std::string(kPreloadAssetSuffix) + " ; rename it " + *old + preloadSuffix +
                                          " (the debug build of the game does it)");
                scenes.push_back({src, *old});
            }
            continue;
        }
        if (auto checked = checkSceneName(stem); !checked)
        {
            report.failures.push_back({src, core::makeError(ErrorCode::kInvalidArgument, src +
                                                                                             ": not the file of a scene (the file is named "
                                                                                             "after its scene) : " +
                                                                                             checked.error().message)
                                                .error()});
            continue;
        }
        scenes.push_back({src, stem});
    }
    {
        std::vector<std::string> names;
        for (const PreloadSource &one : scenes)
            names.push_back(one.scene);
        std::erase_if(
            scenes,
            [&](const PreloadSource &one)
            {
                const auto same =
                    std::ranges::count_if(names, [&](const std::string &other) { return sceneNameKey(other) == sceneNameKey(one.scene); });
                if (same < 2)
                    return false;
                report.failures.push_back(
                    {one.src, core::makeError(ErrorCode::kInvalidArgument, one.src + ": scene " + one.scene +
                                                                               " : another preload file differs from it only by case "
                                                                               "(one file on Windows and macOS) : rename one of the scenes")
                                  .error()});
                return true;
            });
    }
    std::vector<std::string> compiledPreloads;
    for (const PreloadSource &one : scenes)
    {
        const std::string &src = one.src;
        std::ifstream in(o.root / utf8Path(src), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto parsed = parsePreloadSource(text, one.scene);
        if (!parsed)
        {
            report.failures.push_back({src, core::makeError(parsed.error().code, src + ": " + parsed.error().message).error()});
            continue;
        }
        auto bytes = compilePreload(*parsed);
        if (!bytes)
        {
            report.failures.push_back({src, bytes.error()});
            continue;
        }
        const std::string rel = preloadPrefix + one.scene + std::string(kPreloadAssetSuffix);
        compiledPreloads.push_back(rel);
        storeAt(o.out / utf8Path(rel), rel, *bytes, src);
    }
    for (const std::string &stray : strayPreloads)
        report.warnings.push_back(stray + ": a preload file outside " + std::string(kPreloadFolder) + "/ : ignored");
    if (const fs::path outPreload = o.out / kPreloadFolder; fs::is_directory(outPreload, ec))
    {
        std::vector<std::string> stale;
        for (const fs::directory_entry &entry : fs::directory_iterator(outPreload, ec))
        {
            const std::string rel = preloadPrefix + utf8Name(entry.path());
            if (entry.is_regular_file(ec) && endsWith(rel, std::string(kPreloadAssetSuffix).c_str()) &&
                std::ranges::find(compiledPreloads, rel) == compiledPreloads.end() &&
                std::ranges::none_of(report.failures, [&](const BuildFailure &f)
                                     { return f.file == rel.substr(0, rel.size() - kPreloadAssetSuffix.size()) + preloadSuffix; }))
                stale.push_back(rel);
        }
        std::sort(stale.begin(), stale.end());
        for (const std::string &rel : stale)
            if (fs::remove(o.out / utf8Path(rel), ec))
                report.removed.push_back(rel);
    }
    if (fs::is_regular_file(o.root / kLegacyPreloadFile, ec))
        report.warnings.push_back(std::string(kLegacyPreloadFile) +
                                  ": the old preload file (one for all scenes) is no longer used : run the "
                                  "debug build once, it converts it into " +
                                  std::string(kPreloadFolder) + "/<scene>" + preloadSuffix + " (A121)");
    // Un même fichier peut être écrit par un objet et par un groupe : une seule ligne dans le rapport.
    for (auto *list : {&report.written, &report.unchanged})
    {
        std::sort(list->begin(), list->end());
        list->erase(std::unique(list->begin(), list->end()), list->end());
    }
    std::erase_if(report.unchanged,
                  [&](const std::string &f) { return std::binary_search(report.written.begin(), report.written.end(), f); });
    return report;
}

} // namespace orosmo::assets
