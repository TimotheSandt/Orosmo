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
//
// Alongside the scenes, for the whole game (added in main, started by `run`) :
//   - `Service` : its own thread, never touches a scene ; talks through `publish` / `read` (autosave, network...) ;
//   - `Monitor` : runs after the scene at each picture, sees it, and shows an interface above everything (counter, console...).
//
// No error to check : a call that fails is logged, and the game stops with the message. Engine side (rules 10 and 13) : no
// exception, no global state. Scenes live in the executable : changing their code needs a rebuild and a restart (the hot
// reloaded logic stays in src/game/).
#pragma once

#include <orosmo/app/application.hpp>
#include <orosmo/app/default_game.hpp>
#include <orosmo/app/simple_audio.hpp>
#include <orosmo/core/math_types.hpp>
#include <orosmo/scene/entity.hpp>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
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
}
namespace orosmo::core
{
class TaskSystem;
}
namespace orosmo::ui
{
class FrameHistory;
}

namespace oro
{

using ViewHost = orosmo::app::ViewHost;
using Entity = orosmo::scene::Entity;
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

// A shape to create : `cube({.position = {0, 1, 0}, .color = Color::red})`.
struct Shape
{
    Vec3 position{0.0f};
    Vec3 size{1.0f}; // full size (metres) ; a plane uses x and z
    Color color = Color::white;
    // An image (PNG, JPEG, KTX2) laid on the shape ; `color` tints it. Relative paths : from the program, then its resources.
    std::string texture{}; // a default initializer : `{.color = ...}` alone must not warn
};

// A model to place : `model("hero.glb", {.position = {0, 0, 0}})`.
struct ModelDesc
{
    Vec3 position{0.0f};
    Vec3 scale{1.0f};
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

// The shadow of one object : `Dedicated` gives it its own picture, framed on it : much sharper, for what matters.
enum class Shadow : std::uint8_t
{
    Ordinary,
    Dedicated,
};
// Ready-made settings, `setShadowImportance` : Hero has a dedicated shadow ; Minor casts none beyond 15 m of the camera.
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

enum class ShadowQuality : std::uint8_t
{
    Low,    // short range, small pictures of the shadows : weak machines
    Medium,
    High,   // the defaults of the engine
};

// ── Input ────────────────────────────────────────────────────────────────────
enum class Key : std::uint8_t
{
    A, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    Num0, Num1, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    Left, Right, Up, Down,
    Space, Enter, Escape, Tab, Backspace,
    Shift, Control, Alt, // either side of the keyboard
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
    A, B, X, Y, LB, RB, Back, Start, Guide, LeftStick, RightStick, Up, Right, Down, Left,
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
// then asks `started("jump")`, `active("jump")`, `ended("jump")`, `value("move")`. Actions common to all scenes :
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
    constexpr Input(Mouse button)
        : index_(button < Mouse::kCount ? kKeys + static_cast<std::size_t>(button) : kNone)
    {
    }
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
        bool latched = false; // started, not yet seen by a fixed step
        bool latchedRelease = false;
        bool fresh = true; // declared, never sampled : what is already held did not just start
    };
    std::map<std::string, Action, std::less<>> actions_;
};

class Game;
class Monitor;
class Actions;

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
    };
    std::vector<std::unique_ptr<Worker>> workers_;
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
            values_[&kKey<T>].swap(stored);
        }
        // `stored` holds the previous value : destroyed here, its destructor may use the board.
    }
    // The last value published, or `T{}` if none was.
    template <class T> T read() const
    {
        std::shared_ptr<const void> stored;
        {
            const std::lock_guard lock(mutex_);
            if (const auto found = values_.find(&kKey<T>); found != values_.end())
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
        std::uint64_t starts = 0; // since the beginning of the game
    };
    using ActionsSeen = std::map<std::string, ActionSeen, std::less<>>;
    void setActions(const ActionsSeen &actions);
    ActionsSeen actions() const;

  private:
    template <class T> static inline const char kKey = 0;
    mutable std::mutex mutex_;
    std::map<const void *, std::shared_ptr<const void>> values_;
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
    // Actions of the game and of the current scene. `started` : began since the previous `update` of this service, however
    // short. An unknown name is simply false (another scene may declare it).
    bool active(std::string_view action) const;
    bool started(std::string_view action) const;

  private:
    friend class Game;
    Board *board_ = nullptr;
    std::atomic<float> interval_{0.1f};
    Board::ActionsSeen seen_;     // taken before each `update`
    Board::ActionsSeen previous_; // and the one before
};

// Picture rate, measured by the engine (zero without a window, except `low1`).
struct FrameStats
{
    double fps = 0.0;          // last picture
    double average = 0.0;      // pictures per second
    double min = 0.0;
    double max = 0.0;
    double milliseconds = 0.0; // duration of the last picture
    double low1 = 0.0;         // pictures per second of the slowest 1 % : stutters
};

// ── Scene ────────────────────────────────────────────────────────────────────
class Scene
{
  public:
    Scene();
    Scene(const Scene &) = delete;
    Scene &operator=(const Scene &) = delete;
    virtual ~Scene();

    // Once, when the scene is entered : create objects, lights, the camera. Not in the constructor.
    virtual void start() {}
    // Every picture ; `dt` : seconds since the previous one. Camera, effects, interface.
    virtual void update([[maybe_unused]] float dt) {}
    // At the physics rate (60 per second by default), whatever the display does : movement, collisions, rules.
    virtual void fixedUpdate([[maybe_unused]] float dt) {}
    // Once, before the scene is destroyed (change of scene, end of the game).
    virtual void stop() {}

  protected:
    // ── Objects ──
    Entity cube(const Shape &shape = {});
    Entity sphere(const Shape &shape = {});
    Entity plane(const Shape &shape = {}); // horizontal (ground)
    // A glTF model (.gltf, .glb) with its textures and animations. Each call makes its own, animated on its own.
    Entity model(const std::string &path, const ModelDesc &desc = {});
    Entity model(orosmo::assets::Model data, const ModelDesc &desc = {}); // built or loaded by the program
    // Plays the animation `clip` of a model ; false (and logged) if it has none of that name.
    bool play(Entity model, const std::string &clip, bool loop = true, float speed = 1.0f);
    std::vector<std::string> animations(Entity model); // names of its clips
    // A model (`model()`) drawn with simpler meshes far from the camera ; distances grow from one level to the next, `{}`
    // removes them. Each object loads its own levels. A level plays the clips of the same names. False (and logged) when refused.
    bool setLod(Entity model, std::vector<DetailLevel> levels);
    // With what hangs on it (`app().world().setParent`), and what the engine keeps for each of them.
    void destroy(Entity entity);
    bool exists(Entity entity) const;
    // Read and write : `position(player).x += 1`. Do not keep the reference : creating or destroying objects moves it.
    Position &position(Entity entity);
    // Read only : a copy, nothing is marked as moved. Several threads may read while none writes.
    Position positionOf(Entity entity) const;
    // Moves and places the object at once (if an object it is attached to has not been recomputed yet, with it, later). `position()` and `setPosition` may be used by several threads for DIFFERENT objects,
    // in a loop the picture waits for (`parallelFor` in `update` / `fixedUpdate`), with nothing created or destroyed meanwhile.
    // Never from a thread that runs on its own (`every`, `startThread`, `Service`) : the picture reads while it would write.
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
    bool visibleOf(Entity entity) const;

    // ── Lights and camera ──
    // `direction` : where the light goes (from the sun to the ground).
    Entity sunLight(Vec3 direction, Color color = Color::white, float intensity = 0.85f);
    Entity pointLight(Vec3 position, Color color = Color::white, float intensity = 1.0f, float range = 10.0f);
    Entity ambientLight(float intensity, Color color = Color::white);
    void placeCamera(Vec3 position, Vec3 lookingAt);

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
    // `code` runs again and again on its own thread, `seconds` apart.
    void every(float seconds, std::function<void()> code);

    // ── Parallel loops the picture waits for (call them from `update` or `fixedUpdate`) ──
    // `fn(i)` for i in [0, count) on the threads of the game and this one ; returns when all is done. `fn` may use `position`,
    // `setPosition` and `positionOf` for DIFFERENT objects, none of them an ancestor of another of the loop ; nothing is created or destroyed meanwhile ; what it shares
    // between elements is yours to protect (`std::atomic`).
    // Small batches taken one after the other : right when elements cost differently. `grain` : elements per batch (0 : chosen,
    // and fewer than 8 elements are done on the spot).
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
    const std::string &sceneName() const; // name of the current scene

    // ── Shadows (with `game.enableShadows()` ; without, these do nothing) ──
    void setCastShadows(Entity shape, bool casts); // cubes and spheres cast by default, planes do not
    // A shape that does not move : lights with cached shadows draw its shadow once and keep it.
    void setStatic(Entity shape, bool fixed = true);
    void setShadowCached(Entity light, bool cached = true); // only what moves is redrawn each picture
    // At most that many pixels a side (a power of two, 64 at least) ; 0 : the one of the quality.
    void setShadowResolution(Entity light, std::uint32_t pixels);
    // `setShadowResolution(sun, {.fixed = 4096, .moving = 1024})`. Reduced when the shadows would not all fit.
    void setShadowResolution(Entity light, ShadowResolution pixels);
    void setShadowPriority(Entity light, int priority);          // higher : served first when there is no room for all
    // Beyond this distance from the camera the shape or model casts no shadow (0 : no limit). With an object, its own limit,
    // which wins over the one of the scene.
    void setShadowMaxDistance(Entity object, float metres);
    void setShadowMaxDistance(float metres); // every object of this scene without its own
    // The shadow of the sun for this shape or model. No limit of number (a warning beyond 8) ; when there is no room left,
    // the object keeps the ordinary shadow.
    void setShadow(Entity object, Shadow shadow);
    // Hero : dedicated, no distance of its own. Normal : ordinary, no distance of its own. Minor : ordinary, none beyond 15 m.
    // `setShadow` and `setShadowMaxDistance` called afterwards win.
    void setShadowImportance(Entity object, ShadowImportance importance);
    // The shadow of a shape or model is cast by a simpler mesh far from the camera (closer than the first distance : by what
    // is drawn). Same rules as `setLod`, independent of it.
    bool setShadowLod(Entity object, std::vector<DetailLevel> levels);

    // ── Sound (simple_audio.hpp) ──
    // Files : WAV, MP3, FLAC, OGG ; relative paths from the program, then its resources. A change of scene stops everything.
    // A file that cannot be played stops the game with its name. `Sound` may be kept or ignored.
    Sound playSound(const std::string &file, const SoundOptions &options = {}); // not placed : heard the same everywhere
    Sound playSoundAt(const std::string &file, Position where, const SoundOptions &options = {});
    // From the object, which it follows. What happens when the object is destroyed : `setSoundsAfterDestroy`.
    Sound playSoundOn(const std::string &file, Entity object, const SoundOptions &options = {});
    Sound playMusic(const std::string &file, const SoundOptions &options = {}); // not placed, loops, mix `Music`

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
    // In `fixedUpdate`, a start or an end is seen by exactly one step. An unknown name stops the game in debug and dev builds ;
    // a final build logs it once and goes on (the action never happens).
    bool started(std::string_view action) const;
    bool active(std::string_view action) const;
    bool ended(std::string_view action) const;
    float value(std::string_view action) const; // axis : -1 to 1 ; button action : 0 or 1
    // Changes the keys at run time (an options menu) : the scene's action if it has this name, else the common one.
    void bind(const std::string &action, std::initializer_list<Input> inputs);

    // ── Game flow ──
    // Takes effect at the start of the next picture (never in the middle of this scene's code).
    void changeScene(std::string name);
    void quit();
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
    struct Owned; // objects and meshes this scene made, destroyed with it
    bool setDetails(Entity object, std::vector<DetailLevel> levels, bool shadow);
    float &shadowDistance(Entity object); // its own limit : negative for none of its own
    void dropDetails(Entity object); // frees the levels of a destroyed object
    void forget(Entity gone);        // frees what this scene keeps about a destroyed object

    ViewHost *overlayHost(); // the layer of a monitor, above the view of the scene
    // False on a thread that runs on its own (`every`, `startThread`, `Service`) : `call` is reported and must do nothing.
    bool allowedHere(const char *call) const;

    Game *game_ = nullptr;
    bool monitor_ = false;
    ViewHost *overlay_ = nullptr;
    std::uint64_t serial_ = 0; // which scene a request of `onMainThread` came from
    std::unique_ptr<Owned> owned_;
    Actions actions_;
    Workers threads_;
};

// ── Monitor ──────────────────────────────────────────────────────────────────
// A scene that is never left : it runs after the current one (`update`, `fixedUpdate`), for the whole game. Everything a scene
// can do, it can do ; what it creates stays when the scene changes. Its `showView` draws ABOVE the view of the scene (display
// only : no click yet). Long work belongs in a `Service` or a thread : a monitor holds up the picture.
class Monitor : public Scene
{
  protected:
    Monitor() { monitor_ = true; }
    // The current scene (null between two scenes) ; the template gives it only if it is of that type.
    Scene *currentScene() const;
    template <class S> S *currentScene() const;
};

// ── Game ─────────────────────────────────────────────────────────────────────
class Game
{
  public:
    // `argc` / `argv` give the command line options (--help lists them).
    explicit Game(std::string title, int argc = 0, char **argv = nullptr)
        : Game(simpleSettings(std::move(title)), argc, argv)
    {
    }
    explicit Game(orosmo::app::ApplicationSettings settings, int argc = 0, char **argv = nullptr);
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
        return addScene(std::move(name), [] { return std::unique_ptr<Scene>(std::make_unique<S>()); }, &kType<S>, declaredActions<S>());
    }
    Game &addScene(std::string name, std::function<std::unique_ptr<Scene>()> make, const void *type = nullptr, Actions actions = {});

    // Actions common to every scene.
    Actions &actions() noexcept { return actions_; }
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
        monitorFactories_.push_back({[] { return std::unique_ptr<Monitor>(std::make_unique<M>()); }, declaredActions<M>()});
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
    // The sun (`sunLight`) casts shadows : cubes and spheres cast them, every shape receives them.
    Game &enableShadows(ShadowQuality quality = ShadowQuality::High);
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

    // Runs the game from `firstScene` until `quit` or the window closes. Returns the exit code for `main`.
    int run(const std::string &firstScene);

    // For tests and for programs that drive their own loop : installs the game on an application (which must outlive the frames),
    // starts `firstScene`. `detach` stops the scene ; call it before destroying the application.
    orosmo::core::Result<> attach(orosmo::app::Application &application, const std::string &firstScene);
    void detach();
    const orosmo::app::ApplicationSettings &settings() const noexcept { return settings_; }
    const std::string &sceneName() const noexcept { return sceneName_; }
    Scene *scene() noexcept { return scene_.get(); }
    // Same objects as `Scene::data<T>()` (to set them before `run`).
    template <class T> T &data()
    {
        auto &slot = data_[&kDataKey<T>];
        if (!slot)
            slot = std::make_shared<T>();
        return *static_cast<T *>(slot.get());
    }
    // Empty while all is well ; else the first failure (the game is quitting).
    const std::string &error() const noexcept { return error_; }
    // Holds a key down (or lets it go) as if the player did, from the next picture on.
    void simulateKey(Key key, bool down) noexcept;

  private:
    friend class Scene;
    friend class Monitor;

    // Sound (simple_audio.cpp).
    friend class Sound;
    friend struct detail::SoundState;
    bool allowedOnThread(const char *call); // false : refused and reported (simple.cpp)
    Sound startSound(Scene &owner, const std::string &file, const SoundOptions &options, const Position *where, const Entity *object,
                     bool music);
    void noteShape(Entity shape, Vec3 halfExtents); // the size of an obstacle
    void updateAudio(float dt);                     // places, obstacles, destroyed objects ; without a device, time goes by
    void stopAllSounds();                           // change of scene
    void closeAudio();                              // detach
    std::shared_ptr<detail::SoundState> sounds_;
    void initAudio();
    void releaseAudio(); // end of the game : device and thread stopped, the `Sound`s still held do nothing
    std::vector<Sound> soundsMatching(const char *call, const std::string_view *category, const Mix *mix, const Entity *object);

    template <class S> static inline const char kType = 0;
    template <class S> static Actions declaredActions()
    {
        Actions actions;
        if constexpr (requires { S::actions(actions); })
            S::actions(actions);
        return actions;
    }
    struct SceneType
    {
        std::function<std::unique_ptr<Scene>()> make;
        const void *type = nullptr;
        Actions actions;
    };
    struct MonitorType
    {
        std::function<std::unique_ptr<Monitor>()> make;
        Actions actions;
    };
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
    void switchScene();
    void stopScene();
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

    Entity spawnShape(Scene &owner, int kind, const Shape &shape);
    Entity spawnTextured(Scene &owner, int kind, const Shape &shape);
    Entity track(Scene &owner, Entity entity);

    orosmo::app::ApplicationSettings settings_;
    int argc_ = 0;
    char **argv_ = nullptr;
    ShadowQuality shadowQuality_ = ShadowQuality::High;
    bool shadowQualityAsked_ = false; // `enableShadows` was called
    float shadowMaxDistance_ = 0.0f;
    void applyShadowDistances(Scene &scene);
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
    Workers serviceThreads_; // last : stopped first, before what the services use

    std::array<Button, kButtons> buttons_{};
    std::array<bool, kKeys> simulated_{};
    bool inFixedStep_ = false;

    // One address per type, without RTTI (docs/03 §7) : `data<T>()` may be called at every physics step.
    template <class T> static inline const char kDataKey = 0;
    std::map<const void *, std::shared_ptr<void>> data_;
};

template <class T> T &Scene::data()
{
    return game_->data<T>();
}

template <class View> void Scene::showView(View view)
{
    if (monitor_)
    {
        if (ViewHost *host = overlayHost())
            if (auto shown = host->setLinkedRoot(std::move(view)); !shown)
                game_->fail("showView: " + shown.error().message);
        return;
    }
    app().setGamepadNavigation(false);
    if (auto shown = app().setView(std::move(view)); !shown)
        game_->fail("showView: " + shown.error().message);
}

template <class T> void Scene::publish(T value)
{
    game_->board_.publish(std::move(value));
}

template <class T> T Scene::read() const
{
    return game_->board_.template read<T>();
}

template <class S> S *Monitor::currentScene() const
{
    return game_->sceneType_ == &Game::kType<S> ? static_cast<S *>(game_->scene_.get()) : nullptr;
}

} // namespace oro
