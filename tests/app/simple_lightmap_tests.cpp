// M10 L7c-7 (REN-16, A138) : lightmaps dans l'API simple et dans `Application`. `Entity::setContributeGI` (Shadow::Static implicite,
// maillage propre avec UV2), `Game::enableBakedLighting(quality)` (Medium par défaut, `lightmapSettings()`), `Group::setContributeGI`,
// `Scene::lightmapResolution` ; le programme lancé avec --bake-lighting cuit les lightmaps des objets qui contribuent dans le même
// fichier (« OGBL » v2) ; relancé, il les lit : l'objet montre sa lightmap (pixel attendu), repli si la scène a changé. Sans objet
// qui contribue, rien ne change (fichier sans lightmap, mêmes octets d'une cuisson à l'autre).
// Suites : « app/simple » (sans GPU) et « app/simple/gpu » (headless, OpenGL et Vulkan, validation à 0).
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/log.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/baked_lighting.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/lightmap_feature.hpp>
#include <orosmo/renderer/lightmap_gpu_tracer.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;
namespace rd = orosmo::renderer;
namespace fs = std::filesystem;

namespace
{

struct StepsLm
{
    std::function<void(Scene &)> start;
    std::vector<Entity> made; // ce que la scène a fait, pour le test
};

struct ProbeLm : Scene
{
    void start() override
    {
        if (data<StepsLm>().start)
            data<StepsLm>().start(*this);
    }
    using Scene::ambientLight;
    using Scene::bakedLighting;
    using Scene::cube;
    using Scene::data;
    using Scene::group;
    using Scene::irradianceVolume;
    using Scene::lightmapResolution;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::sunLight;
};

app::ApplicationSettings settingsLm(rhi::Backend backend, const orosmo::core::IClock *clock, bool bake,
                                    std::optional<rd::Lightmapper> lightmapper = std::nullopt)
{
    app::ApplicationSettings s;
    s.title = "m10-l7c7 test";
    s.width = 96;
    s.height = 96;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = bake ? 0 : 100000;
    s.clock = clock;
    s.maxFrameDelta = std::chrono::seconds(2);
    s.bakeLighting = bake;
    s.lightmapper = lightmapper; // M10 bis L14 : --lightmapper
    return s;
}

struct DrivenLm
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    DrivenLm(rhi::Backend backend, bool bake, std::optional<rd::Lightmapper> lightmapper = std::nullopt)
        : game(settingsLm(backend, &clock, bake, lightmapper))
    {
        game.addScene<ProbeLm>("probe");
    }
    ~DrivenLm() { game.detach(); }
    DrivenLm(const DrivenLm &) = delete;
    DrivenLm &operator=(const DrivenLm &) = delete;

    StepsLm &steps() { return game.data<StepsLm>(); }
    void start()
    {
        auto created = app::Application::create(game.settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        auto attached = game.attach(*application, "probe");
        INFO((attached ? std::string() : attached.error().message));
        REQUIRE(attached.has_value());
    }
    bool step()
    {
        clock.advance(std::chrono::microseconds(16667));
        auto frame = application->frame();
        INFO((frame ? std::string() : frame.error().message));
        REQUIRE(frame.has_value());
        return *frame;
    }
    rd::Image picture(int frames = 3)
    {
        for (int i = 0; i < frames; ++i)
            step();
        auto image = application->readOutput();
        REQUIRE(image.has_value());
        return *image;
    }
    const app::MeshRenderer *renderer(const Entity &entity) const
    {
        return std::as_const(application->world()).get(entity, application->components().mesh);
    }
};

// Réglages rapides pour les tests (la qualité par défaut, Medium, est vérifiée à part).
void quickLightmaps(Game &game)
{
    rd::LightmapSettings &s = game.lightmapSettings();
    s.texelsPerUnit = 4.0f;
    s.directSamples = s.indirectSamples = s.environmentSamples = 16;
    s.bounces = 1;
}

fs::path fileFor(rhi::Backend backend, const char *name)
{
    return fs::temp_directory_path() / "orosmo_l7c7_simple" / (std::string(rhi::toString(backend)) + "_" + name + ".oglight");
}

std::vector<char> bytesOf(const fs::path &file)
{
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Journal (M10 bis L14 : traceur pris par une cuisson) : nombre de fois que des messages qui contiennent `text` ont été écrits.
// Le journal regroupe un message identique à un message récent (`repetition`, sans nouveau numéro d'ordre) : les répétitions
// sont comptées, pour qu'une deuxième cuisson au même message compte aussi (revue de la PR #152).
std::size_t timesSaidL14(std::string_view text)
{
    std::size_t count = 0;
    for (const orosmo::core::Logger::Record &record : orosmo::core::Logger::RecordsSince(0))
        count += record.message.find(text) != std::string::npos ? record.repetition : 0;
    return count;
}

// Programme lancé avec --bake-lighting : il tourne jusqu'à l'écriture du fichier, puis s'arrête. M10 bis L14 : `lightmapper` du
// programme (`lightmapSettings().lightmapper`) et celui de la ligne de commande (`--lightmapper`, vide : absent).
// Rend vrai si le périphérique de l'application peut cuire sur le GPU (`gpuLightmapperSupported`, règle 11).
bool bakeWith(rhi::Backend backend, const std::function<void(Scene &)> &scene, const fs::path &file, bool shadows = false,
              rd::Lightmapper lightmapper = rd::Lightmapper::kCpu, std::optional<rd::Lightmapper> commandLine = std::nullopt)
{
    std::error_code ec;
    fs::remove(file, ec);
    DrivenLm d(backend, true, commandLine);
    d.game.enableBakedLighting();
    if (shadows)
        d.game.enableShadows();
    quickLightmaps(d.game);
    d.game.lightmapSettings().lightmapper = lightmapper;
    d.steps().start = scene;
    d.start();
    int frames = 0;
    while (d.step() && frames < 300)
        ++frames;
    INFO("frames ", frames);
    CHECK(frames < 300);
    CHECK_FALSE(d.application->bakingLighting());
    CHECK(fs::is_regular_file(file));
    CHECK(d.application->device().validationErrorCount() == 0);
    CHECK(d.game.error().empty());
    return rd::gpuLightmapperSupported(d.application->device().capabilities());
}

// Un sol gris (0,5) qui remplit l'image vue d'en haut, qui contribue ; un soleil Baked tombant droit (n·l = 1) ; sans ambiante.
// Sa lightmap vaut l'intensité du soleil partout : lue, le sol a la couleur d'une ambiante blanche de cette intensité (la
// lightmap prend la place de l'ambiante dans les programmes).
void litFloor(Scene &scene, const std::string &file)
{
    ProbeLm &s = static_cast<ProbeLm &>(scene);
    s.data<StepsLm>().made.push_back(s.plane({.size = {30.0f, 1.0f, 30.0f}, .color = Color::grey}).setContributeGI(true));
    s.sunLight({0.0f, -1.0f, 0.0f}, Color::white, 0.8f).setLightMode(LightMode::Baked);
    s.ambientLight(0.0f);
    s.placeCamera({0.0f, 6.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
    s.bakedLighting(file);
}

// La référence : le même sol, éclairé par une ambiante blanche de l'intensité du soleil, sans lightmap.
void ambientFloor(Scene &scene)
{
    ProbeLm &s = static_cast<ProbeLm &>(scene);
    s.plane({.size = {30.0f, 1.0f, 30.0f}, .color = Color::grey});
    s.ambientLight(0.8f);
    s.placeCamera({0.0f, 6.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
}

// Une pièce : sol blanc, mur rouge, bloc ; tous contribuent ; soleil Baked oblique ; grille de sondes (pour les objets dynamiques),
// sauf avec `probes` faux (lightmaps seules : cuisson plus courte, M10 bis L14).
void room(Scene &scene, const std::string &file, float blockX = 0.6f, bool probes = true)
{
    ProbeLm &s = static_cast<ProbeLm &>(scene);
    StepsLm &steps = s.data<StepsLm>();
    steps.made.push_back(s.plane({.size = {8.0f, 1.0f, 8.0f}, .color = Color::white}).setContributeGI(true));
    steps.made.push_back(s.cube({.position = {-1.5f, 1.5f, 0.0f}, .size = {0.6f, 3.0f, 6.0f}, .color = Color::red}).setContributeGI(true));
    steps.made.push_back(s.cube({.position = {blockX, 0.5f, 0.0f}, .size = {1.0f, 1.0f, 1.0f}, .color = Color::blue}).setContributeGI(true));
    s.sunLight({0.6f, -1.0f, -0.2f}, Color::white, 1.0f).setLightMode(LightMode::Baked);
    s.ambientLight(0.1f);
    s.placeCamera({1.5f, 4.0f, 3.0f}, {0.0f, 0.0f, 0.0f});
    if (probes)
        s.irradianceVolume({-3.0f, 0.0f, -3.0f}, {3.0f, 3.0f, 3.0f}, 1.5f);
    s.bakedLighting(file);
}

int centrePixel(const rd::Image &image, int channel)
{
    const std::size_t i = (static_cast<std::size_t>(image.height / 2) * image.width + image.width / 2) * 4 + static_cast<std::size_t>(channel);
    return image.rgba[i];
}

int largestDifferenceLm(const rd::Image &a, const rd::Image &b)
{
    REQUIRE(a.rgba.size() == b.rgba.size());
    int largest = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
        largest = std::max(largest, std::abs(static_cast<int>(a.rgba[i]) - static_cast<int>(b.rgba[i])));
    return largest;
}

} // namespace

// L'atelier de tools/e2e/bake (exemple du guide) : sol, mur et établi qui contribuent, soleil Baked, sans grille.
void workshop(Scene &scene, const std::string &file)
{
    ProbeLm &s = static_cast<ProbeLm &>(scene);
    s.plane({.size = {6.0f, 1.0f, 6.0f}, .color = Color::white}).setContributeGI();
    s.cube({.position = {-1.2f, 1.0f, 0.0f}, .size = {0.4f, 2.0f, 5.0f}, .color = Color::orange}).setContributeGI();
    s.cube({.position = {0.6f, 0.4f, 0.3f}, .size = {1.2f, 0.8f, 0.8f}, .color = Color::blue}).setContributeGI();
    s.sunLight({0.5f, -1.0f, -0.3f}).setLightMode(LightMode::Baked);
    s.ambientLight(0.15f);
    s.placeCamera({2.0f, 3.0f, 3.5f}, {-0.2f, 0.3f, 0.0f});
    s.lightmapResolution(16.0f);
    s.bakedLighting(file);
}

TEST_SUITE("app/simple")
{
    TEST_CASE("M10-L7c7 lightmap quality : Medium by default (A138), enableBakedLighting(quality) gives the preset, every field "
              "stays tunable ; --bake-quality is noted and maps low, medium, high to Preview, Medium, High")
    {
        const rd::LightmapSettings medium = rd::LightmapSettings::fromQuality(rd::LightmapQuality::kMedium);
        Game game(app::ApplicationSettings{});
        CHECK(game.lightmapSettings().texelsPerUnit == medium.texelsPerUnit);
        CHECK(game.lightmapSettings().indirectSamples == 64);
        CHECK(game.lightmapSettings().bounces == 2);
        game.enableBakedLighting();
        CHECK(game.lightmapSettings().texelsPerUnit == 10.0f);
        game.enableBakedLighting(BakedLightingQuality::Preview);
        CHECK(game.lightmapSettings().texelsPerUnit == 5.0f);
        CHECK(game.lightmapSettings().indirectSamples == 16);
        CHECK(game.lightmapSettings().bounces == 1);
        game.enableBakedLighting(BakedLightingQuality::High);
        CHECK(game.lightmapSettings().texelsPerUnit == 20.0f);
        CHECK(game.lightmapSettings().bounces == 3);
        game.lightmapSettings().indirectSamples = 512; // un champ réglé à la main
        CHECK(game.lightmapSettings().indirectSamples == 512);

        CHECK((app::lightmapQuality(app::BakeQuality::kLow) == rd::LightmapQuality::kPreview));
        CHECK((app::lightmapQuality(app::BakeQuality::kMedium) == rd::LightmapQuality::kMedium));
        CHECK((app::lightmapQuality(app::BakeQuality::kHigh) == rd::LightmapQuality::kHigh));
        app::ApplicationSettings plain;
        const char *none[] = {"game"};
        REQUIRE(app::parseArguments(plain, 1, none).has_value());
        CHECK_FALSE(plain.bakeQualityGiven);
        app::ApplicationSettings given;
        const char *low[] = {"game", "--bake-quality", "low"};
        REQUIRE(app::parseArguments(given, 3, low).has_value());
        CHECK(given.bakeQualityGiven);
        CHECK((given.bakeQuality == app::BakeQuality::kLow));
    }
}

TEST_SUITE("app/simple")
{
    TEST_CASE("M10bis-L20 Game::setLightmapper (A155 point 6) : oro::Lightmapper Cpu, Gpu, Auto set lightmapSettings().lightmapper, "
              "kept by a later enableBakedLighting, also when written by hand (review of #156) ; the CPU stays the default")
    {
        Game game(app::ApplicationSettings{});
        CHECK((game.lightmapper() == Lightmapper::Cpu)); // le défaut (A155 point 1)
        CHECK((game.lightmapSettings().lightmapper == rd::Lightmapper::kCpu));
        CHECK(&game.setLightmapper(Lightmapper::Gpu) == &game); // s'enchaîne, comme les autres réglages du jeu
        CHECK((game.lightmapSettings().lightmapper == rd::Lightmapper::kGpu));
        CHECK((game.lightmapper() == Lightmapper::Gpu));
        game.enableBakedLighting(BakedLightingQuality::High); // la qualité refait les réglages, pas le traceur choisi
        CHECK((game.lightmapSettings().lightmapper == rd::Lightmapper::kGpu));
        CHECK(game.lightmapSettings().bounces == 3);
        game.setLightmapper(Lightmapper::Auto);
        CHECK((game.lightmapSettings().lightmapper == rd::Lightmapper::kAuto));
        CHECK((game.lightmapper() == Lightmapper::Auto));
        game.setLightmapper(Lightmapper::Cpu);
        CHECK((game.lightmapSettings().lightmapper == rd::Lightmapper::kCpu));
        // Le champ réglé à la main (l'autre façon documentée) se lit aussi par `lightmapper()` et n'est pas écrasé par un
        // `enableBakedLighting` appelé après (revue de #156) ; sans réglage, `enableBakedLighting` laisse le CPU.
        Game other(app::ApplicationSettings{});
        other.lightmapSettings().lightmapper = rd::Lightmapper::kGpu;
        CHECK((other.lightmapper() == Lightmapper::Gpu));
        other.enableBakedLighting(BakedLightingQuality::High);
        CHECK((other.lightmapSettings().lightmapper == rd::Lightmapper::kGpu));
        CHECK(other.lightmapSettings().bounces == 3);
        other.lightmapSettings().lightmapper = rd::Lightmapper::kAuto;
        other.enableBakedLighting();
        CHECK((other.lightmapSettings().lightmapper == rd::Lightmapper::kAuto));
        Game plain(app::ApplicationSettings{});
        plain.enableBakedLighting();
        CHECK((plain.lightmapSettings().lightmapper == rd::Lightmapper::kCpu));
    }
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("M10-L7c7 setContributeGI : a mesh of its own with lightmap UVs, drawn alone, Shadow::Static implied unless the object or "
              "its group chose ; Group::setContributeGI ; setReceiveGI, setLightmapScale, setLightmapResolution ; false gives back the "
              "shape as it was")
    {
        REQUIRE_GPU_ALLOWED();
        const std::vector<rhi::Backend> backends = tests::backendsToRun();
        if (backends.empty())
            return; // aucun backend (CI sans GPU) : cas sauté, pas de front() sur un vecteur vide
        const rhi::Backend backend = backends.front();
        DrivenLm d(backend, false);
        d.game.enableShadows();
        d.steps().start = [](Scene &scene)
        {
            ProbeLm &s = static_cast<ProbeLm &>(scene);
            StepsLm &steps = s.data<StepsLm>();
            steps.made.push_back(s.cube({.position = {0.0f, 0.5f, 0.0f}}));                                        // 0 : plain, instanced
            steps.made.push_back(s.cube({.position = {2.0f, 0.5f, 0.0f}}).setShadow(Shadow::Dynamic));            // 1 : chose Dynamic
            Group decor = s.group("decor");
            decor.setContributeGI(true);
            steps.made.push_back(decor.cube({.position = {-2.0f, 0.5f, 0.0f}}));                                  // 2 : by its group
            steps.made.push_back(s.sunLight({0.0f, -1.0f, 0.0f}));                                                 // 3 : a light
            s.placeCamera({0.0f, 3.0f, 5.0f}, {0.0f, 0.0f, 0.0f});
        };
        d.start();
        d.step();
        const std::vector<Entity> made = d.steps().made;
        REQUIRE(made.size() == 4);
        const app::MeshRenderer *before = d.renderer(made[0]);
        REQUIRE(before != nullptr);
        CHECK((before->mode == app::DrawMode::kInstanced));
        CHECK_FALSE(before->contributeGI);
        CHECK_FALSE(before->staticShadow);

        made[0].setContributeGI(true).setReceiveGI(ReceiveGI::LightProbes).setLightmapScale(2.0f).setLightmapResolution(32);
        made[1].setContributeGI(true);
        const app::MeshRenderer *lit = d.renderer(made[0]);
        REQUIRE(lit != nullptr);
        CHECK(lit->contributeGI);
        CHECK(made[0].contributeGI());
        CHECK((lit->mode == app::DrawMode::kSingle)); // drawn alone, with its own mesh
        CHECK(lit->staticShadow);                     // Shadow::Static implied
        CHECK((lit->receiveGI == app::ReceiveGI::kLightProbes));
        CHECK(lit->lightmapScale == 2.0f);
        CHECK(lit->lightmapResolution == 32);
        const rd::Mesh *mesh = d.application->mesh(lit->mesh);
        REQUIRE(mesh != nullptr);
        CHECK(mesh->hasLightmapUvs());
        CHECK_FALSE(d.renderer(made[1])->staticShadow); // its own Dynamic wins
        CHECK(d.renderer(made[1])->contributeGI);
        CHECK(d.renderer(made[2])->contributeGI);      // its group's
        CHECK(d.renderer(made[2])->staticShadow);
        made[0].setInstanced(true); // refused while it contributes (logged)
        CHECK((d.renderer(made[0])->mode == app::DrawMode::kSingle));
        made[3].setContributeGI(true); // a light : refused (logged)
        CHECK_FALSE(made[3].contributeGI());
        made[0].setLightmapScale(-1.0f); // refused
        CHECK(d.renderer(made[0])->lightmapScale == 2.0f);
        d.picture(2);

        made[0].setContributeGI(false); // back as it was : instanced again
        CHECK_FALSE(d.renderer(made[0])->contributeGI);
        CHECK((d.renderer(made[0])->mode == app::DrawMode::kInstanced));
        d.picture(2);
        CHECK(d.application->device().validationErrorCount() == 0);
        CHECK(d.game.error().empty());
    }

    TEST_CASE("M10-L7c7 --bake-lighting bakes the lightmaps of the objects that contribute into the same file (OGBL v2) ; loaded, "
              "the object reads its lightmap : the expected pixel, with and without shadows ; switched off, black")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            for (const bool shadows : {false, true})
            {
                CAPTURE(shadows);
                const fs::path file = fileFor(backend, shadows ? "floor_shadows" : "floor");
                bakeWith(backend, [file](Scene &s) { litFloor(s, file.string()); }, file, shadows);
                auto data = rd::loadBakedLighting(file);
                REQUIRE(data.has_value());
                CHECK_FALSE(data->volume.has_value()); // no irradiance volume : lightmaps only
                REQUIRE(data->lightmaps.has_value());
                CHECK(data->lightmaps->objects.size() == 1);
                CHECK(data->lightmaps->fingerprint.objects.size() == 1);
                // The texel at the centre of the floor : the sun, straight down, n·l = 1.
                CHECK(rd::sampleLightmap(*data->lightmaps, 0, {0.5f, 0.5f}).g == doctest::Approx(0.8f).epsilon(0.01));

                rd::Image reference;
                {
                    DrivenLm d(backend, false);
                    if (shadows)
                        d.game.enableShadows();
                    d.steps().start = [](Scene &s) { ambientFloor(s); };
                    d.start();
                    reference = d.picture();
                }
                DrivenLm d(backend, false);
                d.game.enableBakedLighting();
                if (shadows)
                    d.game.enableShadows();
                d.steps().start = [file](Scene &s) { litFloor(s, file.string()); };
                d.start();
                const rd::Image read = d.picture();
                rd::LightmapFeature *lightmaps = d.application->lightmaps();
                REQUIRE(lightmaps != nullptr);
                CHECK(lightmaps->active());
                CHECK(d.application->globalIllumination() != nullptr);
                CHECK((d.application->sceneSystem().lights().bakedLighting() == rd::BakedLightingState::kLoaded));
                const app::MeshRenderer *floor = d.renderer(d.steps().made.at(0));
                REQUIRE(floor != nullptr);
                CHECK(floor->lightmapIndex == 0);
                INFO("read " << centrePixel(read, 1) << ", reference " << centrePixel(reference, 1));
                CHECK(centrePixel(reference, 1) > 60);
                CHECK(std::abs(centrePixel(read, 1) - centrePixel(reference, 1)) <= 2);
                CHECK(largestDifferenceLm(read, reference) <= 3);
                // Lightmaps off : the Baked sun no longer lights in real time, no ambient : black.
                lightmaps->setEnabled(false);
                const rd::Image off = d.picture();
                CHECK(centrePixel(off, 1) <= 3);
                // On again : the floor reads its lightmap again (review of PR #170 : the variant with lightmap followed by the
                // application was dropped while the lightmaps were off, and the floor stayed black).
                lightmaps->setEnabled(true);
                const rd::Image again = d.picture();
                INFO("again " << centrePixel(again, 1));
                CHECK(largestDifferenceLm(again, read) <= 1);
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            std::error_code ec;
            fs::remove_all(fileFor(backend, "x").parent_path(), ec);
        }
    }

    TEST_CASE("M10-L7c7 a room whose objects contribute : the same bytes at two bakes ; loaded, each object reads its lightmap, the "
              "sharp baked shadow of the block is on the floor ; a moved object : fallback (warning, no lightmap, the probes)")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const fs::path first = fileFor(backend, "room1");
            const fs::path second = fileFor(backend, "room2");
            bakeWith(backend, [first](Scene &s) { room(s, first.string()); }, first);
            bakeWith(backend, [second](Scene &s) { room(s, second.string()); }, second);
            const std::vector<char> bytes = bytesOf(first);
            CHECK(bytes.size() > 1000);
            CHECK(bytes == bytesOf(second)); // déterminisme (règle 9) : sondes sur un même GPU (G972) et lightmaps
            auto data = rd::loadBakedLighting(first);
            REQUIRE(data.has_value());
            CHECK(data->volume.has_value());
            REQUIRE(data->lightmaps.has_value());
            CHECK(data->lightmaps->objects.size() == 3);

            rd::Image lit;
            {
                DrivenLm d(backend, false);
                d.game.enableBakedLighting();
                d.steps().start = [first](Scene &s) { room(s, first.string()); };
                d.start();
                lit = d.picture();
                REQUIRE(d.application->lightmaps() != nullptr);
                CHECK(d.application->lightmaps()->active());
                std::vector<std::uint32_t> indices;
                for (const Entity &e : d.steps().made)
                    indices.push_back(d.renderer(e)->lightmapIndex);
                std::sort(indices.begin(), indices.end());
                CHECK(indices == std::vector<std::uint32_t>{0, 1, 2}); // each object, its own
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            rd::Image fallback;
            {
                DrivenLm d(backend, false);
                d.game.enableBakedLighting();
                d.steps().start = [first](Scene &s) { room(s, first.string(), 1.2f); }; // the block moved
                d.start();
                fallback = d.picture();
                REQUIRE(d.application->lightmaps() != nullptr);
                CHECK_FALSE(d.application->lightmaps()->active());
                CHECK(d.application->lightmaps()->mismatchWarned());
                for (const Entity &e : d.steps().made)
                    CHECK(d.renderer(e)->lightmapIndex == app::kNoLightmap);
                CHECK((d.application->sceneSystem().lights().bakedLighting() == rd::BakedLightingState::kLoaded)); // the grid
                CHECK(d.application->device().validationErrorCount() == 0);
            }
            // The sharp shadow of the block : darker pixels on the floor with the lightmaps than with the grid alone.
            long long darkLit = 0, darkFallback = 0;
            for (std::size_t i = 0; i < lit.rgba.size(); i += 4)
            {
                darkLit += lit.rgba[i + 1] < 40 ? 1 : 0;
                darkFallback += fallback.rgba[i + 1] < 40 ? 1 : 0;
            }
            INFO("dark pixels : lightmaps " << darkLit << ", grid " << darkFallback);
            CHECK(darkLit > darkFallback);
            std::error_code ec;
            fs::remove_all(first.parent_path(), ec);
        }
    }

    TEST_CASE("M10-L7c7 without setContributeGI nothing changes : the file has no lightmap (the same bytes at two bakes, re-encoded "
              "the same), no lightmap plugin is added when it is read")
    {
        REQUIRE_GPU_ALLOWED();
        const auto scene = [](const fs::path &file)
        {
            return [file](Scene &scene)
            {
                ProbeLm &s = static_cast<ProbeLm &>(scene);
                s.plane({.size = {8.0f, 1.0f, 8.0f}, .color = Color::white});
                s.cube({.position = {-1.5f, 1.5f, 0.0f}, .size = {0.6f, 3.0f, 6.0f}, .color = Color::red});
                s.sunLight({-0.6f, -1.0f, -0.2f}, Color::white, 1.0f).setLightMode(LightMode::Baked);
                s.ambientLight(0.2f);
                s.placeCamera({1.5f, 2.0f, 3.0f}, {-0.6f, 0.3f, 0.0f});
                s.irradianceVolume({-3.0f, 0.0f, -3.0f}, {3.0f, 3.0f, 3.0f}, 1.5f);
                s.bakedLighting(file.string());
            };
        };
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const fs::path first = fileFor(backend, "plain1");
            const fs::path second = fileFor(backend, "plain2");
            bakeWith(backend, scene(first), first);
            bakeWith(backend, scene(second), second);
            const std::vector<char> bytes = bytesOf(first);
            CHECK(bytes == bytesOf(second));
            auto data = rd::loadBakedLighting(first);
            REQUIRE(data.has_value());
            CHECK(data->volume.has_value());
            CHECK_FALSE(data->lightmaps.has_value());
            const std::vector<std::byte> again = rd::encodeBakedLighting(*data);
            CHECK(std::equal(again.begin(), again.end(), bytes.begin(), bytes.end(),
                             [](std::byte a, char b) { return a == static_cast<std::byte>(b); }));
            DrivenLm d(backend, false);
            d.game.enableBakedLighting();
            d.steps().start = scene(first);
            d.start();
            d.picture();
            CHECK(d.application->lightmaps() == nullptr);
            CHECK((d.application->sceneSystem().lights().bakedLighting() == rd::BakedLightingState::kLoaded));
            CHECK(d.application->device().validationErrorCount() == 0);
            std::error_code ec;
            fs::remove_all(first.parent_path(), ec);
        }
    }

    TEST_CASE("M10bis-L14 the GPU lightmapper through the simple API (lightmapSettings().lightmapper) and --lightmapper : the room "
              "baked on the GPU is close to the CPU bake, the same bytes at two GPU bakes, --lightmapper wins both ways")
    {
        // Trois cuissons par API (le cas doit rester court sous les rasteriseurs logiciels de la CI) ; le CPU par défaut est vérifié
        // par « M10bis-L14 lightmapper choice… » et par les cas M10-L7c7 (journal « lightmapper cpu »).
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const fs::path gpu = fileFor(backend, "l14_gpu");
            const fs::path cli = fileFor(backend, "l14_cli");
            const fs::path cpu = fileFor(backend, "l14_cpu");
            // Traceur réellement pris : la ligne « Lightmaps baked: …, lightmapper <nom>, … » du journal, comptée avec ses
            // répétitions. Pièce sans grille de sondes : seules les lightmaps sont cuites (cas plus court sous Mesa).
            using Said = std::pair<std::size_t, std::size_t>;
            bool supported = true;
            const auto bakedWith = [&](const fs::path &file, rd::Lightmapper lightmapper, std::optional<rd::Lightmapper> commandLine)
            {
                const Said before{timesSaidL14("lightmapper cpu"), timesSaidL14("lightmapper gpu")};
                supported = bakeWith(backend, [file](Scene &s) { room(s, file.string(), 0.6f, false); }, file, false, lightmapper, commandLine);
                return Said{timesSaidL14("lightmapper cpu") - before.first, timesSaidL14("lightmapper gpu") - before.second};
            };
            // Règle 11 (revue de la PR #152) : le GPU n'est attendu que si `Capabilities` le permet ; sinon le CPU.
            const Said onGpu = bakedWith(gpu, rd::Lightmapper::kGpu, std::nullopt); // réglage du programme
            CHECK((onGpu == (supported ? Said{0, 1} : Said{1, 0})));
            if (!supported)
            {
                MESSAGE(std::string(rhi::toString(backend)), ": GPU lightmapper not supported by this device, CPU fallback checked");
                continue;
            }
            // --lightmapper l'emporte sur le réglage du programme, dans les deux sens.
            CHECK((bakedWith(cli, rd::Lightmapper::kCpu, rd::Lightmapper::kGpu) == Said{0, 1}));
            CHECK((bakedWith(cpu, rd::Lightmapper::kGpu, rd::Lightmapper::kCpu) == Said{1, 0}));
            const std::vector<char> gpuBytes = bytesOf(gpu);
            CHECK(gpuBytes.size() > 1000);
            CHECK(gpuBytes == bytesOf(cli)); // mêmes octets à deux cuissons GPU (même machine, G1181)
            // Sur cette pièce, les demi-flottants du fichier effacent souvent les derniers bits : le fichier du GPU peut être celui
            // du CPU à l'octet (mesuré sur Intel Arc : identique), sans que ce soit garanti (G1180).
            MESSAGE(std::string(rhi::toString(backend)), " room : GPU file ", std::string(gpuBytes == bytesOf(cpu) ? "identical to" : "different from"),
                    " the CPU file");
            auto a = rd::loadBakedLighting(cpu);
            auto b = rd::loadBakedLighting(gpu);
            REQUIRE(a.has_value());
            REQUIRE(b.has_value());
            REQUIRE(a->lightmaps.has_value());
            REQUIRE(b->lightmaps.has_value());
            REQUIRE(a->lightmaps->texels.size() == b->lightmaps->texels.size());
            double sumA = 0.0, sumB = 0.0;
            for (std::size_t i = 0; i < a->lightmaps->texels.size(); ++i)
            {
                sumA += rd::lightmapHalfValue(a->lightmaps->texels[i]);
                sumB += rd::lightmapHalfValue(b->lightmaps->texels[i]);
            }
            MESSAGE(std::string(rhi::toString(backend)), " room : texel sum CPU ", sumA, ", GPU ", sumB);
            CHECK(sumB == doctest::Approx(sumA).epsilon(1e-3));
            std::error_code ec;
            fs::remove_all(cpu.parent_path(), ec);
        }
    }

    TEST_CASE("M10-L7c7 pictures before / after of the workshop (OROSMO_TEST_DUMP=<folder>, for the devlog ; skipped without it)")
    {
        REQUIRE_GPU_ALLOWED();
        const char *folder = std::getenv("OROSMO_TEST_DUMP");
        if (folder == nullptr || *folder == '\0')
            return;
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const std::string tag(rhi::toString(backend));
            const fs::path file = fileFor(backend, "workshop");
            std::error_code ec;
            fs::remove(file, ec);
            const auto sized = [](DrivenLm &d)
            {
                d.game.setWindowSize(640, 400);
                d.game.enableShadows();
            };
            {
                DrivenLm d(backend, true);
                sized(d);
                d.game.enableBakedLighting(); // Medium, the default
                d.steps().start = [file](Scene &s) { workshop(s, file.string()); };
                const auto began = std::chrono::steady_clock::now();
                d.start();
                int frames = 0;
                while (d.step() && frames < 300)
                    ++frames;
                MESSAGE(tag, " : bake ", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count(),
                        " ms, file ", fs::file_size(file), " bytes");
            }
            rd::Image before, after;
            {
                DrivenLm d(backend, false);
                sized(d);
                d.steps().start = [file](Scene &s) { workshop(s, file.string()); };
                d.start();
                before = d.picture(5);
            }
            {
                DrivenLm d(backend, false);
                sized(d);
                d.game.enableBakedLighting();
                d.steps().start = [file](Scene &s) { workshop(s, file.string()); };
                d.start();
                after = d.picture(5);
                CHECK(d.application->lightmaps() != nullptr);
                CHECK(d.application->device().validationErrorCount() == 0);
            }
            const fs::path dir(folder);
            fs::create_directories(dir, ec);
            CHECK(rd::savePng(before, dir / ("m10-l7c7-avant-temps-reel-" + tag + ".png")).has_value());
            CHECK(rd::savePng(after, dir / ("m10-l7c7-apres-lightmaps-" + tag + ".png")).has_value());
            fs::remove(file, ec);
        }
    }
}
