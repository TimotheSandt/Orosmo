// API-35 : la version du jeu vient de l'unité de traduction qui fait le `Game` (son `main`), pas du moteur. Cette unité-ci est
// compilée comme un jeu de debug (sans NDEBUG, retiré avant tout en-tête) alors que les tests lient le moteur en release :
// `Game` y est une version de debug. Le pendant final est simple_build_final_tests.cpp. Sans GPU.
#undef NDEBUG

#include <doctest/doctest.h>

#include <orosmo/orosmo.hpp>

using namespace oro;

TEST_SUITE("app/simple")
{
    TEST_CASE("API-35 a game compiled without NDEBUG is a debug build, whatever the engine")
    {
        static_assert(detail::kGameBuildHere == GameBuild::Debug);
        // Réglages faits à la main : `Game(title)` et `simpleSettings` passeraient par `defaultSettings`, fonction inline dont
        // une autre unité des tests (view_host_tests.cpp, OROSMO_CUI_RELOADABLE) a une autre définition.
        Game game(orosmo::app::ApplicationSettings{});
        CHECK(game.build() == GameBuild::Debug);
        Game withOptions(orosmo::app::ApplicationSettings{}, 0, nullptr);
        CHECK(withOptions.build() == GameBuild::Debug);
        Game told(orosmo::app::ApplicationSettings{}, 0, nullptr, GameBuild::Final); // donnée : pour les tests
        CHECK(told.build() == GameBuild::Final);
    }
}
