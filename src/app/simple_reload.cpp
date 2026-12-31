// Scenes reloaded while the game runs (API-29, orosmo/app/simple_reload.hpp), engine side, in every build : the room given to a
// scene, the values kept from one version of its code to the next, the list of each version of the game library, the options
// and the notifications. What runs `make` and loads libraries is in simple_reload_dev.cpp, reached only from `projectScenes` in
// the debug and dev builds (the final build links none of it : GAME-07).
//
// One rule above all : nothing of an old version is used with the layout of a new one. The values go through `Keep` (by name,
// converted, or left to their default) ; the object is built again by the new code, in the same place when a view points into
// it ; what the engine keeps of the scene (objects, meshes, handles, layer) is the engine's and moves as it is. Every version
// whose code made something still alive stays loaded until the game is destroyed (`Reloading::retained`).
#include "simple_reload_impl.hpp"

#include <orosmo/app/game_module.hpp>
#include <orosmo/app/view_host.hpp>
#include <orosmo/assets/preload_asset.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/ui/layout.hpp>
#include <orosmo/ui/menus.hpp>
#include <orosmo/ui/ui.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <functional>
#include <iostream>
#include <limits>
#include <new>
#include <optional>
#include <set>
#include <sstream>
#include <utility>

namespace oro
{
namespace app = orosmo::app;

// ── The room of a scene ──────────────────────────────────────────────────────
// Half again its size, so that the next version of its code (a few more fields) is built in the same place : the views that point
// to its fields go on. The capacity is written just before the object.
namespace
{
struct Room
{
    std::size_t capacity = 0;
    std::size_t align = 0;
};
constexpr std::size_t kHeader = alignof(std::max_align_t) > 2 * sizeof(std::size_t) ? alignof(std::max_align_t) : 2 * sizeof(std::size_t);

std::size_t headerOf(std::size_t align) noexcept { return std::max(align, kHeader); }

void *allocate(std::size_t size, std::size_t align)
{
    align = std::max(align, alignof(std::max_align_t));
    std::size_t capacity = size + std::max<std::size_t>(size / 2, 256);
    capacity = (capacity + align - 1) / align * align;
    auto *block = static_cast<std::byte *>(::operator new(headerOf(align) + capacity, std::align_val_t(align)));
    std::byte *object = block + headerOf(align);
    const Room room{capacity, align};
    std::memcpy(object - sizeof(Room), &room, sizeof(Room));
    return object;
}

Room roomOf(const void *object) noexcept
{
    Room room;
    std::memcpy(&room, static_cast<const std::byte *>(object) - sizeof(Room), sizeof(Room));
    return room;
}

void freeRoom(void *object) noexcept
{
    if (object == nullptr)
        return;
    const Room room = roomOf(object);
    ::operator delete(static_cast<std::byte *>(object) - headerOf(room.align), std::align_val_t(room.align));
}
} // namespace

void *Scene::operator new(std::size_t size) { return allocate(size, alignof(std::max_align_t)); }
void *Scene::operator new(std::size_t size, std::align_val_t align) { return allocate(size, static_cast<std::size_t>(align)); }
void Scene::operator delete(void *object) noexcept { freeRoom(object); }
void Scene::operator delete(void *object, std::align_val_t) noexcept { freeRoom(object); }

// ── Values by the name of their type (data<T>, publish / read) ───────────────
std::shared_ptr<const void> &Board::slot(detail::TypeKeyView key)
{
    if (const auto found = values_.find(key); found != values_.end())
        return found->second;
    return values_.emplace(detail::TypeKey{std::string(key.name), key.size}, nullptr).first->second;
}

std::shared_ptr<void> &Game::dataSlot(detail::TypeKeyView key)
{
    if (const auto found = data_.find(key); found != data_.end())
        return found->second;
    // Another size under the same name : the type changed since the other value was made (a reloaded scene, a program not rebuilt).
    // A value of its own : never the old one read with the new layout.
    for (const auto &[other, value] : data_)
        if (other.name == key.name)
        {
            LOG_WARNING("data<T>: the type " + std::string(key.name) + " changed size (" + std::to_string(other.size) + " -> " +
                        std::to_string(key.size) +
                        " bytes) : a new value of its own, the other one is not shared (rebuild and restart "
                        "the program to share it again)");
            break;
        }
    return data_.emplace(detail::TypeKey{std::string(key.name), key.size}, nullptr).first->second;
}

namespace detail
{

// ── Values kept ──────────────────────────────────────────────────────────────
struct KeepNode
{
    enum class Kind : std::uint8_t
    {
        Bool,
        Int,
        UInt,
        Real,
        Text,
        Numbers,
        Entity,
        Group,
        Compute, // API-42 : handles of the engine, kept as they are
        GpuBuffer,
        GpuImage,
        Effect,
        List,
        Struct,
    };
    Kind kind = Kind::Struct;
    std::string name;
    bool flag = false;
    std::int64_t integer = 0;
    std::uint64_t natural = 0;
    double real = 0.0;
    std::string text; // a text ; the type of a struct
    std::vector<double> numbers;
    oro::Entity entity{};
    oro::Group group{};
    oro::Compute compute{};
    oro::GpuBuffer buffer{};
    oro::GpuImage image{};
    oro::Effect effect{};
    std::vector<KeepNode> children; // fields of a struct, items of a list
};

// A field of the scene itself (not of a struct it holds) : where it is, to compare two versions.
struct KeptField
{
    std::string name;
    std::size_t offset = 0;
    std::string type;
    std::size_t size = 0;
};

struct KeepState
{
    struct Level
    {
        KeepNode *node = nullptr;
        std::size_t next = 0; // reading a list : the next item
    };
    bool saving = true;
    const std::byte *base = nullptr;
    KeepNode root{};
    std::vector<Level> levels;
    std::vector<KeptField> layout;
    std::vector<std::string> path;           // names, for the messages
    std::set<std::string, std::less<>> seen; // fields of the scene itself named by the code reading back
    std::vector<std::string> messages;

    explicit KeepState(bool save) : saving(save) { levels.push_back({&root, 0}); }

    std::string where(std::string_view name) const
    {
        std::string out;
        for (const std::string &part : path)
            if (!part.empty())
                out += part + ".";
        return out + (name.empty() ? std::string("[item]") : std::string(name));
    }
    KeepNode &add(std::string_view name, KeepNode::Kind kind)
    {
        KeepNode &node = levels.back().node->children.emplace_back();
        node.kind = kind;
        node.name = name;
        return node;
    }
    // Reading back : the value of that name (an item of a list when the name is empty) ; null and a message when there is none.
    const KeepNode *find(std::string_view name)
    {
        Level &level = levels.back();
        if (name.empty())
        {
            if (level.next < level.node->children.size())
                return &level.node->children[level.next++];
            return nullptr;
        }
        for (const KeepNode &child : level.node->children)
            if (child.name == name)
                return &child;
        messages.push_back(where(name) + ": new, its default value");
        return nullptr;
    }
    void changed(std::string_view name) { messages.push_back(where(name) + ": its type changed, its default value"); }
};

} // namespace detail

using Kind = detail::KeepNode::Kind;

bool Keep::saving() const noexcept { return state_->saving; }
void Keep::setBase(const void *object) noexcept { state_->base = static_cast<const std::byte *>(object); }

void Keep::top(std::string_view name, const void *address, const char *type, std::size_t size)
{
    detail::KeepState &s = *state_;
    if (s.levels.size() != 1 || s.base == nullptr)
        return;
    const auto *at = static_cast<const std::byte *>(address);
    s.layout.push_back({std::string(name), static_cast<std::size_t>(at - s.base), type, size});
    s.seen.insert(std::string(name));
}

bool Keep::io(std::string_view name, bool &value)
{
    detail::KeepState &s = *state_;
    if (s.saving)
    {
        s.add(name, Kind::Bool).flag = value;
        return true;
    }
    const detail::KeepNode *node = s.find(name);
    if (node == nullptr)
        return false;
    if (node->kind != Kind::Bool)
    {
        s.changed(name);
        return false;
    }
    value = node->flag;
    return true;
}

bool Keep::io(std::string_view name, std::int64_t &value)
{
    detail::KeepState &s = *state_;
    if (s.saving)
    {
        s.add(name, Kind::Int).integer = value;
        return true;
    }
    const detail::KeepNode *node = s.find(name);
    if (node == nullptr)
        return false;
    switch (node->kind)
    {
        case Kind::Int:
            value = node->integer;
            return true;
        case Kind::UInt:
            if (std::in_range<std::int64_t>(node->natural))
            {
                value = static_cast<std::int64_t>(node->natural);
                return true;
            }
            outOfRange(name);
            return false;
        case Kind::Real:
            if (std::isfinite(node->real) && node->real >= -9.2e18 && node->real <= 9.2e18)
            {
                value = std::llround(node->real);
                return true;
            }
            outOfRange(name);
            return false;
        default:
            s.changed(name);
            return false;
    }
}

bool Keep::io(std::string_view name, std::uint64_t &value)
{
    detail::KeepState &s = *state_;
    if (s.saving)
    {
        s.add(name, Kind::UInt).natural = value;
        return true;
    }
    const detail::KeepNode *node = s.find(name);
    if (node == nullptr)
        return false;
    switch (node->kind)
    {
        case Kind::UInt:
            value = node->natural;
            return true;
        case Kind::Int:
            if (node->integer >= 0)
            {
                value = static_cast<std::uint64_t>(node->integer);
                return true;
            }
            outOfRange(name);
            return false;
        case Kind::Real:
            if (std::isfinite(node->real) && node->real >= 0.0 && node->real <= 1.8e19)
            {
                value = static_cast<std::uint64_t>(std::llround(std::min(node->real, 9.2e18)));
                return true;
            }
            outOfRange(name);
            return false;
        default:
            s.changed(name);
            return false;
    }
}

bool Keep::io(std::string_view name, double &value)
{
    detail::KeepState &s = *state_;
    if (s.saving)
    {
        s.add(name, Kind::Real).real = value;
        return true;
    }
    const detail::KeepNode *node = s.find(name);
    if (node == nullptr)
        return false;
    switch (node->kind)
    {
        case Kind::Real:
            value = node->real;
            return true;
        case Kind::Int:
            value = static_cast<double>(node->integer);
            return true;
        case Kind::UInt:
            value = static_cast<double>(node->natural);
            return true;
        default:
            s.changed(name);
            return false;
    }
}

bool Keep::io(std::string_view name, std::string &value)
{
    detail::KeepState &s = *state_;
    if (s.saving)
    {
        s.add(name, Kind::Text).text = value;
        return true;
    }
    const detail::KeepNode *node = s.find(name);
    if (node == nullptr)
        return false;
    if (node->kind != Kind::Text)
    {
        s.changed(name);
        return false;
    }
    value = node->text;
    return true;
}

bool Keep::io(std::string_view name, double *numbers, std::size_t count)
{
    detail::KeepState &s = *state_;
    if (s.saving)
    {
        s.add(name, Kind::Numbers).numbers.assign(numbers, numbers + count);
        return true;
    }
    const detail::KeepNode *node = s.find(name);
    if (node == nullptr)
        return false;
    if (node->kind != Kind::Numbers || node->numbers.size() != count)
    {
        s.changed(name);
        return false;
    }
    std::copy(node->numbers.begin(), node->numbers.end(), numbers);
    return true;
}

bool Keep::io(std::string_view name, Entity &value)
{
    detail::KeepState &s = *state_;
    if (s.saving)
    {
        s.add(name, Kind::Entity).entity = value;
        return true;
    }
    const detail::KeepNode *node = s.find(name);
    if (node == nullptr)
        return false;
    if (node->kind != Kind::Entity)
    {
        s.changed(name);
        return false;
    }
    value = node->entity; // a handle of the engine : its scene (link and serial) is the same after the reload
    return true;
}

bool Keep::io(std::string_view name, Group &value)
{
    detail::KeepState &s = *state_;
    if (s.saving)
    {
        s.add(name, Kind::Group).group = value;
        return true;
    }
    const detail::KeepNode *node = s.find(name);
    if (node == nullptr)
        return false;
    if (node->kind != Kind::Group)
    {
        s.changed(name);
        return false;
    }
    value = node->group;
    return true;
}

// API-42 : a program, buffer, image or effect is a handle of the engine (its state lives in the engine, not in the game library) :
// the new code goes on with the same one ; the scene keeps its serial, so nothing of it was freed.
namespace
{
template <class T> bool keepHandle(detail::KeepState &s, std::string_view name, T &value, Kind kind, T detail::KeepNode::*member)
{
    if (s.saving)
    {
        s.add(name, kind).*member = value;
        return true;
    }
    const detail::KeepNode *node = s.find(name);
    if (node == nullptr)
        return false;
    if (node->kind != kind)
    {
        s.changed(name);
        return false;
    }
    value = node->*member;
    return true;
}
} // namespace

bool Keep::io(std::string_view name, Compute &value) { return keepHandle(*state_, name, value, Kind::Compute, &detail::KeepNode::compute); }
bool Keep::io(std::string_view name, GpuBuffer &value)
{
    return keepHandle(*state_, name, value, Kind::GpuBuffer, &detail::KeepNode::buffer);
}
bool Keep::io(std::string_view name, GpuImage &value) { return keepHandle(*state_, name, value, Kind::GpuImage, &detail::KeepNode::image); }
bool Keep::io(std::string_view name, Effect &value) { return keepHandle(*state_, name, value, Kind::Effect, &detail::KeepNode::effect); }

bool Keep::beginList(std::string_view name, std::size_t &count)
{
    detail::KeepState &s = *state_;
    if (s.saving)
    {
        detail::KeepNode &node = s.add(name, Kind::List);
        node.children.reserve(count);
        s.levels.push_back({&node, 0});
        s.path.emplace_back(name);
        return true;
    }
    const detail::KeepNode *node = s.find(name);
    if (node == nullptr)
        return false;
    if (node->kind != Kind::List)
    {
        s.changed(name);
        return false;
    }
    count = node->children.size();
    s.levels.push_back({const_cast<detail::KeepNode *>(node), 0}); // read only
    s.path.emplace_back(name);
    return true;
}

void Keep::endList()
{
    state_->levels.pop_back();
    state_->path.pop_back();
}

bool Keep::beginStruct(std::string_view name, const char *type)
{
    detail::KeepState &s = *state_;
    if (s.saving)
    {
        detail::KeepNode &node = s.add(name, Kind::Struct);
        node.text = type;
        s.levels.push_back({&node, 0});
        s.path.emplace_back(name);
        return true;
    }
    const detail::KeepNode *node = s.find(name);
    if (node == nullptr)
        return false;
    if (node->kind != Kind::Struct)
    {
        s.changed(name);
        return false;
    }
    // Another struct type : read by the names of its fields all the same (a struct renamed keeps its values).
    s.levels.push_back({const_cast<detail::KeepNode *>(node), 0}); // read only
    s.path.emplace_back(name);
    return true;
}

void Keep::endStruct()
{
    state_->levels.pop_back();
    state_->path.pop_back();
}

void Keep::outOfRange(std::string_view name)
{
    state_->messages.push_back(state_->where(name) + ": the old value does not fit its new type, its default value");
}

// ── The reload ───────────────────────────────────────────────────────────────
namespace detail
{

struct Reloading
{
    // When and how : the options of the command line win over the code.
    HotReload codeMode = HotReload::Manual;
    std::optional<HotReload> optionMode;
    ReloadScene codeHow = ReloadScene::KeepState;
    std::optional<ReloadScene> optionHow;
    Key key = Key::F5;

    // Where the list comes from.
    bool fromLibrary = false;
    std::function<std::unique_ptr<SceneBuilder>()> makeBuilder;
    void (*watchLibrary)(app::ApplicationSettings &, bool) = nullptr;
    bool libraryWatched = true; // the game module reloads the library when its file changes
    std::unique_ptr<SceneBuilder> builder;
    bool builderTried = false;
    bool wasBuilding = false;
    std::chrono::steady_clock::time_point buildStarted{};
    bool builtNotTaken = false; // a compilation of the game finished well, its library not taken yet

    // The list in use : the scenes it put in the factories, its monitors in `monitorFactories_` (and in `monitors_`).
    std::vector<SceneCode> list;
    std::vector<std::string> registered;
    std::size_t firstMonitor = 0;
    std::size_t monitorCount = 0;
    std::uint32_t version = 0;                         // of the game module, taken
    std::uint32_t failuresSeen = 0;                    // of the game module
    std::vector<std::shared_ptr<const void>> retained; // every version taken : its code may hold what is still alive
    bool asked = false;

    ReloadStats stats;
    app::ViewHost *notices = nullptr; // the layer of the notifications

    std::vector<char *> arguments; // `run` : the command line without the options of the reload

    HotReload mode() const noexcept { return optionMode.value_or(codeMode); }
    ReloadScene how() const noexcept { return optionHow.value_or(codeHow); }
};

namespace
{
using Clock = std::chrono::steady_clock;

double millisecondsSince(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

std::string number(double value)
{
    std::ostringstream out;
    out.setf(std::ios::fixed);
    out.precision(value < 10.0 ? 1 : 0);
    out << value;
    return out.str();
}

const char *modeName(HotReload mode)
{
    switch (mode)
    {
        case HotReload::Off:
            return "off";
        case HotReload::Auto:
            return "auto";
        case HotReload::Manual:
            break;
    }
    return "manual";
}

const KeptField *fieldAt(const std::vector<KeptField> &layout, std::size_t offset)
{
    for (const KeptField &field : layout)
        if (offset >= field.offset && offset < field.offset + std::max<std::size_t>(field.size, 1))
            return &field;
    return nullptr;
}

const KeptField *fieldNamed(const std::vector<KeptField> &layout, std::string_view name)
{
    for (const KeptField &field : layout)
        if (field.name == name)
            return &field;
    return nullptr;
}
} // namespace

} // namespace detail

// ── Keeper ───────────────────────────────────────────────────────────────────
namespace detail
{
void Keeper::swapBase(Scene &a, Scene &b) noexcept
{
    a.owned_.swap(b.owned_);
    a.book_.swap(b.book_);
    a.prepared_.swap(b.prepared_);
    std::swap(a.link_, b.link_);
    std::swap(a.overlay_, b.overlay_);
    std::swap(a.serial_, b.serial_);
    std::swap(a.game_, b.game_);
    std::swap(a.monitor_, b.monitor_);
    std::swap(a.started_, b.started_); // API-28 : a scene that waits for its preparation goes on waiting
}

// How a scene goes on with its values : saved from the old code, and where the new object is built.
struct Keeper::Plan
{
    KeepState saved{true};
    void *object = nullptr; // where the old object begins
    bool samePlace = true;
};

Reloading &Keeper::state(Game &game)
{
    if (!game.reload_)
        game.reload_ = std::make_shared<Reloading>();
    return *game.reload_;
}

bool Keeper::fromLibrary(const Game &game) noexcept { return game.reload_ && game.reload_->fromLibrary; }

void Keeper::notify(Game &game, const std::string &text, orosmo::ui::NotificationKind kind)
{
    if (kind == orosmo::ui::NotificationKind::kError)
        LOG_ERROR(1, "scenes: " + text);
    else
        LOG_INFO("scenes: " + text);
    app::Application *application = game.app_;
    if (application == nullptr || !application->hasUi())
        return;
    Reloading &r = state(game);
    if (r.notices == nullptr)
    {
        auto host = application->addOverlay(); // above the layers of the monitors : made at the first notification
        if (!host)
            return; // during an update of the interface : only in the log
        r.notices = *host;
        if (orosmo::ui::Ui *ui = application->overlayUi(r.notices))
        {
            auto root = std::make_unique<orosmo::ui::Overlay>();
            auto &list = root->emplace<orosmo::ui::Notifications>(4, 0.0f, 460.0f);
            list.setAlign(orosmo::ui::Align::kEnd, orosmo::ui::Align::kStart);
            list.setMargin(orosmo::ui::Insets::all(12.0f));
            ui->setRoot(std::move(root));
        }
    }
    if (orosmo::ui::Ui *ui = application->overlayUi(r.notices))
        ui->notify(text, kind, kind == orosmo::ui::NotificationKind::kError ? 10.0f : 3.0f);
}

void Keeper::apply(Game &game, Reloading &r, std::vector<SceneCode> entries)
{
    for (const std::string &name : r.registered)
        game.factories_.erase(name);
    r.registered.clear();
    auto &monitors = game.monitorFactories_;
    const std::size_t first = std::min(r.firstMonitor, monitors.size());
    monitors.erase(monitors.begin() + static_cast<std::ptrdiff_t>(first),
                   monitors.begin() + static_cast<std::ptrdiff_t>(std::min(first + r.monitorCount, monitors.size())));
    std::vector<Game::MonitorType> listed;
    for (const SceneCode &code : entries)
    {
        // Made by the engine from the pointers of that version (kept loaded) : no code of the library in the factories.
        if (code.monitor)
            listed.push_back(Game::MonitorType{[construct = code.construct, size = code.size, align = code.align]
                                               {
                                                   void *room = Scene::operator new(size, std::align_val_t(align));
                                                   return std::unique_ptr<Monitor>(static_cast<Monitor *>(construct(room)));
                                               },
                                               code.actions, code.sounds});
        else
        {
            game.factories_[code.name] = Game::SceneType{[construct = code.construct, size = code.size, align = code.align]
                                                         {
                                                             void *room = Scene::operator new(size, std::align_val_t(align));
                                                             return std::unique_ptr<Scene>(construct(room));
                                                         },
                                                         code.typeKey, code.actions, code.sounds, code.preload};
            r.registered.push_back(code.name);
        }
    }
    monitors.insert(monitors.begin() + static_cast<std::ptrdiff_t>(first), std::make_move_iterator(listed.begin()),
                    std::make_move_iterator(listed.end()));
    r.firstMonitor = first;
    r.monitorCount = listed.size();
    r.list = std::move(entries);
}

orosmo::core::Result<> Keeper::takeFirst(Game &game, app::GameModule &module)
{
    auto symbol = module.findSymbol("orosmoScenes");
    if (!symbol)
        return orosmo::core::makeError(orosmo::core::ErrorCode::kNotFound,
                                       "the game library lists no scenes (OROSMO_SCENES in src/game/scenes.cpp): " +
                                           symbol.error().message);
    SceneList list;
    std::bit_cast<void (*)(SceneList &)> (*symbol)(list);
    Reloading &r = state(game);
    if (std::shared_ptr<const void> code = module.retainCode())
        r.retained.push_back(std::move(code));
    r.version = module.version();
    r.failuresSeen = module.failedReloads();
    apply(game, r, std::move(list.entries_));
    return {};
}

orosmo::core::Result<> Keeper::attaching(Game &game, app::Application &application)
{
    if (!fromLibrary(game) || game.app_ != nullptr)
        return {};
    app::GameModule *module = application.game();
    if (module == nullptr || !module->running())
        return orosmo::core::makeError(orosmo::core::ErrorCode::kNotFound,
                                       "the scenes are in the game library (oro::projectScenes), which is not loaded: build it (`make`)");
    return takeFirst(game, *module);
}

void Keeper::attached(Game &game)
{
    if (!fromLibrary(game))
        return;
    Reloading &r = *game.reload_;
    LOG_INFO("scenes: from the game library (version " + std::to_string(r.version) + "), reload " + modeName(r.mode()) +
             (r.how() == ReloadScene::Restart ? ", restarted" : ", values kept"));
}

void Keeper::detaching(Game &game)
{
    if (!game.reload_)
        return;
    Reloading &r = *game.reload_;
    r.builder.reset(); // waits for a compilation still running
    r.builderTried = r.wasBuilding = r.asked = false;
    if (r.notices != nullptr && game.app_ != nullptr)
        (void)game.app_->removeOverlay(r.notices);
    r.notices = nullptr;
}

void Keeper::finishBuild(Game &game, Reloading &r, const SceneBuilder::Outcome &outcome)
{
    ++r.stats.builds;
    r.stats.lastBuildMilliseconds = outcome.milliseconds;
    if (!outcome.ok)
    {
        ++r.stats.failedBuilds;
        r.stats.lastError = outcome.summary;
        r.builtNotTaken = false;
        LOG_WARNING("scenes: build output:\n" + outcome.output);
        notify(game, "Build failed, the old code goes on:\n" + outcome.summary, orosmo::ui::NotificationKind::kError);
        return;
    }
    r.stats.lastError.clear();
    r.builtNotTaken = true;
    notify(game, "Built in " + number(outcome.milliseconds / 1000.0) + " s", orosmo::ui::NotificationKind::kInfo);
    // The game module watches the library (it reloads it) ; else (started with --reload off) it is asked to.
    if (!r.libraryWatched && game.app_ != nullptr)
        if (app::GameModule *module = game.app_->game(); module != nullptr && module->running())
            (void)module->reload(); // a failure is counted by the module, seen below
}

void Keeper::frameStart(Game &game)
{
    if (!fromLibrary(game) || game.app_ == nullptr)
        return;
    Reloading &r = *game.reload_;
    const HotReload mode = r.mode();
    if (mode != HotReload::Off && r.key < Key::kCount)
    {
        // The key asks for a build ; the game does not see this press (as the key of the debug tools).
        Game::Button &key = game.buttons_[static_cast<std::size_t>(r.key)];
        if (key.pressed)
        {
            r.asked = true;
            key.pressed = key.latched = false;
        }
    }
    if (mode != HotReload::Off && !r.builder && !r.builderTried && r.makeBuilder)
    {
        r.builderTried = true;
        r.builder = r.makeBuilder();
        if (!r.builder)
            LOG_INFO("scenes: no Makefile in the project of the program : F5 reloads the game library, rebuilt by hand (make game)");
    }
    if (r.builder)
        r.builder->watch(mode);
    app::GameModule *module = game.app_->game();
    if (std::exchange(r.asked, false) && mode != HotReload::Off)
    {
        if (r.builder)
            r.builder->request();
        else if (module != nullptr && module->running())
            (void)module->reload();
    }
    if (r.builder)
    {
        const std::optional<SceneBuilder::Outcome> outcome = r.builder->poll();
        if (outcome)
            finishBuild(game, r, *outcome);
        const bool building = r.builder->building();
        if (building && (!r.wasBuilding || outcome))
        {
            r.buildStarted = Clock::now();
            r.builtNotTaken = false;
            notify(game, "Building the scenes...", orosmo::ui::NotificationKind::kInfo);
        }
        r.wasBuilding = building;
    }
    if (module != nullptr && module->failedReloads() != r.failuresSeen)
    {
        r.failuresSeen = module->failedReloads();
        ++r.stats.failedReloads;
        r.stats.lastError = module->lastError() ? module->lastError()->message : std::string("the library was refused");
        notify(game, "The new game library was not loaded, the old code goes on:\n" + r.stats.lastError,
               orosmo::ui::NotificationKind::kError);
    }
}

void Keeper::beforeUpdate(Game &game)
{
    if (!fromLibrary(game) || game.app_ == nullptr)
        return;
    Reloading &r = *game.reload_;
    app::GameModule *module = game.app_->game();
    if (module == nullptr || !module->running() || module->version() == r.version)
        return;
    takeVersion(game, r, *module);
}

void Keeper::takeVersion(Game &game, Reloading &r, app::GameModule &module)
{
    const Clock::time_point began = Clock::now();
    r.version = module.version(); // taken or refused : not looked at again
    auto symbol = module.findSymbol("orosmoScenes");
    if (!symbol)
    {
        ++r.stats.failedReloads;
        r.stats.lastError = "the new game library lists no scenes (OROSMO_SCENES): " + symbol.error().message;
        notify(game, r.stats.lastError + "\nThe old scenes go on.", orosmo::ui::NotificationKind::kError);
        return;
    }
    SceneList list;
    std::bit_cast<void (*)(SceneList &)> (*symbol)(list);
    {
        // API-38 : the names of the new scenes are those of their preload files : a name refused keeps the old code.
        std::vector<std::string> names;
        for (const auto &[name, type] : game.factories_)
            if (std::ranges::find(r.registered, name) == r.registered.end()) // added in main : still there
                names.push_back(name);
        for (const SceneCode &code : list.entries_)
            if (!code.monitor)
                names.push_back(code.name);
        if (auto checked = orosmo::assets::checkSceneNames(names); !checked)
        {
            ++r.stats.failedReloads;
            r.stats.lastError = checked.error().message;
            notify(game, r.stats.lastError + "\nThe old scenes go on.", orosmo::ui::NotificationKind::kError);
            return;
        }
    }
    // API-31 : the `onEnd` of the sounds may run code of the old library : dropped, whoever set them (`reloaded()` sets them
    // again). The waits of `after` go with the scenes rebuilt or restarted below. API-39 : the `onEnd` of the animations too.
    game.dropSoundCallbacks();
    // API-37 : the works of `background` are code of the old library, and their `then` would reach the old object of the scene :
    // cancelled, the running ones waited for (`reloaded()` asks again). A169 : but those of the monitors out of the list (an addon) :
    // their code is in the program, they go on and nothing would ask again.
    std::vector<std::uint64_t> addons;
    for (std::size_t i = 0; i < game.monitors_.size(); ++i)
        if (i < r.firstMonitor || i >= r.firstMonitor + r.monitorCount)
            addons.push_back(game.monitors_[i]->serial_);
    game.dropBackground(0, addons);
    game.dropAnimationCallbacks(addons);
    game.dropComputeCallbacks(); // API-42 : the `read` callbacks of buffers and images not called yet
    if (std::shared_ptr<const void> code = module.retainCode())
        r.retained.push_back(std::move(code));
    const std::vector<SceneCode> old = std::exchange(r.list, {});
    const std::size_t first = r.firstMonitor;
    apply(game, r, std::move(list.entries_));
    ++r.stats.reloads;
    r.stats.lastError.clear();
    r.stats.lastMessages.clear();
    const std::uint32_t keptBefore = r.stats.kept;
    const std::uint32_t restartedBefore = r.stats.restarted;

    // The scene : the old code of its name and type, the new code of its name.
    if (game.scene_)
    {
        const auto before = std::find_if(old.begin(), old.end(), [&game](const SceneCode &code)
                                         { return !code.monitor && code.name == game.sceneName_ && code.typeKey == game.sceneType_; });
        const auto after = std::find_if(r.list.begin(), r.list.end(),
                                        [&game](const SceneCode &code) { return !code.monitor && code.name == game.sceneName_; });
        if (before != old.end() && after != r.list.end())
            reloadScene(game, r, *before, *after);
        else if (before != old.end())
            r.stats.lastMessages.push_back("scene '" + game.sceneName_ +
                                           "': no longer listed, it goes on with its old code until it is left");
    }
    // The monitors of the list, by their place in it.
    std::vector<const SceneCode *> olds;
    std::vector<const SceneCode *> news;
    for (const SceneCode &code : old)
        if (code.monitor)
            olds.push_back(&code);
    for (const SceneCode &code : r.list)
        if (code.monitor)
            news.push_back(&code);
    if (game.monitors_.size() >= first + olds.size())
    {
        const std::size_t common = std::min(olds.size(), news.size());
        for (std::size_t i = 0; i < common; ++i)
            reloadMonitor(game, r, first + i, *olds[i], *news[i]);
        for (std::size_t i = olds.size(); i-- > news.size();)
        {
            game.release(*game.monitors_[first + i]);
            game.monitors_.erase(game.monitors_.begin() + static_cast<std::ptrdiff_t>(first + i));
            r.stats.lastMessages.push_back("a monitor is no longer listed: stopped");
        }
        for (std::size_t i = olds.size(); i < news.size(); ++i)
        {
            game.monitors_.insert(game.monitors_.begin() + static_cast<std::ptrdiff_t>(first + i), nullptr);
            startMonitor(game, first + i);
        }
    }
    r.stats.lastReloadMilliseconds = millisecondsSince(began);
    r.stats.lastTotalMilliseconds = r.builtNotTaken ? millisecondsSince(r.buildStarted) : 0.0;
    r.builtNotTaken = false;
    for (const std::string &message : r.stats.lastMessages)
        LOG_INFO("scenes: " + message);
    std::string text = "Reloaded (version " + std::to_string(r.version) + ", " + number(r.stats.lastReloadMilliseconds) + " ms)";
    const std::uint32_t kept = r.stats.kept - keptBefore;
    const std::uint32_t restarted = r.stats.restarted - restartedBefore;
    if (kept > 0)
        text += ", " + std::to_string(kept) + " kept";
    if (restarted > 0)
        text += ", " + std::to_string(restarted) + " restarted";
    for (std::size_t i = 0; i < r.stats.lastMessages.size() && i < 3; ++i)
        text += "\n" + r.stats.lastMessages[i];
    if (r.stats.lastMessages.size() > 3)
        text += "\n... (see the log)";
    notify(game, text, orosmo::ui::NotificationKind::kSuccess);
}

std::unique_ptr<Keeper::Plan> Keeper::plan(Game &game, Reloading &r, Scene &old, const SceneCode &before, const SceneCode &after,
                                           std::string &why)
{
    (void)r;
    if (before.keep == nullptr || after.keep == nullptr)
    {
        why = "it names nothing to keep: OROSMO_KEEP";
        return nullptr;
    }
    if (before.type != after.type)
    {
        why = "its class changed";
        return nullptr;
    }
    auto plan = std::make_unique<Plan>();
    plan->object = before.start(&old);
    {
        Keep keep(plan->saved);
        before.keep(old, keep);
    }
    // Where the fields of the new code are : an object of it, built for nothing.
    KeepState described(true);
    std::size_t newBase = 0;
    {
        void *room = Scene::operator new(after.size, std::align_val_t(after.align));
        std::unique_ptr<Scene> probe(after.construct(room));
        newBase = static_cast<std::size_t>(reinterpret_cast<const std::byte *>(probe.get()) -
                                           static_cast<const std::byte *>(after.start(probe.get())));
        Keep keep(described);
        after.keep(*probe, keep);
    }
    const auto *object = static_cast<const std::byte *>(plan->object);
    const auto oldBase = static_cast<std::size_t>(reinterpret_cast<const std::byte *>(&old) - object);
    // The views that point into the scene (`showView(Hud{.state = &hud})`) : each address must stay that of the same field.
    std::vector<std::size_t> offsets;
    if (old.monitor_)
    {
        if (old.overlay_ != nullptr)
            offsets = old.overlay_->addressesInto(object, before.size);
    }
    else if (game.app_->hasUi())
        offsets = game.app_->views().addressesInto(object, before.size);
    for (const std::size_t offset : offsets)
    {
        if (offset == 0)
            continue; // the scene itself : rebuilt in the same place
        if (offset >= oldBase && offset < oldBase + sizeof(Scene) && oldBase == newBase)
            continue; // the part of the engine : moved as it is
        const KeptField *field = fieldAt(plan->saved.layout, offset);
        const KeptField *now = field != nullptr ? fieldNamed(described.layout, field->name) : nullptr;
        if (now == nullptr || now->offset != field->offset || now->size != field->size || now->type != field->type)
        {
            why = "its view points to " +
                  (field != nullptr ? "'" + field->name + "', not kept in the same place" : std::string("a field not kept"));
            return nullptr;
        }
    }
    const Room room = roomOf(plan->object);
    plan->samePlace = after.size <= room.capacity && after.align <= room.align;
    if (!plan->samePlace && !offsets.empty())
    {
        why = "it grew beyond its room, and its view points into it";
        return nullptr;
    }
    return plan;
}

Scene *Keeper::rebuild(Game &game, Scene *old, const SceneCode &after, Plan &plan)
{
    // Nothing of the old code runs any more : its threads stopped, what they asked for the main thread dropped.
    old->threads_.stopAll();
    {
        const std::lock_guard lock(game.requestMutex_);
        std::erase_if(game.requests_, [serial = old->serial_](const auto &request) { return request.first == serial; });
    }
    Scene holder; // what the engine keeps of the scene, while the object is built again
    swapBase(holder, *old);
    old->~Scene();
    void *place = plan.object;
    if (!plan.samePlace)
    {
        freeRoom(place);
        place = Scene::operator new(after.size, std::align_val_t(after.align));
    }
    Scene *fresh = after.construct(place);
    swapBase(*fresh, holder);
    if (fresh->link_ != nullptr)
        fresh->link_->scene = fresh;
    // Actions and sounds declared by the new code, fresh (as when a scene is entered : a key held stays down, without a press).
    fresh->actions_ = after.actions;
    fresh->sounds_ = after.sounds;
    (void)game.preloadSounds(fresh->sounds_, fresh->monitor_ ? std::string("a monitor") : "scene '" + game.sceneName_ + "'");
    KeepState read(false);
    read.root = std::move(plan.saved.root);
    {
        Keep keep(read);
        after.keep(*fresh, keep);
    }
    for (const KeptField &field : plan.saved.layout)
        if (!read.seen.contains(field.name))
            read.messages.push_back(field.name + ": no longer kept");
    Reloading &r = state(game);
    const std::string owner = fresh->monitor_ ? std::string("monitor") : "scene '" + game.sceneName_ + "'";
    for (const std::string &message : read.messages)
        r.stats.lastMessages.push_back(owner + ": " + message);
    return fresh;
}

void Keeper::reloadScene(Game &game, Reloading &r, const SceneCode &before, const SceneCode &after)
{
    std::string why = "--reload-scene restart";
    if (r.how() == ReloadScene::KeepState)
    {
        if (std::unique_ptr<Plan> kept = plan(game, r, *game.scene_, before, after, why))
        {
            Scene *fresh = rebuild(game, game.scene_.release(), after, *kept);
            game.scene_.reset(fresh);
            game.sceneType_ = after.typeKey;
            ++r.stats.kept;
            if (fresh->started_) // API-28 : one that waits for its preparation gets `start` later, not `reloaded`
                fresh->reloaded();
            return;
        }
    }
    r.stats.lastMessages.push_back("scene '" + game.sceneName_ + "': restarted (" + why + ")");
    ++r.stats.restarted;
    // A change asked for still waits (`nextScene_` untouched) ; API-28 : a scene that waits for its preparation is made again
    // without `start`, which comes when it is ready.
    const std::string name = game.sceneName_;
    game.switchScene(name, game.scene_->started_);
}

void Keeper::reloadMonitor(Game &game, Reloading &r, std::size_t index, const SceneCode &before, const SceneCode &after)
{
    std::unique_ptr<Monitor> &slot = game.monitors_[index];
    if (!slot)
        return;
    std::string why = "--reload-scene restart";
    if (r.how() == ReloadScene::KeepState)
    {
        if (std::unique_ptr<Plan> kept = plan(game, r, *slot, before, after, why))
        {
            Scene *fresh = rebuild(game, slot.release(), after, *kept);
            slot.reset(static_cast<Monitor *>(fresh));
            ++r.stats.kept;
            fresh->reloaded();
            return;
        }
    }
    r.stats.lastMessages.push_back("monitor: restarted (" + why + ")");
    ++r.stats.restarted;
    game.release(*slot);
    slot.reset();
    startMonitor(game, index);
}

void Keeper::startMonitor(Game &game, std::size_t index)
{
    const Game::MonitorType &type = game.monitorFactories_[index];
    std::unique_ptr<Monitor> made = type.make();
    made->actions_ = type.actions;
    made->sounds_ = type.sounds;
    (void)game.preloadSounds(made->sounds_, "a monitor");
    made->game_ = &game;
    made->serial_ = game.nextSerial_++;
    game.openLink(*made);
    game.prepareShapes(*made);
    Monitor &started = *made;
    game.monitors_[index] = std::move(made);
    started.start();
}

std::string Keeper::consoleReload(Game &game)
{
    if (!fromLibrary(game))
        return "no reload: the scenes are in the program (oro::projectScenes, in a debug or dev build, puts them in the game library)";
    Reloading &r = *game.reload_;
    if (r.mode() == HotReload::Off)
        return "reload is off (--reload off, setHotReload)";
    r.asked = true;
    return "rebuilding the scenes";
}

Keeper::Arguments Keeper::takeOptions(Game &game)
{
    Arguments out;
    Reloading &r = state(game);
    r.arguments.clear();
    for (int i = 0; i < game.argc_; ++i)
    {
        char *argument = game.argv_[i];
        const std::string_view arg = argument != nullptr ? argument : "";
        if (i > 0 && (arg == "--reload" || arg == "--reload-scene"))
        {
            if (i + 1 >= game.argc_ || game.argv_[i + 1] == nullptr)
            {
                out.error = "missing value for " + std::string(arg);
                return out;
            }
            const std::string_view value = game.argv_[++i];
            if (arg == "--reload")
            {
                if (value == "auto")
                    r.optionMode = HotReload::Auto;
                else if (value == "manual")
                    r.optionMode = HotReload::Manual;
                else if (value == "off")
                    r.optionMode = HotReload::Off;
                else
                {
                    out.error = "invalid value for --reload (auto, manual or off): " + std::string(value);
                    return out;
                }
            }
            else if (value == "keep")
                r.optionHow = ReloadScene::KeepState;
            else if (value == "restart")
                r.optionHow = ReloadScene::Restart;
            else
            {
                out.error = "invalid value for --reload-scene (keep or restart): " + std::string(value);
                return out;
            }
            continue;
        }
        if (i > 0 && (arg == "--desync-delay" || arg == "--desync-seed")) // API-32 : taken at attach (`readDesyncOptions`)
        {
            if (i + 1 >= game.argc_ || game.argv_[i + 1] == nullptr)
            {
                out.error = "missing value for " + std::string(arg);
                return out;
            }
            const std::string_view value = game.argv_[++i];
            if (arg == "--desync-delay" && !Game::parseDesyncDelay(value))
            {
                out.error = "invalid value for --desync-delay (seconds, low..high or never): " + std::string(value);
                return out;
            }
            if (arg == "--desync-seed" && !Game::parseDesyncSeed(value))
            {
                out.error = "invalid value for --desync-seed (a whole number): " + std::string(value);
                return out;
            }
            continue;
        }
        if (i > 0 && (arg == "--test-scenes" || arg == "--test-new-scenes" || arg == "--check-preload")) // API-33, 36 : `learnOptions`
            continue;
        if (i > 0 && arg == "--relearn") // API-36 : read by `run` (`Game::learnOptions`)
        {
            if (i + 1 >= game.argc_ || game.argv_[i + 1] == nullptr || std::string_view(game.argv_[i + 1]).empty())
            {
                out.error = "missing value for --relearn (a scene, or all)";
                return out;
            }
            ++i;
            continue;
        }
        if (i > 0 && arg == "--list-scenes") // M10 L7b : read by `run` and `attach` (`Game::readBakeOptions`)
            continue;
        if (i > 0 && arg == "--bake-scene") // M10 L7b : the scene, read by `Game::readBakeOptions` ; the application bakes
        {
            if (i + 1 >= game.argc_ || game.argv_[i + 1] == nullptr || std::string_view(game.argv_[i + 1]).empty())
            {
                out.error = "missing value for --bake-scene (a scene)";
                return out;
            }
            ++i;
            static char bakeLighting[] = "--bake-lighting";
            r.arguments.push_back(bakeLighting);
            continue;
        }
        if (i > 0 && (arg == "--help" || arg == "-h"))
            out.help = true;
        r.arguments.push_back(argument);
    }
    if (r.fromLibrary)
    {
        game.settings_.views.buildCommand.clear(); // the game builds : its builder watches the .cui too (one build at a time)
        if (r.mode() == HotReload::Off && r.watchLibrary != nullptr)
        {
            r.watchLibrary(game.settings_, false);
            r.libraryWatched = false;
        }
    }
    out.argc = static_cast<int>(r.arguments.size());
    r.arguments.push_back(nullptr);
    out.argv = out.argc > 0 ? r.arguments.data() : nullptr;
    return out;
}

void Keeper::printHelp()
{
    std::cout << "  --reload auto|manual|off     debug and dev builds, scenes of oro::projectScenes: rebuilt and reloaded on each save\n"
                 "                               (auto), on F5 or the `reload` command of the console (manual, default), never (off)\n"
                 "  --reload-scene keep|restart  the running scene goes on with the values it names (OROSMO_KEEP, default) or starts\n"
                 "                               again\n"
                 "  --desync-delay S|A..B|never  debug and dev builds (refused in the final build of the game, debug tools or not): what\n"
                 "                               Scene::desyncStart asks arrives S seconds later, A to B seconds (drawn for\n"
                 "                               each object), or never (loadNow only)\n"
                 "  --desync-seed N              the draw of --desync-delay A..B (default 1): the same seed, the same order\n"
                 "  --test-scenes                plays every scene 120 pictures without input, notes what each one loads in\n"
                 "                               start and desyncStart in assets/preload/<scene>.preload.json, then quits\n"
                 "                               (make test-scenes)\n"
                 "  --test-new-scenes            the same, only the scenes never analysed (no file) (make release)\n"
                 "  --relearn SCENE|all          debug and dev builds: the next end of SCENE (of every scene played) replaces\n"
                 "                               what was learned for it, even when little changed\n"
                 "  --check-preload              final build, no window: names the scenes never analysed, then quits\n"
                 "  --list-scenes                names the scenes of the game, then quits (orosmo bake)\n"
                 "  --bake-scene SCENE           --bake-lighting, SCENE first: bakes its file (Scene::bakedLighting), then quits ;\n"
                 "                               fails if it declares none (orosmo bake runs it for each scene)\n";
}

} // namespace detail

// ── Game ─────────────────────────────────────────────────────────────────────
Game &Game::addScenes(const ProjectScenes &scenes)
{
    detail::Reloading &r = detail::Keeper::state(*this);
    if (app_ != nullptr)
    {
        LOG_WARNING("addScenes: after run / attach, ignored");
        return *this;
    }
    r.fromLibrary = scenes.fromLibrary && scenes.linked == nullptr;
    r.makeBuilder = scenes.builder;
    r.watchLibrary = scenes.watchLibrary;
    r.firstMonitor = monitorFactories_.size(); // the monitors of the list come here, before those added later
    r.monitorCount = 0;
    if (scenes.linked != nullptr)
    {
        SceneList list;
        scenes.linked(list);
        detail::Keeper::apply(*this, r, std::move(list.entries_));
    }
    return *this;
}

Game &Game::setHotReload(HotReload when)
{
    detail::Keeper::state(*this).codeMode = when;
    return *this;
}

HotReload Game::hotReload() const noexcept { return reload_ ? reload_->mode() : HotReload::Manual; }

Game &Game::setReloadScene(ReloadScene how)
{
    detail::Keeper::state(*this).codeHow = how;
    return *this;
}

ReloadScene Game::reloadScene() const noexcept { return reload_ ? reload_->how() : ReloadScene::KeepState; }

Game &Game::setReloadKey(Key key)
{
    detail::Keeper::state(*this).key = key;
    return *this;
}

void Game::reloadNow()
{
    if (reload_)
        reload_->asked = true;
}

ReloadStats Game::reloadStats() const { return reload_ ? reload_->stats : ReloadStats{}; }

namespace detail
{
bool scenesInit(orosmo::app::GameContext *) { return true; }
} // namespace detail

} // namespace oro
