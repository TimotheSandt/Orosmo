// API-29 : scenes reloaded while the game runs, engine side (simple_reload.cpp). Private to src/app : the hooks of `oro::Game`
// (simple.cpp, simple_debug.cpp) call these.
#pragma once

#include <orosmo/app/simple.hpp>
#include <orosmo/ui/ui.hpp>

#include <memory>
#include <string>
#include <vector>

namespace orosmo::app
{
class GameModule;
}

namespace oro::detail
{

class Keeper
{
  public:
    // `Game::run` : the options of the reload taken out of the command line (the application refuses those it does not know).
    struct Arguments
    {
        int argc = 0;
        char **argv = nullptr;
        bool help = false;
        std::string error{}; // a wrong value : the game does not start
    };
    static Arguments takeOptions(Game &game);
    static void printHelp();
    // The scenes come from the game library (`projectScenes` in debug and dev) : known only once it is loaded.
    static bool fromLibrary(const Game &game) noexcept;

    // `Game::attach` : the list of the library taken (before the first scene is looked for) ; then the builder.
    static orosmo::core::Result<> attaching(Game &game, orosmo::app::Application &application);
    static void attached(Game &game);
    static void detaching(Game &game);
    // Each picture : the reload key, the compilation (`onFrameStart`) ; a new version of the library taken (top of `onUpdate`).
    static void frameStart(Game &game);
    static void beforeUpdate(Game &game);
    // The `reload` command of the debug console.
    static std::string consoleReload(Game &game);

    // What the engine keeps of a scene (objects, meshes, handles, layer...), swapped between two objects.
    static void swapBase(Scene &a, Scene &b) noexcept;

    // ── Inside (simple_reload.cpp) ──
    struct Plan; // how a scene goes on with its values (simple_reload.cpp)
    static Reloading &state(Game &game);
    // The factories of the game made from a list, in place of those of the previous list.
    static void apply(Game &game, Reloading &r, std::vector<SceneCode> entries);
    static orosmo::core::Result<> takeFirst(Game &game, orosmo::app::GameModule &module);
    static void takeVersion(Game &game, Reloading &r, orosmo::app::GameModule &module);
    // A scene or monitor of the old list given to the new one : kept (null : restart, `why` says why) or started again.
    static std::unique_ptr<Plan> plan(Game &game, Reloading &r, Scene &old, const SceneCode &before, const SceneCode &after,
                                      std::string &why);
    static Scene *rebuild(Game &game, Scene *old, const SceneCode &after, Plan &plan);
    static void reloadScene(Game &game, Reloading &r, const SceneCode &before, const SceneCode &after);
    static void reloadMonitor(Game &game, Reloading &r, std::size_t index, const SceneCode &before, const SceneCode &after);
    static void startMonitor(Game &game, std::size_t index);
    static void finishBuild(Game &game, Reloading &r, const SceneBuilder::Outcome &outcome);
    static void notify(Game &game, const std::string &text, orosmo::ui::NotificationKind kind);
};

} // namespace oro::detail
