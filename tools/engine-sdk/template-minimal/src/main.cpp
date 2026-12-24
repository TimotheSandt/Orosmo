// Starter of `orosmo init --template minimal` : one scene in one file. When the game grows, `orosmo init --template simple` shows the
// layout with one file per scene, reloaded while the game runs. `--help` lists the options (--api, --headless, --capture...).
#include <orosmo/orosmo.hpp>

struct Main : oro::Scene
{
    void start() override
    {
        using namespace oro;
        cube({.color = Color::orange});
        sunLight({-0.5f, -0.8f, -0.4f});
        ambientLight(0.3f);
        placeCamera({2.0f, 2.0f, 4.0f}, {0.0f, 0.0f, 0.0f});
    }
};

int main(int argc, char **argv)
{
    oro::Game game("{{PROJECT_NAME}}", argc, argv);
    game.addScene<Main>("main");
    return game.run("main");
}
