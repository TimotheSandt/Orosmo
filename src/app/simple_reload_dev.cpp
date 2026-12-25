// API-29 : what rebuilds and loads the game library of a project of the simple API. Debug and dev builds only : reached from
// `oro::projectScenes()` without `OROSMO_GAME_STATIC` ; a final build links none of it (no `make`, no loader : GAME-07).
#include <orosmo/app/build_scheduler.hpp>
#include <orosmo/app/simple.hpp>
#include <orosmo/app/view_host.hpp>

#include <orosmo/core/system.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace oro::detail
{
namespace
{
namespace app = orosmo::app;

class ProjectBuilder final : public SceneBuilder
{
  public:
    explicit ProjectBuilder(app::BuildSchedulerSettings settings) : scheduler_(std::move(settings)), all_(scheduler_.settings().extensions)
    {
    }

    void watch(HotReload mode) override
    {
        if (mode == mode_)
            return;
        mode_ = mode;
        if (mode == HotReload::Off)
        {
            scheduler_.setWatching(false);
            return;
        }
        // Manual : the `.cui` views as before (a saved view is rebuilt) ; Auto : every source.
        scheduler_.setExtensions(mode == HotReload::Auto ? all_ : std::vector<std::string>{".cui"});
        scheduler_.setWatching(true);
    }
    void request() override { scheduler_.request(); }
    bool building() const noexcept override { return scheduler_.building(); }
    std::optional<Outcome> poll() override
    {
        std::optional<app::BuildOutcome> done = scheduler_.poll();
        if (!done)
            return std::nullopt;
        return Outcome{done->ok, std::move(done->summary), std::move(done->output), done->milliseconds};
    }

  private:
    app::BuildScheduler scheduler_;
    std::vector<std::string> all_;
    HotReload mode_ = HotReload::Off;
};
} // namespace

std::unique_ptr<SceneBuilder> makeProjectBuilder()
{
    // `<project>/bin/<build>/<program>` (`orosmo init`) : `make game BUILD_TYPE=<build>` in the project, its src/ watched.
    const std::filesystem::path bin = orosmo::core::system::executablePath().parent_path();
    const std::filesystem::path project = bin.parent_path().parent_path();
    std::error_code ignored;
    if (!std::filesystem::exists(project / "Makefile", ignored))
        return nullptr;
    app::BuildSchedulerSettings settings;
    settings.command = "make game BUILD_TYPE=" + bin.filename().string();
    settings.directory = project;
    settings.sources = project / "src";
    return std::make_unique<ProjectBuilder>(std::move(settings));
}

void watchProjectLibrary(orosmo::app::ApplicationSettings &settings, bool watch)
{
    // The views compiled into the library (`.cui`, OROSMO_CUI_RELOADABLE) call `ViewHost::mountFromLibrary`, resolved in the
    // executable when the library is loaded ; `main` of the simple API mounts no view itself : the linker must still take it.
    orosmo::app::ViewHost::keepLibraryViews();
    if (settings.game)
        settings.game = orosmo::app::GameSource::fromLibrary("game", watch);
}

} // namespace oro::detail
