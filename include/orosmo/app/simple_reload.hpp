// Scenes changed while the game runs (API-29) : the scenes and monitors of a project of the simple API live in the game library
// in the debug and dev builds (`bin/<build>/game.so`, `.dll`, `.dylib`), rebuilt and reloaded without closing the program ; the
// final build links them in the executable, as before.
//
// The list of the scenes is written once, in `src/game/scenes.cpp` (compiled into the library) :
//
//     #include "scenes/level.hpp"
//     OROSMO_SCENES(scenes)
//     {
//         scenes.addScene<Level>("level");
//         scenes.addMonitor<Counter>();
//     }
//
// and `main` takes it : `game.addScenes(oro::projectScenes());` (no `addScene<Level>` there : the executable would hold that code).
//
// When : `--reload auto` (a file of src/ saved : rebuilt after one quiet second, then reloaded), `--reload manual` (the default :
// F5, the `reload` command of the debug console, or `make game` run by hand), `--reload off`. In the code : `Game::setHotReload`.
// How : `--reload-scene keep` (the default : the scene goes on with the new code and keeps its values, objects and views) or
// `--reload-scene restart` (`stop`, then `start` with the new code ; `data<T>()` stays). In the code : `Game::setReloadScene`.
//
// To go on with its values, a scene names what it keeps : the new code is built, and these fields are copied by name from the
// old one (`OROSMO_KEEP`). What is not named starts again from its default value. A field whose type changed takes its default
// value (with a message), as one that is new ; a number converts (int to float...). A scene that names nothing, whose class
// changed, or whose shown view points to a field that is not kept or that moved, is restarted (with a message) : never a raw copy
// of memory from one version of the library to the other.
//
//     struct Level : oro::Scene
//     {
//         oro::Entity ball{};
//         float speedY = 0.0f;
//         int bounces = 0;
//         HudState hud; // a struct of its own : it names its fields too (OROSMO_KEEP inside)
//         OROSMO_KEEP(ball, speedY, bounces, hud)
//         ...
//     };
//
// Kept types : bool, integers, floating point, scoped enums, std::string, Vec2/Vec3/Vec4, Position, Quat, Color, Entity, Group,
// Compute, GpuBuffer, GpuImage, Effect (API-42 : the same program, buffer, image or effect of the engine goes on),
// std::atomic, std::vector / std::array / std::optional of those, and structs that have `OROSMO_KEEP` themselves.
// The threads of `every` / `startThread` are stopped by a reload that keeps the values : start them again in `reloaded()`.
#pragma once

#include <orosmo/app/game_api.hpp>
#include <orosmo/app/simple.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace oro
{

// When the scenes are rebuilt and reloaded (debug and dev builds ; nothing in the final build).
enum class HotReload : std::uint8_t
{
    Off,    // never : the program keeps the code it started with
    Manual, // on request : the reload key (F5), the `reload` command of the debug console, or `make game` run by hand
    Auto,   // a file of src/ saved : rebuilt once nothing changed for a second, then reloaded (and on request too)
};

// What becomes of the running scene (and monitors) when their code is reloaded.
enum class ReloadScene : std::uint8_t
{
    KeepState, // the new code goes on with the values named by `OROSMO_KEEP`, the objects, the views ; else restarted
    Restart,   // `stop`, then `start` with the new code (`data<T>()` stays, as for a change of scene)
};

// Counted since the game started.
struct ReloadStats
{
    std::uint32_t builds = 0;                // compilations run by the game (auto, F5, `reload`), finished
    std::uint32_t failedBuilds = 0;          // compilations in error : the old code goes on
    std::uint32_t reloads = 0;               // new versions of the scenes taken
    std::uint32_t failedReloads = 0;         // libraries refused (not loaded, no `OROSMO_SCENES`) : the old code goes on
    std::uint32_t kept = 0;                  // scenes and monitors that went on with their values
    std::uint32_t restarted = 0;             // scenes and monitors started again
    double lastBuildMilliseconds = 0;        // the last compilation
    double lastReloadMilliseconds = 0;       // the last change of code in the game (library taken, scenes switched)
    double lastTotalMilliseconds = 0;        // from the start of the compilation to the new code running (0 : not built by the game)
    std::string lastError{};                 // the last error (compilation, library), empty when the last attempt went well
    std::vector<std::string> lastMessages{}; // what the last reload said about the values (field not found, type changed...)
};

namespace detail
{
struct KeepState; // the values being saved or read back (simple_reload.cpp)
struct Reloading; // the state of the reload in a game (simple_reload.cpp)

template <class T> inline constexpr bool kAlwaysFalse = false;
template <class T> struct IsStdVector : std::false_type
{
};
template <class T, class A> struct IsStdVector<std::vector<T, A>> : std::true_type
{
};
template <class T> struct IsStdArray : std::false_type
{
};
template <class T, std::size_t N> struct IsStdArray<std::array<T, N>> : std::true_type
{
};
template <class T> struct IsStdOptional : std::false_type
{
};
template <class T> struct IsStdOptional<std::optional<T>> : std::true_type
{
};
template <class T> struct IsStdAtomic : std::false_type
{
};
template <class T> struct IsStdAtomic<std::atomic<T>> : std::true_type
{
};
template <class T> struct Numbers : std::integral_constant<std::size_t, 0>
{
};
template <> struct Numbers<orosmo::core::Vec2> : std::integral_constant<std::size_t, 2>
{
};
template <> struct Numbers<orosmo::core::Vec3> : std::integral_constant<std::size_t, 3>
{
};
template <> struct Numbers<orosmo::core::Vec4> : std::integral_constant<std::size_t, 4>
{
};
template <> struct Numbers<orosmo::core::DVec3> : std::integral_constant<std::size_t, 3>
{
};
template <> struct Numbers<orosmo::core::Quat> : std::integral_constant<std::size_t, 4>
{
};
template <> struct Numbers<orosmo::core::DQuat> : std::integral_constant<std::size_t, 4>
{
};

class Keeper; // allocation, layout, the code of each version (simple_reload.cpp)
} // namespace detail

// The values a scene (or a struct it holds) names with `OROSMO_KEEP` : saved from the old code, read back by the new one.
class Keep
{
  public:
    Keep(const Keep &) = delete;
    Keep &operator=(const Keep &) = delete;

    // One field, by its name : `keep.field("ball", ball)`.
    template <class T> Keep &field(std::string_view name, T &value)
    {
        top(name, std::addressof(value), detail::typeSignature<T>(), sizeof(T));
        one(name, value);
        return *this;
    }
    // Several, the names in one text separated by commas (what `OROSMO_KEEP` writes) : `keep.fields("a, b", a, b)`.
    template <class... T> Keep &fields(std::string_view names, T &...values)
    {
        std::size_t at = 0;
        (field(nextName(names, at), values), ...);
        return *this;
    }

  private:
    friend class detail::Keeper;
    friend class SceneList;
    explicit Keep(detail::KeepState &state) noexcept : state_(&state) {}

    static std::string_view nextName(std::string_view names, std::size_t &at) noexcept
    {
        const std::size_t end = names.find(',', at);
        std::string_view name = names.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
        at = end == std::string_view::npos ? names.size() : end + 1;
        while (!name.empty() && (name.front() == ' ' || name.front() == '\t' || name.front() == '\n'))
            name.remove_prefix(1);
        while (!name.empty() && (name.back() == ' ' || name.back() == '\t' || name.back() == '\n'))
            name.remove_suffix(1);
        return name;
    }

    template <class T> void one(std::string_view name, T &value);

    // Engine side (simple_reload.cpp). `io` : saved when saving ; read back otherwise, true when the old code had a value of that
    // name of a kind that converts (else a message, and the value stays as the new code made it).
    bool saving() const noexcept;
    void setBase(const void *object) noexcept; // the start of the object : where each field is, to compare two versions
    void top(std::string_view name, const void *address, const char *type, std::size_t size);
    bool io(std::string_view name, bool &value);
    bool io(std::string_view name, std::int64_t &value);
    bool io(std::string_view name, std::uint64_t &value);
    bool io(std::string_view name, double &value);
    bool io(std::string_view name, std::string &value);
    bool io(std::string_view name, double *numbers, std::size_t count);
    bool io(std::string_view name, Entity &value);
    bool io(std::string_view name, Group &value);
    bool io(std::string_view name, Compute &value); // API-42
    bool io(std::string_view name, GpuBuffer &value);
    bool io(std::string_view name, GpuImage &value);
    bool io(std::string_view name, Effect &value);
    // A list (vector, array, optional) : `count` given when saving, read back otherwise ; its items have empty names.
    bool beginList(std::string_view name, std::size_t &count);
    void endList();
    bool beginStruct(std::string_view name, const char *type);
    void endStruct();
    void outOfRange(std::string_view name); // a number read back does not fit the new type

    detail::KeepState *state_;
};

namespace detail
{
// `std::in_range` refuses the character types (char, wchar_t, char8_t...) : the standard integer of the same size and sign.
template <class T> using StandardInteger = std::conditional_t<std::is_signed_v<T>, std::make_signed_t<T>, std::make_unsigned_t<T>>;
template <class T, class V> constexpr bool fitsIn(V v) noexcept { return std::in_range<StandardInteger<T>>(v); }
} // namespace detail

template <class T> void Keep::one(std::string_view name, T &value)
{
    if constexpr (std::is_const_v<T>)
        static_assert(detail::kAlwaysFalse<T>, "OROSMO_KEEP: a const field cannot be read back");
    else if constexpr (std::is_same_v<T, bool>)
    {
        bool v = value;
        if (io(name, v) && !saving())
            value = v;
    }
    else if constexpr (std::is_enum_v<T>)
    {
        static_assert(std::is_scoped_enum_v<T>, "OROSMO_KEEP: only scoped enums (enum class) are kept");
        using U = std::underlying_type_t<T>;
        if constexpr (std::is_signed_v<U>)
        {
            std::int64_t v = static_cast<std::int64_t>(value);
            if (io(name, v) && !saving())
            {
                if (detail::fitsIn<U>(v))
                    value = static_cast<T>(static_cast<U>(v));
                else
                    outOfRange(name);
            }
        }
        else
        {
            std::uint64_t v = static_cast<std::uint64_t>(value);
            if (io(name, v) && !saving())
            {
                if (detail::fitsIn<U>(v))
                    value = static_cast<T>(static_cast<U>(v));
                else
                    outOfRange(name);
            }
        }
    }
    else if constexpr (std::is_integral_v<T> && std::is_signed_v<T>)
    {
        std::int64_t v = value;
        if (io(name, v) && !saving())
        {
            if (detail::fitsIn<T>(v))
                value = static_cast<T>(v);
            else
                outOfRange(name);
        }
    }
    else if constexpr (std::is_integral_v<T>)
    {
        std::uint64_t v = value;
        if (io(name, v) && !saving())
        {
            if (detail::fitsIn<T>(v))
                value = static_cast<T>(v);
            else
                outOfRange(name);
        }
    }
    else if constexpr (std::is_floating_point_v<T>)
    {
        double v = static_cast<double>(value);
        if (io(name, v) && !saving())
            value = static_cast<T>(v);
    }
    else if constexpr (std::is_same_v<T, std::string>)
        (void)io(name, value);
    else if constexpr (detail::IsStdAtomic<T>::value)
    {
        // Read and written whole : the threads of the scene are stopped while it is saved and read back.
        auto plain = value.load();
        one(name, plain);
        if (!saving())
            value.store(plain);
    }
    else if constexpr (detail::Numbers<T>::value > 0)
    {
        constexpr std::size_t n = detail::Numbers<T>::value;
        std::array<double, n> numbers{};
        for (std::size_t i = 0; i < n; ++i)
            numbers[i] = static_cast<double>(value[static_cast<typename T::length_type>(i)]);
        if (io(name, numbers.data(), n) && !saving())
            for (std::size_t i = 0; i < n; ++i)
                value[static_cast<typename T::length_type>(i)] = static_cast<typename T::value_type>(numbers[i]);
    }
    else if constexpr (std::is_same_v<T, Color>)
    {
        std::array<double, 4> numbers{value.r, value.g, value.b, value.a};
        if (io(name, numbers.data(), 4) && !saving())
            value = Color{static_cast<float>(numbers[0]), static_cast<float>(numbers[1]), static_cast<float>(numbers[2]),
                          static_cast<float>(numbers[3])};
    }
    else if constexpr (std::is_same_v<T, Entity> || std::is_same_v<T, Group> || std::is_same_v<T, Compute> ||
                       std::is_same_v<T, GpuBuffer> || std::is_same_v<T, GpuImage> || std::is_same_v<T, Effect>)
        (void)io(name, value);
    else if constexpr (detail::IsStdVector<T>::value)
    {
        static_assert(std::is_default_constructible_v<typename T::value_type>,
                      "OROSMO_KEEP: the items of a vector must have a default value");
        std::size_t count = value.size();
        if (!beginList(name, count))
            return;
        if (saving())
            for (auto &item : value)
                one(std::string_view{}, item);
        else
        {
            // Item by item, not `resize` : GCC 13 at -O2 sees a write into a region of size 0 in `resize` of a
            // `std::vector<char>` (-Wstringop-overflow, false positive).
            T fresh;
            fresh.reserve(count);
            for (std::size_t i = 0; i < count; ++i)
            {
                typename T::value_type item{};
                one(std::string_view{}, item);
                fresh.push_back(std::move(item));
            }
            value = std::move(fresh);
        }
        endList();
    }
    else if constexpr (detail::IsStdArray<T>::value)
    {
        std::size_t count = value.size();
        if (!beginList(name, count))
            return;
        for (std::size_t i = 0; i < value.size() && i < count; ++i)
            one(std::string_view{}, value[i]);
        endList();
    }
    else if constexpr (detail::IsStdOptional<T>::value)
    {
        static_assert(std::is_default_constructible_v<typename T::value_type>, "OROSMO_KEEP: an optional must have a default value");
        std::size_t count = value.has_value() ? 1 : 0;
        if (!beginList(name, count))
            return;
        if (!saving())
        {
            value.reset();
            if (count > 0)
                value.emplace();
        }
        if (value)
            one(std::string_view{}, *value);
        endList();
    }
    else if constexpr (requires(T &t, Keep &k) { t.keep(k); })
    {
        if (beginStruct(name, detail::typeSignature<T>()))
        {
            value.keep(*this);
            endStruct();
        }
    }
    else
        static_assert(detail::kAlwaysFalse<T>, "OROSMO_KEEP: this type is not kept (see orosmo/app/simple_reload.hpp ; a struct of "
                                               "your own names its fields with OROSMO_KEEP)");
}

namespace detail
{
// What the code of one version of the library says about a scene or monitor type (data and pointers to its code).
struct SceneCode
{
    std::string name{}; // empty : a monitor
    bool monitor = false;
    Scene *(*construct)(void *at) = nullptr; // builds one in the given place (`Scene::operator new` gave it)
    void *(*start)(Scene *scene) = nullptr;  // where the whole object begins (its `Scene` part may be further in)
    std::size_t size = 0;
    std::size_t align = 0;
    void (*keep)(Scene &scene, Keep &keep) = nullptr; // null : names nothing (`OROSMO_KEEP`)
    std::string type{};                               // `typeSignature<S>`
    const void *typeKey = nullptr;                    // `Monitor::currentScene<S>`
    Actions actions{};
    Sounds sounds{};
    Preload preload{};
};

// A compilation of the game library (debug and dev builds : simple_reload_dev.cpp, `projectScenes`).
struct SceneBuilder
{
    virtual ~SceneBuilder() = default;
    // The files watched : none (`Off`), the `.cui` views (`Manual`, as without API-29), every source of src/ (`Auto`).
    virtual void watch(HotReload mode) = 0;
    virtual void request() = 0; // build as soon as possible
    virtual bool building() const noexcept = 0;
    struct Outcome
    {
        bool ok = false;
        std::string summary; // the lines of the errors
        std::string output;
        double milliseconds = 0.0;
    };
    // One picture : files seen, quiet time, compilation started or finished (a finished one is given once).
    virtual std::optional<Outcome> poll() = 0;
};
// simple_reload_dev.cpp, reached through `projectScenes` in the debug and dev builds only : `make game BUILD_TYPE=<build>` run in
// the project of the program (`<project>/bin/<build>/<program>`), its `src/` watched ; null without a Makefile there.
std::unique_ptr<SceneBuilder> makeProjectBuilder();
// The game library of `settings` loaded again with or without watching its file (`HotReload::Off` at the start : not watched).
void watchProjectLibrary(orosmo::app::ApplicationSettings &settings, bool watch);
bool scenesInit(orosmo::app::GameContext *context); // the `init` of a library made by `OROSMO_SCENES` : nothing to register
} // namespace detail

// The scenes and monitors of a project, listed by `OROSMO_SCENES` (src/game/scenes.cpp).
class SceneList
{
  public:
    template <class S> SceneList &addScene(std::string name)
    {
        static_assert(std::is_base_of_v<Scene, S> && !std::is_base_of_v<Monitor, S>, "addScene: S must derive from oro::Scene");
        entries_.push_back(codeOf<S>(std::move(name), false));
        return *this;
    }
    template <class M> SceneList &addMonitor()
    {
        static_assert(std::is_base_of_v<Monitor, M>, "addMonitor: M must derive from oro::Monitor");
        entries_.push_back(codeOf<M>({}, true));
        return *this;
    }

  private:
    friend class Game;
    friend class detail::Keeper;
    template <class S> static detail::SceneCode codeOf(std::string name, bool monitor)
    {
        static_assert(std::is_default_constructible_v<S>, "a scene is built without arguments");
        detail::SceneCode code;
        code.name = std::move(name);
        code.monitor = monitor;
        code.construct = [](void *at) -> Scene * { return ::new (at) S(); };
        code.start = [](Scene *scene) -> void * { return static_cast<S *>(scene); };
        code.size = sizeof(S);
        code.align = alignof(S);
        if constexpr (requires(S &s, Keep &k) { s.keep(k); })
            code.keep = [](Scene &scene, Keep &keep)
            {
                S &self = static_cast<S &>(scene);
                keep.setBase(std::addressof(self));
                self.keep(keep);
            };
        code.type = detail::typeSignature<S>();
        code.typeKey = &Game::kType<S>;
        code.actions = Game::declaredActions<S>();
        code.sounds = Game::declaredSounds<S>();
        code.preload = Game::declaredPreload<S>();
        return code;
    }
    std::vector<detail::SceneCode> entries_;
};

// Where `main` takes the scenes from : `game.addScenes(oro::projectScenes())`.
struct ProjectScenes
{
    void (*linked)(SceneList &list) = nullptr; // the final build : the list linked in the executable
    bool fromLibrary = false;                  // debug and dev : the list of each version of the game library
    // Debug and dev : what rebuilds the library (`make game`) ; how the library is watched. Empty : rebuilt by hand only.
    std::function<std::unique_ptr<detail::SceneBuilder>()> builder{};
    void (*watchLibrary)(orosmo::app::ApplicationSettings &settings, bool watch) = nullptr;
};

} // namespace oro

// The list, in the game library (debug, dev) or in the executable (final build) : `OROSMO_SCENES(scenes) { scenes.addScene... }`.
// It gives the library its `orosmoGameApi` too (nothing to register) : a library that already has one (game logic of its own)
// writes `OROSMO_GAME_EXPORT void orosmoScenes(oro::SceneList &scenes)` instead.
OROSMO_GAME_EXPORT void orosmoScenes(oro::SceneList &scenes);

#define OROSMO_SCENES(list)                                                                                                                \
    OROSMO_GAME_EXPORT const OrosmoGameApi *orosmoGameApi()                                                                                \
    {                                                                                                                                      \
        static constexpr OrosmoGameApi kOrosmoScenesApi{                                                                                   \
            orosmo::app::kGameAbiVersion, "scenes", &oro::detail::scenesInit, nullptr, nullptr, nullptr};                                  \
        return &kOrosmoScenesApi;                                                                                                          \
    }                                                                                                                                      \
    OROSMO_GAME_EXPORT void orosmoScenes(oro::SceneList &list)

// The fields a scene (or a struct of it) keeps when its code is reloaded : `OROSMO_KEEP(ball, speedY, bounces)`.
#define OROSMO_KEEP(...)                                                                                                                   \
    void keep(oro::Keep &orosmoKeep) { orosmoKeep.fields(#__VA_ARGS__, __VA_ARGS__); }

namespace oro
{
// `game.addScenes(oro::projectScenes())` : the list of `OROSMO_SCENES`, linked (final build : `OROSMO_GAME_STATIC`) or taken from
// each version of the game library (debug, dev). To include from `main` only (it depends on the options of that file).
inline ProjectScenes projectScenes()
{
#if defined(OROSMO_GAME_STATIC)
    return ProjectScenes{.linked = &orosmoScenes};
#else
    return ProjectScenes{.fromLibrary = true, .builder = &detail::makeProjectBuilder, .watchLibrary = &detail::watchProjectLibrary};
#endif
}
} // namespace oro
