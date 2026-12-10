// Journal de développement (site, `site/src/content/docs/journal/`) : paires d'images « avant / après » des lots de M10, rendues
// par l'API simple, sans fenêtre, en 960 × 540. Ce ne sont pas des tests : la suite est ignorée par défaut (`doctest::skip`) et
// n'écrit rien sans `OROSMO_JOURNAL_DIR`. « Avant » est l'effet éteint, qui donne l'image d'avant le lot (règle 2, prouvé par
// les tests de chaque lot) ; « après », l'effet demandé. Commande (après `make demo-test`, voir `site/README.md`, « Journal ») :
//   OROSMO_JOURNAL_DIR=<dossier> ENGINE_TEST_BACKENDS=vulkan apps/demo/bin/tests/tests --no-skip --test-suite=journal/gpu
// Une paire par lot : `--test-case='*M10-L4*'`.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/image.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

constexpr std::uint32_t kJournalWidth = 960;
constexpr std::uint32_t kJournalHeight = 540;

struct StepsJ
{
    std::function<void(Scene &)> start;
};

struct ProbeJ : Scene
{
    void start() override
    {
        if (data<StepsJ>().start)
            data<StepsJ>().start(*this);
    }
    using Scene::ambientLight;
    using Scene::areaLight;
    using Scene::cube;
    using Scene::irradianceVolume;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::pointLight;
    using Scene::reflectionProbe;
    using Scene::sphere;
    using Scene::spotLight;
    using Scene::sunLight;
};

app::ApplicationSettings settingsJ(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "journal m10";
    s.width = kJournalWidth;
    s.height = kJournalHeight;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = 100000;
    s.clock = clock;
    s.maxFrameDelta = std::chrono::seconds(2);
    return s;
}

// Un jeu de l'API simple réglé par `setup` (avant `run`), dont la scène est faite par `start`.
struct DrivenJ
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    DrivenJ(rhi::Backend backend, const std::function<void(Game &)> &setup, std::function<void(Scene &)> start)
        : game(settingsJ(backend, &clock))
    {
        game.addScene<ProbeJ>("journal");
        game.data<StepsJ>().start = std::move(start);
        if (setup)
            setup(game);
        auto created = app::Application::create(game.settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        auto attached = game.attach(*application, "journal");
        INFO((attached ? std::string() : attached.error().message));
        REQUIRE(attached.has_value());
    }
    ~DrivenJ() { game.detach(); }
    DrivenJ(const DrivenJ &) = delete;
    DrivenJ &operator=(const DrivenJ &) = delete;

    orosmo::renderer::Image picture(int frames)
    {
        for (int i = 0; i < frames; ++i)
        {
            clock.advance(std::chrono::microseconds(16667));
            auto frame = application->frame();
            INFO((frame ? std::string() : frame.error().message));
            REQUIRE(frame.has_value());
        }
        auto image = application->readOutput();
        REQUIRE(image.has_value());
        CHECK(application->device().validationErrorCount() == 0);
        CHECK(game.error().empty());
        return *image;
    }
};

// Le dossier de sortie, ou vide : rien n'est écrit.
std::filesystem::path journalDir()
{
    const char *folder = std::getenv("OROSMO_JOURNAL_DIR");
    return folder != nullptr ? std::filesystem::path(folder) : std::filesystem::path();
}

// Rend deux fois la scène `start(on)` du jeu réglé par `setup(on)`, effet éteint (`on` faux) puis demandé, et écrit
// `<nom>-avant.png` et `<nom>-apres.png` dans OROSMO_JOURNAL_DIR (premier backend de ENGINE_TEST_BACKENDS).
void capturePair(const std::string &name, const std::function<void(Game &, bool)> &setup,
                 const std::function<void(Scene &, bool)> &start, int frames = 8)
{
    REQUIRE_GPU_ALLOWED();
    const std::filesystem::path dir = journalDir();
    if (dir.empty())
    {
        MESSAGE("OROSMO_JOURNAL_DIR not set : nothing written");
        return;
    }
    std::filesystem::create_directories(dir);
    const rhi::Backend backend = tests::backendsToRun().front();
    MESSAGE(name << " : " << std::string(tests::backendName(backend)));
    for (const bool on : {false, true})
    {
        DrivenJ d(
            backend, [&setup, on](Game &g) { setup(g, on); }, [&start, on](Scene &scene) { start(scene, on); });
        const auto saved = orosmo::renderer::savePng(d.picture(frames), dir / (name + (on ? "-apres.png" : "-avant.png")));
        CHECK(saved.has_value());
    }
}

void floorOf(ProbeJ &s, float size = 24.0f)
{
    s.plane({.size = {size, 1.0f, size}, .color = Color{0.82f, 0.80f, 0.76f, 1.0f}});
}

constexpr Color kOrange{0.75f, 0.35f, 0.2f, 1.0f};
constexpr Color kBlue{0.3f, 0.5f, 0.75f, 1.0f};
constexpr Color kGrey{0.6f, 0.6f, 0.6f, 1.0f};
constexpr Color kGreen{0.4f, 0.6f, 0.35f, 1.0f};
constexpr Color kLight{0.85f, 0.85f, 0.85f, 1.0f};

} // namespace

TEST_SUITE("journal/gpu" * doctest::skip())
{
    // L1 : une ponctuelle au milieu d'objets, sans ombre (seul cas possible avant le lot) puis `Shadow::Cast`.
    TEST_CASE("journal M10-L1 point light shadow")
    {
        capturePair(
            "m10-l1-ponctuelle", [](Game &g, bool) { g.enableShadows(); },
            [](Scene &scene, bool cast) {
                ProbeJ &s = static_cast<ProbeJ &>(scene);
                floorOf(s);
                s.cube({.position = {-2.0f, 0.6f, 0.5f}, .size = {1.2f, 1.2f, 1.2f}, .color = kOrange});
                s.sphere({.position = {2.0f, 0.7f, 0.0f}, .size = {1.4f, 1.4f, 1.4f}, .color = kBlue});
                s.cube({.position = {0.3f, 1.0f, -2.2f}, .size = {0.4f, 2.0f, 0.4f}, .color = kGrey});
                s.cube({.position = {0.0f, 0.3f, 2.3f}, .size = {1.8f, 0.6f, 0.4f}, .color = kGreen});
                const Entity lamp = s.pointLight({0.0f, 2.2f, 0.0f}, Color{1.0f, 0.9f, 0.75f, 1.0f}, 2.0f, 60.0f);
                if (cast)
                    lamp.setShadow(Shadow::Cast);
                s.ambientLight(0.06f);
                s.placeCamera({0.0f, 6.0f, 6.0f}, {0.0f, 0.0f, 0.3f});
            });
    }

    // L2 : un néon (4 × 0,3 m) à 1,4 m du sol entre trois cubes, sans ombres ; avant le lot, la seule lumière possible au même
    // endroit : une ponctuelle. Forces réglées pour un éclairement voisin du sol sous le centre (gris moyen mesuré : 164 et 152
    // sur 255, Vulkan).
    TEST_CASE("journal M10-L2 rect light")
    {
        capturePair("m10-l2-surface", [](Game &, bool) {},
                    [](Scene &scene, bool area) {
                        ProbeJ &s = static_cast<ProbeJ &>(scene);
                        floorOf(s);
                        s.cube({.position = {-1.5f, 0.4f, 1.0f}, .size = {0.8f, 0.8f, 0.8f}, .color = kOrange});
                        s.cube({.position = {1.5f, 0.4f, 1.0f}, .size = {0.8f, 0.8f, 0.8f}, .color = kBlue});
                        s.cube({.position = {0.0f, 0.4f, -1.4f}, .size = {0.8f, 0.8f, 0.8f}, .color = kGrey});
                        const Color neon{1.0f, 0.95f, 0.85f, 1.0f};
                        if (area)
                            s.areaLight({0.0f, 1.4f, 0.0f}, {0.0f, -1.0f, 0.0f}, 4.0f, 0.3f, neon, 8.0f, 60.0f);
                        else
                            s.pointLight({0.0f, 1.4f, 0.0f}, neon, 1.0f, 60.0f);
                        s.ambientLight(0.05f);
                        s.placeCamera({0.0f, 4.5f, 5.5f}, {0.0f, 0.3f, 0.0f});
                    });
    }

    // L3 : un sol métallique presque miroir sous des formes colorées, sans puis avec `enableReflections`.
    TEST_CASE("journal M10-L3 screen-space reflections")
    {
        capturePair(
            "m10-l3-ssr",
            [](Game &g, bool on) {
                if (on)
                    g.enableReflections(ReflectionQuality::High);
            },
            [](Scene &scene, bool) {
                ProbeJ &s = static_cast<ProbeJ &>(scene);
                s.plane({.size = {14.0f, 1.0f, 14.0f}, .color = Color::grey, .roughness = 0.08f, .metallic = 1.0f});
                s.cube({.position = {-1.4f, 0.7f, 0.0f}, .size = {1.4f, 1.4f, 1.4f}, .color = Color::red});
                s.sphere({.position = {1.3f, 0.6f, 0.4f}, .size = {1.2f, 1.2f, 1.2f}, .color = Color{0.2f, 0.45f, 0.85f, 1.0f}});
                s.cube({.position = {0.2f, 1.2f, -1.8f}, .size = {0.5f, 2.4f, 0.5f}, .color = Color{0.95f, 0.75f, 0.2f, 1.0f}});
                s.sunLight({-0.3f, -1.0f, -0.4f}, Color::white, 1.0f);
                s.ambientLight(0.3f);
                s.placeCamera({0.0f, 1.8f, 5.5f}, {0.0f, 0.5f, 0.0f});
            });
    }

    // L4 : un poteau, un cube suspendu et un muret sous un soleil de 6° ; bord fixe, puis pénombre qui s'élargit avec la distance.
    TEST_CASE("journal M10-L4 soft shadows")
    {
        capturePair(
            "m10-l4-pcss",
            [](Game &g, bool soft) {
                g.enableShadows();
                g.setSoftShadows(soft);
            },
            [](Scene &scene, bool) {
                ProbeJ &s = static_cast<ProbeJ &>(scene);
                floorOf(s);
                s.cube({.position = {-1.5f, 1.75f, 0.0f}, .size = {0.3f, 3.5f, 0.3f}, .color = kGrey});
                s.cube({.position = {1.4f, 2.6f, 0.4f}, .size = {1.0f, 1.0f, 1.0f}, .color = kOrange});
                s.cube({.position = {1.4f, 0.15f, 2.2f}, .size = {1.2f, 0.3f, 0.6f}, .color = kGreen});
                s.sunLight({0.45f, -1.0f, -0.55f}).setSourceAngle(6.0f);
                s.ambientLight(0.25f);
                s.placeCamera({0.0f, 5.0f, 6.0f}, {0.4f, 0.4f, -0.6f});
            });
    }

    // L5 : un cube rouge et un panneau bleuté qui luisent ; leur lueur éclaire le sol et les voisins quand on le demande. Bloom
    // éteint : le halo ne se confond pas avec la lumière.
    TEST_CASE("journal M10-L5 emissive lighting")
    {
        capturePair(
            "m10-l5-lueur", [](Game &g, bool) { g.setBloom(Bloom::Off); },
            [](Scene &scene, bool lights) {
                ProbeJ &s = static_cast<ProbeJ &>(scene);
                floorOf(s);
                s.cube({.position = {-1.3f, 0.5f, 0.0f}, .color = Color::grey, .glow = {Color{1.0f, 0.25f, 0.1f, 1.0f}, 1.5f, lights}});
                s.plane({.position = {1.5f, 1.4f, -0.5f},
                         .size = {1.6f, 1.0f, 1.6f},
                         .color = Color::grey,
                         .glow = {Color{0.7f, 0.85f, 1.0f, 1.0f}, 2.5f, lights}});
                s.sphere({.position = {1.5f, 0.45f, -0.5f}, .size = {0.9f, 0.9f, 0.9f}, .color = kLight});
                s.cube({.position = {0.1f, 0.6f, -2.0f}, .size = {0.5f, 1.2f, 0.5f}, .color = kLight});
                s.ambientLight(0.04f);
                s.placeCamera({0.0f, 4.0f, 6.0f}, {0.0f, 0.5f, -0.4f});
            });
    }

    // L6 : une boîte de Cornell ouverte en haut et devant (mur rouge, mur vert), éclairée par une lampe ombrée près du haut ;
    // avec la grille, la lumière rebondit. 90 images : la grille a convergé.
    TEST_CASE("journal M10-L6 probe global illumination")
    {
        capturePair(
            "m10-l6-gi",
            [](Game &g, bool gi) {
                g.enableShadows();
                if (gi)
                    g.enableGlobalIllumination(GlobalIlluminationQuality::High);
            },
            [](Scene &scene, bool) {
                ProbeJ &s = static_cast<ProbeJ &>(scene);
                s.plane({.size = {6.0f, 1.0f, 6.0f}, .color = kLight});
                s.cube({.position = {0.0f, 1.5f, -2.0f}, .size = {4.4f, 3.0f, 0.3f}, .color = kLight});
                s.cube({.position = {-2.0f, 1.5f, 0.0f}, .size = {0.3f, 3.0f, 4.4f}, .color = Color{0.8f, 0.1f, 0.08f, 1.0f}});
                s.cube({.position = {2.0f, 1.5f, 0.0f}, .size = {0.3f, 3.0f, 4.4f}, .color = Color{0.1f, 0.65f, 0.15f, 1.0f}});
                s.cube({.position = {-0.7f, 0.6f, -0.6f}, .size = {0.9f, 1.2f, 0.9f}, .color = kLight});
                s.cube({.position = {0.8f, 0.35f, 0.4f}, .size = {0.7f, 0.7f, 0.7f}, .color = kLight});
                s.pointLight({0.0f, 2.5f, 0.4f}, Color{1.0f, 0.95f, 0.88f, 1.0f}, 2.0f, 40.0f).setShadow(Shadow::Cast);
                s.ambientLight(0.05f);
                s.irradianceVolume({-1.9f, 0.0f, -1.9f}, {1.9f, 3.0f, 2.2f}, 0.6f);
                s.placeCamera({0.0f, 2.1f, 5.6f}, {0.0f, 1.0f, -0.5f});
            },
            90);
    }

    // L8 : un tabouret (assise et trois pieds fins) sous un projecteur lointain et très ouvert, qualité moyenne ; ombre
    // ordinaire (la tuile de tout le cône), puis une image dédiée par pièce, cadrée sur elle.
    TEST_CASE("journal M10-L8 dedicated shadows under a spot light")
    {
        capturePair(
            "m10-l8-dediee", [](Game &g, bool) { g.enableShadows(ShadowQuality::Medium); },
            [](Scene &scene, bool dedicated) {
                ProbeJ &s = static_cast<ProbeJ &>(scene);
                floorOf(s, 30.0f);
                const Color wood{0.6f, 0.42f, 0.25f, 1.0f};
                Entity parts[] = {
                    s.cube({.position = {0.0f, 0.9f, 0.0f}, .size = {0.8f, 0.06f, 0.8f}, .color = wood}),
                    s.cube({.position = {-0.33f, 0.45f, -0.33f}, .size = {0.05f, 0.9f, 0.05f}, .color = wood}),
                    s.cube({.position = {0.33f, 0.45f, -0.33f}, .size = {0.05f, 0.9f, 0.05f}, .color = wood}),
                    s.cube({.position = {0.0f, 0.45f, 0.33f}, .size = {0.05f, 0.9f, 0.05f}, .color = wood}),
                };
                for (Entity &p : parts)
                {
                    p.setInstanced(false);
                    if (dedicated)
                        p.setShadow(Shadow::Dedicated);
                }
                s.spotLight({-9.0f, 10.0f, 3.0f}, {0.9f, -1.0f, -0.3f}, 55.0f, Color{1.0f, 0.95f, 0.85f, 1.0f}, 10.0f, 250.0f);
                s.ambientLight(0.12f);
                s.placeCamera({1.3f, 1.6f, 1.7f}, {1.0f, 0.05f, -0.4f});
            });
    }
}
