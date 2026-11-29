// Simple game API (`oro::Game`, `oro::Scene`) over `app::Application`.
#include <orosmo/app/simple.hpp>

#include <orosmo/app/render_components.hpp>
#include <orosmo/app/scene_render_system.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/core/math.hpp>
#include <orosmo/platform/gamepad.hpp>
#include <orosmo/platform/input_manager.hpp>
#include <orosmo/platform/window.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/scene/world.hpp>
#include <orosmo/sim/simulation.hpp>
#include <orosmo/ui/ui.hpp>

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>

namespace oro
{

namespace app = orosmo::app;
namespace pf = orosmo::platform;
namespace rd = orosmo::renderer;
namespace scn = orosmo::scene;

// Meshes of the current scene : identical shapes share one mesh.
struct Game::Meshes
{
    using Key = std::tuple<int, float, float, float, float, float, float, float>;
    std::map<Key, orosmo::core::Handle<rd::Mesh>> byShape;
};

namespace
{
constexpr float kDeadZone = 0.2f;
constexpr int kCube = 0, kSphere = 1, kPlane = 2;
const char *const kFixedSystem = "oro.fixedUpdate";

int clampRate(int stepsPerSecond) { return std::clamp(stepsPerSecond, 1, 1000); }
std::chrono::nanoseconds stepOf(int rate) { return std::chrono::nanoseconds(1'000'000'000LL / rate); }
// A slow picture may owe several steps : up to 100 ms of them are played, the rest is dropped.
int maxStepsOf(int rate) { return std::max(8, rate / 10); }

std::array<pf::KeyButton, 2> platformKeys(Key key)
{
    using K = pf::KeyButton;
    const auto one = [](K k) { return std::array<K, 2>{k, k}; };
    const auto from = [&](K first, Key base)
    { return one(static_cast<K>(static_cast<int>(first) + static_cast<int>(key) - static_cast<int>(base))); };
    if (key <= Key::Z)
        return from(K::kA, Key::A);
    if (key <= Key::Num9)
        return from(K::kNum0, Key::Num0);
    if (key <= Key::F12)
        return from(K::kF1, Key::F1);
    switch (key)
    {
    case Key::Left: return one(K::kLeft);
    case Key::Right: return one(K::kRight);
    case Key::Up: return one(K::kUp);
    case Key::Down: return one(K::kDown);
    case Key::Space: return one(K::kSpace);
    case Key::Enter: return one(K::kEnter);
    case Key::Escape: return one(K::kEscape);
    case Key::Tab: return one(K::kTab);
    case Key::Backspace: return one(K::kBackspace);
    case Key::Shift: return {K::kLeftShift, K::kRightShift};
    case Key::Control: return {K::kLeftControl, K::kRightControl};
    default: return {K::kLeftAlt, K::kRightAlt};
    }
}

pf::MouseButton platformMouse(Mouse button)
{
    switch (button)
    {
    case Mouse::Right: return pf::MouseButton::kRight;
    case Mouse::Middle: return pf::MouseButton::kMiddle;
    default: return pf::MouseButton::kLeft;
    }
}

Vec2 deadZoned(float x, float y)
{
    return {std::abs(x) > kDeadZone ? x : 0.0f, std::abs(y) > kDeadZone ? y : 0.0f};
}

scn::Transform at(const Vec3 &position)
{
    scn::Transform transform;
    transform.position = Position(position);
    return transform;
}
} // namespace

// ── Game ─────────────────────────────────────────────────────────────────────

Game::Game(app::ApplicationSettings settings, int argc, char **argv)
    : settings_(std::move(settings)), argc_(argc), argv_(argv), meshes_(std::make_unique<Meshes>())
{
}

Game::~Game() = default; // `app_` may already be gone : nothing of it is touched here

Game &Game::addScene(std::string name, std::function<std::unique_ptr<Scene>()> make)
{
    factories_[std::move(name)] = std::move(make);
    return *this;
}

Game &Game::setPhysicsRate(int stepsPerSecond)
{
    physicsRate_ = clampRate(stepsPerSecond);
    sceneRate_ = physicsRate_;
    settings_.simulation.step = stepOf(physicsRate_);
    settings_.simulation.maxStepsPerFrame = maxStepsOf(physicsRate_);
    return *this;
}

void Game::applySceneRate()
{
    orosmo::sim::Simulation &simulation = app_->simulation();
    const auto step = stepOf(sceneRate_);
    if (simulation.stepSeconds() == std::chrono::duration<double>(step).count())
        return;
    if (auto set = simulation.setStep(step, maxStepsOf(sceneRate_)); !set)
        LOG_WARNING("setPhysicsRate: ", set.error().message);
}

Game &Game::setWindowSize(int width, int height)
{
    settings_.width = width;
    settings_.height = height;
    return *this;
}

Game &Game::enableShadows()
{
    settings_.shadows = true;
    return *this;
}

int Game::run(const std::string &firstScene)
{
    if (!factories_.contains(firstScene))
    {
        std::cerr << "run: no scene named '" << firstScene << "' (see addScene)\n";
        return EXIT_FAILURE;
    }
    static char fallbackName[] = "game";
    char *fallback[] = {fallbackName, nullptr};
    const int code = app::Application::main(argc_ > 0 ? argc_ : 1, argc_ > 0 ? argv_ : fallback, settings_,
                                            [this, &firstScene](app::Application &a) { return attach(a, firstScene); });
    app_ = nullptr;
    return error_.empty() ? code : EXIT_FAILURE;
}

orosmo::core::Result<> Game::attach(app::Application &application, const std::string &firstScene)
{
    using orosmo::core::ErrorCode;
    if (!factories_.contains(firstScene))
        return orosmo::core::makeError(ErrorCode::kNotFound, "no scene named '" + firstScene + "' (see addScene)");
    app_ = &application;
    error_.clear();
    auto added = app_->simulation().addSystem({kFixedSystem, orosmo::sim::Phase::kUpdate, 0, [this](orosmo::sim::StepContext &step) {
                                                   if (!scene_)
                                                       return;
                                                   inFixedStep_ = true;
                                                   scene_->fixedUpdate(static_cast<float>(step.dt));
                                                   inFixedStep_ = false;
                                                   for (Button &b : buttons_) // a press or release is seen by one step only
                                                       b.latched = b.latchedRelease = false;
                                               }});
    if (!added)
        return std::unexpected(added.error());
    app_->onFrameStart([this](app::Application &, const app::FrameTime &) {
        if (app_ == nullptr) // detached, the application still runs
            return;
        sampleInput();
        if (!nextScene_.empty())
            switchScene();
        applySceneRate();
    });
    app_->onUpdate([this](app::Application &, const app::FrameTime &time) {
        if (scene_)
            scene_->update(static_cast<float>(time.dt));
    });
    app_->onExit([this](app::Application &) { detach(); });
    nextScene_ = firstScene;
    switchScene();
    if (!error_.empty())
        return orosmo::core::makeError(ErrorCode::kInvalidArgument, error_);
    return {};
}

void Game::detach()
{
    stopScene();
    app_ = nullptr;
}

void Game::stopScene()
{
    if (!scene_ || app_ == nullptr)
        return;
    scene_->stop();
    app_->device().waitIdle(); // meshes of this scene may still be in use by the GPU
    app_->setGamepadNavigation(false);
    // The view first : its widgets and bindings may point into the scene.
    if (app_->hasUi())
    {
        if (auto cleared = app_->views().clear(); !cleared)
            LOG_WARNING("scene change: ", cleared.error().message);
        app_->ui().setRoot(nullptr);
    }
    scn::World &world = app_->world();
    for (const Entity entity : entities_)
        if (world.alive(entity))
            (void)world.destroy(entity);
    entities_.clear();
    for (const auto &[shape, handle] : meshes_->byShape)
        (void)app_->resources().meshes.remove(handle);
    meshes_->byShape.clear();
    scene_.reset();
    sceneName_.clear();
}

void Game::switchScene()
{
    const std::string name = std::exchange(nextScene_, {});
    const auto factory = factories_.find(name);
    if (factory == factories_.end())
    {
        fail("changeScene: no scene named '" + name + "' (see addScene)");
        return;
    }
    stopScene();
    app_->camera() = rd::Camera{};
    app_->camera().setPosition({0.0f, 2.0f, 6.0f});
    app_->camera().lookAt({0.0f, 0.0f, 0.0f});
    for (Button &b : buttons_)
        b.latched = b.latchedRelease = false; // the key that asked for the change does not act again in the new scene
    scene_ = factory->second();
    sceneName_ = name;
    scene_->game_ = this;
    sceneRate_ = physicsRate_;
    scene_->start();
    applySceneRate();
}

void Game::fail(std::string message)
{
    LOG_ERROR(1, message);
    std::cerr << message << '\n';
    if (error_.empty())
        error_ = std::move(message);
    if (app_ != nullptr)
        app_->quit();
}

void Game::simulateKey(Key key, bool down) noexcept
{
    if (key < Key::kCount)
        simulated_[static_cast<std::size_t>(key)] = down;
}

void Game::sampleInput()
{
    pf::Window *window = app_->window();
    // The interface keeps the keyboard while a field is being typed in.
    const bool typing = app_->hasUi() && app_->ui().wantsKeyboard();
    const auto set = [this](std::size_t index, bool down, bool pressedByDevice) {
        Button &b = buttons_[index];
        // `pressedByDevice` : a press and release between two pictures still counts.
        b.pressed = pressedByDevice || (down && !b.down);
        b.released = !down && b.down;
        b.down = down;
        b.latched = b.latched || b.pressed;
        b.latchedRelease = b.latchedRelease || b.released;
    };
    for (std::size_t i = 0; i < kKeys; ++i)
    {
        bool down = simulated_[i];
        bool just = false;
        if (window != nullptr && !typing)
        {
            for (const pf::KeyButton key : platformKeys(static_cast<Key>(i)))
            {
                just = just || window->input().isKeyJustPressed(key);
                down = down || window->input().isKeyPressed(key) || window->input().isKeyJustPressed(key);
            }
        }
        set(i, down, just);
    }
    for (std::size_t i = 0; i < kMice; ++i)
    {
        bool down = false;
        bool just = false;
        if (window != nullptr)
        {
            const pf::MouseButton button = platformMouse(static_cast<Mouse>(i));
            just = window->input().isMouseButtonJustPressed(button);
            down = just || window->input().isMouseButtonPressed(button);
        }
        set(kKeys + i, down, just);
    }
    const pf::GamepadState *pad = app_->gamepads().first();
    for (std::size_t i = 0; i < kPads; ++i) // `Pad` follows the order of `platform::GamepadButton`
        set(kKeys + kMice + i, pad != nullptr && pad->pressed(static_cast<pf::GamepadButton>(i)), false);
}

Entity Game::track(Entity entity)
{
    if (entity == scn::kNullEntity)
        fail("the object could not be created");
    else
        entities_.push_back(entity);
    return entity;
}

Entity Game::spawnShape(int kind, const Shape &shape)
{
    const Meshes::Key key{kind, shape.size.x, shape.size.y, shape.size.z, shape.color.r, shape.color.g, shape.color.b, shape.color.a};
    auto found = meshes_->byShape.find(key);
    if (found == meshes_->byShape.end())
    {
        const glm::vec4 color{shape.color.r, shape.color.g, shape.color.b, shape.color.a};
        rd::MeshBuilder builder(rd::MeshLayout::kColored);
        if (kind == kCube)
            builder.addBox(shape.size * 0.5f, color);
        else if (kind == kSphere)
            builder.addSphere(shape.size * 0.5f, color);
        else
            builder.addPlane({shape.size.x, shape.size.z}, color);
        auto mesh = app_->addMesh(builder);
        if (!mesh)
        {
            fail("shape: " + mesh.error().message);
            return scn::kNullEntity;
        }
        found = meshes_->byShape.emplace(key, *mesh).first;
    }
    app::MeshRenderer renderer;
    renderer.mesh = found->second;
    renderer.castShadows = settings_.shadows && kind != kPlane;
    return track(app_->spawn(renderer, at(shape.position)));
}

// ── Scene ────────────────────────────────────────────────────────────────────

app::Application &Scene::app()
{
    assert(game_ != nullptr && game_->app_ != nullptr && "engine calls belong in start() or later, not in the constructor");
    return *game_->app_;
}

Entity Scene::cube(const Shape &shape) { return game_->spawnShape(kCube, shape); }
Entity Scene::sphere(const Shape &shape) { return game_->spawnShape(kSphere, shape); }
Entity Scene::plane(const Shape &shape) { return game_->spawnShape(kPlane, shape); }

void Scene::destroy(Entity entity)
{
    (void)app().world().destroy(entity);
    std::erase(game_->entities_, entity);
}

bool Scene::exists(Entity entity) const { return game_->app_->world().alive(entity); }

Position &Scene::position(Entity entity)
{
    if (scn::Transform *transform = app().world().editTransform(entity))
        return transform->position;
    LOG_WARNING("position: this object does not exist (destroyed ?)");
    game_->nowhere_ = Position{0.0};
    return game_->nowhere_;
}

void Scene::setScale(Entity entity, Vec3 scale)
{
    if (scn::Transform *transform = app().world().editTransform(entity))
        transform->scale = Position(scale);
}

void Scene::setRotation(Entity entity, Vec3 degrees)
{
    if (scn::Transform *transform = app().world().editTransform(entity))
        transform->rotation = orosmo::core::DQuat(glm::radians(Position(degrees)));
}

Entity Scene::sunLight(Vec3 direction, Color color, float intensity)
{
    app::LightComponent light;
    light.type = rd::LightType::kDirectional;
    light.color = {color.r, color.g, color.b};
    light.intensity = intensity;
    light.direction = direction;
    light.castShadows = game_->settings_.shadows;
    return game_->track(app().spawn(light));
}

Entity Scene::pointLight(Vec3 where, Color color, float intensity, float range)
{
    app::LightComponent light;
    light.type = rd::LightType::kPoint;
    light.color = {color.r, color.g, color.b};
    light.intensity = intensity;
    light.range = range;
    return game_->track(app().spawn(light, at(where)));
}

Entity Scene::ambientLight(float intensity, Color color)
{
    app::LightComponent light;
    light.type = rd::LightType::kAmbient;
    light.color = {color.r, color.g, color.b};
    light.intensity = intensity;
    return game_->track(app().spawn(light));
}

void Scene::placeCamera(Vec3 where, Vec3 lookingAt)
{
    app().camera().setPosition(where);
    app().camera().lookAt(lookingAt);
}

bool Scene::keyDown(Key key) const { return game_->down(static_cast<std::size_t>(key)); }
bool Scene::keyPressed(Key key) const { return game_->pressed(static_cast<std::size_t>(key)); }
bool Scene::keyReleased(Key key) const { return game_->released(static_cast<std::size_t>(key)); }
bool Scene::mouseDown(Mouse button) const { return game_->down(Game::kKeys + static_cast<std::size_t>(button)); }
bool Scene::mousePressed(Mouse button) const { return game_->pressed(Game::kKeys + static_cast<std::size_t>(button)); }
bool Scene::padDown(Pad button) const { return game_->down(Game::kKeys + Game::kMice + static_cast<std::size_t>(button)); }
bool Scene::padPressed(Pad button) const { return game_->pressed(Game::kKeys + Game::kMice + static_cast<std::size_t>(button)); }

Vec2 Scene::mousePosition() const
{
    pf::Window *window = game_->app_->window();
    return window != nullptr ? Vec2(window->input().getMousePosition()) : Vec2{0.0f};
}

Vec2 Scene::leftStick() const
{
    const pf::GamepadState *pad = game_->app_->gamepads().first();
    return pad != nullptr ? deadZoned(pad->axis(pf::GamepadAxis::kLeftX), pad->axis(pf::GamepadAxis::kLeftY)) : Vec2{0.0f};
}

Vec2 Scene::rightStick() const
{
    const pf::GamepadState *pad = game_->app_->gamepads().first();
    return pad != nullptr ? deadZoned(pad->axis(pf::GamepadAxis::kRightX), pad->axis(pf::GamepadAxis::kRightY)) : Vec2{0.0f};
}

void Scene::setPhysicsRate(int stepsPerSecond) { game_->sceneRate_ = clampRate(stepsPerSecond); }
void Scene::changeScene(std::string name) { game_->nextScene_ = std::move(name); }
void Scene::quit() { app().quit(); }

void Scene::hideView()
{
    if (!app().hasUi())
        return;
    if (auto cleared = app().views().clear(); !cleared)
        LOG_WARNING("hideView: ", cleared.error().message);
}

} // namespace oro
