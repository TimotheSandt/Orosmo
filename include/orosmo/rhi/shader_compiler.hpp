// RHI-12 : pipeline de shaders. Source unique en GLSL 450 « style Vulkan » (`layout(set = N, binding = M)`, `#include`),
// compilée en SPIR-V par shaderc, réfléchie par SPIRV-Cross, puis traduite en GLSL 430 pour OpenGL (liaisons aplaties, push
// constants en UBO). Le backend Vulkan (M4) consomme directement le SPIR-V.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/core/file_watcher.hpp"
#include "orosmo/rhi/device.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace orosmo::rhi
{

struct ReflectedBinding
{
    std::uint32_t set = 0;
    std::uint32_t binding = 0;
    BindingType type = BindingType::kUniformBuffer;
    std::string name;
    std::uint32_t count = 1; // tableau de ressources : occupe les bindings [binding, binding + count)
};

// API-42 : nature des composantes d'un membre du bloc push_constant.
enum class ScalarKind : std::uint8_t
{
    kFloat,
    kInt,
    kUint,
    kBool,  // 4 octets (comme un uint)
    kOther, // structure, double... : non écrit par nom
};

// API-42 : membre de premier niveau du bloc push_constant (nom tel qu'écrit dans le shader, décalage dans le bloc).
struct ReflectedMember
{
    std::string name;
    std::uint32_t offset = 0;
    std::uint32_t size = 0; // octets occupés (tableau compris)
    ScalarKind kind = ScalarKind::kOther;
    std::uint32_t components = 1; // composantes d'un élément : vecsize x colonnes (vec3 : 3, mat4 : 16)
    std::uint32_t arraySize = 1;  // éléments d'un tableau de taille fixe (1 : pas un tableau ; 0 : tableau non pris en charge)
};

struct ShaderReflection
{
    std::vector<ReflectedBinding> bindings;           // triées par (set, binding)
    std::uint32_t pushConstantSize = 0;               // 0 : pas de bloc push_constant
    std::vector<ReflectedMember> pushConstantMembers; // API-42 : membres du bloc, par décalage croissant
    std::array<std::uint32_t, 3> localSize{0, 0, 0};  // compute
    std::uint32_t colorOutputs = 0;                   // fragment : nombre de sorties couleur
    bool rayQuery = false;                            // EXT-03 : le SPIR-V déclare la capacité RayQueryKHR (GL_EXT_ray_query)
};

struct CompiledShader
{
    ShaderStage stage = ShaderStage::kVertex;
    std::vector<std::uint32_t> spirv;
    ShaderReflection reflection;
    std::vector<std::string> includedFiles; // fichiers lus par #include (rechargement à chaud)
};

struct IncludedSource
{
    std::string path; // chemin résolu (sert de `requester` aux inclusions imbriquées et au rechargement à chaud)
    std::string content;
};

// `requested` : chemin écrit dans #include ; `requester` : chemin résolu du fichier qui l'inclut.
using IncludeResolver = std::function<core::Result<IncludedSource>(std::string_view requested, std::string_view requester)>;

// Résolveur qui lit des fichiers : relatif au fichier demandeur d'abord, puis aux dossiers `roots`.
IncludeResolver fileIncludeResolver(std::vector<std::filesystem::path> roots);

struct CompileOptions
{
    std::string name = "shader"; // nom dans les messages d'erreur (le fichier, de préférence)
    std::vector<std::pair<std::string, std::string>> defines{};
    IncludeResolver includeResolver{}; // vide : #include refusé
};

// Compile du GLSL 450 en SPIR-V et le réfléchit. Erreurs : kParse (message du compilateur avec fichier:ligne), kInvalidArgument
// (liaison hors des trois groupes, textures et échantillonneurs séparés non pris en charge).
// Cible : Vulkan 1.1, SPIR-V 1.3. EXT-03 : un shader dont le source prétraité active `GL_EXT_ray_query` (`#extension`) vise
// Vulkan 1.2, SPIR-V 1.4 (minimum des ray queries) ; les autres shaders ne changent pas (même SPIR-V, même traduction GLSL 430).
core::Result<CompiledShader> compileGlsl(ShaderStage stage, std::string_view source, const CompileOptions &options = {});

// SPIR-V -> GLSL 430 pour OpenGL : (set, binding) -> flatBinding(set, binding) (types.hpp) ; push constants -> UBO
// kPushConstantBinding. Pas de correction d'espace de clipping : le backend applique le repère du RHI (A26).
core::Result<std::string> translateToGlsl430(const CompiledShader &shader);

// Cache de SPIR-V compilés : en mémoire et, si `directory` n'est pas vide, sur disque (RHI-06). La clé est un hachage du
// source prétraité (après #include et macros), de l'étage et de la version du cache : un changement de source, d'include ou de
// macro donne une autre entrée.
class ShaderCache
{
  public:
    explicit ShaderCache(std::filesystem::path directory = {}) : mDirectory(std::move(directory)) {}

    core::Result<CompiledShader> compile(ShaderStage stage, std::string_view source, const CompileOptions &options = {});

    std::size_t hits() const noexcept { return mHits; }
    std::size_t misses() const noexcept { return mMisses; }
    std::size_t diskHits() const noexcept { return mDiskHits; }

  private:
    std::filesystem::path mDirectory;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> mMemory;
    std::size_t mHits = 0;
    std::size_t mMisses = 0;
    std::size_t mDiskHits = 0;
};

// Crée le shader du périphérique à partir d'un source GLSL 450 : OpenGL reçoit le GLSL 430 traduit, Vulkan recevra le SPIR-V.
// EXT-03 : un shader à ray queries (ShaderReflection::rayQuery) est refusé avec kUnsupported sans `Capabilities::rayQuery`.
core::Result<ShaderHandle> createShaderFromGlsl(Device &device, ShaderStage stage, std::string_view source,
                                                const CompileOptions &options = {}, ShaderCache *cache = nullptr);

// Même chose à partir d'un shader déjà compilé (rechargement à chaud, cache).
core::Result<ShaderHandle> createShaderFromCompiled(Device &device, const CompiledShader &compiled, const std::string &name);

// Rechargement à chaud : surveille des fichiers shader (et leurs #include), recompile à chaque modification et appelle le
// rappel. Une compilation qui échoue est signalée (le rappel reçoit l'erreur) ; l'appelant garde alors l'ancien shader.
class ShaderHotReloader
{
  public:
    using Callback = std::function<void(const std::filesystem::path &file, const core::Result<CompiledShader> &result)>;

    // `cache` (facultatif, non possédé) sert les compilations, y compris les rechargements : une source déjà vue ne se recompile pas.
    explicit ShaderHotReloader(IncludeResolver resolver = {}, ShaderCache *cache = nullptr) : mResolver(std::move(resolver)), mCache(cache)
    {
    }

    // Les rappels des surveillances retiennent `this` : ni copie ni déplacement.
    ShaderHotReloader(const ShaderHotReloader &) = delete;
    ShaderHotReloader &operator=(const ShaderHotReloader &) = delete;
    ShaderHotReloader(ShaderHotReloader &&) = delete;
    ShaderHotReloader &operator=(ShaderHotReloader &&) = delete;

    // Compile `file` tout de suite (premier résultat renvoyé) et la surveille ensuite.
    core::Result<CompiledShader> add(const std::filesystem::path &file, ShaderStage stage, Callback onReload,
                                     std::vector<std::pair<std::string, std::string>> defines = {});

    // À appeler une fois par image : détecte les changements et recompile. Renvoie le nombre de rechargements tentés.
    std::size_t poll();

    using EntryId = std::size_t;
    // Identifiant de l'entrée créée par le dernier `add` (y compris quand sa première compilation a échoué).
    EntryId lastAdded() const noexcept { return mEntries.empty() ? 0 : mEntries.size() - 1; }
    // Cesse de surveiller une entrée (son consommateur a disparu) : ni recompilation ni rappel ensuite.
    void remove(EntryId id);
    std::size_t activeCount() const noexcept;

  private:
    struct Entry
    {
        std::filesystem::path file;
        ShaderStage stage;
        std::shared_ptr<Callback> callback; // partagé : poll() garde CE rappel en vie pendant l'appel (état d'un lambda mutable conservé)
        std::vector<std::pair<std::string, std::string>> defines;
        std::vector<std::pair<std::string, core::FileWatcher::WatchId>> watches; // fichier surveillé -> surveillance
        bool dirty = false;
        bool active = true;
    };
    // Compile l'entrée ; `dependencies` reçoit le fichier et chaque include tenté, trouvé ou non, même si la compilation échoue.
    core::Result<CompiledShader> build(const Entry &entry, std::vector<std::string> &dependencies) const;
    void watchFiles(std::size_t index, const std::vector<std::string> &dependencies);

    IncludeResolver mResolver;
    ShaderCache *mCache = nullptr;
    core::FileWatcher mWatcher;
    std::vector<Entry> mEntries;
};

} // namespace orosmo::rhi
