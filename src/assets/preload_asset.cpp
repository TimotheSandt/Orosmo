#include "orosmo/assets/preload_asset.hpp"

#include "orosmo/core/container.hpp"
#include "orosmo/core/serialization.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <utility>

namespace orosmo::assets
{

using core::ErrorCode;
using core::Json;
using core::makeError;

namespace
{

constexpr std::uint32_t kTagPreload = core::fourcc("PREL");

constexpr std::array<std::pair<PreloadKind, const char *>, 5> kKinds{{
    {PreloadKind::Model, "model"},
    {PreloadKind::Object, "object"},
    {PreloadKind::Group, "group"},
    {PreloadKind::Texture, "texture"},
    {PreloadKind::Sound, "sound"},
}};

bool kept(unsigned char c) noexcept { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; }

bool reserved(std::string_view stem) noexcept
{
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul")
        return true;
    return stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '1' && stem[3] <= '9';
}

int hexValue(char c) noexcept
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

std::string quoted(const std::string &text) { return Json(text).dump(-1, ' ', false, Json::error_handler_t::replace); }

// Les éléments sans doublon : la première place, le plus grand `copies` ; un élément déjà dans `start` n'est pas dans `desync`.
void addUnique(std::vector<PreloadEntry> &into, std::map<std::pair<PreloadKind, std::string>, std::pair<std::vector<PreloadEntry> *, std::size_t>> &seen,
               PreloadEntry entry)
{
    const auto key = std::pair{entry.kind, entry.name};
    if (const auto found = seen.find(key); found != seen.end())
    {
        PreloadEntry &first = (*found->second.first)[found->second.second];
        first.copies = std::max(first.copies, entry.copies);
        return;
    }
    seen.emplace(key, std::pair{&into, into.size()});
    into.push_back(std::move(entry));
}

// ── Octets (petit-boutiste, écrits un par un) ──
void putU32(std::vector<std::byte> &out, std::uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFFu));
}

void putText(std::vector<std::byte> &out, std::string_view text)
{
    putU32(out, static_cast<std::uint32_t>(text.size()));
    for (const char c : text)
        out.push_back(static_cast<std::byte>(c));
}

struct Cursor
{
    std::span<const std::byte> bytes;
    std::size_t at = 0;
    bool ok = true;
    std::uint32_t u32()
    {
        if (!ok || bytes.size() - at < 4)
        {
            ok = false;
            return 0;
        }
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
            v |= static_cast<std::uint32_t>(bytes[at + static_cast<std::size_t>(i)]) << (8 * i);
        at += 4;
        return v;
    }
    std::uint8_t u8()
    {
        if (!ok || bytes.size() - at < 1)
        {
            ok = false;
            return 0;
        }
        return static_cast<std::uint8_t>(bytes[at++]);
    }
    std::string text()
    {
        const std::uint32_t size = u32();
        if (!ok || bytes.size() - at < size)
        {
            ok = false;
            return {};
        }
        std::string out(size, '\0');
        for (std::size_t i = 0; i < size; ++i)
            out[i] = static_cast<char>(bytes[at + i]);
        at += size;
        return out;
    }
};

} // namespace

const char *preloadKindName(PreloadKind kind) noexcept
{
    for (const auto &[k, name] : kKinds)
        if (k == kind)
            return name;
    return "model";
}

std::optional<PreloadKind> preloadKindFrom(std::string_view name) noexcept
{
    for (const auto &[k, text] : kKinds)
        if (name == text)
            return k;
    return std::nullopt;
}

// ── Nom de fichier ───────────────────────────────────────────────────────────

std::string preloadFileStem(std::string_view scene)
{
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (const char c : scene)
    {
        const auto byte = static_cast<unsigned char>(c);
        if (kept(byte))
            out += c;
        else
        {
            out += '%';
            out += kHex[byte >> 4U];
            out += kHex[byte & 0xFU];
        }
    }
    if (reserved(out)) // `con.preload.json` est réservé sous Windows, quelle que soit l'extension
    {
        const auto first = static_cast<unsigned char>(out[0]);
        out = std::string("%") + kHex[first >> 4U] + kHex[first & 0xFU] + out.substr(1);
    }
    return out;
}

std::optional<std::string> sceneOfPreloadStem(std::string_view stem)
{
    std::string scene;
    for (std::size_t i = 0; i < stem.size(); ++i)
    {
        if (stem[i] != '%')
        {
            scene += stem[i];
            continue;
        }
        if (i + 2 >= stem.size())
            return std::nullopt;
        const int high = hexValue(stem[i + 1]);
        const int low = hexValue(stem[i + 2]);
        if (high < 0 || low < 0)
            return std::nullopt;
        scene += static_cast<char>((high << 4) | low);
        i += 2;
    }
    if (scene.empty() || preloadFileStem(scene) != stem) // seulement la forme écrite : une seule par scène
        return std::nullopt;
    return scene;
}

// ── Source JSON ──────────────────────────────────────────────────────────────

std::string writePreloadSource(const ScenePreload &preload)
{
    std::string out = "{\n  \"version\": " + std::to_string(kPreloadSourceVersion) +
                      ",\n  \"about\": \"What this scene loads in start (waited for) and desyncStart (read in the background), learned by "
                      "playing it in a debug build (Orosmo, API-36), or written by a tool. Rewritten by the debug builds; delete it, or "
                      "run with --relearn, to learn it again.\",\n  \"scene\": " +
                      quoted(preload.scene) + ",\n";
    const auto list = [&out](const char *key, const std::vector<PreloadEntry> &entries, bool last) {
        out += std::string("  \"") + key + "\": [";
        for (std::size_t i = 0; i < entries.size(); ++i)
        {
            const PreloadEntry &e = entries[i];
            out += i == 0 ? "\n" : ",\n";
            out += std::string("    {\"kind\": \"") + preloadKindName(e.kind) + "\", \"name\": " + quoted(e.name) +
                   ", \"copies\": " + std::to_string(std::max(e.copies, 1)) + "}";
        }
        out += entries.empty() ? "]" : "\n  ]";
        out += last ? "\n" : ",\n";
    };
    list("start", preload.start, false);
    list("desyncStart", preload.desync, true);
    out += "}\n";
    return out;
}

core::Result<ScenePreload> parsePreloadSource(std::string_view text, std::string_view scene)
{
    const Json root = Json::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded() || !root.is_object())
        return makeError(ErrorCode::kParse, "not a JSON object");
    for (const auto &[key, value] : root.items())
        if (key != "version" && key != "about" && key != "scene" && key != "start" && key != "desyncStart")
            return makeError(ErrorCode::kParse, "unknown key \"" + key + "\" (version, about, scene, start, desyncStart)");
    const auto version = root.find("version");
    if (version == root.end() || !version->is_number_integer() || version->get<long long>() != kPreloadSourceVersion)
        return makeError(ErrorCode::kVersionMismatch, "\"version\" is not " + std::to_string(kPreloadSourceVersion));
    ScenePreload out;
    out.scene = std::string(scene);
    if (const auto named = root.find("scene"); named != root.end())
    {
        if (!named->is_string())
            return makeError(ErrorCode::kParse, "\"scene\" is not a string");
        if (named->get<std::string>() != scene)
            return makeError(ErrorCode::kParse, "\"scene\" is \"" + named->get<std::string>() + "\" in the file of scene \"" + std::string(scene) +
                                                    "\" (renamed ? the file name gives the scene)");
    }
    std::map<std::pair<PreloadKind, std::string>, std::pair<std::vector<PreloadEntry> *, std::size_t>> seen;
    for (const auto &[key, into] : {std::pair<const char *, std::vector<PreloadEntry> *>{"start", &out.start}, {"desyncStart", &out.desync}})
    {
        const auto list = root.find(key);
        if (list == root.end())
            continue;
        if (!list->is_array())
            return makeError(ErrorCode::kParse, std::string("\"") + key + "\" is not a list");
        for (const Json &entry : *list)
        {
            if (!entry.is_object())
                return makeError(ErrorCode::kParse, std::string("\"") + key + "\": an item is not an object");
            for (const auto &[field, value] : entry.items())
                if (field != "kind" && field != "name" && field != "copies")
                    return makeError(ErrorCode::kParse, std::string("\"") + key + "\": unknown key \"" + field + "\" (kind, name, copies)");
            const auto kind = entry.find("kind");
            const auto name = entry.find("name");
            if (kind == entry.end() || !kind->is_string() || name == entry.end() || !name->is_string() || name->get<std::string>().empty())
                return makeError(ErrorCode::kParse, std::string("\"") + key + "\": an item without \"kind\" or \"name\"");
            PreloadEntry e;
            e.name = name->get<std::string>();
            const auto k = preloadKindFrom(kind->get<std::string>());
            if (!k)
                return makeError(ErrorCode::kParse, std::string("\"") + key + "\": unknown kind \"" + kind->get<std::string>() + "\" of " + e.name +
                                                        " (model, object, group, texture, sound)");
            e.kind = *k;
            if (const auto copies = entry.find("copies"); copies != entry.end())
            {
                if (!copies->is_number_integer() || copies->get<long long>() < 1 || copies->get<long long>() > std::numeric_limits<int>::max())
                    return makeError(ErrorCode::kParse, std::string("\"") + key + "\": \"copies\" of " + e.name + " is not a whole number from 1");
                e.copies = static_cast<int>(copies->get<long long>());
            }
            addUnique(*into, seen, std::move(e));
        }
    }
    return out;
}

// ── .asset ───────────────────────────────────────────────────────────────────

core::Result<std::vector<std::byte>> compilePreload(const ScenePreload &preload)
{
    // PREL : scène (u32 taille, octets), u32 nombre de `start`, u32 nombre de `desyncStart`, puis chaque élément : u8 genre, trois
    // zéros, u32 copies, u32 taille du nom, octets du nom.
    std::vector<std::byte> data;
    putText(data, preload.scene);
    putU32(data, static_cast<std::uint32_t>(preload.start.size()));
    putU32(data, static_cast<std::uint32_t>(preload.desync.size()));
    for (const std::vector<PreloadEntry> *list : {&preload.start, &preload.desync})
        for (const PreloadEntry &e : *list)
        {
            data.push_back(static_cast<std::byte>(e.kind));
            data.insert(data.end(), 3, std::byte{0});
            putU32(data, static_cast<std::uint32_t>(std::max(e.copies, 1)));
            putText(data, e.name);
        }
    core::ContainerInfo info;
    info.formatVersion = kPreloadAssetVersion;
    info.minReader = kPreloadAssetVersion;
    info.kind = kAssetKindPreload;
    core::ContainerWriter w(info);
    w.add(kTagPreload, data);
    return w.finish();
}

core::Result<ScenePreload> loadPreload(std::span<const std::byte> bytes, std::string_view nameView)
{
    const std::string name(nameView);
    core::ContainerReadOptions ro;
    ro.readerVersion = kPreloadAssetVersion;
    auto reader = core::ContainerReader::open(bytes, ro, name);
    if (!reader)
        return std::unexpected(reader.error());
    if (reader->kind() != kAssetKindPreload)
        return makeError(ErrorCode::kInvalidArgument, name + ": an object or a group, not a preload");
    const core::SectionView *section = reader->find(kTagPreload);
    if (section == nullptr)
        return makeError(ErrorCode::kParse, name + ": no PREL section");
    Cursor c{section->data};
    ScenePreload out;
    out.scene = c.text();
    const std::uint32_t starts = c.u32();
    const std::uint32_t desyncs = c.u32();
    // Chaque élément prend au moins 12 octets : un compte plus grand que la section est une corruption, pas une allocation.
    if (!c.ok || (static_cast<std::uint64_t>(starts) + desyncs) * 12U > section->data.size())
        return makeError(ErrorCode::kParse, name + ": PREL truncated");
    for (std::uint32_t i = 0; i < starts + desyncs && c.ok; ++i)
    {
        PreloadEntry e;
        const std::uint8_t kind = c.u8();
        c.u8();
        c.u8();
        c.u8();
        e.copies = static_cast<int>(std::min<std::uint32_t>(c.u32(), static_cast<std::uint32_t>(std::numeric_limits<int>::max())));
        e.name = c.text();
        if (!c.ok)
            break;
        if (kind > static_cast<std::uint8_t>(PreloadKind::Sound) || e.copies < 1 || e.name.empty())
            return makeError(ErrorCode::kParse, name + ": PREL item " + std::to_string(i) + " is wrong");
        e.kind = static_cast<PreloadKind>(kind);
        (i < starts ? out.start : out.desync).push_back(std::move(e));
    }
    if (!c.ok || c.at != section->data.size())
        return makeError(ErrorCode::kParse, name + ": PREL truncated");
    return out;
}

} // namespace orosmo::assets
