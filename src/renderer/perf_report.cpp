#include "orosmo/renderer/perf_report.hpp"

#include "orosmo/core/benchmark.hpp"
#include "orosmo/renderer/render_graph.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <fstream>
#include <system_error>

namespace orosmo::renderer
{

namespace
{
using core::ErrorCode;
using core::makeError;
using Json = nlohmann::ordered_json;

double rounded(double value) { return std::round(value * 1.0e4) / 1.0e4; }

Json statisticJson(const PerfStatistic &s)
{
    Json out = Json::object();
    out["samples"] = s.samples;
    out["median"] = rounded(s.median);
    out["p95"] = rounded(s.p95);
    out["min"] = rounded(s.min);
    out["max"] = rounded(s.max);
    out["mean"] = rounded(s.mean);
    return out;
}
} // namespace

PerfStatistic perfStatistic(std::vector<double> samples)
{
    const core::bench::Statistics s = core::bench::computeStatistics(std::move(samples));
    PerfStatistic out;
    out.samples = s.samples;
    out.median = s.p50Ms;
    out.p95 = s.p95Ms;
    out.min = s.minMs;
    out.max = s.maxMs;
    out.mean = s.meanMs;
    return out;
}

PerfRecorder::PerfRecorder(std::uint64_t warmupFrames, const rhi::Device *device)
    : warmupFrames_(warmupFrames), countsBefore_(core::Profiler::SampleCounts())
{
    if (device != nullptr)
    {
        const rhi::DeviceStats stats = device->stats();
        lastDrawCalls_ = stats.drawCalls;
        lastDispatches_ = stats.dispatches;
    }
}

PerfRecorder::PassSamples &PerfRecorder::pass(const core::Profiler::Key &key, std::size_t prefixLength)
{
    for (PassSamples &p : passes_)
    {
        if (&p.key.name() == &key.name()) // clés du Profiler : une entrée par nom, adresse stable
        {
            return p;
        }
    }
    PassSamples created;
    created.key = key;
    const std::string &full = key.name();
    created.name = prefixLength <= full.size() ? full.substr(prefixLength) : full;
    // Compte relevé avant cette image : la mesure de cette exécution, si elle est déjà arrivée, reste à lire (revue de la PR #153).
    const auto before = countsBefore_.find(full);
    created.gpuCount = before != countsBefore_.end() ? before->second : 0;
    passes_.push_back(std::move(created));
    return passes_.back();
}

void PerfRecorder::collectGpu(PassSamples &p) const
{
    const std::uint64_t count = core::Profiler::SampleCount(p.key);
    if (count <= p.gpuCount)
    {
        return;
    }
    const std::uint64_t arrived = count - p.gpuCount;
    p.gpuCount = count;
    const std::vector<std::chrono::nanoseconds> samples = core::Profiler::RecentSamples(p.key, static_cast<std::size_t>(arrived));
    // Mesures sorties de l'anneau du Profiler avant d'être lues : leurs images sont perdues.
    for (std::uint64_t lost = arrived - samples.size(); lost > 0 && !p.pendingFrames.empty(); --lost)
    {
        p.pendingFrames.pop_front();
    }
    for (const std::chrono::nanoseconds sample : samples)
    {
        if (p.pendingFrames.empty())
        {
            break; // mesure sans exécution relevée (d'avant le recorder) : origine inconnue, écartée
        }
        const std::uint64_t origin = p.pendingFrames.front();
        p.pendingFrames.pop_front();
        if (origin >= warmupFrames_)
        {
            p.gpuMs.push_back(std::chrono::duration<double, std::milli>(sample).count());
        }
    }
}

void PerfRecorder::recordFrame(const PerfFrame &frame, const RenderGraph *graph, const rhi::Device &device)
{
    std::vector<PerfPassTiming> passes;
    std::string_view prefix;
    if (graph != nullptr)
    {
        passes.reserve(graph->lastPassTimings().size());
        for (const RenderGraph::PassTiming &timing : graph->lastPassTimings())
        {
            passes.push_back({timing.key, timing.cpu});
        }
        prefix = graph->profilePrefix();
    }
    recordFrame(frame, passes, prefix, device);
}

void PerfRecorder::recordFrame(const PerfFrame &frame, std::span<const PerfPassTiming> passes, std::string_view profilePrefix,
                               const rhi::Device &device)
{
    const rhi::DeviceStats stats = device.stats();
    const std::uint64_t index = frames_;
    const bool measured = index >= warmupFrames_;
    ++frames_;
    // Compteurs remis à zéro (périphérique recréé) : l'image compte depuis zéro, sans dépassement non signé.
    const std::uint64_t draws = stats.drawCalls >= lastDrawCalls_ ? stats.drawCalls - lastDrawCalls_ : stats.drawCalls;
    const std::uint64_t dispatches = stats.dispatches >= lastDispatches_ ? stats.dispatches - lastDispatches_ : stats.dispatches;
    lastDrawCalls_ = stats.drawCalls;
    lastDispatches_ = stats.dispatches;
    for (const PerfPassTiming &timing : passes)
    {
        PassSamples &p = pass(timing.key, profilePrefix.size());
        if (measured)
        {
            p.cpuMs.push_back(std::chrono::duration<double, std::milli>(timing.cpu).count());
        }
        if (frame.gpuTimers)
        {
            // Mesures GPU arrivées depuis l'image précédente, rattachées dans l'ordre aux exécutions relevées (le GPU a quelques
            // images de retard).
            p.pendingFrames.push_back(index);
            collectGpu(p);
        }
        else
        {
            // Sans minuteries GPU, la clé reçoit des temps CPU : rien à rattacher.
            p.pendingFrames.clear();
            p.gpuCount = core::Profiler::SampleCount(p.key);
        }
    }
    countsBefore_ = core::Profiler::SampleCounts();
    if (!measured)
    {
        return;
    }
    gpuEveryFrame_ = gpuEveryFrame_ && frame.gpuTimers;
    frameMs_.push_back(frame.frameMs);
    cpuMs_.push_back(std::max(frame.frameMs - frame.waitMs, 0.0));
    drawCalls_.push_back(static_cast<double>(draws));
    dispatches_.push_back(static_cast<double>(dispatches));
}

PerfReport PerfRecorder::report(PerfReportInfo info, const rhi::Device &device) const
{
    PerfReport out;
    out.info = std::move(info);
    // Images en vol du périphérique, pas de la ligne de commande : la valeur effective (revue de la PR #153).
    std::erase_if(out.info.options, [](const auto &option) { return option.first == "framesInFlight"; });
    out.info.options.insert(out.info.options.begin(), {"framesInFlight", std::to_string(device.framesInFlight())});
    out.totalFrames = frames_;
    out.warmupFrames = std::min(warmupFrames_, frames_);
    out.measuredFrames = measuredFrames();
    out.gpuTimers = gpuEveryFrame_ && out.measuredFrames > 0;
    out.frameMs = perfStatistic(frameMs_);
    out.cpuMs = perfStatistic(cpuMs_);
    out.drawCalls = perfStatistic(drawCalls_);
    out.dispatches = perfStatistic(dispatches_);
    for (PassSamples p : passes_) // copie : les mesures arrivées après la dernière image sont lues sans changer le recorder
    {
        if (out.gpuTimers)
        {
            collectGpu(p);
        }
        PerfPassReport pass;
        pass.name = p.name;
        pass.cpuMs = perfStatistic(p.cpuMs);
        if (out.gpuTimers)
        {
            pass.gpuMs = perfStatistic(p.gpuMs);
        }
        out.passes.push_back(std::move(pass));
    }
    out.memory = device.memoryStats();
    return out;
}

std::string toJson(const PerfReport &report)
{
    Json root = Json::object();
    root["format"] = "orosmo-perf-report";
    root["version"] = 1;
    root["program"] = report.info.program;
    root["scene"] = report.info.scene;
    root["api"] = rhi::toString(report.info.backend);
    root["device"] = report.info.device;
    root["driver"] = report.info.driver;
    root["resolution"] = Json{{"width", report.info.width}, {"height", report.info.height}};
    root["headless"] = report.info.headless;
    root["vsync"] = report.info.vsync;
    Json options = Json::object();
    for (const auto &[name, value] : report.info.options)
    {
        options[name] = value;
    }
    root["options"] = std::move(options);
    root["frames"] = Json{{"total", report.totalFrames}, {"warmup", report.warmupFrames}, {"measured", report.measuredFrames}};
    root["gpuTimers"] = report.gpuTimers;
    root["frameMs"] = statisticJson(report.frameMs);
    root["cpuWorkMs"] = statisticJson(report.cpuMs);
    root["drawCalls"] = statisticJson(report.drawCalls);
    root["dispatches"] = statisticJson(report.dispatches);
    Json passes = Json::array();
    double cpuTotal = 0.0;
    double gpuTotal = 0.0;
    for (const PerfPassReport &pass : report.passes)
    {
        Json entry = Json::object();
        entry["name"] = pass.name;
        entry["cpuMs"] = statisticJson(pass.cpuMs);
        entry["gpuMs"] = report.gpuTimers ? statisticJson(pass.gpuMs) : Json(nullptr);
        cpuTotal += pass.cpuMs.median;
        gpuTotal += pass.gpuMs.median;
        passes.push_back(std::move(entry));
    }
    root["passes"] = std::move(passes);
    root["passesTotal"] =
        Json{{"cpuMedianMs", rounded(cpuTotal)}, {"gpuMedianMs", report.gpuTimers ? Json(rounded(gpuTotal)) : Json(nullptr)}};
    Json memory = Json::object();
    memory["totalBytes"] = report.memory.totalBytes();
    memory["allocations"] = report.memory.totalAllocations();
    memory["peakTotalBytes"] = report.memory.peakTotalBytes; // M10 bis L20 : ajout compatible (version 1 gardée)
    Json categories = Json::array();
    for (std::size_t i = 0; i < rhi::kMemoryCategoryCount; ++i)
    {
        const rhi::MemoryCategoryStats &c = report.memory.categories[i];
        categories.push_back(Json{{"name", rhi::toString(static_cast<rhi::MemoryCategory>(i))},
                                  {"bytes", c.bytes},
                                  {"allocations", c.allocations},
                                  {"peakBytes", c.peakBytes}});
    }
    memory["categories"] = std::move(categories);
    Json heaps = Json::array();
    for (const rhi::MemoryHeapBudget &heap : report.memory.heaps)
    {
        heaps.push_back(Json{{"size", heap.size}, {"budget", heap.budget}, {"usage", heap.usage}, {"deviceLocal", heap.deviceLocal}});
    }
    memory["heaps"] = std::move(heaps); // vide sans Capabilities::memoryBudget
    root["memory"] = std::move(memory);
    // Texte d'un nom de GPU, de pilote ou d'option qui ne serait pas de l'UTF-8 valide : remplacé (U+FFFD), sans exception.
    return root.dump(2, ' ', false, Json::error_handler_t::replace) + "\n";
}

core::Result<> checkPerfReportPath(const std::filesystem::path &path)
{
    if (path.empty())
    {
        return makeError(ErrorCode::kInvalidArgument, "--perf-report: empty file name");
    }
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec))
    {
        return makeError(ErrorCode::kInvalidArgument, "--perf-report: " + path.string() + " is a directory, not a file");
    }
    const std::filesystem::path parent = path.has_parent_path() ? path.parent_path() : std::filesystem::path(".");
    if (!std::filesystem::is_directory(parent, ec))
    {
        return makeError(ErrorCode::kInvalidArgument, "--perf-report: the folder " + parent.string() + " does not exist");
    }
    return {};
}

core::Result<> writePerfReport(const std::filesystem::path &path, const PerfReport &report)
{
    if (auto checked = checkPerfReportPath(path); !checked)
    {
        return checked;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        return makeError(ErrorCode::kIo, "--perf-report: cannot write " + path.string());
    }
    out << toJson(report);
    out.close();
    if (!out)
    {
        return makeError(ErrorCode::kIo, "--perf-report: cannot write " + path.string());
    }
    return {};
}

} // namespace orosmo::renderer
