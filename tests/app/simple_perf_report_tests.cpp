// M10 bis (A157 point 7) : the performance report of the demo (`--perf-report`) from the simple API (`oro::Game`) :
// `setPerfReport` / `perfReport`, `setPerfWarmupFrames` / `perfWarmupFrames` (readers, chainable like the other settings),
// `--perf-report` on the command line wins (like `--lightmapper` over `setLightmapper`), the report written after the
// `--frames` limit without a window. GPU test headless, skipped without a device.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string>

using namespace oro;
namespace app = orosmo::app;
namespace fs = std::filesystem;
namespace rhi = orosmo::rhi;

namespace
{

// A scene of one cube : enough for the report (the passes of the render graph, the counters of the device).
struct PerfScene : Scene
{
    void start() override { cube({.color = Color::orange}); }
};

// Headless settings, the ones of the tests of the simple API (simple_tests.cpp), an image of 64x64.
app::ApplicationSettings perfSettings(rhi::Backend backend, const orosmo::core::IClock *clock, std::uint32_t frames)
{
    app::ApplicationSettings s;
    s.title = "m10bis perf report game";
    s.width = 64;
    s.height = 64;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = frames;
    s.clock = clock;
    s.maxFrameDelta = std::chrono::seconds(2);
    return s;
}

// The game installed on its application (the loop driven by the test, like the tests of the lightmapper), a frame at a time.
struct DrivenPerf
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    DrivenPerf(rhi::Backend backend, std::uint32_t frames, int argc = 0, char **argv = nullptr)
        : game(perfSettings(backend, &clock, frames), argc, argv)
    {
        game.addScene<PerfScene>("level");
    }
    ~DrivenPerf() { game.detach(); }
    DrivenPerf(const DrivenPerf &) = delete;
    DrivenPerf &operator=(const DrivenPerf &) = delete;

    void start()
    {
        auto created = app::Application::create(game.settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        auto attached = game.attach(*application, "level");
        INFO((attached ? std::string() : attached.error().message));
        REQUIRE(attached.has_value());
    }
    // Frames until the application stops (the `--frames` limit reached, without a window) : the report of the last frame.
    void runOut(int atMost = 100)
    {
        for (int i = 0; i < atMost; ++i)
        {
            clock.advance(std::chrono::microseconds(16667));
            auto frame = application->frame();
            INFO((frame ? std::string() : frame.error().message));
            REQUIRE(frame.has_value());
            if (!*frame)
                return;
        }
        FAIL("the application did not stop after ", atMost, " frames");
    }
};

nlohmann::json readReport(const fs::path &file)
{
    std::ifstream in(file);
    REQUIRE(in.good());
    const nlohmann::json json = nlohmann::json::parse(in, nullptr, false);
    REQUIRE_FALSE(json.is_discarded());
    return json;
}

} // namespace

TEST_SUITE("app/simple")
{
    TEST_CASE("M10bis perf report Game: setPerfReport chains, the readers, the defaults, the bounds of setPerfWarmupFrames "
              "(refused out of 0 to 100000, logged, the previous value kept)")
    {
        Game game(app::ApplicationSettings{});
        CHECK(game.perfReport().empty()); // the default : no report
        CHECK(game.perfWarmupFrames() == 60);
        CHECK(&game.setPerfReport("perf.json") == &game); // chainable, like the other settings of the game
        CHECK(game.perfReport() == "perf.json");          // the path as given (made absolute in the settings)
        CHECK(&game.setPerfWarmupFrames(12) == &game);
        CHECK(game.perfWarmupFrames() == 12);
        CHECK(game.settings().perfWarmupFrames == 12);
        CHECK(game.settings().perfGpuTimings); // the GPU timers on for the report (unless written by hand, as --gpu-timings off)
        game.setPerfWarmupFrames(0);           // 0 : every frame measured
        CHECK(game.perfWarmupFrames() == 0);
        for (const int wrong : {-1, 100001})
        {
            CAPTURE(wrong);
            game.setPerfWarmupFrames(wrong); // refused, logged, the previous value kept
            CHECK(game.perfWarmupFrames() == 0);
        }
    }

    TEST_CASE("M10bis perf report Game: a report asked by the settings given to the constructor is read by perfReport() "
              "(review of PR #163)")
    {
        app::ApplicationSettings settings;
        settings.perfReport = "from-settings.json";
        Game game(settings);
        CHECK(game.perfReport() == "from-settings.json"); // not empty : a report will be written
        game.setPerfReport("");
        CHECK(game.perfReport().empty());
        CHECK(game.settings().perfReport.empty());
    }

    TEST_CASE("M10bis perf report Game: an empty path removes the report ; a refused path (a folder, a parent folder that does "
              "not exist) is logged and keeps the previous setting")
    {
        tests::TempDir dir("m10bis_perf_game");
        Game game(app::ApplicationSettings{});
        CHECK(&game.setPerfReport("") == &game); // empty : no report, nothing refused
        CHECK(game.perfReport().empty());
        CHECK(game.settings().perfReport.empty());
        CHECK(&game.setPerfReport((dir.path / "perf.json").string()) == &game);
        CHECK_FALSE(game.perfReport().empty());
        // A folder, and a file whose parent folder does not exist : refused (renderer::checkPerfReportPath), setting kept.
        CHECK(&game.setPerfReport(dir.path.string()) == &game);
        CHECK(game.perfReport() == (dir.path / "perf.json").string());
        CHECK(game.settings().perfReport == dir.path / "perf.json");
        CHECK(&game.setPerfReport((dir.path / "missing" / "perf.json").string()) == &game);
        CHECK(game.perfReport() == (dir.path / "perf.json").string());
        // Back to no report.
        game.setPerfReport("");
        CHECK(game.perfReport().empty());
        CHECK(game.settings().perfReport.empty());
    }

    TEST_CASE("M10bis perf report Game: --perf-report on the command line wins over setPerfReport (the settings parsed by "
              "Application::main into its copy), as --lightmapper over setLightmapper")
    {
        tests::TempDir dir("m10bis_perf_game_cli");
        const std::string fromApi = (dir.path / "from_api.json").string();
        const std::string fromCli = (dir.path / "from_cli.json").string();
        char program[] = "game";
        char option[] = "--perf-report";
        std::string cli = fromCli;
        char *argv[] = {program, option, cli.data(), nullptr};
        Game game(app::ApplicationSettings{}, 3, argv); // the sentinel is not counted, as in main
        game.setPerfReport(fromApi);
        CHECK(game.perfReport() == fromApi); // the setting of the game is kept
        // What Application::main does : parseArguments into its copy of the settings.
        app::ApplicationSettings parsed = game.settings();
        const auto applied = app::parseArguments(parsed, 3, argv);
        REQUIRE(applied.has_value());
        CHECK(parsed.perfReport == fs::path(fromCli)); // the command line wins
        // Without the option, the setting of the game stays (made absolute, like --perf-report does).
        char *noOption[] = {program, nullptr};
        app::ApplicationSettings kept = game.settings();
        const auto keptApplied = app::parseArguments(kept, 1, noOption);
        REQUIRE(keptApplied.has_value());
        CHECK(kept.perfReport == fs::path(fromApi));
        CHECK_FALSE(kept.perfReport.empty());
    }

#if defined(__linux__)
    // Linux only : the current folder removed under the process makes `std::filesystem::absolute` fail on a relative path
    // (getcwd fails) ; Windows does not remove a folder in use.
    TEST_CASE("M10bis perf report Game: a relative path that cannot be made absolute (no current folder) is refused, not "
              "checked relative")
    {
        const fs::path previous = fs::current_path();
        tests::TempDir dir("m10bis_perf_game_nocwd");
        const fs::path gone = dir.path / "gone";
        REQUIRE(fs::create_directory(gone));
        Game game(app::ApplicationSettings{});
        game.setPerfReport((dir.path / "kept.json").string());
        fs::current_path(gone);
        fs::remove(gone);
        std::error_code ec;
        (void)fs::absolute(fs::path("perf.json"), ec);
        const bool absoluteFails = static_cast<bool>(ec);
        game.setPerfReport("perf.json"); // refused (logged) : the previous setting kept
        fs::current_path(previous);
        if (!absoluteFails)
            return; // this standard library resolves it anyway : nothing to refuse
        CHECK(game.perfReport() == (dir.path / "kept.json").string());
        CHECK(game.settings().perfReport == dir.path / "kept.json");
    }
#endif
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("M10bis perf report Game: the setting writes the report after the --frames limit without a window, the warm-up "
              "frames are not measured, the GPU timers are on ; while the application runs, the setters are refused and the "
              "readers unchanged")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            tests::TempDir dir("m10bis_perf_game_run");
            const fs::path report = dir.path / "perf.json";
            DrivenPerf driven(backend, 6);
            driven.game.setPerfWarmupFrames(2);
            driven.game.setPerfReport(report.string());
            driven.start();
            CHECK(driven.application->gpuTimingsActive()); // the report turns the GPU timers on
            CHECK(driven.application->settings().perfReport == report);
            // The application runs : it keeps the settings it was made with, so the setters are refused (logged) and the
            // readers still give what the report uses.
            CHECK(&driven.game.setPerfReport((dir.path / "other.json").string()) == &driven.game);
            CHECK(&driven.game.setPerfReport("") == &driven.game);
            CHECK(&driven.game.setPerfWarmupFrames(5) == &driven.game);
            CHECK(driven.game.perfReport() == report.string());
            CHECK(driven.game.settings().perfReport == report);
            CHECK(driven.game.perfWarmupFrames() == 2);
            driven.runOut();
            const nlohmann::json json = readReport(report);
            CHECK(json["frames"]["total"].get<int>() == 6);
            CHECK(json["frames"]["warmup"].get<int>() == 2);
            CHECK(json["frames"]["measured"].get<int>() == 4);
            CHECK(json["gpuTimers"].get<bool>() == driven.application->gpuTimingsActive());
            CHECK(driven.application->device().validationErrorCount() == 0);
            // No report written by hand (the CLI one of the game alone, without --perf-report) : the same setting, read back.
            CHECK(driven.game.perfReport() == report.string());
        }
    }
}
