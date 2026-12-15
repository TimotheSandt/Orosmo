// API-27 : préparer une scène sans figer le jeu. `static void preload(Preload &)`, `prepareScene`, `sceneProgress`,
// `changeScene` qui attend une scène en préparation, ce qui est préparé repris par `start` (aucune lecture de fichier), erreur de
// fichier manquant, scène jamais lancée, durée des images pendant la préparation d'une scène lourde. Sans GPU : `Preload`.
// GPU (headless) : OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "audio/test_sounds.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/assets/model.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/mesh_builder.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace as = orosmo::assets;
namespace rhi = orosmo::rhi;

namespace
{

// Files of the scenes (`preload` is static : it reads them here). Set before `addScene`, which calls it.
struct Files27
{
    static inline std::string model;   // a glTF
    static inline std::string texture; // a PNG
    static inline std::string sound;   // a WAV
    static inline std::vector<std::string> heavyModels;
    static inline std::vector<std::string> heavyTextures;
};

std::filesystem::path exampleAssets() { return tests::repoRoot(__FILE__) / "tools" / "engine-sdk" / "examples" / "complet" / "assets"; }

app::ApplicationSettings settings27(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "api-27 test";
    s.width = 160;
    s.height = 120;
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

struct Steps27
{
    std::string change; // the menu asks for this scene at its next update
    int menuUpdates = 0;
};

struct Menu27 : Scene
{
    void start() override
    {
        sunLight({-0.5f, -0.8f, -0.4f});
        ambientLight(0.3f);
        plane({.size = {10.0f, 1.0f, 10.0f}, .color = Color::green});
    }
    void update(float) override
    {
        Steps27 &steps = data<Steps27>();
        ++steps.menuUpdates;
        if (!steps.change.empty())
            changeScene(std::exchange(steps.change, {}));
    }
};

// What the scene uses, declared ; `start` makes the same : a model, an object and a group of files, a textured cube, a declared sound.
struct Level27 : Scene
{
    static void preload(Preload &p)
    {
        p.model(Files27::model);
        p.object("props/rocher");
        p.group("rochers");
        p.texture(Files27::texture);
    }
    static void sounds(Sounds &s) { s.add("tone", Files27::sound); }
    void start() override
    {
        model(Files27::model, {.position = {-2.0f, 0.0f, 0.0f}});
        object("props/rocher", {.position = {2.0f, 0.0f, 0.0f}});
        loadGroup("rochers");
        cube({.position = {0.0f, 0.5f, 2.0f}, .texture = Files27::texture});
        sunLight({-0.5f, -0.8f, -0.4f});
        ambientLight(0.3f);
        placeCamera({0.0f, 4.0f, 10.0f}, {0.0f, 0.0f, 0.0f});
    }
};

struct Broken27 : Scene
{
    static void preload(Preload &p) { p.model("no_such_model_api27.glb"); }
    void start() override { model("no_such_model_api27.glb"); }
};

struct Heavy27 : Scene
{
    static void preload(Preload &p)
    {
        for (const std::string &file : Files27::heavyModels)
            p.model(file);
        for (const std::string &file : Files27::heavyTextures)
            p.texture(file);
    }
    void start() override
    {
        float x = -6.0f;
        for (const std::string &file : Files27::heavyModels)
            model(file, {.position = {x += 1.5f, 0.0f, 0.0f}});
        for (const std::string &file : Files27::heavyTextures)
            cube({.position = {x += 1.5f, 0.5f, 0.0f}, .texture = file});
        sunLight({-0.5f, -0.8f, -0.4f});
        placeCamera({0.0f, 4.0f, 14.0f}, {0.0f, 0.0f, 0.0f});
    }
};

struct Driven27
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit Driven27(rhi::Backend backend) : game(settings27(backend, &clock))
    {
        game.setAssetDirectory(exampleAssets()).setAssetFiles(AssetFiles::Sources);
        game.enableShadows();
        game.addScene<Menu27>("menu").addScene<Level27>("level").addScene<Broken27>("broken").addScene<Heavy27>("heavy");
    }
    ~Driven27() { game.detach(); }

    void start(const std::string &scene)
    {
        auto created = app::Application::create(game.settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        auto attached = game.attach(*application, scene);
        INFO((attached ? std::string() : attached.error().message));
        REQUIRE(attached.has_value());
    }
    // One picture ; its duration (milliseconds, wall clock).
    double frame()
    {
        clock.advance(std::chrono::microseconds(16667));
        const auto begin = std::chrono::steady_clock::now();
        auto frame = application->frame();
        const auto end = std::chrono::steady_clock::now();
        INFO((frame ? std::string() : frame.error().message));
        REQUIRE(frame.has_value());
        return std::chrono::duration<double, std::milli>(end - begin).count();
    }
    // Pictures until the preparation of `scene` ends ; the duration of each.
    std::vector<double> prepare(const std::string &scene)
    {
        std::vector<double> took;
        float last = 0.0f;
        for (int i = 0; i < 3000 && game.sceneProgress(scene).state == PrepareState::Preparing; ++i)
        {
            took.push_back(frame());
            const SceneProgress progress = game.sceneProgress(scene);
            CHECK(progress.fraction >= last); // only grows
            CHECK(progress.fraction <= 1.0f);
            last = progress.fraction;
        }
        return took;
    }
    std::size_t models() const { return application->resources().animatedModels.size(); }
    std::size_t meshes() const { return application->resources().meshes.size(); }
};

struct Sound27
{
    tests::TempDir directory{"api27"};
    Sound27()
    {
        Files27::model = (exampleAssets() / "props" / "rocher_loin.glb").string();
        Files27::texture = (exampleAssets() / "props" / "pierre.png").string();
        Files27::sound = (directory.path / "tone.wav").string();
        tests::writeConstantWav(Files27::sound, 0.5f);
    }
};

std::vector<std::byte> bytesOf(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto *p = reinterpret_cast<const std::byte *>(raw.data());
    return {p, p + raw.size()};
}

// A picture of noise (does not compress : long to decode), the same at each run.
orosmo::renderer::Image noise(std::uint32_t size, std::uint32_t seed)
{
    orosmo::renderer::Image image;
    image.width = image.height = size;
    // Filled by push_back, not resize : GCC 13 with -fsanitize sees a memset into a region of size 0 (-Wstringop-overflow,
    // false positive) after resize.
    const std::size_t bytes = static_cast<std::size_t>(size) * size * 4;
    image.rgba.reserve(bytes);
    std::uint32_t state = seed * 2654435761u + 1u;
    for (std::size_t i = 0; i < bytes; ++i)
    {
        state = state * 1664525u + 1013904223u;
        image.rgba.push_back(static_cast<std::uint8_t>(state >> 24));
    }
    return image;
}

// Heavy files : `count` dense spheres (about 26 000 vertices) each with its own embedded 1024 x 1024 picture, and `textures`
// pictures of 1024 x 1024.
void makeHeavy(const std::filesystem::path &dir, int count, int textures)
{
    Files27::heavyModels.clear();
    Files27::heavyTextures.clear();
    for (int i = 0; i < count; ++i)
    {
        const std::filesystem::path png = dir / ("m" + std::to_string(i) + ".png");
        REQUIRE(orosmo::renderer::savePng(noise(1024, static_cast<std::uint32_t>(i)), png).has_value());
        orosmo::renderer::MeshBuilder builder;
        builder.addSphere(glm::vec3(0.5f), glm::vec4(1.0f), glm::vec3(0.0f), 160, 160);
        as::MeshPrimitive primitive;
        for (const auto &vertex : builder.vertices())
        {
            primitive.positions.push_back(vertex.position);
            primitive.normals.push_back(vertex.normal);
            primitive.uv0.push_back(vertex.uv);
        }
        primitive.indices = builder.indices();
        primitive.material = 0;
        as::Model model;
        model.meshes.push_back({"sphere", {primitive}});
        model.images.push_back({"noise", {}, bytesOf(png), "image/png"});
        model.textures.push_back({0, -1});
        model.materials.push_back({});
        model.materials.back().baseColor.texture = 0;
        model.nodes.resize(1);
        model.nodes[0].mesh = 0;
        model.scenes.push_back({"scene", {0}});
        model.defaultScene = 0;
        const std::filesystem::path glb = dir / ("m" + std::to_string(i) + ".glb");
        REQUIRE(as::saveGltf(model, glb).has_value());
        Files27::heavyModels.push_back(glb.string());
    }
    for (int i = 0; i < textures; ++i)
    {
        const std::filesystem::path png = dir / ("t" + std::to_string(i) + ".png");
        REQUIRE(orosmo::renderer::savePng(noise(1024, static_cast<std::uint32_t>(100 + i)), png).has_value());
        Files27::heavyTextures.push_back(png.string());
    }
}

} // namespace

TEST_SUITE("app/simple")
{
    TEST_CASE("API-27 Preload lists each thing once, in order, with the larger number of copies")
    {
        Preload p;
        p.model("a.glb")
            .object("props/rock", 2)
            .group("rocks")
            .texture("t.png")
            .sound("s.ogg")
            .object("props/rock", 1)
            .model("a.glb", 3)
            .model("");
        const auto &items = p.items();
        REQUIRE(items.size() == 5);
        CHECK((items[0].kind == Preload::Kind::Model));
        CHECK(items[0].copies == 3);
        CHECK((items[1].kind == Preload::Kind::Object));
        CHECK(items[1].name == "props/rock");
        CHECK(items[1].copies == 2);
        CHECK((items[2].kind == Preload::Kind::Group));
        CHECK((items[3].kind == Preload::Kind::Texture));
        CHECK((items[4].kind == Preload::Kind::Sound));
    }

    TEST_CASE("API-27 a game not attached prepares nothing and says so")
    {
        Game game(Game::simpleSettings("api-27"));
        game.addScene<Menu27>("menu");
        game.prepareScene("menu");
        CHECK((game.sceneProgress("menu").state == PrepareState::None));
        CHECK(game.loadStats().preparations == 0);
        CHECK(game.prepareBudget() == doctest::Approx(4.0f));
        CHECK(game.setPrepareBudget(-1.0f).prepareBudget() == 0.0f);
    }
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-27 a prepared scene: progress grows to 1, the change reads no file and makes nothing twice")
    {
        Sound27 files;
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            // Without preparation : what the change reads, and what the scene has once started.
            std::size_t plainModels = 0;
            std::size_t plainObjects = 0;
            double plainChange = 0.0;
            {
                Driven27 d(backend);
                d.start("menu");
                for (int i = 0; i < 3; ++i)
                    d.frame();
                const LoadStats before = d.game.loadStats();
                d.game.data<Steps27>().change = "level";
                d.frame(); // the menu asks ; the change happens at the start of the next picture
                plainChange = d.frame();
                REQUIRE(d.game.sceneName() == "level");
                const LoadStats after = d.game.loadStats();
                // The model, the object, the group, the sound ; the texture `pierre.png` is already in the cache (the rock's
                // material uses it), so the cube does not read it again.
                CHECK(after.fromFiles - before.fromFiles == 4);
                CHECK(after.fromPreparation == before.fromPreparation);
                plainModels = d.models();
                plainObjects = d.game.scene()->objectCount();
                CHECK(d.game.error().empty());
            }
            Driven27 d(backend);
            d.start("menu");
            for (int i = 0; i < 3; ++i)
                d.frame();
            CHECK((d.game.sceneProgress("level").state == PrepareState::None));
            d.game.prepareScene("level");
            SceneProgress progress = d.game.sceneProgress("level");
            CHECK((progress.state == PrepareState::Preparing));
            CHECK(progress.total == 2 * 5 + 1); // read and made : model, object, group, texture, sound ; the warm-up
            const std::vector<double> took = d.prepare("level");
            progress = d.game.sceneProgress("level");
            INFO(progress.error);
            REQUIRE((progress.state == PrepareState::Ready));
            CHECK(progress.ready());
            CHECK(progress.fraction == 1.0f);
            CHECK(progress.done == progress.total);
            CHECK(progress.current.empty());
            CHECK(d.game.sceneName() == "menu");
            d.game.prepareScene("level"); // ready already : nothing
            CHECK(d.game.loadStats().preparations == 1);

            const LoadStats before = d.game.loadStats();
            d.game.data<Steps27>().change = "level";
            d.frame();
            const double preparedChange = d.frame();
            REQUIRE(d.game.sceneName() == "level");
            const LoadStats after = d.game.loadStats();
            std::printf(
                "API-27 [%s] example's files: change without preparation %.2f ms ; prepared in %zu pictures, worst %.2f ms ; change "
                "once prepared %.2f ms ; taken from the preparation: %llu, read: %llu\n",
                rhi::toString(backend), plainChange, took.size(), *std::max_element(took.begin(), took.end()), preparedChange,
                static_cast<unsigned long long>(after.fromPreparation - before.fromPreparation),
                static_cast<unsigned long long>(after.fromFiles - before.fromFiles));
            CHECK(after.fromFiles == before.fromFiles); // nothing read again
            CHECK(after.fromPreparation > before.fromPreparation);
            CHECK(d.models() == plainModels); // every model made in advance was taken, none made twice
            CHECK(d.game.scene()->objectCount() == plainObjects);
            CHECK((d.game.sceneProgress("level").state == PrepareState::None)); // taken
            for (int i = 0; i < 3; ++i)
                d.frame();
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-27 changeScene to a scene being prepared: the current one goes on, then the change happens at once")
    {
        Sound27 files;
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven27 d(backend);
            d.game.setPrepareBudget(0.0f); // one step per picture : the wait lasts several pictures
            d.start("menu");
            d.frame();
            d.game.prepareScene("level");
            d.game.data<Steps27>().change = "level";
            int waited = 0;
            const LoadStats before = d.game.loadStats();
            for (int i = 0; i < 3000 && d.game.sceneName() == "menu"; ++i)
            {
                const int updates = d.game.data<Steps27>().menuUpdates;
                d.frame();
                if (d.game.sceneName() == "menu")
                {
                    ++waited;
                    CHECK(d.game.data<Steps27>().menuUpdates == updates + 1); // the menu still runs
                    CHECK((d.game.sceneProgress("level").state == PrepareState::Preparing));
                }
            }
            REQUIRE(d.game.sceneName() == "level");
            CHECK(waited >= 11); // one step per picture : at least as many pictures as steps
            CHECK(d.game.loadStats().fromFiles == before.fromFiles);
            CHECK(d.game.error().empty());
            CHECK(d.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("API-27 a missing file: Failed with its name, the game goes on; changeScene then fails as without preparation")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven27 d(backend);
            d.start("menu");
            d.frame();
            d.game.prepareScene("broken");
            d.game.prepareScene("nowhere"); // unknown : logged, nothing
            CHECK((d.game.sceneProgress("nowhere").state == PrepareState::None));
            (void)d.prepare("broken");
            const SceneProgress progress = d.game.sceneProgress("broken");
            REQUIRE((progress.state == PrepareState::Failed));
            CHECK(progress.error.find("no_such_model_api27.glb") != std::string::npos);
            CHECK(d.game.error().empty()); // never an error of the game
            d.frame();
            CHECK(d.game.sceneName() == "menu");
            d.game.data<Steps27>().change = "broken";
            d.frame();
            d.frame();
            CHECK(d.game.error().find("no_such_model_api27.glb") != std::string::npos); // as today
        }
    }

    TEST_CASE("API-27 a scene never started: dropping it, or the end of the game, frees what was made")
    {
        Sound27 files;
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven27 d(backend);
            d.start("menu");
            d.frame();
            const std::size_t models = d.models();
            const std::size_t meshes = d.meshes();
            d.game.prepareScene("level");
            (void)d.prepare("level");
            REQUIRE(d.game.sceneProgress("level").ready());
            CHECK(d.models() > models);
            CHECK(d.meshes() > meshes); // the warm-up's meshes, at least
            d.game.dropPreparedScene("level");
            CHECK((d.game.sceneProgress("level").state == PrepareState::None));
            CHECK(d.models() == models);
            CHECK(d.meshes() == meshes);
            for (int i = 0; i < 3; ++i)
                d.frame();

            // Dropped while its thread reads : stopped at once ; and one left ready until the end of the game.
            d.game.prepareScene("level");
            d.game.dropPreparedScene("level");
            CHECK(d.models() == models);
            d.game.prepareScene("level");
            (void)d.prepare("level");
            REQUIRE(d.game.sceneProgress("level").ready());
            d.game.detach();
            CHECK(d.models() == 0);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-27 a heavy scene: no long picture while it is prepared, a short change once it is")
    {
        tests::TempDir dir("api27_heavy");
        makeHeavy(dir.path, 6, 4);
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            double plainChange = 0.0;
            {
                Driven27 d(backend);
                d.start("menu");
                for (int i = 0; i < 3; ++i)
                    d.frame();
                d.game.data<Steps27>().change = "heavy";
                d.frame();
                plainChange = d.frame();
                REQUIRE(d.game.sceneName() == "heavy");
            }
            Driven27 d(backend);
            d.start("menu");
            for (int i = 0; i < 3; ++i)
                d.frame();
            d.game.prepareScene("heavy");
            const std::vector<double> took = d.prepare("heavy");
            REQUIRE(d.game.sceneProgress("heavy").ready());
            d.game.data<Steps27>().change = "heavy";
            d.frame();
            const double preparedChange = d.frame();
            REQUIRE(d.game.sceneName() == "heavy");
            std::vector<double> sorted = took;
            std::sort(sorted.begin(), sorted.end());
            const double worst = sorted.back();
            const double median = sorted[sorted.size() / 2];
            const auto longOnes = std::count_if(took.begin(), took.end(), [&](double ms) { return ms > plainChange / 2.0; });
            std::printf("API-27 [%s] heavy scene: change without preparation %.2f ms ; prepared in %zu pictures, median %.2f ms, worst "
                        "%.2f ms, %td above half the change ; change once prepared %.2f ms\n",
                        rhi::toString(backend), plainChange, took.size(), median, worst, longOnes, preparedChange);
            // A step is never cut (G699) : the first compilation of a material's program is one long picture, at most one per
            // kind of material (here : textured, plain). Every other picture stays within a small part of the change.
            CHECK(longOnes <= 2);
            CHECK(median < plainChange / 5.0);
            CHECK(worst < plainChange);
            // What is left : the pipelines of the first draw (G700). On a GPU, at most half the change ; on a software renderer
            // (CI), only shorter : its timings on a shared CPU vary too much for a ratio (Linux arm64 : 469 against 782 ms, G646).
            if (tests::isSoftwareRenderer(d.application->device().capabilities()))
            {
                CHECK(preparedChange < plainChange);
            }
            else
            {
                CHECK(preparedChange < plainChange / 2.0);
            }
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }
}
