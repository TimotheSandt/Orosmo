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
// No error to check : a call that fails is logged, and the game stops with the message. Engine side (rules 10 and 13) : no
// exception, no global state. Scenes live in the executable : changing their code needs a rebuild and a restart (the hot
// reloaded logic stays in src/game/).
#pragma once

#include <orosmo/app/application.hpp>
#include <orosmo/app/default_game.hpp>
#include <orosmo/core/math_types.hpp>
#include <orosmo/scene/entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace oro
{

using Entity = orosmo::scene::Entity;
using Vec2 = orosmo::core::Vec2;
using Vec3 = orosmo::core::Vec3;
using Position = orosmo::core::DVec3; // world positions are in double precision (metres)

// ── Colours ──────────────────────────────────────────────────────────────────
struct Color
{
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;

    static const Color white, black, grey, red, green, blue, yellow, orange, purple, brown;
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

class Game;

// ── Scene ────────────────────────────────────────────────────────────────────
class Scene
{
  public:
    Scene() = default;
    Scene(const Scene &) = delete;
    Scene &operator=(const Scene &) = delete;
    virtual ~Scene() = default;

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
    void destroy(Entity entity);
    bool exists(Entity entity) const;
    // Read and write : `position(player).x += 1`. Do not keep the reference : creating or destroying objects moves it.
    Position &position(Entity entity);
    void setScale(Entity entity, Vec3 scale);
    // Absolute rotation, in degrees around X, then Y, then Z.
    void setRotation(Entity entity, Vec3 degrees);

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

    // ── Physics rate ──
    // Steps of `fixedUpdate` per second (1 to 1000) for THIS scene ; the next scene starts again at the rate of the game.
    // Called outside `start`, it takes effect at the next picture. A game that changes rate cannot be replayed.
    void setPhysicsRate(int stepsPerSecond);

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
        app().setGamepadNavigation(true);
    }
    void hideView();

    // Everything else of the engine (models, materials, saving...) : the full application.
    orosmo::app::Application &app();

  private:
    friend class Game;
    Game *game_ = nullptr;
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
        return addScene(std::move(name), [] { return std::unique_ptr<Scene>(std::make_unique<S>()); });
    }
    Game &addScene(std::string name, std::function<std::unique_ptr<Scene>()> make);

    // Before `run` / `attach`.
    // Rate of every scene that does not ask for another (`Scene::setPhysicsRate`) : 60 by default ; 1 to 1000.
    Game &setPhysicsRate(int stepsPerSecond);
    Game &setWindowSize(int width, int height);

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
    void fail(std::string message);
    void applySceneRate(); // never during a step
    Button &button(std::size_t index) noexcept { return buttons_[index]; }
    bool down(std::size_t index) const noexcept { return buttons_[index].down; }
    bool pressed(std::size_t index) const noexcept { return inFixedStep_ ? buttons_[index].latched : buttons_[index].pressed; }
    bool released(std::size_t index) const noexcept { return inFixedStep_ ? buttons_[index].latchedRelease : buttons_[index].released; }

    Entity spawnShape(int kind, const Shape &shape);
    Entity track(Entity entity);

    orosmo::app::ApplicationSettings settings_;
    int argc_ = 0;
    char **argv_ = nullptr;
    int physicsRate_ = 60; // of the game
    int sceneRate_ = 60;   // asked by the current scene
    orosmo::app::Application *app_ = nullptr;

    std::map<std::string, std::function<std::unique_ptr<Scene>()>, std::less<>> factories_;
    std::unique_ptr<Scene> scene_;
    std::string sceneName_;
    std::string nextScene_;
    std::string error_;

    // What the current scene made, destroyed with it.
    std::vector<Entity> entities_;
    struct Meshes;
    std::unique_ptr<Meshes> meshes_;

    std::array<Button, kButtons> buttons_{};
    std::array<bool, kKeys> simulated_{};
    bool inFixedStep_ = false;
    Position nowhere_{0.0}; // what `position` of a missing entity refers to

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
    app().setGamepadNavigation(false);
    if (auto shown = app().setView(std::move(view)); !shown)
        game_->fail("showView: " + shown.error().message);
}

} // namespace oro
