// Simple game API (namespace `oro`), a thin layer over `orosmo::app::Application` : a game is a few scenes, each one a class.
//
//     #include <orosmo/orosmo.hpp>
//     using namespace oro;
//
//     struct Level : Scene
//     {
//         Entity player;
//         void start() override { player = cube({.color = Color::orange}); sunLight({-0.6f, -0.8f, -0.5f}); }
//         void update(float dt) override { if (keyDown(Key::Left)) position(player).x -= 2.0f * dt; }
//     };
//
//     int main(int argc, char **argv)
//     {
//         Game game("My game", argc, argv);
//         game.addScene<Level>("level");
//         return game.run("level");
//     }
//
// One frame : input is read, a requested scene change happens, `fixedUpdate` runs 0..n times at the physics rate, then `update`
// once, then the interface and the picture. A scene is destroyed on change together with the entities, meshes and view it made ;
// what must survive goes in `data<T>()`.
//
// Sound : `playSound`, `playSoundAt`, `playSoundOn`, `playMusic` ; volumes, categories and obstacles (simple_audio.hpp).
// Sounds declared by name like the actions (`static void sounds(Sounds &)`, `game.sounds()`), with rules against repetition and
// a limit of voices, played by the same calls : `playSound("bounce")` ; `soundStats`. Does the physics keep up : `physicsStats`.
// A scene prepared in advance (`static void preload(Preload &)`, `prepareScene`, `sceneProgress`) starts without freezing.
// While it is being prepared (`WhileLoading`) : the current scene goes on, a loading scene is shown (`setLoadingScene`), or the
// new scene starts with its own `loading` ; a scene may also prepare the next one and leave when it wants (`changeSceneWhenReady`).
// What may come later (decor, ambience) is asked in `desyncStart()`, after `start` : read in the background, it arrives while the
// scene plays (API-32). The same from `update` : `inBackground([&] { boss = object("boss"); })` ; any work on a thread, its result
// later on the main thread : `background([](Loader &load) { return load.model("car.glb"); }).then(...)` (API-37).
// Compute shaders (API-42, simple_compute.hpp) : `compute("shaders/erosion.comp")`, `gpuBuffer<T>(n)`, `gpuImage(w, h, format)`,
// `bind(...).set("rate", 0.2f).run(16, 16)`, `swap(a, b)`, `read(code)` ; shown without the CPU (`Shape::image`, `heightPlane`,
// `addEffect`).
//
// Alongside the scenes, for the whole game (added in main, started by `run`) :
//   - `Service` : its own thread, never touches a scene ; talks through `publish` / `read` (autosave, network...) ;
//   - `Monitor` : runs after the scene at each picture, sees it, and shows an interface above everything (counter, console...).
//
// No error to check : a call that fails is logged, and the game stops with the message. Engine side (rules 10 and 13) : no
// exception, no global state. Scenes listed by `OROSMO_SCENES` (src/game/scenes.cpp) are rebuilt and reloaded while the game runs
// in the debug and dev builds (API-29, simple_reload.hpp) ; those added by `addScene<S>` in `main` live in the executable.
#pragma once

#include <orosmo/app/application.hpp>
#include <orosmo/app/default_game.hpp>
#include <orosmo/app/module.hpp>
#include <orosmo/app/simple_audio.hpp>
#include <orosmo/app/simple_compute.hpp>
#include <orosmo/core/math_types.hpp>
#include <orosmo/core/random.hpp>
#include <orosmo/scene/entity.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <concepts>
#include <condition_variable>
#include <deque>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace orosmo::assets
{
struct Model;
struct LoadedObject;
struct OpenedGroup;
class TextureCache;
} // namespace orosmo::assets
namespace orosmo::anim
{
class AnimatedModel;
}
namespace orosmo::audio
{
struct Clip;
}
namespace orosmo::renderer
{
class Texture;
struct PbrMaterialDesc;
class PbrMaterial;
} // namespace orosmo::renderer
namespace orosmo::core
{
class TaskSystem;
}
namespace orosmo::ui
{
class FrameHistory;
namespace debug
{
class DebugTools;
}
} // namespace orosmo::ui

namespace oro
{

using ViewHost = orosmo::app::ViewHost;
using Vec2 = orosmo::core::Vec2;
using Vec3 = orosmo::core::Vec3;
using Position = orosmo::core::DVec3; // world positions are in double precision (metres)

// ── Colours ──────────────────────────────────────────────────────────────────
struct Color
{
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;

    static const Color white, black, grey, red, green, blue, yellow, orange, purple, brown;

    // A bright colour, different at each call ; the same sequence at each run unless `Game::setRandomSeed`. Safe from any thread.
    static Color random();
};
inline constexpr Color Color::white{1.0f, 1.0f, 1.0f, 1.0f};
inline constexpr Color Color::black{0.02f, 0.02f, 0.02f, 1.0f};
inline constexpr Color Color::grey{0.5f, 0.5f, 0.5f, 1.0f};
inline constexpr Color Color::red{0.85f, 0.18f, 0.15f, 1.0f};
inline constexpr Color Color::green{0.30f, 0.70f, 0.32f, 1.0f};
inline constexpr Color Color::blue{0.22f, 0.50f, 0.90f, 1.0f};
inline constexpr Color Color::yellow{0.95f, 0.82f, 0.20f, 1.0f};
inline constexpr Color Color::orange{0.92f, 0.50f, 0.18f, 1.0f};
inline constexpr Color Color::purple{0.58f, 0.30f, 0.80f, 1.0f};
inline constexpr Color Color::brown{0.48f, 0.30f, 0.16f, 1.0f};

// ── Numbers at random (API-31, API-35) ───────────────────────────────────────
namespace detail
{
// One 64-bit draw (more when it must be thrown away) of the generator of `Color::random`, under its lock (simple.cpp).
std::uint64_t randomBelow(std::uint64_t span); // in [0, span) ; span 0 : the 64 bits as they are
float randomBetween(float min, float max);
double randomBetween(double min, double max);
// API-35 : the same conversions from the draws of `generator` (an `oro::Random`, no lock), so both give the same numbers.
std::uint64_t randomBelow(orosmo::core::Random &generator, std::uint64_t span);
float randomBetween(orosmo::core::Random &generator, float min, float max);
double randomBetween(orosmo::core::Random &generator, double min, double max);
Color randomColor(orosmo::core::Random &generator); // one 32-bit draw : the hue
// A whole number in [min, max] from `below(span)` : one rule for `oro::random` and `oro::Random::random`.
template <std::integral T, class Below> T randomWhole(T min, T max, Below &&below)
{
    if (max < min)
        std::swap(min, max);
    const auto low = static_cast<std::uint64_t>(min);
    const auto span = static_cast<std::uint64_t>(static_cast<std::uint64_t>(max) - low + 1u); // 0 : all 64 bits
    return static_cast<T>(low + below(span));
}
} // namespace detail

// `random(1, 6)` : a whole number from `min` to `max`, both included. `random(20.0f, 60.0f)` : a real number from `min`
// included to `max` excluded (`random(a, a)` gives `a`). Both bounds of the same type (`random(0.0f, 1.0f)`, not
// `random(0, 1.0f)`) ; `min` above `max` : they are swapped ; a real bound that is not a finite number gives `min`.
// The same generator as `Color::random` : the same sequence at each run, on every platform, unless `Game::setRandomSeed`
// (its own conversion of the draws : no `std::uniform_*_distribution`, whose results differ from one library to the other).
// Each call takes one draw (more, rarely, for a whole number). Safe from any thread ; several threads drawing at once share
// the sequence in the order they come. Not reset by a reload of the scenes (the generator belongs to the engine).
// Several sequences that must not shift each other (the level, the loot, the enemies) : `oro::Random` below.
template <std::integral T>
    requires(!std::same_as<T, bool>)
T random(T min, T max)
{
    return detail::randomWhole(min, max, [](std::uint64_t span) { return detail::randomBelow(span); });
}
template <std::floating_point T>
    requires(std::same_as<T, float> || std::same_as<T, double>)
T random(T min, T max)
{
    return detail::randomBetween(min, max);
}

// API-35 : a sequence of its own, apart from the one `random(min, max)` and `Color::random` share. One object per use : the
// level drawn from its seed stays the same however many times the loot or the enemies drew before or in between.
//
//     Random level(seed);                 // the same map for the same seed
//     const int rooms = level.random(5, 9);
//     Random loot(1234);
//     const float gold = loot.random(10.0f, 20.0f);
//
// `random(min, max)` : exactly the overloads, bounds and conversions of the free function (whole numbers in [min, max], reals
// in [min, max), swapped bounds, a real bound not finite gives `min`), and `color()` the draw of `Color::random`. Its own PCG32
// (orosmo/core/random.hpp, rule 9 : no `rand`, no clock) : `Random(s)` gives the numbers the shared sequence gives after
// `Game::setRandomSeed(s)`, on every platform. A value : copied, it goes on twice the same way (a save of a game keeps it).
// Not locked : an object used by several threads at once needs a lock of yours (or one object per thread).
class Random
{
  public:
    // Its seed is one draw of the shared sequence (`random`, `Color::random`) : two objects made this way differ, and the whole
    // stays the same at each run under `Game::setRandomSeed` ; the shared sequence moves on by that draw. A sequence that must
    // not depend on anything else : give it a seed.
    Random() : Random(detail::randomBelow(0)) {}
    explicit Random(std::uint64_t seed) noexcept : generator_(seed) {}

    template <std::integral T>
        requires(!std::same_as<T, bool>)
    T random(T min, T max)
    {
        return detail::randomWhole(min, max, [this](std::uint64_t span) { return detail::randomBelow(generator_, span); });
    }
    template <std::floating_point T>
        requires(std::same_as<T, float> || std::same_as<T, double>)
    T random(T min, T max)
    {
        return detail::randomBetween(generator_, min, max);
    }
    // A bright colour, the draw of `Color::random`.
    Color color() { return detail::randomColor(generator_); }

    friend bool operator==(const Random &, const Random &) noexcept = default;

  private:
    orosmo::core::Random generator_;
};

// A shape to create : `cube({.position = {0, 1, 0}, .color = Color::red})`.
// API-40 : light an object gives off itself (emission), its colour times `strength` : `{Color::orange, 4.0f}`. Strength 0 : no
// glow. With the bloom of the game (`Game::setBloom`, Auto by default), what glows brighter than white gets a halo.
// M10 L5 : `emissiveLighting` true (`{Color::orange, 4.0f, true}`) : the glow lights the other objects too, as
// `Entity::setEmissiveLighting`.
struct Glow
{
    Color color = Color::white;
    float strength = 0.0f;
    bool emissiveLighting = false;
};

struct Shape
{
    Vec3 position{0.0f};
    Vec3 size{1.0f}; // full size (metres) ; a plane uses x and z
    Color color = Color::white;
    // An image (PNG, JPEG, KTX2) laid on the shape ; `color` tints it. Relative paths : from the program, then its resources.
    std::string texture{}; // a default initializer : `{.color = ...}` alone must not warn
    Glow glow{};           // API-40 : `cube({.glow = {Color::yellow, 3.0f}})` ; see `Entity::setGlow`
    // M10 L3 : surface of the material, with `Game::enableReflections` : `roughness` 0 a mirror to 1 matte, `metallic` 0 to 1 a
    // metal (the reflection takes its colour). Not set : the default material's. See `Entity::setRoughness`.
    std::optional<float> roughness{};
    std::optional<float> metallic{};
    // API-42 : instead, an image of the GPU (`gpuImage`, written by a compute program) : what the program writes is shown, without
    // the CPU. Wins over `texture`. A swap of the image (`swap(a, b)`) is followed.
    GpuImage image{};
};

// API-42 : a grid whose heights are read from an image of the GPU (`Scene::heightPlane`) : the terrain of an erosion, shown as the
// compute programs change it, without the CPU. Lit by the lights of the scene (no shadow cast or received).
struct HeightPlane
{
    Vec3 position{0.0f};
    // x and z : the extent (metres) ; y : the height of a texel worth 1 (the red channel of the image : R32F, RG32F, RGBA16F or RGBA8).
    Vec3 size{10.0f, 1.0f, 10.0f};
    Color color = Color::white;   // tints it
    GpuImage colors{};            // optional : the colour of each texel (RGBA8, RGBA16F), the same size or not ; else `color`
    std::uint32_t resolution = 0; // vertices per side, 2 to 1024 ; 0 : the width of the image (at most 1024)
};

// A model to place : `model("hero.glb", {.position = {0, 0, 0}})`.
struct ModelDesc
{
    Vec3 position{0.0f};
    Vec3 scale{1.0f};
    // M10 L7c-8 : Unity's Generate Lightmap UVs. True : when the file is read, each of its meshes without a second set of UVs
    // (glTF's TEXCOORD_1) gets one, unwrapped for the lightmaps (charts that do not overlap) ; a mesh that has its own keeps it.
    // Needed for `Entity::setContributeGI` to give the model its lightmaps when its file has no such UVs. The unwrap takes time
    // (about a second for 100 000 triangles), each time the file is read : for `model` only ; an object file asks for it itself
    // (`"generateLightmapUvs": true`), and its compiled `.asset` keeps the UVs. Without effect on an animated model.
    bool generateLightmapUvs = false;
};

// Objects and groups described by files (`Scene::object`, `Scene::loadGroup`) : which files are read.
//   Sources  : the JSON files of the project's `assets/` folder (`props/tree.object.json`, `decor.group.json`), as written ;
//   Compiled : the `.asset` files `orosmo build-assets` (or `make release`) wrote, in the same tree (`props/tree.asset`) ;
//   Auto     : Sources in the debug and dev builds, Compiled in the final build (the default).
enum class AssetFiles : std::uint8_t
{
    Auto,
    Sources,
    Compiled,
};

// Where a group loaded from a file stands : what is given wins, field by field, over its file ; what neither gives is (0, 0, 0),
// no turn (degrees, as `setRotation`), size 1. `loadGroup("decor", {.position = Vec3{100, 0, 0}})`.
struct Placement
{
    std::optional<Vec3> position{};
    std::optional<Vec3> rotation{};
    std::optional<Vec3> scale{};
};

// Another shape for an object, from a glTF file or a model built by the program : `mesh("tree_far.glb")`.
struct MeshSource
{
    std::string file{};
    std::shared_ptr<const orosmo::assets::Model> data{};
};
inline MeshSource mesh(std::string file) { return {std::move(file), nullptr}; }
MeshSource mesh(orosmo::assets::Model data);

// `mesh` from `distance` metres of the camera on : `setLod(tree, {{mesh("medium.glb"), 20}, {mesh("far.glb"), 60}})`.
struct DetailLevel
{
    MeshSource mesh;
    float distance = 0.0f;
};

// Shadow flags, combined with `|` : `object.setShadow(Shadow::Static | Shadow::Dedicated)`. Only what is named changes ; what is not
// named stays as it is. Two opposite flags in one call (`Cast | NoCast`) are a mistake : the call is refused and logged.
//
//   what it is about        names                          for
//   casts a shadow          Cast, NoCast                   shapes, models, lights (cubes and spheres cast by default, planes do not)
//   receives shadows        Receive, NoReceive             shapes and models (all receive by default) ; `NoReceive` : no shadow
//                                                          darkens it, its own shadow is still cast (lights : `NoReceive` refused)
//   does not move           Static, Dynamic                shapes : lights with `Cached` draw its shadow once and keep it
//   cache of a light        Cached, Uncached               lights : only what moves is redrawn each picture
//   own picture             Dedicated, Ordinary            shapes and models : `Dedicated` is much sharper, for what matters
//   ready-made settings     Hero, Normal, Minor            shapes and models : Hero = Dedicated, no distance of its own ; Normal =
//                                                          Ordinary, none ; Minor = Ordinary, no shadow beyond 15 m
// In one call the ready-made setting is applied first : `Minor | Dedicated` is Dedicated, with the distance of Minor.
enum class Shadow : std::uint16_t
{
    None = 0, // nothing named : nothing changes
    Ordinary = 1u << 0,
    Dedicated = 1u << 1,
    Cast = 1u << 2,
    NoCast = 1u << 3,
    Receive = 1u << 4,
    NoReceive = 1u << 5,
    Static = 1u << 6,
    Dynamic = 1u << 7,
    Cached = 1u << 8,
    Uncached = 1u << 9,
    Hero = 1u << 10,
    Normal = 1u << 11,
    Minor = 1u << 12,
};
constexpr Shadow operator|(Shadow a, Shadow b) noexcept
{
    return static_cast<Shadow>(static_cast<std::uint16_t>(a) | static_cast<std::uint16_t>(b));
}
constexpr Shadow operator&(Shadow a, Shadow b) noexcept
{
    return static_cast<Shadow>(static_cast<std::uint16_t>(a) & static_cast<std::uint16_t>(b));
}
constexpr Shadow &operator|=(Shadow &a, Shadow b) noexcept { return a = a | b; }
// True when `set` names every flag of `flags`.
constexpr bool has(Shadow set, Shadow flags) noexcept { return (set & flags) == flags && flags != Shadow::None; }

// Ready-made settings, `setShadowImportance` (the same as the flags `Hero`, `Normal`, `Minor`) : Hero has a dedicated shadow ;
// Minor casts none beyond 15 m of the camera.
enum class ShadowImportance : std::uint8_t
{
    Hero,
    Normal,
    Minor,
};
// Two pictures for one light : what does not move (`setStatic`) is drawn once in a fine one, the rest in another, each time.
// 0 : the one of the quality ; both 0 : one picture only.
struct ShadowResolution
{
    std::uint32_t fixed = 0;
    std::uint32_t moving = 0;
};

// API-40 : the halo around what glows (`Game::setBloom`). Auto : only while something seen glows (`setGlow`, `Shape::glow`, a
// glTF model whose material has an emission) ; a picture where nothing glows is exactly the one without bloom.
enum class Bloom : std::uint8_t
{
    Auto,
    On,  // always : what the lights make brighter than white glows a little too
    Off, // never : what glows is still bright, without a halo
};

// M10 L3 : reflections on shiny things (`Game::enableReflections`) : what is seen in the picture is reflected by what is smooth
// (`Shape::roughness`, `Entity::setRoughness`). The more steps, the finer and the dearer.
enum class ReflectionQuality : std::uint8_t
{
    Low,    // 16 steps per ray
    Medium, // 32
    High,   // 64
};

// G1315 : the edges of what is computed at half resolution (`Game::setHalfResolutionEdges`, with
// `setGlobalIlluminationHalfResolution` and `setShadowHalfResolution`).
enum class HalfResolutionEdges : std::uint8_t
{
    Exact, // computed whole : the outlines and the sharp edges of the shadows as without the half resolution
    Fast,  // never computed whole : a little faster, small steps on the thin shadows
};

// M10 bis L5 (REN-40) : how what lets light through is drawn (`Game::setTransparencyMode`). The names of Unreal's
// « Order Independent Transparency » and Unity's sorting of transparent objects.
enum class TransparencyMode : std::uint8_t
{
    Sorted,          // the default : each transparent object drawn from the back to the front (by its centre)
    WeightedBlended, // order-independent transparency, weighted blended : crossing objects mix right whatever the order, approached
};

// M10 L6 : light that bounces (`Game::enableGlobalIllumination`). The probes of the volume see the scene a few at a time, each
// picture : the more probes per picture and the finer their views, the faster the light follows what moves, and the dearer.
enum class GlobalIlluminationQuality : std::uint8_t
{
    Low,    // 4 probes per picture, views of 8 × 8 pixels
    Medium, // 8 probes, 16 × 16
    High,   // 16 probes, 16 × 16
};

// M10 L7 : what a light gives to the baked lighting (`Entity::setLightMode`, `Scene::bakedLighting`, `Game::enableBakedLighting`).
// The names and the meaning of Unity's light modes (`Light.lightmapBakeType`) ; Unreal says Movable, Stationary and Static.
enum class LightMode : std::uint8_t
{
    Realtime, // the default : lit and shadowed each picture, nothing baked (it does not light the bake)
    Mixed,    // lit and shadowed each picture ; the light it bounces off the walls is baked
    Baked,    // everything baked (its light and what bounces) : once the baked lighting is loaded it costs nothing each picture,
              // casts no shadow of its own (the probes see where it does not reach) and must not move
};

// M10 L7c-7 : quality of the lightmaps baked with the lighting (`Game::enableBakedLighting`), Unity's Progressive Lightmapper presets
// (A138). `Game::lightmapSettings()` then tunes every field ; `--bake-quality low|medium|high` (and `orosmo bake --quality`) wins
// for one bake : Preview, Medium, High.
enum class BakedLightingQuality : std::uint8_t
{
    Preview, // 5 texels per metre, 16 samples, 1 bounce : a quick look
    Medium,  // 10 texels per metre, 64 samples, 2 bounces (the default)
    High,    // 20 texels per metre, 256 samples, 3 bounces : the final version
};

// M10 bis L20 (A155 point 6) : what bakes the lightmaps (`Game::setLightmapper`), Unity's Lighting Settings › Lightmapper (Progressive
// CPU, Progressive GPU) ; Blender says Device : CPU / GPU Compute. The same pictures within a small difference, faster on the GPU.
enum class Lightmapper : std::uint8_t
{
    Cpu,  // the default : on the processor (all its cores), the reference
    Gpu,  // on the graphics card (compute, or its ray tracing when it has it) ; without what it needs : on the CPU, with a warning
    Auto, // the GPU when it can, else the CPU (a message says which)
};

// M10 L7c-7 : what an object that contributes to the baked lighting (`Entity::setContributeGI`) reads (Unity's Receive Global
// Illumination).
enum class ReceiveGI : std::uint8_t
{
    Lightmaps,   // its own lightmap : sharp baked shadows and bounces on it (the default)
    LightProbes, // the probes of `irradianceVolume`, as a moving object (it still hides and bounces light in the bake)
};

// REN-20 (A162 point 10) : how the scene, drawn smaller than the window (`Game::setUpscaler`), is brought back to its size. Unity's
// URP names (Upscaling Filter : Bilinear, FidelityFX Super Resolution 1.0) and Unreal's (TAAU, Temporal Anti-Aliasing Upsample).
enum class Upscaler : std::uint8_t
{
    Bilinear, // the default : stretched smoothly ; at scale 1 the picture is the same as without any upscaler
    Fsr1,     // AMD FidelityFX Super Resolution 1 : sharper edges than Bilinear, at almost the same cost
    Taau,     // temporal upsampling : the pictures before add their details (smoother edges, also at scale 1) ; set before run
};

enum class ShadowQuality : std::uint8_t
{
    Low, // short range, small pictures of the shadows : weak machines
    Medium,
    High, // the defaults of the engine
};

// ── Objects, chained : `Entity` ──────────────────────────────────────────────
class Scene;
class Group;

namespace detail
{
// Where a scene is, for the handles it gave : a handle outliving its scene finds `scene == nullptr` or another `serial`.
struct SceneLink
{
    Scene *scene = nullptr;
    std::uint64_t serial = 0;
};
struct ObjectBook; // kind, name and file of each object of a scene (simple_debug.cpp, API-25)
struct Prepared;   // what a preparation made, taken by the scene it was made for (simple_prepare.cpp, API-27)
struct Learning;   // what the scenes load, learned by playing (simple_learn.cpp, API-33)
struct ReadJob;    // a file read on a thread, and what it gave (simple_prepare.cpp, API-37)

// API-29 : a name for a type, the same in the executable and in every version of the game library built by the same compiler
// (an address per type would differ from one to the other). Without RTTI (docs/03 §7).
template <class T> const char *typeSignature() noexcept
{
#if defined(_MSC_VER) && !defined(__clang__)
    return __FUNCSIG__;
#else
    return __PRETTY_FUNCTION__;
#endif
}
// The key of `data<T>()` and of the board : the name and the size of the type (one changed by a reload is another value, never
// the old one read with the new layout).
struct TypeKey
{
    std::string name;
    std::size_t size = 0;
};
struct TypeKeyView
{
    std::string_view name;
    std::size_t size = 0;
};
struct TypeKeyLess
{
    using is_transparent = void;
    template <class A, class B> bool operator()(const A &a, const B &b) const noexcept
    {
        const int order = std::string_view(a.name).compare(std::string_view(b.name));
        return order != 0 ? order < 0 : a.size < b.size;
    }
};
template <class T> TypeKeyView typeKey() noexcept { return {typeSignature<T>(), sizeof(T)}; }
} // namespace detail

// What a group can define for its objects (`Group::unset`, `Entity::inherit`).
enum class GroupSetting : std::uint8_t
{
    Cast,           // casts a shadow or not
    Static,         // does not move (shapes)
    Dedicated,      // own shadow picture
    ShadowDistance, // no shadow beyond this distance
    ShadowLod,      // simpler meshes for the shadow
    Lod,            // simpler meshes for the picture (models)
    Visible,
    Receive,          // receives shadows or not (API-24)
    Active,           // `setActive` (API-34)
    AnimationEndPose, // `setAnimationEndPose` (API-41)
    ContributeGI,     // `setContributeGI` (M10 L7c-7)
};

// API-41 : what a model shows when a clip it played once (`Scene::play`) reaches its end and it has no default animation
// (`Scene::setDefaultAnimation` : with one, the end always goes back to it). Said once per object (`Entity::setAnimationEndPose`),
// per group, or in its `*.object.json` (`"animationEndPose": "hold"` or `"rest"`), not at each `play`.
enum class AnimationEndPose : std::uint8_t
{
    HoldLastPose, // the last pose of the clip stays (the default, as before API-41)
    RestPose,     // back to the rest pose of the model, faded over the fade of the `play`
};

// An object, a light : the handle every creation call gives, and the way to set it. Every setter returns the object, so they chain :
//
//     const Entity sun = sunLight({-0.5f, -0.8f, -0.4f}).setShadow(Shadow::Cached).setShadowResolution(2048);
//
// It is the engine handle (`index`, `generation`, `==`, `std::hash`, `world.get(entity, ...)`) plus the scene it came from, so a
// copy is cheap (24 bytes) and may be kept. The setters do what `Scene::setXxx(entity, ...)` does (both stay). The scene given to
// the handle is checked at each call : once that scene is gone (change of scene, end of the game) or when the handle comes from a
// raw `orosmo::scene::Entity`, a setter logs a warning, does nothing and returns the object as it was. A handle must not outlive
// its `Game`. Setters are `const` : the handle does not change, the object does.
class Entity : public orosmo::scene::Entity
{
  public:
    constexpr Entity() noexcept = default;
    // From the engine handle : it knows no scene, its setters do nothing (use the `Scene` ones with it).
    constexpr Entity(const orosmo::scene::Entity &handle) noexcept : orosmo::scene::Entity(handle) {}
    constexpr Entity(const orosmo::scene::Entity &handle, const detail::SceneLink *link, std::uint64_t serial) noexcept
        : orosmo::scene::Entity(handle), link_(link), serial_(serial)
    {
    }

    // ── Place (`Scene::setPosition`, `setScale`, `setRotation`, `rotate`, `teleport`) ──
    Entity setPosition(Position where) const;
    Entity teleport(Position where) const;
    Entity setScale(Vec3 scale) const;
    Entity setScale(float uniform) const;
    Entity setRotation(Vec3 degrees) const;
    Entity rotate(Vec3 degrees) const;
    Entity setVisible(bool visible) const;
    // Cubes, spheres and planes (API-26) : drawn with every other shape of their kind in ONE draw call, shadows too (the default).
    // `false` : drawn alone, with a mesh of its own (one more call ; for a test, or a shape you compare with the others).
    // Models and textured shapes are always drawn alone : refused and logged.
    Entity setInstanced(bool instanced) const;
    // API-34 : an inactive object stays in the scene, kept as it is, without any effect : hidden and without a shadow, its sounds
    // paused (those played on it meanwhile wait too), no longer an obstacle for the sound, its animation stopped where it is.
    // Its place, settings, group and name stay ; it is still listed by `objects()`, `find` and the debug tools (F12, "inactive").
    // `setActive(true)` takes it back where it was : the sounds go on, the animation from the same time, shown as `setVisible`
    // says. `setVisible` stays apart (hides only). Shapes, models and lights : API-40, an inactive light no longer lights nor
    // casts a shadow (no picture of its shadow, no room in the atlas) and keeps all its settings ; back, it lights as before.
    Entity setActive(bool active) const;
    // API-41 : models ; what the end of a clip played once shows when there is no default animation (see `AnimationEndPose`).
    Entity setAnimationEndPose(AnimationEndPose pose) const;
    AnimationEndPose animationEndPose() const;
    // API-40 : the object gives off light of this colour, times `strength` (see `Glow`). A shape glows on top of its colour ; a
    // model's glow REPLACES what its materials give off (`setGlow(Color::black, 0)` : a glTF lamp switched off). A cube, sphere or
    // plane that glows is drawn alone (one draw call more), back with the others of its kind once it no longer glows. Strength
    // negative or not finite : refused (logged).
    Entity setGlow(Color color, float strength = 1.0f) const;
    // No glow of its own any more : a shape no longer glows, a model glows as its materials say (the default).
    Entity removeGlow() const;
    // M10 L5 : true : what the object gives off (its glow, or a model's materials) lights the other objects too, as lights the
    // engine makes for it at each picture : they follow it when it moves, changes its glow, hides or is inactive. False (the
    // default) : it glows without lighting anything. The only setting : the lights copy its shape (a plane or a cube lights from
    // its faces, a sphere from its centre, a model from where its glowing parts are, see `orosmo/renderer/glow_light.hpp`), their
    // strength is the glow times the area. The object does not light itself ; the light casts no shadow and goes through the
    // other objects. Shapes and models (else refused, logged). Many objects : at most 32 lights in all, the brightest first.
    Entity setEmissiveLighting(bool lights = true) const;
    bool emissiveLighting() const;
    // M10 L3 : how much a cube, sphere or plane (without a texture) reflects what is around it, with `Game::enableReflections` :
    // `roughness` 0 a mirror to 1 matte ; `metallic` 0 to 1 (a metal reflects in its own colour, a non-metal mostly at grazing
    // angles). Only what is seen in the picture is reflected (see `Game::enableReflections`). Out of [0, 1] : bounded ; not a
    // finite number : refused (logged). A model or a textured shape keeps its material's (logged).
    Entity setRoughness(float roughness) const;
    Entity setMetallic(float metallic) const;
    // M10 bis L20 (A153 point 5) : glass. Names of glTF (KHR_materials_transmission, KHR_materials_volume, KHR_materials_ior) and
    // of Blender's Principled BSDF (Transmission, IOR) ; Unity HDRP and Unreal say Refraction. Set on every PBR material of the object
    // (all those of a model, of its levels of `setLod` too), as `setGlow` : what is behind it is seen through it, bent.
    //   `factor` : how much light goes through, 0 (opaque) to 1 (clear glass) ; `ior` : index of refraction (1.5 : glass, 1.33 :
    //   water, 1 : no bending), 1 or more. Its colour (the shape's, the material's base colour) tints what is seen.
    // A cube, sphere or plane that is not textured gets a PBR material of its own, drawn alone, smooth (roughness 0.05, metallic 0,
    // or those of `setRoughness` / `setMetallic` given before) : it then keeps it, `setTransmission(0)` included, and refuses
    // `setRoughness` / `setMetallic` (as a shape of an object file with layers). A shape that contributes to the lightmaps
    // (`setContributeGI`) : refused, as a crowd. Out of bounds : bounded ([0, 1], 1 or more) ; not finite : refused (logged).
    Entity setTransmission(float factor, float ior = 1.5f) const;
    // Thick glass : `thickness` (metres, in the object's own frame : 0 thin walls, no shift), and what the light loses on its way
    // through (Beer-Lambert) : `attenuationColor` is what is left after `attenuationDistance` metres (0 : nothing lost, whatever the
    // length). glTF's thicknessFactor, attenuationColor, attenuationDistance (KHR_materials_volume). Seen only with `setTransmission`.
    Entity setVolume(float thickness, Color attenuationColor = {1.0f, 1.0f, 1.0f}, float attenuationDistance = 0.0f) const;
    // A mask laid over the transmission (glTF's transmissionTexture, its red channel, multiplied by the factor) : black, opaque ;
    // white, as `setTransmission` says. An image of the project (PNG, JPEG, KTX2 ; relative paths : from the program, then its
    // resources), read as data (not sRGB), on the object's UV. Without `setTransmission` before, a factor of 0 becomes 1 (the mask
    // alone decides) ; after it, even `setTransmission(0)`, the factor stays. Empty path : the mask is taken off (factor and volume
    // unchanged). The same file twice is read once. A file that cannot be read, or a material that cannot be made : refused, nothing
    // changed on any material. A model's own transmission map (glTF) is replaced ; its thickness map, in the
    // green channel of the same file, is no longer read (one binding for both, G1162).
    Entity setTransmissionTexture(const std::string &path) const;

    // ── Shadows (with `game.enableShadows()` ; without, these do nothing) ──
    // Flags : see `Shadow`. Replaces `setCastShadows`, `setStatic`, `setShadowCached` and the older `setShadow`.
    Entity setShadow(Shadow flags) const;
    Entity setShadowImportance(ShadowImportance importance) const;
    Entity setShadowResolution(std::uint32_t pixels) const;     // lights
    Entity setShadowResolution(ShadowResolution pixels) const;  // lights
    Entity setShadowPriority(int priority) const;               // lights
    Entity setSourceRadius(float metres) const;                 // lights (M10 L4, `Scene::setSourceRadius`)
    Entity setSourceAngle(float degrees) const;                 // the sun (M10 L4, `Scene::setSourceAngle`)
    Entity setShadowMaxDistance(float metres) const;            // shapes and models ; 0 : no limit
    Entity setLod(std::vector<DetailLevel> levels) const;       // models
    Entity setShadowLod(std::vector<DetailLevel> levels) const; // shapes and models

    // ── Spot lights (API-40, `Scene::spotLight`) ──
    // Half the opening of the cone : from its axis to its edge, in degrees, more than 0 and less than 180 (else refused, logged).
    Entity setSpotAngle(float degrees) const;
    // How the edge fades : 0, a sharp edge ; 1, the light fades from the axis to the edge ; 0.2 by default. Within [0, 1].
    Entity setSpotSoftness(float softness) const;

    // ── Rect and disk lights (REN-42, `Scene::areaLight`, `Scene::diskLight`) ──
    // Its size in metres, more than 0 (else refused, logged) : a rectangle `width` × `height` ; a disk of diameter `width`
    // (`height` is not read).
    Entity setLightSize(float width, float height) const;
    // True : it lights on both sides ; false (by default) : only where `direction` goes.
    Entity setTwoSided(bool twoSided) const;

    // ── Baked lighting (M10 L7, `Scene::bakedLighting`) ──
    // Lights : what it gives to the baked lighting (see `LightMode`). Realtime by default. A Baked light keeps lighting in real
    // time while no baked lighting is loaded. Else refused (logged).
    Entity setLightMode(LightMode mode) const;
    // M10 L7c-7 : lightmaps (Unity's Contribute Global Illumination, its Static flag ; Unreal's Static mobility). True : the bake
    // (`--bake-lighting`, `orosmo bake`) sees the object : it hides and bounces the light of the Mixed and Baked lights, and it
    // gets a lightmap, a texture of the light baked on its surface (sharp shadows, bounces, the sky), read once the scene's
    // `bakedLighting` is loaded, instead of the probes. The object must not move afterwards (moved, its lightmap is wrong until
    // the next bake) ; it gets `Shadow::Static` unless it chose `Shadow::Dynamic` itself. Cubes, spheres and planes, with or
    // without a texture : each is drawn alone, with a mesh of its own that has its lightmap UVs.
    // M10 L7c-8 : models too (`model`, an `object` whose file gives a mesh) : each of its meshes, where its node puts it, is seen
    // by the bake with the mean colour of its material, and gets its own lightmap if it has lightmap UVs (its file's TEXCOORD_1,
    // or `ModelDesc::generateLightmapUvs` / `"generateLightmapUvs"` of its object file) ; without them it still hides and bounces
    // the light, and reads no lightmap (logged). Two objects of the same file get each their own. Static models only : a model
    // with a skin or an animation is refused (logged).
    // False (the default) : nothing baked on it ; the picture and the baked file are the ones without lightmaps.
    Entity setContributeGI(bool contributes = true) const;
    bool contributeGI() const;
    // What it reads (see `ReceiveGI`) ; Lightmaps by default.
    Entity setReceiveGI(ReceiveGI receive) const;
    // Its texels per metre, times `scale` (Unity's Scale In Lightmap) : 2 for a sharper lightmap, 0.5 for a coarser one. More
    // than 0, finite (else refused, logged).
    Entity setLightmapScale(float scale) const;
    // Its lightmap is `texels` × `texels` (Unreal's Overridden Light Map Res), whatever its size ; 0 : from its area (the default).
    // At most 16384.
    Entity setLightmapResolution(std::uint32_t texels) const;
    // M10 L7d : a Baked or Mixed light that follows a known path (the same each time ; back and forth too), like Blender's Follow
    // Path constraint or Unity's SplineAnimate. `points` : a polyline, gone along at a constant speed (in the frame of
    // `setPosition`). The bake (`--bake-lighting`, `orosmo bake`) puts the light at `keyframes` places along it (2 to 64 :
    // t = 0, 1 / (keyframes - 1)… 1) and writes one file each, named from `Scene::bakedLighting` (`room.oglight` : `room.k0.oglight`,
    // `room.k1.oglight`…) ; the other lights stay where they are. In the game, `setPathPosition(t)` puts the light at t and the
    // baked lighting is the blend of the two nearest keyframes. One per scene (another light : the path moves to it). The light
    // is put at the start of the path. Refused (logged) : fewer than 2 points, a path of no length, keyframes out of range.
    Entity setBakedPath(std::vector<Position> points, int keyframes = 5) const;
    // M10 L7d : where the light is on its baked path : t from 0 (its first point) to 1 (its last), clamped. The light is put there
    // and the baked lighting blended between the two nearest keyframes (the next picture). The same t always gives the same
    // light, going or coming back. Ignored during the bake (the bake places the light).
    Entity setPathPosition(float t) const;

    // ── Group (see `Group`) ──
    // The group of the object (an empty `Group` when it is in none).
    Group group() const;
    // What the object set itself is its own and wins over its group. After this, the group's value (if it defines one) applies.
    Entity inherit(GroupSetting setting) const;
    Entity inherit() const; // every setting

    // ── Reading and the rest ──
    bool exists() const;
    Position position() const; // a copy
    Vec3 scale() const;
    Vec3 rotation() const; // degrees
    bool visible() const;  // as `setVisible` set it, even while inactive
    bool active() const;   // API-34 : false after `setActive(false)` (or its group's)
    void destroy() const;  // with what hangs on it
    // A name of your own (API-25) : shown by `Scene::objects()` and the debug tools (F12), found by `Scene::find`. Several
    // objects may share one ; an empty name removes it.
    Entity setName(std::string name) const;
    std::string name() const; // empty : none

  private:
    friend class Scene;
    friend class Group;
    friend class Animation;
    friend class PlayRule;
    Scene *scene(const char *call) const; // null (and a warning) when the scene is gone or unknown
    const detail::SceneLink *link_ = nullptr;
    std::uint64_t serial_ = 0;
};

// ── Animation of a model : `Animation` (API-39) ──────────────────────────────
// Why the clip of an `Animation` ended (`Animation::onEnd`).
enum class AnimationEnd : std::uint8_t
{
    Finished, // played once, it reached its end by itself (a clip that loops never does)
    Stopped,  // `stopAnimation`, another `play` on the same model, the model destroyed, or its clip missing on arrival (API-32)
};

// The clip `Scene::play` (or `playOn`, `playOver`) has just started on a model (once, by default), set by chained calls (like
// the setters of `Entity`) :
//
//     play(oro, "marche", 0.2f).loop();                        // in a loop, faded in over 0.2 s from what was shown
//     play(oro, "salut").speed(1.5f)                           // once, cut
//         .onEnd([this] { play(oro, "depart", 0.3f); });       // when it has played to its end
//     play(oro, "course", 0.2f).loop().keep("salut");          // lot 2 : stops everything but the clips named
//     play(oro, "nage").layer(2);                              // replaces layer 2 only
//     playOn(oro, "salut").bones({"epaule_d"});                // only these bones (and those under them)
//
// Layers (API-41 numbers) : 0 is the default animation (`Scene::setDefaultAnimation`, always in a loop), 1 is `play` (the whole
// body ; it pauses layer 0, which goes on where it was when the play ends or is stopped), 2 and above are `playOn` / `playOver`
// (and `play(...).layer(n)`), laid over the others by their numbers.
//
// The settings of the chain apply together : in the picture of `play`, each setter makes the play again from what the model
// showed before it, with every setting given so far (nothing has moved yet : the model advances after `update`) ; the pose is
// worked out once, after. Later, `loop`, `speed` and `onEnd` change the play where it is (time kept) while it is still the
// play of its model. A model that waits for its file (API-32, `desyncStart`) takes them all on arrival. Once another `play`
// or a stop replaced it, a setter does nothing (said in the debug build of the game) ; once its scene is gone, a warning.
// False (`if (!play(...))`) : not a model of this scene, or no clip of that name (logged) ; its setters then do nothing. A
// copy names the same play (the model and a number) : cheap to keep. Main thread only.
class Animation
{
  public:
    Animation() noexcept = default;
    explicit operator bool() const noexcept { return id_ != 0; } // the play was accepted

    Animation loop(bool loop = true) const; // in a loop until another play or a stop (`loop(false)` : once again)
    Animation speed(float speed) const;     // 1 : as made ; 0 : stands still ; negative : backwards ; not finite : refused (logged)
    // `code` runs once, when this clip, played once, has played to its end by itself (`AnimationEnd::Finished`) : not when it is
    // stopped or replaced, never for a clip that loops (`.loop()`). The second form runs at every end, with why. On the main
    // thread, after `update` of the scene and the monitors, at the first picture that sees the end : at most one picture after
    // it. Again : replaces the previous one. Dropped, never run : when the scene that played it is left (a monitor's go on), at
    // a reload of the scenes (no code of the old library is kept : set it again in `reloaded()`), at `Game::detach`.
    Animation onEnd(std::function<void()> code) const;
    Animation onEnd(std::function<void(AnimationEnd why)> code) const;
    // Lot 2, layers (in the picture of the play only ; later : nothing, said in the debug build). A model plays one clip per
    // layer, laid one over the other by their numbers (API-41 : 0 the default animation, 1 `play`, 2 and above the others).
    // `layer(n)` : this play replaces what layer `n` plays and nothing else (`play` : on 1 or above, 0 is the default
    // animation ; `playOn` / `playOver` : 2 or above ; else refused, logged).
    Animation layer(int layer) const;
    // `play` without `layer` stops everything the model plays on layers 2 and above, but the clips named here (layer 1 is
    // replaced anyway ; the default animation, layer 0, is paused, not stopped). Several : `keep("respire", "regard")`.
    template <typename... Clips>
        requires(std::constructible_from<std::string, const Clips &> && ...)
    Animation keep(const Clips &...clips) const
    {
        return keepClips({std::string(clips)...});
    }
    // `playOn` / `playOver` : only these bones and those under them, among those the clip animates. A bone the model has not :
    // the play is undone, false (logged).
    Animation bones(std::vector<std::string> bones) const;

    Entity model() const noexcept { return model_; }

  private:
    friend class Scene;
    Animation keepClips(std::vector<std::string> clips) const;
    Animation(Entity model, std::uint64_t id) noexcept : model_(model), id_(id) {}
    Scene *scene(const char *call) const; // null when refused, or when its scene is gone (a warning)
    Entity model_{};
    std::uint64_t id_ = 0; // the play, in its scene (0 : refused)
};

// API-41 : a rule given by `Scene::playWhile` : while its condition is true, its clip plays in a loop on the whole body (layer 1),
// as `play(...).loop()` would :
//
//     playWhile(oro, "court", [this] { return playerSpeed > 10; }, 0.2f).priority(1);
//     playWhile(oro, "marche", [this] { return playerSpeed > 1; }, 0.2f);
//
// Every picture, on the main thread, after `update` of the scene and the monitors (and after the `Animation::onEnd` due), before
// the models move, the conditions of a model are asked, the highest priority first (the first declared first between equal
// priorities), up to the first that is true : that rule wins. Its clip fades in over its fade ; from one rule to another, the
// clips fade directly from one to the other (the fade of the new one) ; when no condition is true any more, the clip stops,
// faded over the fade of its rule, and the default animation goes on (no default animation : the rest pose). An explicit `play`
// on layer 1 wins over the rules while it plays (they are not asked) ; at its end, the rules are asked before the default
// animation comes back. Not asked for an inactive object (`setActive(false)`), a paused model (`pauseAnimation`) or a model
// waiting for its file. While its condition stays true, a stop of its clip (`stopAnimation`) lasts one picture. Gone with the
// model, with the scene, at a reload of the scenes (the condition is code of the game : set them again in `reloaded()`), or by
// `stop()`. A copy names the same rule. Main thread only.
class PlayRule
{
  public:
    PlayRule() noexcept = default;
    explicit operator bool() const; // the rule is still there (accepted, not stopped, its model and scene still there, no reload)

    // Among the rules of the model whose condition is true, the highest priority wins (default 0 ; between equal priorities, the
    // one declared first). May change at any time : taken at the next picture.
    PlayRule priority(int priority) const;
    PlayRule speed(float speed) const; // of its clip, as `Animation::speed` (now too, when it plays)
    // Removes the rule ; if its clip plays because of it, the next picture stops it (or another rule takes over).
    void stop() const;
    // Its condition was true at the last picture and its clip plays because of it.
    bool playing() const;
    Entity model() const noexcept { return model_; }

  private:
    friend class Scene;
    PlayRule(Entity model, std::uint64_t id) noexcept : model_(model), id_(id) {}
    Scene *scene(const char *call) const; // null when refused, or when its scene is gone (a warning)
    Entity model_{};
    std::uint64_t id_ = 0;
};

// ── Groups of objects : `Group` ──────────────────────────────────────────────
// A set of the objects of one scene with settings in common (not the scene of the game : `oro::Scene`) :
//
//     Group decor = group("decor");
//     decor.setShadow(Shadow::Static).setShadowMaxDistance(80.0f);
//     decor.cube({...});                                      // made in the group, with its settings
//     decor.add(oldTree);                                     // an object made elsewhere, the settings apply to it too
//     decor.cube({...}).setShadow(Shadow::Dynamic);           // its own choice : the group does not change it
//
// The group defines a setting or does not (`std::optional` inside) : what it does not define, its objects keep. An object that
// set a value itself (`Entity::setXxx`, `Scene::setXxx(entity, ...)`) keeps it whatever the group does later ; `Entity::inherit`
// gives it back to the group. One level only : a group holds objects, not groups, and an object is in one group at most
// (adding it to another one moves it). When the object leaves its group (`remove`, `dissolve`) it keeps what it has now.
// A destroyed object leaves its group. A group goes with its scene ; a `Group` handle whose group is gone does nothing and logs.
// Same call rules as `Scene` (never from a thread that runs on its own).
class Group
{
  public:
    Group() noexcept = default;
    explicit operator bool() const; // the group exists
    std::string name() const;

    // ── Objects (the same as the `Scene` calls, made in the group) ──
    Entity cube(const Shape &shape = {}) const;
    Entity sphere(const Shape &shape = {}) const;
    Entity plane(const Shape &shape = {}) const;
    Entity model(const std::string &path, const ModelDesc &desc = {}) const;
    Entity model(orosmo::assets::Model data, const ModelDesc &desc = {}) const;
    Entity object(const std::string &name, const ModelDesc &desc = {}) const; // `Scene::object`, in the group
    // An object of this scene made elsewhere. False (and logged) for another scene's object or one that does not exist.
    bool add(Entity object) const;
    bool remove(Entity object) const; // it keeps what it has now
    bool contains(Entity object) const;
    std::vector<Entity> members() const;
    friend bool operator==(const Group &, const Group &) = default; // the same group (not two of the same name in different scenes)

    // ── Settings of every object that did not set its own ──
    Group setShadow(Shadow flags) const;                       // Cast, NoCast, Static, Dynamic, Ordinary, Dedicated, Hero, Normal, Minor
    Group setShadowMaxDistance(float metres) const;            // 0 : no limit
    Group setLod(std::vector<DetailLevel> levels) const;       // models ; each object loads its own levels
    Group setShadowLod(std::vector<DetailLevel> levels) const; // shapes and models
    Group setVisible(bool visible) const;
    // API-34 : `Entity::setActive` for every object of the group that did not set its own (the object wins, as for `setVisible`) ;
    // an object added later takes it. API-40 : the lights of the group too (a boss room and its lamps), unlike `setVisible`.
    Group setActive(bool active) const;
    bool active() const; // what the group defines : false after `setActive(false)`, true otherwise (also once `unset`)
    // API-41 : `Entity::setAnimationEndPose` for every model of the group that did not set its own.
    Group setAnimationEndPose(AnimationEndPose pose) const;
    // M10 L7c-7 : `Entity::setContributeGI` for every shape of the group that did not set its own ; a shape added later takes it.
    // M10 L7c-8 : and for every static model of the group (an animated one is passed, without a message).
    Group setContributeGI(bool contributes = true) const;
    // The group no longer defines this setting : the objects keep what they have now.
    Group unset(GroupSetting setting) const;
    // Shifts every object by `delta` (not the ones that hang on another object of the group : they follow it).
    Group move(Position delta) const;
    // Where the group stands : (0, 0, 0) when made by `group`, the place of `loadGroup` for a group read from a file. Changing it
    // moves every object by the difference (`move`). Turning or resizing a group after it is made is not available (G661).
    Group setPosition(Position where) const;
    Position position() const;

    // ── End ──
    void destroy() const;  // the objects and the group
    void dissolve() const; // the group only : the objects stay as they are

  private:
    friend class Scene;
    friend class Entity;
    Scene *scene(const char *call) const;
    const detail::SceneLink *link_ = nullptr;
    std::uint64_t serial_ = 0;
    std::uint32_t id_ = 0;
    std::uint32_t generation_ = 0;
};

// ── What a scene made : `Scene::objects()` (API-25) ─────────────────────────
enum class ObjectKind : std::uint8_t
{
    Cube,
    Sphere,
    Plane,
    Model, // `model(...)`
    File,  // `object(...)`, or an object of `loadGroup(...)`
    SunLight,
    PointLight,
    AmbientLight,
    SpotLight, // API-40 : `spotLight(...)`
    AreaLight, // REN-42 : `areaLight(...)`
    DiskLight, // REN-42 : `diskLight(...)`
};
// "cube", "sphere", "plane", "model", "file", "sun light", "point light", "ambient light", "spot light", "area light",
// "disk light".
std::string_view kindName(ObjectKind kind) noexcept;

// One object of a scene, as it is now (a copy : read it again to see it change).
struct ObjectInfo
{
    Entity entity{}; // the handle : `info.entity.setPosition(...)`
    ObjectKind kind = ObjectKind::Cube;
    std::string name{}; // `Entity::setName` ; empty : none
    Position position{0.0};
    bool visible = true; // `setVisible` ; a light is always true
    std::string group{}; // name of its group (`Scene::group`, `loadGroup`) ; empty : none, or a group without a name
    std::string file{};  // `model("hero.glb")` : the path given ; `object("props/tree")` : the name given ; else empty
    bool active = true;  // API-34 : `setActive` (API-40 : a light too)
};

// ── Input ────────────────────────────────────────────────────────────────────
enum class Key : std::uint8_t
{
    A,
    B,
    C,
    D,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    S,
    T,
    U,
    V,
    W,
    X,
    Y,
    Z,
    Num0,
    Num1,
    Num2,
    Num3,
    Num4,
    Num5,
    Num6,
    Num7,
    Num8,
    Num9,
    F1,
    F2,
    F3,
    F4,
    F5,
    F6,
    F7,
    F8,
    F9,
    F10,
    F11,
    F12,
    Left,
    Right,
    Up,
    Down,
    Space,
    Enter,
    Escape,
    Tab,
    Backspace,
    Shift,
    Control,
    Alt, // either side of the keyboard
    kCount,
};
enum class Mouse : std::uint8_t
{
    Left,
    Right,
    Middle,
    kCount,
};
// Gamepad buttons (Xbox names ; PlayStation : A = cross, B = circle).
enum class Pad : std::uint8_t
{
    A,
    B,
    X,
    Y,
    LB,
    RB,
    Back,
    Start,
    Guide,
    LeftStick,
    RightStick,
    Up,
    Right,
    Down,
    Left,
    kCount,
};

// ── Actions ──────────────────────────────────────────────────────────────────
// What the player wants to do, apart from the keys that say it. A scene (or monitor) declares its own in a static function,
// called by `addScene` / `addMonitor` :
//
//     static void actions(Actions &a)
//     {
//         a.add("jump", {Key::Space, Pad::A});
//         a.axis("move", Stick::LeftX);
//         a.axis("move", Key::Left, Key::Right);   // the same axis, from keys too
//     }
//
// then asks `pressed("jump")`, `held("jump")`, `released("jump")`, `value("move")`. Actions common to all scenes :
// `game.actions().add(...)` ; a scene's own action of the same name hides the common one.
enum class Stick : std::uint8_t
{
    LeftX,
    LeftY, // positive downwards
    RightX,
    RightY,
};

// A key, a mouse button or a gamepad button.
class Input
{
  public:
    // `Key::kCount` and the like are no input : such a value never does anything.
    constexpr Input(Key key) : index_(key < Key::kCount ? static_cast<std::size_t>(key) : kNone) {}
    constexpr Input(Mouse button) : index_(button < Mouse::kCount ? kKeys + static_cast<std::size_t>(button) : kNone) {}
    constexpr Input(Pad button) : index_(button < Pad::kCount ? kKeys + kMice + static_cast<std::size_t>(button) : kNone) {}

  private:
    friend class Actions;
    static constexpr std::size_t kKeys = static_cast<std::size_t>(Key::kCount);
    static constexpr std::size_t kMice = static_cast<std::size_t>(Mouse::kCount);
    static constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    std::size_t index_;
};

class Actions
{
  public:
    // Declares (or replaces the inputs of) a button action : any of the inputs does it.
    Actions &add(const std::string &name, std::initializer_list<Input> inputs);
    // An axis, -1 to 1. Both forms may be given to one name : the stronger one wins.
    Actions &axis(const std::string &name, Stick stick);
    Actions &axis(const std::string &name, Input negative, Input positive);

  private:
    friend class Game;
    friend class Scene;
    struct Action
    {
        std::vector<std::size_t> inputs;
        std::vector<std::size_t> negative;
        std::vector<std::size_t> positive;
        std::vector<Stick> sticks;
        float value = 0.0f;
        bool down = false;
        bool pressed = false;
        bool released = false;
        bool latched = false; // pressed, not yet seen by a fixed step
        bool latchedRelease = false;
        bool fresh = true; // declared, never sampled : what is already held was not just pressed
    };
    std::map<std::string, Action, std::less<>> actions_;
};

// ── Declared sounds ──────────────────────────────────────────────────────────
// Like the actions : a scene (or monitor) declares its sounds by name in a static function, called by `addScene` / `addMonitor` :
//
//     static void sounds(Sounds &s)
//     {
//         s.add("bounce", "sounds/bounce.ogg", {.volume = 0.6f, .cooldown = 0.05f, .radius = 1.0f, .maxVoices = 4});
//     }
//
// then plays them by the calls that play a file : `playSound("bounce")`, `playSoundAt("bounce", where)`,
// `playSoundOn("bounce", object)` (a declared name is looked for first ; else it is a file). Sounds common to all scenes :
// `game.sounds().add(...)` ; a scene's own sound of the same name hides the common one. The files are read when the scene
// starts (the common ones and the monitors' when the game starts) : a missing file stops the game then, not at the first play.
// What happens when a sound has all its voices : `WhenFull`.
enum class WhenFull : std::uint8_t
{
    StopOldest, // the oldest of its voices fades out in 10 ms, the new one is played
    Refuse,     // the new one is ignored (counted in `SoundStats::tooMany`)
};

// `playSound` options, plus the rules of a declared sound. Distances in metres, times in seconds of the game (steps of the
// physics : a paused or slowed game plays its sounds at its own pace).
struct SoundDesc
{
    std::string category{};                     // one made by `createSoundCategory` : it then decides the mix
    std::optional<Mix> mix{};                   // default : Effects
    float volume = 1.0f;                        // 1 : as recorded
    std::optional<bool> loop{};                 // default : once
    float fadeIn = 0.0f;                        // seconds
    float distance = 2.0f;                      // placed sounds : full volume up to there, half each time it doubles
    float range = 0.0f;                         // placed sounds : silent beyond (0 : no limit)
    std::optional<AfterDestroy> afterDestroy{}; // of `playOn`
    // Against repetition : played again less than `cooldown` after `maxPerCooldown` of its plays, less than `radius` from
    // each, it is ignored (counted in `SoundStats::tooSoon`). `radius` 0 : wherever. A sound that is not placed is near every
    // other. `maxPerCooldown` (1 by default, less : 1) : so many plays are heard together in the same place before the rest is
    // ignored (ten balls bouncing on the same spot : three are heard with 3).
    float cooldown = 0.0f;
    float radius = 0.0f;
    int maxVoices = 0;      // at most so many of it at once (0 : no limit)
    int maxPerCooldown = 1; // plays accepted within `cooldown` and `radius` of each other
    WhenFull whenFull = WhenFull::StopOldest;
};

// What became of the plays of a declared sound : to tune `cooldown`, `radius`, `maxVoices` and `maxPerCooldown`. Those of a scene start
// again from zero each time it is entered ; the common ones and a monitor's count for the whole game.
struct SoundStats
{
    std::uint64_t played = 0;
    std::uint64_t tooSoon = 0; // ignored : `cooldown`, `radius` and `maxPerCooldown`
    std::uint64_t tooMany = 0; // ignored : `maxVoices` with `WhenFull::Refuse`
    std::uint64_t cut = 0;     // voices stopped to make room (`WhenFull::StopOldest`)
    std::uint64_t ignored() const noexcept { return tooSoon + tooMany; }
};

class Sounds
{
  public:
    // Declares (or replaces) the sound `name`, played from `file` (relative paths : as `playSound`).
    Sounds &add(const std::string &name, const std::string &file, const SoundDesc &desc = {});

  private:
    friend class Game;
    friend class Scene;
    struct Recent // a play accepted lately
    {
        double time = 0.0;
        Position where{0.0};
        bool placed = false;
    };
    struct Entry
    {
        std::string file;
        SoundDesc desc;
        std::deque<Recent> recent;
        std::vector<std::uint64_t> voices; // ids in the mixer, oldest first
        SoundStats stats;
    };
    std::map<std::string, Entry, std::less<>> sounds_;
};

// ── Preparing a scene in advance (API-27) ────────────────────────────────────
// What a scene will use, read and made before it starts, so that changing scene does not freeze the game. Declared like the
// actions and the sounds, in a static function called by `addScene` :
//
//     static void preload(Preload &p)
//     {
//         p.model("models/tree.glb");       // as `model("models/tree.glb")` and the levels `mesh("models/tree.glb")`
//         p.object("props/rock", 2);        // as `object("props/rock")`, made twice
//         p.group("rocks");                 // as `loadGroup("rocks")`
//         p.texture("textures/ground.png"); // as `Shape::texture`
//         p.sound("sounds/music.ogg");      // as `playSound` / `playMusic` (the declared sounds are added without asking)
//     }
//
// then, from a menu, `prepareScene("level")` : the files are read and decoded on a thread of their own, the models, textures and
// meshes are made on the main thread a few at a time (`Game::setPrepareBudget`), the programs and pipelines of the shapes are
// made in advance (`Game::setWarmUp`) ; `sceneProgress("level")` tells how far it is. `changeScene("level")` then starts it at
// once ; asked while it is being prepared, the current scene goes on until it is ready. `copies` : how many times the scene makes
// it (each `model` / `object` call makes its own) : so many are made in advance, the next ones are made from what was read.
class Preload
{
  public:
    Preload &model(const std::string &path, int copies = 1);
    Preload &object(const std::string &name, int copies = 1);
    Preload &group(const std::string &name, int copies = 1);
    Preload &texture(const std::string &path);
    Preload &sound(const std::string &file);

    // What was listed, in order (a name listed twice : once, with the larger `copies`).
    enum class Kind : std::uint8_t
    {
        Model,
        Object,
        Group,
        Texture,
        Sound,
    };
    struct Item
    {
        Kind kind = Kind::Model;
        std::string name;
        int copies = 1;
    };
    const std::vector<Item> &items() const noexcept { return items_; }

  private:
    Preload &add(Kind kind, const std::string &name, int copies);
    std::vector<Item> items_;
};

enum class PrepareState : std::uint8_t
{
    None,      // not asked ; or taken by the start of its scene, or dropped
    Preparing, // files being read, or things being made
    Ready,     // all made : `changeScene` starts the scene at once
    Failed,    // a file missing or wrong (`SceneProgress::error`) : `changeScene` loads the scene as if nothing had been prepared
};

// How far the preparation of a scene is : `sceneProgress("level")`, for a bar in a menu.
struct SceneProgress
{
    PrepareState state = PrepareState::None;
    float fraction = 0.0f; // 0 to 1 ; only grows ; 1 when ready
    std::size_t done = 0;  // steps done : reading a file, making what it gives, the warm-up
    std::size_t total = 0;
    std::string current{}; // what is being read or made now (`props/rock`) ; empty when nothing is
    std::string error{};   // `Failed` : the message, with the file and the folder
    // API-36 : the `desyncStart` part learned by playing (`Game::learnPreload`), prepared after the rest and not waited for
    // (`ready` does not count it) : its items, and those made so far (`Game::setPrepareDesyncBudget` while it is not the
    // current scene).
    std::size_t desyncTotal = 0;
    std::size_t desyncDone = 0;
    bool ready() const noexcept { return state == PrepareState::Ready; }
};

// What the scenes loaded : to check that a prepared scene read nothing when it started. From the attach of the game.
struct LoadStats
{
    // Models, objects, groups, textures and sounds read from their files by the main thread (a scene, a monitor).
    std::uint64_t fromFiles = 0;
    // The same, taken from a preparation instead (files read, and models made, in advance).
    std::uint64_t fromPreparation = 0;
    std::uint64_t preparations = 0; // `prepareScene` started
    // API-32 (`Scene::desyncStart`) : what it asked that arrived later (counted in `fromPreparation` too) ; sounds asked outside
    // `desyncStart` and not played because `desyncStart` was still reading their file ; things made at once by `loadNow`.
    std::uint64_t arrivedLate = 0;
    std::uint64_t soundsSkipped = 0;
    std::uint64_t loadedNow = 0;
    // API-37 (`Scene::background`) : works started ; their `then` called ; cancelled (`Job::cancel`, scene left, reload of the
    // scenes) ; failed (an exception, a `Loaded` not `ok()` returned : `onError`, or the game stopped).
    std::uint64_t backgroundStarted = 0;
    std::uint64_t backgroundDone = 0;
    std::uint64_t backgroundCancelled = 0;
    std::uint64_t backgroundFailed = 0;
};

// ── Changing to a scene that is not ready (API-28) ───────────────────────────
// What is shown while the scene asked by `changeScene` is being prepared. Only for a scene that has something to prepare (a
// `static void preload`, or declared sounds not read yet) and is not ready : any other starts at once, as always.
//   - Stay : the current scene goes on ; the change happens at the picture where the new one is ready. A scene not being
//     prepared is not prepared : it starts at once and reads its files (as before API-28). `changeSceneWhenReady` prepares it.
//   - LoadingScene : the loading scene (`Game::setLoadingScene`, or `SceneChange::loadingScene`), an ordinary scene, is shown
//     until the new one is ready ; it reads `loadingTarget()` and `sceneProgress(loadingTarget())`. Its preparation is started.
//   - StartAnyway : the new scene is made at once, but its `start` waits : its `loading(progress, dt)` is called at each picture
//     instead of `update` (no `fixedUpdate`) ; `start` when it is ready. Its preparation is started.
// A preparation that fails (a missing file) ends the wait : the scene starts and reads its files as if nothing had been
// prepared (a missing file then stops the game, as it always did).
enum class WhileLoading : std::uint8_t
{
    Default,      // the game's choice (`Game::setWhileLoading`, `Game::setLoadingScene`) ; nothing set : Stay
    Stay,         // the current scene goes on
    LoadingScene, // the loading scene is shown
    StartAnyway,  // the new scene, with its `loading` until it is ready
};

// `changeScene("level", {.loadingScene = "loading"})`, `changeScene("level", {.whileLoading = WhileLoading::StartAnyway})`.
struct SceneChange
{
    WhileLoading whileLoading = WhileLoading::Default;
    std::string loadingScene{}; // instead of the game's ; given alone : `LoadingScene`
};

class Game;
class Monitor;
class Actions;
// API-29 (simple_reload.hpp) : scenes reloaded while the game runs.
class Keep;
class SceneList;
struct ProjectScenes;
struct ReloadStats;
enum class HotReload : std::uint8_t;
enum class ReloadScene : std::uint8_t;
namespace detail
{
class Keeper;
struct Reloading;
struct Plays; // API-39 (simple_animation_impl.hpp) : the plays of the models of a scene
struct Play;
struct Players;
enum class PlayKind : std::uint8_t;
} // namespace detail

// ── Threads ──────────────────────────────────────────────────────────────────
// Given to the code of a thread : when to stop, and how to wait without delaying the stop.
class StopSignal
{
  public:
    bool requested() const;
    // Waits `seconds`, less if a stop is asked. True while the thread should go on.
    bool wait(float seconds) const;

  private:
    friend class Workers;
    void request();
    mutable std::mutex mutex_;
    mutable std::condition_variable wake_;
    bool stop_ = false;
};

// Threads owned together : all asked to stop, then all waited for.
class Workers
{
  public:
    Workers() = default;
    Workers(const Workers &) = delete;
    Workers &operator=(const Workers &) = delete;
    ~Workers() { stopAll(); }
    void start(std::function<void(const StopSignal &)> code);
    void stopAll();

  private:
    struct Worker
    {
        StopSignal signal;
        std::thread thread;
        std::atomic<bool> over{false}; // its code returned : joined and dropped by the next `start` (API-38)
    };
    std::vector<std::unique_ptr<Worker>> workers_;
};

// ── Timers (API-38) ──────────────────────────────────────────────────────────
namespace detail
{
struct TimerState; // a timer of `after`, `repeat` or `every` : stop asked, a call running, over (simple.cpp)
// Held by what runs a timer (a wait of `after` / `repeat`, the thread of `every`) : the timer is over when it is dropped.
class TimerHold
{
  public:
    TimerHold() = default;
    explicit TimerHold(std::shared_ptr<TimerState> state) noexcept : state_(std::move(state)) {}
    TimerHold(TimerHold &&other) noexcept = default;
    TimerHold &operator=(TimerHold &&other) noexcept;
    TimerHold(const TimerHold &) = delete;
    TimerHold &operator=(const TimerHold &) = delete;
    ~TimerHold();
    TimerState *get() const noexcept { return state_.get(); }

  private:
    std::shared_ptr<TimerState> state_;
};
} // namespace detail

// What `after`, `repeat` and `every` return : stop the timer, ask whether it is over. Ignoring it is fine (`after(1, code);`) ;
// copies name the same timer ; an empty `Timer` (made by hand, or a refused call) is done.
//
//     Timer vagues = repeat(2.0f, [this] { vague(); });
//     ...
//     vagues.stop(); // no more waves ; the call running (if any) ends normally
//
// A value of the engine (no code of the game in it) : safe to keep after its scene is left or after a reload of the scenes, where
// its timer is dropped (A120 §6) : `done()` is then true and `stop()` does nothing (`reloaded()` sets the timer again).
class Timer
{
  public:
    Timer() = default;
    // No call starts after `stop()` returns. A call running meanwhile (`every` on its thread, or the code of the timer itself) is
    // not waited for : it ends normally, and `done()` turns true when it has. Any thread, any time : after the end, after the scene
    // is left, from the code of the timer itself (`repeat` then never runs again).
    void stop() const;
    // Nothing more will run : `after` ran (or was dropped), `stop()` and no call running, the scene left, a reload of the scenes.
    bool done() const noexcept;
    bool stopped() const noexcept;                              // `stop()` was asked before the timer was over
    explicit operator bool() const noexcept { return !done(); } // it may still run

  private:
    friend class Scene;
    explicit Timer(std::shared_ptr<detail::TimerState> state) noexcept : state_(std::move(state)) {}
    std::shared_ptr<detail::TimerState> state_;
};

// ── Messages between scenes, monitors, services and threads ──────────────────
// One value per type, copied in and out under a lock : safe from any thread.
class Board
{
  public:
    template <class T> void publish(T value)
    {
        std::shared_ptr<const void> stored = std::make_shared<const T>(std::move(value));
        {
            const std::lock_guard lock(mutex_);
            slot(detail::typeKey<T>()).swap(stored);
        }
        // `stored` holds the previous value : destroyed here, its destructor may use the board.
    }
    // The last value published, or `T{}` if none was.
    template <class T> T read() const
    {
        std::shared_ptr<const void> stored;
        {
            const std::lock_guard lock(mutex_);
            if (const auto found = values_.find(detail::typeKey<T>()); found != values_.end())
                stored = found->second;
        }
        return stored ? *static_cast<const T *>(stored.get()) : T{};
    }
    void setSceneName(std::string name);
    std::string sceneName() const;

    // State of the actions at the last picture, for the services.
    struct ActionSeen
    {
        bool down = false;
        std::uint64_t presses = 0;  // since the beginning of the game
        std::uint64_t releases = 0; // since the beginning of the game
    };
    using ActionsSeen = std::map<std::string, ActionSeen, std::less<>>;
    void setActions(const ActionsSeen &actions);
    ActionsSeen actions() const;

  private:
    std::shared_ptr<const void> &slot(detail::TypeKeyView key); // under the lock
    mutable std::mutex mutex_;
    std::map<detail::TypeKey, std::shared_ptr<const void>, detail::TypeKeyLess> values_; // API-29 : by name, see `typeKey`
    std::string sceneName_;
    ActionsSeen actions_;
};

// ── Service ──────────────────────────────────────────────────────────────────
// Runs on its own thread from `run` to the end of the game. It never touches scenes or the engine : `publish` / `read` only.
class Service
{
  public:
    Service() = default;
    Service(const Service &) = delete;
    Service &operator=(const Service &) = delete;
    virtual ~Service() = default;

    // All three run on the thread of the service.
    virtual void start() {}
    virtual void update() {} // again and again, `interval` seconds apart
    virtual void stop() {}

    // Pause between two `update` : 0.1 s by default.
    Service &setInterval(float seconds)
    {
        interval_ = seconds > 0.001f ? seconds : 0.001f;
        return *this;
    }

  protected:
    template <class T> void publish(T value) { board_->publish(std::move(value)); }
    template <class T> T read() const { return board_->read<T>(); }
    std::string sceneName() const { return board_->sceneName(); }
    // Actions of the game and of the current scene. `held` : down at the last picture. `pressed` / `released` : pressed (or
    // released) since the previous `update` of this service, however short. An unknown name is simply false (another scene may
    // declare it).
    bool held(std::string_view action) const;
    bool pressed(std::string_view action) const;
    bool released(std::string_view action) const;

  private:
    friend class Game;
    Board *board_ = nullptr;
    std::atomic<float> interval_{0.1f};
    Board::ActionsSeen seen_;     // taken before each `update`
    Board::ActionsSeen previous_; // and the one before
};

// ── Work in the background (API-37) ──────────────────────────────────────────
// `Scene::background(work).then(code)` : `work` runs on a thread of the game (a few, kept ready : `Game::setBackgroundThreads`),
// `code` later on the main thread with what `work` returned, where the engine may be used :
//
//     if (pressed("changer"))
//         background([](oro::Loader &load) { return load.model("voiture_rouge.glb"); }) // a thread : read and decode, no engine
//             .then([this](oro::Loaded voiture) {                                    // the main thread, a picture later at least
//                 oro::Entity nouvelle = object(voiture); // made here (short), the file is not read again
//                 nouvelle.setPosition(car.position());
//                 destroy(car);
//                 car = nouvelle;
//             });
//
// `work` takes a `Loader &` or nothing (`background([] { return genererNiveau(seed); })`) and returns any value (or nothing).
namespace detail
{
struct LoadedData;     // what a `Loader` read (simple_prepare.cpp)
struct BackgroundTask; // a work, its result and its callbacks (simple_prepare.cpp)
class Background;      // the threads of `background` and the works of the game (simple_prepare.cpp)
} // namespace detail

// What a `Loader` read and decoded, nothing of the engine yet. On the main thread, `object(loaded)`, `model(loaded)`,
// `loadGroup(loaded)` make it into objects ; `use(loaded)` makes a texture or a sound ready (and a model, an object, a group : the
// next `model` / `object` / `loadGroup` of its name finds it) : the file is not read again. A value : copies share what was read.
class Loaded
{
  public:
    Loaded() = default;
    bool ok() const noexcept; // read ; an empty `Loaded` : false
    explicit operator bool() const noexcept { return ok(); }
    const std::string &error() const noexcept; // why not, with the file and the folder ; empty when `ok()`
    const std::string &name() const noexcept;  // as asked : "voiture_rouge.glb", "props/tree", "decor"
    Preload::Kind kind() const noexcept;       // `Loader::model` : Model, `object` : Object...

  private:
    friend class Loader;
    friend class Scene;
    friend class Game;
    std::shared_ptr<detail::LoadedData> data_;
};

// Given to the work of `background`, on its thread : reads and decodes files the way `model`, `object`, `loadGroup`, a textured
// shape (`Shape::texture`) and `playMusic` find them (same paths, same folder of assets), and makes nothing (no engine on this
// thread). `copies` : as `Preload` (how many models are made in advance when it is used). A file missing or wrong : a `Loaded`
// that is not `ok()`, and a line in the log. From the work only.
class Loader
{
  public:
    Loader(const Loader &) = delete;
    Loader &operator=(const Loader &) = delete;
    Loaded model(const std::string &path, int copies = 1);
    Loaded object(const std::string &name, int copies = 1);
    Loaded group(const std::string &name, int copies = 1);
    Loaded texture(const std::string &path);
    Loaded sound(const std::string &file); // a file, not a declared name
    // The work was cancelled (`Job::cancel`, its scene left, a reload of the scenes) : stop early, nothing of it will be used ;
    // what is read from then on is not `ok()`.
    bool stopRequested() const noexcept;

  private:
    friend class detail::Background;
    explicit Loader(detail::BackgroundTask &task) noexcept : task_(&task) {}
    Loaded read(Preload::Kind kind, const std::string &name, int copies);
    detail::BackgroundTask *task_;
};

// A work of `background` : cancelled, done. Copies name the same work ; an empty `Job` (a refused call) is done.
class Job
{
  public:
    Job() = default;
    // `then` will not be called. Not started : it never starts ; running : `Loader::stopRequested` turns true, its result is
    // dropped. Main thread.
    void cancel() const;
    // Nothing more will happen : `then` (or the error) was handled, or the work was cancelled (its scene left included).
    bool done() const noexcept;
    bool cancelled() const noexcept;

  protected:
    void setThen(std::function<void(void *)> code) const;
    void setOnError(std::function<void(const std::string &)> code) const;
    std::shared_ptr<detail::BackgroundTask> task_;

  private:
    friend class Scene;
};

// What `background` returns : `then` (and `onError`), then kept as a `Job` if wanted. `then` and `onError` are set in the same
// picture as `background` (they are looked at from the next one).
template <class T> class Background : public Job
{
  public:
    // `code(T)` (`code()` when the work returns nothing) : on the main thread, at the start of a picture after the one of the call,
    // when the work is done ; never if the work is cancelled, its scene left or the scenes reloaded first. Several done at the same
    // picture : in the order of the calls of `background`, whatever thread finished first.
    template <class F> Background &then(F code)
    {
        if constexpr (std::is_void_v<T>)
            setThen([code = std::move(code)](void *) mutable { code(); });
        else
            setThen([code = std::move(code)](void *box) mutable { code(std::move(**static_cast<std::optional<T> *>(box))); });
        return *this;
    }
    // A failed work : an exception thrown by it, or a `Loaded` returned that is not `ok()`. With `onError`, `code(message)` on the
    // main thread instead of `then` ; without, the game stops with the message (as `model` of a missing file).
    Background &onError(std::function<void(const std::string &message)> code)
    {
        setOnError(std::move(code));
        return *this;
    }

  private:
    friend class Scene;
    explicit Background(Job job) : Job(std::move(job)) {}
};

namespace detail
{
// What `background(work)` runs : `work(loader)` or `work()`, its value in `std::optional` (`bool` when it returns nothing).
template <class W> consteval bool takesLoader() { return std::invocable<W &, Loader &>; }
template <class W> struct WorkResult
{
    using type = std::remove_cvref_t<std::invoke_result_t<W &, Loader &>>;
};
template <class W>
    requires(!std::invocable<W &, Loader &>)
struct WorkResult<W>
{
    using type = std::remove_cvref_t<std::invoke_result_t<W &>>;
};
template <class T> using WorkBox = std::optional<std::conditional_t<std::is_void_v<T>, bool, T>>;
} // namespace detail

// Picture rate, measured by the engine (zero without a window, except `low1` and the last two).
struct FrameStats
{
    double fps = 0.0;     // last picture
    double average = 0.0; // pictures per second
    double min = 0.0;
    double max = 0.0;
    double milliseconds = 0.0; // duration of the last picture
    double low1 = 0.0;         // pictures per second of the slowest 1 % : stutters
    // Of the previous picture : `update` of the scene and the monitors ; then the interface, the drawing and the wait for the
    // screen (with vsync, a fast game waits there). The physics : `PhysicsStats`.
    double updateMilliseconds = 0.0;
    double drawMilliseconds = 0.0;
    // API-26 : draw calls of the previous picture. `drawCalls` : the scene (a call per kind of shape however many there are, a
    // call per mesh of a model, a call per shape drawn alone) ; `instances` : the shapes drawn by those calls of a kind ;
    // `shadowDrawCalls` : the pictures of the shadows (0 when nothing had to be redrawn : a cached light and nothing moved).
    std::uint32_t drawCalls = 0;
    std::uint32_t instances = 0;
    std::uint32_t shadowDrawCalls = 0;
};

// The physics (`fixedUpdate`) : does it keep up ? Rates over the last second of the game.
struct PhysicsStats
{
    int rate = 0;                // steps per second asked (`setPhysicsRate`)
    double stepsPerSecond = 0.0; // steps played per second : below `rate`, steps were dropped
    double stepsPerFrame = 0.0;  // on average per picture
    int stepsLastFrame = 0;
    double stepMilliseconds = 0.0;    // average duration of a step : `fixedUpdate` of the scene and the monitors
    double stepMaxMilliseconds = 0.0; // the longest one
    double physicsMilliseconds = 0.0; // all the steps of the last picture, systems of the engine included
    // Steps owed and dropped since the game started : a picture plays at most `max(8, rate / 10)` steps, the rest is dropped
    // (the game then slows down instead of freezing).
    std::uint64_t droppedSteps = 0;
    double lagMilliseconds = 0.0; // time owed to the physics, not played yet (less than one step)
};

// ── Scene ────────────────────────────────────────────────────────────────────
class Scene
{
  public:
    Scene();
    Scene(const Scene &) = delete;
    Scene &operator=(const Scene &) = delete;
    virtual ~Scene();

    // Once, when the scene is entered : create objects, lights, the camera. Not in the constructor. What the scene needs from its
    // first picture : it is read here, and the picture waits for it.
    virtual void start() {}
    // API-32 : right after `start`, in the same picture : what may come a little later (decor, ambience, far objects). Nothing
    // waits : `model`, `object`, `loadGroup`, textured shapes, `playSound` and `playMusic` of a file not read yet start reading
    // it in the background (a thread reads, the main thread makes within `Game::setPrepareBudget`), listed by `preload` or not.
    // The objects are given at once, in their place, invisible until their mesh arrives ; a group is given empty and filled ;
    // what is asked of them meanwhile (`setVisible`, `play`, `setLod`...) is done on arrival ; a sound plays when its file is
    // read. They arrive in the order of the calls. `ready`, `need`, `loadNow`, `desyncReady` follow them. Not for monitors.
    virtual void desyncStart() {}
    // Every picture ; `dt` : seconds since the previous one. Camera, effects, interface.
    virtual void update([[maybe_unused]] float dt) {}
    // At the physics rate (60 per second by default), whatever the display does : movement, collisions, rules.
    virtual void fixedUpdate([[maybe_unused]] float dt) {}
    // Once, before the scene is destroyed (change of scene, end of the game) ; not if `start` was never called.
    virtual void stop() {}
    // API-28 : a scene started with `WhileLoading::StartAnyway` : at each picture while it is being prepared, instead of
    // `update` (it may show a view, a bar) ; `start` comes when it is ready.
    virtual void loading([[maybe_unused]] const SceneProgress &progress, [[maybe_unused]] float dt) {}
    // API-28 : a scene prepared by `prepareScene` is ready (called once, on the current scene and the monitors). Not called
    // when its preparation failed (`sceneProgress(scene).error`).
    virtual void onSceneReady([[maybe_unused]] std::string_view scene) {}

    // API-29 : on the new code, after a reload that kept the values of the scene (`OROSMO_KEEP`, simple_reload.hpp). The threads of
    // `every` / `startThread` were stopped by the reload, the waits of `after`, the `Sound::onEnd` (API-31) and the
    // `Animation::onEnd` (API-39) dropped : start them again here.
    virtual void reloaded() {}

    // API-29 : a scene is given room to spare, so that the next version of its code can be built in the same place (the views
    // that point to its fields go on). Used by `new` and `delete` of every scene ; nothing to call.
    static void *operator new(std::size_t size);
    static void *operator new(std::size_t size, std::align_val_t align);
    static void operator delete(void *object) noexcept;
    static void operator delete(void *object, std::align_val_t align) noexcept;

    // ── What the scene made (API-25) ──
    // Public, so that a monitor reads them : `currentScene()->objects()`. Only what this scene made (shapes, models, objects
    // of files, lights), in the order of creation, not what the engine keeps for itself. From the main thread.
    std::vector<ObjectInfo> objects() const;
    std::size_t objectCount() const;
    // The first object of that name (`Entity::setName`) ; an empty handle when there is none.
    Entity find(std::string_view name) const;

  protected:
    // ── Objects ──
    // A group of objects with settings in common ; the same name gives the same group (an empty name : a new one each time).
    Group group(std::string name);
    Entity cube(const Shape &shape = {});
    Entity sphere(const Shape &shape = {});
    Entity plane(const Shape &shape = {}); // horizontal (ground)
    // A glTF model (.gltf, .glb) with its textures and animations. Each call makes its own, animated on its own.
    Entity model(const std::string &path, const ModelDesc &desc = {});
    Entity model(orosmo::assets::Model data, const ModelDesc &desc = {}); // built or loaded by the program
    // An object described by a file of the assets folder, by its name (path in the folder, without extension) : `object("props/tree")`
    // reads `props/tree.object.json` in the debug and dev builds, `props/tree.asset` in the final build (`Game::setAssetFiles`).
    // Mesh or shape, texture, levels of detail and shadows come from the file, through `setLod`, `setShadowLod`, `setShadow`... :
    // what the file sets is the object's own choice (it wins over a group). `desc` places it ; its scale multiplies the file's.
    // A missing or wrong file : an empty handle, the message logged with the file and the folder, and the game stops.
    Entity object(const std::string &name, const ModelDesc &desc = {});
    // A group described by a file (`loadGroup("decor")` : `decor.group.json`, or `decor.asset`) : its objects are made and placed
    // in it (each relative to the group), the `defaults` of the file become the settings of the returned `Group`, and what an
    // object's own file sets wins over them. `where` places the group : it wins, field by field, over the place in the file.
    // Each call makes new objects and a new group, named as in the file (`group(name)` finds the first one). Errors : as `object`.
    Group loadGroup(const std::string &name, const Placement &where = {});
    // ── What `desyncStart` asked (API-32) ──
    // True when nothing of it is still on its way : an object with its mesh, a group with its objects, a sound (declared name or
    // file) read. What `desyncStart` did not ask : true.
    bool ready(Entity object) const;
    bool ready(const Group &group) const;
    bool ready(const std::string &sound) const;
    // True when everything `desyncStart` asked has arrived (a value to read, at any picture).
    bool desyncReady() const;
    // `ready`, and when not : it goes first in the queue (read and made before the others ; the debug delay still applies).
    bool need(Entity object);
    bool need(const Group &group);
    bool need(const std::string &sound);
    // Made now, on the main thread : this picture waits for it (a stutter). Works with `--desync-delay never` too. Debug builds :
    // a line « <name> loaded by force at picture N, X ms ».
    void loadNow(Entity object);
    void loadNow(const Group &group);
    void loadNow(const std::string &sound);
    // ── Later, from `update` too (API-37) ──
    // `code` runs now, on the main thread, and what it asks follows the rules of `desyncStart` : `model`, `object`, `loadGroup`,
    // textured shapes, `playSound` / `playMusic` of a file not read yet return at once and are read in the background ; the objects
    // are given invisible and filled on arrival, what is asked of them meanwhile is done then, a sound plays when read ; `ready`,
    // `need`, `loadNow`, `desyncReady` follow them ; leaving the scene stops it all ; `--desync-delay` applies. From `update`,
    // `fixedUpdate`, `start`, `desyncStart`, a callback of the main thread (`after`, `onMainThread`, `then`). Not learned by the
    // preload (only `start` and `desyncStart` are). A monitor, or a scene that has not started (`loading`) : `code` runs as usual
    // (it reads there), logged once. Refused on a thread that runs on its own.
    void inBackground(const std::function<void()> &code);
    // `work` on a thread of the game ; `.then(code)` on the main thread with its value (see `Background`, `Loader`). `work` must
    // not use the engine (it is refused there, as on any thread of the game) : only its own values, `Loader`, `publish` / `read`.
    // Cancelled when the scene is left (its running work is waited for before the scene goes : `Loader` calls stop at once, a long
    // computation of yours looks at `load.stopRequested()`), and when the scenes are reloaded (`reloaded()` asks again). A
    // monitor's goes on from one scene to the next. `--desync-delay` applies (`never` : `then` never comes). Main thread only ;
    // refused on a thread (an empty `Job`, done).
    template <class W> Background<typename detail::WorkResult<W>::type> background(W work);
    // Made from what a `Loader` read, without reading the file again : as `object(loaded.name(), desc)` and the others ;
    // `object` takes what `Loader::model` read too (then as `model`). A `Loaded` that is not `ok()` stops the game with its error
    // (as `object` of a missing file) ; one of another kind too (`loadGroup` for a group, `use` for a texture or a sound).
    Entity object(const Loaded &loaded, const ModelDesc &desc = {});
    Entity model(const Loaded &loaded, const ModelDesc &desc = {});
    Group loadGroup(const Loaded &loaded, const Placement &where = {});
    // Makes it ready in this scene (models made in advance, a texture, a sound) : the next call that names its file finds it
    // (`cube({.texture = loaded.name()})`, `playSound(loaded.name())`). Again in the same scene : nothing.
    void use(const Loaded &loaded);

    // ── Animation of a model (API-39 ; `Animation` above) ──
    // Plays the animation `clip` of a model from its start, ONCE (API-39 : before, it looped ; `.loop()` for a loop), in place of
    // everything the model played : a cut, or a cross-fade of `fadeSeconds` from what it showed (another clip, the same one,
    // its rest pose), as `stopAnimation`. At the end its last pose is held. The `Animation` given back sets this play by
    // chained calls : `play(oro, "salut", 0.2f).speed(1.5f).onEnd(...)`. False (`!play(...)`, and logged) if the model has no
    // clip of that name. A paused model plays again. Its levels of detail play the clip of the same name, in step with it
    // (fade, pause and end included). API-39 : the older `play(model, clip, loop, speed)` is gone (`play(e, c, true, s)` is
    // `play(e, c).loop().speed(s)`).
    // Lot 2 : everything else it plays is stopped too (faded out over the same time), but the clips of `.keep(...)` ; with
    // `.layer(n)`, only layer `n` is replaced. API-41 : on layer 1 ; the default animation (layer 0) is paused, not stopped, and
    // goes on at the end (see `setDefaultAnimation`) ; without one, the end shows what `setAnimationEndPose` says (default : the
    // last pose is held).
    Animation play(Entity model, const std::string &clip, float fadeSeconds = 0.0f);
    // Lot 2 : plays `clip` on the bones it animates only (`.bones({...})` : fewer), over what the model plays : the rest of the
    // body goes on. On the smallest free layer from 2 (API-41 ; `.layer(n)` : that one). Faded in over `fadeSeconds` ; played
    // once, at its end it fades out over the same time and its layer is free again (`onEnd` : `Finished`). A `play` that ends
    // later leaves it playing, over the default animation.
    Animation playOn(Entity model, const std::string &clip, float fadeSeconds = 0.0f);
    // Lot 2 : adds `clip` over what the model plays (what it moves from its first picture), times `weight` (0 : nothing, 1 :
    // as made ; >= 0, finite, else refused). Its layer, its end and `.bones` : as `playOn`.
    Animation playOver(Entity model, const std::string &clip, float weight, float fadeSeconds = 0.0f);
    // Stops `clip` by its name, on whatever layer it plays : at once or by a fade of `fadeSeconds` (`onEnd` : `Stopped`) ; the
    // whole body goes to the rest pose of the model (the pose of its file), a layer to nothing. API-41 : the whole body goes
    // back to the default animation instead, if there is one (where it was, over `fadeSeconds`) ; the default animation itself,
    // named here, is stopped and removed. A clip it does not play : nothing is done (said in the debug build of the game), false.
    bool stopAnimation(Entity model, const std::string &clip, float fadeSeconds = 0.0f);
    // Stops whatever the model plays, every layer : the same rest pose, at once or faded. False : nothing played. API-41 : but
    // the default animation, which goes on (where it was) ; a model that plays only its default animation : false.
    bool stopAnimations(Entity model, float fadeSeconds = 0.0f);
    // API-41 : the animation the model plays when nothing else does, layer 0, always in a loop (faded in over `fadeSeconds`).
    // A `play` (layer 1) pauses it ; when that play ends or is stopped, it goes on where it was, faded over the fade of the
    // `play` (or of the stop). `playOn` / `playOver` play over it. The same clip again : nothing changes. `""` removes it (the
    // model fades to its rest pose if it showed it). False (logged) : not a model of this scene, no clip of that name. A model
    // that waits for its file (API-32) takes it on arrival. Also `"defaultAnimation"` in its `*.object.json`.
    bool setDefaultAnimation(Entity model, const std::string &clip, float fadeSeconds = 0.0f);
    std::string defaultAnimation(Entity model) const; // empty : none
    // API-41 : while `condition` is true, plays `clip` in a loop on the whole body (layer 1), faded over `fadeSeconds` ; see
    // `PlayRule`. False (logged) : not a model of this scene, no clip of that name, no condition, a fade that is not finite.
    PlayRule playWhile(Entity model, const std::string &clip, std::function<bool()> condition, float fadeSeconds = 0.0f);
    // API-41 : what the end of a clip played once shows without a default animation (`Entity::setAnimationEndPose`).
    void setAnimationEndPose(Entity model, AnimationEndPose pose);
    AnimationEndPose animationEndPoseOf(Entity model) const;
    // The clip the model shows on its whole body : the one of `play` (layer 1 ; also one played once and ended : its last pose
    // is held), else the default animation (layer 0) ; empty : none (rest, or fading to it). A model that waits for its file
    // (API-32) : the clip asked.
    std::string animation(Entity model) const;
    // Lot 2 : the clip that layer `layer` plays (API-41 : 0 the default animation, even paused ; 1 the clip of `play`) ; empty :
    // none (or fading out). Waiting for its file : the clip asked with `.layer(layer)`.
    std::string animation(Entity model, int layer) const;
    float animationTime(Entity model) const; // seconds into that clip (0 : none)
    // The clip stands still where it is (a fade too) ; `resumeAnimation` goes on from there, `play` starts anew.
    void pauseAnimation(Entity model);
    void resumeAnimation(Entity model);
    bool animationPaused(Entity model) const;
    std::vector<std::string> animations(Entity model); // names of its clips
    // A model (`model()`) drawn with simpler meshes far from the camera ; distances grow from one level to the next, `{}`
    // removes them. Each object loads its own levels. False (and logged) when refused.
    // ANIM-07, animated model : a level plays the same clip at the same time, `play`, the default animation and `playWhile`
    // included. Either it has clips of the same names (its own animations : stretched to the length of the model's, so they end
    // together), or it takes the model's clips on a skeleton of the same bone names (it may have fewer bones, hanging from the
    // same parents). A level that can do neither is refused, the log names the clips and bones at fault ; the levels of before
    // stay. False then, when the model is there ; a model that waits for its file (`desyncStart`) : true, checked on arrival, the
    // refusal only logged. Same rule for the levels of `setShadowLod` of an animated model.
    bool setLod(Entity model, std::vector<DetailLevel> levels);
    // With what hangs on it (`app().world().setParent`), and what the engine keeps for each of them.
    void destroy(Entity entity);
    bool exists(Entity entity) const;
    // Read and write : `position(player).x += 1`. Do not keep the reference : creating or destroying objects moves it.
    Position &position(Entity entity);
    // Read only : a copy, nothing is marked as moved. Several threads may read while none writes.
    Position positionOf(Entity entity) const;
    // Moves and places the object at once (if an object it is attached to has not been recomputed yet, with it, later). `position()` and
    // `setPosition` may be used by several threads for DIFFERENT objects, in a loop the picture waits for (`parallelFor` in `update` /
    // `fixedUpdate`), with nothing created or destroyed meanwhile. Never from a thread that runs on its own (`every`, `startThread`,
    // `Service`) : the picture reads while it would write.
    void setPosition(Entity entity, Position where);
    // Size factor (1 : as created), like `position` : `scale(e).y = 2`, `scaleOf(e)` to read, `setScale(e, 2.0f)`.
    Position &scale(Entity entity);
    Vec3 scaleOf(Entity entity) const;
    void setScale(Entity entity, Vec3 scale);
    void setScale(Entity entity, float uniform) { setScale(entity, Vec3{uniform}); }
    // Absolute rotation, in degrees around X, then Y, then Z.
    void setRotation(Entity entity, Vec3 degrees);
    // The rotation in degrees. Several triplets describe one rotation : the one read may differ from the one set.
    Vec3 rotationOf(Entity entity) const;
    void rotate(Entity entity, Vec3 degrees); // turns further, around the axes of the world
    // A hidden shape or model is not drawn and casts no shadow ; it keeps its place.
    void setVisible(Entity entity, bool visible);
    bool visibleOf(Entity entity) const; // as asked, even while inactive
    // API-34 : kept in the scene without any effect (`Entity::setActive`), and back.
    void setActive(Entity entity, bool active);
    bool activeOf(Entity entity) const;
    // A shape drawn with the others of its kind in one draw call (the default), or alone (API-26, `Entity::setInstanced`).
    void setInstanced(Entity shape, bool instanced);
    bool instancedOf(Entity shape) const;
    // API-40 : light the object gives off (`Entity::setGlow`, `Entity::removeGlow`).
    void setGlow(Entity object, Color color, float strength = 1.0f);
    void removeGlow(Entity object);
    // M10 L5 : see `Entity::setEmissiveLighting`.
    void setEmissiveLighting(Entity object, bool lights = true);
    bool emissiveLightingOf(Entity object) const;
    // M10 L3 : see `Entity::setRoughness`.
    void setRoughness(Entity shape, float roughness);
    void setMetallic(Entity shape, float metallic);
    // M10 bis L20 : see `Entity::setTransmission`, `setVolume`, `setTransmissionTexture`.
    void setTransmission(Entity object, float factor, float ior = 1.5f);
    void setVolume(Entity object, float thickness, Color attenuationColor = {1.0f, 1.0f, 1.0f}, float attenuationDistance = 0.0f);
    void setTransmissionTexture(Entity object, const std::string &path);

    // ── Compute shaders (API-42, orosmo/app/simple_compute.hpp) ──
    // A compute program from the game's assets (`assets/shaders/erosion.comp` : `compute("shaders/erosion.comp")`), GLSL 450 as the
    // engine's shaders, `#include` relative to the file then from the assets folder. `defines` : `#define name value` before it.
    // Debug and dev builds : compiled again when the file (or an included one) changes ; the final build reads it beside the
    // program (`orosmo build-assets` copies `assets/shaders`) and keeps the compiled code in the cache of shaders. Not compiled :
    // logged with `file:line`, an empty `Compute`, the game goes on. Main thread.
    Compute compute(const std::string &path, const std::vector<std::pair<std::string, std::string>> &defines = {});
    // A buffer of `count` elements of type T (std430 layout : a `vec3` takes 16 bytes), filled with zeros.
    template <class T> GpuBuffer gpuBuffer(std::size_t count)
    {
        static_assert(std::is_trivially_copyable_v<T>, "gpuBuffer: T must be trivially copyable");
        return makeGpuBuffer(sizeof(T), count);
    }
    // A 2D image (see `GpuFormat`), filled with zeros ; at most the texture size of the device.
    GpuImage gpuImage(std::uint32_t width, std::uint32_t height, GpuFormat format = GpuFormat::RGBA8);
    // A plane made of `resolution` x `resolution` vertices lifted by `heights` (see `HeightPlane`) ; an object of the scene that
    // moves, turns, scales and is destroyed as the others (`setVisible` does not hide it yet).
    Entity heightPlane(const GpuImage &heights, const HeightPlane &plane = {});
    // An effect on the picture of the scene (see `Effect`), after those added before ; `effect.remove()` takes it away.
    Effect addEffect(const std::string &path, const std::vector<std::pair<std::string, std::string>> &defines = {});
    // The device runs compute programs on storage buffers (read in its capabilities ; OpenGL 4.3 and Vulkan do). Without, every
    // call above is refused once, with the reason, and gives an empty handle.
    bool computeAvailable() const;

    // ── Lights and camera ──
    // `direction` : where the light goes (from the sun to the ground).
    Entity sunLight(Vec3 direction, Color color = Color::white, float intensity = 0.85f);
    // REN-09 : with `game.enableShadows()` a point light casts a shadow in every direction when asked :
    // `pointLight(...).setShadow(Shadow::Cast)` (not by default : six pictures each, up to 4 lights, the nearest first). Then
    // `Cached`, `setShadowResolution` (each of the six), `setShadowPriority` work as for the sun.
    Entity pointLight(Vec3 position, Color color = Color::white, float intensity = 1.0f, float range = 10.0f);
    Entity ambientLight(float intensity, Color color = Color::white);
    // API-40 : a light from `position` along `direction` (where it goes), within a cone : `angleDegrees` from its axis to its edge
    // (half the opening, more than 0 and less than 180), the edge faded (`setSpotSoftness`, 0.2 by default), up to `range` metres.
    // With `game.enableShadows()` it casts a shadow, as the sun : `setShadow(Shadow::NoCast)`, `setShadowResolution`,
    // `setShadowPriority`, `Cached` work the same (beyond 85 degrees : drawn as a point light's, REN-09). Turning the
    // object (`setRotation`, `rotate`) turns the beam.
    Entity spotLight(Vec3 position, Vec3 direction, float angleDegrees = 30.0f, Color color = Color::white, float intensity = 1.0f,
                     float range = 10.0f);
    void setSpotAngle(Entity spot, float degrees);     // `Entity::setSpotAngle`
    void setSpotSoftness(Entity spot, float softness); // `Entity::setSpotSoftness`
    // REN-42 : light from a surface, a rectangle `width` × `height` metres centred on `position`, lighting where `direction` goes
    // (one side ; `setTwoSided(true)` : both), up to `range` metres from it. Its width is horizontal (along x when it faces straight
    // up or down) ; turning the object turns it. `intensity` : a white matte wall in front of such a light filling its whole sky is
    // lit as by a `sunLight` of the same intensity ; a smaller or farther one lights less, as much as it covers of the sky (its form
    // factor). Shiny surfaces show its shape. With `game.enableShadows()` it casts the shadow of a spot light at its centre, 75
    // degrees from its axis (sharper than a real one, none beyond the cone nor behind it) : `setShadow(Shadow::NoCast)` and the
    // other light settings work the same.
    Entity areaLight(Vec3 position, Vec3 direction, float width, float height, Color color = Color::white, float intensity = 1.0f,
                     float range = 10.0f);
    // The same with a disk of `radius` metres.
    Entity diskLight(Vec3 position, Vec3 direction, float radius, Color color = Color::white, float intensity = 1.0f, float range = 10.0f);
    void setLightSize(Entity light, float width, float height); // `Entity::setLightSize`
    void setTwoSided(Entity light, bool twoSided);              // `Entity::setTwoSided`
    void setLightMode(Entity light, LightMode mode);            // `Entity::setLightMode` (M10 L7)
    // M10 L7c-7 : `Entity::setContributeGI`, `setReceiveGI`, `setLightmapScale`, `setLightmapResolution`, `contributeGI`.
    void setContributeGI(Entity object, bool contributes);
    void setReceiveGI(Entity object, ReceiveGI receive);
    void setLightmapScale(Entity object, float scale);
    void setLightmapResolution(Entity object, std::uint32_t texels);
    bool contributeGIOf(Entity object) const;
    void setBakedPath(Entity light, std::vector<Position> points, int keyframes = 5); // `Entity::setBakedPath` (M10 L7d)
    void setPathPosition(Entity light, float t);                                      // `Entity::setPathPosition` (M10 L7d)
    void placeCamera(Vec3 position, Vec3 lookingAt);
    // M10 L6 : where light bounces, with `game.enableGlobalIllumination()` (Blender's Irradiance Volume, Unity's Light Probe Group
    // and Adaptive Probe Volumes, Godot's VoxelGI / LightmapGI, Unreal's Volumetric Lightmap). The box from `from` to `to` is filled
    // with light probes `spacing` metres apart (the same grid on every machine) ; inside it, what the lights, the glowing objects
    // and the sky give to the walls around is given back to the objects near them : a white floor beside a red wall turns pink,
    // the light of a lamp reaches the corners it does not see. Thick walls (as thick as a fifth of the spacing at least) keep the
    // light on their side. Outside the box, the ambient light, as before. M10 bis L12 : up to 8 per scene, each call with another box
    // adds one (the same box again changes its spacing) ; spacing 0 removes them all. Where they overlap, the finest spacing wins
    // (the first given for the same spacing), blended over half a cell at its edges. Up to 32768 probes in all.
    void irradianceVolume(Vec3 from, Vec3 to, float spacing = 1.0f);
    // M10 bis L12 : probes that follow the camera (Godot's SDFGI cascades, DDGI's scrolling volumes) : boxes of probes centred on
    // the camera, finer near it (2 to 4 of them, from the quality of `enableGlobalIllumination`), that move with it a cell at a
    // time and capture only the probes that come in. Light bounces around the camera even outside the `irradianceVolume` boxes ;
    // inside a finer volume, the volume wins. Off by default ; with `game.enableGlobalIllumination()` (compute shaders). Not
    // baked : once the scene's `bakedLighting` is loaded, they are off.
    void probeCascades(bool on = true);
    // M10 L6 : a reflection probe (Unity's Reflection Probe, Blender's Reflection Cubemap, Godot's ReflectionProbe) : at
    // `position`, it sees the whole scene around it, and the shiny objects (`Shape::roughness`) inside the box of `size` metres
    // centred on it reflect that instead of nothing (or the sky) : what is not on the screen too. Up to 8 per scene ; refreshed
    // one per picture, with `game.enableGlobalIllumination()`.
    void reflectionProbe(Vec3 position, Vec3 size);
    // M10 L7 : the baked lighting of this scene, in `file` (relative : in `game.assetDirectory()`, the assets of the project ; Unity's
    // Lighting Data Asset). With `game.enableBakedLighting()`, it is read when the scene starts : the light of its
    // `irradianceVolume` and `reflectionProbe` comes from it, without any capture (no compute shaders needed ; the shapes are
    // drawn one by one, G975) ; the `LightMode::Baked` lights no longer light nor cast shadows each picture. The file is made by
    // the program itself, run with `--bake-lighting` (Unity's Generate Lighting, Unreal's Build Lighting) : the first scene is
    // baked, the file written, then the program stops ; `--bake-scene NAME` bakes NAME ; `orosmo bake` (in the project) bakes
    // every scene that declares a file, one run each (M10 L7b). Missing file : a warning, and the lights and the probes behave as
    // without it (with `enableGlobalIllumination`, the light bounces in real time). Empty : none.
    void bakedLighting(std::string file);
    // M10 L7c-7 : texels per metre of the lightmaps of this scene (Unity's Lightmap Resolution), instead of the quality's (10 for
    // Medium) ; `Entity::setLightmapScale` multiplies it per object. More than 0 and at most 1000 (else refused, logged) ; 0 : the
    // quality's again.
    void lightmapResolution(float texelsPerMetre);

    // ── Keyboard, mouse, gamepad ──
    // Down : held. Pressed / released : true once, on the change ; in `fixedUpdate`, each is seen by exactly one step.
    bool keyDown(Key key) const;
    bool keyPressed(Key key) const;
    bool keyReleased(Key key) const;
    bool mouseDown(Mouse button) const;
    bool mousePressed(Mouse button) const;
    Vec2 mousePosition() const; // pixels
    bool padDown(Pad button) const;
    bool padPressed(Pad button) const;
    // Stick position, -1 to 1 ; y is positive downwards ; zero inside the dead zone. No gamepad : zero.
    Vec2 leftStick() const;
    Vec2 rightStick() const;

    // ── Threads of the scene ──
    // They are stopped and waited for before `stop()`. A thread works on the members of the scene it alone writes, on
    // `std::atomic`, through `publish`, or asks the main thread with `onMainThread` : never on objects or the flow of the game.
    // Such a call is refused ; debug and dev builds then stop the game with its name, the final build logs it once.
    // `code` runs once on its own thread ; it looks at `signal.requested()` or `signal.wait(seconds)` to end.
    void startThread(std::function<void(const StopSignal &signal)> code);
    // `code` runs again and again on its own thread, `seconds` apart (seconds of the clock, not of the game). API-38 : until
    // `Timer::stop()` (no call starts after it ; the one running is not waited for) or the end of the scene's threads. The second
    // form gives the code its own `Timer` (`every(1, [](const Timer &self) { if (fini) self.stop(); })`) : the member that keeps
    // the `Timer` is written on the main thread after `every` returns, so the code of the thread must not read it.
    Timer every(float seconds, std::function<void()> code);
    Timer every(float seconds, std::function<void(const Timer &self)> code);

    // ── Waiting in the game (API-31) ──
    // `code` runs once, `seconds` of game time from now, on the main thread : it may use the engine (`playMusic`, objects,
    // `changeScene`...), unlike `every`. Game time is the time of the physics steps (`fixedUpdate`) : it runs at the end of the
    // first step that reaches it, after `fixedUpdate` of the scene and the monitors (from `update` or `start`, `after(0, ...)`
    // waits for the next step ; from `fixedUpdate`, it runs at the end of this one). Precise to a step (1/60 s by default),
    // the same at each run whatever the picture rate. Several due at the same step : in the order of their time, then of the
    // calls. Dropped, never run, when the scene is left (a monitor's go on) and when a reload of the scenes keeps its values
    // (as `every` : start them again in `reloaded()`). Seconds below 0 (or not a number) : 0. Main thread only (from a thread :
    // refused, an empty `Timer`). API-38 : `Timer::stop()` before its time : it never runs.
    Timer after(float seconds, std::function<void()> code);
    // API-35 : `code` runs every `seconds` of game time, the first time `seconds` from now : `after` again and again, with its
    // rules (main thread, the end of the step that reaches it, after `fixedUpdate` of the scene and the monitors ; with the waits
    // of `after`, by their time, then in the order of the calls, a repeat keeping the place of its call). On a fixed grid
    // (now + k x seconds) : no drift, `repeat(0.5f, ...)` runs at steps 30, 60, 90... at 60 steps per second. At most once per
    // step : a time shorter than a step (0 included) runs once at each step, the times missed are skipped, never caught up.
    // Same life as `after` : dropped when the scene is left (a monitor's go on) and when a reload of the scenes keeps its values
    // (`reloaded()` starts them again). API-38 : `Timer::stop()` ends it, from anywhere (its own code included : the call running
    // ends, none comes after ; the second form gives the code its own `Timer`). Seconds below 0 (or not a number) : 0. Main thread
    // only.
    Timer repeat(float seconds, std::function<void()> code);
    Timer repeat(float seconds, std::function<void(const Timer &self)> code);

    // ── Parallel loops the picture waits for (call them from `update` or `fixedUpdate`) ──
    // `fn(i)` for i in [0, count) on the threads of the game and this one ; returns when all is done. `fn` may use `position`,
    // `setPosition` and `positionOf` for DIFFERENT objects, none of them an ancestor of another of the loop ; nothing is created or
    // destroyed meanwhile ; what it shares between elements is yours to protect (`std::atomic`). Small batches taken one after the other :
    // right when elements cost differently. `grain` : elements per batch (0 : chosen, and fewer than 8 elements are done on the spot).
    void parallelFor(std::size_t count, const std::function<void(std::size_t)> &fn, std::size_t grain = 0);
    // Equal shares handed out at once : right for many cheap elements of equal cost. `parts` : 0 for one per thread.
    void parallelForEven(std::size_t count, const std::function<void(std::size_t)> &fn, std::size_t parts = 0);
    // Safe from any thread : `code` runs on the main thread at the start of the next picture, where the engine may be used.
    // Dropped if this scene is gone by then.
    void onMainThread(std::function<void()> code);

    // ── Messages (safe from any thread) ──
    template <class T> void publish(T value);
    template <class T> T read() const;

    FrameStats frameStats() const;
    PhysicsStats physicsStats() const;
    const std::string &sceneName() const; // name of the current scene

    // ── Shadows (with `game.enableShadows()` ; without, these do nothing) ──
    // The chained form on the object (`Entity::setShadow`, ...) does the same ; both stay.
    void setCastShadows(Entity shape, bool casts); // cubes and spheres cast by default, planes do not
    // A shape that does not move : lights with cached shadows draw its shadow once and keep it.
    void setStatic(Entity shape, bool fixed = true);
    void setShadowCached(Entity light, bool cached = true); // only what moves is redrawn each picture
    // At most that many pixels a side (a power of two, 64 at least) ; 0 : the one of the quality.
    void setShadowResolution(Entity light, std::uint32_t pixels);
    // `setShadowResolution(sun, {.fixed = 4096, .moving = 1024})`. Reduced when the shadows would not all fit.
    void setShadowResolution(Entity light, ShadowResolution pixels);
    void setShadowPriority(Entity light, int priority); // higher : served first when there is no room for all
    // M10 L4 : with `game.setSoftShadows(true)`, the size of the light, which widens the soft edge of its shadows (the names of
    // Unreal) : the radius in metres of a point, spot, rect or disk light (0.1 by default ; a rect or disk light : its own size) ;
    // the apparent diameter in degrees of the sun (0.5357 by default, the real sun's). 0 : a sharp edge ; negative : back to the
    // default ; not finite : refused (logged).
    void setSourceRadius(Entity light, float metres);
    void setSourceAngle(Entity sun, float degrees);
    // Beyond this distance from the camera the shape or model casts no shadow (0 : no limit). With an object, its own limit,
    // which wins over the one of the scene.
    void setShadowMaxDistance(Entity object, float metres);
    void setShadowMaxDistance(float metres); // every object of this scene without its own
    // Flags (`Shadow`) : what is named changes for this object or light, the rest stays. `Shadow::Dedicated` : the shadow of the sun
    // has its own picture. No limit of number (a warning beyond 8) ; when there is no room left, the object keeps the ordinary one.
    // A flag that does not suit the object, or two opposite ones : refused (and logged), nothing changes.
    void setShadow(Entity object, Shadow flags);
    // Hero : dedicated, no distance of its own. Normal : ordinary, no distance of its own. Minor : ordinary, none beyond 15 m.
    // `setShadow` and `setShadowMaxDistance` called afterwards win.
    void setShadowImportance(Entity object, ShadowImportance importance);
    // The shadow of a shape or model is cast by a simpler mesh far from the camera (closer than the first distance : by what
    // is drawn). Same rules as `setLod`, independent of it.
    bool setShadowLod(Entity object, std::vector<DetailLevel> levels);

    // ── Sound (simple_audio.hpp) ──
    // `sound` : the name of a sound declared by `static void sounds(Sounds &)` or `game.sounds()` (the scene's or the
    // monitor's, else the common one), looked for first : played with its rules (an empty `Sound` when they ignore it) ;
    // else a file : WAV, MP3, FLAC, OGG, relative paths from the program, then its resources. Neither a declared name nor an
    // existing file : logged once, nothing is played, the game goes on. A file that exists but cannot be played stops the
    // game with its name. `options` given with a declared name : its fields that are not the defaults replace the
    // declaration's (`{.volume = 0.3f}` : quieter, the rest and the rules as declared). A change of scene stops everything.
    // `Sound` may be kept or ignored.
    Sound playSound(const std::string &sound); // not placed : heard the same everywhere
    Sound playSound(const std::string &sound, const SoundOptions &options);
    Sound playSoundAt(const std::string &sound, Position where);
    Sound playSoundAt(const std::string &sound, Position where, const SoundOptions &options);
    // From the object, which it follows. What happens when the object is destroyed : `setSoundsAfterDestroy`.
    Sound playSoundOn(const std::string &sound, Entity object);
    Sound playSoundOn(const std::string &sound, Entity object, const SoundOptions &options);
    Sound playMusic(const std::string &file, const SoundOptions &options = {}); // a file ; not placed, loops, mix `Music`
    SoundStats soundStats(std::string_view sound) const;                        // of a declared sound ; zero for an unknown name

    // Volumes (0 to 4, 1 : as recorded), of the whole game : they stay from one scene to the next.
    void createSoundCategory(std::string_view name, Mix parent = Mix::Effects); // again : the volume stays
    void setVolume(Mix mix, float volume);
    void setVolume(std::string_view category, float volume);
    float volumeOf(Mix mix) const;
    float volumeOf(std::string_view category) const; // 0 : no such category

    // The sounds being played (paused ones included) : all, of a category, of a mix, or of an object.
    std::vector<Sound> playingSounds() const;
    std::vector<Sound> playingSounds(std::string_view category) const;
    std::vector<Sound> playingSounds(Mix mix) const; // `Master` : all
    std::vector<Sound> playingSoundsOf(Entity object) const;
    void stopSounds();
    void stopSounds(std::string_view category);
    void stopSounds(Mix mix);
    void stopSoundsOf(Entity object);
    void pauseSounds(); // those being played now : one started afterwards is heard
    void pauseSounds(std::string_view category);
    void pauseSounds(Mix mix);
    void pauseSoundsOf(Entity object);
    void resumeSounds();
    void resumeSounds(std::string_view category);
    void resumeSounds(Mix mix);
    void resumeSoundsOf(Entity object);
    void setSoundsVolumeOf(Entity object, float volume); // of its sounds, present and to come
    void setSoundsAfterDestroy(Entity object, AfterDestroy after);

    // Who listens : the camera, until `setListener` says otherwise (until the end of the scene).
    void setListener(Position position, Vec3 direction);
    void listenWithCamera();

    // Obstacles : a shape or model declared here muffles the sounds whose way to the listener it crosses (no echo). The other
    // objects do not count. A hidden object still counts.
    void setAcoustic(Entity object, Acoustic acoustic);
    void removeAcoustic(Entity object);
    void setAcousticShape(Entity object, AcousticShape shape); // default : `Box`, of the size of the object
    // Instead, the triangles of a mesh, in the space of the object : `setAcousticShape(statue, mesh("statue_simple.glb"))`.
    void setAcousticShape(Entity object, MeshSource mesh);

    // ── Smoothing ──
    // Between two physics steps the picture shows each object between its previous and its new place (on by default,
    // `game.setSmoothing`) : `update` and the display see that in-between place, `fixedUpdate` always sees the exact one.
    // `teleport` moves without gliding there.
    void teleport(Entity entity, Position where);

    // ── Physics rate ──
    // Steps of `fixedUpdate` per second (1 to 1000) for THIS scene ; the next scene starts again at the rate of the game.
    // Called outside `start`, it takes effect at the next picture. A game that changes rate cannot be replayed.
    void setPhysicsRate(int stepsPerSecond);

    // ── Actions (declared by `static void actions(Actions &)`, or by `game.actions()`) ──
    // `pressed` : true once, when the action begins (key pressed) ; `held` : while it lasts (key down) ; `released` : true once,
    // when it ends (key released). In `fixedUpdate`, a press or a release is seen by exactly one step. An unknown name stops the
    // game in debug and dev builds ; a final build logs it once and goes on (the action never happens).
    bool pressed(std::string_view action) const;
    bool held(std::string_view action) const;
    bool released(std::string_view action) const;
    float value(std::string_view action) const; // axis : -1 to 1 ; button action : 0 or 1
    // Changes the keys at run time (an options menu) : the scene's action if it has this name, else the common one.
    void bind(const std::string &action, std::initializer_list<Input> inputs);

    // ── Game flow ──
    // Takes effect at the start of the next picture (never in the middle of this scene's code). A scene that is not ready :
    // see `WhileLoading` (by default, the current one goes on until a scene being prepared is ready). Asked again before it
    // happens : the last request wins (the scene waited for goes on being prepared, see `dropPreparedScene`).
    void changeScene(std::string name, SceneChange change = {});
    // API-28 : prepares `name` if it is not, the current scene goes on, and changes to it at the picture where it is ready.
    void changeSceneWhenReady(std::string name);
    void quit();
    // API-27 : the same as `Game::prepareScene`, `sceneProgress` and `dropPreparedScene`.
    void prepareScene(const std::string &name);
    SceneProgress sceneProgress(std::string_view name) const;
    void dropPreparedScene(std::string_view name);
    // API-28 : `sceneProgress(name).ready()`.
    bool sceneReady(std::string_view name) const;
    // API-28 : the scene a change waits for (a loading scene reads it ; a scene started anyway : its own name) ; empty : none.
    const std::string &loadingTarget() const;
    // An object of type T that survives scene changes (score, inventory, settings), created on first use.
    template <class T> T &data();

    // ── Interface (.cui) ──
    // `showView(cui::HudView{.state = &state})` ; the state may be a member of the scene.
    template <class View> void showView(View view);
    // Same, for a menu : the gamepad moves between its widgets (d-pad / stick, A, B). Not for a display shown while playing.
    template <class View> void showMenu(View view)
    {
        showView(std::move(view));
        if (!monitor_) // the layer of a monitor takes no input
            app().setGamepadNavigation(true);
    }
    void hideView();

    // Everything else of the engine (models, materials, saving...) : the full application.
    orosmo::app::Application &app();

  private:
    friend class Game;
    friend class Monitor;
    friend class Entity;
    friend class Group;
    friend class Animation;
    friend class PlayRule;
    friend class detail::Keeper; // API-29 : a new version of the code takes over what the scene made
    struct Owned;                // objects and meshes this scene made, destroyed with it
    // API-39 (simple_animation.cpp) : the players of a model (the one drawn now, its own, those of its levels), its plays.
    detail::Players players(Entity model) const;
    detail::Plays &plays() const;
    // `play`, `playOn`, `playOver` : checked, kept, made (or on arrival, API-32).
    Animation startPlay(Entity model, const std::string &clip, float fadeSeconds, detail::PlayKind kind, float weight, const char *call);
    void arrive(Entity model, std::uint64_t id);                // API-32 : the play `id`, asked before the model arrived
    bool makePlay(detail::Play &play);                          // on the players ; false : refused (logged), nothing changed
    void replay(detail::Play &play, const char *call);          // a setter of `Animation` changed `play` : made again, or changed in place
    void redo(detail::Play &play, bool drop, const char *call); // in its picture : made again (or undone) with the later ones
    bool freshPlay(const detail::Play &play);                   // still in the picture of its chain : a setter makes it again
    // The last play of the model of `animation`, if it is still that one (else said, null) ; `call` names the setter.
    detail::Play *playOf(const Animation &animation, const char *call);
    void collectAnimationEnds(std::vector<std::pair<std::function<void(AnimationEnd)>, AnimationEnd>> &ends);
    // API-41 : the default animation of `model` goes on where it was, faded from what the whole body shows ; false : none.
    bool resumeDefault(Entity model, float fadeSeconds);
    void showDefault(Entity model);                          // it is not covered by a play : shown now (from what was shown, its fade)
    bool applyEndPose(Entity object, AnimationEndPose pose); // false : not a model of this scene
    // API-41 : the rules of `playWhile`, asked (false : a condition detached the game) ; then the plays of layer 1 that ended
    // and that no rule took : the default animation, the rest pose or the last pose held.
    bool askRules(const std::function<bool()> &attached);
    void settleEnded();
    bool setDetails(Entity object, std::vector<DetailLevel> levels, bool shadow);
    // Entity and Group handles of this scene.
    Entity handle(Entity entity) const;
    // What a flag or a setting does on an object, without marking it as chosen by the object (what a group does) : false when it
    // does not suit the object. The public calls log, mark and call these.
    bool applyShadow(Entity object, Shadow flags, bool mark, bool log);
    bool applyVisible(Entity object, bool visible);
    bool applyActive(Entity object, bool active); // API-34 : false for what is not a shape, a model or (API-40) a light
    // API-40 : `glow` (rgb : emission, w : 1 to replace a model's own) or none ; false for what is not a shape or a model.
    bool applyGlow(Entity object, std::optional<orosmo::core::Vec4> glow);
    // M10 bis L20 : the glass asked for an object (`setTransmission`, `setVolume`, `setTransmissionTexture`), laid on its materials ;
    // `call` names the setter in the messages. False : refused (logged), nothing changed.
    struct Glass;
    bool applyGlass(Entity object, const Glass &glass, const char *call);
    bool applyCast(Entity object, bool casts);
    bool applyStatic(Entity object, bool fixed);
    bool applyReceive(Entity object, bool receives);
    bool applyDedicated(Entity object, bool dedicated);
    // M10 L7c-7 : false for what is neither a shape nor a model of this scene. M10 L7c-8 : a model ; `quiet` (a group's
    // setting) : an animated model is passed without a message.
    bool applyContributeGI(Entity object, bool contributes, bool quiet = false);
    void choose(Entity object, std::uint32_t settings); // the object sets these itself : they win over its group
    struct GroupState;
    GroupState *groupState(const Group &group, const char *call);
    void joinGroup(GroupState &state, std::uint32_t id, Entity object, std::uint32_t only);
    void leaveGroup(Entity object);
    void applyGroup(GroupState &state, Entity object, std::uint32_t settings);
    Group groupHandle(std::uint32_t id) const;
    Entity joinNew(const Group &group, Entity made); // an object just made, into the group
    struct FileObject;                               // an object read from a file, and what its own file sets (simple.cpp)
    // API-32 (`desyncStart`) : what the scene asked there, made when its file has been read (simple.cpp).
    struct Waiting;
    Entity placeholder(Position position, Vec3 scale); // an object with only a place, until what it waits for arrives
    Entity waitFor(Waiting waiting, Position position, Vec3 scale);
    // `entity` waits : `call` is kept and made when it arrives (true). Not waiting : false, the caller does it now.
    bool later(Entity entity, std::function<void(Scene &)> call);
    void arrive(Waiting &waiting);
    // The waiting entry of an object, of a group, of a sound (resolved file) ; null : none.
    Waiting *waitingFor(Entity object) const;
    Waiting *waitingFor(const Group &group) const;
    Waiting *waitingFor(const std::string &sound) const;
    bool hurry(Waiting *waiting);                   // `need`
    void force(Waiting *waiting, const char *call); // `loadNow`
    // Debug : `call` reads what the file of `waiting` gives, before it arrived : said once per (object, call).
    void early(const Waiting &waiting, const char *call) const;
    void earlyFind(std::string_view name) const; // `find` found nothing : the groups not arrived yet
    // The objects of a group file into the group `id` (`loadGroup`) ; `keep` : the settings already set win over its defaults.
    bool fillGroup(const orosmo::assets::OpenedGroup &opened, std::uint32_t id, const Placement &where, bool keep);
    Entity spawnFile(const FileObject &file, GroupState *group, std::uint32_t id);
    float &shadowDistance(Entity object); // its own limit : negative for none of its own
    void dropDetails(Entity object);      // frees the levels of a destroyed object
    void forget(Entity gone);             // frees what this scene keeps about a destroyed object
    // API-25 (simple_debug.cpp) : what an object is, noted when it is made ; `made` : the objects of the scene, in order.
    Entity note(Entity made, ObjectKind kind, std::string file = {});
    void forgetNote(Entity gone);
    const std::vector<Entity> &made() const;
    std::shared_ptr<detail::ObjectBook> book_;

    ViewHost *overlayHost(); // the layer of a monitor, above the view of the scene
    // False on a thread that runs on its own (`every`, `startThread`, `Service`) : `call` is reported and must do nothing.
    bool allowedHere(const char *call) const;

    // API-27 : what its preparation made (null : none) ; kept while the scene lives, the rest freed with it.
    std::shared_ptr<detail::Prepared> prepared_;
    bool started_ = false; // API-28 : `start` was called (a scene started anyway waits for its preparation)
    GpuBuffer makeGpuBuffer(std::size_t elementSize, std::size_t count); // API-42 : `gpuBuffer<T>`
    Entity placeLoaded(orosmo::core::Result<orosmo::core::Handle<orosmo::anim::AnimatedModel>> loaded, const ModelDesc &desc,
                       const std::string &file, const std::string &call);

    Game *game_ = nullptr;
    detail::SceneLink *link_ = nullptr; // what the handles of this scene look at
    bool monitor_ = false;
    ViewHost *overlay_ = nullptr;
    std::uint64_t serial_ = 0; // which scene a request of `onMainThread` came from, and of the handles it gave
    std::unique_ptr<Owned> owned_;
    Actions actions_;
    Sounds sounds_;
    Workers threads_;
    // API-31 : the waits of `after` (and API-35 `repeat`). Not moved to the new code by a reload (`Keeper::swapBase`).
    struct Wait
    {
        double due = 0.0; // on the clock of the steps (`Game::stepClock_`)
        std::function<void()> code;
        double every = -1.0;     // API-35 : `repeat`, its time (0 : each step) ; below 0 : once (`after`)
        std::uint64_t order = 0; // the order of the calls (`waitOrder_`) : kept by a repeat
        detail::TimerHold timer; // API-38 : what its `Timer` looks at ; over when the wait is dropped
    };
    std::vector<Wait> waits_;
    std::uint64_t waitOrder_ = 0;
    Timer addWait(const char *call, float seconds, std::function<void()> code, double every, std::shared_ptr<detail::TimerState> state);
    // API-37 (simple_prepare.cpp) : `background` without its types ; `box` holds the value of the work for `then`.
    Job startBackground(std::function<std::string(Loader &)> work, std::shared_ptr<void> box);
    // `object(loaded)`... : `loaded` made ready in this scene ; false when it cannot (the game stops with why).
    bool takeLoaded(const Loaded &loaded, Preload::Kind kind, const char *call);
};

// ── Monitor ──────────────────────────────────────────────────────────────────
// A scene that is never left : it runs after the current one (`update`, `fixedUpdate`), for the whole game. Everything a scene
// can do, it can do ; what it creates stays when the scene changes. Its `showView` draws ABOVE the view of the scene (display
// only : no click yet). Long work belongs in a `Service` or a thread : a monitor holds up the picture.
class Monitor : public Scene
{
  protected:
    Monitor() { monitor_ = true; }
    // The current scene (null between two scenes, and while a scene started anyway waits for its preparation) ; the template
    // gives it only if it is of that type.
    Scene *currentScene() const;
    template <class S> S *currentScene() const;
};

// ── Game ─────────────────────────────────────────────────────────────────────
// API-35 : how the code of the GAME was built, whatever the build of the engine it links. `Final` : the final build
// (`make release`, `orosmo build --release` : the game is compiled with `NDEBUG`) ; `Debug` : debug and dev builds.
enum class GameBuild : std::uint8_t
{
    Debug,
    Final,
};
namespace detail
{
// The build of the code that includes this header, read where `Game` is made (the default argument of its constructors is
// evaluated by the caller : `main` of the game). Not `inline` : each translation unit has its own (internal linkage), so the
// engine compiled otherwise (the tests link a release engine) cannot lend its value.
#if defined(NDEBUG)
constexpr GameBuild kGameBuildHere = GameBuild::Final;
#else
constexpr GameBuild kGameBuildHere = GameBuild::Debug;
#endif
} // namespace detail

class Game
{
  public:
    // `argc` / `argv` give the command line options (--help lists them). `build` : leave it out, the game's own build is taken
    // (`NDEBUG` where `Game` is made) ; given, it is for tests (a final build that passes `Debug` turns its guards off on purpose).
    explicit Game(std::string title, int argc = 0, char **argv = nullptr, GameBuild build = detail::kGameBuildHere)
        : Game(simpleSettings(std::move(title)), argc, argv, build)
    {
    }
    explicit Game(orosmo::app::ApplicationSettings settings, int argc = 0, char **argv = nullptr, GameBuild build = detail::kGameBuildHere);
    // API-35 : the build of the game, as given at its making. `Final` refuses the debug launch options (`--desync-delay`,
    // `--desync-seed`) even when `setDebugTools(true)` keeps the debug tools.
    GameBuild build() const noexcept { return build_; }
    // `defaultSettings`, without the game library when the project has none (no src/game/) : nothing to warn about.
    static orosmo::app::ApplicationSettings simpleSettings(std::string title)
    {
        orosmo::app::ApplicationSettings settings = orosmo::app::defaultSettings(std::move(title));
#if !defined(OROSMO_GAME_STATIC)
        std::error_code ignored;
        if (!std::filesystem::exists(orosmo::app::GameSource::resolveGameLibrary("game"), ignored))
            settings.game.reset();
#endif
        return settings;
    }
    Game(const Game &) = delete;
    Game &operator=(const Game &) = delete;
    ~Game();

    // `game.addScene<Level>("level")` : the scene is built each time it is entered.
    template <class S> Game &addScene(std::string name)
    {
        return addScene(
            std::move(name), [] { return std::unique_ptr<Scene>(std::make_unique<S>()); }, &kType<S>, declaredActions<S>(),
            declaredSounds<S>(), declaredPreload<S>());
    }
    Game &addScene(std::string name, std::function<std::unique_ptr<Scene>()> make, const void *type = nullptr, Actions actions = {},
                   Sounds sounds = {}, Preload preload = {});

    // Actions common to every scene.
    Actions &actions() noexcept { return actions_; }
    // Sounds common to every scene and monitor (before `run` / `attach` : their files are read then).
    Sounds &sounds() noexcept { return commonSounds_; }
    // Whether an unknown action stops the game (default : yes in debug and dev builds, no in the final build).
    Game &setStrictActions(bool strict) noexcept
    {
        strictActions_ = strict;
        return *this;
    }
    // Same choice for an engine call made on a thread that runs on its own.
    Game &setStrictThreads(bool strict) noexcept
    {
        strictThreads_ = strict;
        return *this;
    }

    // A service of type S, built now with `args` ; started by `run`. Several are fine, of the same type too.
    template <class S, class... Args> S &addService(Args &&...args)
    {
        auto service = std::make_unique<S>(std::forward<Args>(args)...);
        S &reference = *service;
        keep(std::move(service));
        return reference;
    }
    // A monitor, built when the game starts.
    template <class M> Game &addMonitor()
    {
        monitorFactories_.push_back(monitorType<M>([] { return std::unique_ptr<Monitor>(std::make_unique<M>()); }));
        return *this;
    }

    // Before `run` / `attach`.
    // Rate of every scene that does not ask for another (`Scene::setPhysicsRate`) : 60 by default ; 1 to 1000.
    Game &setPhysicsRate(int stepsPerSecond);
    Game &setWindowSize(int width, int height);
    // Limit of every scene that sets none (`Scene::setShadowMaxDistance`) ; 0 : none.
    Game &setShadowMaxDistance(float metres) noexcept
    {
        shadowMaxDistance_ = metres > 0.0f ? metres : 0.0f;
        return *this;
    }
    // A170 : asks the graphics card for its ray tracing (ray queries, Vulkan), for a plugin or an addon that traces rays in its shaders.
    // Turns on no effect of the engine. A card without it : the game runs all the same, the rays are traced by a compute shader.
    Game &enableHardwareRayTracing(bool on = true) noexcept
    {
        settings_.hardwareRayTracing = on;
        return *this;
    }
    // The sun (`sunLight`) casts shadows : cubes and spheres cast them, every shape receives them.
    Game &enableShadows(ShadowQuality quality = ShadowQuality::High);
    // M10 L4 : soft shadows (with `enableShadows`) : the edge of a shadow widens with the distance from what casts it to where it
    // falls and with the size of the light (`Scene::setSourceRadius`, `setSourceAngle`), sharp where an object touches the ground
    // (percentage-closer soft shadows). Off by default : the shadows keep the edge of `enableShadows`. The number of samples follows the
    // quality. Dearer for the GPU (see the guide of the shadows). Any time, from the main thread.
    Game &setSoftShadows(bool on = true);
    bool softShadows() const noexcept { return softShadows_; }
    // G1312 : the shadows computed for one pixel out of four, then enlarged along the surfaces (Unity HDRP's half resolution) : much
    // cheaper with soft shadows ; the soft edges are a little grainier (the edges of the objects are computed whole). Any time, from
    // the main thread, with `enableShadows` ; off by default. Needs compute shaders (without them : no effect).
    Game &setShadowHalfResolution(bool on);
    bool shadowHalfResolution() const noexcept { return shadowHalf_; }
    // G1380, G1470 : the lights without a shadow (`Scene::areaLight`, `diskLight`, the glow of a shape, `pointLight`, `spotLight`) computed
    // for one pixel out of four, then enlarged along the surfaces : cheaper in a scene lit by many of them, no visible difference (the
    // edges of the objects, and what is close to a light, are computed whole). Without a shadow : `setShadow(Shadow::NoCast)`, or a game
    // without `enableShadows`. Only when there are enough of them for it to pay (10 area lights or 32 point and spot lights, 3 or 6 with
    // another half resolution, twice that in forward+, see `renderer::SceneRenderer::setHalfAreaMinimum`) : below, each pixel is computed.
    // Any time, from the main thread ; on by default (`detach` gives the application its own setting back). Needs compute shaders
    // (without them : no effect).
    Game &setAreaLightHalfResolution(bool on);
    bool areaLightHalfResolution() const noexcept { return areaHalf_; }
    // M10 L3 : reflections on what shines (`Shape::roughness`, `Entity::setRoughness`), found in the picture itself (screen-space
    // reflections) : what is not on the screen (behind the camera, hidden, out of the frame) is not reflected, and fades out
    // near the borders. Before `run` / `attach` (each shape is then drawn alone : one draw call per shape). Off by default.
    Game &enableReflections(ReflectionQuality quality = ReflectionQuality::Medium);
    // Shown or not (after `enableReflections` ; any time, from the main thread). Strength : 1 by default, 0 none, more : stronger.
    Game &setReflections(bool on);
    Game &setReflectionStrength(float strength);
    // M10 bis L5 (REN-40) : how the transparent objects of the renderer's transparent pass (`renderer::TransparentFeature`) are
    // mixed. `Sorted` (default) : nothing changes. `WeightedBlended` : order-independent transparency, weighted blended
    // (McGuire and Bavoil 2013) : objects that cross each other mix the same whatever the order they are drawn in ; several
    // layers become a mean weighted by the distance (an approximation). Any time, from the main thread. The transparent
    // materials of models (glTF `BLEND`) are not concerned yet : they are drawn with the opaque ones, unsorted (G1101).
    Game &setTransparencyMode(TransparencyMode mode);
    // G1315 : any time, from the main thread ; `Exact` by default. No effect without anything computed at half resolution.
    Game &setHalfResolutionEdges(HalfResolutionEdges edges);
    HalfResolutionEdges halfResolutionEdges() const noexcept { return halfEdges_; }
    TransparencyMode transparencyMode() const noexcept { return transparencyMode_; }
    // M10 L6 : light that bounces off what it lights (global illumination), in the boxes of `Scene::irradianceVolume`, and the
    // reflection probes of `Scene::reflectionProbe`. Before `run` / `attach` (each shape is then drawn alone : one draw call per
    // shape ; what the scene draws itself, such as `heightPlane`, is not seen by the probes). Off by default ; nothing changes
    // in a scene without a volume nor a probe. Needs compute shaders (the warning says so without them).
    Game &enableGlobalIllumination(GlobalIlluminationQuality quality = GlobalIlluminationQuality::Medium);
    // Shown or not (after `enableGlobalIllumination` ; any time, from the main thread).
    Game &setGlobalIllumination(bool on);
    bool globalIllumination() const noexcept { return giAsked_ && giOn_; }
    // G1312 : the light that bounces computed for one pixel out of four, then enlarged along the surfaces (Unity HDRP's half
    // resolution) : three to four times cheaper, no visible difference (the edges of the objects are computed whole). Any time, from
    // the main thread, with `enableGlobalIllumination` or `enableBakedLighting` ; off by default. Needs compute shaders (without
    // them : no effect).
    Game &setGlobalIlluminationHalfResolution(bool on);
    bool globalIlluminationHalfResolution() const noexcept; // what is really used, once the game is attached
    // M10 L7 : the scenes read their baked lighting (`Scene::bakedLighting`), made beforehand by running the program with
    // `--bake-lighting` (Unity's Baked Global Illumination). Before `run` / `attach`. Without `enableGlobalIllumination` the
    // light bounces only where it was baked ; with it, the scenes without a baked file keep the real-time bounces. Off by default.
    // M10 L7c-7 : and the lightmaps of the objects that contribute (`Entity::setContributeGI`), baked with them, in the same file,
    // at this quality (Medium by default, A138) ; `lightmapSettings()` tunes each setting.
    Game &enableBakedLighting(BakedLightingQuality quality = BakedLightingQuality::Medium);
    bool bakedLighting() const noexcept { return bakedAsked_; }
    // M10 L7c-7 : the settings of the lightmaps baked (`orosmo::renderer::LightmapSettings`, Unity's names : texelsPerUnit,
    // directSamples, indirectSamples, environmentSamples, bounces, denoise...), from the quality of `enableBakedLighting` ; change
    // any field before the bake (out of bounds : refused at the bake, logged). `Scene::lightmapResolution` wins for its scene's
    // texels per metre ; `--bake-quality` on the command line wins over all of them but the texels per metre.
    orosmo::renderer::LightmapSettings &lightmapSettings() noexcept { return lightmap_; }
    // M10 bis L20 (A155 point 6) : what bakes the lightmaps (see `Lightmapper`) : sets `lightmapSettings().lightmapper`.
    // `enableBakedLighting` never changes the lightmapper (set by this or by hand, before or after it). `--lightmapper cpu|gpu|auto`
    // on the command line (and `orosmo bake --lightmapper`) wins. Any time before the bake.
    Game &setLightmapper(Lightmapper lightmapper);
    Lightmapper lightmapper() const noexcept;
    // M10 bis (A157 point 7) : a JSON performance report (the `--perf-report` of the demo) written when the loop stops (the
    // `--frames` limit without a window, `quit`, window closed, end of `run`), or earlier by `Application::writePerfReport`.
    // The first `perfWarmupFrames()` frames are not measured ; the GPU timers are on for the report, unless
    // `ApplicationSettings::perfGpuTimings` was set to false by hand (the `--gpu-timings off` of the demo). `--perf-report` on
    // the command line wins over this, like `--lightmapper` over `setLightmapper`. Before `run` (the application keeps the
    // settings it was made with : called while it runs, refused and logged, the readers unchanged). The path is made absolute
    // and checked right away (`renderer::checkPerfReportPath`) : a refused path (empty parent folder, a folder, a path that
    // cannot be made absolute) is logged and the game goes on without a report. An empty path removes the report. Same
    // setting in the report as `ApplicationSettings::perfScene` / `perfOptions` (read on the settings).
    Game &setPerfReport(const std::string &path);
    const std::string &perfReport() const noexcept { return perfReport_; } // the path as given, empty : no report
    // The frames of a report that are not measured (pipelines compiled, first submissions), 60 by default, 0 to 100000 (0 :
    // every frame measured). Out of bounds : refused (logged), the previous value kept. Before `run` (while the application
    // runs : refused, logged, the reader unchanged).
    Game &setPerfWarmupFrames(int frames);
    int perfWarmupFrames() const noexcept { return static_cast<int>(settings_.perfWarmupFrames); }
    bool reflections() const noexcept { return reflectionsAsked_ && reflectionsOn_; }
    Game &setRandomSeed(std::uint64_t seed); // of `Color::random()`
    // Smooth display of what `fixedUpdate` moves (default : on). At most one step of delay on the picture.
    Game &setSmoothing(bool smooth) noexcept
    {
        smoothing_ = smooth;
        return *this;
    }
    // Threads kept ready for the parallel loops (default : one per core, minus one). Before they are first used.
    Game &setThreadCount(unsigned count) noexcept
    {
        threadCount_ = count;
        return *this;
    }
    // Sound : the same volumes as in the scenes (`Scene::setVolume`), settable from `main`.
    void createSoundCategory(std::string_view name, Mix parent = Mix::Effects);
    void setVolume(Mix mix, float volume);
    void setVolume(std::string_view category, float volume);
    float volumeOf(Mix mix) const;
    float volumeOf(std::string_view category) const;
    // For the sounds of destroyed objects, unless the object or the sound says otherwise (default : they go on, no limit).
    void setSoundsAfterDestroy(AfterDestroy after);
    // The mixer, for tests and for programs that render the sound themselves.
    orosmo::audio::Mixer &mixer() noexcept;
    // The program renders the sound itself (`mixer().render`) : no sound card is opened and the pictures no longer move the
    // sounds on in silence (default : false, they do when there is no device). From the main thread.
    Game &setManualSoundRendering(bool manual = true) noexcept;
    std::uint64_t occlusionsComputed() const noexcept; // times the obstacles were computed on their thread

    // Messages, as in scenes.
    template <class T> void publish(T value) { board_.publish(std::move(value)); }
    template <class T> T read() const { return board_.read<T>(); }

    // Runs the game from `firstScene` until `quit` or the window closes. Returns the exit code for `main`. M10 L7b : the launch
    // option `--bake-scene NAME` starts NAME instead, with `--bake-lighting` ; `--list-scenes` names the scenes and quits.
    int run(const std::string &firstScene);

    // For tests and for programs that drive their own loop : installs the game on an application (which must outlive the frames),
    // starts `firstScene` (or the scene of `--bake-scene`, M10 L7b). `detach` stops the scene ; call it before destroying the
    // application.
    orosmo::core::Result<> attach(orosmo::app::Application &application, const std::string &firstScene);
    void detach();
    const orosmo::app::ApplicationSettings &settings() const noexcept { return settings_; }
    const std::string &sceneName() const noexcept { return sceneName_; }
    Scene *scene() noexcept { return scene_.get(); }
    // Same objects as `Scene::data<T>()` (to set them before `run`).
    template <class T> T &data()
    {
        auto &slot = dataSlot(detail::typeKey<T>());
        if (!slot)
            slot = std::make_shared<T>();
        return *static_cast<T *>(slot.get());
    }
    // Files of `Scene::object` and `Scene::loadGroup`. Before `run` / `attach` or later : each load reads them again.
    // The folder : given here, else found (see `assetDirectory`).
    Game &setAssetDirectory(std::filesystem::path directory);
    Game &setAssetFiles(AssetFiles files) noexcept
    {
        assetFiles_ = files;
        return *this;
    }
    // Sources or Compiled (Auto resolved for this build).
    AssetFiles assetFiles() const noexcept;
    // The folder read : the one given ; else, for Compiled, `assets/` beside the program (bin/release/assets) ; for Sources, the
    // project's `assets/` (two levels above a program in bin/<build>/), else `assets/` in the working folder.
    std::filesystem::path assetDirectory() const;

    // ── Drawing (API-26) ──
    // Warm-up : when a scene (or a monitor) starts, the meshes of the cubes, spheres and planes and the programs and pipelines that
    // draw them and their shadows are made in advance : adding a shape while playing compiles nothing and does not freeze the
    // game (the default). Off : made at the first shape of each kind, as before.
    Game &setWarmUp(bool on) noexcept
    {
        warmUp_ = on;
        return *this;
    }
    bool warmUp() const noexcept { return warmUp_; }
    // API-40 : bloom, the halo around what glows (see `Bloom` ; Auto by default). Any time, from the main thread.
    Game &setBloom(Bloom bloom);
    Bloom bloom() const noexcept { return bloom_; }

    // ── Camera effects and render scale (REN-20, A162 point 10) ──
    // All off by default : nothing changes in the picture until one is set. Any time, from the main thread (`setMotionBlur` and
    // `Upscaler::Taau` : before `run` / `attach`, see below). Out of bounds : refused and logged, nothing changes. The same options on
    // the command line of the game (`--dof`, `--motion-blur`, `--dynamic-resolution`, `--upscale`, `--render-scale`) win.
    // Depth of field (Unity's and Unreal's physical camera, Blender's Depth of Field) : sharp at `focusDistance` metres from the camera,
    // blurred nearer and farther, the more as the aperture (f-stop, 0.7 to 32) is small and the focal length (mm, 1 to 1000) long ;
    // `focalLength` 0 : the one of the camera's field of view. One camera per scene (`placeCamera`) : the setting is the game's.
    Game &setDepthOfField(float focusDistance, float aperture = 2.8f, float focalLength = 0.0f);
    Game &disableDepthOfField();
    bool depthOfField() const noexcept { return dofOn_; }
    float focusDistance() const noexcept { return focusDistance_; }
    float aperture() const noexcept { return aperture_; }
    float focalLength() const noexcept { return focalLength_; } // 0 : from the field of view
    // Motion blur of what moves on the screen (objects and camera) : `intensity` from 0 to 1 is the part of the time between two
    // pictures the shutter stays open (0.5 : a 180 degree shutter, the film look ; Unreal's Motion Blur Amount). Before `run` /
    // `attach` : the shapes then write how they move, and are drawn one by one (later : the shapes made so far do not blur).
    Game &setMotionBlur(float intensity = 0.5f);
    Game &disableMotionBlur();
    bool motionBlur() const noexcept { return motionBlurOn_; }
    float motionBlurIntensity() const noexcept { return motionBlurIntensity_; }
    // Dynamic resolution (Unity's Dynamic Resolution, Unreal's r.DynamicRes) : the scene is drawn smaller when the graphics card
    // needs more than `targetFrameMs` milliseconds for a picture (down to `minScale` of the size, 0.25 to 1), and back to full size
    // when it has time again ; brought back by the upscaler of `setUpscaler`. Measured with the GPU timers (without them : the time
    // of the whole picture). While on, the render scale of `setUpscaler` is not used.
    Game &setDynamicResolution(float targetFrameMs, float minScale = 0.5f);
    Game &disableDynamicResolution();
    bool dynamicResolution() const noexcept { return dynamicOn_; }
    float targetFrameMs() const noexcept { return targetFrameMs_; }
    float minRenderScale() const noexcept { return minRenderScale_; }
    // The scene drawn at `renderScale` of the window size (0.25 to 1 : fewer pixels, faster) and brought back by `upscaler` (see
    // `Upscaler`). `Upscaler::Taau` : before `run` / `attach` (the shapes write how they move, drawn one by one).
    Game &setUpscaler(Upscaler upscaler, float renderScale = 1.0f);
    Upscaler upscaler() const noexcept { return upscaler_; }
    float renderScale() const noexcept { return renderScale_; } // the one asked (dynamic resolution chooses its own)

    // ── Preparing scenes (API-27, see `Preload`) ──
    // Starts preparing `scene` : what its `static void preload` lists, its declared sounds, the warm-up of the shapes. Nothing
    // when it is being prepared or is ready ; prepared again after a failure. Several scenes may be prepared at once (one at a
    // time on the main thread : the one `changeScene` waits for first). An unknown scene, or a game not attached : logged, nothing.
    // A preparation is never an error of the game : a missing file sets `PrepareState::Failed`, the game goes on.
    // What is made is kept until the scene starts (it takes it, and frees what it did not use when it ends), `dropPreparedScene`,
    // or the end of the game. From the main thread.
    Game &prepareScene(const std::string &scene);
    SceneProgress sceneProgress(std::string_view scene) const;
    void dropPreparedScene(std::string_view scene); // stops the thread, frees what was made
    // Time of the main thread given to the preparations at each picture (milliseconds, default 4) ; at least one step is made
    // per picture, and one step (a model, a texture) may take longer.
    Game &setPrepareBudget(float milliseconds) noexcept
    {
        prepareBudget_ = milliseconds > 0.0f ? milliseconds : 0.0f;
        return *this;
    }
    float prepareBudget() const noexcept { return prepareBudget_; }
    // API-36 : time of the main thread given at each picture to the `desyncStart` part learned for a scene prepared in advance,
    // once the rest is ready and while it is not the current scene (milliseconds, default 1 : less than `prepareBudget`, the
    // current scene plays). Its files are read on the thread of the preparation whatever this budget ; 0 : nothing more is made
    // until the scene starts (then within `prepareBudget`, as what its `desyncStart` asks). At least one step when above 0.
    Game &setPrepareDesyncBudget(float milliseconds) noexcept
    {
        prepareDesyncBudget_ = milliseconds > 0.0f ? milliseconds : 0.0f;
        return *this;
    }
    float prepareDesyncBudget() const noexcept { return prepareDesyncBudget_; }
    LoadStats loadStats() const noexcept { return loads_; }
    bool sceneReady(std::string_view scene) const { return sceneProgress(scene).ready(); }
    // API-37 : threads that run the works of `Scene::background` (default 2, 1 to 64) ; made at the first work, kept until
    // `detach`. Set before the first work (later : from the next `attach`). They are not those of the parallel loops
    // (`setThreadCount`) nor the ones that read for `desyncStart`, `inBackground` and `prepareScene` (A122).
    Game &setBackgroundThreads(unsigned count) noexcept
    {
        backgroundThreads_ = count < 1 ? 1 : count > 64 ? 64 : count;
        return *this;
    }
    unsigned backgroundThreads() const noexcept { return backgroundThreads_; }

    // ── Changing to a scene that is not ready (API-28, see `WhileLoading`) ──
    // The loading scene of the game (one of `addScene`) : shown by every `changeScene` that asks nothing else, while the scene
    // asked is being prepared. Empty : none (back to `WhileLoading::Stay`). Before `run` / `attach`, or later.
    Game &setLoadingScene(std::string scene);
    const std::string &loadingScene() const noexcept { return loadingScene_; }
    // What `changeScene` does by default (`Default` : `Stay`, or `LoadingScene` when a loading scene is set).
    Game &setWhileLoading(WhileLoading whileLoading) noexcept
    {
        whileLoading_ = whileLoading;
        return *this;
    }
    WhileLoading whileLoading() const noexcept;
    // The scene a change waits for ; empty : none.
    const std::string &loadingTarget() const noexcept { return loadingTarget_; }

    // ── The preload learned by playing (API-33 ; one file per scene, API-36 ; simple_learn.cpp, orosmo/app/simple_learn.hpp) ──
    // While a debug or dev build plays, what each scene loads (models, objects, groups, textures, sounds) in `start` (and
    // `loading` of a scene started anyway) and in `desyncStart` is noted in the order of first use, and merged at the end of the
    // scene into `learnedPreloadFile(scene)` (`assets/preload/<scene>.preload.json` of the project) ; nothing of `update`,
    // `fixedUpdate` or the callbacks. Every build then prepares a scene from that file : a change waits for its `start` part
    // (with what `static void preload` lists : no `preload` to write) ; its `desyncStart` part is read in the background, in that
    // order (`setPrepareDesyncBudget` before the scene starts), so that `desyncStart` finds what it asks on its way or ready.
    // Default : `OROSMO_PRELOAD` of the project's config.mk (`learn` : on) in the debug and dev builds when they read the source
    // files of the assets, off in the final build (it reads `<scene>.preload.asset`, compiled by orosmo-assets). Before `run` /
    // `attach`.
    Game &setLearnPreload(bool on) noexcept;
    bool learnPreload() const;
    // API-36 : the next pass of `scene` replaces what was learned for it (copies too), even when little changed ; learns it even
    // when `learnPreload` is off. Also `--relearn <scene>` (`--relearn all` : every scene played in this run). Debug and dev builds
    // of the game only (`build()`, then `debugToolsEnabled` at attach, as `--desync-delay`) ; otherwise a warning. Unlike `testScenes`
    // (every scene, a few pictures without input, then quits), the game is played as usual : what the player reaches in `start` and
    // `desyncStart` is learned. Before `run` / `attach`, or later (its next end).
    Game &relearn(std::string_view scene);
    Game &relearnAll();
    // Plays every scene `pictures` pictures, without input : the first scene of `run` / `attach`, then the others by name (the
    // automatic test, also `--test-scenes`, `make test-scenes`) ; what they load is learned and written (a scene played this way
    // is learned again from nothing), then the game quits (`run` gives 0 when no scene failed). It may miss what only a player
    // reaches. Before `run` / `attach`.
    Game &testScenes(int pictures = 120);
    // API-36 : the same, only the scenes never analysed (no file) ; nothing to play : the game quits at once. Also
    // `--test-new-scenes` (what `make release` runs with `test` in `OROSMO_PRELOAD`).
    Game &testNewScenes(int pictures = 120);
    bool testingScenes() const noexcept;
    // What was learned for `scene`, `start` part then `desyncStart` part (empty : nothing loaded, or never analysed), and whether
    // it was analysed (its file is there).
    Preload learnedPreload(std::string_view scene) const;
    bool sceneAnalysed(std::string_view scene) const;
    std::vector<std::string> scenesNotAnalysed() const; // among those of `addScene`, by name
    // The file of `scene` this build reads : `assetDirectory() / "preload" / <name>.preload.json` (sources), or `.preload.asset`
    // (compiled). API-38 : <name> is the name of the scene itself (`Niveau été.preload.json`). So a scene name must be a safe file
    // name everywhere (orosmo/assets/preload_asset.hpp, `checkSceneName` : no `/ \ : * ? " < > | %` nor control character, no dot
    // or space at either end except a dot inside, not a reserved name of Windows, 200 bytes at most), and two scene names may not
    // differ only by case : `run` / `attach` refuse such scenes with what to change (a reload of the scenes keeps the old code).
    // The old names (%XX, API-36) are renamed once by the builds that read the sources (a warning) ; a compiled build reads the
    // old `.preload.asset` if the new one is not there (a warning : run orosmo-assets again). Empty for a name refused.
    std::filesystem::path learnedPreloadFile(std::string_view scene) const;

    // ── Debug tools (API-25, simple_debug.cpp) ──
    // The engine's tools (orosmo/ui/debug_tools.hpp) in every game, opened and closed by a key (F12 by default) : console, the
    // tree of the interface, the entities of the world with their components (the objects named by `Entity::setName` show
    // their name), the time of each picture. What they take (mouse over them, keyboard while typing in them) does not reach the
    // game. Default : on in the debug and dev builds, off in the final build (their key then logs once why nothing opens).
    // Before `run` / `attach`, or later (next picture).
    Game &setDebugTools(bool enabled) noexcept
    {
        debugToolsWanted_ = enabled;
        return *this;
    }
    bool debugToolsEnabled() const noexcept;
    Game &setDebugToolsKey(Key key) noexcept; // a key outside `Key` (kCount) is refused and logged
    Key debugToolsKey() const noexcept { return debugToolsKey_; }
    // The tools themselves (open, tab, console commands of your own) ; null when off, not attached, or without interface.
    orosmo::ui::debug::DebugTools *debugTools() noexcept;

    // ── Scenes reloaded while the game runs (API-29, orosmo/app/simple_reload.hpp) ──
    // The scenes and monitors listed by `OROSMO_SCENES` : `game.addScenes(oro::projectScenes())`, before `run` / `attach`.
    Game &addScenes(const ProjectScenes &scenes);
    // When they are rebuilt and reloaded (default : `HotReload::Manual`) ; `--reload auto|manual|off` wins. Later too.
    Game &setHotReload(HotReload when);
    HotReload hotReload() const noexcept;
    // What becomes of the running scene (default : `ReloadScene::KeepState`) ; `--reload-scene keep|restart` wins.
    Game &setReloadScene(ReloadScene how);
    ReloadScene reloadScene() const noexcept;
    // The key that rebuilds and reloads (default F5) : not seen by the game while its scenes come from the game library.
    Game &setReloadKey(Key key);
    // Rebuild and reload now (as the key) ; nothing in the final build or with `HotReload::Off`.
    void reloadNow();
    ReloadStats reloadStats() const;

    // Empty while all is well ; else the first failure (the game is quitting).
    const std::string &error() const noexcept { return error_; }
    // Holds a key down (or lets it go) as if the player did, from the next picture on.
    void simulateKey(Key key, bool down) noexcept;

  private:
    friend class Scene;
    friend class Monitor;
    friend class SceneList;      // API-29 : declared actions, sounds, preload and type of a listed scene
    friend class detail::Keeper; // API-29 (simple_reload.cpp)
    // API-29 : first member, so destroyed last : it keeps every version of the game library loaded whose code made something
    // still alive (scenes, `data<T>()`, published values) until all of it is gone.
    std::shared_ptr<detail::Reloading> reload_;

    // Sound (simple_audio.cpp).
    friend class Sound;
    friend struct detail::SoundState;
    bool allowedOnThread(const char *call); // false : refused and reported (simple.cpp)
    Sound startSound(Scene &owner, const std::string &file, const SoundOptions &options, const Position *where, const Entity *object,
                     bool music);
    void noteShape(Entity shape, Vec3 halfExtents); // the size of an obstacle
    // API-34 : an inactive object : its sounds held (paused until it is active again), not an obstacle ; active : given back.
    void holdSoundsOf(Entity object, bool hold);
    void updateAudio(float dt); // places, obstacles, destroyed objects ; without a device, time goes by
    void stopAllSounds();       // change of scene
    // API-31 : the sounds over are forgotten and their `onEnd` called ; false when one of those detached the game.
    bool endSounds();
    void dropSoundCallbacks(); // reload of the scenes : no code of the old library is kept
    // API-39 (simple_animation.cpp) : the `Animation::onEnd` due (false when one of them detached the game) ; dropped at a reload.
    bool endAnimations();
    void dropAnimationCallbacks(std::span<const std::uint64_t> kept = {}); // `kept` : as `dropBackground`
    // API-31 : the waits of `after` of `scene` that the clock of the steps reached ; false when one of those detached the game.
    bool runWaits(Scene &scene);
    void closeAudio(); // detach
    std::shared_ptr<detail::SoundState> sounds_;
    void initAudio();
    void releaseAudio(); // end of the game : device and thread stopped, the `Sound`s still held do nothing
    std::vector<Sound> soundsMatching(const char *call, const std::string_view *category, const Mix *mix, const Entity *object);
    // Declared sounds : read their files (false and the game stopped if one is missing), play one by its rules.
    bool preloadSounds(Sounds &sounds, const std::string &owner);
    // `playSound` (API-28) : a declared name first, else a file ; neither : logged once.
    Sound playNamed(Scene &owner, const std::string &sound, const SoundOptions *options, const Position *where, const Entity *object,
                    const char *call);
    Sound playDeclared(Scene &owner, Sounds::Entry &entry, const SoundOptions *options, const Position *where, const Entity *object);
    Sounds::Entry *findSound(Scene &owner, std::string_view name);
    // Time of the game for the declared sounds : the steps of the physics, and the share of the next one in `update`.
    double soundClock() const noexcept;
    Sounds commonSounds_;
    std::set<std::string, std::less<>> unknownSounds_; // already logged
    double stepClock_ = 0.0;                           // seconds of the steps played
    double frameAlpha_ = 0.0;                          // of the last picture
    double frameStep_ = 0.0;                           // seconds of a step, at the last picture

    template <class S> static inline const char kType = 0;
    template <class S> static Actions declaredActions()
    {
        Actions actions;
        if constexpr (requires { S::actions(actions); })
            S::actions(actions);
        return actions;
    }
    template <class S> static Sounds declaredSounds()
    {
        Sounds sounds;
        if constexpr (requires { S::sounds(sounds); })
            S::sounds(sounds);
        return sounds;
    }
    template <class S> static Preload declaredPreload()
    {
        Preload preload;
        if constexpr (requires { S::preload(preload); })
            S::preload(preload);
        return preload;
    }
    struct SceneType
    {
        std::function<std::unique_ptr<Scene>()> make;
        const void *type = nullptr;
        Actions actions;
        Sounds sounds;
        Preload preload;
    };
    struct MonitorType
    {
        std::function<std::unique_ptr<Monitor>()> make;
        Actions actions;
        Sounds sounds;
    };
    template <class M> static MonitorType monitorType(std::function<std::unique_ptr<Monitor>()> make)
    {
        return {std::move(make), declaredActions<M>(), declaredSounds<M>()};
    }
    void startMonitor(const MonitorType &type); // made, put at the end of `monitors_`, started
    // A169 : the monitors of the addons (`ModuleContext::addMonitor`) not started yet, after those of the game. A reload of the scenes
    // finds its own by their place in `monitorFactories_` : those of the addons stay behind them.
    void startAddonMonitors();
    std::vector<std::size_t> addonParts_; // per module of the application : how many are started
    void sampleActions(Actions &actions);
    void publishActions();
    // The places of the objects of the scene and the monitors, around the physics steps, to show them in between.
    struct Smoothed;
    void beforeStep();
    void afterStep();
    void showBetween(double alpha); // for `update` and the picture
    void showExact();               // before anything reads the state again
    orosmo::core::TaskSystem &tasks();
    struct Requests // `onMainThread`, and the calls refused on other threads
    {
        std::vector<std::pair<std::uint64_t, std::function<void()>>> asked;
        std::vector<std::string> refused;
    };
    Requests takeRequests();
    void runRequests(Requests requests);
    // The parts of an object written on purpose since the picture was placed in between : smoothing leaves them.
    void keepWritten(Entity entity, bool position, bool rotation, bool scale) noexcept;
    const Actions::Action *findAction(const Scene &owner, std::string_view name);

    static constexpr std::size_t kKeys = static_cast<std::size_t>(Key::kCount);
    static constexpr std::size_t kMice = static_cast<std::size_t>(Mouse::kCount);
    static constexpr std::size_t kPads = static_cast<std::size_t>(Pad::kCount);
    static constexpr std::size_t kButtons = kKeys + kMice + kPads;

    struct Button
    {
        bool down = false;
        bool pressed = false;  // this picture
        bool released = false; // this picture
        bool latched = false;  // pressed, not yet seen by a fixed step
        bool latchedRelease = false;
    };

    void sampleInput();
    // `start` false (API-28, StartAnyway) : made, not started ; `startScene` later.
    void switchScene(const std::string &name, bool start = true);
    void startScene();
    void stopScene();
    // API-28 : the request of `changeScene`, decided at the start of a picture ; the wait it leads to.
    void advanceScenes();
    void beginChange(const std::string &name, const SceneChange &change, bool prepareFirst);
    bool hasToPrepare(const std::string &name) const; // something to read for it, not prepared yet
    void noticeReady();                               // `onSceneReady` of the scenes prepared lately
    // API-32 (simple_prepare.cpp) : `desyncStart` of the scene just started, and the reading of what it asked.
    void startDesync(Scene &scene);
    // API-40 (G810) : at the end of `desyncStart`, what was prepared from the learned file and that it did not ask is released
    // (not read yet : never read ; being read or made : released once done).
    void dropUnasked();
    void releaseJob(detail::ReadJob &job, detail::Prepared &made);
    // In `desyncStart` of `owner` : the job that reads `key` (made or found), its index ; empty : not in `desyncStart`, or
    // already there (prepared, read) : the caller makes it now.
    std::optional<std::size_t> collect(Scene &owner, Preload::Kind kind, const std::string &name, std::string key,
                                       std::filesystem::path path);
    double desyncDue();                     // when what is asked now arrives : the clock of `desyncStart`, plus the debug delay
    bool desyncMade(std::size_t job) const; // read and made
    // A sound file asked in `desyncStart`, not read yet : played when it arrives (true).
    bool collectSound(Scene &owner, const std::string &file, const std::string &path, const SoundOptions &options, const Position *where,
                      const Entity *object, bool music);
    // A sound file asked outside `desyncStart` while `desyncStart` still reads it : not played, said once.
    bool desyncSkips(const Scene &owner, const std::string &path, const std::string &file);
    void hurryJob(std::size_t job);
    void forceJob(std::size_t job); // read and made now, on the main thread
    void deliverPending();          // what the current scene waits for and that has arrived : made now
    // The next object made goes into `graft_` (a placeholder) instead of a new one ; `grafted_` : the one just filled.
    orosmo::scene::Entity spawnHere(const orosmo::app::MeshRenderer &renderer, const orosmo::scene::Transform &transform);
    orosmo::scene::Entity spawnHere(const orosmo::app::AnimatedModelComponent &model, const orosmo::scene::Transform &transform);
    Entity placeModel(orosmo::core::Handle<orosmo::anim::AnimatedModel> handle, const ModelDesc &desc);
    void dropDesync(); // stops the reading of what `desyncStart` asked (the scene ends, starts again)
    // API-37 : `code` with the rules of `desyncStart` for `scene` (`inBackground`, and `desyncStart` itself) ; the jobs it added
    // from `first` on are read.
    void collectFrom(Scene &scene, const std::function<void()> &code);
    void readCollected(Scene &scene, std::size_t first);
    bool inBackgroundSaid_ = false; // `inBackground` of a monitor, or of a scene not started : said once
    // API-37 : the works of `background` (simple_prepare.cpp).
    std::shared_ptr<detail::Background> background_;
    unsigned backgroundThreads_ = 2;
    void deliverBackground(); // start of a picture : `then` / `onError` of the works done
    // The works of `owner` (0 : all, but those of the serials `kept`) cancelled ; the running ones waited for ; nothing of them is
    // called afterwards.
    void dropBackground(std::uint64_t owner, std::span<const std::uint64_t> kept = {});
    void stopBackground(); // detach : the works dropped, the threads stopped
    // The objects and data that `loaded` holds, made in `owner` (`Scene::use`) ; false when it fails (the game stops).
    bool adopt(Scene &owner, detail::LoadedData &loaded, const char *call);
    detail::Prepared &preparedOf(Scene &owner); // what was read for `owner` (made when there is none, or for another folder)
    // API-42 (simple_compute.cpp) : compute programs, their buffers and images, effects and height planes, by owner (scene serial).
    friend class detail::ComputeHub;
    friend class orosmo::app::ModuleContext; // A169 : `addMonitor`
    std::shared_ptr<detail::ComputeHub> compute_;
    detail::ComputeHub *computeHub(const char *call); // made at the first use ; null (logged once) without compute on the device
    // M10 bis L20 : a shape that shows an image of the GPU got a new material (`setTransmission`...) : the swaps of the image
    // rebuild the new one (simple_compute.cpp).
    void followShownMaterial(const orosmo::renderer::PbrMaterial *before, const std::shared_ptr<orosmo::renderer::PbrMaterial> &after);
    void startCompute();                      // attach : the commands of the pictures run before the scene is drawn
    void stopCompute();                       // detach : everything freed
    void releaseCompute(std::uint64_t owner); // a scene or a monitor is left : what it made is freed
    void dropComputeCallbacks();              // reload of the scenes : the `read` callbacks not called yet are dropped
    bool deliverComputeReads();               // start of a picture : false when one of them detached the game
    void refreshComputeShapes();              // after `update` : the shapes whose image was swapped
    Entity spawnImageShape(Scene &owner, int kind, const Shape &shape);
    // A shape drawn with `texture` (a file's, or an image of the GPU), a material of its own (simple.cpp).
    Entity spawnWithTexture(Scene &owner, int kind, const Shape &shape, std::shared_ptr<orosmo::renderer::Texture> texture);
    // A shape drawn with a PBR material of its own (`material`) : what `spawnWithTexture` makes.
    Entity spawnPbrShape(Scene &owner, int kind, const Shape &shape, const orosmo::renderer::PbrMaterialDesc &material);
    // M10 bis L8 : a shape of an object file whose `material` has a clearcoat, a sheen or a parallax (with its height map) : drawn
    // with a PBR material that has them (its texture, if any, as its base colour), not as a plain shape. `name` : the file's.
    Entity spawnLayeredShape(Scene &owner, int kind, const Shape &shape, const orosmo::assets::LoadedObject &object,
                             const std::string &name);
    // API-33 (simple_learn.cpp) : learning what the scenes load.
    std::shared_ptr<detail::Learning> learning_;
    detail::Learning &learning();
    void learnUse(const Scene &owner, Preload::Kind kind, const std::string &name); // a file asked by `owner`
    void learnAttach(const std::string &firstScene);                                // the file read, the setting, the test
    void learnBegin();                                                              // the scene just made
    void learnStarted(); // after `start` and `desyncStart` : nothing more is learned
    void learnEnd();     // the scene is left : its pass merged and written
    void learnFrame();   // start of a picture : the automatic test goes on
    // API-36 : the items learned for `scene`, its `start` part (`desync` false) or its `desyncStart` part, whose file is there.
    void addLearnedJobs(const std::string &scene, bool desync,
                        const std::function<void(Preload::Kind, const std::string &, int)> &job) const;
    bool hasLearnedStart(std::string_view scene) const;
    void readLearned(); // the files of the scenes, the old file converted, the files of no scene named (attach)
    // API-38 : the names of the scenes are those of their preload files : each a safe file name, no two equal but for case.
    orosmo::core::Result<> checkSceneNames() const;
    int learnOptions();         // `run` : `--check-preload` (its exit code), `--test-scenes`, `--relearn` ; -1 : the game goes on
    void release(Scene &scene); // threads, `stop()`, view, objects, meshes
    // What the scene and the monitors keep about destroyed objects goes (`releasing` frees its own).
    void forgetDestroyed(const std::vector<Entity> &gone, const Scene *releasing);
    void keep(std::unique_ptr<Service> service);
    void startServices();
    void fail(std::string message);
    void applySceneRate(); // never during a step
    Button &button(std::size_t index) noexcept { return buttons_[index]; }
    bool down(std::size_t index) const noexcept { return buttons_[index].down; }
    bool pressed(std::size_t index) const noexcept { return inFixedStep_ ? buttons_[index].latched : buttons_[index].pressed; }
    bool released(std::size_t index) const noexcept { return inFixedStep_ ? buttons_[index].latchedRelease : buttons_[index].released; }

    // `encoded` : an image already read (the texture of an object file) instead of the file `shape.texture`, which then names it.
    Entity spawnShape(Scene &owner, int kind, const Shape &shape, std::span<const std::byte> encoded = {});
    Entity spawnTextured(Scene &owner, int kind, const Shape &shape, std::span<const std::byte> encoded);
    // API-26 : the mesh of a shape : the unit mesh of its kind (instanced, made once per scene) or one at its size and colour
    // (drawn alone) ; an empty handle when it failed (the game stops).
    // `lightmapUvs` (M10 L7c-7) : with its analytic lightmap UVs (`MeshBuilder::enableLightmapUvs`), its geometry kept for the bake.
    orosmo::core::Handle<orosmo::renderer::Mesh> buildShapeMesh(int kind, Vec3 size, const glm::vec4 &color, bool instanced,
                                                                bool lightmapUvs = false);
    // M10 L7c-7 : a shape that contributes gets a mesh of its own with lightmap UVs (`setContributeGI`) ; false : refused.
    bool setShapeLightmapped(Scene &owner, Entity shape, bool lightmapped);
    orosmo::core::Handle<orosmo::renderer::Mesh> unitMesh(Scene &owner, int kind);
    orosmo::core::Handle<orosmo::renderer::Mesh> singleMesh(Scene &owner,
                                                            const std::tuple<int, float, float, float, float, float, float, float> &key);
    bool setShapeInstanced(Scene &owner, Entity shape, bool instanced); // false : not a shape of `owner` without a texture
    Entity track(Scene &owner, Entity entity);

    orosmo::app::ApplicationSettings settings_;
    std::string perfReport_; // M10 bis (A157 point 7) : the report path as given to `setPerfReport` (empty : none)
    std::filesystem::path assetDirectory_;
    AssetFiles assetFiles_ = AssetFiles::Auto;
    int argc_ = 0;
    char **argv_ = nullptr;
    GameBuild build_ = GameBuild::Debug; // API-35 : given by the constructor, from the game's code
    ShadowQuality shadowQuality_ = ShadowQuality::High;
    bool shadowQualityAsked_ = false; // `enableShadows` was called
    bool softShadows_ = false;        // M10 L4 : `setSoftShadows`
    bool shadowHalf_ = false;         // G1312 : `setShadowHalfResolution`
    void applyShadowHalfResolution();
    bool areaHalf_ = true;        // G1380 : `setAreaLightHalfResolution`
    bool areaHalfBefore_ = false; // the application's own, given back by `detach` and by an `attach` that fails
    void applyAreaLightHalfResolution();
    void applySoftShadows();
    float shadowMaxDistance_ = 0.0f;
    void applyShadowDistances(Scene &scene);
    // Where the handles of a scene look : one per scene while it lives, kept for reuse (the serial tells a reused one apart).
    std::deque<detail::SceneLink> links_;
    std::vector<detail::SceneLink *> freeLinks_;
    void openLink(Scene &scene);
    void closeLink(Scene &scene);
    void applyDetails(Scene &scene); // the level of `setLod` and `setShadowLod` for the distance to the camera
    bool smoothing_ = true;
    std::unique_ptr<Smoothed> smoothed_;
    int physicsRate_ = 60; // of the game
    int sceneRate_ = 60;   // asked by the current scene
    orosmo::app::Application *app_ = nullptr;
    // Held by the callbacks installed on the application : alive as long as the application is, and told when the game goes.
    struct Link
    {
        Game *game = nullptr;
        const orosmo::app::Application *application = nullptr;
        bool leftSystem = false; // detached during a step : the fixed system is still registered
    };
    std::weak_ptr<Link> link_;

    std::map<std::string, SceneType, std::less<>> factories_;
    const void *sceneType_ = nullptr;
    std::unique_ptr<Scene> scene_;
    std::string sceneName_;
    std::string nextScene_;
    SceneChange nextChange_{};  // API-28 : options of the request
    bool nextPrepare_ = false;  // `changeSceneWhenReady`
    std::string loadingTarget_; // the scene a change waits for
    WhileLoading waitMode_ = WhileLoading::Stay;
    std::string loadingScene_;
    WhileLoading whileLoading_ = WhileLoading::Default;
    std::vector<std::string> readyNotices_; // prepared lately : `onSceneReady`
    std::string error_;

    Board board_;
    std::vector<std::unique_ptr<Service>> services_;
    std::vector<MonitorType> monitorFactories_;
    Actions actions_;
    bool strictActions_ = true;
    bool strictThreads_ = true;
    std::set<std::string, std::less<>> unknownActions_; // already logged
    Board::ActionsSeen actionsSeen_;
    unsigned threadCount_ = 0;
    std::unique_ptr<orosmo::core::TaskSystem> tasks_;
    std::mutex requestMutex_; // protects the two lists below
    std::vector<std::pair<std::uint64_t, std::function<void()>>> requests_;
    std::vector<std::string> refused_;
    std::set<std::string, std::less<>> refusedLogged_;
    std::uint64_t nextSerial_ = 1;
    std::vector<std::unique_ptr<Monitor>> monitors_;
    std::unique_ptr<orosmo::ui::FrameHistory> history_;
    FrameStats stats_{};
    // Physics measures (`physicsStats`) : per picture, over the last second of the game.
    struct PhysicsFrame
    {
        double dt = 0.0;
        int steps = 0;
        double stepSum = 0.0; // milliseconds
        double stepMax = 0.0;
    };
    std::deque<PhysicsFrame> physicsFrames_;
    PhysicsFrame physicsNow_; // the steps of the picture being made
    PhysicsStats physics_{};
    std::uint64_t droppedAtAttach_ = 0;
    std::chrono::steady_clock::time_point frameStarted_{}; // end of the start of the picture : the steps follow
    std::chrono::steady_clock::time_point updated_{};      // end of `update` : the drawing follows
    void measureFrame(const orosmo::app::FrameTime &time);
    Workers serviceThreads_; // last : stopped first, before what the services use

    // Debug tools (simple_debug.cpp) : made, opened and fed at each picture ; they take the mouse or the keyboard from the game.
    std::optional<bool> debugToolsWanted_; // empty : the default of the build
    bool warmUp_ = true;
    Bloom bloom_ = Bloom::Auto;     // API-40
    std::uint8_t bloomBefore_ = 0;  // API-40 : the application's own mode, given back at `detach`
    bool reflectionsAsked_ = false; // M10 L3 : `enableReflections`
    bool reflectionsOn_ = true;
    bool reflectionsAdded_ = false; // added to the application by `attach` (removed at `detach`)
    ReflectionQuality reflectionQuality_ = ReflectionQuality::Medium;
    float reflectionStrength_ = 1.0f;
    void applyReflections();
    TransparencyMode transparencyMode_ = TransparencyMode::Sorted; // M10 bis L5 : `setTransparencyMode`
    void applyTransparencyMode();
    HalfResolutionEdges halfEdges_ = HalfResolutionEdges::Exact; // G1315 : `setHalfResolutionEdges`
    bool halfEdgesAsked_ = false;                                // called : else the application keeps its own
    void applyHalfResolutionEdges();
    // REN-20 : camera effects and render scale ; `...Asked_` : set by the game (the application is left alone otherwise).
    bool dofAsked_ = false;
    bool dofOn_ = false;
    float focusDistance_ = 10.0f;
    float aperture_ = 2.8f;
    float focalLength_ = 0.0f;
    bool motionBlurAsked_ = false;
    bool motionBlurOn_ = false;
    float motionBlurIntensity_ = 0.5f;
    bool dynamicAsked_ = false;
    bool dynamicOn_ = false;
    float targetFrameMs_ = 1000.0f / 60.0f;
    float minRenderScale_ = 0.5f;
    bool upscalerAsked_ = false;
    Upscaler upscaler_ = Upscaler::Bilinear;
    float renderScale_ = 1.0f;
    // What the application had before `attach`, given back at `detach`.
    // REN-20 : l'état de l'application avant `attach`, remis par `detach` : les réglages de chaque effet qui existe (allumé ou
    // non ; nullopt : pas encore créé), puis son état allumé ou éteint.
    struct CameraEffectsBefore
    {
        std::optional<orosmo::renderer::DepthOfFieldSettings> dof;
        bool dofEnabled = false;
        std::optional<orosmo::renderer::MotionBlurSettings> motionBlur;
        bool motionBlurEnabled = false;
        std::optional<orosmo::renderer::DynamicResolutionSettings> dynamic;
        bool dynamicEnabled = false;
        orosmo::app::Upscaler upscaler = orosmo::app::Upscaler::kBilinear;
        float renderScale = 1.0f;
    } cameraBefore_;
    void applyDepthOfField();
    void applyMotionBlur();
    void applyDynamicResolution();
    void applyUpscaler();
    void restoreCameraEffects();
    bool giAsked_ = false;                          // M10 L6 : `enableGlobalIllumination`
    bool bakedAsked_ = false;                       // M10 L7 : `enableBakedLighting`
    orosmo::renderer::LightmapSettings lightmap_{}; // M10 L7c-7 : `lightmapSettings`, from the quality of `enableBakedLighting`
    std::string giBakedFile_;                       // M10 L7 : the baked lighting loaded (or baked) for the scene shown, empty : none
    bool giOn_ = true;
    bool giHalf_ = false;      // G1312
    bool giHalfAsked_ = false; // `setGlobalIlluminationHalfResolution` called : else the application keeps its own setting
    void applyGlobalIlluminationHalfResolution();
    bool giAdded_ = false; // added to the application by `attach` (removed at `detach`)
    GlobalIlluminationQuality giQuality_ = GlobalIlluminationQuality::Medium;
    const void *giScene_ = nullptr;            // the scene whose volume and probes were given last
    std::uint64_t giRevision_ = 0;             // and their revision
    std::vector<std::uint32_t> giReflections_; // the probes given (ids of the renderer)
    void applyGlobalIllumination(Scene &scene);
    // M10 L7b : `--bake-scene NAME` (the scene baked : the first scene, with --bake-lighting) and `--list-scenes` (the names, then
    // quit), read from the launch options by `run` and `attach` ; `orosmo bake` runs the game with them.
    std::string bakeScene_;
    bool listScenes_ = false;
    void readBakeOptions();
    void listScenes() const;
    void checkBakeScene();            // each picture : the scene to bake declares no file : the run fails (`@@ors bake-none`)
    bool shapesAlone() const;         // drawn one by one : auxiliary outputs (G692) or global illumination (its captures)
    void prepareShapes(Scene &owner); // API-26 : warm-up of the shapes, before `start`

    // API-27 (simple_prepare.cpp) : preparations of scenes, by name ; the thread of each reads the files, `pumpPreparations`
    // makes the rest on the main thread at the start of each picture, within `prepareBudget_`.
    struct Preparation;
    std::map<std::string, std::shared_ptr<Preparation>, std::less<>> preparations_;
    // API-32 : what `desyncStart` of the current scene asked, read and made while it plays ; stops with it.
    std::shared_ptr<Preparation> desync_;
    const Preparation *findPreparation(std::string_view scene) const;
    Scene *collecting_ = nullptr;   // in its `desyncStart`
    double desyncClock_ = 0.0;      // seconds of the `update`s since `attach` (API-37 : no longer since `desyncStart`)
    std::uint64_t desyncFrame_ = 0; // the picture of `desyncStart`
    // The debug delay (`--desync-delay`, `--desync-seed`, launch options only, debug tools on, not a final build of the game,
    // API-35) : what `desyncStart` asked arrives `low` to `high` seconds after it, or never (`loadNow` only).
    struct DesyncDelay
    {
        bool on = false;
        bool never = false;
        double low = 0.0;
        double high = 0.0;
        std::uint64_t seed = 1;
    };
    DesyncDelay desyncDelay_{};
    std::uint64_t desyncDraw_ = 0; // the draw of the delays, from the seed at each `start` of a scene
    static std::optional<DesyncDelay> parseDesyncDelay(std::string_view value);
    static std::optional<std::uint64_t> parseDesyncSeed(std::string_view value);
    void readDesyncOptions(); // at attach, from the launch options
    Entity graft_{};
    Entity grafted_{};
    bool arriving_ = false;                                 // what `desyncStart` asked is being made : its sound is played, not skipped
    mutable std::set<std::string, std::less<>> desyncSaid_; // messages already logged for the current scene
    float prepareBudget_ = 4.0f;
    float prepareDesyncBudget_ = 1.0f; // API-36
    LoadStats loads_{};
    void pumpPreparations();
    // The steps that make the job `index` (read) of `p` on the main thread ; API-32 : a failed step of `desyncStart`.
    void queueSteps(Preparation &p, std::size_t index, orosmo::assets::TextureCache &textures);
    // API-37 : what makes a job read (images to the cache, models made, textures, a sound) into `made`, as steps.
    void jobSteps(detail::ReadJob &job, detail::Prepared &made, orosmo::assets::TextureCache &textures,
                  std::deque<std::function<orosmo::core::Result<>()>> &steps);
    void desyncFailed(Preparation &p, std::string message, orosmo::assets::TextureCache &textures);
    bool queueDesync(Preparation &p, orosmo::assets::TextureCache &textures); // the next job of `desyncStart` read : its steps
    bool waitingFor(std::string_view scene) const;                            // `changeScene` to it waits
    void takePreparation(Scene &scene, const std::string &name);              // at its start : what was made, or nothing
    // API-36 : what `desyncStart` will find on its way : the `desyncStart` part of a preparation not made yet (`from`), or the one
    // learned for the scene ; read from now on, before `start`.
    void seedDesync(Scene &scene, Preparation *from);
    Preparation &openDesync(Scene &owner); // `desync_`, made for `owner` if there is none
    void runDesyncThread(Preparation &p);  // (again) when it has something to read
    void adoptUnits(Scene &scene, std::array<orosmo::core::Handle<orosmo::renderer::Mesh>, 3> &units); // the warm-up's meshes
    void dropPreparations(bool engine); // detach ; end of the game (`engine` false : the application is gone, only the threads stop)
    void releasePrepared(detail::Prepared &prepared); // what the scene did not take
    void stopPreparation(Preparation &preparation, bool free, bool engine = true);
    // Models : the one made in advance for `data` if any, else made from it (no file read) ; a file : the one prepared, else read.
    orosmo::core::Result<orosmo::core::Handle<orosmo::anim::AnimatedModel>> modelFromData(
        Scene &owner, const std::shared_ptr<const orosmo::assets::Model> &data);
    orosmo::core::Result<orosmo::core::Handle<orosmo::anim::AnimatedModel>> modelFromFile(Scene &owner, const std::filesystem::path &file);
    // M10 L7c-8 : the same with lightmap UVs made for the meshes that have none (`ModelDesc::generateLightmapUvs`) ; `name` : for
    // the messages. An animated model, or a mesh that cannot be unwrapped : logged, the model is made as it is.
    orosmo::core::Result<orosmo::core::Handle<orosmo::anim::AnimatedModel>> modelWithLightmapUvs(orosmo::assets::Model data,
                                                                                                 const std::string &name);
    orosmo::core::Result<orosmo::core::Handle<orosmo::anim::AnimatedModel>> modelWithLightmapUvs(Scene &owner,
                                                                                                 const std::filesystem::path &file);
    std::shared_ptr<const orosmo::assets::LoadedObject> preparedObject(Scene &owner, const std::string &name);
    std::shared_ptr<const orosmo::assets::OpenedGroup> preparedGroup(Scene &owner, const std::string &name);
    std::filesystem::path soundPath(const std::string &file) const; // as `playSound` finds it (simple_audio.cpp)
    bool hasClip(const std::filesystem::path &path) const;
    void provideClip(const std::filesystem::path &path, std::shared_ptr<const orosmo::audio::Clip> clip);
    Key debugToolsKey_ = Key::F12;
    bool debugToolsMade_ = false;      // this game made them (the application had none) : it takes them back at detach
    bool debugToolsHooked_ = false;    // names, lines and commands of this game installed on them
    bool debugToolsKeyLogged_ = false; // API-28 : their key pressed while they are off, said once
    void updateDebugTools();           // start of a picture, after `sampleInput`
    void feedDebugTools(double dt);
    void closeDebugTools();
    bool debugToolsTake(bool keyboard) const; // the tools have the keyboard (true) or the mouse (false)

    std::array<Button, kButtons> buttons_{};
    std::array<bool, kKeys> simulated_{};
    bool inFixedStep_ = false;

    // API-29 : by the name of the type (`detail::typeKey`), the same in the executable and the game library ; without RTTI.
    std::shared_ptr<void> &dataSlot(detail::TypeKeyView key);
    std::map<detail::TypeKey, std::shared_ptr<void>, detail::TypeKeyLess> data_;
};

template <class T> T &Scene::data() { return game_->data<T>(); }

template <class View> void Scene::showView(View view)
{
    if (monitor_)
    {
        if (ViewHost *host = overlayHost())
        {
#if defined(OROSMO_CUI_RELOADABLE)
            // API-29 : built by the game library and rebuilt after each version of it, as the view of a scene.
            const bool reloadable = app().game() != nullptr && app().game()->hotReloadable();
            auto shown = reloadable ? host->setRoot(std::move(view)) : host->setLinkedRoot(std::move(view));
#else
            auto shown = host->setLinkedRoot(std::move(view));
#endif
            if (!shown)
                game_->fail("showView: " + shown.error().message);
        }
        return;
    }
    app().setGamepadNavigation(false);
    if (auto shown = app().setView(std::move(view)); !shown)
        game_->fail("showView: " + shown.error().message);
}

template <class W> Background<typename detail::WorkResult<W>::type> Scene::background(W work)
{
    using T = typename detail::WorkResult<W>::type;
    auto box = std::make_shared<detail::WorkBox<T>>();
    std::function<std::string(Loader &)> run = [box, work = std::move(work)](Loader &load) mutable -> std::string
    {
        if constexpr (std::is_void_v<T>)
        {
            if constexpr (detail::takesLoader<W>())
                work(load);
            else
                work();
            box->emplace(true);
        }
        else if constexpr (detail::takesLoader<W>())
            box->emplace(work(load));
        else
            box->emplace(work());
        if constexpr (std::is_same_v<T, Loaded>)
            return (*box)->ok() ? std::string() : (*box)->error();
        else
            return {};
    };
    return Background<T>(startBackground(std::move(run), std::move(box)));
}

template <class T> void Scene::publish(T value) { game_->board_.publish(std::move(value)); }

template <class T> T Scene::read() const { return game_->board_.template read<T>(); }

template <class S> S *Monitor::currentScene() const
{
    return game_->sceneType_ == &Game::kType<S> && game_->scene_ && game_->scene_->started_ ? static_cast<S *>(game_->scene_.get())
                                                                                            : nullptr;
}

} // namespace oro

// A169 : declared in module.hpp.
template <class M> orosmo::core::Result<> orosmo::app::ModuleContext::addMonitor()
{
    static_assert(std::is_base_of_v<oro::Monitor, M>, "addMonitor<M>: M derives from oro::Monitor");
    gameParts_.push_back(
        [&module = *this](oro::Game &game)
        {
            game.startMonitor(oro::Game::monitorType<M>(
                [&module]() -> std::unique_ptr<oro::Monitor>
                {
                    (void)module; // clang : unused by a monitor that does not ask for it
                    if constexpr (std::is_constructible_v<M, ModuleContext &>)
                        return std::make_unique<M>(module);
                    else
                        return std::make_unique<M>();
                }));
        });
    return {};
}

#include <orosmo/app/simple_reload.hpp> // API-29 : `OROSMO_SCENES`, `OROSMO_KEEP`, `projectScenes`
