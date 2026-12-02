// Starter of `orosmo init --simple` : the game is a few scenes, one class each (guide « L'API simple » of the site ; the full
// example is in <engine>/examples/complet). `--help` lists the options (--api, --headless, --capture...).
// Changing code needs a rebuild and a restart : `make run`. For game logic reloaded while the program runs, use `orosmo init`
// without --simple.
#include <orosmo/orosmo.hpp>

#include "scenes/level.hpp"

int main(int argc, char **argv)
{
    oro::Game game("{{PROJECT_NAME}}", argc, argv);
    game.enableShadows();
    game.actions().add("quit", {oro::Key::Escape, oro::Pad::Start}); // common to every scene
    game.addScene<Level>("level");
    return game.run("level");
}
