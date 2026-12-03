// API-29 : construction lancée par des sources modifiées (délai d'apaisement) ou sur demande, une à la fois. Développement
// seulement : seul `oro::projectScenes()` (hors `OROSMO_GAME_STATIC`) y mène, une version finale ne lie pas ce fichier objet.
#include <orosmo/app/build_scheduler.hpp>

#include <orosmo/core/file_watcher.hpp>

#include <sstream>
#include <utility>

namespace orosmo::app
{

BuildScheduler::BuildScheduler(BuildSchedulerSettings settings) : settings_(std::move(settings))
{
    if (!settings_.startBuild)
        settings_.startBuild = [](const std::string &command, const std::filesystem::path &directory) {
            return std::async(std::launch::async, [command, directory] { return platform::runCommand(command, directory); });
        };
}

BuildScheduler::~BuildScheduler()
{
    if (build_.valid())
        build_.wait();
}

std::chrono::steady_clock::time_point BuildScheduler::now() const
{
    return settings_.clock ? settings_.clock() : std::chrono::steady_clock::now();
}

void BuildScheduler::setWatching(bool watching)
{
    if (watching == (watcher_ != nullptr))
        return;
    if (!watching || settings_.sources.empty())
    {
        watcher_.reset();
        return;
    }
    watcher_ = std::make_unique<core::FileWatcher>();
    watcher_->setPollInterval(settings_.pollInterval);
    watcher_->watch(settings_.sources, [this](const core::FileEvent &) { changed(); }, settings_.extensions);
}

bool BuildScheduler::watching() const noexcept { return watcher_ != nullptr; }

void BuildScheduler::setExtensions(std::vector<std::string> extensions)
{
    if (extensions == settings_.extensions)
        return;
    settings_.extensions = std::move(extensions);
    if (watcher_)
    {
        watcher_.reset();
        setWatching(true);
    }
}

void BuildScheduler::changed()
{
    pending_ = true;
    changedAt_ = now();
}

void BuildScheduler::request()
{
    pending_ = true;
    changedAt_ = now() - settings_.quietTime; // le délai est déjà passé
}

std::optional<BuildOutcome> BuildScheduler::poll()
{
    if (watcher_)
        watcher_->poll();
    std::optional<BuildOutcome> finished;
    if (build_.valid() && build_.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        core::Result<platform::CommandResult> result = build_.get();
        BuildOutcome outcome;
        outcome.milliseconds = std::chrono::duration<double, std::milli>(now() - startedAt_).count();
        if (!result)
        {
            outcome.exitCode = -1;
            outcome.output = result.error().message;
            outcome.summary = result.error().message;
        }
        else
        {
            outcome.exitCode = result->exitCode;
            outcome.ok = result->exitCode == 0;
            outcome.output = std::move(result->output);
            outcome.summary = buildErrorSummary(outcome.output);
        }
        finished = std::move(outcome);
    }
    if (pending_ && !build_.valid() && now() - changedAt_ >= settings_.quietTime)
    {
        pending_ = false;
        ++builds_;
        startedAt_ = now();
        build_ = settings_.startBuild(settings_.command, settings_.directory);
    }
    return finished;
}

bool BuildScheduler::building() const noexcept { return build_.valid(); }
bool BuildScheduler::pending() const noexcept { return pending_; }
std::uint32_t BuildScheduler::builds() const noexcept { return builds_; }

std::string buildErrorSummary(const std::string &output, std::size_t limit)
{
    std::istringstream in(output);
    std::string line;
    std::string summary;
    std::string last;
    std::size_t kept = 0;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        last = line;
        if (kept < limit && (line.find("error") != std::string::npos || line.find("Error") != std::string::npos))
        {
            summary += (summary.empty() ? "" : "\n") + line;
            ++kept;
        }
    }
    return summary.empty() ? last : summary;
}

} // namespace orosmo::app
