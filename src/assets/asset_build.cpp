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
core::Result<bool> writeIfChanged(const fs::path &out, const std::string &rel, const std::vector<std::byte> &bytes)
{
    const fs::path path = out / fs::path(rel);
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

} // namespace

core::Result<BuildReport> buildAssets(const BuildOptions &o)
{
    std::error_code ec;
    if (!fs::is_directory(o.root, ec))
        return core::makeError(ErrorCode::kNotFound, "assets folder not found: " + o.root.string());
    std::vector<std::string> sources;
    std::vector<std::string> preloads; // API-36 : `preload/<scène>.preload.json`
    std::vector<std::string> strayPreloads;
    const std::string preloadSuffix(kPreloadSourceSuffix);
    for (fs::recursive_directory_iterator it(o.root, fs::directory_options::skip_permission_denied, ec), end; it != end && !ec; it.increment(ec))
    {
        if (!it->is_regular_file(ec))
            continue;
        const std::string rel = it->path().lexically_relative(o.root).generic_string();
        if (endsWith(rel, preloadSuffix.c_str()))
            (it->path().parent_path() == o.root / kPreloadFolder ? preloads : strayPreloads).push_back(rel);
        else if (!o.preloadOnly && (endsWith(rel, ".object.json") || endsWith(rel, ".group.json")))
            sources.push_back(rel);
    }
    if (ec)
        return core::makeError(ErrorCode::kIo, "cannot read " + o.root.string() + ": " + ec.message());
    std::sort(sources.begin(), sources.end());
    std::sort(preloads.begin(), preloads.end());
    std::sort(strayPreloads.begin(), strayPreloads.end());

    BuildReport report;
    const ReadText read = fileReader(o.root.generic_string());
    const auto store = [&](const std::string &rel, const std::vector<std::byte> &bytes, const std::string &source) {
        auto changed = writeIfChanged(o.out, rel, bytes);
        if (!changed)
            report.failures.push_back({source, changed.error()});
        else
            (*changed ? report.written : report.unchanged).push_back(rel);
    };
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
    // API-36 : le préchargement de chaque scène, compilé ; ce qui reste de scènes disparues, retiré.
    std::vector<std::string> compiledPreloads;
    for (const std::string &src : preloads)
    {
        const std::string file = fs::path(src).filename().generic_string();
        const std::string stem = file.substr(0, file.size() - preloadSuffix.size());
        const auto scene = sceneOfPreloadStem(stem);
        if (!scene)
        {
            report.failures.push_back({src, core::makeError(ErrorCode::kInvalidArgument, src + ": not the file name of a scene (preloadFileStem : "
                                                                                           "a-z 0-9 - _ kept, any other byte written %XX)")
                                                .error()});
            continue;
        }
        std::ifstream in(o.root / src, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto parsed = parsePreloadSource(text, *scene);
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
        const std::string rel = std::string(kPreloadFolder) + "/" + stem + std::string(kPreloadAssetSuffix);
        compiledPreloads.push_back(rel);
        store(rel, *bytes, src);
    }
    for (const std::string &stray : strayPreloads)
        report.warnings.push_back(stray + ": a preload file outside " + std::string(kPreloadFolder) + "/ : ignored");
    if (const fs::path outPreload = o.out / kPreloadFolder; fs::is_directory(outPreload, ec))
    {
        std::vector<std::string> stale;
        for (const fs::directory_entry &entry : fs::directory_iterator(outPreload, ec))
        {
            const std::string rel = std::string(kPreloadFolder) + "/" + entry.path().filename().generic_string();
            if (entry.is_regular_file(ec) && endsWith(rel, std::string(kPreloadAssetSuffix).c_str()) &&
                std::ranges::find(compiledPreloads, rel) == compiledPreloads.end() &&
                std::ranges::none_of(report.failures, [&](const BuildFailure &f) { return f.file == rel.substr(0, rel.size() - kPreloadAssetSuffix.size()) + preloadSuffix; }))
                stale.push_back(rel);
        }
        std::sort(stale.begin(), stale.end());
        for (const std::string &rel : stale)
            if (fs::remove(o.out / rel, ec))
                report.removed.push_back(rel);
    }
    if (fs::is_regular_file(o.root / kLegacyPreloadFile, ec))
        report.warnings.push_back(std::string(kLegacyPreloadFile) + ": the old preload file (one for all scenes) is no longer used : run the "
                                  "debug build once, it converts it into " + std::string(kPreloadFolder) + "/<scene>" + preloadSuffix +
                                  " (A121)");
    // Un même fichier peut être écrit par un objet et par un groupe : une seule ligne dans le rapport.
    for (auto *list : {&report.written, &report.unchanged})
    {
        std::sort(list->begin(), list->end());
        list->erase(std::unique(list->begin(), list->end()), list->end());
    }
    std::erase_if(report.unchanged, [&](const std::string &f) { return std::binary_search(report.written.begin(), report.written.end(), f); });
    return report;
}

} // namespace orosmo::assets
