// make e2e-init (MOD-03): a game that uses two addons, from the program and from the reloadable game library (scenes/level.hpp).
#include <orosmo/orosmo.hpp>
#include <tint/tint.hpp>

#include <cstdio>

int main(int argc, char **argv)
{
    std::printf("program: tint %d\n", tint::fromProgram());
    std::fflush(stdout);
    if (argc == 1)
        return 0;
    oro::Game game("addongame", argc, argv);
    game.addScenes(oro::projectScenes());
    return game.run("level");
}
