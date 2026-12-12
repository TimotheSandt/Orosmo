// Journal de développement (site, `site/src/content/journal/`) : paires d'images « avant / après » des lots de M10, rendues
// par l'API simple, sans fenêtre, en 960 × 540. La suite est ignorée par défaut (`doctest::skip`) ; lancée, elle vérifie que
// les deux images d'une paire sont alignées (`checkAligned`) et ne les écrit qu'avec `OROSMO_JOURNAL_DIR`. « Avant » est
// l'effet éteint, qui donne l'image d'avant le lot (règle 2, prouvé par les tests de chaque lot) ; « après », l'effet
// demandé. Commande (après `make demo-test`, voir `site/README.md`, « Journal ») :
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
#include <optional>
#include <string>
#include <utility>
#include <vector>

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

// Zone de l'image (pixels) que l'effet comparé ne touche pas.
struct Zone
{
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
};

std::uint8_t channelDelta(std::uint8_t a, std::uint8_t b)
{
    return static_cast<std::uint8_t>(a > b ? a - b : b - a);
}

// Pixel `i` égal (à 1 près par canal) au pixel `j` de `other`.
bool samePixel(const orosmo::renderer::Image &a, std::size_t i, const orosmo::renderer::Image &b, std::size_t j)
{
    for (std::size_t k = 0; k < 3; ++k)
    {
        if (channelDelta(a.rgba[i * 4 + k], b.rgba[j * 4 + k]) > 1)
            return false;
    }
    return true;
}

// Les deux images d'une paire ne diffèrent que par l'effet : même caméra, mêmes objets aux mêmes places.
// 1. Silhouette : les pixels du fond (couleur du coin haut gauche, la couleur d'effacement) sont exactement les mêmes dans les
//    deux images, et le fond n'est ni absent ni partout (sinon la vérification ne dirait rien du cadrage).
// 2. Zone : si la paire en donne une, cette zone, que l'effet ne touche pas, est identique (à 1 près par canal).
void checkAligned(const std::string &name, const orosmo::renderer::Image &avant, const orosmo::renderer::Image &apres,
                  const std::optional<Zone> &zone)
{
    INFO(name);
    REQUIRE(!avant.empty());
    REQUIRE(avant.width == apres.width);
    REQUIRE(avant.height == apres.height);
    const std::size_t pixels = static_cast<std::size_t>(avant.width) * avant.height;
    std::size_t background = 0;
    std::size_t silhouetteMismatch = 0;
    for (std::size_t i = 0; i < pixels; ++i)
    {
        const bool inAvant = samePixel(avant, i, avant, 0);
        const bool inApres = samePixel(apres, i, avant, 0);
        background += inAvant ? 1 : 0;
        silhouetteMismatch += inAvant != inApres ? 1 : 0;
    }
    CHECK(silhouetteMismatch == 0);
    CHECK(background > pixels / 100);
    CHECK(background < pixels - pixels / 100);
    if (!zone)
        return;
    REQUIRE(zone->x + zone->width <= avant.width);
    REQUIRE(zone->y + zone->height <= avant.height);
    std::size_t zoneMismatch = 0;
    for (std::uint32_t y = zone->y; y < zone->y + zone->height; ++y)
    {
        for (std::uint32_t x = zone->x; x < zone->x + zone->width; ++x)
        {
            const std::size_t i = static_cast<std::size_t>(y) * avant.width + x;
            zoneMismatch += samePixel(avant, i, apres, i) ? 0 : 1;
        }
    }
    CHECK(zoneMismatch == 0);
}

// Une paire avant / après. `scene` construit seule toute la scène, caméra comprise ; `setup` règle le jeu avant `run`. Les
// deux reçoivent `on` : c'est le seul paramètre qui change entre les deux images, et chaque scène ne s'en sert que pour
// l'effet comparé.
struct Pair
{
    std::string name;
    std::function<void(Game &, bool)> setup;
    std::function<void(ProbeJ &, bool)> scene;
    std::optional<Zone> untouched = std::nullopt;
    int frames = 8;
};

// Rend la paire deux fois, effet éteint (`on` faux, l'image d'avant le lot) puis demandé, vérifie l'alignement
// (`checkAligned`) et écrit `<nom>-avant.png` et `<nom>-apres.png` dans OROSMO_JOURNAL_DIR (premier backend de
// ENGINE_TEST_BACKENDS ; sans OROSMO_JOURNAL_DIR, la paire est rendue et vérifiée, rien n'est écrit).
void capturePair(const Pair &pair)
{
    REQUIRE_GPU_ALLOWED();
    const std::vector<rhi::Backend> backends = tests::backendsToRun();
    if (backends.empty())
        return; // aucun backend (CI sans GPU) : cas sauté, pas de front() sur un vecteur vide
    const rhi::Backend backend = backends.front();
    MESSAGE(pair.name << " : " << std::string(tests::backendName(backend)));
    orosmo::renderer::Image images[2];
    for (const bool on : {false, true})
    {
        DrivenJ d(
            backend, [&pair, on](Game &g) { pair.setup(g, on); },
            [&pair, on](Scene &scene) { pair.scene(static_cast<ProbeJ &>(scene), on); });
        images[on ? 1 : 0] = d.picture(pair.frames);
    }
    checkAligned(pair.name, images[0], images[1], pair.untouched);
    const std::filesystem::path dir = journalDir();
    if (dir.empty())
    {
        MESSAGE("OROSMO_JOURNAL_DIR not set : nothing written");
        return;
    }
    std::filesystem::create_directories(dir);
    CHECK(orosmo::renderer::savePng(images[0], dir / (pair.name + "-avant.png")).has_value());
    CHECK(orosmo::renderer::savePng(images[1], dir / (pair.name + "-apres.png")).has_value());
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
    // L1 : une ponctuelle au milieu d'objets, sans ombre (seul cas possible avant le lot) puis `Shadow::Cast`. Zone intacte :
    // le bas de l'image, hors des ombres.
    TEST_CASE("journal M10-L1 point light shadow")
    {
        capturePair({.name = "m10-l1-ponctuelle",
                     .setup = [](Game &g, bool) { g.enableShadows(); },
                     .scene =
                         [](ProbeJ &s, bool cast) {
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
                         },
                     .untouched = Zone{0, 440, 960, 100}});
    }

    // L2 : un néon (4 × 0,3 m) à 1,4 m du sol entre trois cubes, sans ombres ; avant le lot, la seule lumière possible au même
    // endroit : une ponctuelle. Forces réglées pour un éclairement voisin du sol sous le centre (gris moyen mesuré : 164 et 152
    // sur 255, Vulkan). La lumière change partout sur le sol : seule la silhouette est comparée.
    TEST_CASE("journal M10-L2 rect light")
    {
        capturePair({.name = "m10-l2-surface",
                     .setup = [](Game &, bool) {},
                     .scene =
                         [](ProbeJ &s, bool area) {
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
                         }});
    }

    // L3 : un sol métallique presque miroir sous des formes colorées, sans puis avec `enableReflections`. Zone intacte : le haut
    // de l'image (le fond et le haut des formes).
    TEST_CASE("journal M10-L3 screen-space reflections")
    {
        capturePair({.name = "m10-l3-ssr",
                     .setup =
                         [](Game &g, bool on) {
                             if (on)
                                 g.enableReflections(ReflectionQuality::High);
                         },
                     .scene =
                         [](ProbeJ &s, bool) {
                             s.plane({.size = {14.0f, 1.0f, 14.0f}, .color = Color::grey, .roughness = 0.08f, .metallic = 1.0f});
                             s.cube({.position = {-1.4f, 0.7f, 0.0f}, .size = {1.4f, 1.4f, 1.4f}, .color = Color::red});
                             s.sphere({.position = {1.3f, 0.6f, 0.4f},
                                       .size = {1.2f, 1.2f, 1.2f},
                                       .color = Color{0.2f, 0.45f, 0.85f, 1.0f}});
                             s.cube({.position = {0.2f, 1.2f, -1.8f},
                                     .size = {0.5f, 2.4f, 0.5f},
                                     .color = Color{0.95f, 0.75f, 0.2f, 1.0f}});
                             s.sunLight({-0.3f, -1.0f, -0.4f}, Color::white, 1.0f);
                             s.ambientLight(0.3f);
                             s.placeCamera({0.0f, 1.8f, 5.5f}, {0.0f, 0.5f, 0.0f});
                         },
                     .untouched = Zone{0, 0, 960, 260}});
    }

    // L4 : un poteau, un cube suspendu et un muret sous un soleil de 6° ; bord fixe, puis pénombre qui s'élargit avec la
    // distance. Zone intacte : le haut de l'image.
    TEST_CASE("journal M10-L4 soft shadows")
    {
        capturePair({.name = "m10-l4-pcss",
                     .setup =
                         [](Game &g, bool soft) {
                             g.enableShadows();
                             g.setSoftShadows(soft);
                         },
                     .scene =
                         [](ProbeJ &s, bool) {
                             floorOf(s);
                             s.cube({.position = {-1.5f, 1.75f, 0.0f}, .size = {0.3f, 3.5f, 0.3f}, .color = kGrey});
                             s.cube({.position = {1.4f, 2.6f, 0.4f}, .size = {1.0f, 1.0f, 1.0f}, .color = kOrange});
                             s.cube({.position = {1.4f, 0.15f, 2.2f}, .size = {1.2f, 0.3f, 0.6f}, .color = kGreen});
                             s.sunLight({0.45f, -1.0f, -0.55f}).setSourceAngle(6.0f);
                             s.ambientLight(0.25f);
                             s.placeCamera({0.0f, 5.0f, 6.0f}, {0.4f, 0.4f, -0.6f});
                         },
                     .untouched = Zone{0, 0, 960, 240}});
    }

    // L5 : un cube rouge et un panneau bleuté qui luisent ; leur lueur éclaire le sol et les voisins quand on le demande. Bloom
    // éteint : le halo ne se confond pas avec la lumière. Zone intacte : le haut de l'image (le fond et le bord du sol).
    TEST_CASE("journal M10-L5 emissive lighting")
    {
        capturePair({.name = "m10-l5-lueur",
                     .setup = [](Game &g, bool) { g.setBloom(Bloom::Off); },
                     .scene =
                         [](ProbeJ &s, bool lights) {
                             floorOf(s);
                             s.cube({.position = {-1.3f, 0.5f, 0.0f},
                                     .color = Color::grey,
                                     .glow = {Color{1.0f, 0.25f, 0.1f, 1.0f}, 1.5f, lights}});
                             s.plane({.position = {1.5f, 1.4f, -0.5f},
                                      .size = {1.6f, 1.0f, 1.6f},
                                      .color = Color::grey,
                                      .glow = {Color{0.7f, 0.85f, 1.0f, 1.0f}, 2.5f, lights}});
                             s.sphere({.position = {1.5f, 0.45f, -0.5f}, .size = {0.9f, 0.9f, 0.9f}, .color = kLight});
                             s.cube({.position = {0.1f, 0.6f, -2.0f}, .size = {0.5f, 1.2f, 0.5f}, .color = kLight});
                             s.ambientLight(0.04f);
                             s.placeCamera({0.0f, 4.0f, 6.0f}, {0.0f, 0.5f, -0.4f});
                         },
                     .untouched = Zone{0, 0, 960, 180}});
    }

    // L6 : une boîte de Cornell ouverte en haut et devant (mur rouge, mur vert), éclairée par une lampe ombrée près du haut ;
    // avec la grille, la lumière rebondit. 90 images : la grille a convergé. La lumière change dans toute la boîte : la zone
    // intacte est la bande gauche, hors de la boîte, et la silhouette de la boîte est comparée.
    TEST_CASE("journal M10-L6 probe global illumination")
    {
        capturePair({.name = "m10-l6-gi",
                     .setup =
                         [](Game &g, bool gi) {
                             g.enableShadows();
                             if (gi)
                                 g.enableGlobalIllumination(GlobalIlluminationQuality::High);
                         },
                     .scene =
                         [](ProbeJ &s, bool) {
                             const Color red{0.8f, 0.1f, 0.08f, 1.0f};
                             const Color green{0.1f, 0.65f, 0.15f, 1.0f};
                             s.plane({.size = {6.0f, 1.0f, 6.0f}, .color = kLight});
                             s.cube({.position = {0.0f, 1.5f, -2.0f}, .size = {4.4f, 3.0f, 0.3f}, .color = kLight});
                             s.cube({.position = {-2.0f, 1.5f, 0.0f}, .size = {0.3f, 3.0f, 4.4f}, .color = red});
                             s.cube({.position = {2.0f, 1.5f, 0.0f}, .size = {0.3f, 3.0f, 4.4f}, .color = green});
                             s.cube({.position = {-0.7f, 0.6f, -0.6f}, .size = {0.9f, 1.2f, 0.9f}, .color = kLight});
                             s.cube({.position = {0.8f, 0.35f, 0.4f}, .size = {0.7f, 0.7f, 0.7f}, .color = kLight});
                             s.pointLight({0.0f, 2.5f, 0.4f}, Color{1.0f, 0.95f, 0.88f, 1.0f}, 2.0f, 40.0f).setShadow(Shadow::Cast);
                             s.ambientLight(0.05f);
                             s.irradianceVolume({-1.9f, 0.0f, -1.9f}, {1.9f, 3.0f, 2.2f}, 0.6f);
                             s.placeCamera({0.0f, 2.1f, 5.6f}, {0.0f, 1.0f, -0.5f});
                         },
                     .untouched = Zone{0, 0, 250, 540},
                     .frames = 90});
    }

    // L8 : un tabouret (assise et trois pieds fins) sous un projecteur lointain et très ouvert, qualité moyenne ; ombre
    // ordinaire (la tuile de tout le cône), puis une image dédiée par pièce, cadrée sur elle. Zone intacte : la droite de
    // l'image, loin de l'ombre.
    TEST_CASE("journal M10-L8 dedicated shadows under a spot light")
    {
        capturePair({.name = "m10-l8-dediee",
                     .setup = [](Game &g, bool) { g.enableShadows(ShadowQuality::Medium); },
                     .scene =
                         [](ProbeJ &s, bool dedicated) {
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
                             s.spotLight({-9.0f, 10.0f, 3.0f}, {0.9f, -1.0f, -0.3f}, 55.0f, Color{1.0f, 0.95f, 0.85f, 1.0f}, 10.0f,
                                         250.0f);
                             s.ambientLight(0.12f);
                             s.placeCamera({1.3f, 1.6f, 1.7f}, {1.0f, 0.05f, -0.4f});
                         },
                     .untouched = Zone{600, 0, 360, 540}});
    }
}
