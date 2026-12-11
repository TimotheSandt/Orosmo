// M10 L7 : éclairage précalculé dans l'API simple (`Game::enableBakedLighting`, `Scene::bakedLighting`, `Entity::setLightMode`,
// option --bake-lighting). Le programme lancé avec --bake-lighting cuit la première scène, écrit son fichier et s'arrête ; relancé
// avec `enableBakedLighting`, il le lit sans capture : le sol près du mur rouge rosit comme avec l'éclairage global dynamique, une
// lumière Baked n'éclaire plus en temps réel (son apport vient du fichier). Sans `enableBakedLighting`, rien ne change (règle 2) ;
// fichier absent : comme sans lui. GPU (headless) : OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/baked_lighting.hpp>
#include <orosmo/renderer/gi_feature.hpp>
#include <orosmo/renderer/image.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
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

struct StepsL7
{
    std::function<void(Scene &)> start;
};

struct ProbeL7 : Scene
{
    void start() override
    {
        if (data<StepsL7>().start)
            data<StepsL7>().start(*this);
    }
    using Scene::ambientLight;
    using Scene::bakedLighting;
    using Scene::cube;
    using Scene::irradianceVolume;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::pointLight;
    using Scene::sunLight;
};

app::ApplicationSettings settingsL7(rhi::Backend backend, const orosmo::core::IClock *clock, bool bake)
{
    app::ApplicationSettings s;
    s.title = "m10-l7 test";
    s.width = 128;
    s.height = 128;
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
    return s;
}

struct DrivenL7
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    DrivenL7(rhi::Backend backend, bool bake, int argc = 0, char **argv = nullptr)
        : game(settingsL7(backend, &clock, bake), argc, argv)
    {
        game.addScene<ProbeL7>("probe");
    }
    ~DrivenL7() { game.detach(); }
    DrivenL7(const DrivenL7 &) = delete;
    DrivenL7 &operator=(const DrivenL7 &) = delete;

    StepsL7 &steps() { return game.data<StepsL7>(); }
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
    // Une image ; faux quand l'application s'arrête (fin de la cuisson).
    bool step()
    {
        clock.advance(std::chrono::microseconds(16667));
        auto frame = application->frame();
        INFO((frame ? std::string() : frame.error().message));
        REQUIRE(frame.has_value());
        return *frame;
    }
    orosmo::renderer::Image picture(int frames = 3)
    {
        for (int i = 0; i < frames; ++i)
            step();
        auto image = application->readOutput();
        REQUIRE(image.has_value());
        return *image;
    }
};

int largestDifferenceL7(const orosmo::renderer::Image &a, const orosmo::renderer::Image &b)
{
    REQUIRE(a.rgba.size() == b.rgba.size());
    int largest = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
        largest = std::max(largest, std::abs(static_cast<int>(a.rgba[i]) - static_cast<int>(b.rgba[i])));
    return largest;
}

long long rednessL7(const orosmo::renderer::Image &image)
{
    long long sum = 0;
    for (std::size_t i = 0; i < image.rgba.size(); i += 4)
        sum += static_cast<int>(image.rgba[i]) - static_cast<int>(image.rgba[i + 1]);
    return sum;
}

long long brightnessL7(const orosmo::renderer::Image &image)
{
    long long sum = 0;
    for (std::size_t i = 0; i < image.rgba.size(); i += 4)
        sum += static_cast<int>(image.rgba[i]) + static_cast<int>(image.rgba[i + 1]) + static_cast<int>(image.rgba[i + 2]);
    return sum;
}

// Le sol blanc et le mur rouge de L6, le soleil dans le mode donné, une grille, le fichier d'éclairage cuit.
void bakedScene(Scene &scene, LightMode sun, const std::string &file)
{
    ProbeL7 &s = static_cast<ProbeL7 &>(scene);
    s.plane({.size = {8.0f, 1.0f, 8.0f}, .color = Color::white});
    s.cube({.position = {-1.5f, 1.5f, 0.0f}, .size = {0.6f, 3.0f, 6.0f}, .color = Color::red});
    s.sunLight({-0.6f, -1.0f, -0.2f}, Color::white, 1.0f).setLightMode(sun);
    s.ambientLight(0.2f);
    s.placeCamera({1.5f, 2.0f, 3.0f}, {-0.6f, 0.3f, 0.0f});
    s.irradianceVolume({-3.0f, 0.0f, -3.0f}, {3.0f, 3.0f, 3.0f}, 1.5f);
    if (!file.empty())
        s.bakedLighting(file);
}

fs::path bakedFileFor(rhi::Backend backend, const char *name)
{
    return fs::temp_directory_path() / "orosmo_l7_simple" / (std::string(rhi::toString(backend)) + "_" + name + ".oglight");
}

// Programme lancé avec --bake-lighting : il tourne jusqu'à l'écriture du fichier, puis s'arrête.
void bakeWithProgram(rhi::Backend backend, LightMode sun, const fs::path &file)
{
    std::error_code ec;
    fs::remove(file, ec);
    DrivenL7 d(backend, true);
    d.game.enableBakedLighting();
    d.steps().start = [sun, file](Scene &scene) { bakedScene(scene, sun, file.string()); };
    d.start();
    rd::GiFeature *gi = d.application->globalIllumination();
    REQUIRE(gi != nullptr); // ajouté avec captures pour la cuisson
    CHECK(gi->settings().dynamicUpdates);
    int frames = 0;
    while (d.step() && frames < 300)
        ++frames;
    INFO("frames ", frames);
    CHECK(frames < 300);
    CHECK_FALSE(d.application->bakingLighting());
    CHECK(fs::is_regular_file(file));
    CHECK(d.application->device().validationErrorCount() == 0);
    CHECK(d.game.error().empty());
}

// ── M10 L7d : keyframed bake ──

// Variable d'environnement le temps d'un bloc (ORS_PROGRESS=1 : le jeu annonce ses fichiers, comme pour `orosmo bake`).
class ScopedEnvL7d
{
  public:
    ScopedEnvL7d(const char *name, const char *value) : name_(name)
    {
        if (const char *old = std::getenv(name); old != nullptr)
            old_ = old;
        set(value);
    }
    ~ScopedEnvL7d() { set(old_ ? old_->c_str() : nullptr); }
    ScopedEnvL7d(const ScopedEnvL7d &) = delete;
    ScopedEnvL7d &operator=(const ScopedEnvL7d &) = delete;

  private:
    void set(const char *value)
    {
#if defined(_WIN32)
        _putenv_s(name_, value != nullptr ? value : "");
#else
        if (value != nullptr)
            setenv(name_, value, 1);
        else
            unsetenv(name_);
#endif
    }
    const char *name_;
    std::optional<std::string> old_;
};

constexpr int kKeyframesL7d = 3;
const std::vector<Position> &pathL7d()
{
    static const std::vector<Position> points = {{-0.6, 1.2, -2.2}, {-0.6, 1.2, 0.0}, {-0.6, 1.2, 2.2}}; // le long du mur rouge
    return points;
}

// Le sol blanc et le mur rouge, sans soleil : une lampe Baked qui longe le mur, une grille. `pathFile` : la lampe suit le chemin
// (keyframes de ce fichier) ; sinon `plainFile` (fichier seul) avec la lampe posée à `where`.
Entity pathScene(Scene &scene, const std::string &pathFile, const std::string &plainFile, Position where)
{
    ProbeL7 &s = static_cast<ProbeL7 &>(scene);
    s.plane({.size = {8.0f, 1.0f, 8.0f}, .color = Color::white});
    s.cube({.position = {-1.5f, 1.5f, 0.0f}, .size = {0.6f, 3.0f, 6.0f}, .color = Color::red});
    s.ambientLight(0.1f);
    s.placeCamera({1.5f, 2.0f, 3.0f}, {-0.6f, 0.3f, 0.0f});
    s.irradianceVolume({-3.0f, 0.0f, -3.0f}, {3.0f, 3.0f, 3.0f}, 1.5f);
    Entity lamp = s.pointLight({0.0f, 1.0f, 0.0f}, Color{1.0f, 0.9f, 0.7f}, 2.0f, 100.0f).setLightMode(LightMode::Baked);
    if (!pathFile.empty())
    {
        lamp.setBakedPath(pathL7d(), kKeyframesL7d);
        s.bakedLighting(pathFile);
    }
    else
    {
        lamp.setPosition(where);
        if (!plainFile.empty())
            s.bakedLighting(plainFile);
    }
    return lamp;
}

std::vector<std::byte> bytesOfL7d(const fs::path &file)
{
    std::ifstream in(file, std::ios::binary);
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> out(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i)
        out[i] = static_cast<std::byte>(raw[i]);
    return out;
}

// Programme lancé avec --bake-lighting (qualité basse) : les keyframes de `file` ; rend ce qu'il a écrit sur la sortie standard.
std::string bakePathWithProgram(rhi::Backend backend, const fs::path &file)
{
    std::error_code ec;
    for (int k = 0; k < kKeyframesL7d; ++k)
        fs::remove(rd::bakedKeyframePath(file, static_cast<std::uint32_t>(k)), ec);
    std::ostringstream out;
    {
        const ScopedEnvL7d progress("ORS_PROGRESS", "1");
        struct Redirect
        {
            std::streambuf *kept;
            ~Redirect() { std::cout.rdbuf(kept); }
        } redirect{std::cout.rdbuf(out.rdbuf())};
        DrivenL7 d(backend, true);
        d.game.enableBakedLighting();
        d.steps().start = [file](Scene &scene) { (void)pathScene(scene, file.string(), "", {}); };
        d.start();
        int frames = 0;
        while (d.step() && frames < 900)
            ++frames;
        INFO("frames ", frames);
        CHECK(frames < 900);
        CHECK_FALSE(d.application->bakingLighting());
        CHECK(d.application->device().validationErrorCount() == 0);
        CHECK(d.game.error().empty());
    }
    return out.str();
}

// Débogage et journal : OROSMO_TEST_DUMP=<dossier> écrit les images comparées.
void dumpL7d(const orosmo::renderer::Image &image, const std::string &name)
{
    if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
        (void)orosmo::renderer::savePng(image, fs::path(folder) / (name + ".png"));
}

double meanDifferenceL7d(const orosmo::renderer::Image &a, const orosmo::renderer::Image &b)
{
    REQUIRE(a.rgba.size() == b.rgba.size());
    long long sum = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
        sum += std::abs(static_cast<int>(a.rgba[i]) - static_cast<int>(b.rgba[i]));
    return static_cast<double>(sum) / static_cast<double>(a.rgba.size());
}

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("M10-L7 without enableBakedLighting a declared baked file changes nothing ; a missing file : the same picture as without")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            orosmo::renderer::Image plain, declared, missing;
            {
                DrivenL7 d(backend, false);
                d.steps().start = [](Scene &scene) { bakedScene(scene, LightMode::Realtime, ""); };
                d.start();
                plain = d.picture();
            }
            {
                DrivenL7 d(backend, false);
                d.steps().start = [](Scene &scene) { bakedScene(scene, LightMode::Baked, "nowhere/none.oglight"); };
                d.start();
                CHECK(d.application->globalIllumination() == nullptr); // rien n'est ajouté sans la demande
                declared = d.picture();
            }
            {
                DrivenL7 d(backend, false);
                d.game.enableBakedLighting();
                d.steps().start = [](Scene &scene) { bakedScene(scene, LightMode::Baked, "nowhere/none.oglight"); };
                d.start();
                rd::GiFeature *gi = d.application->globalIllumination();
                REQUIRE(gi != nullptr);
                CHECK_FALSE(gi->settings().dynamicUpdates); // jamais de capture pour le seul éclairage cuit
                missing = d.picture();
                CHECK(gi->stats().probesCaptured == 0);
                CHECK((d.application->sceneSystem().lights().bakedLighting() == rd::BakedLightingState::kNone));
                CHECK(d.application->device().validationErrorCount() == 0);
            }
            CHECK(largestDifferenceL7(plain, declared) == 0); // la lumière Baked sans données : en temps réel, comme avant
            CHECK(largestDifferenceL7(plain, missing) <= 1);  // grille vide : l'ambiante
        }
    }

    TEST_CASE("M10-L7 --bake-lighting writes the baked file and stops ; enableBakedLighting reads it without any capture : the floor "
              "beside the red wall turns pink ; a Baked sun no longer lights in real time, its light comes from the file")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const fs::path mixedFile = bakedFileFor(backend, "mixed");
            const fs::path bakedFile = bakedFileFor(backend, "baked");
            bakeWithProgram(backend, LightMode::Mixed, mixedFile);
            bakeWithProgram(backend, LightMode::Baked, bakedFile);
            auto data = rd::loadBakedLighting(bakedFile);
            REQUIRE(data.has_value());
            REQUIRE(data->volume.has_value());
            CHECK(data->volume->layout.counts() == glm::uvec3(5, 3, 5));

            orosmo::renderer::Image without;
            {
                DrivenL7 d(backend, false);
                d.steps().start = [](Scene &scene) { bakedScene(scene, LightMode::Realtime, ""); };
                d.start();
                without = d.picture();
            }
            // Soleil Mixed : direct en temps réel, rebonds lus dans le fichier.
            orosmo::renderer::Image mixed;
            {
                DrivenL7 d(backend, false);
                d.game.enableBakedLighting();
                d.steps().start = [mixedFile](Scene &scene) { bakedScene(scene, LightMode::Mixed, mixedFile.string()); };
                d.start();
                mixed = d.picture();
                rd::GiFeature *gi = d.application->globalIllumination();
                REQUIRE(gi != nullptr);
                CHECK(gi->stats().probesCaptured == 0);
                CHECK(gi->stats().probeUpdates == 0); // jamais capturé : tout vient du fichier
                CHECK((d.application->sceneSystem().lights().bakedLighting() == rd::BakedLightingState::kLoaded));
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            INFO("redness mixed " << rednessL7(mixed) << ", without " << rednessL7(without));
            CHECK(rednessL7(mixed) > rednessL7(without) + 50000);

            // Soleil Baked : plus rien en temps réel, mais la scène reste éclairée par le fichier.
            orosmo::renderer::Image baked;
            {
                DrivenL7 d(backend, false);
                d.game.enableBakedLighting();
                d.steps().start = [bakedFile](Scene &scene) { bakedScene(scene, LightMode::Baked, bakedFile.string()); };
                d.start();
                baked = d.picture();
                const rd::LightManager &lights = d.application->sceneSystem().lights();
                CHECK((lights.bakedLighting() == rd::BakedLightingState::kLoaded));
                // Le soleil est envoyé comme une lumière vide.
                std::size_t emptyLights = 0;
                for (std::size_t i = 0; i < lights.lights().size(); ++i)
                {
                    const rd::Light &l = lights.lights()[i];
                    if (l.type == rd::LightType::kDirectional)
                    {
                        CHECK((l.shadowMode == rd::ShadowMode::kBaked));
                        CHECK_FALSE(rd::resolveShadowBehavior(l.mobility, l.shadowMode, lights.bakedLighting()).lights);
                        ++emptyLights;
                    }
                }
                CHECK(emptyLights == 1);
                // Grille éteinte : seule l'ambiante reste (le soleil n'éclaire plus du tout en temps réel).
                d.game.setGlobalIllumination(false);
                const auto off = d.picture();
                INFO("brightness baked " << brightnessL7(baked) << ", grid off " << brightnessL7(off) << ", without "
                                         << brightnessL7(without));
                CHECK(brightnessL7(off) < brightnessL7(without) * 2 / 3);
                CHECK(brightnessL7(baked) > brightnessL7(off) + brightnessL7(off) / 4);
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            CHECK(rednessL7(baked) > rednessL7(without) + 50000);
            std::error_code ec;
            fs::remove_all(mixedFile.parent_path(), ec);
        }
    }

    TEST_CASE("M10-L7b --bake-scene NAME bakes NAME instead of the first scene ; a scene that declares no file fails at once ; an "
              "unknown scene is refused")
    {
        REQUIRE_GPU_ALLOWED();
        struct Other : ProbeL7
        {
        };
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const fs::path file = bakedFileFor(backend, "scene");
            std::error_code ec;
            fs::remove(file, ec);
            // `run` gives --bake-lighting to the application in place of --bake-scene (Keeper::takeOptions) : here, the settings.
            {
                char program[] = "game", option[] = "--bake-scene", scene[] = "lit";
                char *argv[] = {program, option, scene, nullptr};
                DrivenL7 d(backend, true, 3, argv);
                d.game.enableBakedLighting();
                d.game.addScene<Other>("lit");
                d.steps().start = [file](Scene &s)
                { bakedScene(s, LightMode::Baked, dynamic_cast<Other *>(&s) != nullptr ? file.string() : ""); };
                d.start(); // "probe" asked : "lit" started
                CHECK(d.game.sceneName() == "lit");
                int frames = 0;
                while (d.step() && frames < 300)
                    ++frames;
                CHECK(frames < 300);
                CHECK(fs::is_regular_file(file));
                CHECK(d.game.error().empty());
            }
            {
                char program[] = "game", option[] = "--bake-scene", scene[] = "probe";
                char *argv[] = {program, option, scene, nullptr};
                DrivenL7 d(backend, true, 3, argv);
                d.game.enableBakedLighting();
                d.steps().start = [](Scene &s) { bakedScene(s, LightMode::Baked, ""); }; // no file
                d.start();
                int frames = 0;
                while (d.step() && frames < 300)
                    ++frames;
                INFO("frames ", frames);
                CHECK(frames < 5); // not the 60 frames of the time limit of --bake-lighting
                CHECK(d.game.error().find("declares no baked lighting file") != std::string::npos);
            }
            {
                char program[] = "game", option[] = "--bake-scene", scene[] = "cave";
                char *argv[] = {program, option, scene, nullptr};
                DrivenL7 d(backend, true, 3, argv);
                auto created = app::Application::create(d.game.settings());
                REQUIRE(created.has_value());
                d.application = std::move(*created);
                auto attached = d.game.attach(*d.application, "probe");
                REQUIRE_FALSE(attached.has_value());
                CHECK((attached.error().code == orosmo::core::ErrorCode::kNotFound));
                CHECK(attached.error().message.find("cave") != std::string::npos);
            }
            fs::remove(file, ec);
        }
    }

    TEST_CASE("M10-L7d keyframed bake of a lamp on a path : one file per keyframe, announced ; the same bytes each time ; the blend "
              "at t = 0 and 1 is the keyframe's picture, at the middle the mean of the two, the same going and coming back")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const fs::path file = bakedFileFor(backend, "path");
            const fs::path again = bakedFileFor(backend, "path_again");
            const std::string said = bakePathWithProgram(backend, file);
            // Une ligne `@@ors baked <ms> <fichier>` par keyframe, dans l'ordre (lues par `orosmo bake`).
            std::vector<std::string> announced;
            std::istringstream lines(said);
            for (std::string line; std::getline(lines, line);)
                if (line.rfind("@@ors baked ", 0) == 0)
                    announced.push_back(line);
            if (announced.size() != static_cast<std::size_t>(kKeyframesL7d))
                MESSAGE(said);
            REQUIRE(announced.size() == static_cast<std::size_t>(kKeyframesL7d));
            for (int k = 0; k < kKeyframesL7d; ++k)
            {
                const fs::path keyframe = rd::bakedKeyframePath(file, static_cast<std::uint32_t>(k));
                CHECK(fs::is_regular_file(keyframe));
                const std::string name = keyframe.filename().string();
                CHECK(announced[static_cast<std::size_t>(k)].ends_with(name));
                MESSAGE("keyframe ", k, ": ", fs::file_size(keyframe), " bytes");
            }
            CHECK_FALSE(fs::exists(file)); // pas de fichier seul : les keyframes seulement
            // Mêmes octets d'une cuisson à l'autre (règle 9).
            (void)bakePathWithProgram(backend, again);
            for (int k = 0; k < kKeyframesL7d; ++k)
                CHECK(bytesOfL7d(rd::bakedKeyframePath(file, static_cast<std::uint32_t>(k))) ==
                      bytesOfL7d(rd::bakedKeyframePath(again, static_cast<std::uint32_t>(k))));

            // Image de chaque keyframe chargée seule (fichier seul, lampe posée à sa place).
            std::vector<orosmo::renderer::Image> keyframes;
            for (int k = 0; k < kKeyframesL7d; ++k)
            {
                DrivenL7 d(backend, false);
                d.game.enableBakedLighting();
                const fs::path keyframe = rd::bakedKeyframePath(file, static_cast<std::uint32_t>(k));
                const Position where = pathL7d()[static_cast<std::size_t>(k)];
                d.steps().start = [keyframe, where](Scene &scene) { (void)pathScene(scene, "", keyframe.string(), where); };
                d.start();
                keyframes.push_back(d.picture());
                CHECK(d.application->device().validationErrorCount() == 0);
            }
            CHECK(meanDifferenceL7d(keyframes[0], keyframes[2]) > 1.0); // la lampe a bougé : l'éclairage cuit aussi

            // Keyframes du chemin, mélangées selon t.
            DrivenL7 d(backend, false);
            d.game.enableBakedLighting();
            Entity lamp;
            d.steps().start = [file, &lamp](Scene &scene) { lamp = pathScene(scene, file.string(), "", {}); };
            d.start();
            const auto at = [&](float t)
            {
                lamp.setPathPosition(t);
                return d.picture();
            };
            const auto start = at(0.0f);
            CHECK(d.application->bakedKeyframes() == static_cast<std::uint32_t>(kKeyframesL7d)); // lues au début de la scène
            const auto end = at(1.0f);
            const auto middle = at(0.5f); // keyframe 1, exactement
            const auto quarter = at(0.25f); // entre les keyframes 0 et 1
            const auto further = at(0.75f);
            const auto back = at(0.25f); // aller-retour
            const std::string tag = std::string("l7d_") + rhi::toString(backend);
            dumpL7d(start, tag + "_t0");
            dumpL7d(middle, tag + "_t050");
            dumpL7d(end, tag + "_t1");
            dumpL7d(quarter, tag + "_t025");
            CHECK(largestDifferenceL7(start, keyframes[0]) == 0);
            CHECK(largestDifferenceL7(end, keyframes[2]) == 0);
            CHECK(largestDifferenceL7(middle, keyframes[1]) == 0);
            CHECK(largestDifferenceL7(quarter, back) == 0);
            CHECK(largestDifferenceL7(quarter, further) > 0);
            // t = 0,25 : la moyenne des keyframes 0 et 1, à l'arrondi et à la courbe de sortie près.
            orosmo::renderer::Image mean = keyframes[0];
            int outside = 0;
            for (std::size_t i = 0; i < mean.rgba.size(); ++i)
            {
                const int a = keyframes[0].rgba[i], b = keyframes[1].rgba[i], q = quarter.rgba[i];
                mean.rgba[i] = static_cast<std::uint8_t>((a + b + 1) / 2);
                outside += (q < std::min(a, b) - 1 || q > std::max(a, b) + 1) ? 1 : 0;
            }
            INFO("t = 0.25 against the mean : largest ", largestDifferenceL7(quarter, mean), ", mean ", meanDifferenceL7d(quarter, mean));
            CHECK(outside == 0); // entre les deux keyframes
            CHECK(largestDifferenceL7(quarter, mean) <= 6);
            CHECK(meanDifferenceL7d(quarter, mean) < 0.5);
            const glm::dvec3 placed = d.application->world().transform(lamp)->worldPosition;
            CHECK(placed.z == doctest::Approx(-1.1)); // la lampe suit le chemin
            rd::GiFeature *gi = d.application->globalIllumination();
            REQUIRE(gi != nullptr);
            CHECK(gi->stats().probesCaptured == 0); // aucune capture : tout vient des fichiers
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());

            // Coût (indicatif) : une image où t change (blend et envoi) contre une image où il ne change pas.
            using Clock = std::chrono::steady_clock;
            const auto timed = [&](bool moving)
            {
                const Clock::time_point begun = Clock::now();
                for (int i = 0; i < 20; ++i)
                {
                    if (moving)
                        lamp.setPathPosition(0.1f + 0.04f * static_cast<float>(i));
                    d.step();
                }
                return std::chrono::duration<double, std::milli>(Clock::now() - begun).count() / 20.0;
            };
            const double still = timed(false);
            const double moving = timed(true);
            MESSAGE("frame with the blend: ", moving, " ms, without: ", still, " ms (", std::string(rhi::toString(backend)), ")");
            // Le blend seul, sur le processeur (sans l'envoi) : 75 sondes, SH et visibilité.
            auto loaded = rd::loadBakedLightingKeyframes(file, kKeyframesL7d);
            REQUIRE(loaded.has_value());
            rd::BakedLighting blended;
            const Clock::time_point begun = Clock::now();
            for (int i = 0; i < 200; ++i)
                REQUIRE(rd::blendBakedLighting((*loaded)[0], (*loaded)[1], 0.1f + 0.004f * static_cast<float>(i), blended).has_value());
            MESSAGE("blend alone: ", std::chrono::duration<double, std::micro>(Clock::now() - begun).count() / 200.0, " us");
            std::error_code ec;
            fs::remove_all(file.parent_path(), ec);
        }
    }

    // Fusion de L7c-7 et L7d (G1077) : les keyframes sont des sondes seules, même si des objets contribuent.
    TEST_CASE("M10-L7c7 keyframed bake of a scene whose objects contribute : the keyframes are probes only (no lightmap baked, "
              "no lightmap read), the objects read the probes")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const fs::path file = bakedFileFor(backend, "path_contribute");
            std::error_code ec;
            for (int k = 0; k < kKeyframesL7d; ++k)
                fs::remove(rd::bakedKeyframePath(file, static_cast<std::uint32_t>(k)), ec);
            const auto scene = [file](Scene &s)
            {
                Entity lamp = pathScene(s, file.string(), "", {});
                ProbeL7 &probe = static_cast<ProbeL7 &>(s);
                probe.cube({.position = {1.0f, 0.5f, 0.0f}, .size = {1.0f, 1.0f, 1.0f}, .color = Color::white}).setContributeGI();
                return lamp;
            };
            {
                DrivenL7 d(backend, true);
                d.game.enableBakedLighting();
                d.steps().start = [scene](Scene &s) { (void)scene(s); };
                d.start();
                int frames = 0;
                while (d.step() && frames < 900)
                    ++frames;
                CHECK(frames < 900);
                CHECK_FALSE(d.application->bakingLighting());
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            CHECK_FALSE(fs::exists(file));
            for (int k = 0; k < kKeyframesL7d; ++k)
            {
                auto keyframe = rd::loadBakedLighting(rd::bakedKeyframePath(file, static_cast<std::uint32_t>(k)));
                REQUIRE(keyframe.has_value());
                CHECK(keyframe->volume.has_value());
                CHECK_FALSE(keyframe->lightmaps.has_value());
            }
            {
                DrivenL7 d(backend, false);
                d.game.enableBakedLighting();
                Entity lamp;
                d.steps().start = [scene, &lamp](Scene &s) { lamp = scene(s); };
                d.start();
                lamp.setPathPosition(0.25f);
                (void)d.picture();
                CHECK(d.application->bakedKeyframes() == static_cast<std::uint32_t>(kKeyframesL7d));
                CHECK(d.application->lightmaps() == nullptr); // aucune lightmap lue : les sondes
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            fs::remove_all(file.parent_path(), ec);
        }
    }
}
