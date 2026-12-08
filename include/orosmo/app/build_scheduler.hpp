// API-29 : une commande de construction (`make game`) lancée quand des sources changent, ou sur demande, une seule à la fois.
// Développement seulement : une version finale ne la lie pas (seul `oro::projectScenes()` y mène, hors `OROSMO_GAME_STATIC`).
//
//   - délai d'apaisement : une modification relance l'attente ; la commande part quand plus rien n'a changé pendant `quietTime`
//     (un éditeur qui enregistre à chaque frappe, ou toutes les secondes, ne lance qu'une construction) ;
//   - jamais deux constructions à la fois : un changement pendant une construction en demande UNE autre, après elle (et après
//     le délai) ;
//   - `request` : tout de suite (ou dès la fin de celle en cours).
// Observation des sources : `core::FileWatcher` (interrogation, horloge réelle) quand `setWatching(true)`. Horloge et lancement
// de la commande remplaçables (tests : fausse horloge, faux compilateur).
#pragma once

#include <orosmo/core/error.hpp>
#include <orosmo/platform/process.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace orosmo::core
{
class FileWatcher;
}

namespace orosmo::app
{

struct BuildSchedulerSettings
{
    std::string command;               // lancée dans `directory` (vide : dossier courant)
    std::filesystem::path directory{};
    std::filesystem::path sources{};   // observé (dossier récursif ou fichier) avec `setWatching(true)` ; vide : rien
    std::vector<std::string> extensions{".cpp", ".cc", ".cxx", ".c", ".hpp", ".hh", ".hxx", ".h", ".inl", ".cui"};
    std::chrono::milliseconds quietTime{1000};
    std::chrono::milliseconds pollInterval{250}; // cadence de l'observation du disque
    std::function<std::chrono::steady_clock::time_point()> clock{};
    std::function<std::future<core::Result<platform::CommandResult>>(const std::string &command, const std::filesystem::path &directory)>
        startBuild{}; // vide : `platform::runCommand` sur un autre fil
};

struct BuildOutcome
{
    bool ok = false;
    int exitCode = 0;
    std::string output;  // sortie complète
    std::string summary; // lignes d'erreur (au plus quatre), sinon la dernière ligne
    double milliseconds = 0.0;
};

class BuildScheduler
{
  public:
    explicit BuildScheduler(BuildSchedulerSettings settings);
    ~BuildScheduler(); // attend la fin d'une construction en cours
    BuildScheduler(const BuildScheduler &) = delete;
    BuildScheduler &operator=(const BuildScheduler &) = delete;

    void setWatching(bool watching);
    bool watching() const noexcept;
    // Les extensions observées (`.cui` seulement, ou toutes les sources) ; l'observation en cours repart avec elles.
    void setExtensions(std::vector<std::string> extensions);
    void changed(); // une source a changé (observateur, tests) : construction après `quietTime` sans autre changement
    void request(); // construction dès que possible

    // À chaque image : observe, termine, lance. Une construction finie est rendue une fois.
    std::optional<BuildOutcome> poll();
    bool building() const noexcept;
    bool pending() const noexcept; // une construction attend (délai, ou fin de celle en cours)
    std::uint32_t builds() const noexcept; // lancées

    const BuildSchedulerSettings &settings() const noexcept { return settings_; }

  private:
    std::chrono::steady_clock::time_point now() const;

    BuildSchedulerSettings settings_;
    std::unique_ptr<core::FileWatcher> watcher_;
    bool pending_ = false;
    std::chrono::steady_clock::time_point changedAt_{};
    std::chrono::steady_clock::time_point startedAt_{};
    std::future<core::Result<platform::CommandResult>> build_;
    std::uint32_t builds_ = 0;
};

// Lignes d'erreur d'une sortie de construction (« error », « Error »), au plus `limit` ; la dernière ligne si aucune.
std::string buildErrorSummary(const std::string &output, std::size_t limit = 4);

} // namespace orosmo::app
