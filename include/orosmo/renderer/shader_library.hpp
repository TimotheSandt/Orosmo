// Programmes de shaders (vertex + fragment, ou compute) chargés par une bibliothèque explicite (pas de singleton) : compilation
// GLSL 450 → SPIR-V → GLSL cible par le pipeline de shaders du RHI, cache mémoire et disque, rechargement à chaud.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/rhi/device.hpp"
#include "orosmo/rhi/shader_compiler.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace orosmo::renderer
{

class ShaderLibrary;
using Define = std::pair<std::string, std::string>;

// Étages d'un programme et leur réflexion fusionnée. Créé par `ShaderLibrary`, partagé (`shared_ptr`). Le périphérique doit
// survivre au programme.
class ShaderProgram
{
  public:
    ~ShaderProgram();
    ShaderProgram(const ShaderProgram &) = delete;
    ShaderProgram &operator=(const ShaderProgram &) = delete;

    const std::string &name() const noexcept { return name_; }
    bool isCompute() const noexcept { return !compute_.isNull(); }
    rhi::ShaderHandle vertex() const noexcept { return vertex_; }
    rhi::ShaderHandle fragment() const noexcept { return fragment_; }
    rhi::ShaderHandle compute() const noexcept { return compute_; }
    // Liaisons, taille des push constants, sorties couleur, taille de groupe : somme des étages.
    const rhi::ShaderReflection &reflection() const noexcept { return reflection_; }
    // Unique dans le processus (toutes bibliothèques confondues) : sert de clé au cache de pipelines.
    std::uint64_t id() const noexcept { return id_; }
    // Augmente à chaque rechargement à chaud réussi : un pipeline construit avec une révision plus ancienne est périmé.
    std::uint64_t revision() const noexcept { return revision_; }
    // Fichier du vertex shader (vide : sources en mémoire, programme de calcul).
    const std::filesystem::path &vertexFile() const noexcept { return vertexFile_; }

  private:
    friend class ShaderLibrary;
    ShaderProgram(rhi::Device &device, std::string name, std::uint64_t id) : device_(device), name_(std::move(name)), id_(id) {}
    struct StageUpdate
    {
        rhi::CompiledShader compiled;
        rhi::ShaderHandle handle;
    };
    // Installe tous les étages ou aucun : les liaisons sont comparées sur l'ensemble final (étages remplacés + étages gardés).
    // En cas de refus, les handles candidats sont détruits et le programme reste tel quel.
    core::Result<> setStages(std::vector<StageUpdate> updates);
    core::Result<> setStage(const rhi::CompiledShader &compiled, rhi::ShaderHandle handle);
    void mergeReflection();

    rhi::Device &device_;
    std::string name_;
    std::uint64_t id_;
    std::uint64_t revision_ = 1;
    std::filesystem::path vertexFile_;
    rhi::ShaderHandle vertex_;
    rhi::ShaderHandle fragment_;
    rhi::ShaderHandle compute_;
    std::array<rhi::ShaderReflection, 3> stageReflection_{}; // indexé par rhi::ShaderStage
    rhi::ShaderReflection reflection_;
    std::vector<std::pair<Define, std::shared_ptr<ShaderProgram>>> variants_; // ShaderLibrary::variant
};

struct ShaderLibraryConfig
{
    std::filesystem::path cacheDirectory; // cache SPIR-V sur disque ; vide : mémoire seulement
    std::vector<std::filesystem::path> includeRoots;
};

class ShaderLibrary
{
  public:
    ShaderLibrary(rhi::Device &device, ShaderLibraryConfig config = {});
    ~ShaderLibrary();
    ShaderLibrary(const ShaderLibrary &) = delete;
    ShaderLibrary &operator=(const ShaderLibrary &) = delete;

    // Fichiers GLSL 450, surveillés pour le rechargement à chaud (eux et leurs #include).
    core::Result<std::shared_ptr<ShaderProgram>> loadGraphics(const std::filesystem::path &vertexFile,
                                                              const std::filesystem::path &fragmentFile,
                                                              const std::vector<Define> &defines = {});
    core::Result<std::shared_ptr<ShaderProgram>> loadCompute(const std::filesystem::path &computeFile,
                                                             const std::vector<Define> &defines = {});
    // Le même programme pour tous ceux qui le demandent (mêmes fichier et définitions), gardé par la bibliothèque : pour un calcul que
    // chaque objet crée à son tour (skinning de chaque copie d'un personnage, G1460). `loadCompute` crée un programme, un pipeline et
    // une surveillance de fichier à chaque appel, environ 90 ms.
    core::Result<std::shared_ptr<ShaderProgram>> sharedCompute(const std::filesystem::path &computeFile,
                                                               const std::vector<Define> &defines = {});
    // G1462 : `program` (chargé par `loadGraphics`) compilé avec une définition de plus : le même à chaque appel, gardé par `program`,
    // surveillé comme lui. kInvalidArgument pour un programme de calcul ou sans fichiers (`graphicsFromSource`).
    core::Result<std::shared_ptr<ShaderProgram>> variant(const std::shared_ptr<ShaderProgram> &program, const Define &define);
    // Sources en mémoire (pas de rechargement).
    core::Result<std::shared_ptr<ShaderProgram>> graphicsFromSource(const std::string &name, std::string_view vertexSource,
                                                                    std::string_view fragmentSource,
                                                                    const std::vector<Define> &defines = {});

    // À appeler une fois par image : recompile les fichiers modifiés. Les étages modifiés d'un même programme sont validés
    // ensemble puis installés ensemble ; si l'un d'eux ne compile pas, AUCUN n'est installé (pas d'état mixte). Renvoie le nombre
    // d'étages rechargés avec succès. Un échec est journalisé et conservé dans `lastError()` (le premier du lot : un succès du
    // même lot ne l'efface pas) ; le programme garde alors son ancienne version, et à sa prochaine modification TOUS ses étages
    // sont recompilés depuis leurs fichiers et validés ensemble (corriger un seul étage suffit à reprendre une édition qui touchait
    // les deux). Les fichiers des programmes libérés cessent d'être surveillés.
    std::size_t pollHotReload();
    // Entrées du rechargeur encore surveillées (une par étage chargé depuis un fichier d'un programme vivant).
    std::size_t watchedStageCount() const noexcept { return reloader_.activeCount(); }
    const std::optional<core::Error> &lastError() const noexcept { return lastError_; }

    const rhi::ShaderCache &cache() const noexcept { return cache_; }
    rhi::Device &device() const noexcept { return device_; } // M10 bis L8 : capacités lues par PbrShaderCache
    std::size_t programCount() const;

  private:
    struct StageSource
    {
        std::filesystem::path file;
        rhi::ShaderStage stage = rhi::ShaderStage::kVertex;
        std::vector<Define> defines;
    };
    struct Tracked
    {
        std::weak_ptr<ShaderProgram> program;
        std::uint64_t id = 0;
        std::vector<rhi::ShaderHotReloader::EntryId> entries;
        std::vector<StageSource> sources; // fichiers des étages (programmes chargés depuis des fichiers)
        bool retry = false;               // un rechargement a échoué : le prochain recompile tous les étages ensemble
    };
    struct Pending
    {
        std::weak_ptr<ShaderProgram> program;
        std::vector<ShaderProgram::StageUpdate> updates;
    };

    core::Result<std::shared_ptr<ShaderProgram>> newProgram(const std::string &name);
    core::Result<rhi::CompiledShader> watch(const std::shared_ptr<ShaderProgram> &program, const std::filesystem::path &file,
                                            rhi::ShaderStage stage, const std::vector<Define> &defines);
    void forget(std::uint64_t programId); // ne surveille plus les fichiers du programme
    core::Result<ShaderProgram::StageUpdate> compileStage(const StageSource &source);
    void reportFailure(const core::Error &error);
    rhi::CompileOptions options(const std::string &name, const std::vector<Define> &defines) const;

    rhi::Device &device_;
    ShaderLibraryConfig config_;
    rhi::ShaderCache cache_;
    rhi::ShaderHotReloader reloader_;
    std::vector<Tracked> programs_;
    std::map<std::pair<std::filesystem::path, std::vector<Define>>, std::shared_ptr<ShaderProgram>> sharedCompute_;
    std::vector<std::pair<std::uint64_t, Pending>> pending_; // candidats du poll en cours, par programme
    std::optional<core::Error> batchError_;
    std::vector<std::uint64_t> failedThisPoll_; // programmes dont un étage n'a pas compilé pendant le poll en cours
    std::optional<core::Error> lastError_;
    std::size_t reloaded_ = 0;
};

} // namespace orosmo::renderer
