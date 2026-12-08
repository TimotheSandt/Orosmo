// Starter of `orosmo init --simple` : the game is a few scenes, one class each (guide « L'API simple » of the site ; the full
// example is in <engine>/examples/complet). `--help` lists the options (--api, --headless, --capture, --reload...).
// The scenes are listed in src/game/scenes.cpp : in the debug build they are rebuilt and reloaded while the game runs (F5).
// What each scene loads in start and desyncStart is learned while you play the debug build (assets/preload/<scene>.preload.json,
// commit them ; OROSMO_PRELOAD in config.mk) : the scenes are then prepared without freezing, no `preload` to write.
// `make test-scenes` plays them all ; `--relearn <scene>` learns one again.
#include <orosmo/orosmo.hpp>

int main(int argc, char **argv)
{
    oro::Game game("{{PROJECT_NAME}}", argc, argv);
    game.enableShadows();
    game.actions().add("quit", {oro::Key::Escape, oro::Pad::Start}); // common to every scene
    game.addScenes(oro::projectScenes()); // those of src/game/scenes.cpp
    return game.run("level");
}
