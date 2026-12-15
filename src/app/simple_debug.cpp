// API-25 : voir ce qui se passe dans un jeu `oro::Game` : les outils de debug du moteur (F12, orosmo/ui/debug_tools.hpp,
// réutilisés tels quels) et la liste des objets d'une scène (`Scene::objects`, noms des objets).
#include <orosmo/app/simple.hpp>

#include "simple_reload_impl.hpp" // API-29 : the `reload` command

#include <orosmo/assets/object_open.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/scene/world.hpp>
#include <orosmo/sim/simulation.hpp>
#include <orosmo/ui/debug_tools.hpp>
#include <orosmo/ui/frame_history.hpp>
#include <orosmo/ui/ui.hpp>

#include <cstdio>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>

namespace oro
{

namespace scn = orosmo::scene;
namespace dbg = orosmo::ui::debug;

// What each object of a scene is : noted when it is made (`Scene::note`), gone with it (`Scene::forgetNote`).
struct detail::ObjectBook
{
    struct Note
    {
        ObjectKind kind = ObjectKind::Cube;
        std::string name;
        std::string file;
    };
    std::unordered_map<std::uint64_t, Note> notes; // by entity (index and generation)
};

namespace
{
std::uint64_t keyOf(const scn::Entity &entity) { return (static_cast<std::uint64_t>(entity.generation) << 32) | entity.index; }

bool isLight(ObjectKind kind)
{
    return kind == ObjectKind::SunLight || kind == ObjectKind::PointLight || kind == ObjectKind::AmbientLight ||
           kind == ObjectKind::SpotLight || kind == ObjectKind::AreaLight || kind == ObjectKind::DiskLight;
}

std::string number(double value)
{
    char text[32];
    std::snprintf(text, sizeof text, "%.2f", value);
    return text;
}
} // namespace

std::string_view kindName(ObjectKind kind) noexcept
{
    switch (kind)
    {
        case ObjectKind::Cube:
            return "cube";
        case ObjectKind::Sphere:
            return "sphere";
        case ObjectKind::Plane:
            return "plane";
        case ObjectKind::Model:
            return "model";
        case ObjectKind::File:
            return "file";
        case ObjectKind::SunLight:
            return "sun light";
        case ObjectKind::PointLight:
            return "point light";
        case ObjectKind::AmbientLight:
            return "ambient light";
        case ObjectKind::SpotLight:
            return "spot light";
        case ObjectKind::AreaLight:
            return "area light";
        case ObjectKind::DiskLight:
            return "disk light";
    }
    return "object";
}

// ── Objects of a scene ───────────────────────────────────────────────────────

Entity Scene::note(Entity made, ObjectKind kind, std::string file)
{
    if (made.isNull())
        return made;
    if (!book_)
        book_ = std::make_shared<detail::ObjectBook>();
    detail::ObjectBook::Note &n = book_->notes[keyOf(made)];
    n.kind = kind; // an object of a file was first noted as the shape or model it is made of
    n.file = std::move(file);
    if (kind == ObjectKind::File) // as `object` takes it : `props/tree`, also for an entry of a group (`props/tree.object.json`)
        if (auto stem = orosmo::assets::assetStem(n.file))
            n.file = std::move(*stem);
    return made;
}

void Scene::forgetNote(Entity gone)
{
    if (book_)
        book_->notes.erase(keyOf(gone));
}

std::vector<ObjectInfo> Scene::objects() const
{
    std::vector<ObjectInfo> out;
    if (!allowedHere("objects"))
        return out;
    const scn::World &world = std::as_const(game_->app_->world());
    out.reserve(made().size());
    for (const Entity &entity : made())
    {
        if (!world.alive(entity))
            continue;
        ObjectInfo info;
        info.entity = handle(entity);
        if (book_)
            if (const auto found = book_->notes.find(keyOf(entity)); found != book_->notes.end())
            {
                info.kind = found->second.kind;
                info.name = found->second.name;
                info.file = found->second.file;
            }
        if (const scn::Transform *transform = world.transform(entity))
            info.position = transform->position;
        info.visible = isLight(info.kind) || visibleOf(entity);
        info.active = activeOf(entity); // API-34 ; API-40 : a light too
        if (const Group group = info.entity.group())
            info.group = group.name();
        out.push_back(std::move(info));
    }
    return out;
}

std::size_t Scene::objectCount() const
{
    if (!allowedHere("objectCount"))
        return 0;
    const scn::World &world = std::as_const(game_->app_->world());
    std::size_t count = 0;
    for (const Entity &entity : made())
        count += world.alive(entity) ? 1 : 0;
    return count;
}

Entity Scene::find(std::string_view name) const
{
    if (!allowedHere("find") || name.empty() || !book_)
        return Entity{};
    const scn::World &world = std::as_const(game_->app_->world());
    for (const Entity &entity : made()) // the order of creation : the first one of that name
        if (const auto found = book_->notes.find(keyOf(entity));
            found != book_->notes.end() && found->second.name == name && world.alive(entity))
            return handle(entity);
    earlyFind(name); // API-32 : perhaps in a group not arrived yet
    return Entity{};
}

Entity Entity::setName(std::string name) const
{
    Scene *s = scene("setName");
    if (s == nullptr || !s->allowedHere("setName"))
        return *this;
    if (!s->app().world().alive(*this))
    {
        LOG_WARNING("setName: this object does not exist (destroyed ?)");
        return *this;
    }
    if (!s->book_)
        s->book_ = std::make_shared<detail::ObjectBook>();
    const auto found = s->book_->notes.find(keyOf(*this));
    if (found == s->book_->notes.end())
    {
        LOG_WARNING("setName: this object was not made by its scene");
        return *this;
    }
    found->second.name = std::move(name);
    return *this;
}

std::string Entity::name() const
{
    Scene *s = scene("name");
    if (s == nullptr || !s->allowedHere("name") || !s->book_)
        return {};
    const auto found = s->book_->notes.find(keyOf(*this));
    return found != s->book_->notes.end() ? found->second.name : std::string();
}

// ── Debug tools ──────────────────────────────────────────────────────────────

bool Game::debugToolsEnabled() const noexcept
{
    if (debugToolsWanted_)
        return *debugToolsWanted_;
#if defined(NDEBUG)
    return false; // the final build
#else
    return true;
#endif
}

Game &Game::setDebugToolsKey(Key key) noexcept
{
    if (key >= Key::kCount)
        LOG_WARNING("setDebugToolsKey: not a key (", static_cast<int>(key), "), the key stays");
    else
        debugToolsKey_ = key;
    return *this;
}

dbg::DebugTools *Game::debugTools() noexcept { return app_ != nullptr && debugToolsHooked_ ? app_->debugTools() : nullptr; }

bool Game::debugToolsTake(bool keyboard) const
{
    if (app_ == nullptr || !debugToolsHooked_)
        return false;
    const dbg::DebugTools *tools = app_->debugTools();
    return tools != nullptr && (keyboard ? tools->wantsKeyboard() : tools->wantsMouse());
}

void Game::updateDebugTools()
{
    if (app_ == nullptr)
        return;
    if (!debugToolsEnabled())
    {
        closeDebugTools();
        // API-28 : the key pressed in a build without them says why nothing opens (once) ; the game still sees the key.
        if (buttons_[static_cast<std::size_t>(debugToolsKey_)].pressed && !debugToolsKeyLogged_)
        {
            debugToolsKeyLogged_ = true;
            if (debugToolsWanted_)
                LOG_WARNING("debug tools: turned off by Game::setDebugTools(false), the key opens nothing");
            else
                LOG_WARNING("debug tools: not in the final build (release), the key opens nothing ; Game::setDebugTools(true) keeps "
                            "them, or build in debug (make debug, make exemple-run)");
        }
        return;
    }
    if (!app_->hasUi())
        return; // nothing to draw them with (`settings.ui = false`)
    if (!debugToolsHooked_)
    {
        const bool had = app_->debugTools() != nullptr;
        auto made = app_->enableDebugTools();
        if (!made)
        {
            LOG_WARNING("debug tools: ", made.error().message, " (they stay off)");
            debugToolsWanted_ = false;
            return;
        }
        debugToolsMade_ = !had;
        debugToolsHooked_ = true;
        dbg::DebugTools &tools = **made;
        // The name of an object of the scene or of a monitor, with what it is : « crate (cube) », « boss (model, inactive) ».
        tools.setEntityLabel(
            [this](scn::Entity entity) -> std::string
            {
                const auto label = [&](const Scene &owner) -> std::string
                {
                    if (!owner.book_)
                        return {};
                    const auto found = owner.book_->notes.find(keyOf(entity));
                    if (found == owner.book_->notes.end())
                        return {};
                    std::string kind(kindName(found->second.kind));
                    if (!owner.activeOf(entity)) // API-40 : a light too
                        kind += ", inactive";    // API-34
                    return found->second.name.empty() ? "(" + kind + ")" : found->second.name + " (" + kind + ")";
                };
                std::string text = scene_ ? label(*scene_) : std::string();
                for (std::size_t i = 0; text.empty() && i < monitors_.size(); ++i)
                    text = label(*monitors_[i]);
                return text;
            });
        // First lines of the Profiler tab : scene, objects, picture, physics (`physicsStats`, lot 23) and update / draw times.
        tools.setProfilerLines(
            [this]()
            {
                std::vector<std::string> lines;
                lines.push_back("Scene: " + (sceneName_.empty() ? std::string("(none)") : sceneName_) +
                                "   objects: " + std::to_string(scene_ ? scene_->objectCount() : 0));
                std::size_t monitored = 0;
                for (const auto &monitor : monitors_)
                    monitored += monitor->objectCount();
                lines.push_back("Monitors: " + std::to_string(monitors_.size()) + "   their objects: " + std::to_string(monitored));
                lines.push_back("Picture: " + number(stats_.milliseconds) + " ms   FPS " + number(stats_.fps) + "   1% low " +
                                number(stats_.low1));
                const PhysicsStats &p = physics_;
                lines.push_back("Physics: " + number(p.stepsPerSecond) + "/" + std::to_string(p.rate) + " steps/s   step " +
                                number(p.stepMilliseconds) + " ms (max " + number(p.stepMaxMilliseconds) + ")   dropped " +
                                std::to_string(p.droppedSteps));
                lines.push_back("Per picture: physics " + number(p.physicsMilliseconds) + " ms   update " +
                                number(stats_.updateMilliseconds) + " ms   draw " + number(stats_.drawMilliseconds) + " ms");
                lines.push_back("Draw calls: " + std::to_string(stats_.drawCalls) + " (" + std::to_string(stats_.instances) +
                                " instanced objects)   shadows: " + std::to_string(stats_.shadowDrawCalls)); // API-26
                return lines;
            });
        // Console commands of the game, on tools it made (those of the program keep their own commands).
        orosmo::ui::debug::Console &console = tools.console();
        if (debugToolsMade_)
        {
            const auto keep = [](orosmo::core::Result<> added)
            {
                if (!added)
                    LOG_WARNING("debug tools: ", added.error().message);
            };
            keep(console.add("objects", "objects : the objects of the current scene",
                             [this](std::span<const std::string>) -> orosmo::core::Result<std::string>
                             {
                                 if (!scene_)
                                     return std::string("no scene");
                                 std::string out = sceneName_ + ": " + std::to_string(scene_->objectCount()) + " objects";
                                 for (const ObjectInfo &info : scene_->objects())
                                 {
                                     out += "\n  #" + std::to_string(info.entity.index) + " " + std::string(kindName(info.kind));
                                     if (!info.name.empty())
                                         out += " \"" + info.name + "\"";
                                     out +=
                                         " at " + number(info.position.x) + ", " + number(info.position.y) + ", " + number(info.position.z);
                                     if (!info.visible)
                                         out += " (hidden)";
                                     if (!info.active)
                                         out += " (inactive)"; // API-34
                                     if (!info.group.empty())
                                         out += " group " + info.group;
                                     if (!info.file.empty())
                                         out += " file " + info.file;
                                 }
                                 return out;
                             }));
            keep(console.add("scene", "scene [name] : the current scene, or change to another one",
                             [this](std::span<const std::string> args) -> orosmo::core::Result<std::string>
                             {
                                 if (args.empty())
                                     return "scene: " + sceneName_;
                                 if (args.size() != 1 || !factories_.contains(args[0]))
                                     return orosmo::core::makeError(orosmo::core::ErrorCode::kInvalidArgument,
                                                                    "usage: scene <name of a scene of addScene>");
                                 nextScene_ = args[0]; // at the start of the next picture, as `changeScene`
                                 nextChange_ = {};
                                 nextPrepare_ = false;
                                 return "changing to " + args[0];
                             }));
            keep(console.add("reload", "reload : rebuild and reload the scenes of the game library (API-29)",
                             [this](std::span<const std::string>) -> orosmo::core::Result<std::string>
                             { return detail::Keeper::consoleReload(*this); }));
            keep(console.add("quit", "quit : end the game",
                             [this](std::span<const std::string>) -> orosmo::core::Result<std::string>
                             {
                                 if (app_ != nullptr)
                                     app_->quit();
                                 return std::string("closing");
                             }));
        }
    }
    // The key opens or closes them ; the game does not see this press.
    Button &key = buttons_[static_cast<std::size_t>(debugToolsKey_)];
    if (key.pressed)
    {
        if (dbg::DebugTools *tools = app_->debugTools())
            tools->toggle();
        key.pressed = key.latched = false;
    }
}

void Game::feedDebugTools(double dt)
{
    if (dbg::DebugTools *tools = debugTools())
    {
        const float ms = static_cast<float>(dt * 1000.0);
        tools->frames().push(ms, 0.0f, ms); // the whole picture : the CPU and the GPU are not measured apart here (G668)
    }
}

void Game::closeDebugTools()
{
    if (app_ == nullptr || !debugToolsHooked_)
        return;
    if (dbg::DebugTools *tools = app_->debugTools())
    {
        // They read this game : what they hold of it goes, and they go if this game made them.
        tools->setEntityLabel(nullptr);
        tools->setProfilerLines(nullptr);
        if (debugToolsMade_ && !app_->disableDebugTools())
        {
            // During an update of the interface (a command of the console) : closed now, destroyed with the application.
            for (const char *command : {"objects", "scene", "reload", "quit"})
                (void)tools->console().remove(command);
            tools->close();
        }
    }
    debugToolsHooked_ = debugToolsMade_ = false;
}

} // namespace oro
