// API-33 / API-36 : the preload learned by playing. A debug or dev build notes what each scene loads in `start` and `desyncStart`
// (`Game::learnUse`, called where a file is asked : `collect`, the levels of detail, `startSound`), in the order of first use ; at
// the end of the scene the pass is merged into `assets/preload/<scene>.preload.json` (`learnEnd`) ; every build prepares a scene
// from its file (`addLearnedJobs` : the `start` part waited for by `prepareScene`, the `desyncStart` part read in the background,
// simple_prepare.cpp). The automatic test (`testScenes`, `--test-scenes`, `--test-new-scenes`) plays the scenes a few pictures ;
// `--check-preload` names the scenes never analysed (the final build, before its window) ; `--relearn` learns a scene again. The
// file : orosmo/assets/preload_asset.hpp ; the merge : orosmo/app/simple_learn.hpp.
#include <orosmo/app/simple_learn.hpp>

#include "simple_reload_impl.hpp"

#include <orosmo/app/application.hpp>
#include <orosmo/assets/object_open.hpp>
#include <orosmo/core/log.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <limits>
#include <set>
#include <span>
#include <sstream>
#include <system_error>

namespace oro
{

namespace as = orosmo::assets;
namespace fs = std::filesystem;
using orosmo::core::ErrorCode;
using Json = nlohmann::json;

namespace detail
{

namespace
{

using Key = std::pair<as::PreloadKind, std::string>;
Key keyOf(const LearnedItem &item) { return {item.kind, item.name}; }

std::string trim(std::string_view text)
{
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos)
        return {};
    const auto last = text.find_last_not_of(" \t\r");
    return std::string(text.substr(first, last - first + 1));
}

std::set<Key> keysOf(const LearnedScene &scene)
{
    std::set<Key> out;
    for (const std::vector<LearnedItem> *part : {&scene.start, &scene.desync})
        for (const LearnedItem &item : *part)
            out.insert(keyOf(item));
    return out;
}

} // namespace

Preload::Kind toPreloadKind(as::PreloadKind kind) noexcept { return static_cast<Preload::Kind>(kind); }
as::PreloadKind toAssetKind(Preload::Kind kind) noexcept { return static_cast<as::PreloadKind>(kind); }
static_assert(static_cast<int>(Preload::Kind::Model) == static_cast<int>(as::PreloadKind::Model) &&
                  static_cast<int>(Preload::Kind::Object) == static_cast<int>(as::PreloadKind::Object) &&
                  static_cast<int>(Preload::Kind::Group) == static_cast<int>(as::PreloadKind::Group) &&
                  static_cast<int>(Preload::Kind::Texture) == static_cast<int>(as::PreloadKind::Texture) &&
                  static_cast<int>(Preload::Kind::Sound) == static_cast<int>(as::PreloadKind::Sound),
              "the same kinds, in the same order");

// ── The merge ────────────────────────────────────────────────────────────────

LearnedMerge mergeLearned(LearnedScene &into, const LearnedScene &pass, bool relearn)
{
    LearnedMerge result;
    const std::set<Key> before = keysOf(into);
    const std::set<Key> now = keysOf(pass);
    for (const Key &key : before)
        result.dropped += now.contains(key) ? 0 : 1;
    for (const Key &key : now)
        result.added += before.contains(key) ? 0 : 1;
    result.differ = result.dropped + result.added;
    result.compared = now.size() + result.dropped;

    std::map<Key, int> copies;
    for (const std::vector<LearnedItem> *part : {&into.start, &into.desync})
        for (const LearnedItem &item : *part)
            copies[keyOf(item)] = item.copies;
    const std::string scene = into.scene.empty() ? pass.scene : into.scene;
    result.reset = relearn || (!before.empty() && result.differ * 3 > result.compared); // nothing known yet : it only adds
    into = pass;
    into.scene = scene;
    if (result.reset)
        return result;
    for (std::vector<LearnedItem> *part : {&into.start, &into.desync})
        for (LearnedItem &item : *part)
            if (const auto found = copies.find(keyOf(item)); found != copies.end())
                item.copies = std::max(item.copies, found->second);
    return result;
}

// ── The old file (API-33) ────────────────────────────────────────────────────

orosmo::core::Result<LearnedScenes> parseLegacyLearned(std::string_view text)
{
    const Json root = Json::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded() || !root.is_object())
        return orosmo::core::makeError(ErrorCode::kParse, "not a JSON object");
    const auto version = root.find("version");
    if (version == root.end() || !version->is_number_integer() || version->get<long long>() != 1)
        return orosmo::core::makeError(ErrorCode::kVersionMismatch, "\"version\" is not 1");
    const auto scenes = root.find("scenes");
    if (scenes == root.end() || !scenes->is_object())
        return orosmo::core::makeError(ErrorCode::kParse, "no \"scenes\" object");
    LearnedScenes out;
    for (const auto &[name, list] : scenes->items())
    {
        if (!list.is_array())
            return orosmo::core::makeError(ErrorCode::kParse, "scene \"" + name + "\": not a list");
        LearnedScene &scene = out[name];
        scene.scene = name;
        std::set<Key> seen;
        for (const Json &entry : list)
        {
            const auto field = [&entry](const char *key) -> const Json *
            {
                if (!entry.is_object())
                    return nullptr;
                const auto found = entry.find(key);
                return found != entry.end() ? &*found : nullptr;
            };
            const Json *kindField = field("kind");
            const Json *nameField = field("name");
            if (kindField == nullptr || !kindField->is_string() || nameField == nullptr || !nameField->is_string() ||
                nameField->get<std::string>().empty())
                return orosmo::core::makeError(ErrorCode::kParse, "scene \"" + name + "\": an item without \"kind\" or \"name\"");
            const auto kind = as::preloadKindFrom(kindField->get<std::string>());
            if (!kind)
                return orosmo::core::makeError(ErrorCode::kParse,
                                               "scene \"" + name + "\": unknown kind \"" + kindField->get<std::string>() + "\"");
            LearnedItem item{.kind = *kind, .name = nameField->get<std::string>(), .copies = 1};
            if (const Json *copies = field("copies"); copies != nullptr && copies->is_number_integer() && copies->get<long long>() >= 1 &&
                                                      copies->get<long long>() <= std::numeric_limits<int>::max())
                item.copies = static_cast<int>(copies->get<long long>());
            const Json *whenField = field("when");
            const std::string when = whenField != nullptr && whenField->is_string() ? whenField->get<std::string>() : "start";
            if (when != "start" && when != "desync" && when != "update")
                return orosmo::core::makeError(ErrorCode::kParse, "scene \"" + name + "\": unknown \"when\" of " + item.name);
            if (when == "update" || !seen.insert(keyOf(item)).second) // API-36 : what `update` used is no longer learned
                continue;
            (when == "start" ? scene.start : scene.desync).push_back(std::move(item));
        }
    }
    return out;
}

// ── The setting ──────────────────────────────────────────────────────────────

PreloadSetting parsePreloadSetting(std::string_view value)
{
    PreloadSetting setting{.learn = false, .test = false, .unknown = {}};
    std::istringstream words{std::string(value)};
    for (std::string word; words >> word;)
    {
        if (word == "learn")
            setting.learn = true;
        else if (word == "test")
            setting.test = true;
        else if (word != "off")
            setting.unknown.push_back(word);
    }
    return setting;
}

std::optional<std::string> makeVariable(const std::vector<std::string> &files, std::string_view name, std::optional<std::string> initial)
{
    std::optional<std::string> value = std::move(initial);
    for (const std::string &content : files)
    {
        std::istringstream lines(content);
        for (std::string line; std::getline(lines, line);)
        {
            if (const auto hash = line.find('#'); hash != std::string::npos)
                line.resize(hash);
            const std::string text = trim(line);
            if (text.size() <= name.size() || text.compare(0, name.size(), name) != 0)
                continue;
            const std::string after = trim(std::string_view(text).substr(name.size()));
            std::string_view op;
            for (const std::string_view candidate : {"::=", ":=", "?=", "+=", "="})
                if (after.starts_with(candidate))
                {
                    op = candidate;
                    break;
                }
            if (op.empty())
                continue; // another variable whose name starts the same, or a rule
            const std::string given = trim(std::string_view(after).substr(op.size()));
            if (op == "?=")
            {
                if (!value)
                    value = given;
            }
            else if (op == "+=")
                value = value && !value->empty() ? *value + " " + given : given;
            else
                value = given;
        }
    }
    return value;
}

// ── What a game keeps ────────────────────────────────────────────────────────

struct Learning
{
    std::optional<bool> wanted;               // `setLearnPreload`
    bool on = false;                          // decided at attach
    bool loaded = false;                      // `scenes` read at attach
    LearnedScenes scenes;                     // the files, as read or last written
    std::set<std::string, std::less<>> there; // scenes whose file was there (read or written) : gone later, deleted by hand

    // `relearn`, `relearnAll`, `--relearn` : the next pass of a scene replaces its file.
    std::set<std::string, std::less<>> relearn;
    bool relearnAll = false;
    std::set<std::string, std::less<>> relearnedAll; // with `relearnAll` : done in this run
    bool relearnAllowed = true;                      // the debug tools at attach

    struct Pass
    {
        bool open = false;
        bool started = false; // `start` and `desyncStart` done : nothing more is noted
        LearnedScene items;
    } pass;

    // The automatic test.
    int testPictures = 0; // asked (`testScenes`, `--test-scenes`)
    bool onlyNew = false; // `testNewScenes`, `--test-new-scenes`
    bool testing = false;
    std::vector<std::string> tour;
    std::size_t current = 0;
    int shown = 0;  // pictures since the scene of the tour started
    int waited = 0; // pictures it has not started yet
    bool targetStarted = false;

    bool relearning(std::string_view scene) const
    {
        return relearnAllowed && (relearn.contains(scene) || (relearnAll && !relearnedAll.contains(scene)));
    }
};

} // namespace detail

namespace
{

std::string readText(const fs::path &file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return {};
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// The file of a scene (JSON, or `.asset` when `compiled`) : what it says, or nothing (missing : `there` false) ; an error : said,
// and nothing.
std::optional<detail::LearnedScene> readSceneFile(const fs::path &file, bool compiled, std::string_view scene, bool &there)
{
    std::error_code ignored;
    there = fs::is_regular_file(file, ignored);
    if (!there)
        return std::nullopt;
    const std::string text = readText(file);
    orosmo::core::Result<detail::LearnedScene> read = orosmo::core::makeError(ErrorCode::kUnknown, "");
    if (compiled)
    {
        const auto *bytes = reinterpret_cast<const std::byte *>(text.data());
        read = as::loadPreload(std::span<const std::byte>(bytes, text.size()), file.generic_string());
        if (read && read->scene != scene)
            read = orosmo::core::makeError(ErrorCode::kParse, "compiled for scene \"" + read->scene + "\"");
    }
    else
        read = as::parsePreloadSource(text, scene);
    if (!read)
    {
        LOG_WARNING("preload: ", file.string(), ": ", read.error().message, " : ignored (learned again from nothing)");
        return std::nullopt;
    }
    return std::move(*read);
}

// As `Scene::model` and `Shape::texture` find a file : as given if it exists, else among the resources.
fs::path filePath(const orosmo::app::Application *application, const std::string &path)
{
    std::error_code ignored;
    const fs::path given(path);
    if (given.is_absolute() || fs::exists(given, ignored) || application == nullptr)
        return given;
    return application->resourcePath(given);
}

std::string joined(const std::vector<std::string> &names)
{
    std::string out;
    for (const std::string &name : names)
        out += (out.empty() ? "" : ", ") + name;
    return out;
}

// The files of `folder` with `suffix` that are those of no scene of `scenes` (by name).
template <typename Scenes> std::vector<std::string> orphansIn(const fs::path &folder, std::string_view suffix, const Scenes &scenes)
{
    std::vector<std::string> out;
    std::error_code ignored;
    if (!fs::is_directory(folder, ignored))
        return out;
    for (const fs::directory_entry &entry : fs::directory_iterator(folder, ignored))
    {
        const std::string file = as::utf8Name(entry.path());
        if (!entry.is_regular_file(ignored) || file.size() <= suffix.size() || !file.ends_with(suffix))
            continue;
        const auto scene = as::sceneOfPreloadStem(std::string_view(file).substr(0, file.size() - suffix.size()));
        if (!scene || !scenes.contains(*scene))
            out.push_back(file);
    }
    std::ranges::sort(out);
    return out;
}

// API-38 : the files named the old way (%XX, API-36) take the name of their scene, once (the builds that read the sources). A
// file of that name already there wins (the old one is left, a warning) ; a scene whose name is refused now keeps its old file.
void renameLegacyFiles(const fs::path &folder)
{
    std::error_code ignored;
    if (!fs::is_directory(folder, ignored))
        return;
    const std::string_view suffix = as::kPreloadSourceSuffix;
    std::vector<fs::path> old;
    for (const fs::directory_entry &entry : fs::directory_iterator(folder, ignored))
    {
        const std::string file = as::utf8Name(entry.path());
        if (entry.is_regular_file(ignored) && file.size() > suffix.size() && file.ends_with(suffix) && file.find('%') != std::string::npos)
            old.push_back(entry.path());
    }
    std::ranges::sort(old);
    for (const fs::path &path : old)
    {
        const std::string file = as::utf8Name(path);
        const auto scene = as::sceneOfLegacyPreloadStem(std::string_view(file).substr(0, file.size() - suffix.size()));
        if (!scene)
            continue; // not the old form : a file of no scene (said with the others)
        if (auto checked = as::checkSceneName(*scene); !checked)
        {
            LOG_WARNING("preload: ", path.string(), ": the old name (%XX, before API-38) of a scene whose name is refused now (",
                        checked.error().message, ") : not renamed");
            continue;
        }
        const fs::path renamed = folder / as::utf8Path(*scene + std::string(suffix));
        if (fs::exists(renamed, ignored))
        {
            LOG_WARNING("preload: ", path.string(), ": the old name (%XX, before API-38) of scene '", *scene, "', whose file ",
                        renamed.string(), " is there too : the new one is used ; delete the old one");
            continue;
        }
        std::error_code error;
        fs::rename(path, renamed, error);
        if (error)
            LOG_WARNING("preload: cannot rename ", path.string(), " to ", renamed.string(), " (", error.message(),
                        ") : rename it by hand (the files carry the name of their scene since API-38)");
        else
            LOG_WARNING("preload: ", path.string(), " renamed ", renamed.string(),
                        " (the files carry the name of their scene since API-38) : commit the change");
    }
}

} // namespace

// ── Game ─────────────────────────────────────────────────────────────────────

detail::Learning &Game::learning()
{
    if (!learning_)
        learning_ = std::make_shared<detail::Learning>();
    return *learning_;
}

Game &Game::setLearnPreload(bool on) noexcept
{
    learning().wanted = on;
    return *this;
}

bool Game::learnPreload() const
{
    if (learning_ && app_ != nullptr)
        return learning_->on;
    if (learning_ && learning_->wanted)
        return *learning_->wanted;
#if defined(NDEBUG)
    return false;
#else
    return true; // the project's setting is read at attach
#endif
}

Game &Game::relearn(std::string_view scene)
{
    learning().relearn.emplace(scene);
    return *this;
}

Game &Game::relearnAll()
{
    learning().relearnAll = true;
    return *this;
}

Game &Game::testScenes(int pictures)
{
    learning().testPictures = std::max(pictures, 1);
    learning().onlyNew = false;
    return *this;
}

Game &Game::testNewScenes(int pictures)
{
    learning().testPictures = std::max(pictures, 1);
    learning().onlyNew = true;
    return *this;
}

bool Game::testingScenes() const noexcept { return learning_ && learning_->testing; }

fs::path Game::learnedPreloadFile(std::string_view scene) const
{
    const bool compiled = assetFiles() == AssetFiles::Compiled;
    const std::string_view suffix = compiled ? as::kPreloadAssetSuffix : as::kPreloadSourceSuffix;
    const fs::path folder = assetDirectory() / as::kPreloadFolder;
    const std::string stem = as::preloadFileStem(scene);
    if (stem.empty()) // API-38 : a name refused (`checkSceneName`) : no file
        return {};
    fs::path file = folder / as::utf8Path(stem + std::string(suffix));
    if (compiled) // API-38 : compiled before the files took the name of their scene : the old one, until orosmo-assets runs again
    {
        std::error_code ignored;
        if (fs::path old = folder / as::utf8Path(as::legacyPreloadFileStem(scene) + std::string(suffix));
            old != file && !fs::exists(file, ignored) && fs::exists(old, ignored))
            return old;
    }
    return file;
}

orosmo::core::Result<> Game::checkSceneNames() const
{
    std::vector<std::string> names;
    for (const auto &[name, type] : factories_)
        names.push_back(name);
    return as::checkSceneNames(names);
}

Preload Game::learnedPreload(std::string_view scene) const
{
    Preload out;
    std::optional<detail::LearnedScene> read;
    if (learning_ && learning_->loaded)
    {
        if (const auto found = learning_->scenes.find(scene); found != learning_->scenes.end())
            read = found->second;
    }
    else
    {
        bool there = false;
        read = readSceneFile(learnedPreloadFile(scene), assetFiles() == AssetFiles::Compiled, scene, there);
    }
    if (read)
        for (const std::vector<detail::LearnedItem> *part : {&read->start, &read->desync})
            for (const detail::LearnedItem &item : *part)
                switch (detail::toPreloadKind(item.kind))
                {
                    case Preload::Kind::Model:
                        out.model(item.name, item.copies);
                        break;
                    case Preload::Kind::Object:
                        out.object(item.name, item.copies);
                        break;
                    case Preload::Kind::Group:
                        out.group(item.name, item.copies);
                        break;
                    case Preload::Kind::Texture:
                        out.texture(item.name);
                        break;
                    case Preload::Kind::Sound:
                        out.sound(item.name);
                        break;
                }
    return out;
}

bool Game::sceneAnalysed(std::string_view scene) const
{
    if (learning_ && learning_->loaded)
        return learning_->scenes.contains(scene);
    bool there = false;
    return readSceneFile(learnedPreloadFile(scene), assetFiles() == AssetFiles::Compiled, scene, there).has_value();
}

std::vector<std::string> Game::scenesNotAnalysed() const
{
    std::vector<std::string> out;
    for (const auto &[name, type] : factories_)
        if (!sceneAnalysed(name))
            out.push_back(name);
    return out;
}

bool Game::hasLearnedStart(std::string_view scene) const
{
    if (!learning_)
        return false;
    const auto found = learning_->scenes.find(scene);
    return found != learning_->scenes.end() && !found->second.start.empty();
}

void Game::addLearnedJobs(const std::string &scene, bool desync,
                          const std::function<void(Preload::Kind, const std::string &, int)> &job) const
{
    if (!learning_)
        return;
    const auto found = learning_->scenes.find(scene);
    if (found == learning_->scenes.end())
        return;
    const fs::path root = assetDirectory();
    const bool compiled = assetFiles() == AssetFiles::Compiled;
    for (const detail::LearnedItem &item : desync ? found->second.desync : found->second.start)
    {
        // A file gone since it was learned is not prepared : the preparation would fail for it.
        std::error_code ignored;
        bool there = true;
        const Preload::Kind kind = detail::toPreloadKind(item.kind);
        switch (kind)
        {
            case Preload::Kind::Model:
            case Preload::Kind::Texture:
                there = fs::exists(filePath(app_, item.name), ignored);
                break;
            case Preload::Kind::Sound:
                there = hasClip(soundPath(item.name)) || fs::exists(soundPath(item.name), ignored);
                break;
            case Preload::Kind::Object:
            case Preload::Kind::Group:
            {
                const auto stem = as::assetStem(item.name);
                const char *suffix = compiled ? ".asset" : kind == Preload::Kind::Object ? ".object.json" : ".group.json";
                there = stem && fs::exists(root / (*stem + suffix), ignored);
                break;
            }
        }
        if (there)
            job(kind, item.name, item.copies);
    }
}

void Game::readLearned()
{
    detail::Learning &l = learning();
    l.scenes.clear();
    l.there.clear();
    const bool compiled = assetFiles() == AssetFiles::Compiled;
    const fs::path folder = assetDirectory() / as::kPreloadFolder;
    std::error_code ignored;
    // API-36 : the old file, one for all scenes, converted once into files per scene (the builds that read the sources).
    if (const fs::path legacy = assetDirectory() / as::kLegacyPreloadFile; !compiled && fs::is_regular_file(legacy, ignored))
    {
        auto old = detail::parseLegacyLearned(readText(legacy));
        if (!old)
            LOG_WARNING("preload: ", legacy.string(), " (the old file, API-33): ", old.error().message,
                        " : not converted, ignored (delete it)");
        else
        {
            std::size_t written = 0;
            bool failed = false;
            for (const auto &[name, scene] : *old)
            {
                const std::string stem = as::preloadFileStem(name);
                if (stem.empty())
                    continue;
                const fs::path file = folder / as::utf8Path(stem + std::string(as::kPreloadSourceSuffix));
                if (fs::exists(file, ignored))
                    continue; // already a file of its own : it wins
                fs::create_directories(folder, ignored);
                std::ofstream out(file, std::ios::binary | std::ios::trunc);
                out << as::writePreloadSource(scene);
                if (!out.flush())
                {
                    failed = true;
                    LOG_WARNING("preload: cannot write ", file.string(), " : ", legacy.string(), " is kept");
                    continue;
                }
                ++written;
            }
            if (!failed)
                fs::remove(legacy, ignored);
            LOG_WARNING("preload: ", legacy.string(), " (one file for all scenes, API-33) converted into ", written, " files ",
                        folder.string(), "/<scene>", as::kPreloadSourceSuffix, " (what update used is no longer learned)",
                        failed ? std::string() : std::string(" ; the old file is removed : commit the change"));
        }
    }
    if (!compiled)
        renameLegacyFiles(folder);
    for (const auto &[name, type] : factories_)
    {
        bool there = false;
        const fs::path file = learnedPreloadFile(name);
        if (compiled && as::utf8Name(file) != as::preloadFileStem(name) + std::string(as::kPreloadAssetSuffix))
            LOG_WARNING("preload: ", file.string(), ": the old name (%XX, before API-38) of scene '", name,
                        "' : read ; run orosmo-assets "
                        "again (make assets) to compile it under its new name");
        auto read = readSceneFile(file, compiled, name, there);
        if (there)
            l.there.insert(name);
        if (read)
            l.scenes.emplace(name, std::move(*read));
    }
    // API-36 : a file of no scene (renamed or removed) : said once at the start (the builds that read the sources).
    if (!compiled)
        if (const std::vector<std::string> orphans = orphansIn(folder, as::kPreloadSourceSuffix, factories_); !orphans.empty())
            LOG_WARNING("preload: ", folder.string(), ": ", joined(orphans),
                        " : the file of no scene (renamed or removed ? rename the file : ", "the scene name followed by ",
                        as::kPreloadSourceSuffix, " ; or delete it)");
}

int Game::learnOptions()
{
    bool check = false;
    for (int i = 1; i < argc_ && argv_ != nullptr; ++i)
    {
        const std::string_view arg = argv_[i] != nullptr ? argv_[i] : "";
        check = check || arg == "--check-preload";
        if (arg == "--test-scenes")
            testScenes(detail::kDefaultTestPictures);
        else if (arg == "--test-new-scenes")
            testNewScenes(detail::kDefaultTestPictures);
        else if (arg == "--relearn" && i + 1 < argc_ && argv_[i + 1] != nullptr)
        {
            const std::string_view scene = argv_[++i];
            if (scene == "all")
                relearnAll();
            else
                relearn(scene);
        }
    }
    if (check)
    {
        if (detail::Keeper::fromLibrary(*this))
        {
            std::cout << "--check-preload: the scenes are in the game library (debug or dev build) : check the final build "
                         "(make release does)\n";
            return EXIT_SUCCESS;
        }
        const bool compiled = assetFiles() == AssetFiles::Compiled;
        const fs::path folder = assetDirectory() / as::kPreloadFolder;
        std::vector<std::string> missing;
        for (const auto &[name, type] : factories_)
        {
            bool there = false;
            if (!readSceneFile(learnedPreloadFile(name), compiled, name, there))
                missing.push_back(name);
        }
        if (missing.empty())
            std::cout << "preload: the " << factories_.size() << " scenes were analysed (" << folder.string() << ")\n";
        else
            std::cerr << "warning: preload: never analysed, no file in " << folder.string() << ": " << joined(missing)
                      << " (they will read their files when they start : play them in a debug build, or run make test-scenes)\n";
        if (const std::vector<std::string> orphans =
                orphansIn(folder, compiled ? as::kPreloadAssetSuffix : as::kPreloadSourceSuffix, factories_);
            !orphans.empty())
            std::cerr << "warning: preload: " << folder.string() << ": " << joined(orphans)
                      << " : the file of no scene (renamed or removed ?)\n";
        return EXIT_SUCCESS;
    }
    if (learning_ && learning_->testPictures > 0 && settings_.frames == 0)
        settings_.frames = std::numeric_limits<std::uint32_t>::max(); // without a window : until the test quits
    return -1;
}

void Game::learnAttach(const std::string &firstScene)
{
    detail::Learning &l = learning();
    l.pass = {};
    l.testing = false;
    l.relearnedAll.clear();
    readLearned();
    l.loaded = true;
    const bool compiled = assetFiles() == AssetFiles::Compiled;
    if (l.wanted)
        l.on = *l.wanted;
    else if (build_ == GameBuild::Final)
        l.on = false; // API-35 : the final build of the game plays : it learns nothing
    else
    {
#if defined(NDEBUG)
        l.on = false; // the engine of a final build : it learns nothing
#else
        // `OROSMO_PRELOAD` of the project (config.mk, then config.local.mk ; the environment first, as make takes it).
        const fs::path project = assetDirectory().parent_path();
        std::vector<std::string> files;
        for (const char *name : {"config.mk", "config.local.mk"})
            files.push_back(readText(project / name));
        const char *environment = std::getenv("OROSMO_PRELOAD");
        const auto value =
            detail::makeVariable(files, "OROSMO_PRELOAD", environment != nullptr ? std::optional<std::string>(environment) : std::nullopt);
        const detail::PreloadSetting setting = value ? detail::parsePreloadSetting(*value) : detail::PreloadSetting{};
        if (!setting.unknown.empty())
            LOG_WARNING("OROSMO_PRELOAD: unknown words (learn, test or off) : ", joined(setting.unknown));
        l.on = setting.learn && !compiled;
#endif
    }
    if (compiled && (l.on || !l.relearn.empty() || l.relearnAll || l.testPictures > 0))
    {
        // The compiled files are made from the sources by orosmo-assets : learning writes the sources, read by the debug builds.
        LOG_WARNING("preload: the game reads the compiled assets (", assetDirectory().string(), ") : it learns nothing (setLearnPreload, ",
                    "relearn and testScenes need the source files, AssetFiles::Sources)");
        l.on = false;
        l.relearn.clear();
        l.relearnAll = false;
        l.testPictures = 0;
    }
    // API-35's rule (as `--desync-delay`) : the build of the game (`NDEBUG` where `Game` was made), then the debug tools.
    l.relearnAllowed = build_ == GameBuild::Debug && debugToolsEnabled();
    if ((!l.relearn.empty() || l.relearnAll) && !l.relearnAllowed)
    {
        if (build_ == GameBuild::Final)
            LOG_WARNING("--relearn, Game::relearn: not in the final build of the game (make release, orosmo build --release), even with "
                        "Game::setDebugTools(true) : refused, ignored");
        else
            LOG_WARNING("--relearn, Game::relearn: the debug tools are off (Game::setDebugTools(false)) : refused, ignored");
        l.relearn.clear();
        l.relearnAll = false;
    }
    std::vector<std::string> unknown;
    for (const std::string &name : l.relearn)
        if (!factories_.contains(name))
            unknown.push_back(name);
    if (!unknown.empty())
        LOG_WARNING("--relearn, Game::relearn: no scene named ", joined(unknown), " (see addScene ; --relearn all : every scene)");
    if (l.testPictures > 0)
    {
        l.on = l.testing = true;
        l.tour.clear();
        if (!l.onlyNew || !l.there.contains(firstScene))
            l.tour.push_back(firstScene);
        for (const auto &[name, type] : factories_)
            if (name != firstScene && (!l.onlyNew || !l.there.contains(name)))
                l.tour.push_back(name);
        l.current = 0;
        l.shown = l.waited = 0;
        l.targetStarted = false;
        if (l.tour.empty())
            LOG_INFO("test-scenes: every scene was analysed already, nothing to play (make test-scenes plays them all)");
        else
            LOG_INFO("test-scenes: ", l.tour.size(), l.onlyNew ? " scenes never analysed, " : " scenes, ", l.testPictures,
                     " pictures each : ", joined(l.tour));
        return;
    }
    if (!l.on)
        return;
    if (const std::vector<std::string> missing = scenesNotAnalysed(); !missing.empty())
        LOG_WARNING("preload: never analysed, nothing learned yet for ", joined(missing), " (",
                    (assetDirectory() / as::kPreloadFolder).string(),
                    ") : they read their files when they start ; play them, or run make test-scenes");
}

void Game::learnBegin()
{
    if (!learning_ || !(learning_->on || learning_->relearning(sceneName_)))
        return;
    if (learning_->testing && learning_->onlyNew && std::ranges::find(learning_->tour, sceneName_) == learning_->tour.end())
        return; // `testNewScenes` : the scenes analysed already are not learned (the first one, played on the way)
    learning_->pass = {};
    learning_->pass.open = true;
    learning_->pass.items.scene = sceneName_;
}

void Game::learnUse(const Scene &owner, Preload::Kind kind, const std::string &name)
{
    if (!learning_ || !learning_->pass.open || &owner != scene_.get() || name.empty() || name.starts_with("asset:") || arriving_)
        return;
    detail::Learning::Pass &pass = learning_->pass;
    if (pass.started)
        return; // API-36 : `update`, `fixedUpdate`, the callbacks : not learned (only what the scene needs to start) ; API-37 :
                // `inBackground` there neither
    const bool desync = collecting_ == &owner; // `desyncStart`, or `inBackground` in `start` : read in the background

    if (kind == Preload::Kind::Sound) // a declared sound is read before `start`, always
    {
        for (const Sounds *declared : std::initializer_list<const Sounds *>{&owner.sounds_, &commonSounds_})
            for (const auto &[sound, entry] : declared->sounds_)
                if (entry.file == name)
                    return;
    }
    const as::PreloadKind assetKind = detail::toAssetKind(kind);
    for (std::vector<detail::LearnedItem> *part : {&pass.items.start, &pass.items.desync})
    {
        const auto found =
            std::ranges::find_if(*part, [&](const detail::LearnedItem &item) { return item.kind == assetKind && item.name == name; });
        if (found == part->end())
            continue;
        if (kind == Preload::Kind::Model || kind == Preload::Kind::Object || kind == Preload::Kind::Group)
            ++found->copies; // one more made by `start` or `desyncStart` : so many in advance
        return;
    }
    (desync ? pass.items.desync : pass.items.start).push_back({.kind = assetKind, .name = name, .copies = 1});
}

void Game::learnStarted()
{
    if (learning_ && learning_->pass.open && learning_->pass.items.scene == sceneName_)
        learning_->pass.started = true;
}

void Game::learnEnd()
{
    if (!learning_ || !learning_->pass.open)
        return;
    detail::Learning &l = *learning_;
    detail::Learning::Pass pass = std::exchange(l.pass, {});
    if (!scene_ || !scene_->started_)
        return; // left before its `start` : nothing was played
    const std::string scene = pass.items.scene;
    const bool relearn = l.relearning(scene);
    l.relearn.erase(scene);
    if (l.relearnAll)
        l.relearnedAll.insert(scene);
    const fs::path file =
        assetDirectory() / as::kPreloadFolder / as::utf8Path(as::preloadFileStem(scene) + std::string(as::kPreloadSourceSuffix));
    bool there = false;
    std::optional<detail::LearnedScene> known = readSceneFile(file, false, scene, there); // as it is now (another run, or by hand)
    if (!there && l.there.contains(scene))
        LOG_WARNING("preload: ", file.string(), " was deleted : learned again from this run");
    detail::LearnedScene merged = pass.items;
    if (!known)
        LOG_INFO("preload: scene '", scene, "' analysed : ", merged.start.size(), " files for start, ", merged.desync.size(),
                 " for desyncStart");
    else
    {
        merged = std::move(*known);
        const detail::LearnedMerge result = detail::mergeLearned(merged, pass.items, relearn);
        if (relearn)
            LOG_INFO("preload: scene '", scene, "' learned again (relearn) : ", merged.start.size(), " files for start, ",
                     merged.desync.size(), " for desyncStart");
        else if (result.reset)
            LOG_WARNING("preload: scene '", scene, "' changed too much (", result.differ, " of ", result.compared,
                        " files of start / desyncStart differ, more than a third) : learned again from this run");
        else if (result.added > 0 || result.dropped > 0)
            LOG_INFO("preload: scene '", scene, "' refined : ", result.added, " files added, ", result.dropped, " no longer used");
    }
    merged.scene = scene;
    const std::string text = as::writePreloadSource(merged);
    l.scenes[scene] = std::move(merged);
    l.there.insert(scene);
    if (there && readText(file) == text)
        return;
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    const fs::path written = fs::path(file).concat(".tmp");
    {
        std::ofstream out(written, std::ios::binary | std::ios::trunc);
        out << text;
        if (!out.flush())
        {
            LOG_WARNING("preload: cannot write ", written.string(), " : what was learned is kept for this run only");
            return;
        }
    }
    fs::rename(written, file, error);
    if (error)
        LOG_WARNING("preload: cannot write ", file.string(), " : ", error.message());
}

void Game::learnFrame()
{
    if (!learning_ || !learning_->testing || app_ == nullptr)
        return;
    detail::Learning &l = *learning_;
    if (l.tour.empty()) // nothing to play (`testNewScenes`)
    {
        l.testing = false;
        l.testPictures = 0;
        app_->quit();
        return;
    }
    if (l.current == 0 && l.waited == 0 && !l.targetStarted && sceneName_ != l.tour[0] && nextScene_.empty())
    {
        nextScene_ = l.tour[0]; // `testNewScenes` : the first scene of `run` was analysed already
        nextChange_ = {.whileLoading = WhileLoading::Stay, .loadingScene = {}};
        nextPrepare_ = false;
    }
    if (!l.targetStarted && sceneName_ == l.tour[l.current] && scene_ && scene_->started_)
        l.targetStarted = true;
    if (l.targetStarted)
        ++l.shown;
    else
        ++l.waited;
    const int patience = l.testPictures * 10 + 600; // a scene waiting for its preparation
    if (l.shown < l.testPictures && l.waited < patience)
        return;
    if (!l.targetStarted)
        LOG_WARNING("test-scenes: '", l.tour[l.current], "' did not start in ", patience, " pictures : skipped");
    if (l.current + 1 < l.tour.size())
    {
        ++l.current;
        l.shown = l.waited = 0;
        l.targetStarted = false;
        nextScene_ = l.tour[l.current];
        nextChange_ = {.whileLoading = WhileLoading::Stay, .loadingScene = {}}; // no loading scene : the next one at once
        nextPrepare_ = false;
        return;
    }
    learnEnd(); // the last one : its pass now
    l.testing = false;
    l.testPictures = 0;
    LOG_INFO("test-scenes: done, ", l.scenes.size(), " scenes in ", (assetDirectory() / as::kPreloadFolder).string());
    app_->quit();
}

} // namespace oro
