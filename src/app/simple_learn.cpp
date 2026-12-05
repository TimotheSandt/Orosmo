// API-33 : the preload learned by playing. A debug or dev build notes what each scene loads (`Game::learnUse`, called where a
// file is asked : `collect`, the levels of detail, `startSound`), in the order of first use ; at the end of the scene the pass is
// merged into `assets/preload.learned.json` (`learnEnd`) ; every build prepares a scene from that file (`addLearnedJobs`, read by
// `prepareScene`). The automatic test (`testScenes`, `--test-scenes`) plays every scene a few pictures ; `--check-preload` names
// the scenes never analysed (the final build, before its window). The file and its merge : orosmo/app/simple_learn.hpp.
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

// ── The file ─────────────────────────────────────────────────────────────────

namespace
{

constexpr std::pair<Preload::Kind, const char *> kKinds[] = {
    {Preload::Kind::Model, "model"}, {Preload::Kind::Object, "object"}, {Preload::Kind::Group, "group"},
    {Preload::Kind::Texture, "texture"}, {Preload::Kind::Sound, "sound"},
};
constexpr std::pair<LearnedWhen, const char *> kWhens[] = {
    {LearnedWhen::Start, "start"}, {LearnedWhen::Desync, "desync"}, {LearnedWhen::Update, "update"}};

std::string quoted(const std::string &text)
{
    return Json(text).dump(-1, ' ', false, Json::error_handler_t::replace);
}

using Key = std::pair<Preload::Kind, std::string>;
Key keyOf(const LearnedItem &item) { return {item.kind, item.name}; }

bool early(LearnedWhen when) noexcept { return when != LearnedWhen::Update; }

std::string trim(std::string_view text)
{
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos)
        return {};
    const auto last = text.find_last_not_of(" \t\r");
    return std::string(text.substr(first, last - first + 1));
}

} // namespace

const char *learnedKindName(Preload::Kind kind) noexcept
{
    for (const auto &[k, name] : kKinds)
        if (k == kind)
            return name;
    return "model";
}

const char *learnedWhenName(LearnedWhen when) noexcept
{
    for (const auto &[w, name] : kWhens)
        if (w == when)
            return name;
    return "start";
}

std::string writeLearned(const LearnedScenes &scenes)
{
    std::string out = "{\n  \"version\": " + std::to_string(kLearnedVersion) +
                      ",\n  \"about\": \"What each scene loads, learned by playing it in a debug build (Orosmo, API-33): the game "
                      "prepares a scene from it, in this order. Rewritten by the debug builds and make test-scenes; delete it to "
                      "learn again from nothing.\",\n  \"scenes\": {";
    bool firstScene = true;
    for (const auto &[scene, items] : scenes)
    {
        out += firstScene ? "\n" : ",\n";
        firstScene = false;
        out += "    " + quoted(scene) + ": [";
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            const LearnedItem &item = items[i];
            out += i == 0 ? "\n" : ",\n";
            out += std::string("      {\"kind\": \"") + learnedKindName(item.kind) + "\", \"name\": " + quoted(item.name) +
                   ", \"copies\": " + std::to_string(std::max(item.copies, 1)) + ", \"when\": \"" + learnedWhenName(item.when) + "\"}";
        }
        out += items.empty() ? "]" : "\n    ]";
    }
    out += firstScene ? "}\n}\n" : "\n  }\n}\n";
    return out;
}

orosmo::core::Result<LearnedScenes> parseLearned(std::string_view text)
{
    const Json root = Json::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded() || !root.is_object())
        return orosmo::core::makeError(ErrorCode::kParse, "not a JSON object");
    const auto version = root.find("version");
    if (version == root.end() || !version->is_number_integer() || version->get<int>() != kLearnedVersion)
        return orosmo::core::makeError(ErrorCode::kVersionMismatch, "\"version\" is not " + std::to_string(kLearnedVersion));
    const auto scenes = root.find("scenes");
    if (scenes == root.end() || !scenes->is_object())
        return orosmo::core::makeError(ErrorCode::kParse, "no \"scenes\" object");
    LearnedScenes out;
    for (const auto &[scene, list] : scenes->items())
    {
        if (!list.is_array())
            return orosmo::core::makeError(ErrorCode::kParse, "scene \"" + scene + "\": not a list");
        std::vector<LearnedItem> &items = out[scene];
        std::set<Key> seen;
        for (const Json &entry : list)
        {
            const auto field = [&](const char *name) -> const Json * {
                const auto found = entry.is_object() ? entry.find(name) : entry.end();
                return entry.is_object() && found != entry.end() ? &*found : nullptr;
            };
            const Json *kind = field("kind");
            const Json *name = field("name");
            const Json *copies = field("copies");
            const Json *when = field("when");
            if (kind == nullptr || !kind->is_string() || name == nullptr || !name->is_string() || name->get<std::string>().empty())
                return orosmo::core::makeError(ErrorCode::kParse, "scene \"" + scene + "\": an item without \"kind\" or \"name\"");
            LearnedItem item;
            item.name = name->get<std::string>();
            const std::string kindText = kind->get<std::string>();
            const auto k = std::ranges::find(kKinds, kindText, [](const auto &pair) { return std::string_view(pair.second); });
            if (k == std::end(kKinds))
                return orosmo::core::makeError(ErrorCode::kParse, "scene \"" + scene + "\": unknown kind \"" + kindText + "\"");
            item.kind = k->first;
            if (copies != nullptr)
            {
                if (!copies->is_number_integer() || copies->get<long long>() < 1 || copies->get<long long>() > std::numeric_limits<int>::max())
                    return orosmo::core::makeError(ErrorCode::kParse, "scene \"" + scene + "\": \"copies\" of " + item.name + " is not a whole number from 1");
                item.copies = static_cast<int>(copies->get<long long>());
            }
            if (when != nullptr)
            {
                const std::string whenText = when->is_string() ? when->get<std::string>() : std::string();
                const auto w = std::ranges::find(kWhens, whenText, [](const auto &pair) { return std::string_view(pair.second); });
                if (w == std::end(kWhens))
                    return orosmo::core::makeError(ErrorCode::kParse, "scene \"" + scene + "\": unknown \"when\" of " + item.name);
                item.when = w->first;
            }
            if (seen.insert(keyOf(item)).second) // listed twice by hand : once
                items.push_back(std::move(item));
        }
    }
    return out;
}

// ── The merge ────────────────────────────────────────────────────────────────

LearnedMerge mergeLearned(std::vector<LearnedItem> &into, const std::vector<LearnedItem> &pass,
                          const std::function<bool(const LearnedItem &)> &exists)
{
    LearnedMerge result;
    std::set<Key> before;
    std::set<Key> now;
    std::set<Key> known;
    for (const LearnedItem &item : into)
    {
        known.insert(keyOf(item));
        if (early(item.when))
            before.insert(keyOf(item));
    }
    for (const LearnedItem &item : pass)
        if (early(item.when))
            now.insert(keyOf(item));
    for (const Key &key : before)
        result.differ += now.contains(key) ? 0 : 1;
    for (const Key &key : now)
    {
        result.differ += before.contains(key) ? 0 : 1;
        result.compared += 1;
    }
    for (const Key &key : before)
        result.compared += now.contains(key) ? 0 : 1;
    for (const LearnedItem &item : pass)
        result.added += known.contains(keyOf(item)) ? 0 : 1;

    if (!before.empty() && result.differ * 2 > result.compared) // nothing of the start known yet : it only adds
    {
        result.reset = true;
        result.added = pass.size();
        into = pass;
        std::ranges::stable_sort(into, {}, &LearnedItem::when);
        return result;
    }

    std::vector<LearnedItem> merged;
    for (const LearnedWhen when : {LearnedWhen::Start, LearnedWhen::Desync}) // as this pass did them : every pass does them all
        for (const LearnedItem &item : pass)
            if (item.when == when)
                merged.push_back(item);
    // The rest : what the file knew (no longer at the start : later), with what this pass used later for the first time.
    std::vector<LearnedItem> rest;
    std::set<Key> seen;
    for (const LearnedItem &item : pass)
        seen.insert(keyOf(item));
    for (LearnedItem item : into)
    {
        if (now.contains(keyOf(item)))
            continue;
        if (!seen.contains(keyOf(item)) && exists && !exists(item))
        {
            ++result.pruned;
            continue;
        }
        item.when = LearnedWhen::Update;
        rest.push_back(std::move(item));
    }
    std::size_t at = 0; // where the next new item goes : after the one this pass used just before it
    for (const LearnedItem &item : pass)
    {
        if (early(item.when))
        {
            at = 0; // after the items of the start : at the head of the rest
            continue;
        }
        const auto found = std::ranges::find(rest, keyOf(item), keyOf);
        if (found != rest.end())
        {
            found->copies = std::max(found->copies, item.copies);
            at = static_cast<std::size_t>(std::distance(rest.begin(), found)) + 1;
            continue;
        }
        rest.insert(rest.begin() + static_cast<std::ptrdiff_t>(at), item);
        ++at;
    }
    merged.insert(merged.end(), std::make_move_iterator(rest.begin()), std::make_move_iterator(rest.end()));
    into = std::move(merged);
    return result;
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
    std::optional<bool> wanted; // `setLearnPreload`
    bool on = false;            // decided at attach
    bool loaded = false;        // `scenes` read at attach
    bool fileSeen = false;      // the file was there (read or written) : gone later, it was deleted by hand
    LearnedScenes scenes;       // the file, as read or last written

    struct Pass
    {
        bool open = false;
        std::string scene;
        std::vector<LearnedItem> items;
        int updates = 0; // `update` calls of the scene so far
    } pass;

    // The automatic test.
    int testPictures = 0; // asked (`testScenes`, `--test-scenes`)
    bool testing = false;
    std::vector<std::string> tour;
    std::size_t current = 0;
    int shown = 0;  // pictures since the scene of the tour started
    int waited = 0; // pictures it has not started yet
    bool targetStarted = false;
};

} // namespace detail

namespace
{

// The learned file : its scenes, or nothing (missing) ; an error : said, and nothing.
detail::LearnedScenes readLearnedFile(const fs::path &file, bool &there)
{
    std::error_code ignored;
    there = fs::is_regular_file(file, ignored);
    if (!there)
        return {};
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    auto parsed = detail::parseLearned(text.str());
    if (!parsed)
    {
        LOG_WARNING("preload: ", file.string(), ": ", parsed.error().message, " : ignored (learned again from nothing)");
        return {};
    }
    return std::move(*parsed);
}

std::string readText(const fs::path &file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return {};
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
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

Game &Game::testScenes(int pictures)
{
    learning().testPictures = std::max(pictures, 1);
    return *this;
}

bool Game::testingScenes() const noexcept { return learning_ && learning_->testing; }

fs::path Game::learnedPreloadFile() const { return assetDirectory() / std::string(detail::kLearnedFileName); }

Preload Game::learnedPreload(std::string_view scene) const
{
    Preload out;
    bool there = false;
    const detail::LearnedScenes read = learning_ && learning_->loaded ? detail::LearnedScenes{} : readLearnedFile(learnedPreloadFile(), there);
    const detail::LearnedScenes &scenes = learning_ && learning_->loaded ? learning_->scenes : read;
    if (const auto found = scenes.find(scene); found != scenes.end())
        for (const detail::LearnedItem &item : found->second)
            switch (item.kind)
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
    return readLearnedFile(learnedPreloadFile(), there).contains(scene);
}

std::vector<std::string> Game::scenesNotAnalysed() const
{
    std::vector<std::string> out;
    bool there = false;
    const detail::LearnedScenes read = learning_ && learning_->loaded ? detail::LearnedScenes{} : readLearnedFile(learnedPreloadFile(), there);
    const detail::LearnedScenes &scenes = learning_ && learning_->loaded ? learning_->scenes : read;
    for (const auto &[name, type] : factories_)
        if (!scenes.contains(name))
            out.push_back(name);
    return out;
}

bool Game::hasLearned(std::string_view scene) const
{
    if (!learning_)
        return false;
    const auto found = learning_->scenes.find(scene);
    return found != learning_->scenes.end() && !found->second.empty();
}

void Game::addLearnedJobs(const std::string &scene, const std::function<void(Preload::Kind, const std::string &, int)> &job) const
{
    if (!learning_)
        return;
    const auto found = learning_->scenes.find(scene);
    if (found == learning_->scenes.end())
        return;
    const fs::path root = assetDirectory();
    const bool compiled = assetFiles() == AssetFiles::Compiled;
    for (const detail::LearnedItem &item : found->second)
    {
        // A file gone since it was learned is not prepared : the preparation would fail for it.
        std::error_code ignored;
        bool there = true;
        switch (item.kind)
        {
        case Preload::Kind::Model:
        case Preload::Kind::Texture:
            there = fs::exists(filePath(app_, item.name), ignored);
            break;
        case Preload::Kind::Sound:
            there = hasClip(soundPath(item.name)) || fs::exists(soundPath(item.name), ignored);
            break;
        case Preload::Kind::Object:
        case Preload::Kind::Group: {
            const auto stem = as::assetStem(item.name);
            const char *suffix = compiled ? ".asset" : item.kind == Preload::Kind::Object ? ".object.json" : ".group.json";
            there = stem && fs::exists(root / (*stem + suffix), ignored);
            break;
        }
        }
        if (there)
            job(item.kind, item.name, item.copies);
    }
}

int Game::learnOptions()
{
    bool check = false;
    bool test = false;
    for (int i = 1; i < argc_ && argv_ != nullptr; ++i)
    {
        const std::string_view arg = argv_[i] != nullptr ? argv_[i] : "";
        check = check || arg == "--check-preload";
        test = test || arg == "--test-scenes";
    }
    if (check)
    {
        const fs::path file = learnedPreloadFile();
        if (detail::Keeper::fromLibrary(*this))
        {
            std::cout << "--check-preload: the scenes are in the game library (debug or dev build) : check the final build "
                         "(make release does)\n";
            return EXIT_SUCCESS;
        }
        bool there = false;
        const detail::LearnedScenes scenes = readLearnedFile(file, there);
        std::vector<std::string> missing;
        for (const auto &[name, type] : factories_)
            if (!scenes.contains(name))
                missing.push_back(name);
        if (missing.empty())
            std::cout << "preload: the " << factories_.size() << " scenes were analysed (" << file.string() << ")\n";
        else
            std::cerr << "warning: preload: never analysed, " << (there ? "not in " + file.string() : "no file " + file.string())
                      << ": " << joined(missing) << " (they will read their files when they start : play them in a debug "
                      << "build, or run make test-scenes)\n";
        return EXIT_SUCCESS;
    }
    if (test)
    {
        testScenes(detail::kDefaultTestPictures);
        if (settings_.frames == 0)
            settings_.frames = std::numeric_limits<std::uint32_t>::max(); // without a window : until the test quits
    }
    return -1;
}

void Game::learnAttach(const std::string &firstScene)
{
    detail::Learning &l = learning();
    l.pass = {};
    l.testing = false;
    bool there = false;
    l.scenes = readLearnedFile(learnedPreloadFile(), there);
    l.loaded = true;
    l.fileSeen = there;
    if (l.wanted)
        l.on = *l.wanted;
    else
    {
#if defined(NDEBUG)
        l.on = false; // the final build plays : it learns nothing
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
        l.on = setting.learn;
#endif
    }
    if (l.testPictures > 0)
    {
        l.on = l.testing = true;
        l.tour = {firstScene};
        for (const auto &[name, type] : factories_)
            if (name != firstScene)
                l.tour.push_back(name);
        l.current = 0;
        l.shown = l.waited = 0;
        l.targetStarted = false;
        LOG_INFO("test-scenes: ", l.tour.size(), " scenes, ", l.testPictures, " pictures each : ", joined(l.tour));
        return;
    }
    if (!l.on)
        return;
    if (const std::vector<std::string> missing = scenesNotAnalysed(); !missing.empty())
        LOG_WARNING("preload: never analysed, nothing learned yet for ", joined(missing), " (", learnedPreloadFile().string(),
                    ") : they read their files when they start ; play them, or run make test-scenes");
}

void Game::learnBegin()
{
    if (!learning_ || !learning_->on)
        return;
    learning_->pass = {};
    learning_->pass.open = true;
    learning_->pass.scene = sceneName_;
}

void Game::learnUse(const Scene &owner, Preload::Kind kind, const std::string &name)
{
    if (!learning_ || !learning_->pass.open || &owner != scene_.get() || name.empty() || name.starts_with("asset:"))
        return;
    detail::Learning::Pass &pass = learning_->pass;
    if (kind == Preload::Kind::Sound) // a declared sound is read before `start`, always
    {
        for (const Sounds *declared : std::initializer_list<const Sounds *>{&owner.sounds_, &commonSounds_})
            for (const auto &[sound, entry] : declared->sounds_)
                if (entry.file == name)
                    return;
    }
    const detail::LearnedWhen when = collecting_ == &owner ? detail::LearnedWhen::Desync
                                     : pass.updates == 0   ? detail::LearnedWhen::Start
                                                           : detail::LearnedWhen::Update;
    const auto found = std::ranges::find_if(pass.items, [&](const detail::LearnedItem &item) { return item.kind == kind && item.name == name; });
    if (found == pass.items.end())
    {
        pass.items.push_back({.kind = kind, .name = name, .copies = 1, .when = when});
        return;
    }
    const bool counted = kind == Preload::Kind::Model || kind == Preload::Kind::Object || kind == Preload::Kind::Group;
    if (counted && when != detail::LearnedWhen::Update && !arriving_)
        ++found->copies; // made before the first `update` : so many in advance
}

void Game::learnUpdated()
{
    if (learning_ && learning_->pass.open && learning_->pass.scene == sceneName_)
        ++learning_->pass.updates;
}

void Game::learnEnd()
{
    if (!learning_ || !learning_->pass.open)
        return;
    detail::Learning &l = *learning_;
    detail::Learning::Pass pass = std::exchange(l.pass, {});
    if (!scene_ || !scene_->started_)
        return; // left before its `start` : nothing was played
    const fs::path file = learnedPreloadFile();
    bool there = false;
    detail::LearnedScenes scenes = readLearnedFile(file, there); // the file as it is now (another run, or edited by hand)
    if (!there && l.fileSeen)
        LOG_WARNING("preload: ", file.string(), " was deleted : learned again from this run");
    const auto exists = [this, &file](const detail::LearnedItem &item) {
        std::error_code ignored;
        switch (item.kind)
        {
        case Preload::Kind::Model:
        case Preload::Kind::Texture:
            return fs::exists(filePath(app_, item.name), ignored);
        case Preload::Kind::Sound:
            return fs::exists(soundPath(item.name), ignored);
        case Preload::Kind::Object:
        case Preload::Kind::Group: {
            const auto stem = as::assetStem(item.name);
            const fs::path root = file.parent_path();
            return stem && (fs::exists(root / (*stem + ".asset"), ignored) ||
                            fs::exists(root / (*stem + (item.kind == Preload::Kind::Object ? ".object.json" : ".group.json")), ignored));
        }
        }
        return true;
    };
    const auto known = scenes.find(pass.scene);
    if (known == scenes.end())
    {
        std::vector<detail::LearnedItem> items = std::move(pass.items);
        std::ranges::stable_sort(items, {}, &detail::LearnedItem::when);
        LOG_INFO("preload: scene '", pass.scene, "' analysed : ", items.size(), " files learned");
        scenes.emplace(pass.scene, std::move(items));
    }
    else
    {
        const detail::LearnedMerge merged = detail::mergeLearned(known->second, pass.items, exists);
        if (merged.reset)
            LOG_WARNING("preload: scene '", pass.scene, "' changed too much (", merged.differ, " of ", merged.compared,
                        " files of start / desyncStart differ) : learned again from this run");
        else if (merged.added > 0 || merged.pruned > 0)
            LOG_INFO("preload: scene '", pass.scene, "' refined : ", merged.added, " files added, ", merged.pruned, " gone");
    }
    const std::string text = detail::writeLearned(scenes);
    l.scenes = std::move(scenes);
    l.fileSeen = true;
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
    LOG_INFO("test-scenes: done, ", l.scenes.size(), " scenes in ", learnedPreloadFile().string());
    app_->quit();
}

} // namespace oro
