// M10 bis L15 : rapport de performance (--perf-report) : statistiques, forme du JSON (clés et ordre fixes), refus d'un chemin
// invalide, et relevé réel d'un graphe de passes avec les minuteries GPU sur chaque backend disponible.
#include <doctest/doctest.h>

#include "rhi/gpu_fixture.hpp"
#include "support/result_support.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/profiler.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/perf_report.hpp>
#include <orosmo/renderer/render_graph.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace rd = orosmo::renderer;
namespace core = orosmo::core;
namespace fs = std::filesystem;

namespace
{

// Rapport donné à la main : deux passes, une mémoire, des options.
rd::PerfReport sampleReport(double scale)
{
    rd::PerfReport report;
    report.info.program = "demo";
    report.info.scene = "default";
    report.info.backend = Backend::kVulkan;
    report.info.device = "GPU";
    report.info.driver = "1.0";
    report.info.width = 1920;
    report.info.height = 1080;
    report.info.options = {{"shadows", "on"}, {"aa", "taa"}};
    report.totalFrames = 40;
    report.warmupFrames = 10;
    report.measuredFrames = 30;
    report.gpuTimers = true;
    report.frameMs = rd::perfStatistic({16.0 * scale, 17.0 * scale, 18.0 * scale});
    report.cpuMs = rd::perfStatistic({2.0 * scale, 3.0 * scale});
    report.drawCalls = rd::perfStatistic({12.0, 12.0});
    report.dispatches = rd::perfStatistic({1.0, 1.0});
    report.passes = {{"scene", rd::perfStatistic({0.1 * scale}), rd::perfStatistic({4.0 * scale})},
                     {"ui", rd::perfStatistic({0.05 * scale}), rd::perfStatistic({0.5 * scale})}};
    report.memory.categories[0] = {static_cast<std::uint64_t>(1000 * scale), 3, static_cast<std::uint64_t>(2000 * scale)};
    return report;
}

// Le JSON sans ses nombres : ce qui doit rester identique d'un lancement à l'autre. Chaque nombre hors des chaînes devient
// « # » (parcours à la main : std::regex donne de faux maybe-uninitialized sous GCC 13 en -O3 avec les sanitizers).
std::string withoutNumbers(const std::string &json)
{
    std::string out;
    bool inString = false;
    bool inNumber = false;
    for (std::size_t i = 0; i < json.size(); ++i)
    {
        const char c = json[i];
        if (inString)
        {
            out += c;
            if (c == '\\' && i + 1 < json.size())
                out += json[++i];
            else if (c == '"')
                inString = false;
            continue;
        }
        const bool numberChar = (c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E';
        if (numberChar && (inNumber || (c >= '0' && c <= '9') || c == '-'))
        {
            if (!inNumber)
                out += '#';
            inNumber = true;
            continue;
        }
        inNumber = false;
        out += c;
        if (c == '"')
            inString = true;
    }
    return out;
}

std::string readFile(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

} // namespace

TEST_SUITE("renderer/perf-report")
{
    TEST_CASE("M10bis-L15 perfStatistic: median, 95th percentile, min, max and mean; empty gives zeros")
    {
        std::vector<double> samples;
        for (int i = 1; i <= 100; ++i)
            samples.push_back(static_cast<double>(101 - i)); // 100 .. 1, dans le désordre
        const rd::PerfStatistic s = rd::perfStatistic(samples);
        CHECK(s.samples == 100);
        CHECK(s.median == doctest::Approx(50.5));
        CHECK(s.p95 == doctest::Approx(95.05));
        CHECK(s.min == 1.0);
        CHECK(s.max == 100.0);
        CHECK(s.mean == doctest::Approx(50.5));
        const rd::PerfStatistic none = rd::perfStatistic({});
        CHECK(none.samples == 0);
        CHECK(none.median == 0.0);
    }

    TEST_CASE("M10bis-L15 perf report JSON: fixed keys in a fixed order; two runs differ only by their measured values")
    {
        const std::string a = rd::toJson(sampleReport(1.0));
        const std::string b = rd::toJson(sampleReport(1.37));
        CHECK(a != b);
        CHECK(withoutNumbers(a) == withoutNumbers(b));
        const nlohmann::ordered_json json = nlohmann::ordered_json::parse(a);
        std::vector<std::string> keys;
        for (const auto &[key, value] : json.items())
            keys.push_back(key);
        CHECK(keys == std::vector<std::string>{"format", "version", "program", "scene", "api", "device", "driver", "resolution", "headless",
                                               "vsync", "options", "frames", "gpuTimers", "frameMs", "cpuWorkMs", "drawCalls", "dispatches",
                                               "passes", "passesTotal", "memory"});
        CHECK(json["format"] == "orosmo-perf-report");
        CHECK(json["version"] == 1);
        CHECK(json["api"] == "vulkan");
        CHECK(json["resolution"]["width"] == 1920);
        CHECK(json["options"]["aa"] == "taa");
        CHECK(json["frames"]["measured"] == 30);
        CHECK(json["frameMs"]["median"] == 17.0);
        REQUIRE(json["passes"].size() == 2);
        CHECK(json["passes"][0]["name"] == "scene");
        CHECK(json["passes"][0]["gpuMs"]["median"] == 4.0);
        CHECK(json["passes"][1]["cpuMs"]["median"] == 0.05);
        CHECK(json["passesTotal"]["gpuMedianMs"] == 4.5);
        REQUIRE(json["memory"]["categories"].size() == orosmo::rhi::kMemoryCategoryCount);
        CHECK(json["memory"]["categories"][0]["name"] == "buffer");
        CHECK(json["memory"]["categories"][0]["bytes"] == 1000);
        CHECK(json["memory"]["categories"][4]["name"] == "accelerationStructure");
        CHECK(json["memory"]["totalBytes"] == 1000);
        CHECK(json["memory"]["heaps"].empty());

        // Sans minuteries GPU : les temps GPU sont nuls (null), jamais des temps CPU présentés comme GPU.
        rd::PerfReport cpuOnly = sampleReport(1.0);
        cpuOnly.gpuTimers = false;
        const nlohmann::ordered_json cpu = nlohmann::ordered_json::parse(rd::toJson(cpuOnly));
        CHECK(cpu["passes"][0]["gpuMs"].is_null());
        CHECK(cpu["passesTotal"]["gpuMedianMs"].is_null());
    }

    TEST_CASE("M10bis-L15 perf report file: an invalid path is refused before anything is measured, a valid one is written")
    {
        const fs::path dir = fs::temp_directory_path() / "orosmo_m10bis_l15_perf_report";
        fs::remove_all(dir);
        fs::create_directories(dir);
        CHECK((tests::errorOf(rd::checkPerfReportPath("")) == ErrorCode::kInvalidArgument));
        CHECK((tests::errorOf(rd::checkPerfReportPath(dir)) == ErrorCode::kInvalidArgument)); // un dossier
        CHECK((tests::errorOf(rd::checkPerfReportPath(dir / "missing" / "p.json")) == ErrorCode::kInvalidArgument));
        CHECK((tests::errorOf(rd::writePerfReport(dir / "missing" / "p.json", sampleReport(1.0))) == ErrorCode::kInvalidArgument));
        CHECK(rd::checkPerfReportPath(dir / "p.json").has_value());
        REQUIRE(rd::writePerfReport(dir / "p.json", sampleReport(1.0)).has_value());
        CHECK(readFile(dir / "p.json") == rd::toJson(sampleReport(1.0)));
        fs::remove_all(dir);
    }
}

TEST_SUITE("renderer/perf-report/gpu")
{
    TEST_CASE("M10bis-L15 PerfRecorder: passes of a real graph, CPU and GPU times, draws per frame, warm-up frames left out")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend, {32, 32});
            REQUIRE(gpu.device);
            const bool gpuTimers = gpu->capabilities().timestampQueries;
            rd::ProfilerGpuTimerFactory timers(*gpu.device);
            struct FactoryGuard
            {
                ~FactoryGuard()
                {
                    core::Profiler::ClearGpuQueries();
                    core::Profiler::SetGpuTimerFactory(nullptr);
                }
            } guard;
            core::Profiler::SetGpuTimerFactory(&timers);

            const TextureHandle out = gpu.target(Format::kRGBA8Unorm, {32, 32}, "l15.out");
            const PipelineHandle red =
                gpu.pipeline(gpu.shader(ShaderStage::kVertex, kFullscreenVsGlsl450), gpu.shader(ShaderStage::kFragment, kRedFsGlsl450));
            rd::RenderGraph graph(*gpu.device);
            graph.setProfilePrefix(std::string("l15.") + tests::backendName(backend) + "/");
            constexpr int kFrames = 24;
            constexpr int kWarmup = 4;
            rd::PerfRecorder recorder(kWarmup);
            for (int frame = 0; frame < kFrames; ++frame)
            {
                REQUIRE(gpu->beginFrame().has_value());
                graph.reset();
                const rd::RgTexture output = graph.importTexture("output", out, {.size = {32, 32}});
                graph.addPass("clear", rd::PassType::kRaster, [](rd::RenderPassContext &) -> core::Result<> { return {}; })
                    .writeColor(output, LoadOp::kClear, {0, 0, 1, 1});
                graph
                    .addPass("draw", rd::PassType::kRaster,
                             [&](rd::RenderPassContext &context) -> core::Result<>
                             {
                                 context.encoder().setPipeline(red);
                                 context.encoder().draw(3);
                                 context.encoder().draw(3);
                                 return {};
                             })
                    .writeColor(output, LoadOp::kLoad);
                auto encoder = gpu->createCommandEncoder();
                timers.setEncoder(encoder.get());
                REQUIRE(graph.execute(*encoder).has_value());
                timers.setEncoder(nullptr);
                REQUIRE(gpu->submit(std::move(encoder)).has_value());
                REQUIRE(gpu->present().has_value());
                core::Profiler::Process();
                REQUIRE(graph.lastPassTimings().size() == 2);
                recorder.recordFrame({.frameMs = 10.0 + frame, .waitMs = 4.0, .gpuTimers = gpuTimers}, &graph, *gpu.device);
            }
            gpu->waitIdle();
            CHECK(recorder.frames() == kFrames);
            CHECK(recorder.measuredFrames() == kFrames - kWarmup);
            rd::PerfReportInfo info;
            info.program = "test";
            info.scene = "graph";
            info.backend = backend;
            const rd::PerfReport report = recorder.report(info, *gpu.device);
            CHECK(report.warmupFrames == kWarmup);
            CHECK(report.frameMs.samples == kFrames - kWarmup);
            CHECK(report.frameMs.min == 10.0 + kWarmup); // les images de mise en route ne comptent pas
            CHECK(report.cpuMs.min == 6.0 + kWarmup);
            CHECK(report.drawCalls.median == 2.0); // deux dessins par image
            CHECK(report.drawCalls.max == 2.0);
            CHECK(report.dispatches.max == 0.0);
            REQUIRE(report.passes.size() == 2);
            CHECK(report.passes[0].name == "clear");
            CHECK(report.passes[1].name == "draw");
            CHECK(report.passes[1].cpuMs.samples == kFrames - kWarmup);
            CHECK(report.passes[1].cpuMs.median > 0.0);
            CHECK(report.gpuTimers == gpuTimers);
            if (gpuTimers)
            {
                // Les mesures GPU arrivent quelques images après leur passe : au moins la moitié des images mesurées.
                CHECK(report.passes[1].gpuMs.samples >= (kFrames - kWarmup) / 2);
                CHECK(report.passes[1].gpuMs.samples <= kFrames - kWarmup + 2);
                CHECK(report.passes[1].gpuMs.median > 0.0);
            }
            CHECK(report.memory[MemoryCategory::kRenderTarget].bytes >= 2u * 32u * 32u * 4u); // image de fond et cible
            const nlohmann::ordered_json json = nlohmann::ordered_json::parse(rd::toJson(report));
            CHECK(json["api"] == tests::backendName(backend));
            CHECK(json["passes"][1]["name"] == "draw");
            gpu.expectNoValidationErrors();
        }
    }
}
