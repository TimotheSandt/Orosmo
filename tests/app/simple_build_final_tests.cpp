// API-35 : la version du jeu vient de l'unité de traduction qui fait le `Game` (son `main`), pas du moteur. Cette unité-ci est
// compilée comme un jeu en version finale (NDEBUG, posé avant tout en-tête s'il ne l'est pas déjà) : `Game` y est une version
// finale, quelle que soit la version du moteur lié. Le pendant de debug est simple_build_debug_tests.cpp. Sans GPU.
#ifndef NDEBUG
#define NDEBUG
#endif

#include <doctest/doctest.h>

#include <orosmo/orosmo.hpp>

using namespace oro;

TEST_SUITE("app/simple")
{
    TEST_CASE("API-35 a game compiled with NDEBUG is a final build, whatever the engine")
    {
        static_assert(detail::kGameBuildHere == GameBuild::Final);
        // Réglages faits à la main : `Game(title)` et `simpleSettings` passeraient par `defaultSettings`, fonction inline dont
        // une autre unité des tests (view_host_tests.cpp, OROSMO_CUI_RELOADABLE) a une autre définition.
        Game game(orosmo::app::ApplicationSettings{});
        CHECK(game.build() == GameBuild::Final);
        Game withOptions(orosmo::app::ApplicationSettings{}, 0, nullptr);
        CHECK(withOptions.build() == GameBuild::Final);
        Game told(orosmo::app::ApplicationSettings{}, 0, nullptr, GameBuild::Debug); // donnée : pour les tests
        CHECK(told.build() == GameBuild::Debug);
        // `setDebugTools(true)` ne change pas la version du jeu (l'option `--desync-delay` reste refusée : simple_desync_tests).
        game.setDebugTools(true);
        CHECK(game.debugToolsEnabled());
        CHECK(game.build() == GameBuild::Final);
    }
}
