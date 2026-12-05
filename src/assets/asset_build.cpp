#include "orosmo/assets/asset_build.hpp"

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
    for (fs::recursive_directory_iterator it(o.root, fs::directory_options::skip_permission_denied, ec), end; it != end && !ec; it.increment(ec))
    {
        if (!it->is_regular_file(ec))
            continue;
        const std::string rel = it->path().lexically_relative(o.root).generic_string();
        if (endsWith(rel, ".object.json") || endsWith(rel, ".group.json"))
            sources.push_back(rel);
    }
    if (ec)
        return core::makeError(ErrorCode::kIo, "cannot read " + o.root.string() + ": " + ec.message());
    std::sort(sources.begin(), sources.end());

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
    for (const char *copied : kCopiedAssetFiles) // API-33 : tels quels
    {
        const fs::path from = o.root / copied;
        if (!fs::is_regular_file(from, ec))
            continue;
        std::ifstream in(from, std::ios::binary);
        const std::vector<char> text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<std::byte> bytes(text.size());
        std::transform(text.begin(), text.end(), bytes.begin(), [](char c) { return static_cast<std::byte>(c); });
        store(copied, bytes, copied);
    }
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
