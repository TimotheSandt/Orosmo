// M11 (MOD-01) : modules et addons d'un projet, démarrés par `Application::create` (app/module.hpp) : ordre, rappels, démarrage à la
// main, capacités absentes, erreurs, chemins, et place d'un plugin de scène avant le tonemapping. Tests GPU ignorés sans
// périphérique (`tests::backendsToRun()`).
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/result_support.hpp"
#include "support/temp_dir.hpp"
#include "support/test_support.hpp"

#include <orosmo/app/application.hpp>
#include <orosmo/app/module.hpp>
#include <orosmo/app/render_components.hpp>
#include <orosmo/app/scene_render_system.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/gpu_buffer.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/ray_tracing_scene.hpp>
#include <orosmo/renderer/render_context.hpp>
#include <orosmo/renderer/render_feature.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shader_library.hpp>
#include <orosmo/ui/ui.hpp>

#include <cstdlib>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace app = orosmo::app;
namespace core = orosmo::core;
namespace rd = orosmo::renderer;
namespace rhi = orosmo::rhi;
using orosmo::core::ErrorCode;

namespace
{

// Les fonctions d'entrée sont de simples fonctions : ce qu'elles font est choisi par le cas en cours.
std::vector<std::string> gLog;
std::function<core::Result<>(app::ModuleContext &)> gNoise;
std::function<core::Result<>(app::ModuleContext &)> gFog;

core::Result<> noiseEntry(app::ModuleContext &module)
{
    gLog.push_back("start " + module.name());
    return gNoise ? gNoise(module) : core::Result<>();
}
core::Result<> fogEntry(app::ModuleContext &module)
{
    gLog.push_back("start " + module.name());
    return gFog ? gFog(module) : core::Result<>();
}

constexpr const char *kFogNeeds[] = {"noise"};
constexpr app::ModuleEntry kModules[] = {{"noise", &noiseEntry}, {"fog", &fogEntry, kFogNeeds}};

// Pose les modules du cas et remet ceux d'avant (aucun) ensuite.
struct Modules
{
    explicit Modules(std::span<const app::ModuleEntry> modules = kModules)
    {
        gLog.clear();
        gNoise = nullptr;
        gFog = nullptr;
        app::detail::setProjectModules(modules);
    }
    ~Modules() { app::detail::setProjectModules({}); }
    Modules(const Modules &) = delete;
    Modules &operator=(const Modules &) = delete;
};

app::ApplicationSettings headless(rhi::Backend backend)
{
    app::ApplicationSettings s;
    s.title = "module test";
    s.width = s.height = 16;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = 2;
    return s;
}

// Vue la plus simple.
struct NoView
{
    [[maybe_unused]] static constexpr const char *cui_name = "NoView";
    [[maybe_unused]] static constexpr std::uint64_t cui_bindings = 0;
    std::unique_ptr<orosmo::ui::Widget> build(orosmo::ui::Ui &) const { return nullptr; } // jamais montée
};

// Remplit la scène d'une couleur linéaire.
class Fill final : public rd::RenderFeature
{
  public:
    explicit Fill(float value, std::string name = "test.fill", bool last = false, int *runs = nullptr)
        : value_(value), name_(std::move(name)), last_(last), runs_(runs)
    {
    }
    std::string name() const override { return name_; }
    bool staysAfterOthers() const noexcept override { return last_; }
    bool postProcessesScene() const noexcept override { return true; }
    core::Result<> declarePasses(rd::RenderGraphBuilder &builder) override
    {
        builder.graph()
            .addPass(name_, rd::PassType::kRaster,
                     [this](rd::RenderPassContext &)
                     {
                         if (runs_ != nullptr)
                             ++*runs_;
                         return core::Result<>();
                     })
            .writeColor(builder.resources().sceneColor, rhi::LoadOp::kClear, {value_, value_, value_, 1.0f});
        return {};
    }

  private:
    float value_;
    std::string name_;
    bool last_;
    int *runs_;
};

} // namespace

// A170 : la demande de ray queries, lue par une usine de périphérique qui n'ouvre rien.
TEST_SUITE("app/module")
{
    TEST_CASE("A170 hardware ray tracing is asked by the program or by an addon, and by nobody else")
    {
        const auto asked = [](app::ApplicationSettings settings)
        {
            std::vector<bool> seen;
            settings.createDevice = [&seen](const rhi::DeviceDesc &desc) -> core::Result<std::unique_ptr<rhi::Device>>
            {
                seen.push_back(desc.enableRayQuery);
                return core::makeError(ErrorCode::kUnsupported, "no device in this test");
            };
            CHECK_FALSE(app::Application::create(settings).has_value());
            return seen;
        };
        app::ApplicationSettings settings = headless(rhi::Backend::kVulkan);
        CHECK(asked(settings) == std::vector<bool>{false});
        {
            Modules modules; // two modules that ask for nothing
            CHECK(asked(settings) == std::vector<bool>{false});
        }
        {
            static constexpr app::ModuleEntry kRays[] = {{"noise", &noiseEntry}, {"rays", &fogEntry, {}, true}};
            Modules modules(kRays);
            CHECK(asked(settings) == std::vector<bool>{true});
            settings.manualModules = {"rays"}; // started later: the device is made before
            CHECK(asked(settings) == std::vector<bool>{true});
        }
        settings = headless(rhi::Backend::kVulkan);
        settings.hardwareRayTracing = true;
        CHECK(asked(settings) == std::vector<bool>{true});
        settings.backendFallback = true; // asked again of OpenGL, which has none and starts without
        CHECK(asked(settings) == std::vector<bool>{true, true});
        oro::Game game("rays");
        CHECK_FALSE(game.settings().hardwareRayTracing);
        CHECK(game.enableHardwareRayTracing().settings().hardwareRayTracing);
    }
}

TEST_SUITE("app/application-gpu")
{
    TEST_CASE("A170 with hardwareRayTracing the application starts on any device, and rays take the hardware path where there is one")
    {
        for (rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            app::ApplicationSettings settings = headless(backend);
            settings.hardwareRayTracing = true;
            auto application = app::Application::create(settings);
            REQUIRE(application.has_value());
            rhi::Device &device = (*application)->renderContext().device();
            const bool hardware = device.capabilities().rayQuery;
            MESSAGE(std::string(rhi::toString(backend)) << ": ray queries " << std::string(hardware ? "on" : "off"));
            if (backend == rhi::Backend::kOpenGL)
                CHECK_FALSE(hardware);
            auto rays = rd::RayTracingScene::create(device);
            REQUIRE(rays.has_value());
            CHECK((*rays)->mode() == rd::chooseRayTracingMode(device.capabilities(), rd::RayTracingFallback::kSoftware));
            CHECK(((*rays)->mode() == rd::RayTracingMode::kHardware) == hardware);
            CHECK((*application)->frame().has_value());

            settings.hardwareRayTracing = false;
            auto plain = app::Application::create(settings);
            REQUIRE(plain.has_value());
            CHECK_FALSE((*plain)->renderContext().device().capabilities().rayQuery);
        }
    }

    TEST_CASE("M11 modules start in order, before the program; their callbacks run beside its own")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            const Modules modules;
            const auto callbacks = [](app::ModuleContext &module)
            {
                const std::string name = module.name();
                module.onUpdate([name](app::Application &, const app::FrameTime &) { gLog.push_back("update " + name); });
                module.onRender(
                    [name](app::Application &, app::RenderFrame &)
                    {
                        gLog.push_back("render " + name);
                        return core::Result<>();
                    });
                module.onExit([name](app::Application &) { gLog.push_back("exit " + name); });
                return core::Result<>();
            };
            gNoise = gFog = callbacks;
            REQUIRE_GPU_ALLOWED();
            app::ApplicationSettings settings = headless(backend);
            settings.frames = 1;
            const auto made = tests::valueOf(app::Application::create(settings));
            app::Application &application = *made;
            CHECK(gLog == std::vector<std::string>{"start noise", "start fog"});
            CHECK((application.moduleStarted("noise") && application.moduleStarted("fog") && !application.moduleStarted("rain")));
            CHECK((tests::errorOf(application.startModule("fog")) == ErrorCode::kAlreadyExists));
            CHECK((tests::errorOf(application.startModule("rain")) == ErrorCode::kNotFound));

            gLog.clear();
            application.onUpdate([](app::Application &, const app::FrameTime &) { gLog.push_back("update program"); });
            application.onExit([](app::Application &) { gLog.push_back("exit program"); });
            CHECK(application.run());
            CHECK(gLog == std::vector<std::string>{"update noise", "update fog", "update program", "render noise", "render fog",
                                                   "exit program", "exit fog", "exit noise"});
        }
    }

    TEST_CASE("M11 a module named in manualModules waits for the program")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            const Modules modules;
            REQUIRE_GPU_ALLOWED();
            app::ApplicationSettings settings = headless(backend);
            // fog dépend de noise : le laisser démarrer seul n'aurait pas de sens.
            settings.manualModules = {"noise"};
            auto refused = app::Application::create(settings);
            REQUIRE_FALSE(refused.has_value());
            CHECK((refused.error().code == ErrorCode::kInvalidArgument));
            CHECK(refused.error().message.find("name it in manualModules too") != std::string::npos);

            settings.manualModules = {"noise", "fog"};
            gLog.clear();
            const auto made = tests::valueOf(app::Application::create(settings));
            CHECK(gLog.empty());
            CHECK((tests::errorOf(made->startModule("fog")) == ErrorCode::kInvalidArgument));
            // Une fonction d'entrée qui échoue peut être appelée de nouveau.
            gNoise = [](app::ModuleContext &) { return core::Result<>(core::makeError(ErrorCode::kIo, "no table")); };
            const auto failed = made->startModule("noise");
            REQUIRE_FALSE(failed.has_value());
            CHECK((failed.error().code == ErrorCode::kIo && failed.error().message == "module noise: no table"));
            gNoise = nullptr;
            CHECK_FALSE(tests::errorOf(made->startModule("noise")).has_value());
            CHECK_FALSE(tests::errorOf(made->startModule("fog")).has_value());
            CHECK(made->moduleStarted("fog"));
        }
    }

    TEST_CASE("M11 a module the device does not support is left out, with those that need it; another error stops the creation")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            const Modules modules;
            REQUIRE_GPU_ALLOWED();
            gNoise = [](app::ModuleContext &) { return core::Result<>(core::makeError(ErrorCode::kUnsupported, "needs ray queries")); };
            {
                const auto made = tests::valueOf(app::Application::create(headless(backend)));
                CHECK(gLog == std::vector<std::string>{"start noise"});
                CHECK((!made->moduleStarted("noise") && !made->moduleStarted("fog")));
                CHECK(made->run());
            }
            gNoise = nullptr;
            gFog = [](app::ModuleContext &) { return core::Result<>(core::makeError(ErrorCode::kNotFound, "no shader")); };
            auto stopped = app::Application::create(headless(backend));
            REQUIRE_FALSE(stopped.has_value());
            CHECK(stopped.error().message == "module fog: no shader");
        }
    }

    TEST_CASE("M11 a module finds its files, and its shaders include those of the engine")
    {
        const tests::TempDir directory("module-files");
        directory.write(
            "addons/noise/shader/noise.comp",
            "#version 450\n#include \"frame_data.glsl\"\n#include \"orosmo/noise.glsl\"\nlayout(local_size_x = 1) in;\nvoid main() {}\n");
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            const Modules modules;
            REQUIRE_GPU_ALLOWED();
            gNoise = [](app::ModuleContext &module) -> core::Result<>
            {
                CHECK(module.resourcePath("a.png").parent_path().parent_path() == module.shaderPath("a.comp").parent_path().parent_path());
                auto program = module.app().renderContext().library().loadCompute(module.shaderPath("noise.comp"));
                return program ? core::Result<>() : std::unexpected(program.error());
            };
            app::ApplicationSettings settings = headless(backend);
            settings.resourceDirectory = directory.path;
            CHECK(tests::valueOf(app::Application::create(settings))->moduleStarted("noise"));
        }
    }

    TEST_CASE("M11 a feature of the displayed picture stays after the bloom and the tonemapping, even when they are made later")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            const Modules modules;
            REQUIRE_GPU_ALLOWED();
            gNoise = [](app::ModuleContext &module) -> core::Result<>
            {
                auto added = module.app().scene().addFeature(std::make_unique<Fill>(0.2f, "test.displayed", true));
                return added ? core::Result<>() : std::unexpected(added.error());
            };
            // Démarré ensuite : refait le tonemapping après lui.
            gFog = [](app::ModuleContext &module) -> core::Result<>
            {
                auto added = module.app().addSceneFeature(std::make_unique<Fill>(0.1f));
                return added ? core::Result<>() : std::unexpected(added.error());
            };
            app::ApplicationSettings settings = headless(backend);
            settings.hdr = true;
            const auto made = tests::valueOf(app::Application::create(settings));
            made->setBloom(app::BloomMode::kOn);
            CHECK(made->run());
            const std::vector<std::string> names = made->scene().featureNames();
            CAPTURE(names.size());
            REQUIRE(names.size() >= 4);
            CHECK(names.front() == "test.fill");
            rd::RenderFeature *const fill = made->scene().findFeature("test.fill");
            CHECK((fill != nullptr && fill->name() == "test.fill" && made->scene().findFeature("test.fil") == nullptr));
            CHECK(names.back() == "test.displayed");
            CHECK(std::abs(static_cast<int>(tests::valueOf(made->readOutput()).rgba[0]) - 51) <= 1); // 0,2 affiché tel quel
            made->scene().removeFeature("test.fill");
            CHECK(made->scene().findFeature("test.fill") == nullptr);
        }
    }

    TEST_CASE("M11 the callbacks and the passes of a module run once per frame, whatever the number of objects")
    {
        // MOD-10 : le seul coût propre à un addon est l'appel de ses points d'accroche.
        struct Calls
        {
            int updates = 0, renders = 0, passes = 0;
            bool operator==(const Calls &) const = default;
        };
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            REQUIRE_GPU_ALLOWED();
            const auto callsWith = [&](int objects)
            {
                const Modules modules;
                Calls calls;
                gNoise = [&calls](app::ModuleContext &module) -> core::Result<>
                {
                    module.onUpdate([&calls](app::Application &, const app::FrameTime &) { ++calls.updates; });
                    module.onRender(
                        [&calls](app::Application &, app::RenderFrame &)
                        {
                            ++calls.renders;
                            return core::Result<>();
                        });
                    auto added = module.app().addSceneFeature(std::make_unique<Fill>(0.2f, "test.counted", false, &calls.passes));
                    return added ? core::Result<>() : std::unexpected(added.error());
                };
                app::ApplicationSettings settings = headless(backend);
                settings.frames = 4;
                const auto made = tests::valueOf(app::Application::create(settings));
                const auto box = tests::valueOf(
                    made->addMesh(rd::MeshBuilder(rd::MeshLayout::kColored).addBox({0.5f, 0.5f, 0.5f}, {1.0f, 1.0f, 1.0f, 1.0f})));
                for (int i = 0; i < objects; ++i)
                    REQUIRE_FALSE(made->spawn(app::MeshRenderer{.mesh = box}, {.position = {0.1 * i - 5.0, 0.0, -10.0}}).isNull());
                CHECK(made->run());
                const app::SceneRenderStats &drawn = made->sceneSystem().stats();
                CHECK(static_cast<int>(drawn.meshDraws + drawn.instances) == objects);
                return calls;
            };
            CHECK((callsWith(1) == Calls{4, 4, 4}));
            CHECK((callsWith(100) == Calls{4, 4, 4}));
        }
    }

    TEST_CASE("M11 an overlay added after a feature of the displayed picture is still drawn over it")
    {
        // Revue de #226 : l'interface écrit la sortie, après la mise à l'échelle ; sa place dans la liste des plugins n'y change rien.
        class Overlay final : public rd::RenderFeature
        {
          public:
            std::string name() const override { return "test.overlay"; }
            core::Result<> declarePasses(rd::RenderGraphBuilder &builder) override
            {
                builder.graph()
                    .addPass(name(), rd::PassType::kRaster, [](rd::RenderPassContext &) { return core::Result<>(); })
                    .writeColor(builder.resources().output, rhi::LoadOp::kClear, {0.6f, 0.6f, 0.6f, 1.0f});
                return {};
            }
        };
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            REQUIRE_GPU_ALLOWED();
            const auto made = tests::valueOf(app::Application::create(headless(backend)));
            CHECK(made->scene().addFeature(std::make_unique<Fill>(0.2f, "test.displayed", true)).has_value());
            CHECK(made->scene().addFeature(std::make_unique<Overlay>()).has_value());
            CHECK(made->scene().featureNames().back() == "test.displayed");
            CHECK(made->run());
            CHECK(std::abs(static_cast<int>(tests::valueOf(made->readOutput()).rgba[0]) - 153) <= 1);
        }
    }

    TEST_CASE("M11 a module can hold GPU resources in its callbacks, and is told when it asks for the view too early")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            const Modules modules;
            REQUIRE_GPU_ALLOWED();
            app::ApplicationSettings settings = headless(backend);
            settings.ui = true;
            gNoise = [](app::ModuleContext &module) -> core::Result<>
            {
                const auto early = module.app().setView(NoView{});
                REQUIRE_FALSE(early.has_value());
                CHECK((early.error().code == ErrorCode::kInvalidArgument));
                CHECK(early.error().message.find("onUpdate") != std::string::npos);
                // Les rappels sont les derniers à tenir ce tampon : il doit partir avant le périphérique.
                auto made = rd::GpuBuffer::create(module.app().device(), {.size = 16, .usage = rhi::BufferUsage::kStorage});
                if (!made)
                    return std::unexpected(made.error());
                const auto held = std::make_shared<rd::GpuBuffer>(std::move(*made));
                module.onUpdate([held](app::Application &, const app::FrameTime &) {});
                module.onRender([held](app::Application &, app::RenderFrame &) { return core::Result<>(); });
                module.onExit([held](app::Application &) {});
                return {};
            };
            CHECK(tests::valueOf(app::Application::create(settings))->run());
        }
    }

    TEST_CASE("M11 addSceneFeature works on the linear picture, before the tonemapping")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            REQUIRE_GPU_ALLOWED();
            const auto shown = [&](bool sceneFeature)
            {
                const Modules modules;
                gNoise = [sceneFeature](app::ModuleContext &module) -> core::Result<>
                {
                    auto added = sceneFeature ? module.app().addSceneFeature(std::make_unique<Fill>(0.2f))
                                              : module.app().scene().addFeature(std::make_unique<Fill>(0.2f));
                    return added ? core::Result<>() : std::unexpected(added.error());
                };
                app::ApplicationSettings settings = headless(backend);
                settings.hdr = true;
                const auto made = tests::valueOf(app::Application::create(settings));
                CHECK(made->run());
                return static_cast<int>(tests::valueOf(made->readOutput()).rgba[0]);
            };
            const int before = shown(true);
            const int after = shown(false);
            CHECK(std::abs(after - 51) <= 1); // 0,2 affiché tel quel
            CHECK(before > after + 20);       // passé par le tonemapping et la conversion sRGB
        }
    }
}
