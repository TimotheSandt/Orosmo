// Simple game API (`oro::Game`, `oro::Scene`) over `app::Application`.
#include <orosmo/app/simple.hpp>

#include "application_lightmaps.hpp" // M10 L7c-8 : `lightmapModelMoves`, `lightmapModelItems`
#include "simple_animation_impl.hpp" // API-39
#include "simple_reload_impl.hpp"    // API-29

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/app/render_components.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/assets/model_loader.hpp>
#include <orosmo/assets/object_open.hpp>
#include <orosmo/assets/preload_asset.hpp>
#include <orosmo/assets/texture_cache.hpp>
#include <orosmo/renderer/material.hpp>
#include <orosmo/app/scene_render_system.hpp>
#include <orosmo/core/hash.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/core/math.hpp>
#include <orosmo/core/random.hpp>
#include <orosmo/core/system.hpp>
#include <orosmo/core/tasks.hpp>
#include <orosmo/platform/gamepad.hpp>
#include <orosmo/platform/input_manager.hpp>
#include <orosmo/platform/window.hpp>
#include <orosmo/renderer/area_light.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/baked_lighting.hpp>
#include <orosmo/renderer/gi_feature.hpp>
#include <orosmo/renderer/glow_light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/perf_report.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/renderer/ssr.hpp>
#include <orosmo/scene/world.hpp>
#include <orosmo/sim/simulation.hpp>
#include <orosmo/ui/frame_history.hpp>
#include <orosmo/ui/ui.hpp>

#include <algorithm>
#include <bit>
#include <limits>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <utility>
#include <unordered_map>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <set>

namespace oro
{

namespace app = orosmo::app;
namespace pf = orosmo::platform;
namespace rd = orosmo::renderer;
namespace scn = orosmo::scene;

namespace
{
// True on the threads of `every`, `startThread` and `Service` : the engine is not theirs.
thread_local bool freeThread = false;

// An object and all that hangs on it : what destroying it takes away.
std::vector<Entity> family(const orosmo::scene::World &world, Entity entity)
{
    std::vector<Entity> found{entity};
    for (std::size_t i = 0; i < found.size(); ++i)
    {
        const std::vector<orosmo::scene::Entity> children = world.children(found[i]);
        found.insert(found.end(), children.begin(), children.end());
    }
    return found;
}
} // namespace

namespace
{
constexpr std::uint32_t bitOf(GroupSetting setting) { return 1u << static_cast<unsigned>(setting); }
constexpr std::uint32_t kEverySetting = (1u << (static_cast<unsigned>(GroupSetting::ContributeGI) + 1)) - 1;
} // namespace

// A group of the scene : what it defines (`optional` : not defined) and who is in it.
struct Scene::GroupState
{
    std::string name;
    std::uint32_t generation = 1; // changes when the group goes : the handles of the old one see it
    bool alive = false;
    std::vector<Entity> members;
    std::optional<bool> cast, fixed, dedicated, visible, receive, active;
    std::optional<bool> contributeGI;        // M10 L7c-7
    std::optional<AnimationEndPose> endPose; // API-41
    std::optional<float> maxDistance;        // negative : the one of the scene ; 0 : no limit
    std::optional<std::vector<DetailLevel>> lod, shadowLod;
    Position origin{0.0}; // where the group stands (`Group::setPosition`) : moved with it
};

// API-32 : what `desyncStart` asked, made when its file has been read (`Game::desyncMade`) and its time has come (`due`).
struct Scene::Waiting
{
    Preload::Kind kind = Preload::Kind::Model;
    std::string name{};  // as asked : `model("tree.glb")`, `object("props/tree")`, `loadGroup("decor")`, the texture of a shape, a sound
    std::string key{};   // as the job lists it : resolved file, or logical name
    std::size_t job = 0; // in the reading of `desyncStart` (`Game::desync_`)
    double due = 0.0;    // `Game::desyncClock_` from which it may arrive (the debug delay)
    Entity entity{};     // the placeholder : a model, an object, a textured shape
    int shapeKind = 0;   // a textured shape : cube, sphere or plane, and what it is
    Shape shape{};
    std::uint32_t group = 0; // `loadGroup` : the group made at once, its generation, where it was asked to stand
    std::uint32_t generation = 0;
    Placement where{};
    Position origin{0.0};
    // A sound : as asked (`category` kept here, the options only point to it).
    SoundOptions sound{};
    std::string category{};
    bool music = false;
    std::optional<Position> at{};
    std::optional<Entity> on{};
    bool lightmapUvs = false;                          // M10 L7c-8 : a model asked with `ModelDesc::generateLightmapUvs`
    std::vector<std::function<void(Scene &)>> calls{}; // asked meanwhile, made in order when it arrives
};

// What a scene (or monitor) made : identical shapes share one mesh.
struct Scene::Owned
{
    using Key = std::tuple<int, float, float, float, float, float, float, float>; // kind, size, colour
    using MeshHandle = orosmo::core::Handle<rd::Mesh>;
    std::vector<Entity> entities;
    // API-26 : a mesh of size 1 per kind of shape (cube, sphere, plane), drawn instanced : size, colour and place go by the
    // instance, one draw call per kind (shadows too). Made at the first shape of the kind (or by `prepareShapes`).
    std::array<MeshHandle, 3> units{};
    std::map<std::uint64_t, Key> shapes; // by entity : what each untextured shape is (to draw it alone, `setInstanced(false)`)
    // Shapes drawn alone (`setInstanced(false)`, or auxiliary outputs asked) : a mesh at their size and colour.
    std::map<Key, MeshHandle> meshes; // shared : shapes that cast no shadow
    // A shadow is cast per mesh : a casting shape drawn alone has its own, taken back for the next identical one when it is destroyed.
    std::map<Key, std::vector<MeshHandle>> spare;
    std::map<std::uint64_t, std::pair<Key, MeshHandle>> own; // by entity
    std::map<std::uint64_t, MeshHandle> textured;            // a textured shape : its own mesh and material
    std::map<std::uint64_t, orosmo::core::Handle<orosmo::anim::AnimatedModel>> models;

    // The sphere of each shape and model, in its own frame : what a dedicated shadow is framed on.
    std::map<std::uint64_t, glm::vec4> spheres;
    std::set<std::uint64_t> dedicated; // objects with a dedicated shadow
    bool dedicatedWarned = false;

    // What was asked about the shadow of an object ; the component follows it and the distance to the camera.
    struct ShadowState
    {
        Entity entity{};
        bool casts = true;   // asked by the game
        bool written = true; // what the component was last given : another value there is a new choice of the game
        bool tooFar = false;
        float maxDistance = -1.0f; // negative : the one of the scene ; 0 : no limit
    };
    std::map<std::uint64_t, ShadowState> shadows;

    // The levels of `setLod` and `setShadowLod` : models loaded for one object.
    using ModelHandle = orosmo::core::Handle<orosmo::anim::AnimatedModel>;
    struct Level
    {
        ModelHandle model;
        float distance = 0.0f;
    };
    struct Details
    {
        Entity entity{};
        std::vector<Level> drawn;
        std::vector<Level> cast;
        std::size_t drawnNow = 0; // 0 : the object itself, i : level i - 1
        std::size_t castNow = 0;
    };
    std::map<std::uint64_t, Details> details;
    float shadowMaxDistance = -1.0f; // negative : the one of the game
    // M10 L6 : `irradianceVolume` and `reflectionProbe`, given to the renderer by `Game::applyGlobalIllumination` at each change.
    std::vector<rd::IrradianceVolumeDesc> giVolumes; // M10 bis L12 : up to kMaxGiVolumes, in the order given
    bool giCascades = false;                         // M10 bis L12 : `probeCascades`
    std::vector<rd::ReflectionProbeDesc> giReflections;
    std::uint64_t giRevision = 1;
    std::string bakedFile; // M10 L7 : `bakedLighting`, as given (empty : none)
    // M10 L7d : the light on a baked path (`setBakedPath`), its keyframes and where it is (`setPathPosition`).
    struct BakedPath
    {
        Entity light{};
        std::vector<Position> points;
        std::uint32_t keyframes = 5;
        float t = 0.0f;
    };
    std::optional<BakedPath> bakedPath;
    bool pathWarned = false; // `setPathPosition` on a light without a path : said once

    std::vector<Scene::GroupState> groups;          // by id
    std::map<std::uint64_t, std::uint32_t> groupOf; // by entity : id of its group
    std::map<std::uint64_t, std::uint32_t> chosen;  // by entity : the settings it set itself (bits of `GroupSetting`)
    std::vector<Scene::Waiting> waiting;            // API-32 : in the order asked
    // API-34 : the inactive objects, and the visibility asked for each (`setVisible` while inactive) : given back when active.
    std::map<std::uint64_t, bool> inactive;
    std::map<std::uint64_t, bool> activeAsked; // API-34 : `setActive` on an object that waits (API-32), until it arrives
    std::set<std::uint64_t> glowAlone;         // API-40 : shapes drawn alone because they glow (back with the others after)
    std::set<std::uint64_t> transmissionSet;   // M10 bis L20 : `setTransmission` called (a mask then keeps its factor, even 0)
    // M10 L7c-7 : shapes that contribute to the baked lighting (`setContributeGI`) : a mesh of their own, with lightmap UVs, and
    // whether they were drawn instanced before (given back when they no longer contribute).
    struct Lightmapped
    {
        MeshHandle mesh{};
        bool wasInstanced = false;
    };
    std::map<std::uint64_t, Lightmapped> lightmapped;
    std::map<std::uint64_t, std::pair<int, Vec3>> texturedShapes; // M10 L7c-7 : kind and size of each textured shape
    float lightmapTexels = 0.0f;                                  // M10 L7c-7 : `lightmapResolution` (0 : the quality's)
    detail::Plays plays;                                          // API-39 : the last `play` of each model (simple_animation.cpp)
};

Scene::Scene() : owned_(std::make_unique<Owned>()) {}
Scene::~Scene()
{
    if (link_ != nullptr) // not released by its game : its handles must not look at a dead scene
        link_->scene = nullptr;
}

const std::vector<Entity> &Scene::made() const { return owned_->entities; }

Entity Scene::handle(Entity entity) const { return entity.isNull() || link_ == nullptr ? entity : Entity(entity, link_, serial_); }

void Game::openLink(Scene &scene)
{
    detail::SceneLink *link = nullptr;
    if (!freeLinks_.empty())
    {
        link = freeLinks_.back();
        freeLinks_.pop_back();
    }
    else
        link = &links_.emplace_back();
    link->scene = &scene;
    link->serial = scene.serial_;
    scene.link_ = link;
}

void Game::closeLink(Scene &scene)
{
    if (scene.link_ == nullptr)
        return;
    scene.link_->scene = nullptr;
    scene.link_->serial = 0; // never the serial of a scene : a handle of the gone scene finds nothing in a reused link
    freeLinks_.push_back(scene.link_);
    scene.link_ = nullptr;
}

// ── Threads and messages ─────────────────────────────────────────────────────

bool StopSignal::requested() const
{
    const std::lock_guard lock(mutex_);
    return stop_;
}

bool StopSignal::wait(float seconds) const
{
    std::unique_lock lock(mutex_);
    return !wake_.wait_for(lock, std::chrono::duration<float>(seconds), [this] { return stop_; });
}

void StopSignal::request()
{
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
}

void Workers::start(std::function<void(const StopSignal &)> code)
{
    // API-38 : the threads whose code returned (an `every` stopped) are joined and dropped here, not kept until the scene ends.
    std::erase_if(workers_,
                  [](const std::unique_ptr<Worker> &worker)
                  {
                      if (!worker->over.load())
                          return false;
                      if (worker->thread.joinable())
                          worker->thread.join();
                      return true;
                  });
    auto worker = std::make_unique<Worker>();
    Worker *raw = worker.get();
    workers_.push_back(std::move(worker));
    raw->thread = std::thread(
        [raw, code = std::move(code)]
        {
            freeThread = true;
            code(raw->signal);
            raw->over.store(true);
        });
}

void Workers::stopAll()
{
    for (const auto &worker : workers_)
        worker->signal.request();
    for (const auto &worker : workers_)
        if (worker->thread.joinable())
            worker->thread.join();
    workers_.clear();
}

void Board::setSceneName(std::string name)
{
    const std::lock_guard lock(mutex_);
    sceneName_ = std::move(name);
}

std::string Board::sceneName() const
{
    const std::lock_guard lock(mutex_);
    return sceneName_;
}

void Board::setActions(const ActionsSeen &actions)
{
    const std::lock_guard lock(mutex_);
    actions_ = actions;
}

Board::ActionsSeen Board::actions() const
{
    const std::lock_guard lock(mutex_);
    return actions_;
}

bool Service::held(std::string_view action) const
{
    const auto found = seen_.find(action);
    return found != seen_.end() && found->second.down;
}

namespace
{
// True when the counter `count` of `action` grew between the two states a service took.
bool grew(const Board::ActionsSeen &now, const Board::ActionsSeen &before, std::string_view action, std::uint64_t Board::ActionSeen::*count)
{
    const auto found = now.find(action);
    if (found == now.end())
        return false;
    const auto old = before.find(action);
    return found->second.*count > (old != before.end() ? old->second.*count : 0u);
}
} // namespace

bool Service::pressed(std::string_view action) const { return grew(seen_, previous_, action, &Board::ActionSeen::presses); }

bool Service::released(std::string_view action) const { return grew(seen_, previous_, action, &Board::ActionSeen::releases); }

// ── Actions ──────────────────────────────────────────────────────────────────

Actions &Actions::add(const std::string &name, std::initializer_list<Input> inputs)
{
    Action &action = actions_[name];
    action.inputs.clear();
    for (const Input input : inputs)
        if (input.index_ != Input::kNone)
            action.inputs.push_back(input.index_);
    action.fresh = true;
    return *this;
}

Actions &Actions::axis(const std::string &name, Stick stick)
{
    Action &action = actions_[name];
    if (stick <= Stick::RightY) // anything else is no stick
        action.sticks.push_back(stick);
    return *this;
}

Actions &Actions::axis(const std::string &name, Input negative, Input positive)
{
    Action &action = actions_[name];
    if (negative.index_ != Input::kNone)
        action.negative.push_back(negative.index_);
    if (positive.index_ != Input::kNone)
        action.positive.push_back(positive.index_);
    return *this;
}

namespace
{
constexpr float kDeadZone = 0.2f;
constexpr int kCube = 0, kSphere = 1, kPlane = 2;
// M10 L5 (REN-43) : the shape the lights of a glowing shape copy (`MeshRenderer::emissiveShape`).
constexpr rd::GlowShape emissiveShapeOf(int kind) noexcept
{
    return kind == kCube ? rd::GlowShape::kBox : kind == kSphere ? rd::GlowShape::kSphere : rd::GlowShape::kPlane;
}
// API-26 : what a shape is, for its mesh : kind, size, colour (`Scene::Owned::Key`).
using ShapeKey = std::tuple<int, float, float, float, float, float, float, float>;
const char *const kFixedSystem = "oro.fixedUpdate";

std::uint64_t keyOf(Entity entity) { return (static_cast<std::uint64_t>(entity.generation) << 32) | entity.index; }

// Centre and radius of the sphere around a shape (the sizes `spawnShape` builds).
glm::vec4 sphereOfShape(int kind, const Vec3 &size)
{
    const Vec3 half = size * 0.5f;
    if (kind == 1) // sphere (an ellipsoid)
        return {0.0f, 0.0f, 0.0f, std::max({std::abs(half.x), std::abs(half.y), std::abs(half.z)})};
    return {0.0f, 0.0f, 0.0f, glm::length(kind == 2 ? Vec3{half.x, 0.0f, half.z} : half)};
}

// Sphere around a model at rest. M10 L8 (G621) : the dedicated shadow of a model is framed on its pose of each picture
// (`SceneRenderSystem`, `AnimatedModel::poseBounds`) ; this sphere only says that it has one.
glm::vec4 sphereOfModel(const orosmo::assets::Model &model)
{
    Vec3 low{std::numeric_limits<float>::max()};
    Vec3 high{std::numeric_limits<float>::lowest()};
    const auto worlds = model.worldMatrices();
    for (std::size_t n = 0; n < model.nodes.size(); ++n)
    {
        const auto &node = model.nodes[n];
        if (node.mesh < 0)
            continue;
        const glm::mat4 world = node.skin >= 0 ? glm::mat4(1.0f) : worlds[n]; // glTF : a skinned mesh ignores its node
        for (const auto &primitive : model.meshes[static_cast<std::size_t>(node.mesh)].primitives)
            for (const auto &p : primitive.positions)
            {
                const Vec3 q(world * glm::vec4(p, 1.0f));
                low = glm::min(low, q);
                high = glm::max(high, q);
            }
    }
    if (!(low.x <= high.x))
        return {0.0f, 0.0f, 0.0f, 1.0f};
    return glm::vec4((low + high) * 0.5f, std::max(glm::length(high - low) * 0.5f, 0.01f));
}

// M10 L4 : the soft shadows (PCSS) of `Game::setSoftShadows`, their samples following the quality.
void softShadowSettings(rd::ShadowSettings &settings, ShadowQuality quality, bool soft)
{
    settings.softShadows = soft;
    settings.softSamples = quality == ShadowQuality::Low ? 8u : quality == ShadowQuality::Medium ? 12u : 16u;
    settings.softSearchSamples = quality == ShadowQuality::Low ? 4u : quality == ShadowQuality::Medium ? 6u : 8u;
}

rd::ShadowSettings shadowSettings(ShadowQuality quality, bool soft)
{
    rd::ShadowSettings settings{};
    softShadowSettings(settings, quality, soft);
    settings.keepUnchangedViews = true; // G1317 : les casters d'une scène annoncent leurs changements (place, pose, sommets)
    if (quality == ShadowQuality::High)
        return settings;
    const bool low = quality == ShadowQuality::Low;
    settings.cascadeResolution = settings.spotResolution = low ? 256 : 512;
    settings.pointResolution = low ? 128 : 256; // REN-09 : six faces par lumière ponctuelle ombrée
    settings.dedicatedResolution = low ? 256 : 512;
    settings.cascadeCount = low ? 2 : 3;
    settings.atlasSize = low ? 1024 : 2048;
    settings.pcfRadius = low ? 0 : 1;
    settings.maxDistance = low ? 40.0f : 60.0f;
    if (low)
        settings.cascadeUpdateInterval = {1, 4, 8, 16};
    else
        settings.cascadeUpdateInterval = {1, 2, 4, 8};
    settings.maxViewUpdatesPerFrame = low ? 4 : 6;
    return settings;
}

// The generator of `Color::random()`, `random(min, max)` and of `Random()`'s seed, one for the program (engine side : a reload of the
// scenes keeps it).
struct RandomSource
{
    std::mutex mutex;
    orosmo::core::Random random{1};
};
RandomSource &randomSource()
{
    static RandomSource source;
    return source;
}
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
        case Key::Left:
            return one(K::kLeft);
        case Key::Right:
            return one(K::kRight);
        case Key::Up:
            return one(K::kUp);
        case Key::Down:
            return one(K::kDown);
        case Key::Space:
            return one(K::kSpace);
        case Key::Enter:
            return one(K::kEnter);
        case Key::Escape:
            return one(K::kEscape);
        case Key::Tab:
            return one(K::kTab);
        case Key::Backspace:
            return one(K::kBackspace);
        case Key::Shift:
            return {K::kLeftShift, K::kRightShift};
        case Key::Control:
            return {K::kLeftControl, K::kRightControl};
        default:
            return {K::kLeftAlt, K::kRightAlt};
    }
}

pf::MouseButton platformMouse(Mouse button)
{
    switch (button)
    {
        case Mouse::Right:
            return pf::MouseButton::kRight;
        case Mouse::Middle:
            return pf::MouseButton::kMiddle;
        default:
            return pf::MouseButton::kLeft;
    }
}

Vec2 deadZoned(float x, float y) { return {std::abs(x) > kDeadZone ? x : 0.0f, std::abs(y) > kDeadZone ? y : 0.0f}; }

// The side of a shadow picture within `pixels` : the renderer takes powers of two and would round up. 0 : the quality's.
// Its smallest picture has 64 pixels a side.
std::uint32_t tileWithin(std::uint32_t pixels)
{
    if (pixels == 0)
        return 0;
    if (pixels < 64)
        LOG_WARNING("setShadowResolution: the smallest shadow picture has 64 pixels a side");
    return std::bit_floor(std::max(pixels, 64u));
}

scn::Transform at(const Vec3 &position)
{
    scn::Transform transform;
    transform.position = Position(position);
    return transform;
}
} // namespace

// ── Numbers at random (API-31) ───────────────────────────────────────────────
// Conversions of our own, with fixed-width integers and IEEE arithmetic only : the same numbers on every platform (rule 9).

std::uint64_t detail::randomBelow(orosmo::core::Random &generator, std::uint64_t span)
{
    std::uint64_t bits = generator.nextU64();
    if (span == 0)
        return bits;
    // Without bias : the draws below 2^64 mod span are thrown away (fewer than one in two, almost never for a small span).
    const std::uint64_t threshold = (0u - span) % span;
    while (bits < threshold)
        bits = generator.nextU64();
    return bits % span;
}

double detail::randomBetween(orosmo::core::Random &generator, double min, double max)
{
    const double t = static_cast<double>(generator.nextU64() >> 11u) * 0x1.0p-53; // [0, 1), 53 bits : exact
    if (max < min)
        std::swap(min, max);
    if (!std::isfinite(min) || !std::isfinite(max) || !(min < max))
        return min;
    double value = min + (max - min) * t;
    if (!std::isfinite(value)) // max - min beyond the largest double
        value = min * (1.0 - t) + max * t;
    return value < min ? min : value < max ? value : std::nextafter(max, min);
}

float detail::randomBetween(orosmo::core::Random &generator, float min, float max)
{
    const double t = static_cast<double>(generator.nextU64() >> 40u) * 0x1.0p-24; // [0, 1), 24 bits : as many as a float holds
    if (max < min)
        std::swap(min, max);
    if (!std::isfinite(min) || !std::isfinite(max) || !(min < max))
        return min;
    // In double : no difference of two floats overflows ; a result rounded up to `max` is brought back to the float below.
    const auto value = static_cast<float>(static_cast<double>(min) + (static_cast<double>(max) - static_cast<double>(min)) * t);
    return value < min ? min : value < max ? value : std::nextafter(max, min);
}

Color detail::randomColor(orosmo::core::Random &generator)
{
    const float hue = generator.nextFloat() * 6.0f;
    // Hue at random, saturation and value fixed : always bright, never mud.
    const float value = 0.9f;
    const float low = value * 0.25f;
    const float rise = low + (value - low) * (hue - std::floor(hue));
    const float fall = value - (rise - low);
    switch (static_cast<int>(hue))
    {
        case 0:
            return {value, rise, low, 1.0f};
        case 1:
            return {fall, value, low, 1.0f};
        case 2:
            return {low, value, rise, 1.0f};
        case 3:
            return {low, fall, value, 1.0f};
        case 4:
            return {rise, low, value, 1.0f};
        default:
            return {value, low, fall, 1.0f};
    }
}

// The shared sequence : the same conversions, under the lock (the draws thrown away and the one kept follow each other).
std::uint64_t detail::randomBelow(std::uint64_t span)
{
    RandomSource &source = randomSource();
    const std::lock_guard lock(source.mutex);
    return randomBelow(source.random, span);
}

double detail::randomBetween(double min, double max)
{
    RandomSource &source = randomSource();
    const std::lock_guard lock(source.mutex);
    return randomBetween(source.random, min, max);
}

float detail::randomBetween(float min, float max)
{
    RandomSource &source = randomSource();
    const std::lock_guard lock(source.mutex);
    return randomBetween(source.random, min, max);
}

// ── Colour ───────────────────────────────────────────────────────────────────

Color Color::random()
{
    RandomSource &source = randomSource();
    const std::lock_guard lock(source.mutex);
    return detail::randomColor(source.random);
}

// ── Game ─────────────────────────────────────────────────────────────────────

struct Game::Smoothed
{
    struct Place
    {
        Position position{0.0};
        orosmo::core::DQuat rotation{1.0, 0.0, 0.0, 0.0};
        Position scale{1.0};
        bool operator==(const Place &) const = default;
    };
    struct Object
    {
        Entity entity{};
        Place previous; // before the last step
        Place current;  // after it : the exact state
        Place shown;    // what was written for the picture
        bool applied = false;
        bool stepped = false; // seen by the step being played
    };
    std::unordered_map<std::uint64_t, Object> objects;

    static Place of(const scn::Transform &t) { return {t.position, t.rotation, t.scale}; }
    static void write(scn::Transform &t, const Place &p)
    {
        t.position = p.position;
        t.rotation = p.rotation;
        t.scale = p.scale;
    }
};

Game::Game(app::ApplicationSettings settings, int argc, char **argv, GameBuild build)
    : settings_(std::move(settings)), argc_(argc), argv_(argv), build_(build), history_(std::make_unique<orosmo::ui::FrameHistory>())
{
    perfReport_ = settings_.perfReport.string(); // a report asked by the settings given here : `perfReport()` says so too
    smoothed_ = std::make_unique<Smoothed>();
    initAudio();
#ifdef NDEBUG
    strictActions_ = false;
#endif
    strictThreads_ = strictActions_;
}

Game::~Game()
{
    // The application still alive (a program driving its own loop, `detach` forgotten) : leave it cleanly, and cut the link so
    // its callbacks do nothing more. Gone already : only the threads are stopped, before the objects they use are destroyed.
    if (const std::shared_ptr<Link> link = link_.lock())
    {
        detach();
        link->game = nullptr;
    }
    dropPreparations(false); // the application gone : the threads are stopped, nothing of the engine is touched
    stopBackground();        // API-37 : the same (nothing of the engine is touched)
    releaseAudio();          // before the scenes and monitors are destroyed
    serviceThreads_.stopAll();
    if (scene_)
        scene_->threads_.stopAll();
    for (const auto &monitor : monitors_)
        monitor->threads_.stopAll();
}

Game &Game::addScene(std::string name, std::function<std::unique_ptr<Scene>()> make, const void *type, Actions actions, Sounds sounds,
                     Preload preload)
{
    factories_[std::move(name)] = {std::move(make), type, std::move(actions), std::move(sounds), std::move(preload)};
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

Game &Game::enableShadows(ShadowQuality quality)
{
    settings_.shadows = true;
    shadowQuality_ = quality;
    shadowQualityAsked_ = true;
    return *this;
}

Game &Game::setSoftShadows(bool on)
{
    softShadows_ = on;
    applySoftShadows();
    return *this;
}

// M10 L4 : the shadows of the application (when this game asked for them) follow `setSoftShadows` ; before `attach`, kept for it.
void Game::applySoftShadows()
{
    if (app_ == nullptr)
        return;
    rd::ShadowFeature *shadows = shadowQualityAsked_ ? app_->shadows() : nullptr;
    if (shadows == nullptr)
    {
        if (softShadows_)
            LOG_WARNING("setSoftShadows: call game.enableShadows() first (before run) : no shadow to soften");
        return;
    }
    if (shadows->settings().softShadows == softShadows_)
        return;
    rd::ShadowSettings settings = shadows->settings();
    softShadowSettings(settings, shadowQuality_, softShadows_);
    if (auto set = shadows->setSettings(settings); !set)
        LOG_WARNING("setSoftShadows: ", set.error().message);
}

Game &Game::setShadowHalfResolution(bool on)
{
    shadowHalf_ = on;
    applyShadowHalfResolution();
    return *this;
}

// As `applySoftShadows` : the shadows of the application, when this game asked for them ; before `attach`, kept for it.
void Game::applyShadowHalfResolution()
{
    rd::ShadowFeature *shadows = app_ != nullptr && shadowQualityAsked_ ? app_->shadows() : nullptr;
    if (shadows == nullptr || shadows->settings().halfResolution == shadowHalf_)
        return;
    rd::ShadowSettings settings = shadows->settings();
    settings.halfResolution = shadowHalf_;
    if (auto set = shadows->setSettings(settings); !set)
        LOG_WARNING("setShadowHalfResolution: ", set.error().message);
}

Game &Game::setAreaLightHalfResolution(bool on)
{
    areaHalf_ = on;
    applyAreaLightHalfResolution();
    return *this;
}

void Game::applyAreaLightHalfResolution()
{
    if (app_ != nullptr)
        app_->scene().setHalfAreaLights(areaHalf_);
}

Game &Game::enableReflections(ReflectionQuality quality)
{
    reflectionsAsked_ = true;
    reflectionsOn_ = true;
    reflectionQuality_ = quality;
    if (app_ != nullptr)
        LOG_WARNING("enableReflections: call it before run / attach (the shapes made so far are not drawn for them)");
    applyReflections();
    return *this;
}

Game &Game::setReflections(bool on)
{
    reflectionsOn_ = on;
    if (on && !reflectionsAsked_)
        LOG_WARNING("setReflections: call game.enableReflections() first (before run) : nothing is reflected");
    applyReflections();
    return *this;
}

Game &Game::setReflectionStrength(float strength)
{
    if (!std::isfinite(strength) || strength < 0.0f)
    {
        LOG_WARNING("setReflectionStrength: the strength is 0 or more (nothing changed)");
        return *this;
    }
    reflectionStrength_ = strength;
    applyReflections();
    return *this;
}

Game &Game::setTransparencyMode(TransparencyMode mode)
{
    transparencyMode_ = mode;
    applyTransparencyMode();
    return *this;
}

// M10 bis L5 : the renderer of the application follows `setTransparencyMode` ; before `attach`, kept for it.
void Game::applyTransparencyMode()
{
    if (app_ == nullptr)
        return;
    app_->scene().setTransparencyMode(transparencyMode_ == TransparencyMode::WeightedBlended ? rd::TransparencyMode::kWeightedBlended
                                                                                             : rd::TransparencyMode::kSorted);
}

Game &Game::setHalfResolutionEdges(HalfResolutionEdges edges)
{
    halfEdges_ = edges;
    halfEdgesAsked_ = true;
    applyHalfResolutionEdges();
    return *this;
}

void Game::applyHalfResolutionEdges()
{
    if (app_ != nullptr && halfEdgesAsked_)
        app_->scene().setHalfLightingEdges(halfEdges_ == HalfResolutionEdges::Fast ? rd::HalfLightingEdges::kFast
                                                                                   : rd::HalfLightingEdges::kExact);
}

Game &Game::enableGlobalIllumination(GlobalIlluminationQuality quality)
{
    giAsked_ = true;
    giOn_ = true;
    giQuality_ = quality;
    if (app_ != nullptr)
        LOG_WARNING("enableGlobalIllumination: call it before run / attach (the shapes made so far are not seen by the probes)");
    if (app_ != nullptr && app_->globalIllumination() != nullptr)
        app_->globalIllumination()->setEnabled(giOn_);
    return *this;
}

Game &Game::setGlobalIllumination(bool on)
{
    giOn_ = on;
    if (on && !giAsked_ && !bakedAsked_)
        LOG_WARNING("setGlobalIllumination: call game.enableGlobalIllumination() first (before run) : no light bounces");
    if (app_ != nullptr && app_->globalIllumination() != nullptr)
        app_->globalIllumination()->setEnabled((giAsked_ || bakedAsked_) && giOn_);
    return *this;
}

Game &Game::setGlobalIlluminationHalfResolution(bool on)
{
    giHalf_ = on;
    giHalfAsked_ = true;
    applyGlobalIlluminationHalfResolution();
    return *this;
}

void Game::applyGlobalIlluminationHalfResolution()
{
    rd::GiFeature *gi = app_ != nullptr ? app_->globalIllumination() : nullptr;
    if (!giHalfAsked_ || gi == nullptr || gi->settings().halfResolution == giHalf_)
        return;
    rd::GiSettings settings = gi->settings();
    settings.halfResolution = giHalf_;
    if (auto set = gi->setSettings(settings); !set)
        LOG_WARNING("setGlobalIlluminationHalfResolution: ", set.error().message);
}

bool Game::globalIlluminationHalfResolution() const noexcept
{
    const rd::GiFeature *gi = app_ != nullptr ? app_->globalIllumination() : nullptr;
    return gi != nullptr ? gi->settings().halfResolution : giHalf_;
}

Game &Game::enableBakedLighting(BakedLightingQuality quality)
{
    bakedAsked_ = true;
    const rd::Lightmapper chosen = lightmap_.lightmapper;
    lightmap_ = rd::LightmapSettings::fromQuality(quality == BakedLightingQuality::Preview ? rd::LightmapQuality::kPreview
                                                  : quality == BakedLightingQuality::High  ? rd::LightmapQuality::kHigh
                                                                                           : rd::LightmapQuality::kMedium);
    // M10 bis L20 (revue de #156) : the quality redoes the other settings, never the lightmapper, however it was chosen
    // (`setLightmapper` or `lightmapSettings().lightmapper = ...` by hand, before this call) : kept.
    lightmap_.lightmapper = chosen;
    if (app_ != nullptr)
        LOG_WARNING("enableBakedLighting: call it before run / attach (the shapes made so far do not read the baked lighting)");
    return *this;
}

// M10 bis L20 (A155 point 6) : the simple API's names for `renderer::Lightmapper`, as `ShadowQuality`.
Game &Game::setLightmapper(Lightmapper lightmapper)
{
    lightmap_.lightmapper = lightmapper == Lightmapper::Gpu    ? rd::Lightmapper::kGpu
                            : lightmapper == Lightmapper::Auto ? rd::Lightmapper::kAuto
                                                               : rd::Lightmapper::kCpu;
    return *this;
}

Lightmapper Game::lightmapper() const noexcept
{
    return lightmap_.lightmapper == rd::Lightmapper::kGpu    ? Lightmapper::Gpu
           : lightmap_.lightmapper == rd::Lightmapper::kAuto ? Lightmapper::Auto
                                                             : Lightmapper::Cpu;
}

namespace
{
// M10 bis (A157 point 7) : the largest warm-up of a performance report accepted from the game (the top of the demo's
// `--perf-frames` range); 0 is allowed : every frame measured.
constexpr int kMaxPerfWarmupFrames = 100000;
} // namespace

// M10 bis (A157 point 7) : the performance report of the demo (`--perf-report`), from the game. The path goes in the
// application settings, which `Application::main` copies before `parseArguments` : `--perf-report` on the command line
// wins over this, like `--lightmapper` over `setLightmapper`. The absolute path (the application changes folder) is
// checked now, so a bad path is refused here, logged, and the game goes on without a report (a bad path left in the
// settings would fail `Application::create`). A path that cannot be made absolute (no current folder) is refused too :
// checked relative, it would be read again later from another folder. While the application runs, it keeps the settings it
// was made with : refused (logged), the readers unchanged.
Game &Game::setPerfReport(const std::string &path)
{
    if (app_ != nullptr)
    {
        LOG_WARNING("setPerfReport: the application is running: it keeps the settings it was made with (call it before run)");
        return *this;
    }
    if (path.empty())
    {
        perfReport_.clear();
        settings_.perfReport.clear();
        return *this;
    }
    std::error_code ec;
    const std::filesystem::path absolute = std::filesystem::absolute(std::filesystem::path(path), ec);
    if (ec)
    {
        LOG_ERROR(1, "setPerfReport: ", path, " cannot be made absolute (", ec.message(), ") (no performance report)");
        return *this;
    }
    if (auto valid = rd::checkPerfReportPath(absolute); !valid)
    {
        LOG_ERROR(1, "setPerfReport: ", valid.error().message, " (no performance report)");
        return *this;
    }
    perfReport_ = path;
    settings_.perfReport = absolute;
    return *this;
}

Game &Game::setPerfWarmupFrames(int frames)
{
    if (app_ != nullptr)
    {
        LOG_WARNING("setPerfWarmupFrames: the application is running: it keeps the settings it was made with (call it before run)");
        return *this;
    }
    if (frames < 0 || frames > kMaxPerfWarmupFrames)
    {
        LOG_ERROR(1, "setPerfWarmupFrames: 0 to ", kMaxPerfWarmupFrames, " frames, not ", frames, " (unchanged)");
        return *this;
    }
    settings_.perfWarmupFrames = static_cast<std::uint32_t>(frames);
    return *this;
}

// M10 L7 : with the baked lighting too, the shapes are drawn alone : the default instanced program does not read the probes (G975).
bool Game::shapesAlone() const { return !app_->scene().aovShaderDefines().empty() || app_->globalIllumination() != nullptr; }

namespace
{
// M10 L7 : a baked lighting file of `Scene::bakedLighting` : relative, in the assets of the project.
std::filesystem::path bakedLightingPath(const Game &game, const std::string &file)
{
    const std::filesystem::path given = orosmo::assets::utf8Path(file);
    return given.is_absolute() ? given : game.assetDirectory() / given;
}
} // namespace

// M10 L6 : the volume and the reflection probes of the scene shown, given to the renderer when they change (or the scene does).
void Game::applyGlobalIllumination(Scene &scene)
{
    rd::GiFeature *gi = app_->globalIllumination();
    const bool sameScene = giScene_ == scene.owned_.get();
    if (gi == nullptr || (sameScene && giRevision_ == scene.owned_->giRevision))
        return;
    giScene_ = scene.owned_.get();
    // Kept even if a setting below is refused (too many probes...) : the warning is written once, not at every frame.
    giRevision_ = scene.owned_->giRevision;
    // M10 bis L12 : the cascades around the camera (`probeCascades`) ; cut by the renderer once baked lighting is loaded (A139 Q16).
    rd::GiCascadeSettings cascades = gi->cascades();
    cascades.count = scene.owned_->giCascades ? (giQuality_ == GlobalIlluminationQuality::Low    ? 2u
                                                 : giQuality_ == GlobalIlluminationQuality::High ? 4u
                                                                                                 : 3u)
                                              : 0u;
    cascades.probesPerAxis = giQuality_ == GlobalIlluminationQuality::Low ? 6u : 8u;
    // Review of PR #148 : cascades that change are removed first and set last, once the volumes of this scene are in place (the
    // volumes of the scene before do not count against the probe limit).
    const bool cascadesChange = !(cascades == gi->cascades());
    if (cascadesChange && gi->cascades().count > 0)
    {
        rd::GiCascadeSettings off = gi->cascades();
        off.count = 0;
        if (auto r = gi->setCascades(off); !r)
            LOG_WARNING("probeCascades: ", r.error().message);
    }
    // Compared when applied : cascades removed below to make room for the volumes are set again.
    const auto applyCascades = [&]
    {
        if (!(cascades == gi->cascades()))
            if (auto r = gi->setCascades(cascades); !r)
                LOG_WARNING("probeCascades: ", r.error().message);
    };
    for (const std::uint32_t id : giReflections_)
        gi->removeReflectionProbe(id);
    giReflections_.clear();
    // M10 L7 : the baked lighting of the scene, read without any capture (unless this run bakes it).
    const std::string &file = scene.owned_->bakedFile;
    const auto &path = scene.owned_->bakedPath; // M10 L7d : keyframes of a light on a path
    const bool baking = app_->settings().bakeLighting;
    if (!file.empty() && bakedAsked_ && !baking && !app_->bakingLighting())
    {
        if (path)
            app_->setBakedLightingBlend(path->t);
        auto ids = path ? app_->loadBakedLighting(bakedLightingPath(*this, file), path->keyframes)
                        : app_->loadBakedLighting(bakedLightingPath(*this, file));
        if (ids)
        {
            giReflections_ = std::move(*ids);
            giBakedFile_ = file;
            applyCascades(); // kept with the baked data only with `keepWithBakedData`
            return;
        }
        else
            LOG_WARNING("bakedLighting: ", ids.error().message,
                        " (run the program with --bake-lighting to make it) ; the lights and the probes work as without it");
    }
    const bool wasBaked = !giBakedFile_.empty();
    if (wasBaked) // the baked lighting of the scene before : back to real time
    {
        app_->clearBakedLighting();
        giBakedFile_.clear();
    }
    if (!scene.owned_->giVolumes.empty())
    {
        // M10 bis L12 : every volume of the scene at once (empty : the probes capture them).
        std::vector<rd::IrradianceVolumeData> volumes;
        for (const rd::IrradianceVolumeDesc &desc : scene.owned_->giVolumes)
            if (auto layout = rd::IrradianceVolumeLayout::create(desc))
                volumes.push_back(rd::IrradianceVolumeData::empty(*layout));
        // Review of PR #148 : same scene, same volumes (only the cascades or the reflection probes changed) : kept with their
        // captures.
        const std::vector<rd::GiFeature::VolumeId> ids = gi->volumeIds();
        bool same = sameScene && !wasBaked && ids.size() == volumes.size();
        for (std::size_t i = 0; same && i < ids.size(); ++i)
            same = *gi->volume(ids[i]) == volumes[i].layout;
        if (!same)
        {
            auto r = gi->setVolumesData(volumes);
            // Review of PR #148 : the same rule as a first load whatever changed : the volumes first, then the cascades (refused,
            // with one warning, if they no longer fit).
            if (!r && r.error().code == orosmo::core::ErrorCode::kOutOfRange && gi->cascades().count > 0)
            {
                rd::GiCascadeSettings off = gi->cascades();
                off.count = 0;
                if (auto cut = gi->setCascades(off); !cut)
                    LOG_WARNING("probeCascades: ", cut.error().message);
                r = gi->setVolumesData(volumes);
            }
            if (!r)
                LOG_WARNING("irradianceVolume: ", r.error().message);
        }
    }
    else
        gi->clearVolume();
    applyCascades();
    for (const rd::ReflectionProbeDesc &desc : scene.owned_->giReflections)
    {
        if (auto id = gi->addReflectionProbe(desc); id)
            giReflections_.push_back(*id);
        else
            LOG_WARNING("reflectionProbe: ", id.error().message);
    }
    // M10 L7 : --bake-lighting : the scene that declares a file is baked into it (the application stops once it is written).
    if (baking && !file.empty() && !app_->bakingLighting())
    {
        // M10 L7c-7 : the lightmaps of the objects that contribute : the game's settings, the scene's texels per metre.
        rd::LightmapSettings lightmaps = lightmap_;
        if (scene.owned_->lightmapTexels > 0.0f)
            lightmaps.texelsPerUnit = scene.owned_->lightmapTexels;
        if (auto valid = lightmaps.validate(); !valid)
            LOG_WARNING("lightmapSettings: ", valid.error().message, " (the settings of the quality are used)");
        else
            app_->setLightmapSettings(lightmaps);
        auto started =
            path ? app_->bakeLighting(bakedLightingPath(*this, file), app::bakeSettings(app_->settings().bakeQuality),
                                      app::BakedLightPath{.light = path->light, .points = path->points, .keyframes = path->keyframes})
                 : app_->bakeLighting(bakedLightingPath(*this, file));
        if (!started)
            LOG_ERROR(1, "bakedLighting: ", started.error().message);
        else
            giBakedFile_ = file;
    }
}

// M10 L7b : the launch options of `orosmo bake` : `--list-scenes`, `--bake-scene NAME` (Keeper::takeOptions has checked them and
// gives --bake-lighting to the application in place of --bake-scene).
void Game::readBakeOptions()
{
    listScenes_ = false;
    bakeScene_.clear();
    for (int i = 1; i < argc_ && argv_ != nullptr; ++i)
    {
        const std::string_view arg = argv_[i] != nullptr ? argv_[i] : "";
        if (arg == "--list-scenes")
            listScenes_ = true;
        else if (arg == "--bake-scene" && i + 1 < argc_ && argv_[i + 1] != nullptr)
            bakeScene_ = argv_[++i];
    }
}

// One line per scene, in the order of their names ; with ORS_PROGRESS=1 (`orosmo bake`), `@@ors scene NAME` (the logger writes
// to the same output).
void Game::listScenes() const
{
    const char *progress = std::getenv("ORS_PROGRESS");
    const bool marked = progress != nullptr && std::string_view(progress) == "1";
    for (const auto &[name, type] : factories_)
        std::cout << (marked ? "@@ors scene " : "") << name << '\n';
    std::cout.flush();
}

void Game::checkBakeScene()
{
    if (bakeScene_.empty() || app_ == nullptr || !app_->settings().bakeLighting || !scene_ || !scene_->started_ ||
        sceneName_ != bakeScene_ || !scene_->owned_->bakedFile.empty() || app_->bakingLighting())
        return;
    if (const char *progress = std::getenv("ORS_PROGRESS"); progress != nullptr && std::string_view(progress) == "1")
        std::cout << "@@ors bake-none " << bakeScene_ << std::endl;
    fail("--bake-scene " + bakeScene_ + ": the scene declares no baked lighting file (Scene::bakedLighting) : nothing to bake");
}

// M10 L3 : the reflections of the application (added by `attach`) follow the game's settings.
void Game::applyReflections()
{
    if (app_ == nullptr)
        return;
    rd::SsrFeature *ssr = app_->reflections();
    if (ssr == nullptr)
        return;
    ssr->settings().steps = rd::ssrStepsFor(reflectionQuality_ == ReflectionQuality::Low    ? rd::SsrQuality::kLow
                                            : reflectionQuality_ == ReflectionQuality::High ? rd::SsrQuality::kHigh
                                                                                            : rd::SsrQuality::kMedium);
    ssr->settings().intensity = reflectionStrength_;
    ssr->setEnabled(reflectionsAsked_ && reflectionsOn_);
}

Game &Game::setRandomSeed(std::uint64_t seed)
{
    RandomSource &source = randomSource();
    const std::lock_guard lock(source.mutex);
    source.random.reseed(seed);
    return *this;
}

void Game::keep(std::unique_ptr<Service> service)
{
    service->board_ = &board_;
    services_.push_back(std::move(service));
}

void Game::startServices()
{
    for (const auto &owned : services_)
    {
        Service *service = owned.get();
        service->seen_ = board_.actions(); // before the thread : a press published meanwhile is not taken as already seen
        serviceThreads_.start(
            [this, service](const StopSignal &signal)
            {
                service->start();
                do
                {
                    service->previous_ = std::exchange(service->seen_, board_.actions());
                    service->update();
                } while (signal.wait(service->interval_.load()));
                service->stop();
            });
    }
}

int Game::run(const std::string &firstScene)
{
    // API-29 : --reload and --reload-scene taken out ; the scenes of the game library are known once it is loaded (attach).
    const detail::Keeper::Arguments arguments = detail::Keeper::takeOptions(*this);
    if (!arguments.error.empty())
    {
        std::cerr << arguments.error << '\n';
        return EXIT_FAILURE;
    }
    readBakeOptions();                                      // M10 L7b : --list-scenes, --bake-scene
    if (listScenes_ && !detail::Keeper::fromLibrary(*this)) // the scenes are in the program : no window
    {
        listScenes();
        return EXIT_SUCCESS;
    }
    if (!bakeScene_.empty() && !detail::Keeper::fromLibrary(*this) && !factories_.contains(bakeScene_))
    {
        std::cerr << "--bake-scene: no scene named '" << bakeScene_ << "' (see addScene)\n";
        return EXIT_FAILURE;
    }
    if (!detail::Keeper::fromLibrary(*this) && !factories_.contains(firstScene))
    {
        std::cerr << "run: no scene named '" << firstScene << "' (see addScene)\n";
        return EXIT_FAILURE;
    }
    if (auto names = checkSceneNames(); !names) // API-38 : before the window (the scenes of the game library : at attach)
    {
        std::cerr << "run: " << names.error().message << '\n';
        return EXIT_FAILURE;
    }
    if (const int checked = learnOptions(); checked >= 0) // API-33 : --check-preload (no window), --test-scenes
        return checked;
    static char fallbackName[] = "game";
    char *fallback[] = {fallbackName, nullptr};
    const int code = app::Application::main(arguments.argc > 0 ? arguments.argc : 1, arguments.argc > 0 ? arguments.argv : fallback,
                                            settings_, [this, &firstScene](app::Application &a) { return attach(a, firstScene); });
    if (arguments.help)
        detail::Keeper::printHelp();
    app_ = nullptr;
    return error_.empty() ? code : EXIT_FAILURE;
}

orosmo::core::Result<> Game::attach(app::Application &application, const std::string &requestedScene)
{
    using orosmo::core::ErrorCode;
    if (auto listed = detail::Keeper::attaching(*this, application); !listed) // API-29 : the scenes of the game library
        return std::unexpected(listed.error());
    readBakeOptions(); // M10 L7b
    if (listScenes_)   // the scenes of the game library, known now : named, then the application stops before any scene
    {
        listScenes();
        application.quit();
        return {};
    }
    if (!bakeScene_.empty() && !factories_.contains(bakeScene_))
        return orosmo::core::makeError(ErrorCode::kNotFound, "--bake-scene: no scene named '" + bakeScene_ + "' (see addScene)");
    const std::string firstScene = bakeScene_.empty() ? requestedScene : bakeScene_; // M10 L7b : the scene to bake comes first
    if (!factories_.contains(firstScene))
        return orosmo::core::makeError(ErrorCode::kNotFound, "no scene named '" + firstScene + "' (see addScene)");
    if (auto names = checkSceneNames(); !names) // API-38 : their preload files are named after them
        return std::unexpected(names.error());
    if (app_ != nullptr) // its objects and meshes belong to that application : detach first
        return orosmo::core::makeError(ErrorCode::kBusy, "Game::attach: already attached (detach first)");
    app_ = &application;
    error_.clear();
    bloomBefore_ = static_cast<std::uint8_t>(app_->bloom()); // API-40
    (void)setBloom(bloom_);
    if (reflectionsAsked_ && app_->reflections() == nullptr) // M10 L3 : before the first scene makes its shapes
    {
        if (auto added = app_->enableReflections(); added)
            reflectionsAdded_ = true;
        else
            LOG_WARNING("enableReflections: ", added.error().message, " (no reflections)");
    }
    // M10 L6 : before the first scene makes its shapes (drawn alone). M10 L7 : also for the baked lighting (without captures), and
    // to bake it (--bake-lighting : with captures).
    const bool baking = app_->settings().bakeLighting;
    if ((giAsked_ || bakedAsked_ || baking) && app_->globalIllumination() == nullptr)
    {
        rd::GiSettings gi;
        gi.probesPerFrame = giQuality_ == GlobalIlluminationQuality::Low ? 4u : giQuality_ == GlobalIlluminationQuality::High ? 16u : 8u;
        gi.captureResolution = giQuality_ == GlobalIlluminationQuality::Low ? 8u : 16u;
        gi.halfResolution = giHalf_;
        const bool dynamic = giAsked_ || baking;
        gi.dynamicUpdates = dynamic;
        auto added = app_->enableGlobalIllumination(gi);
        if (!added && dynamic && bakedAsked_ && !baking && added.error().code == ErrorCode::kUnsupported)
        {
            LOG_WARNING("enableGlobalIllumination: ", added.error().message, " (only the baked lighting is shown)");
            gi.dynamicUpdates = false;
            added = app_->enableGlobalIllumination(gi);
        }
        if (added)
        {
            giAdded_ = true;
            (*added)->setEnabled(giOn_);
        }
        else
            LOG_WARNING("enableGlobalIllumination: ", added.error().message, " (no global illumination)");
    }
    applyGlobalIlluminationHalfResolution(); // an application that already had its own
    giScene_ = nullptr;
    giReflections_.clear();
    // REN-20 : before the first scene makes its shapes (the motion blur and the TAAU have them write how they move).
    cameraBefore_ = {};
    // Réglages et état de chaque effet qui existe déjà, allumé ou non (revue de #177) : `detach` les remet tels quels.
    if (rd::DepthOfFieldFeature *dof = app_->depthOfField(); dof != nullptr)
    {
        cameraBefore_.dof = dof->settings();
        cameraBefore_.dofEnabled = dof->enabled();
    }
    if (rd::MotionBlurFeature *blur = app_->motionBlur(); blur != nullptr)
    {
        cameraBefore_.motionBlur = blur->settings();
        cameraBefore_.motionBlurEnabled = blur->enabled();
    }
    if (const rd::DynamicResolution *dynamic = app_->dynamicResolution(); dynamic != nullptr)
    {
        cameraBefore_.dynamic = dynamic->settings();
        cameraBefore_.dynamicEnabled = dynamic->enabled();
    }
    cameraBefore_.upscaler = app_->upscaler();
    cameraBefore_.renderScale = app_->renderScale();
    applyDepthOfField();
    applyMotionBlur();
    applyUpscaler();
    applyDynamicResolution();
    applyReflections();
    applyTransparencyMode();    // M10 bis L5
    applyHalfResolutionEdges(); // G1315
    areaHalfBefore_ = app_->scene().halfAreaLights();
    applyAreaLightHalfResolution(); // G1380
    readDesyncOptions();            // API-32 : the debug delay of `desyncStart`, launch options only
    desyncClock_ = 0.0;
    desyncDraw_ = desyncDelay_.seed;
    learnAttach(firstScene); // API-33 : the learned file, the setting, the automatic test
    if (const std::shared_ptr<Link> previous = link_.lock())
    {
        previous->game = nullptr;
        // Detached from a fixed step, and no picture since : the system it left there is removed now.
        if (previous->leftSystem && previous->application == &application && application.simulation().removeSystem(kFixedSystem))
            previous->leftSystem = false;
    }
    auto link = std::make_shared<Link>(Link{.game = this, .application = &application});
    link_ = link;
    auto added =
        app_->simulation().addSystem({kFixedSystem, orosmo::sim::Phase::kUpdate, 0, [this, link](orosmo::sim::StepContext &step)
                                      {
                                          if (link->game == nullptr || !scene_)
                                              return;
                                          beforeStep();
                                          inFixedStep_ = true;
                                          stepClock_ += step.dt; // the sounds of this step are at its end
                                          const auto began = std::chrono::steady_clock::now();
                                          if (scene_->started_) // API-28 : not while it waits for its preparation
                                              scene_->fixedUpdate(static_cast<float>(step.dt));
                                          // `link` : cut by a reattach, `app_` : null after a detach.
                                          const auto left = [this, &link] { return link->game == nullptr || app_ == nullptr; };
                                          for (std::size_t i = 0; !left() && i < monitors_.size(); ++i)
                                              monitors_[i]->fixedUpdate(static_cast<float>(step.dt));
                                          // API-31 : the waits of `after` this step reached, the scene's then the monitors'.
                                          if (!left() && scene_ && runWaits(*scene_))
                                              for (std::size_t i = 0; !left() && i < monitors_.size(); ++i)
                                                  if (!runWaits(*monitors_[i]))
                                                      break;
                                          inFixedStep_ = false;
                                          if (left()) // detached or reattached from a fixed step
                                              return;
                                          const double spent =
                                              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
                                          physicsNow_.stepSum += spent;
                                          physicsNow_.stepMax = std::max(physicsNow_.stepMax, spent);
                                          afterStep();
                                          for (Button &b : buttons_) // a press or release is seen by one step only
                                              b.latched = b.latchedRelease = false;
                                          const auto seen = [](Actions &actions)
                                          {
                                              for (auto &[name, action] : actions.actions_)
                                                  action.latched = action.latchedRelease = false;
                                          };
                                          seen(actions_);
                                          if (scene_)
                                              seen(scene_->actions_);
                                          for (const auto &monitor : monitors_)
                                              seen(monitor->actions_);
                                      }});
    if (!added)
    {
        app_->setBloom(static_cast<app::BloomMode>(bloomBefore_)); // API-40 : as it was
        if (std::exchange(reflectionsAdded_, false))               // M10 L3 : as it was
            app_->removeReflections();
        if (std::exchange(giAdded_, false)) // M10 L6 : as it was
            app_->removeGlobalIllumination();
        restoreCameraEffects(); // REN-20 : as it was
        app_->scene().setHalfAreaLights(areaHalfBefore_);
        app_ = nullptr; // nothing was attached
        link->game = nullptr;
        return std::unexpected(added.error());
    }
    app_->onFrameStart(
        [this, link](app::Application &running, const app::FrameTime &)
        {
            // Outside any step : what a detach from a fixed step could not remove goes now, and another game may attach.
            if (link->leftSystem && running.simulation().removeSystem(kFixedSystem))
                link->leftSystem = false;
            if (link->game == nullptr || app_ == nullptr) // detached, the application still runs
                return;
            if (updated_ != std::chrono::steady_clock::time_point{}) // interface, drawing and wait since the end of `update`
                stats_.drawMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - updated_).count();
            showExact(); // the places of the last picture are put back before anything runs
            sampleInput();
            updateDebugTools(); // its key opens or closes them, and is not seen by the game
            // Taken before the change of scene : what a scene asks while it starts waits for the next picture.
            Requests requests = takeRequests();
            pumpPreparations(); // API-27 : the scenes being prepared go on, within their time
            deliverPending();   // API-32 : what `desyncStart` of the current scene asked and that has arrived
            if (link->game == nullptr || app_ == nullptr)
                return;
            noticeReady(); // API-28 : `onSceneReady` of those that just became ready (they may ask for a change)
            if (link->game == nullptr || app_ == nullptr)
                return;
            learnFrame();                                 // API-33 : the automatic test asks for the next scene
            advanceScenes();                              // first : the requests of the scene being left are dropped ; API-28 : the waits
            runRequests(std::move(requests));             // before the rest of this picture
            if (link->game == nullptr || app_ == nullptr) // a request detached the game
                return;
            deliverBackground(); // API-37 : `then` of the works done (asked in an earlier picture)
            if (link->game == nullptr || app_ == nullptr)
                return;
            if (!deliverComputeReads()) // API-42 : the `read` of buffers and images the GPU has finished
                return;
            detail::Keeper::frameStart(*this); // API-29 : the reload key, the compilation of the scenes
            startAddonMonitors();              // A169 : those of a module started, or added, since the last picture
            if (link->game == nullptr || app_ == nullptr)
                return;
            applySceneRate();
            sampleActions(actions_);
            if (scene_)
                sampleActions(scene_->actions_);
            for (const auto &monitor : monitors_)
                sampleActions(monitor->actions_);
            publishActions();
            frameStarted_ = std::chrono::steady_clock::now(); // the steps come next
        });
    app_->onUpdate(
        [this, link](app::Application &a, const app::FrameTime &time)
        {
            if (link->game == nullptr || app_ == nullptr)
                return;
            detail::Keeper::beforeUpdate(*this); // API-29 : a new version of the scenes, after the steps of the old one
            desyncClock_ += time.dt;             // API-32 : the debug delay of `desyncStart` counts in the time of the game
            measureFrame(time);
            history_->push(0.0f, 0.0f, static_cast<float>(time.dt * 1000.0));
            feedDebugTools(time.dt);
            const double updated = stats_.updateMilliseconds;
            const double drawn = stats_.drawMilliseconds;
            stats_ = {};
            stats_.updateMilliseconds = updated;
            stats_.drawMilliseconds = drawn;
            stats_.low1 = history_->fps().low1;
            const app::SceneRenderStats &picture = a.sceneSystem().stats(); // the last `draw`
            stats_.drawCalls = picture.meshDraws + picture.instancedBatches + picture.modelDraws + picture.crowds;
            stats_.instances = picture.instances;
            if (const rd::ShadowFeature *shadows = a.shadows())
                stats_.shadowDrawCalls = shadows->stats().drawCalls;
            if (pf::Window *window = a.window())
            {
                stats_.fps = window->getFPS();
                stats_.average = window->getAverageFPS();
                stats_.min = window->getMinFPS();
                stats_.max = window->getMaxFPS();
                stats_.milliseconds = window->getElapseTimeMillisecond();
            }
            showBetween(time.alpha);
            // Any of these may detach the game : nothing of it is touched afterwards.
            const auto detached = [this, &link] { return link->game == nullptr || app_ == nullptr; };
            const auto updating = std::chrono::steady_clock::now();
            if (scene_ && scene_->started_)
                scene_->update(static_cast<float>(time.dt));
            else if (scene_) // API-28 : started anyway, waiting for its preparation
                scene_->loading(sceneProgress(sceneName_), static_cast<float>(time.dt));
            for (std::size_t i = 0; !detached() && i < monitors_.size(); ++i)
                monitors_[i]->update(static_cast<float>(time.dt));
            if (detached())
                return;
            updated_ = std::chrono::steady_clock::now();
            stats_.updateMilliseconds = std::chrono::duration<double, std::milli>(updated_ - updating).count();
            // After the updates : places and camera of the picture about to be taken (the application sets them again later, when
            // drawing ; asked now so that distances are measured from what is drawn, parents included).
            app_->world().updateTransforms();
            (void)app_->sceneSystem().applyCamera(app_->camera()); // no camera in the scene : the one of the application
            if (scene_)
            {
                applyDetails(*scene_);
                applyShadowDistances(*scene_);
                applyGlobalIllumination(*scene_);
                checkBakeScene(); // M10 L7b : may stop the application
            }
            for (const auto &monitor : monitors_)
            {
                applyDetails(*monitor);
                applyShadowDistances(*monitor);
            }
            if (!endAnimations()) // API-39 : the `Animation::onEnd` due (the code may detach the game)
                return;
            refreshComputeShapes();                   // API-42 : the shapes whose image of the GPU was swapped, before they are drawn
            updateAudio(static_cast<float>(time.dt)); // after the updates : the objects and the camera are in their places
        });
    app_->onExit(
        [this, link](app::Application &)
        {
            if (link->game != nullptr)
                detach();
        });
    // Only when this game asked for a quality (`enableShadows`) : an application given with its own settings keeps them.
    if (rd::ShadowFeature *shadows = shadowQualityAsked_ ? app_->shadows() : nullptr)
    {
        if (auto set = shadows->setSettings(shadowSettings(shadowQuality_, softShadows_));
            !set) // before any shape reads the receiver group
            fail("shadows: " + set.error().message);
        applyShadowHalfResolution();
    }
    startServices();
    startCompute(); // API-42 : the commands of the compute programs, the height planes (`Application::onRender`)
    unknownActions_.clear();
    refusedLogged_.clear();
    {
        const std::lock_guard lock(requestMutex_);
        requests_.clear();
        refused_.clear();
    }
    actionsSeen_.clear();
    board_.setActions(actionsSeen_); // a service of a new attach does not see the previous one
    for (auto &[name, action] : actions_.actions_)
    {
        action.down = action.pressed = action.released = action.latched = action.latchedRelease = false;
        action.value = 0.0f;
        action.fresh = true;
    }
    // Physics measures and declared sounds start again with this attach.
    physicsFrames_.clear();
    physicsNow_ = {};
    physics_ = {};
    stats_ = {};
    droppedAtAttach_ = app_->simulation().droppedSteps();
    loads_ = {};
    frameStarted_ = updated_ = {};
    frameStep_ = app_->simulation().stepSeconds();
    frameAlpha_ = 0.0;
    unknownSounds_.clear();
    for (auto &[name, entry] : commonSounds_.sounds_)
    {
        entry.recent.clear();
        entry.voices.clear();
    }
    (void)preloadSounds(commonSounds_, "game.sounds()");
    for (const MonitorType &type : monitorFactories_)
        if (app_ == &application)
            startMonitor(type);
    addonParts_.clear();
    if (app_ == &application)
        startAddonMonitors();
    if (app_ != &application) // the `start` of a monitor detached the game : no first scene on what is gone
        return orosmo::core::makeError(ErrorCode::kInvalidArgument, "the start of a monitor detached the game");
    nextScene_.clear();
    nextChange_ = {};
    nextPrepare_ = false;
    loadingTarget_.clear();
    readyNotices_.clear();
    switchScene(firstScene); // the first scene : at once, whatever `WhileLoading` says
    if (!error_.empty())
    {
        detach(); // services and scene stopped : a refused attach leaves nothing running
        return orosmo::core::makeError(ErrorCode::kInvalidArgument, error_);
    }
    detail::Keeper::attached(*this); // API-29
    return {};
}

void Game::startMonitor(const MonitorType &type)
{
    monitors_.push_back(type.make());
    Monitor &made = *monitors_.back(); // its place in memory stays when the list grows
    made.actions_ = type.actions;
    made.sounds_ = type.sounds;
    (void)preloadSounds(made.sounds_, "a monitor");
    made.game_ = this;
    made.serial_ = nextSerial_++;
    openLink(made);
    prepareShapes(made);
    made.started_ = true;
    made.start();
}

void Game::startAddonMonitors()
{
    // By index, and `app_` read again : the start of a monitor may start a module, add a monitor, detach the game, or attach it to
    // another application, which has started its own.
    const app::Application *const from = app_;
    for (std::size_t m = 0; app_ != nullptr && app_ == from && m < app_->modules().size(); ++m)
    {
        if (addonParts_.size() <= m)
            addonParts_.resize(m + 1, 0);
        app::ModuleContext &module = *app_->modules()[m];
        module.gameSeen_ = true;
        while (app_ == from && m < addonParts_.size() && addonParts_[m] < module.gameParts_.size())
        {
            const std::function<void(Game &)> part = module.gameParts_[addonParts_[m]++];
            part(*this);
        }
    }
}

void Game::detach()
{
    detail::Keeper::detaching(*this);  // API-29 : a compilation still running is waited for
    closeDebugTools();                 // they read the scenes : gone before them
    dropPreparations(app_ != nullptr); // before the application goes : what they made is freed
    stopScene();
    if (app_ != nullptr)
    {
        for (std::size_t i = monitors_.size(); i-- > 0;)
            release(*monitors_[i]);
        monitors_.clear();
    }
    stopCompute();    // API-42 : after the scene and the monitors (what they made is freed with them)
    stopBackground(); // API-37 : after the scene and the monitors (their works are dropped with them)
    closeAudio();
    serviceThreads_.stopAll(); // after the scene : a service sees what `stop()` published
    // Another attach registers it again. Refused during a step : removed at the next picture, or by the next attach.
    if (app_ != nullptr && !app_->simulation().removeSystem(kFixedSystem))
        if (const std::shared_ptr<Link> link = link_.lock())
            link->leftSystem = true;
    {
        const std::lock_guard lock(requestMutex_); // what they captured is released now
        requests_.clear();
        refused_.clear();
    }
    if (app_ != nullptr)
    {
        app_->setBloom(static_cast<app::BloomMode>(bloomBefore_)); // API-40 : the application's own again
        if (std::exchange(reflectionsAdded_, false))               // M10 L3 : the reflections this game added
            app_->removeReflections();
        if (!giBakedFile_.empty()) // M10 L7 : the lights in real time again
            app_->clearBakedLighting();
        giBakedFile_.clear();
        if (std::exchange(giAdded_, false)) // M10 L6 : the global illumination this game added
            app_->removeGlobalIllumination();
        giScene_ = nullptr;
        giReflections_.clear();
        if (transparencyMode_ != TransparencyMode::Sorted) // M10 bis L5 : the renderer's default again
            app_->scene().setTransparencyMode(rd::TransparencyMode::kSorted);
        if (halfEdgesAsked_)
            app_->scene().setHalfLightingEdges(rd::HalfLightingEdges::kExact);
        app_->scene().setHalfAreaLights(areaHalfBefore_);
        restoreCameraEffects(); // REN-20 : the application's own again
    }
    app_ = nullptr;
}

// ── Camera effects and render scale (REN-20, A162 point 10) ──
// Kept until `attach`, given to the application at once after ; the command line of the game wins (the application replaces
// what is given by its options). Refused values : logged, nothing changes.

Game &Game::setDepthOfField(float focusDistance, float aperture, float focalLength)
{
    if (auto checked = app::depthOfFieldSettings(focusDistance, aperture, focalLength); !checked)
    {
        LOG_WARNING("setDepthOfField: ", checked.error().message, " (nothing changed)");
        return *this;
    }
    dofAsked_ = dofOn_ = true;
    focusDistance_ = focusDistance;
    aperture_ = aperture;
    focalLength_ = focalLength;
    applyDepthOfField();
    return *this;
}

Game &Game::disableDepthOfField()
{
    dofAsked_ = true;
    dofOn_ = false;
    applyDepthOfField();
    return *this;
}

void Game::applyDepthOfField()
{
    if (app_ == nullptr || !dofAsked_)
        return;
    std::optional<rd::DepthOfFieldSettings> settings;
    if (dofOn_)
        settings = app::depthOfFieldSettings(focusDistance_, aperture_, focalLength_).value_or(rd::DepthOfFieldSettings{});
    if (auto set = app_->setDepthOfField(settings); !set)
        LOG_WARNING("setDepthOfField: ", set.error().message, " (no depth of field)");
}

Game &Game::setMotionBlur(float intensity)
{
    if (auto checked = app::motionBlurSettings(intensity); !checked)
    {
        LOG_WARNING("setMotionBlur: ", checked.error().message, " (nothing changed)");
        return *this;
    }
    motionBlurAsked_ = motionBlurOn_ = true;
    motionBlurIntensity_ = intensity;
    if (app_ != nullptr && app_->motionBlur() == nullptr)
        LOG_WARNING("setMotionBlur: call it before run / attach (the shapes made so far do not write how they move)");
    applyMotionBlur();
    return *this;
}

Game &Game::disableMotionBlur()
{
    motionBlurAsked_ = true;
    motionBlurOn_ = false;
    applyMotionBlur();
    return *this;
}

void Game::applyMotionBlur()
{
    if (app_ == nullptr || !motionBlurAsked_)
        return;
    std::optional<rd::MotionBlurSettings> settings;
    if (motionBlurOn_)
        settings = app::motionBlurSettings(motionBlurIntensity_).value_or(rd::MotionBlurSettings{});
    if (auto set = app_->setMotionBlur(settings); !set)
        LOG_WARNING("setMotionBlur: ", set.error().message, " (no motion blur)");
}

Game &Game::setDynamicResolution(float targetFrameMs, float minScale)
{
    if (auto checked = app::dynamicResolutionSettings(targetFrameMs, minScale); !checked)
    {
        LOG_WARNING("setDynamicResolution: ", checked.error().message, " (nothing changed)");
        return *this;
    }
    dynamicAsked_ = dynamicOn_ = true;
    targetFrameMs_ = targetFrameMs;
    minRenderScale_ = minScale;
    applyDynamicResolution();
    return *this;
}

Game &Game::disableDynamicResolution()
{
    dynamicAsked_ = true;
    dynamicOn_ = false;
    applyDynamicResolution();
    return *this;
}

void Game::applyDynamicResolution()
{
    if (app_ == nullptr || !dynamicAsked_)
        return;
    std::optional<rd::DynamicResolutionSettings> settings;
    if (dynamicOn_)
        settings = app::dynamicResolutionSettings(targetFrameMs_, minRenderScale_).value_or(rd::DynamicResolutionSettings{});
    if (auto set = app_->setDynamicResolution(settings); !set)
        LOG_WARNING("setDynamicResolution: ", set.error().message, " (no dynamic resolution)");
}

Game &Game::setUpscaler(Upscaler upscaler, float renderScale)
{
    if (auto checked = app::checkRenderScale(renderScale); !checked)
    {
        LOG_WARNING("setUpscaler: ", checked.error().message, " (nothing changed)");
        return *this;
    }
    if (upscaler == Upscaler::Taau && app_ != nullptr && app_->upscaler() != app::Upscaler::kTaau)
        LOG_WARNING("setUpscaler: Upscaler::Taau : call it before run / attach (the shapes made so far do not write how they move)");
    upscalerAsked_ = true;
    upscaler_ = upscaler;
    renderScale_ = renderScale;
    applyUpscaler();
    return *this;
}

void Game::applyUpscaler()
{
    if (app_ == nullptr || !upscalerAsked_)
        return;
    const app::Upscaler mode = upscaler_ == Upscaler::Fsr1   ? app::Upscaler::kFsr1
                               : upscaler_ == Upscaler::Taau ? app::Upscaler::kTaau
                                                             : app::Upscaler::kBilinear;
    if (auto set = app_->setUpscaler(mode, renderScale_); !set)
        LOG_WARNING("setUpscaler: ", set.error().message);
}

// REN-20 : l'application comme avant `attach` : d'abord les réglages de chaque effet, puis son état allumé ou éteint ; un effet
// que le jeu a créé est éteint.
void Game::restoreCameraEffects()
{
    if (dofAsked_)
    {
        rd::DepthOfFieldFeature *dof = app_->depthOfField();
        if (cameraBefore_.dof && dof != nullptr)
        {
            dof->settings() = *cameraBefore_.dof;
            dof->setEnabled(cameraBefore_.dofEnabled);
        }
        else
            (void)app_->setDepthOfField(std::nullopt);
    }
    if (motionBlurAsked_)
    {
        rd::MotionBlurFeature *blur = app_->motionBlur();
        if (cameraBefore_.motionBlur && blur != nullptr)
        {
            blur->settings() = *cameraBefore_.motionBlur;
            blur->setEnabled(cameraBefore_.motionBlurEnabled);
        }
        else
            (void)app_->setMotionBlur(std::nullopt);
    }
    if (upscalerAsked_)
        (void)app_->setUpscaler(cameraBefore_.upscaler, cameraBefore_.renderScale);
    if (dynamicAsked_)
    {
        // Par l'application : l'échelle de `setUpscaler` revient quand elle s'éteint.
        if (cameraBefore_.dynamic)
            (void)app_->setDynamicResolution(cameraBefore_.dynamic);
        if (!cameraBefore_.dynamicEnabled)
            (void)app_->setDynamicResolution(std::nullopt);
    }
}

Game &Game::setBloom(Bloom bloom)
{
    bloom_ = bloom;
    if (app_ != nullptr)
        app_->setBloom(bloom == Bloom::On ? app::BloomMode::kOn : bloom == Bloom::Off ? app::BloomMode::kOff : app::BloomMode::kAuto);
    return *this;
}

void Game::release(Scene &scene)
{
    scene.threads_.stopAll();                 // before `stop()` : nothing else writes the scene any more
    dropBackground(scene.serial_);            // API-37 : its works cancelled, the running ones waited for ; no `then` from now on
    if (std::exchange(scene.started_, false)) // API-28 : a scene that never started is not stopped
        scene.stop();
    dropBackground(scene.serial_); // those `stop()` asked for
    scene.waits_.clear();          // API-31 : never run once the scene is left (those `stop()` asked for too)
    app_->device().waitIdle();     // its meshes may still be in use by the GPU
    // The view first : its widgets and bindings may point into the scene.
    if (scene.monitor_)
    {
        if (scene.overlay_ != nullptr)
            (void)app_->removeOverlay(scene.overlay_);
        scene.overlay_ = nullptr;
    }
    else if (app_->hasUi())
    {
        app_->setGamepadNavigation(false);
        if (auto cleared = app_->views().clear(); !cleared)
            LOG_WARNING("scene change: ", cleared.error().message);
        app_->ui().setRoot(nullptr);
    }
    scn::World &world = app_->world();
    // The world takes the descendants with them : what a monitor (or the scene) keeps about those goes too.
    std::vector<Entity> gone;
    for (const Entity entity : scene.owned_->entities)
        if (world.alive(entity))
        {
            const std::vector<Entity> taken = family(world, entity);
            gone.insert(gone.end(), taken.begin(), taken.end());
            (void)world.destroy(entity);
        }
    scene.owned_->entities.clear();
    forgetDestroyed(gone, &scene);
    for (const auto &[shape, handle] : scene.owned_->meshes)
        (void)app_->resources().meshes.remove(handle);
    scene.owned_->meshes.clear();
    for (auto &unit : scene.owned_->units)
        if (unit.valid())
            (void)app_->resources().meshes.remove(std::exchange(unit, {}));
    scene.owned_->shapes.clear();
    for (const auto &[shape, handles] : scene.owned_->spare)
        for (const auto handle : handles)
            (void)app_->resources().meshes.remove(handle);
    scene.owned_->spare.clear();
    for (const auto &[entity, mesh] : scene.owned_->own)
        (void)app_->resources().meshes.remove(mesh.second);
    scene.owned_->own.clear();
    for (const auto &[entity, handle] : scene.owned_->textured)
        (void)app_->resources().meshes.remove(handle);
    scene.owned_->textured.clear();
    scene.owned_->texturedShapes.clear();
    for (const auto &[entity, lit] : scene.owned_->lightmapped) // M10 L7c-7
        (void)app_->resources().meshes.remove(lit.mesh);
    scene.owned_->lightmapped.clear();
    for (const auto &[entity, handle] : scene.owned_->models)
        (void)app_->resources().animatedModels.remove(handle);
    scene.owned_->models.clear();
    for (const auto &[entity, details] : scene.owned_->details)
        for (const auto *levels : {&details.drawn, &details.cast})
            for (const auto &level : *levels)
                (void)app_->resources().animatedModels.remove(level.model);
    scene.owned_->details.clear();
    scene.owned_->shadows.clear();
    scene.owned_->spheres.clear();
    scene.owned_->dedicated.clear();
    scene.owned_->groups.clear();
    scene.owned_->groupOf.clear();
    scene.owned_->chosen.clear();
    scene.owned_->waiting.clear(); // API-32 : nothing arrives in a scene that is gone
    if (scene.prepared_)           // API-27 : what its preparation made and it did not use
        releasePrepared(*std::exchange(scene.prepared_, {}));
    releaseCompute(scene.serial_); // API-42 : its programs, buffers, images, effects and height planes
    closeLink(scene);              // the handles it gave stop here
}

void Game::stopScene()
{
    if (!scene_ || app_ == nullptr)
        return;
    dropDesync(); // API-32 : its preparation stops first : nothing arrives in a scene being left
    learnEnd();   // API-33 : what it loaded, merged into the learned file
    release(*scene_);
    stopAllSounds();            // after `stop()` : what it played too
    smoothed_->objects.clear(); // monitors' objects are seen again at the next step
    scene_.reset();
    sceneName_.clear();
    sceneType_ = nullptr;
    board_.setSceneName({});
}

void Game::switchScene(const std::string &name, bool start)
{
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
    const auto forget = [](Actions &actions)
    {
        for (auto &[name, action] : actions.actions_)
            action.latched = action.latchedRelease = action.pressed = action.released = false;
    };
    forget(actions_);
    for (const auto &monitor : monitors_)
        forget(monitor->actions_);
    scene_ = factory->second.make();
    sceneType_ = factory->second.type;
    sceneName_ = name;
    board_.setSceneName(name);
    scene_->actions_ = factory->second.actions;
    scene_->sounds_ = factory->second.sounds; // a fresh count each time it is entered
    scene_->game_ = this;
    scene_->serial_ = nextSerial_++;
    openLink(*scene_);
    learnBegin(); // API-33
    sceneRate_ = physicsRate_;
    if (start)
        startScene();
}

void Game::startScene()
{
    Scene &scene = *scene_;
    (void)preloadSounds(scene.sounds_, "scene '" + sceneName_ + "'"); // prepared : already read
    // API-27 : what was prepared for it, used by `start` instead of reading the files ; API-36 : its `desyncStart` part learned
    // (what is left of it) read from now on, in the background.
    takePreparation(scene, sceneName_);
    prepareShapes(scene);
    scene.started_ = true;
    desyncDraw_ = desyncDelay_.seed; // API-32 : the draws of the debug delay, the same for each start (API-37 : `inBackground` too)
    scene.start();
    if (app_ != nullptr && scene_.get() == &scene)
        startDesync(scene); // API-32 : in the same picture
    if (app_ != nullptr && scene_.get() == &scene)
        learnStarted(); // API-36 : `update`, `fixedUpdate` and the callbacks are not learned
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
    const bool typing = (app_->hasUi() && app_->ui().wantsKeyboard()) || debugToolsTake(true);
    const auto set = [this](std::size_t index, bool down, bool pressedByDevice)
    {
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
        // The key of the debug tools is read while typing too : it closes them from their console.
        if (window != nullptr && (!typing || (static_cast<Key>(i) == debugToolsKey_ && debugToolsEnabled())))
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
        if (window != nullptr && !debugToolsTake(false)) // over the debug tools : theirs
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

void Game::sampleActions(Actions &actions)
{
    const pf::GamepadState *pad = app_->gamepads().first();
    for (auto &[name, action] : actions.actions_)
    {
        bool held = false;
        bool tapped = false;
        for (const std::size_t input : action.inputs)
        {
            held = held || buttons_[input].down;
            tapped = tapped || buttons_[input].pressed;
        }
        bool positive = false;
        bool negative = false;
        for (const std::size_t input : action.positive)
        {
            positive = positive || buttons_[input].down;
            tapped = tapped || buttons_[input].pressed;
        }
        for (const std::size_t input : action.negative)
        {
            negative = negative || buttons_[input].down;
            tapped = tapped || buttons_[input].pressed;
        }
        float value = (positive ? 1.0f : 0.0f) - (negative ? 1.0f : 0.0f); // each way counts once
        for (const Stick stick : action.sticks)
        {
            // `Stick` follows the order of the first axes of `platform::GamepadAxis`.
            const float tilt = pad != nullptr ? pad->axis(static_cast<pf::GamepadAxis>(stick)) : 0.0f;
            if (std::abs(tilt) > kDeadZone && std::abs(tilt) > std::abs(value))
                value = tilt;
        }
        held = held || value != 0.0f;
        const bool before = action.down;
        // A tap between two pictures presses (and releases) an action that was not held.
        // `fresh` : what was already held when the action was declared was not just pressed ; a press of this picture was.
        action.pressed = !before && (action.fresh ? tapped : held || tapped);
        action.released = !action.fresh && !held && (before || tapped);
        action.down = held;
        action.value = value != 0.0f ? std::clamp(value, -1.0f, 1.0f) : (held ? 1.0f : 0.0f);
        action.latched = action.latched || action.pressed;
        action.latchedRelease = action.latchedRelease || action.released;
        action.fresh = false;
    }
}

void Game::publishActions()
{
    for (auto &[name, seen] : actionsSeen_)
        seen.down = false;
    // One declaration per name : the scene hides a monitor's, which hides the common one, presses and releases included.
    std::map<std::string_view, const Actions::Action *> visible;
    const auto add = [&visible](const Actions &actions)
    {
        for (const auto &[name, action] : actions.actions_)
            visible.insert_or_assign(name, &action);
    };
    add(actions_);
    for (const auto &monitor : monitors_)
        add(monitor->actions_);
    if (scene_)
        add(scene_->actions_);
    for (const auto &[name, action] : visible)
    {
        Board::ActionSeen &seen = actionsSeen_[std::string(name)];
        seen.down = action->down;
        seen.presses += action->pressed ? 1u : 0u;
        seen.releases += action->released ? 1u : 0u;
    }
    board_.setActions(actionsSeen_);
}

const Actions::Action *Game::findAction(const Scene &owner, std::string_view name)
{
    if (const auto found = owner.actions_.actions_.find(name); found != owner.actions_.actions_.end())
        return &found->second;
    if (const auto found = actions_.actions_.find(name); found != actions_.actions_.end())
        return &found->second;
    const std::string message =
        "unknown action '" + std::string(name) + "' in scene '" + sceneName_ + "' (static void actions, game.actions())";
    if (strictActions_)
        fail(message);
    else if (unknownActions_.emplace(name).second)
        LOG_WARNING(message);
    return nullptr;
}

orosmo::core::TaskSystem &Game::tasks()
{
    if (!tasks_)
        tasks_ = std::make_unique<orosmo::core::TaskSystem>(threadCount_);
    return *tasks_;
}

Game::Requests Game::takeRequests()
{
    Requests taken;
    const std::lock_guard lock(requestMutex_);
    taken.asked.swap(requests_);
    taken.refused.swap(refused_);
    return taken;
}

void Game::runRequests(Requests requests)
{
    for (const std::string &call : requests.refused)
    {
        const std::string message = "'" + call + "' called from a thread of every / startThread / Service / background in scene '" +
                                    sceneName_ + "' : refused (use onMainThread)";
        if (strictThreads_)
            fail(message);
        else if (refusedLogged_.insert(call).second)
            LOG_WARNING(message);
    }
    for (auto &[serial, code] : requests.asked)
    {
        const bool alive = (scene_ && scene_->serial_ == serial) ||
                           std::any_of(monitors_.begin(), monitors_.end(), [serial](const auto &m) { return m->serial_ == serial; });
        if (alive && code)
            code();
    }
}

void Game::beforeStep()
{
    if (!smoothing_)
        return;
    scn::World &world = app_->world();
    const auto see = [&](const Scene &owner)
    {
        for (const Entity entity : owner.owned_->entities)
        {
            const scn::Transform *t = std::as_const(world).transform(entity);
            if (t == nullptr)
                continue;
            Smoothed::Object &object = smoothed_->objects[keyOf(entity)];
            object.entity = entity;
            object.previous = Smoothed::of(*t);
            object.stepped = true;
        }
    };
    if (scene_)
        see(*scene_);
    for (const auto &monitor : monitors_)
        see(*monitor);
}

void Game::afterStep()
{
    if (!smoothing_)
        return;
    const scn::World &world = app_->world();
    for (auto it = smoothed_->objects.begin(); it != smoothed_->objects.end();)
    {
        const scn::Transform *t = world.transform(it->second.entity);
        if (t == nullptr || !it->second.stepped) // gone
        {
            it = smoothed_->objects.erase(it);
            continue;
        }
        it->second.current = Smoothed::of(*t);
        it->second.stepped = false;
        ++it;
    }
}

void Game::showBetween(double alpha)
{
    if (!smoothing_)
        return;
    scn::World &world = app_->world();
    const double a = std::clamp(alpha, 0.0, 1.0);
    for (auto &[key, object] : smoothed_->objects)
    {
        if (object.previous == object.current)
            continue; // the physics did not move it
        const scn::Transform *now = std::as_const(world).transform(object.entity);
        if (now == nullptr || !(Smoothed::of(*now) == object.current))
            continue; // gone, or moved since the step : left where it was put
        object.shown.position = object.previous.position + (object.current.position - object.previous.position) * a;
        object.shown.rotation = glm::slerp(object.previous.rotation, object.current.rotation, a);
        object.shown.scale = object.previous.scale + (object.current.scale - object.previous.scale) * a;
        Smoothed::write(*world.editTransform(object.entity), object.shown);
        object.applied = true;
    }
}

void Game::showExact()
{
    scn::World &world = app_->world();
    for (auto &[key, object] : smoothed_->objects)
    {
        if (!object.applied)
            continue;
        object.applied = false;
        const scn::Transform *now = std::as_const(world).transform(object.entity);
        if (now == nullptr)
            continue;
        // Each coordinate on its own : what `update` changed since wins, the rest goes back to the exact state.
        const Smoothed::Place seen = Smoothed::of(*now);
        scn::Transform *t = world.editTransform(object.entity);
        for (int axis = 0; axis < 3; ++axis)
        {
            if (seen.position[axis] == object.shown.position[axis])
                t->position[axis] = object.current.position[axis];
            if (seen.scale[axis] == object.shown.scale[axis])
                t->scale[axis] = object.current.scale[axis];
        }
        if (seen.rotation == object.shown.rotation)
            t->rotation = object.current.rotation;
    }
}

Entity Game::track(Scene &owner, Entity entity)
{
    if (entity == scn::kNullEntity)
        fail("the object could not be created");
    else if (!grafted_.isNull() && keyOf(entity) == keyOf(grafted_))
        grafted_ = {}; // API-32 : a placeholder filled, made by this scene already
    else
        owner.owned_->entities.push_back(entity);
    return owner.handle(entity);
}

namespace
{
// API-32 : `component` on the placeholder `graft` (taken once ; its place stays, the one given is not used), else on a new object.
template <class T>
scn::Entity spawnInto(app::Application &application, Entity &graft, Entity &grafted, scn::ComponentType<T> type, const T &component,
                      const scn::Transform &transform)
{
    if (graft.isNull())
        return application.spawn(component, transform);
    const scn::Entity target = std::exchange(graft, {});
    if (!application.world().alive(target) || application.world().add(target, type, component) == nullptr)
        return scn::kNullEntity;
    grafted = target;
    return target;
}
} // namespace

scn::Entity Game::spawnHere(const app::MeshRenderer &renderer, const scn::Transform &transform)
{
    return spawnInto(*app_, graft_, grafted_, app_->components().mesh, renderer, transform);
}

scn::Entity Game::spawnHere(const app::AnimatedModelComponent &model, const scn::Transform &transform)
{
    return spawnInto(*app_, graft_, grafted_, app_->components().animatedModel, model, transform);
}

namespace
{
// `path` as given if it exists, else among the resources of the application.
std::filesystem::path assetPath(const app::Application &application, const std::string &path)
{
    std::error_code ignored;
    const std::filesystem::path given(path);
    return given.is_absolute() || std::filesystem::exists(given, ignored) ? given : application.resourcePath(given);
}
} // namespace

Entity Game::spawnTextured(Scene &owner, int kind, const Shape &shape, std::span<const std::byte> encoded)
{
    auto loader = app_->modelLoader();
    if (!loader)
    {
        fail("texture: " + loader.error().message);
        return scn::kNullEntity;
    }
    const std::size_t cached = (*loader)->textures().size();
    auto texture = encoded.empty() ? (*loader)->textures().load(assetPath(*app_, shape.texture))
                                   : (*loader)->textures().loadFromMemory(shape.texture, encoded);
    if (encoded.empty() && (*loader)->textures().size() > cached)
        ++loads_.fromFiles; // API-27 : a file read now (a prepared one is in the cache already)
    if (!texture)
    {
        fail("texture " + shape.texture + ": " + texture.error().message);
        return scn::kNullEntity;
    }
    return spawnWithTexture(owner, kind, shape, *texture);
}

namespace
{
// The material of a textured shape (or of a shape of an object file with clearcoat, sheen or parallax, M10 bis L8).
rd::PbrMaterialDesc shapeMaterial(const Shape &shape, std::shared_ptr<rd::Texture> texture, std::string name)
{
    rd::PbrMaterialDesc material;
    material.name = std::move(name);
    material.params.baseColorFactor = {shape.color.r, shape.color.g, shape.color.b, shape.color.a};
    material.params.metallic = 0.0f;
    material.params.roughness = 0.8f;
    material.maps[static_cast<std::size_t>(rd::PbrMap::kBaseColor)] = std::move(texture);
    return material;
}

// M10 bis L8 : the layers of an object file that change the picture of a shape (M10 bis L9 : transmission, with its volume and
// ior). A layer without effect (clearcoat factor 0, black sheen, depth 0, transmission 0) keeps the shape on the path of the
// ordinary shapes, with its surface settings (`setRoughness`, `setMetallic`).
bool drawsClearcoat(const orosmo::assets::MaterialExtras &e) { return e.clearcoat.factor.value_or(0.0f) > 0.0f; }
bool drawsSheen(const orosmo::assets::MaterialExtras &e)
{
    const orosmo::core::Vec3 color = e.sheen.colorFactor.value_or(orosmo::core::Vec3(0.0f));
    return color.x > 0.0f || color.y > 0.0f || color.z > 0.0f;
}
bool drawsParallax(const orosmo::assets::LoadedObject &o)
{
    return o.materialExtras.parallax && !o.heightMap.empty() && o.materialExtras.parallax->heightScale > 0.0f;
}
bool drawsTransmission(const orosmo::assets::MaterialExtras &e) { return e.transmission.factor.value_or(0.0f) > 0.0f; }
bool drawsLayers(const orosmo::assets::LoadedObject &o)
{
    return drawsClearcoat(o.materialExtras) || drawsSheen(o.materialExtras) || drawsParallax(o) || drawsTransmission(o.materialExtras);
}

// Key of a height map read with its object file : the content is part of it (two files of the same name, from two asset folders,
// keep their own map ; the same bytes share the texture), as `RenderModel` does for the images inside a glTF.
std::string heightMapKey(const std::string &name, std::span<const std::byte> bytes)
{
    orosmo::core::Fnv1a hash;
    for (const std::byte b : bytes)
        hash.byte(std::to_integer<std::uint8_t>(b));
    char digest[17];
    static constexpr char kHex[] = "0123456789abcdef";
    std::uint64_t value = hash.value();
    for (int i = 15; i >= 0; --i, value >>= 4)
        digest[i] = kHex[value & 0xF];
    digest[16] = '\0';
    return "asset:" + name + "#heightMap#" + std::to_string(bytes.size()) + "-" + digest;
}
} // namespace

Entity Game::spawnWithTexture(Scene &owner, int kind, const Shape &shape, std::shared_ptr<rd::Texture> texture)
{
    return spawnPbrShape(owner, kind, shape,
                         shapeMaterial(shape, std::move(texture), shape.texture.empty() ? std::string("gpu-image") : shape.texture));
}

Entity Game::spawnLayeredShape(Scene &owner, int kind, const Shape &shape, const orosmo::assets::LoadedObject &object,
                               const std::string &name)
{
    auto loader = app_->modelLoader();
    if (!loader)
    {
        fail("object " + name + ": " + loader.error().message);
        return scn::kNullEntity;
    }
    std::shared_ptr<rd::Texture> texture;
    if (!object.shapeTexture.empty())
    {
        auto loaded = (*loader)->textures().loadFromMemory(shape.texture, object.shapeTexture);
        if (!loaded)
        {
            fail("object " + name + ": texture: " + loaded.error().message);
            return scn::kNullEntity;
        }
        texture = *loaded;
    }
    rd::PbrMaterialDesc material = shapeMaterial(shape, std::move(texture), "object:" + name);
    // The fields given ; the others keep Khronos' defaults (as `applyMaterialExtras` does for a mesh).
    const orosmo::assets::MaterialExtras &e = object.materialExtras;
    if (drawsClearcoat(e))
    {
        material.clearcoat = true;
        material.params.clearcoat = e.clearcoat.factor.value_or(0.0f);
        material.params.clearcoatRoughness = e.clearcoat.roughnessFactor.value_or(0.0f);
    }
    if (drawsSheen(e))
    {
        material.sheen = true;
        const orosmo::core::Vec3 color = e.sheen.colorFactor.value_or(orosmo::core::Vec3(0.0f));
        material.params.sheenColor = {color.x, color.y, color.z};
        material.params.sheenRoughness = e.sheen.roughnessFactor.value_or(0.0f);
    }
    if (drawsTransmission(e))
    {
        // M10 bis L9 : the glass of the shape (Khronos' defaults for what the file does not give : ior 1.5, thin walls, no tint).
        material.transmission = true;
        material.params.transmission = std::min(*e.transmission.factor, 1.0f);
        material.params.ior = std::max(e.ior.value_or(1.5f), 1.0f);
        material.params.thickness = std::max(e.volume.thicknessFactor.value_or(0.0f), 0.0f);
        material.params.attenuationDistance = std::max(e.volume.attenuationDistance.value_or(0.0f), 0.0f);
        const orosmo::core::Vec3 tint = e.volume.attenuationColor.value_or(orosmo::core::Vec3(1.0f));
        material.params.attenuationColor = glm::clamp(glm::vec3(tint.x, tint.y, tint.z), glm::vec3(0.0f), glm::vec3(1.0f));
        material.params.roughness = shape.roughness.value_or(0.05f); // a smooth glass unless the shape says otherwise
        material.params.metallic = shape.metallic.value_or(0.0f);
    }
    if (drawsParallax(object))
    {
        orosmo::assets::TextureRequest request;
        request.role = orosmo::assets::TextureRole::kData;
        auto height = (*loader)->textures().loadFromMemory(heightMapKey(name, object.heightMap), object.heightMap, request);
        if (!height)
        {
            fail("object " + name + ": heightMap: " + height.error().message);
            return scn::kNullEntity;
        }
        material.maps[static_cast<std::size_t>(rd::PbrMap::kHeight)] = *height;
        material.params.heightScale = e.parallax->heightScale;
        material.params.parallaxMinSteps = static_cast<std::uint32_t>(e.parallax->minSteps);
        material.params.parallaxMaxSteps = static_cast<std::uint32_t>(e.parallax->maxSteps);
    }
    return spawnPbrShape(owner, kind, shape, material);
}

Entity Game::spawnPbrShape(Scene &owner, int kind, const Shape &shape, const rd::PbrMaterialDesc &material)
{
    rd::MeshBuilder builder(rd::MeshLayout::kPbr);
    if (kind == kCube)
        builder.addBox(shape.size * 0.5f);
    else if (kind == kSphere)
        builder.addSphere(shape.size * 0.5f);
    else
        builder.addPlane({shape.size.x, shape.size.z});
    auto mesh = app_->addMesh(builder, material);
    if (!mesh)
    {
        fail("textured shape: " + mesh.error().message);
        return scn::kNullEntity;
    }
    app::MeshRenderer renderer;
    renderer.mesh = *mesh;
    renderer.castShadows = app_->shadows() != nullptr && kind != kPlane;
    renderer.emissiveShape = emissiveShapeOf(kind); // M10 L5
    const Entity entity = track(owner, spawnHere(renderer, at(shape.position)));
    if (entity == scn::kNullEntity)
        (void)app_->resources().meshes.remove(*mesh);
    else
    {
        owner.owned_->textured.emplace(keyOf(entity), *mesh);
        owner.owned_->texturedShapes.emplace(keyOf(entity), std::pair{kind, shape.size}); // M10 L7c-7 : to make it again with UV2
        owner.owned_->spheres.emplace(keyOf(entity), sphereOfShape(kind, shape.size));
    }
    return entity;
}

namespace
{
ShapeKey shapeKey(int kind, const Shape &shape)
{
    return {kind, shape.size.x, shape.size.y, shape.size.z, shape.color.r, shape.color.g, shape.color.b, shape.color.a};
}
} // namespace

orosmo::core::Handle<rd::Mesh> Game::buildShapeMesh(int kind, Vec3 size, const glm::vec4 &color, bool instanced, bool lightmapUvs)
{
    rd::MeshBuilder builder(rd::MeshLayout::kColored);
    if (lightmapUvs) // M10 L7c-7 : analytic lightmap UVs (L7c-1) ; the application keeps the geometry for the bake
        builder.enableLightmapUvs();
    if (kind == kCube)
        builder.addBox(size * 0.5f, color);
    else if (kind == kSphere)
        builder.addSphere(size * 0.5f, color);
    else
        builder.addPlane({size.x, size.z}, color);
    auto mesh = app_->addMesh(builder);
    if (!mesh)
    {
        fail("shape: " + mesh.error().message);
        return {};
    }
    // The default programs do not read shadows : the shapes get the receiving variants, one per set of definitions, made once
    // (`ShadowFeature::receiverProgramWith`, API-26) : a shape of a kind already seen compiles nothing.
    if (rd::ShadowFeature *shadows = app_->shadows())
    {
        const std::vector<rd::Define> defines = app_->scene().shaderDefines();
        auto receiver = shadows->receiverProgramWith(defines);
        auto instancedReceiver = instanced ? shadows->receiverProgramWith(defines, true) : receiver;
        rd::Mesh *made = app_->mesh(*mesh);
        if (!receiver || !instancedReceiver || made == nullptr)
        {
            fail("shadows: " + (!receiver            ? receiver.error().message
                                : !instancedReceiver ? instancedReceiver.error().message
                                                     : std::string("the mesh is gone")));
            (void)app_->resources().meshes.remove(*mesh);
            return {};
        }
        made->setProgram(*receiver);
        if (instanced)
            made->setInstancedProgram(*instancedReceiver);
        made->setMaterialGroup(shadows->receiverGroup());
        // G1295 : ces variantes suivent les définitions de la scène (éclairage global éteint ou rallumé pendant le jeu...).
        if (auto followed = app_->followSceneDefines(*mesh); !followed)
        {
            fail("shadows: " + followed.error().message);
            (void)app_->resources().meshes.remove(*mesh);
            return {};
        }
    }
    return *mesh;
}

orosmo::core::Handle<rd::Mesh> Game::unitMesh(Scene &owner, int kind)
{
    Scene::Owned::MeshHandle &unit = owner.owned_->units[static_cast<std::size_t>(kind)];
    if (!unit.valid() || !app_->resources().meshes.contains(unit))
        unit = buildShapeMesh(kind, Vec3{1.0f}, glm::vec4(1.0f), true);
    return unit;
}

orosmo::core::Handle<rd::Mesh> Game::singleMesh(Scene &owner, const Scene::Owned::Key &key)
{
    const int kind = std::get<0>(key);
    const Vec3 size{std::get<1>(key), std::get<2>(key), std::get<3>(key)};
    const glm::vec4 color{std::get<4>(key), std::get<5>(key), std::get<6>(key), std::get<7>(key)};
    if (app_->shadows() != nullptr) // its own mesh : a shadow is cast per mesh, and any shape may be asked to cast one
    {
        if (auto &spare = owner.owned_->spare[key]; !spare.empty())
        {
            const Scene::Owned::MeshHandle handle = spare.back();
            spare.pop_back();
            return handle;
        }
        return buildShapeMesh(kind, size, color, false);
    }
    if (const auto found = owner.owned_->meshes.find(key); found != owner.owned_->meshes.end())
        return found->second;
    const Scene::Owned::MeshHandle made = buildShapeMesh(kind, size, color, false);
    if (made.valid())
        owner.owned_->meshes.emplace(key, made);
    return made;
}

namespace
{
// What `MeshRenderer` gives an instanced shape : the unit mesh, its size (a plane : x and z) and colour.
void drawInstanced(app::MeshRenderer &renderer, orosmo::core::Handle<rd::Mesh> unit, int kind, const ShapeKey &key)
{
    renderer.mesh = unit;
    renderer.mode = app::DrawMode::kInstanced;
    renderer.size = {std::get<1>(key), kind == kPlane ? 1.0f : std::get<2>(key), std::get<3>(key)};
    renderer.color = {std::get<4>(key), std::get<5>(key), std::get<6>(key), std::get<7>(key)};
}
} // namespace

Entity Game::spawnShape(Scene &owner, int kind, const Shape &shape, std::span<const std::byte> encoded)
{
    const float values[] = {shape.position.x, shape.position.y, shape.position.z, shape.size.x,  shape.size.y,
                            shape.size.z,     shape.color.r,    shape.color.g,    shape.color.b, shape.color.a};
    if (!std::all_of(std::begin(values), std::end(values), [](float v) { return std::isfinite(v); }))
    {
        fail("shape: position, size and colour must be finite numbers");
        return scn::kNullEntity;
    }
    if (shape.image) // API-42 : an image of the GPU, nothing to read
        return spawnImageShape(owner, kind, shape);
    // API-32 : asked in `desyncStart`, its picture not read yet : the shape waits for it.
    if (!shape.texture.empty() && encoded.empty())
    {
        const std::filesystem::path file = assetPath(*app_, shape.texture);
        if (const auto job = collect(owner, Preload::Kind::Texture, shape.texture, file.generic_string(), file))
        {
            Scene::Waiting waiting{.kind = Preload::Kind::Texture,
                                   .name = shape.texture,
                                   .key = file.generic_string(),
                                   .job = *job,
                                   .due = desyncDue(),
                                   .shapeKind = kind,
                                   .shape = shape};
            return owner.waitFor(std::move(waiting), Position(shape.position), Vec3{1.0f});
        }
    }
    // API-40 : `Shape::glow`, as `setGlow` (a plain shape that glows is drawn alone).
    // M10 L5 : `Glow::emissiveLighting`, as `setEmissiveLighting`.
    const auto glowing = [this, &owner, &shape](Entity made)
    {
        if (made.isNull())
            return made;
        if (shape.glow.emissiveLighting)
            if (app::MeshRenderer *renderer = app_->world().get(made, app_->components().mesh))
                renderer->emissiveLighting = true;
        if (shape.glow.strength == 0.0f)
            return made;
        const Glow &g = shape.glow;
        if (!std::isfinite(g.strength) || g.strength < 0.0f || !std::isfinite(g.color.r) || !std::isfinite(g.color.g) ||
            !std::isfinite(g.color.b))
            LOG_WARNING("shape: the strength of its glow is 0 or more, its colour finite (no glow)");
        else
            (void)owner.applyGlow(made, orosmo::core::Vec4{std::max(g.color.r, 0.0f) * g.strength, std::max(g.color.g, 0.0f) * g.strength,
                                                           std::max(g.color.b, 0.0f) * g.strength, 1.0f});
        return made;
    };
    if (!shape.texture.empty() || !encoded.empty())
    {
        if (shape.roughness || shape.metallic) // M10 L3
            LOG_WARNING("shape: a textured shape keeps the roughness and metallic of its material (Shape::roughness and metallic ignored)");
        return glowing(spawnTextured(owner, kind, shape, encoded));
    }
    const Scene::Owned::Key key = shapeKey(kind, shape);
    const bool shadowed = app_->shadows() != nullptr;
    const bool casts = shadowed && kind != kPlane; // a ground only receives
    // API-26 : drawn with the others of its kind, in one call, unless the scene asks for auxiliary outputs (motion, object
    // identifier...) that the instanced program does not write (G692) : then alone, as before.
    const bool instanced = !shapesAlone(); // M10 L6 : nor with global illumination (its captures replay single draws)
    const Scene::Owned::MeshHandle handle = instanced ? unitMesh(owner, kind) : singleMesh(owner, key);
    if (!handle.valid())
        return scn::kNullEntity;
    app::MeshRenderer renderer;
    renderer.mesh = handle;
    renderer.castShadows = casts;
    renderer.emissiveShape = emissiveShapeOf(kind); // M10 L5
    if (instanced)
        drawInstanced(renderer, handle, kind, key);
    const Entity entity = track(owner, spawnHere(renderer, at(shape.position)));
    if (entity == scn::kNullEntity)
    {
        if (!instanced && shadowed)
            owner.owned_->spare[key].push_back(handle);
        return entity;
    }
    owner.owned_->spheres.emplace(keyOf(entity), sphereOfShape(kind, shape.size));
    owner.owned_->shapes.emplace(keyOf(entity), key);
    if (!instanced && shadowed)
        owner.owned_->own.emplace(keyOf(entity), std::pair{key, handle});
    if (shape.roughness) // M10 L3
        owner.setRoughness(entity, *shape.roughness);
    if (shape.metallic)
        owner.setMetallic(entity, *shape.metallic);
    return glowing(entity);
}

void Game::prepareShapes(Scene &owner)
{
    // Not with auxiliary outputs : the shapes are then drawn alone (G692), each with a mesh at its size.
    if (!warmUp_ || app_ == nullptr || shapesAlone())
        return;
    if (owner.owned_->units[0].valid() && owner.owned_->units[1].valid() && owner.owned_->units[2].valid())
        return; // made and prepared by its preparation (API-27)
    std::array<Scene::Owned::MeshHandle, 3> units{};
    for (const int kind : {kCube, kSphere, kPlane})
        if (!(units[static_cast<std::size_t>(kind)] = unitMesh(owner, kind)).valid())
            return; // failed : the game stops
    app_->sceneSystem().prepare(units);
}

void Game::adoptUnits(Scene &scene, std::array<orosmo::core::Handle<rd::Mesh>, 3> &units)
{
    for (std::size_t kind = 0; kind < units.size(); ++kind) // made by a preparation (API-27) : the scene's own from now on
        if (const Scene::Owned::MeshHandle unit = std::exchange(units[kind], {}); unit.valid() && app_->resources().meshes.contains(unit))
        {
            if (scene.owned_->units[kind].valid()) // API-28 : made already (shapes of `loading`) : that one stays
                (void)app_->resources().meshes.remove(unit);
            else
                scene.owned_->units[kind] = unit;
        }
}

bool Game::setShapeInstanced(Scene &owner, Entity shape, bool instanced)
{
    app::MeshRenderer *renderer = app_->world().get(shape, app_->components().mesh);
    const auto found = owner.owned_->shapes.find(keyOf(shape));
    if (renderer == nullptr || found == owner.owned_->shapes.end())
        return false; // a model, a light, a textured shape (drawn alone, G352), or not of this scene
    if (owner.owned_->lightmapped.contains(keyOf(shape)))
        return true; // M10 L7c-7 : drawn alone with its lightmap mesh while it contributes (`setContributeGI(false)` first)
    const Scene::Owned::Key key = found->second;
    const int kind = std::get<0>(key);
    const bool now = renderer->mode == app::DrawMode::kInstanced;
    if (now == instanced)
        return true;
    if (instanced)
    {
        const Scene::Owned::MeshHandle unit = unitMesh(owner, kind);
        if (!unit.valid())
            return true;                                              // failed : the game stops
        renderer = app_->world().get(shape, app_->components().mesh); // read again once the mesh is made
        drawInstanced(*renderer, unit, kind, key);
        if (const auto own = owner.owned_->own.find(keyOf(shape)); own != owner.owned_->own.end())
        {
            owner.owned_->spare[own->second.first].push_back(own->second.second); // for the next identical one
            owner.owned_->own.erase(own);
        }
        return true;
    }
    const Scene::Owned::MeshHandle single = singleMesh(owner, key);
    if (!single.valid())
        return true;
    renderer = app_->world().get(shape, app_->components().mesh);
    renderer->mesh = single;
    renderer->mode = app::DrawMode::kSingle;
    renderer->size = Vec3{1.0f}; // the size and colour are in its own mesh
    renderer->color = glm::vec4(1.0f);
    if (app_->shadows() != nullptr)
        owner.owned_->own.emplace(keyOf(shape), std::pair{key, single});
    return true;
}

// M10 L7c-7 : a shape that contributes is drawn alone with a mesh of its own made with lightmap UVs (the application keeps its
// geometry for the bake) ; a textured one keeps its material. Back : the mesh it had (instanced again if it was).
bool Game::setShapeLightmapped(Scene &owner, Entity shape, bool lightmapped)
{
    Scene::Owned &o = *owner.owned_;
    const std::uint64_t key = keyOf(shape);
    app::MeshRenderer *renderer = app_->world().get(shape, app_->components().mesh);
    if (renderer == nullptr)
        return false;
    const auto lit = o.lightmapped.find(key);
    if (lightmapped == (lit != o.lightmapped.end()))
        return true;
    const auto plain = o.shapes.find(key);
    const auto textured = o.textured.find(key);
    const auto texturedShape = o.texturedShapes.find(key);
    if (!lightmapped)
    {
        const Scene::Owned::Lightmapped was = lit->second;
        o.lightmapped.erase(lit);
        if (plain != o.shapes.end())
        {
            const Scene::Owned::MeshHandle single = singleMesh(owner, plain->second);
            if (!single.valid())
                return true; // failed : the game stops
            renderer = app_->world().get(shape, app_->components().mesh);
            renderer->mesh = single;
            renderer->mode = app::DrawMode::kSingle;
            if (app_->shadows() != nullptr)
                o.own.emplace(key, std::pair{plain->second, single});
            if (was.wasInstanced)
                (void)setShapeInstanced(owner, shape, true);
        }
        else if (textured != o.textured.end())
            renderer->mesh = textured->second;
        app_->device().waitIdle(); // the GPU may still read it
        (void)app_->resources().meshes.remove(was.mesh);
        return true;
    }
    Scene::Owned::MeshHandle made;
    if (plain != o.shapes.end())
    {
        const Scene::Owned::Key &k = plain->second;
        made = buildShapeMesh(std::get<0>(k), Vec3{std::get<1>(k), std::get<2>(k), std::get<3>(k)},
                              glm::vec4{std::get<4>(k), std::get<5>(k), std::get<6>(k), std::get<7>(k)}, false, true);
    }
    else if (textured != o.textured.end() && texturedShape != o.texturedShapes.end())
    {
        const rd::Mesh *before = app_->mesh(textured->second);
        if (before == nullptr)
            return false;
        const auto [kind, size] = texturedShape->second;
        rd::MeshBuilder builder(rd::MeshLayout::kPbr);
        builder.enableLightmapUvs();
        if (kind == kCube)
            builder.addBox(size * 0.5f);
        else if (kind == kSphere)
            builder.addSphere(size * 0.5f);
        else
            builder.addPlane({size.x, size.z});
        auto mesh = app_->addMesh(builder);
        if (!mesh)
        {
            fail("setContributeGI: " + mesh.error().message);
            return false;
        }
        if (rd::Mesh *after = app_->mesh(*mesh))
            after->setMaterial(before->material()); // the same material (texture, image of the GPU), its faces and blending
        made = *mesh;
    }
    else
        return false;
    if (!made.valid())
        return false;
    renderer = app_->world().get(shape, app_->components().mesh); // read again once the mesh is made
    const bool wasInstanced = renderer->mode == app::DrawMode::kInstanced;
    if (const auto own = o.own.find(key); own != o.own.end())
    {
        o.spare[own->second.first].push_back(own->second.second); // for the next identical one
        o.own.erase(own);
    }
    renderer->mesh = made;
    renderer->mode = app::DrawMode::kSingle;
    renderer->size = Vec3{1.0f}; // the size and colour are in its own mesh
    renderer->color = glm::vec4(1.0f);
    o.lightmapped.emplace(key, Scene::Owned::Lightmapped{made, wasInstanced});
    return true;
}

// ── Scene ────────────────────────────────────────────────────────────────────

bool Game::allowedOnThread(const char *call)
{
    if (!freeThread)
        return true;
    const std::lock_guard lock(requestMutex_);
    refused_.emplace_back(call);
    return false;
}

bool Scene::allowedHere(const char *call) const { return game_->allowedOnThread(call); }

void Scene::onMainThread(std::function<void()> code)
{
    const std::lock_guard lock(game_->requestMutex_);
    game_->requests_.emplace_back(serial_, std::move(code));
}

void Scene::parallelFor(std::size_t count, const std::function<void(std::size_t)> &fn, std::size_t grain)
{
    if (!allowedHere("parallelFor") || count == 0)
        return;
    if (grain == 0 && count < 8)
    {
        for (std::size_t i = 0; i < count; ++i)
            fn(i);
        return;
    }
    orosmo::core::TaskSystem &tasks = game_->tasks();
    if (grain == 0) // about four batches per thread, this one included
        grain = std::max<std::size_t>(1, count / (4u * (tasks.threadCount() + 1u)));
    tasks.parallelFor(count, grain, fn);
}

void Scene::parallelForEven(std::size_t count, const std::function<void(std::size_t)> &fn, std::size_t parts)
{
    if (!allowedHere("parallelForEven") || count == 0)
        return;
    orosmo::core::TaskSystem &tasks = game_->tasks();
    if (parts == 0)
        parts = tasks.threadCount() + 1u;
    parts = std::min(parts, count);
    // Exactly `parts` shares, whose sizes differ by one at most.
    const std::size_t share = count / parts;
    const std::size_t larger = count % parts;
    tasks.parallelFor(parts, 1,
                      [&](std::size_t part)
                      {
                          const std::size_t begin = part * share + std::min(part, larger);
                          const std::size_t end = begin + share + (part < larger ? 1u : 0u);
                          for (std::size_t i = begin; i < end; ++i)
                              fn(i);
                      });
}

app::Application &Scene::app()
{
    assert(game_ != nullptr && game_->app_ != nullptr && "engine calls belong in start() or later, not in the constructor");
    return *game_->app_;
}

Entity Scene::cube(const Shape &shape)
{
    const Entity entity = allowedHere("cube") ? game_->spawnShape(*this, kCube, shape) : Entity{};
    game_->noteShape(entity, shape.size * 0.5f);
    return note(entity, ObjectKind::Cube);
}
Entity Scene::sphere(const Shape &shape)
{
    const Entity entity = allowedHere("sphere") ? game_->spawnShape(*this, kSphere, shape) : Entity{};
    game_->noteShape(entity, shape.size * 0.5f);
    return note(entity, ObjectKind::Sphere);
}
Entity Scene::plane(const Shape &shape)
{
    const Entity entity = allowedHere("plane") ? game_->spawnShape(*this, kPlane, shape) : Entity{};
    game_->noteShape(entity, {shape.size.x * 0.5f, 0.0f, shape.size.z * 0.5f});
    return note(entity, ObjectKind::Plane);
}

Entity Game::placeModel(orosmo::core::Handle<orosmo::anim::AnimatedModel> handle, const ModelDesc &desc)
{
    app::AnimatedModelComponent component;
    component.model = handle;
    component.castShadows = app_->shadows() != nullptr;
    scn::Transform transform = at(desc.position);
    transform.scale = Position(desc.scale);
    return spawnHere(component, transform);
}

// A model made (or not : the failure stops the game with `call`), placed and kept by the scene.
Entity Scene::placeLoaded(orosmo::core::Result<orosmo::core::Handle<orosmo::anim::AnimatedModel>> loaded, const ModelDesc &desc,
                          const std::string &file, const std::string &call)
{
    if (!loaded)
    {
        game_->fail(call + ": " + loaded.error().message);
        return Entity{};
    }
    const Entity entity = game_->track(*this, game_->placeModel(*loaded, desc));
    if (entity == scn::kNullEntity)
        (void)app().resources().animatedModels.remove(*loaded);
    else
    {
        owned_->models.emplace(keyOf(entity), *loaded);
        if (const orosmo::anim::AnimatedModel *made = app().animatedModel(*loaded))
            owned_->spheres.emplace(keyOf(entity), sphereOfModel(made->model()));
    }
    return note(entity, ObjectKind::Model, file);
}

Entity Scene::model(const std::string &path, const ModelDesc &desc)
{
    if (!allowedHere("model"))
        return Entity{};
    const std::filesystem::path file = assetPath(app(), path);
    if (const auto job = game_->collect(*this, Preload::Kind::Model, path, file.generic_string(), file)) // API-32 : it comes later
        return note(waitFor({.kind = Preload::Kind::Model,
                             .name = path,
                             .key = file.generic_string(),
                             .job = *job,
                             .due = game_->desyncDue(),
                             .lightmapUvs = desc.generateLightmapUvs},
                            Position(desc.position), desc.scale),
                    ObjectKind::Model, path);
    return placeLoaded(desc.generateLightmapUvs ? game_->modelWithLightmapUvs(*this, file) : game_->modelFromFile(*this, file), desc, path,
                       "model " + path);
}

Entity Scene::model(orosmo::assets::Model data, const ModelDesc &desc)
{
    if (!allowedHere("model"))
        return Entity{};
    return placeLoaded(desc.generateLightmapUvs ? game_->modelWithLightmapUvs(std::move(data), "(data)")
                                                : app().addAnimatedModel(std::move(data)),
                       desc, {}, "model");
}

MeshSource mesh(orosmo::assets::Model data) { return {{}, std::make_shared<const orosmo::assets::Model>(std::move(data))}; }

// ── Objects and groups described by files (API-22) ───────────────────────────

namespace as = orosmo::assets;

// An object read from a file (`object`, or an entry of `loadGroup`), where it goes, and what its own file sets.
struct Scene::FileObject
{
    std::string name; // its file : messages, and the key of its texture
    const as::LoadedObject *object = nullptr;
    as::ShadowParams own;
    as::Transform place; // world : position, rotation (degrees), scale (multiplies the file's)
};

namespace
{
as::AssetFiles toAssets(AssetFiles files) { return files == AssetFiles::Compiled ? as::AssetFiles::kCompiled : as::AssetFiles::kSources; }

std::vector<DetailLevel> levelsOf(const std::vector<as::LoadedLevel> &levels)
{
    std::vector<DetailLevel> out;
    out.reserve(levels.size());
    for (const as::LoadedLevel &level : levels)
        out.push_back({MeshSource{{}, level.model}, level.distance});
    return out;
}

Shadow importanceFlag(as::ShadowImportance importance)
{
    return importance == as::ShadowImportance::kHero    ? Shadow::Hero
           : importance == as::ShadowImportance::kMinor ? Shadow::Minor
                                                        : Shadow::Normal;
}
} // namespace

AssetFiles Game::assetFiles() const noexcept
{
    if (assetFiles_ != AssetFiles::Auto)
        return assetFiles_;
#if defined(NDEBUG)
    return AssetFiles::Compiled; // the final build : what `make release` compiled
#else
    return AssetFiles::Sources;
#endif
}

Game &Game::setAssetDirectory(std::filesystem::path directory)
{
    assetDirectory_ = std::move(directory);
    return *this;
}

std::filesystem::path Game::assetDirectory() const
{
    if (!assetDirectory_.empty())
        return assetDirectory_;
    // Like the resources : beside the program for the final build (bin/release/assets, mirrored by `make assets`) ; the sources
    // of the project for the others (the program is in <project>/bin/<debug|dev>/), else `assets/` where the program is started.
    const std::filesystem::path bin = orosmo::core::system::executablePath().parent_path();
    if (assetFiles() == AssetFiles::Compiled)
        return bin / "assets";
    std::error_code ignored;
    const std::filesystem::path project = bin.parent_path().parent_path() / "assets";
    if (std::filesystem::is_directory(project, ignored) || !std::filesystem::is_directory("assets", ignored))
        return project;
    return std::filesystem::absolute("assets", ignored);
}

Entity Scene::spawnFile(const FileObject &file, GroupState *group, std::uint32_t id)
{
    const bool into = !game_->graft_.isNull(); // API-32 : into the placeholder of `object`, whose place stays
    const as::LoadedObject &o = *file.object;
    const Vec3 scale = file.place.scale * o.scale;
    Entity made{};
    if (o.shape)
    {
        const int kind = *o.shape == as::ShapeKind::kCube ? kCube : *o.shape == as::ShapeKind::kSphere ? kSphere : kPlane;
        // A shape of size 1, scaled as a model is : `scale()` reads what the file says, and shadows and sounds follow the scale.
        Shape shape{.position = file.place.position, .size = Vec3{1.0f}, .color = {o.tint.x, o.tint.y, o.tint.z, o.tint.w}};
        if (!o.shapeTexture.empty())
            shape.texture = "asset:" + file.name; // names the image read with the file, in the cache of the textures
        // M10 bis L8 : `material.clearcoat`, `sheen` or `parallax` of the file : a PBR material that draws them.
        made = drawsLayers(o) ? game_->spawnLayeredShape(*this, kind, shape, o, file.name)
                              : game_->spawnShape(*this, kind, shape, o.shapeTexture);
        game_->noteShape(made, kind == kPlane ? Vec3{0.5f, 0.0f, 0.5f} : Vec3{0.5f});
        if (!made.isNull() && scale != Vec3{1.0f})
            setScale(made, scale);
    }
    else if (o.model) // the one made in advance by a preparation, if any (API-27)
        made = placeLoaded(game_->modelFromData(*this, o.model), ModelDesc{file.place.position, scale}, {}, "model");
    else
        game_->fail("object " + file.name + ": the file gives no mesh and no shape");
    if (made.isNull())
        return Entity{};
    if (into) // the scale it had (the one asked, or set since) times the file's
        setScale(made, scale);
    note(made, ObjectKind::File, file.name);
    if (file.place.rotation != Vec3{0.0f})
        setRotation(made, file.place.rotation);
    if (group != nullptr)
        joinGroup(*group, id, made, kEverySetting);

    // What the object's own file sets is its choice (it wins over the group) ; the rest came from the `defaults` of the groups
    // that hold it, applied as a group does. The ready-made setting first : `mode` and `maxDistance` written beside win.
    const auto part = [&](Shadow flags, bool own) { (void)applyShadow(made, flags, own, true); };
    if (o.cast)
        part(*o.cast ? Shadow::Cast : Shadow::NoCast, file.own.cast.has_value());
    if (o.isStatic)
    {
        if (o.shape)
            part(*o.isStatic ? Shadow::Static : Shadow::Dynamic, file.own.isStatic.has_value());
        else if (file.own.isStatic) // from a group's `defaults` : what a group does with a model (nothing), silently
            LOG_WARNING("object ", file.name, ": shadow.static concerns shapes, not models (ignored)");
    }
    if (o.receive)
        part(*o.receive ? Shadow::Receive : Shadow::NoReceive, file.own.receive.has_value());
    if (o.importance)
        part(importanceFlag(*o.importance), file.own.importance.has_value());
    if (o.mode)
        part(*o.mode == as::ShadowMode::kDedicated ? Shadow::Dedicated : Shadow::Ordinary, file.own.mode.has_value());
    if (o.maxDistance)
    {
        shadowDistance(made) = *o.maxDistance > 0.0f ? *o.maxDistance : 0.0f;
        if (file.own.maxDistance)
            choose(made, bitOf(GroupSetting::ShadowDistance));
    }
    if (!o.lod.empty() && setDetails(made, levelsOf(o.lod), false))
        choose(made, bitOf(GroupSetting::Lod));
    if (!o.shadowLod.empty() && setDetails(made, levelsOf(o.shadowLod), true))
        choose(made, bitOf(GroupSetting::ShadowLod));
    // API-41 : the animation the file gives (its own file only : a choice of the object).
    if (o.endPose)
    {
        if (applyEndPose(made, *o.endPose == as::EndPose::kRest ? AnimationEndPose::RestPose : AnimationEndPose::HoldLastPose))
            choose(made, bitOf(GroupSetting::AnimationEndPose));
        else
            LOG_WARNING("object ", file.name, ": animationEndPose concerns animated models (ignored)");
    }
    if (!o.defaultAnimation.empty())
        (void)setDefaultAnimation(handle(made), o.defaultAnimation, o.defaultAnimationFade);
    if (o.glow) // API-40 : `material.glow` of the file (x, y, z : colour ; w : strength)
        (void)applyGlow(made, orosmo::core::Vec4{o.glow->x * o.glow->w, o.glow->y * o.glow->w, o.glow->z * o.glow->w, 1.0f});
    if (o.emissiveLighting) // A133 (M10 bis L3) : `material.glow.emissiveLighting` of the file
        setEmissiveLighting(made, true);
    return handle(made);
}

Entity Scene::object(const std::string &name, const ModelDesc &desc)
{
    if (!allowedHere("object"))
        return Entity{};
    const auto stem = as::assetStem(name);
    if (const auto job = game_->collect(*this, Preload::Kind::Object, name, stem ? *stem : name, {})) // API-32 : it comes later
        return note(
            waitFor({.kind = Preload::Kind::Object, .name = name, .key = stem ? *stem : name, .job = *job, .due = game_->desyncDue()},
                    Position(desc.position), desc.scale),
            ObjectKind::File, name);
    std::shared_ptr<const as::LoadedObject> opened = game_->preparedObject(*this, name); // read in advance (API-27)
    if (!opened)
    {
        ++game_->loads_.fromFiles;
        auto read = as::openObject(game_->assetDirectory(), name, toAssets(game_->assetFiles()));
        if (!read)
        {
            game_->fail("object \"" + name + "\": " + read.error().message);
            return Entity{};
        }
        opened = std::make_shared<const as::LoadedObject>(std::move(*read));
    }
    FileObject file{name, opened.get(), as::shadowParamsOf(*opened), as::Transform{desc.position, Vec3{0.0f}, desc.scale}};
    return spawnFile(file, nullptr, 0);
}

Group Scene::loadGroup(const std::string &name, const Placement &where)
{
    if (!allowedHere("loadGroup"))
        return {};
    if (link_ == nullptr)
    {
        LOG_WARNING("loadGroup: a group belongs in start() or later, not in the constructor");
        return {};
    }
    const auto stem = as::assetStem(name);
    if (const auto job = game_->collect(*this, Preload::Kind::Group, name, stem ? *stem : name, {}))
    {
        // API-32 : the group now, its objects when its file has arrived.
        const Group made = group("");
        owned_->waiting.push_back({.kind = Preload::Kind::Group,
                                   .name = name,
                                   .key = stem ? *stem : name,
                                   .job = *job,
                                   .due = game_->desyncDue(),
                                   .group = made.id_,
                                   .generation = made.generation_,
                                   .where = where,
                                   .origin = owned_->groups[made.id_].origin});
        return made;
    }
    std::shared_ptr<const as::OpenedGroup> opened = game_->preparedGroup(*this, name); // read in advance (API-27)
    if (!opened)
    {
        ++game_->loads_.fromFiles;
        auto read = as::openGroup(game_->assetDirectory(), name, toAssets(game_->assetFiles()));
        if (!read)
        {
            game_->fail("group \"" + name + "\": " + read.error().message);
            return {};
        }
        opened = std::make_shared<const as::OpenedGroup>(std::move(*read));
    }
    const Group made = group(""); // a new one each time, named below
    if (!fillGroup(*opened, made.id_, where, false))
    {
        made.destroy(); // what was made goes ; the failure is reported
        return {};
    }
    return made;
}

bool Scene::fillGroup(const as::OpenedGroup &opened, std::uint32_t id, const Placement &where, bool keep)
{
    {
        GroupState &state = owned_->groups[id];
        if (!keep || state.name.empty())
            state.name = opened.name;
        // The `defaults` of the file : the settings of the group, the same as `Group::setShadow` / `setShadowMaxDistance`.
        // `keep` (API-32, arrived after the scene started) : what the game set on the group meanwhile wins.
        const GroupState mine = state; // what the game had set before the file arrived
        const auto set = [keep](auto &field, const auto &own, auto value)
        {
            if (!keep || !own)
                field = value;
        };
        const as::ShadowParams &common = opened.defaults;
        if (common.cast)
            set(state.cast, mine.cast, *common.cast);
        if (common.isStatic)
            set(state.fixed, mine.fixed, *common.isStatic);
        if (common.receive)
            set(state.receive, mine.receive, *common.receive);
        if (common.importance)
        {
            set(state.dedicated, mine.dedicated, *common.importance == as::ShadowImportance::kHero);
            set(state.maxDistance, mine.maxDistance, *common.importance == as::ShadowImportance::kMinor ? 15.0f : -1.0f);
        }
        if (common.mode)
            set(state.dedicated, mine.dedicated, *common.mode == as::ShadowMode::kDedicated);
        if (common.maxDistance)
            set(state.maxDistance, mine.maxDistance, *common.maxDistance > 0.0f ? *common.maxDistance : 0.0f);
    }
    const as::Placement fromCode{where.position, where.rotation, where.scale};
    owned_->groups[id].origin = Position(as::placeEntry(opened.placement, as::Transform{}, fromCode).position);
    for (const as::OpenedEntry &entry : opened.entries)
    {
        const FileObject file{entry.path, entry.object.get(), entry.own, as::placeEntry(opened.placement, entry.local, fromCode)};
        if (spawnFile(file, &owned_->groups[id], id).isNull())
            return false;
    }
    return true;
}

namespace
{
// Level for `distance`, from the one shown : back only a little inside a limit, no flicker on the edge.
template <class Level> std::size_t levelFor(const std::vector<Level> &levels, double distance, std::size_t now)
{
    std::size_t level = 0;
    while (level < levels.size() && distance >= static_cast<double>(levels[level].distance) * (now > level ? 0.95 : 1.0))
        ++level;
    return level;
}
} // namespace

bool Scene::setLod(Entity model, std::vector<DetailLevel> levels)
{
    if (allowedHere("setLod") && later(model, [model, levels](Scene &s) { (void)s.setLod(model, levels); }))
        return true; // API-32 : when the model arrives
    if (!allowedHere("setLod") || !setDetails(model, std::move(levels), false))
        return false;
    choose(model, bitOf(GroupSetting::Lod));
    return true;
}

bool Scene::setShadowLod(Entity object, std::vector<DetailLevel> levels)
{
    if (allowedHere("setShadowLod") && later(object, [object, levels](Scene &s) { (void)s.setShadowLod(object, levels); }))
        return true; // API-32 : when the object arrives
    if (!allowedHere("setShadowLod") || !setDetails(object, std::move(levels), true))
        return false;
    choose(object, bitOf(GroupSetting::ShadowLod));
    return true;
}

bool Scene::setDetails(Entity object, std::vector<DetailLevel> levels, bool shadow)
{
    const char *const call = shadow ? "setShadowLod" : "setLod";
    const app::RenderComponentTypes &types = app().components();
    const bool isModel = owned_->models.contains(keyOf(object)) && app().world().alive(object);
    const bool isShape = std::ranges::find(owned_->entities, object) != owned_->entities.end() &&
                         std::as_const(app().world()).get(object, types.mesh) != nullptr;
    if (!isModel && !(shadow && isShape))
    {
        LOG_WARNING(std::string(call) +
                    (shadow ? ": this object is not a shape or model of this scene" : ": this object is not a model of this scene"));
        return false;
    }
    float previous = 0.0f;
    for (const DetailLevel &level : levels)
    {
        if (!std::isfinite(level.distance) || !(level.distance > previous) || (level.mesh.file.empty() && !level.mesh.data))
        {
            LOG_WARNING(std::string(call) + ": each level needs a mesh and a distance greater than the one before");
            return false;
        }
        previous = level.distance;
    }
    if (shadow && app().shadows() == nullptr)
        return true; // no shadows in this game : nothing to load

    std::vector<Owned::Level> loaded;
    for (DetailLevel &level : levels)
    {
        if (!level.mesh.data)
            game_->learnUse(*this, Preload::Kind::Model, level.mesh.file);           // API-33
        auto handle = level.mesh.data ? game_->modelFromData(*this, level.mesh.data) // made in advance, or from the data (API-27)
                                      : game_->modelFromFile(*this, assetPath(app(), level.mesh.file));
        if (!handle)
        {
            for (const Owned::Level &made : loaded)
                (void)app().resources().animatedModels.remove(made.model);
            game_->fail(std::string(call) + " " + level.mesh.file + ": " + handle.error().message);
            return false;
        }
        loaded.push_back({*handle, level.distance});
    }
    // ANIM-07 : a level of an animated model plays its clips, by name and at the same time : its own clips of the same names
    // (stretched to the same length), or the model's own, on a skeleton of the same bone names. Neither : refused here, not a
    // level that would stand still when drawn.
    if (isModel)
        if (const orosmo::anim::AnimatedModel *base = app().animatedModel(owned_->models.at(keyOf(object)));
            base != nullptr && !base->clips().empty())
            for (std::size_t i = 0; i < loaded.size(); ++i)
                if (orosmo::anim::AnimatedModel *level = app().animatedModel(loaded[i].model); level != nullptr)
                    if (auto shared = level->useClipsOf(*base); !shared)
                    {
                        for (const Owned::Level &made : loaded)
                            (void)app().resources().animatedModels.remove(made.model);
                        const std::string &file = levels[i].mesh.file;
                        LOG_WARNING(std::string(call) + ": level " + std::to_string(i + 1) +
                                    (file.empty() ? std::string() : " (" + file + ")") +
                                    " is refused, it cannot play the animations of the model: " + shared.error().message);
                        return false;
                    }

    Owned::Details &details = owned_->details[keyOf(object)];
    details.entity = object;
    std::vector<Owned::Level> &slot = shadow ? details.cast : details.drawn;
    // Back to the object itself before the previous levels go.
    if (shadow)
    {
        if (app::MeshRenderer *shape = app().world().get(object, types.mesh))
            shape->shadowModel = {};
        else if (app::AnimatedModelComponent *model = app().world().get(object, types.animatedModel))
            model->shadowModel = {};
        details.castNow = 0;
    }
    else
    {
        if (app::AnimatedModelComponent *model = app().world().get(object, types.animatedModel))
        {
            const Owned::ModelHandle base = owned_->models.at(keyOf(object));
            if (model->model != base)
                if (auto *from = app().animatedModel(model->model))
                    // Only the clip asked by `play` : a level without it must not bring an older one back. API-39 : the
                    // whole play, fade and pause included ; lot 2 : the layers of the level drawn (`stateOf`).
                    if (auto *own = app().animatedModel(base); own != nullptr && own != from)
                        if (auto followed = own->setPlayback(detail::stateOf(*from, own)); !followed)
                            LOG_WARNING("setLod: ", followed.error().message);
            model->model = base;
        }
        details.drawnNow = 0;
    }
    if (!slot.empty())
    {
        app().device().waitIdle(); // the GPU may still read them
        for (const Owned::Level &old : slot)
            (void)app().resources().animatedModels.remove(old.model);
    }
    slot = std::move(loaded);
    return true;
}

void Scene::dropDetails(Entity object)
{
    const auto found = owned_->details.find(keyOf(object));
    if (found == owned_->details.end())
        return;
    app().device().waitIdle();
    for (const auto *levels : {&found->second.drawn, &found->second.cast})
        for (const Owned::Level &level : *levels)
            (void)app().resources().animatedModels.remove(level.model);
    owned_->details.erase(found);
}

void Game::applyDetails(Scene &scene)
{
    if (scene.owned_->details.empty())
        return;
    scn::World &world = app_->world();
    const app::RenderComponentTypes &types = app_->components();
    const Position eye(app_->camera().position());
    for (auto &[key, details] : scene.owned_->details)
    {
        const scn::Transform *place = std::as_const(world).transform(details.entity);
        if (place == nullptr)
            continue;
        const double distance = glm::length(Position(place->worldPosition) - eye);
        const std::size_t drawn = levelFor(details.drawn, distance, details.drawnNow);
        const std::size_t cast = levelFor(details.cast, distance, details.castNow);
        app::AnimatedModelComponent *model = std::as_const(world).get(details.entity, types.animatedModel) != nullptr
                                                 ? world.get(details.entity, types.animatedModel)
                                                 : nullptr;
        const auto follow = [this, &scene, &key](Scene::Owned::ModelHandle to, Scene::Owned::ModelHandle from)
        {
            orosmo::anim::AnimatedModel *next = app_->animatedModel(to);
            const orosmo::anim::AnimatedModel *last = app_->animatedModel(from);
            // The object holds the clip asked by `play` : a level without it must not bring an older one back (`stateOf` takes
            // it from the object's own player ; lot 2 : the layers from the level drawn).
            const orosmo::anim::AnimatedModel *own = nullptr;
            if (const auto base = scene.owned_->models.find(key); base != scene.owned_->models.end())
                own = app_->animatedModel(base->second);
            if (next != nullptr && last != nullptr && next != last)
            {
                // A level without the clip being played is shown at rest, not in an older one. API-39 : the whole play goes on
                // in the next level, fade and pause included (G614).
                if (auto followed = next->setPlayback(detail::stateOf(*last, own)); !followed)
                    LOG_WARNING("level of detail: ", followed.error().message);
            }
        };
        if (drawn != details.drawnNow && model != nullptr)
        {
            const Scene::Owned::ModelHandle next = drawn == 0 ? scene.owned_->models.at(key) : details.drawn[drawn - 1].model;
            follow(next, model->model);
            model->model = next;
            details.drawnNow = drawn;
        }
        if (cast != details.castNow)
        {
            const Scene::Owned::ModelHandle next = cast == 0 ? Scene::Owned::ModelHandle{} : details.cast[cast - 1].model;
            if (model != nullptr)
            {
                follow(next, model->model);
                model->shadowModel = next;
            }
            else if (std::as_const(world).get(details.entity, types.mesh) != nullptr)
                world.get(details.entity, types.mesh)->shadowModel = next;
            details.castNow = cast;
        }
    }
}

// API-39 : `play`, `stopAnimation`, `animation`... are in simple_animation.cpp.
detail::Players Scene::players(Entity model) const
{
    detail::Players out;
    const auto found = owned_->models.find(keyOf(model));
    if (found == owned_->models.end() || game_->app_ == nullptr || !game_->app_->world().alive(model))
        return out;
    app::Application &a = *game_->app_;
    out.own = a.animatedModel(found->second);
    if (out.own == nullptr)
        return out;
    const app::AnimatedModelComponent *component = std::as_const(a.world()).get(model, a.components().animatedModel);
    out.shown = component != nullptr ? a.animatedModel(component->model) : nullptr;
    if (out.shown == nullptr)
        out.shown = out.own;
    const auto add = [&out](orosmo::anim::AnimatedModel *player)
    {
        if (player != nullptr && std::ranges::find(out.all, player) == out.all.end())
            out.all.push_back(player);
    };
    add(out.shown);
    add(out.own);
    if (const auto levels = owned_->details.find(keyOf(model)); levels != owned_->details.end())
        for (const auto *list : {&levels->second.drawn, &levels->second.cast})
            for (const Owned::Level &level : *list)
                add(a.animatedModel(level.model));
    return out;
}

detail::Plays &Scene::plays() const { return owned_->plays; }

std::vector<std::string> Scene::animations(Entity entity)
{
    std::vector<std::string> names;
    if (!allowedHere("animations"))
        return names;
    if (const Waiting *waiting = waitingFor(entity)) // API-32 : its clips come with its file
        early(*waiting, "animations");
    const auto found = owned_->models.find(keyOf(entity));
    if (found != owned_->models.end())
        if (const orosmo::anim::AnimatedModel *animated = app().animatedModel(found->second))
            for (const auto &clip : animated->clips())
                names.push_back(clip.name());
    return names;
}

void Scene::destroy(Entity entity)
{
    if (!allowedHere("destroy"))
        return;
    scn::World &world = app().world();
    // The world takes the descendants with it : what is kept about each of them goes too, whoever made it (this scene, or a
    // monitor whose object hangs on one of the scene). Their sounds follow the settings of destroyed objects (`updateAudio`).
    const std::vector<Entity> gone = family(world, entity);
    (void)world.destroy(entity);
    game_->forgetDestroyed(gone, nullptr);
}

void Game::forgetDestroyed(const std::vector<Entity> &gone, const Scene *releasing)
{
    for (const Entity one : gone)
    {
        if (scene_ && scene_.get() != releasing)
            scene_->forget(one);
        for (const auto &monitor : monitors_)
            if (monitor.get() != releasing) // the one being released frees everything itself
                monitor->forget(one);
        smoothed_->objects.erase(keyOf(one));
    }
}

void Scene::forget(Entity entity)
{
    std::erase(owned_->entities, entity);
    std::erase_if(owned_->waiting, [&](const Waiting &w) { return !w.entity.isNull() && keyOf(w.entity) == keyOf(entity); }); // API-32
    forgetNote(entity);
    leaveGroup(entity);
    owned_->chosen.erase(keyOf(entity));
    owned_->inactive.erase(keyOf(entity)); // API-34
    owned_->activeAsked.erase(keyOf(entity));
    owned_->glowAlone.erase(keyOf(entity));       // API-40
    owned_->transmissionSet.erase(keyOf(entity)); // M10 bis L20
    owned_->plays.forget(keyOf(entity));          // API-39 : its `onEnd` is told `Stopped`
    dropDetails(entity);
    owned_->shadows.erase(keyOf(entity));
    owned_->spheres.erase(keyOf(entity));
    owned_->dedicated.erase(keyOf(entity));
    if (const auto found = owned_->textured.find(keyOf(entity)); found != owned_->textured.end())
    {
        app().device().waitIdle(); // the GPU may still read it
        (void)app().resources().meshes.remove(found->second);
        owned_->textured.erase(found);
    }
    owned_->texturedShapes.erase(keyOf(entity));
    if (const auto found = owned_->lightmapped.find(keyOf(entity)); found != owned_->lightmapped.end()) // M10 L7c-7
    {
        app().device().waitIdle();
        (void)app().resources().meshes.remove(found->second.mesh);
        owned_->lightmapped.erase(found);
    }
    if (const auto found = owned_->models.find(keyOf(entity)); found != owned_->models.end())
    {
        app().device().waitIdle();
        (void)app().resources().animatedModels.remove(found->second);
        owned_->models.erase(found);
    }
    if (const auto found = owned_->own.find(keyOf(entity)); found != owned_->own.end())
    {
        owned_->spare[found->second.first].push_back(found->second.second);
        owned_->own.erase(found);
    }
    owned_->shapes.erase(keyOf(entity));
}

bool Scene::exists(Entity entity) const { return allowedHere("exists") && game_->app_->world().alive(entity); }

Position &Scene::position(Entity entity)
{
    if (!allowedHere("position"))
    {
        thread_local Position refused{0.0}; // somewhere to write that nothing reads
        return refused;
    }
    if (scn::Transform *transform = app().world().editTransform(entity))
        return transform->position;
    LOG_WARNING("position: this object does not exist (destroyed ?)");
    thread_local Position nowhere{0.0}; // one per thread : a parallel loop may get here from several
    nowhere = Position{0.0};
    return nowhere;
}

Position Scene::positionOf(Entity entity) const
{
    if (!allowedHere("positionOf"))
        return Position{0.0};
    const scn::World &world = std::as_const(game_->app_->world());
    if (const scn::Transform *transform = world.transform(entity))
        return transform->position;
    LOG_WARNING("positionOf: this object does not exist (destroyed ?)");
    return Position{0.0};
}

void Scene::teleport(Entity entity, Position where)
{
    if (!allowedHere("teleport"))
        return;
    // Rotation and scale shown in between go back to their exact values first.
    if (const auto found = game_->smoothed_->objects.find(keyOf(entity)); found != game_->smoothed_->objects.end() && found->second.applied)
    {
        if (scn::Transform *t = app().world().editTransform(entity))
        {
            if (t->rotation == found->second.shown.rotation)
                t->rotation = found->second.current.rotation;
            for (int axis = 0; axis < 3; ++axis)
                if (t->scale[axis] == found->second.shown.scale[axis])
                    t->scale[axis] = found->second.current.scale[axis];
        }
    }
    setPosition(entity, where);
    if (const auto found = game_->smoothed_->objects.find(keyOf(entity)); found != game_->smoothed_->objects.end())
    {
        found->second.previous.position = found->second.current.position = where; // no way to glide from
        found->second.applied = false;
    }
}

void Scene::setPosition(Entity entity, Position where)
{
    if (!allowedHere("setPosition"))
        return;
    if (!app().world().setPositionNow(entity, where))
        LOG_WARNING("setPosition: this object does not exist (destroyed ?)");
    else
        game_->keepWritten(entity, true, false, false); // even equal to what is shown : it was asked for
}

void Game::keepWritten(Entity entity, bool position, bool rotation, bool scale) noexcept
{
    // What is shown is forgotten for the parts written : `showExact` then leaves them. Objects of a parallel loop are
    // different, hence so are the entries written ; the map itself does not change.
    const auto found = smoothed_->objects.find(keyOf(entity));
    if (found == smoothed_->objects.end() || !found->second.applied)
        return;
    constexpr double none = std::numeric_limits<double>::quiet_NaN(); // equal to nothing
    if (position)
        found->second.shown.position = Position(none);
    if (rotation)
        found->second.shown.rotation = orosmo::core::DQuat(none, none, none, none);
    if (scale)
        found->second.shown.scale = Position(none);
}

Position &Scene::scale(Entity entity)
{
    thread_local Position nothing{1.0}; // somewhere to write that nothing reads
    nothing = Position{1.0};
    if (!allowedHere("scale"))
        return nothing;
    if (scn::Transform *transform = app().world().editTransform(entity))
        return transform->scale;
    LOG_WARNING("scale: this object does not exist (destroyed ?)");
    return nothing;
}

Vec3 Scene::scaleOf(Entity entity) const
{
    if (!allowedHere("scaleOf"))
        return Vec3{1.0f};
    if (const scn::Transform *transform = std::as_const(game_->app_->world()).transform(entity))
        return Vec3(transform->scale);
    LOG_WARNING("scaleOf: this object does not exist (destroyed ?)");
    return Vec3{1.0f};
}

Vec3 Scene::rotationOf(Entity entity) const
{
    if (!allowedHere("rotationOf"))
        return Vec3{0.0f};
    if (const scn::Transform *transform = std::as_const(game_->app_->world()).transform(entity))
        return Vec3(glm::degrees(glm::eulerAngles(transform->rotation)));
    LOG_WARNING("rotationOf: this object does not exist (destroyed ?)");
    return Vec3{0.0f};
}

void Scene::rotate(Entity entity, Vec3 degrees)
{
    if (!allowedHere("rotate"))
        return;
    if (scn::Transform *transform = app().world().editTransform(entity))
        transform->rotation = glm::normalize(orosmo::core::DQuat(glm::radians(Position(degrees))) * transform->rotation);
}

bool Scene::applyVisible(Entity entity, bool visible)
{
    scn::World &world = app().world();
    if (const auto inactive = owned_->inactive.find(keyOf(entity)); inactive != owned_->inactive.end())
    {
        // API-34 : inactive, it stays hidden ; what is asked is shown when it is active again.
        if (world.get(entity, app().components().mesh) == nullptr && world.get(entity, app().components().animatedModel) == nullptr)
            return false;
        inactive->second = visible;
        return true;
    }
    if (app::MeshRenderer *mesh = world.get(entity, app().components().mesh))
        mesh->visible = visible;
    else if (app::AnimatedModelComponent *model = world.get(entity, app().components().animatedModel))
        model->visible = visible;
    else
        return false;
    return true;
}

void Scene::setVisible(Entity entity, bool visible)
{
    if (!allowedHere("setVisible") || later(entity, [entity, visible](Scene &s) { s.setVisible(entity, visible); }))
        return;
    if (!applyVisible(entity, visible))
        LOG_WARNING("setVisible: this object does not exist or cannot be seen");
    else
        choose(entity, bitOf(GroupSetting::Visible));
}

// API-34 : hidden (so no shadow, and a model's animation is not moved on : `SceneRenderSystem::update` plays the visible ones
// only), its sounds held and no longer an obstacle ; back : shown as asked meanwhile, sounds and animation go on.
bool Scene::applyActive(Entity entity, bool active)
{
    scn::World &world = app().world();
    app::MeshRenderer *mesh = world.get(entity, app().components().mesh);
    app::AnimatedModelComponent *model = mesh == nullptr ? world.get(entity, app().components().animatedModel) : nullptr;
    app::LightComponent *light = mesh == nullptr && model == nullptr ? world.get(entity, app().components().light) : nullptr;
    if (mesh == nullptr && model == nullptr && light == nullptr)
        return false;
    const auto found = owned_->inactive.find(keyOf(entity));
    if (active == (found == owned_->inactive.end()))
        return true; // already so
    if (light != nullptr)
    {
        // API-40 : the switch of the light (`LightComponent::enabled`) : no light, no shadow, no room in the atlas ; every other
        // setting stays as it is. Not its intensity set to 0.
        light->enabled = active;
        if (active)
            owned_->inactive.erase(found);
        else
            owned_->inactive.emplace(keyOf(entity), true);
        game_->holdSoundsOf(entity, !active);
        return true;
    }
    bool &shown = mesh != nullptr ? mesh->visible : model->visible;
    if (active)
    {
        shown = found->second;
        owned_->inactive.erase(found);
    }
    else
    {
        owned_->inactive.emplace(keyOf(entity), shown);
        shown = false;
    }
    game_->holdSoundsOf(entity, !active);
    return true;
}

void Scene::setActive(Entity entity, bool active)
{
    if (!allowedHere("setActive"))
        return;
    if (later(entity, [entity, active](Scene &s) { s.setActive(entity, active); }))
    {
        owned_->activeAsked[keyOf(entity)] = active; // API-32 : made when it arrives, after what its group sets ; read meanwhile
        return;
    }
    owned_->activeAsked.erase(keyOf(entity));
    if (!applyActive(entity, active))
        LOG_WARNING("setActive: this object does not exist or is not a shape, a model or a light");
    else
        choose(entity, bitOf(GroupSetting::Active));
}

void Scene::setAnimationEndPose(Entity entity, AnimationEndPose pose)
{
    if (!allowedHere("setAnimationEndPose"))
        return;
    if (later(entity, [entity, pose](Scene &s) { s.setAnimationEndPose(entity, pose); }))
        return; // API-32 : made when it arrives, after what its group sets
    if (!applyEndPose(entity, pose))
        LOG_WARNING("setAnimationEndPose: this object is not a model of this scene");
    else
        choose(entity, bitOf(GroupSetting::AnimationEndPose));
}

bool Scene::activeOf(Entity entity) const
{
    if (!allowedHere("activeOf"))
        return false;
    if (!std::as_const(game_->app_->world()).alive(entity))
        return false;
    if (waitingFor(entity) != nullptr) // API-32 : what it will be on arrival : its own choice, else its group's
    {
        if (const auto asked = owned_->activeAsked.find(keyOf(entity)); asked != owned_->activeAsked.end())
            return asked->second;
        if (const auto in = owned_->groupOf.find(keyOf(entity)); in != owned_->groupOf.end() && in->second < owned_->groups.size())
            return owned_->groups[in->second].active.value_or(true);
        return true;
    }
    return !owned_->inactive.contains(keyOf(entity));
}

void Scene::setInstanced(Entity shape, bool instanced)
{
    if (!allowedHere("setInstanced") || later(shape, [shape, instanced](Scene &s) { s.setInstanced(shape, instanced); }))
        return;
    if (const auto glowing = owned_->glowAlone.find(keyOf(shape)); glowing != owned_->glowAlone.end())
    {
        // API-40 : drawn alone while it glows. Alone : its own choice from now on (it stays alone once it no longer glows).
        if (instanced)
            LOG_WARNING("setInstanced: a shape that glows is drawn alone (removeGlow first)");
        else
            owned_->glowAlone.erase(glowing);
        return;
    }
    if (instanced && owned_->lightmapped.contains(keyOf(shape))) // M10 L7c-7
    {
        LOG_WARNING("setInstanced: a shape that contributes to the baked lighting is drawn alone (setContributeGI(false) first)");
        return;
    }
    if (!app().world().alive(shape) || !game_->setShapeInstanced(*this, shape, instanced))
        LOG_WARNING("setInstanced: only the cubes, spheres and planes of this scene without a texture can be drawn with others "
                    "(models and textured shapes are always drawn alone)");
}

bool Scene::instancedOf(Entity shape) const
{
    if (!allowedHere("instancedOf"))
        return false;
    const app::MeshRenderer *mesh = std::as_const(game_->app_->world()).get(shape, game_->app_->components().mesh);
    return mesh != nullptr && mesh->mode == app::DrawMode::kInstanced;
}

// API-40 : a shape's glow is added to its colour (mesh.frag) ; a model's replaces what its materials give off (mesh_pbr.frag).
bool Scene::applyGlow(Entity object, std::optional<orosmo::core::Vec4> glow)
{
    scn::World &world = app().world();
    const orosmo::core::Vec4 value = glow.value_or(orosmo::core::Vec4{0.0f});
    if (app::AnimatedModelComponent *model = world.get(object, app().components().animatedModel))
    {
        model->glow = value;
        return true;
    }
    app::MeshRenderer *mesh = world.get(object, app().components().mesh);
    if (mesh == nullptr)
        return false;
    const bool glows = value.x > 0.0f || value.y > 0.0f || value.z > 0.0f;
    const std::uint64_t key = keyOf(object);
    if (glows && mesh->mode == app::DrawMode::kInstanced && owned_->shapes.contains(key))
    {
        // Drawn with the others, it has no glow of its own (the instances carry none) : alone while it glows.
        if (!game_->setShapeInstanced(*this, object, false))
            return false;
        owned_->glowAlone.insert(key);
        mesh = world.get(object, app().components().mesh); // read again : a mesh may have been made
        if (mesh == nullptr)
            return false;
    }
    mesh->glow = value;
    if (!glows)
        if (const auto alone = owned_->glowAlone.find(key); alone != owned_->glowAlone.end())
        {
            owned_->glowAlone.erase(alone);
            (void)game_->setShapeInstanced(*this, object, true);
        }
    return true;
}

void Scene::setGlow(Entity object, Color color, float strength)
{
    if (!allowedHere("setGlow") || later(object, [object, color, strength](Scene &s) { s.setGlow(object, color, strength); }))
        return;
    if (!std::isfinite(strength) || strength < 0.0f || !std::isfinite(color.r) || !std::isfinite(color.g) || !std::isfinite(color.b))
    {
        LOG_WARNING("setGlow: the strength is 0 or more, the colour finite (nothing changed)");
        return;
    }
    const orosmo::core::Vec4 glow{std::max(color.r, 0.0f) * strength, std::max(color.g, 0.0f) * strength,
                                  std::max(color.b, 0.0f) * strength, 1.0f};
    if (!applyGlow(object, glow))
        LOG_WARNING("setGlow: this object does not exist or is not a shape or a model");
}

// M10 L5 (REN-43) : the glow of a shape or a model lights the other objects too (`SceneRenderSystem`, renderer::glowLights).
void Scene::setEmissiveLighting(Entity object, bool lights)
{
    if (!allowedHere("setEmissiveLighting") || later(object, [object, lights](Scene &s) { s.setEmissiveLighting(object, lights); }))
        return;
    scn::World &world = app().world();
    if (app::AnimatedModelComponent *model = world.get(object, app().components().animatedModel))
        model->emissiveLighting = lights;
    else if (app::MeshRenderer *mesh = world.get(object, app().components().mesh))
        mesh->emissiveLighting = lights;
    else
        LOG_WARNING("setEmissiveLighting: this object does not exist or is not a shape or a model");
}

bool Scene::emissiveLightingOf(Entity object) const
{
    if (!allowedHere("emissiveLightingOf"))
        return false;
    const scn::World &world = std::as_const(game_->app_->world());
    if (const app::AnimatedModelComponent *model = world.get(object, game_->app_->components().animatedModel))
        return model->emissiveLighting;
    const app::MeshRenderer *mesh = world.get(object, game_->app_->components().mesh);
    return mesh != nullptr && mesh->emissiveLighting;
}

void Scene::setRoughness(Entity shape, float roughness)
{
    if (!allowedHere("setRoughness") || later(shape, [shape, roughness](Scene &s) { s.setRoughness(shape, roughness); }))
        return;
    if (!std::isfinite(roughness))
    {
        LOG_WARNING("setRoughness: the roughness is a finite number (nothing changed)");
        return;
    }
    app::MeshRenderer *mesh = app().world().get(shape, app().components().mesh);
    if (mesh == nullptr || !owned_->shapes.contains(keyOf(shape)))
    {
        LOG_WARNING("setRoughness: only the cubes, spheres and planes of this scene without a texture (a model or a textured shape "
                    "keeps its material's)");
        return;
    }
    mesh->roughness = std::clamp(roughness, 0.0f, 1.0f);
}

void Scene::setMetallic(Entity shape, float metallic)
{
    if (!allowedHere("setMetallic") || later(shape, [shape, metallic](Scene &s) { s.setMetallic(shape, metallic); }))
        return;
    if (!std::isfinite(metallic))
    {
        LOG_WARNING("setMetallic: the metallic is a finite number (nothing changed)");
        return;
    }
    app::MeshRenderer *mesh = app().world().get(shape, app().components().mesh);
    if (mesh == nullptr || !owned_->shapes.contains(keyOf(shape)))
    {
        LOG_WARNING("setMetallic: only the cubes, spheres and planes of this scene without a texture (a model or a textured shape "
                    "keeps its material's)");
        return;
    }
    mesh->metallic = std::clamp(metallic, 0.0f, 1.0f);
}

// M10 bis L20 (A153 point 5) : what one call of `setTransmission`, `setVolume` or `setTransmissionTexture` changes ; the rest of
// each material stays (a model's own glass from its glTF too).
struct Scene::Glass
{
    std::optional<float> factor;
    std::optional<float> ior;
    struct Volume
    {
        float thickness = 0.0f;
        Color color{1.0f, 1.0f, 1.0f};
        float distance = 0.0f;
    };
    std::optional<Volume> volume;
    std::optional<std::string> mask; // empty : taken off
};

bool Scene::applyGlass(Entity object, const Glass &glass, const char *call)
{
    scn::World &world = app().world();
    const std::uint64_t key = keyOf(object);
    const std::filesystem::path maskFile = glass.mask && !glass.mask->empty() ? assetPath(app(), *glass.mask) : std::filesystem::path{};
    // A mask (not an empty path) without `setTransmission` before : the factor becomes 1 where it was 0, the mask alone decides.
    // After `setTransmission`, even 0, the factor stays ; taking the mask off changes neither the factor nor the volume.
    const bool maskAloneDecides = !maskFile.empty() && !owned_->transmissionSet.contains(key);
    const bool isModel = std::as_const(world).get(object, app().components().animatedModel) != nullptr;
    if (isModel && !owned_->models.contains(key))
    {
        LOG_WARNING(call, ": this model was not made by this scene (nothing changed)");
        return false;
    }
    // The mask file read first (cache of the textures, role « data », as glTF's transmissionTexture) : a file that cannot be read
    // is refused before anything changes.
    std::shared_ptr<const rd::Texture> mask;
    if (!maskFile.empty())
    {
        auto loader = app().modelLoader();
        if (!loader)
        {
            LOG_WARNING(call, ": ", loader.error().message, " (nothing changed)");
            return false;
        }
        as::TextureRequest request;
        request.role = as::TextureRole::kData;
        auto loaded = (*loader)->textures().load(maskFile, request);
        if (!loaded)
        {
            LOG_WARNING(call, ": ", *glass.mask, ": ", loaded.error().message, " (nothing changed)");
            return false;
        }
        mask = *loaded;
    }
    // A model : each material of its file (and of its levels), changed in the model itself, so that a rebuild keeps it. Every
    // change is prepared first (textures read, materials made, variants compiled), then all are applied : refused, nothing changed.
    if (isModel)
    {
        std::vector<Owned::ModelHandle> handles{owned_->models.at(key)};
        if (const auto details = owned_->details.find(key); details != owned_->details.end())
            for (const Owned::Level &level : details->second.drawn)
                handles.push_back(level.model);
        std::vector<std::pair<orosmo::anim::AnimatedModel *, orosmo::anim::AnimatedModel::MaterialChange>> changes;
        for (const Owned::ModelHandle handle : handles)
        {
            orosmo::anim::AnimatedModel *model = app().animatedModel(handle);
            if (model == nullptr || model->model().materials.empty())
                continue;
            // The same file gives the texture added before (`addTexture`) : changing masks does not make the model grow.
            const int texture =
                maskFile.empty() ? -1 : model->addTexture({.name = *glass.mask, .path = maskFile, .encoded = {}, .mimeType = {}});
            for (std::size_t i = 0; i < model->model().materials.size(); ++i)
            {
                as::MaterialData material = model->model().materials[i];
                if (glass.factor)
                {
                    as::TransmissionData t = material.transmission.value_or(as::TransmissionData{});
                    t.factor = *glass.factor;
                    material.transmission = t;
                }
                if (glass.ior)
                    material.ior = *glass.ior;
                if (glass.volume)
                {
                    as::VolumeData v = material.volume.value_or(as::VolumeData{});
                    v.thicknessFactor = glass.volume->thickness;
                    v.attenuationColor = {glass.volume->color.r, glass.volume->color.g, glass.volume->color.b};
                    v.attenuationDistance = glass.volume->distance;
                    material.volume = v;
                }
                if (glass.mask && (texture >= 0 || material.transmission))
                {
                    as::TransmissionData t = material.transmission.value_or(as::TransmissionData{});
                    if (maskAloneDecides && t.factor <= 0.0f)
                        t.factor = 1.0f; // the mask alone decides
                    t.texture = texture >= 0 ? as::TextureRef{.texture = texture} : as::TextureRef{};
                    if (t.texture.valid() && material.volume && material.volume->thicknessTexture.valid() &&
                        material.volume->thicknessTexture.texture != t.texture.texture)
                        LOG_WARNING(call, ": material ", i,
                                    " of this model has a thickness map in another image : with the mask it is no "
                                    "longer read (one binding for both, G1162)");
                    material.transmission = t;
                }
                auto prepared = model->prepareMaterial(i, std::move(material));
                if (!prepared)
                {
                    LOG_WARNING(call, ": ", prepared.error().message, " (nothing changed)");
                    return false;
                }
                changes.emplace_back(model, std::move(*prepared));
            }
        }
        if (changes.empty())
        {
            LOG_WARNING(call, ": this model has no material of its own (nothing changed)");
            return false;
        }
        for (auto &[model, change] : changes)
            model->applyMaterial(std::move(change));
        return true;
    }
    app::MeshRenderer *renderer = world.get(object, app().components().mesh);
    Owned &o = *owned_;
    const auto textured = o.textured.find(key);
    const auto plain = o.shapes.find(key);
    if (renderer == nullptr || (textured == o.textured.end() && plain == o.shapes.end()))
    {
        LOG_WARNING(call, ": only the shapes and models of this scene (nothing changed)");
        return false;
    }
    if (plain != o.shapes.end() && o.lightmapped.contains(key))
    {
        LOG_WARNING(call, ": a shape that contributes to the lightmaps (setContributeGI) : refused, call it before (nothing changed)");
        return false;
    }
    const auto glassy = [&glass, &mask, maskAloneDecides](rd::PbrMaterialDesc desc)
    {
        if (glass.factor)
            desc.params.transmission = *glass.factor;
        if (glass.ior)
            desc.params.ior = *glass.ior;
        if (glass.volume)
        {
            desc.params.thickness = glass.volume->thickness;
            desc.params.attenuationColor = {glass.volume->color.r, glass.volume->color.g, glass.volume->color.b};
            desc.params.attenuationDistance = glass.volume->distance;
        }
        if (glass.mask)
        {
            if (maskAloneDecides && desc.params.transmission <= 0.0f)
                desc.params.transmission = 1.0f; // the mask alone decides
            desc.maps[static_cast<std::size_t>(rd::PbrMap::kTransmission)] = mask;
        }
        desc.transmission = desc.params.transmission > 0.0f; // 0 : the variant and the pass of before
        return desc;
    };
    // A textured shape, or one of an object file with layers, or one made glass before : its material, changed.
    if (textured != o.textured.end())
    {
        rd::Mesh *mesh = app().mesh(textured->second);
        if (mesh == nullptr || mesh->material() == nullptr)
            return false;
        auto made = app().createMaterial(glassy(mesh->material()->desc()));
        if (!made)
        {
            LOG_WARNING(call, ": ", made.error().message, " (nothing changed)");
            return false;
        }
        game_->followShownMaterial(mesh->material().get(), *made); // API-42 : an image of the GPU shown, followed
        mesh->setMaterial(*made);
        if (const auto lit = o.lightmapped.find(key); lit != o.lightmapped.end()) // M10 L7c-7 : drawn with its lightmap mesh
            if (rd::Mesh *withUv2 = app().mesh(lit->second.mesh))
                withUv2->setMaterial(*made);
        return true;
    }
    // A plain cube, sphere or plane (instanced or alone) : a PBR mesh of its own, at its size and colour, as a textured shape.
    // Taking off a mask it never had changes nothing.
    if (glass.mask && glass.mask->empty() && !glass.factor && !glass.ior && !glass.volume)
        return true;
    const Owned::Key plainKey = plain->second;
    const int kind = std::get<0>(plainKey);
    const Vec3 size{std::get<1>(plainKey), std::get<2>(plainKey), std::get<3>(plainKey)};
    rd::PbrMaterialDesc material;
    material.name = "glass";
    material.params.baseColorFactor = {std::get<4>(plainKey), std::get<5>(plainKey), std::get<6>(plainKey), std::get<7>(plainKey)};
    material.params.roughness = renderer->roughness >= 0.0f ? renderer->roughness : 0.05f; // a smooth glass unless `setRoughness` said
    material.params.metallic = renderer->metallic;
    rd::MeshBuilder builder(rd::MeshLayout::kPbr);
    if (kind == kCube)
        builder.addBox(size * 0.5f);
    else if (kind == kSphere)
        builder.addSphere(size * 0.5f);
    else
        builder.addPlane({size.x, size.z});
    auto made = app().addMesh(builder, glassy(material));
    if (!made)
    {
        LOG_WARNING(call, ": ", made.error().message, " (nothing changed)");
        return false;
    }
    renderer = world.get(object, app().components().mesh); // read again once the mesh is made
    if (const auto own = o.own.find(key); own != o.own.end())
    {
        o.spare[own->second.first].push_back(own->second.second); // for the next identical one
        o.own.erase(own);
    }
    renderer->mesh = *made;
    renderer->mode = app::DrawMode::kSingle;
    renderer->size = Vec3{1.0f}; // the size and colour are in its own mesh
    renderer->color = glm::vec4(1.0f);
    o.shapes.erase(key);
    o.glowAlone.erase(key);
    o.textured.emplace(key, *made);
    o.texturedShapes.emplace(key, std::pair{kind, size});
    return true;
}

void Scene::setTransmission(Entity object, float factor, float ior)
{
    if (!allowedHere("setTransmission") || later(object, [object, factor, ior](Scene &s) { s.setTransmission(object, factor, ior); }))
        return;
    if (!std::isfinite(factor) || !std::isfinite(ior))
    {
        LOG_WARNING("setTransmission: the factor and the ior are finite numbers (nothing changed)");
        return;
    }
    Glass glass;
    glass.factor = std::clamp(factor, 0.0f, 1.0f);
    glass.ior = std::max(ior, 1.0f);
    if (applyGlass(object, glass, "setTransmission"))
        owned_->transmissionSet.insert(keyOf(object)); // a mask set after keeps this factor, even 0
}

void Scene::setVolume(Entity object, float thickness, Color attenuationColor, float attenuationDistance)
{
    if (!allowedHere("setVolume") || later(object, [object, thickness, attenuationColor, attenuationDistance](Scene &s)
                                           { s.setVolume(object, thickness, attenuationColor, attenuationDistance); }))
        return;
    if (!std::isfinite(thickness) || !std::isfinite(attenuationDistance) || !std::isfinite(attenuationColor.r) ||
        !std::isfinite(attenuationColor.g) || !std::isfinite(attenuationColor.b))
    {
        LOG_WARNING("setVolume: the thickness, the colour and the distance are finite numbers (nothing changed)");
        return;
    }
    Glass glass;
    glass.volume = Glass::Volume{.thickness = std::max(thickness, 0.0f),
                                 .color = {std::clamp(attenuationColor.r, 0.0f, 1.0f), std::clamp(attenuationColor.g, 0.0f, 1.0f),
                                           std::clamp(attenuationColor.b, 0.0f, 1.0f)},
                                 .distance = std::max(attenuationDistance, 0.0f)};
    (void)applyGlass(object, glass, "setVolume");
}

void Scene::setTransmissionTexture(Entity object, const std::string &path)
{
    if (!allowedHere("setTransmissionTexture") || later(object, [object, path](Scene &s) { s.setTransmissionTexture(object, path); }))
        return;
    Glass glass;
    glass.mask = path;
    (void)applyGlass(object, glass, "setTransmissionTexture");
}

void Scene::removeGlow(Entity object)
{
    if (!allowedHere("removeGlow") || later(object, [object](Scene &s) { s.removeGlow(object); }))
        return;
    if (!applyGlow(object, std::nullopt))
        LOG_WARNING("removeGlow: this object does not exist or is not a shape or a model");
}

bool Scene::visibleOf(Entity entity) const
{
    if (!allowedHere("visibleOf"))
        return false;
    const scn::World &world = std::as_const(game_->app_->world());
    if (const auto inactive = owned_->inactive.find(keyOf(entity));
        inactive != owned_->inactive.end() && world.alive(entity) && world.get(entity, game_->app_->components().light) == nullptr)
        return inactive->second; // API-34 : as asked, hidden only while inactive (API-40 : a light is not seen, inactive or not)
    if (const app::MeshRenderer *mesh = world.get(entity, game_->app_->components().mesh))
        return mesh->visible;
    const app::AnimatedModelComponent *model = world.get(entity, game_->app_->components().animatedModel);
    return model != nullptr && model->visible;
}

void Scene::setScale(Entity entity, Vec3 scale)
{
    if (!allowedHere("setScale"))
        return;
    if (scn::Transform *transform = app().world().editTransform(entity))
    {
        transform->scale = Position(scale);
        game_->keepWritten(entity, false, false, true);
    }
}

void Scene::setRotation(Entity entity, Vec3 degrees)
{
    if (!allowedHere("setRotation"))
        return;
    if (scn::Transform *transform = app().world().editTransform(entity))
    {
        transform->rotation = orosmo::core::DQuat(glm::radians(Position(degrees)));
        game_->keepWritten(entity, false, true, false);
    }
}

Entity Scene::sunLight(Vec3 direction, Color color, float intensity)
{
    if (!allowedHere("sunLight"))
        return Entity{};
    app::LightComponent light;
    light.type = rd::LightType::kDirectional;
    light.color = {color.r, color.g, color.b};
    light.intensity = intensity;
    light.direction = direction;
    light.castShadows = app().shadows() != nullptr;
    return note(game_->track(*this, app().spawn(light)), ObjectKind::SunLight);
}

Entity Scene::pointLight(Vec3 where, Color color, float intensity, float range)
{
    if (!allowedHere("pointLight"))
        return Entity{};
    app::LightComponent light;
    light.type = rd::LightType::kPoint;
    light.color = {color.r, color.g, color.b};
    light.intensity = intensity;
    light.range = range;
    return note(game_->track(*this, app().spawn(light, at(where))), ObjectKind::PointLight);
}

Entity Scene::ambientLight(float intensity, Color color)
{
    if (!allowedHere("ambientLight"))
        return Entity{};
    app::LightComponent light;
    light.type = rd::LightType::kAmbient;
    light.color = {color.r, color.g, color.b};
    light.intensity = intensity;
    return note(game_->track(*this, app().spawn(light)), ObjectKind::AmbientLight);
}

namespace
{
constexpr float kSpotSoftness = 0.2f; // API-40 : the edge of a new spot light

bool spotAngleValid(float degrees) { return std::isfinite(degrees) && degrees > 0.0f && degrees < 180.0f; }

// The softness of a spot as its angles say it (`inner = outer × (1 - softness)`).
float softnessOf(const app::LightComponent &light)
{
    return light.outerAngleDegrees > 0.0f ? std::clamp(1.0f - light.innerAngleDegrees / light.outerAngleDegrees, 0.0f, 1.0f)
                                          : kSpotSoftness;
}
} // namespace

Entity Scene::spotLight(Vec3 where, Vec3 direction, float angleDegrees, Color color, float intensity, float range)
{
    if (!allowedHere("spotLight"))
        return Entity{};
    if (!spotAngleValid(angleDegrees))
    {
        LOG_WARNING("spotLight: the angle is from the axis to the edge, more than 0 and less than 180 degrees : 30 is used");
        angleDegrees = 30.0f;
    }
    app::LightComponent light;
    light.type = rd::LightType::kSpot;
    light.color = {color.r, color.g, color.b};
    light.intensity = intensity;
    light.direction = direction;
    light.range = range;
    light.outerAngleDegrees = angleDegrees;
    light.innerAngleDegrees = angleDegrees * (1.0f - kSpotSoftness);
    light.castShadows = app().shadows() != nullptr; // as the sun ; wider than 85 degrees : drawn as a point light's (REN-09)
    return note(game_->track(*this, app().spawn(light, at(where))), ObjectKind::SpotLight);
}

namespace
{
app::LightComponent *spotOf(app::Application &application, Entity spot, const char *call)
{
    app::LightComponent *light = application.world().get(spot, application.components().light);
    if (light == nullptr || light->type != rd::LightType::kSpot)
    {
        LOG_WARNING(std::string(call) + ": this object does not exist or is not a spot light");
        return nullptr;
    }
    return light;
}
} // namespace

void Scene::setSpotAngle(Entity spot, float degrees)
{
    if (!allowedHere("setSpotAngle"))
        return;
    app::LightComponent *light = spotOf(app(), spot, "setSpotAngle");
    if (light == nullptr)
        return;
    if (!spotAngleValid(degrees))
    {
        LOG_WARNING("setSpotAngle: the angle is from the axis to the edge, more than 0 and less than 180 degrees (nothing changed)");
        return;
    }
    const float softness = softnessOf(*light);
    light->outerAngleDegrees = degrees;
    light->innerAngleDegrees = degrees * (1.0f - softness);
}

void Scene::setSpotSoftness(Entity spot, float softness)
{
    if (!allowedHere("setSpotSoftness"))
        return;
    app::LightComponent *light = spotOf(app(), spot, "setSpotSoftness");
    if (light == nullptr)
        return;
    if (!std::isfinite(softness) || softness < 0.0f || softness > 1.0f)
    {
        LOG_WARNING("setSpotSoftness: from 0 (a sharp edge) to 1 (fades from the axis) (nothing changed)");
        return;
    }
    light->innerAngleDegrees = light->outerAngleDegrees * (1.0f - softness);
}

// ── Rect and disk lights (REN-42) ──

namespace
{
bool lightSizeValid(float metres) { return std::isfinite(metres) && metres > 0.0f; }

// A horizontal width : across `direction` and the vertical (along x when it faces straight up or down), in the frame of the object.
orosmo::core::Vec3 horizontalWidthAxis(Vec3 direction)
{
    const glm::vec3 d(direction);
    const glm::vec3 across = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), d);
    const float length = glm::length(across);
    return length > 1e-4f * glm::length(d) && std::isfinite(length) ? across / length : glm::vec3(1.0f, 0.0f, 0.0f);
}

app::LightComponent *areaOf(app::Application &application, Entity entity, const char *call)
{
    app::LightComponent *light = application.world().get(entity, application.components().light);
    if (light == nullptr || !rd::isAreaLight(light->type))
    {
        LOG_WARNING(std::string(call) + ": this object does not exist or is not a rect or disk light");
        return nullptr;
    }
    return light;
}
} // namespace

Entity Scene::areaLight(Vec3 where, Vec3 direction, float width, float height, Color color, float intensity, float range)
{
    if (!allowedHere("areaLight"))
        return Entity{};
    if (!lightSizeValid(width) || !lightSizeValid(height))
    {
        LOG_WARNING("areaLight: the width and the height are more than 0 metres : 1 is used");
        width = lightSizeValid(width) ? width : 1.0f;
        height = lightSizeValid(height) ? height : 1.0f;
    }
    app::LightComponent light;
    light.type = rd::LightType::kRect;
    light.color = {color.r, color.g, color.b};
    light.intensity = intensity;
    light.direction = direction;
    light.widthAxis = horizontalWidthAxis(direction);
    light.width = width;
    light.height = height;
    light.range = range;
    light.castShadows = app().shadows() != nullptr; // as a spot light
    return note(game_->track(*this, app().spawn(light, at(where))), ObjectKind::AreaLight);
}

Entity Scene::diskLight(Vec3 where, Vec3 direction, float radius, Color color, float intensity, float range)
{
    if (!allowedHere("diskLight"))
        return Entity{};
    if (!lightSizeValid(radius))
    {
        LOG_WARNING("diskLight: the radius is more than 0 metres : 0.5 is used");
        radius = 0.5f;
    }
    app::LightComponent light;
    light.type = rd::LightType::kDisk;
    light.color = {color.r, color.g, color.b};
    light.intensity = intensity;
    light.direction = direction;
    light.width = 2.0f * radius;
    light.height = 2.0f * radius;
    light.range = range;
    light.castShadows = app().shadows() != nullptr;
    return note(game_->track(*this, app().spawn(light, at(where))), ObjectKind::DiskLight);
}

void Scene::setLightSize(Entity light, float width, float height)
{
    if (!allowedHere("setLightSize"))
        return;
    app::LightComponent *component = areaOf(app(), light, "setLightSize");
    if (component == nullptr)
        return;
    const bool disk = component->type == rd::LightType::kDisk;
    if (!lightSizeValid(width) || (!disk && !lightSizeValid(height)))
    {
        LOG_WARNING("setLightSize: the size is more than 0 metres (nothing changed)");
        return;
    }
    component->width = width;
    component->height = disk ? width : height;
}

void Scene::setTwoSided(Entity light, bool twoSided)
{
    if (!allowedHere("setTwoSided"))
        return;
    if (app::LightComponent *component = areaOf(app(), light, "setTwoSided"))
        component->twoSided = twoSided;
}

void Scene::placeCamera(Vec3 where, Vec3 lookingAt)
{
    if (!allowedHere("placeCamera"))
        return;
    app().camera().setPosition(where);
    app().camera().lookAt(lookingAt);
}

void Scene::irradianceVolume(Vec3 from, Vec3 to, float spacing)
{
    if (!allowedHere("irradianceVolume"))
        return;
    if (spacing == 0.0f)
    {
        owned_->giVolumes.clear();
        ++owned_->giRevision;
        return;
    }
    const rd::IrradianceVolumeDesc desc{.boxMin = glm::min(from, to), .boxMax = glm::max(from, to), .spacing = spacing};
    auto layout = rd::IrradianceVolumeLayout::create(desc);
    if (!layout)
    {
        LOG_WARNING("irradianceVolume: ", layout.error().message, " (nothing changed)");
        return;
    }
    if (!game_->giAsked_ && !game_->bakedAsked_)
        LOG_WARNING("irradianceVolume: call game.enableGlobalIllumination() first (before run) : no light bounces");
    // M10 bis L12 : the same box again changes its spacing ; another box adds a volume (up to 8, all the probes up to 32768).
    std::vector<rd::IrradianceVolumeDesc> volumes = owned_->giVolumes;
    const auto same = std::ranges::find_if(volumes, [&](const rd::IrradianceVolumeDesc &v)
                                           { return v.boxMin == desc.boxMin && v.boxMax == desc.boxMax; });
    if (same != volumes.end())
        *same = desc;
    else if (volumes.size() >= rd::kMaxGiVolumes)
    {
        LOG_WARNING("irradianceVolume: at most ", rd::kMaxGiVolumes, " per scene (nothing changed)");
        return;
    }
    else
        volumes.push_back(desc);
    std::uint64_t probes = 0;
    for (const rd::IrradianceVolumeDesc &v : volumes)
        if (auto l = rd::IrradianceVolumeLayout::create(v))
            probes += l->probeCount();
    if (probes > rd::kMaxIrradianceProbes)
    {
        LOG_WARNING("irradianceVolume: ", probes, " probes in the volumes of the scene, at most ", rd::kMaxIrradianceProbes,
                    " (nothing changed ; increase the spacing)");
        return;
    }
    owned_->giVolumes = std::move(volumes);
    ++owned_->giRevision;
}

void Scene::probeCascades(bool on)
{
    if (!allowedHere("probeCascades"))
        return;
    if (on && !game_->giAsked_)
        LOG_WARNING("probeCascades: call game.enableGlobalIllumination() first (before run) : no light bounces");
    if (owned_->giCascades == on)
        return;
    owned_->giCascades = on;
    ++owned_->giRevision;
}

void Scene::reflectionProbe(Vec3 position, Vec3 size)
{
    if (!allowedHere("reflectionProbe"))
        return;
    const glm::vec3 half = glm::abs(glm::vec3(size)) * 0.5f;
    const rd::ReflectionProbeDesc desc{.position = position,
                                       .boxMin = glm::vec3(position) - half,
                                       .boxMax = glm::vec3(position) + half,
                                       .blendDistance = std::min(0.5f, 0.25f * std::min(half.x, std::min(half.y, half.z)))};
    if (auto valid = rd::validateReflectionProbe(desc); !valid)
    {
        LOG_WARNING("reflectionProbe: ", valid.error().message, " (no probe)");
        return;
    }
    if (owned_->giReflections.size() >= rd::kMaxReflectionProbes)
    {
        LOG_WARNING("reflectionProbe: at most ", rd::kMaxReflectionProbes, " per scene (no probe)");
        return;
    }
    if (!game_->giAsked_ && !game_->bakedAsked_)
        LOG_WARNING("reflectionProbe: call game.enableGlobalIllumination() first (before run) : nothing is reflected");
    owned_->giReflections.push_back(desc);
    ++owned_->giRevision;
}

void Scene::bakedLighting(std::string file)
{
    if (!allowedHere("bakedLighting"))
        return;
    if (!file.empty() && !game_->bakedAsked_ && !(app().settings().bakeLighting))
        LOG_WARNING("bakedLighting: call game.enableBakedLighting() first (before run) : the file is not read");
    owned_->bakedFile = std::move(file);
    ++owned_->giRevision;
}

// A value outside its enumeration (`Key::kCount`...) is no input : it would read the next device.
bool Scene::keyDown(Key key) const { return key < Key::kCount && game_->down(static_cast<std::size_t>(key)); }
bool Scene::keyPressed(Key key) const { return key < Key::kCount && game_->pressed(static_cast<std::size_t>(key)); }
bool Scene::keyReleased(Key key) const { return key < Key::kCount && game_->released(static_cast<std::size_t>(key)); }
bool Scene::mouseDown(Mouse button) const { return button < Mouse::kCount && game_->down(Game::kKeys + static_cast<std::size_t>(button)); }
bool Scene::mousePressed(Mouse button) const
{
    return button < Mouse::kCount && game_->pressed(Game::kKeys + static_cast<std::size_t>(button));
}
bool Scene::padDown(Pad button) const
{
    return button < Pad::kCount && game_->down(Game::kKeys + Game::kMice + static_cast<std::size_t>(button));
}
bool Scene::padPressed(Pad button) const
{
    return button < Pad::kCount && game_->pressed(Game::kKeys + Game::kMice + static_cast<std::size_t>(button));
}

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

void Scene::setPhysicsRate(int stepsPerSecond)
{
    if (allowedHere("setPhysicsRate"))
        game_->sceneRate_ = clampRate(stepsPerSecond);
}
void Scene::startThread(std::function<void(const StopSignal &)> code) { threads_.start(std::move(code)); }

// ── Timers (API-38) ──

namespace detail
{
// Written under `mutex` (read without it) : `stop()` and the start of a call exclude each other, so no call starts once `stop()`
// returned. Nothing of the code of the game is in it : it may outlive the library that asked for it (rule 13).
struct TimerState
{
    std::mutex mutex;
    std::atomic<bool> stopAsked{false};
    std::atomic<bool> calling{false};
    std::atomic<bool> over{false};

    // A call may start : false once a stop was asked (the call is skipped).
    bool begin()
    {
        const std::lock_guard lock(mutex);
        if (stopAsked.load())
            return false;
        calling.store(true);
        return true;
    }
    void end() { calling.store(false); }
    void stop()
    {
        const std::lock_guard lock(mutex);
        if (!over.load())
            stopAsked.store(true);
    }
    void finish()
    {
        const std::lock_guard lock(mutex);
        over.store(true);
    }
    bool done() const noexcept { return over.load() || (stopAsked.load() && !calling.load()); }
};

TimerHold &TimerHold::operator=(TimerHold &&other) noexcept
{
    if (this != &other)
    {
        if (state_)
            state_->finish();
        state_ = std::move(other.state_);
    }
    return *this;
}

TimerHold::~TimerHold()
{
    if (state_)
        state_->finish();
}
} // namespace detail

void Timer::stop() const
{
    if (state_)
        state_->stop();
}

bool Timer::done() const noexcept { return !state_ || state_->done(); }
bool Timer::stopped() const noexcept { return state_ && state_->stopAsked.load(); }

Timer Scene::every(float seconds, std::function<void()> code)
{
    if (!code)
        return {};
    return every(seconds, [code = std::move(code)](const Timer &) { code(); });
}

Timer Scene::every(float seconds, std::function<void(const Timer &)> code)
{
    if (!code)
        return {};
    const float pause = std::max(seconds, 0.001f);
    auto state = std::make_shared<detail::TimerState>();
    threads_.start(
        [pause, code = std::move(code), self = Timer(state), hold = std::make_shared<detail::TimerHold>(state)](const StopSignal &signal)
        {
            detail::TimerState &timer = *hold->get();
            // API-38 : a stop asked is seen before the next call ; the thread then ends (its code freed, the timer over).
            while (signal.wait(pause) && timer.begin())
            {
                code(self);
                timer.end();
            }
            timer.finish();
        });
    return Timer(std::move(state));
}

Timer Scene::addWait(const char *call, float seconds, std::function<void()> code, double every, std::shared_ptr<detail::TimerState> state)
{
    if (!allowedHere(call) || !code)
        return {};
    const double wait = std::isfinite(seconds) && seconds > 0.0f ? static_cast<double>(seconds) : 0.0;
    waits_.push_back({game_->stepClock_ + wait, std::move(code), every < 0.0 ? -1.0 : wait, waitOrder_++, detail::TimerHold(state)});
    return Timer(std::move(state));
}

Timer Scene::after(float seconds, std::function<void()> code)
{
    return addWait("after", seconds, std::move(code), -1.0, std::make_shared<detail::TimerState>());
}

Timer Scene::repeat(float seconds, std::function<void()> code)
{
    return addWait("repeat", seconds, std::move(code), 0.0, std::make_shared<detail::TimerState>());
}

Timer Scene::repeat(float seconds, std::function<void(const Timer &)> code)
{
    if (!code)
        return addWait("repeat", seconds, {}, 0.0, nullptr); // refused (and reported from a thread) as the other form
    auto state = std::make_shared<detail::TimerState>();
    // The code holds its `Timer` (the state only : nothing of the game in it, no cycle).
    return addWait("repeat", seconds, [code = std::move(code), self = Timer(state)] { code(self); }, 0.0, state);
}

bool Game::runWaits(Scene &scene)
{
    if (scene.waits_.empty())
        return true;
    // A step is a whole number of nanoseconds (1/60 s : 16 666 666 ns) : their sum falls short of the time asked by a few
    // nanoseconds per step. A tenth of a millisecond of slack (a step lasts 1 ms at least) covers 150 000 steps of 60 per second.
    constexpr double kSlack = 1.0e-4;
    const double now = stepClock_ + kSlack;
    std::vector<Scene::Wait> due;
    std::erase_if(scene.waits_,
                  [&](Scene::Wait &wait)
                  {
                      if (wait.timer.get()->stopAsked.load()) // API-38 : stopped, dropped (its `Timer` is over)
                          return true;
                      if (wait.due > now)
                          return false;
                      due.push_back(std::move(wait));
                      return true;
                  });
    // By their time, then in the order of the calls (a repeat keeps the order of its call). Held here : the code may call
    // `after` again, or the scene may go.
    std::stable_sort(due.begin(), due.end(),
                     [](const Scene::Wait &a, const Scene::Wait &b) { return a.due < b.due || (a.due == b.due && a.order < b.order); });
    const std::shared_ptr<Link> link = link_.lock();
    for (Scene::Wait &wait : due)
    {
        detail::TimerState &timer = *wait.timer.get();
        if (!timer.begin()) // API-38 : stopped by a call before it at this step (or from a thread) : skipped
            continue;
        wait.code();
        timer.end();
        if (!link || link->game == nullptr || app_ == nullptr) // detached by that code : the scene is gone
            return false;
        if (wait.every < 0.0 || timer.stopAsked.load()) // once, or stopped by its own code : over when dropped below
            continue;
        // API-35 : `repeat` again, on its grid (no drift) ; once per step at most : the times this step passed are skipped.
        // A change of scene happens at the next picture : the scene is still there (`release` drops what is put back now).
        double next = wait.due + wait.every;
        if (next <= now)
            next = wait.every > 0.0 ? next + (std::floor((now - next) / wait.every) + 1.0) * wait.every : now + kSlack;
        wait.due = next > now ? next : now + kSlack; // a rounding that would land on this step : the next one
        scene.waits_.push_back(std::move(wait));
    }
    return true;
}

FrameStats Scene::frameStats() const { return game_->stats_; }
PhysicsStats Scene::physicsStats() const { return game_->physics_; }

void Game::measureFrame(const app::FrameTime &time)
{
    using Clock = std::chrono::steady_clock;
    const auto now = Clock::now();
    frameAlpha_ = time.alpha;
    frameStep_ = time.fixedStep;
    // The steps of this picture ran between the end of `onFrameStart` and now.
    physics_.physicsMilliseconds =
        frameStarted_ != Clock::time_point{} ? std::chrono::duration<double, std::milli>(now - frameStarted_).count() : 0.0;
    physicsNow_.dt = time.dt;
    physicsNow_.steps = time.steps;
    physicsFrames_.push_back(std::exchange(physicsNow_, {}));
    // The last second of the game (at least the last picture).
    double span = 0.0;
    for (const PhysicsFrame &frame : physicsFrames_)
        span += frame.dt;
    while (physicsFrames_.size() > 1 && span - physicsFrames_.front().dt >= 1.0)
    {
        span -= physicsFrames_.front().dt;
        physicsFrames_.pop_front();
    }
    long long steps = 0;
    double spent = 0.0;
    double longest = 0.0;
    for (const PhysicsFrame &frame : physicsFrames_)
    {
        steps += frame.steps;
        spent += frame.stepSum;
        longest = std::max(longest, frame.stepMax);
    }
    const orosmo::sim::Simulation &simulation = app_->simulation();
    physics_.rate = sceneRate_;
    physics_.stepsPerSecond = span > 0.0 ? static_cast<double>(steps) / span : 0.0;
    physics_.stepsPerFrame = static_cast<double>(steps) / static_cast<double>(physicsFrames_.size());
    physics_.stepsLastFrame = time.steps;
    physics_.stepMilliseconds = steps > 0 ? spent / static_cast<double>(steps) : 0.0;
    physics_.stepMaxMilliseconds = longest;
    physics_.droppedSteps = simulation.droppedSteps() - droppedAtAttach_;
    physics_.lagMilliseconds = time.alpha * time.fixedStep * 1000.0;
}
const std::string &Scene::sceneName() const { return game_->sceneName_; }

ViewHost *Scene::overlayHost()
{
    if (overlay_ != nullptr)
        return overlay_;
    auto added = app().addOverlay();
    if (!added)
    {
        game_->fail("showView: " + added.error().message);
        return nullptr;
    }
    overlay_ = *added;
    return overlay_;
}

Scene *Monitor::currentScene() const { return game_->scene_ && game_->scene_->started_ ? game_->scene_.get() : nullptr; }

bool Scene::pressed(std::string_view name) const
{
    const Actions::Action *action = game_->findAction(*this, name);
    return action != nullptr && (game_->inFixedStep_ ? action->latched : action->pressed);
}

bool Scene::held(std::string_view name) const
{
    const Actions::Action *action = game_->findAction(*this, name);
    return action != nullptr && action->down;
}

bool Scene::released(std::string_view name) const
{
    const Actions::Action *action = game_->findAction(*this, name);
    return action != nullptr && (game_->inFixedStep_ ? action->latchedRelease : action->released);
}

float Scene::value(std::string_view name) const
{
    const Actions::Action *action = game_->findAction(*this, name);
    return action != nullptr ? action->value : 0.0f;
}

void Scene::bind(const std::string &action, std::initializer_list<Input> inputs)
{
    if (!allowedHere("bind"))
        return;
    Actions &target = actions_.actions_.contains(action) || !game_->actions_.actions_.contains(action) ? actions_ : game_->actions_;
    target.add(action, inputs);
}

namespace
{
// The component `type` of `entity`, to change ; null with a warning when the entity has none.
template <class T> T *componentOf(app::Application &application, scn::ComponentType<T> type, Entity entity, const char *call)
{
    T *component = application.world().get(entity, type);
    if (component == nullptr)
        LOG_WARNING(std::string(call) + ": this object does not exist or is not of that kind");
    return component;
}
} // namespace

bool Scene::applyCast(Entity object, bool casts)
{
    scn::World &world = app().world();
    const app::RenderComponentTypes &types = app().components();
    const bool on = casts && app().shadows() != nullptr;
    if (app::MeshRenderer *mesh = world.get(object, types.mesh))
        mesh->castShadows = on;
    else if (app::AnimatedModelComponent *model = world.get(object, types.animatedModel))
        model->castShadows = on;
    else if (app::LightComponent *light = world.get(object, types.light))
        light->castShadows = on;
    else
        return false;
    if (const auto found = owned_->shadows.find(keyOf(object)); found != owned_->shadows.end())
        found->second.casts = found->second.written = on;
    return true;
}

bool Scene::applyStatic(Entity object, bool fixed)
{
    app::MeshRenderer *mesh = app().world().get(object, app().components().mesh);
    if (mesh != nullptr)
        mesh->staticShadow = fixed;
    return mesh != nullptr;
}

void Scene::choose(Entity object, std::uint32_t settings)
{
    if (settings != 0 && !object.isNull())
        owned_->chosen[keyOf(object)] |= settings;
}

void Scene::setCastShadows(Entity shape, bool casts)
{
    if (allowedHere("setCastShadows"))
        setShadow(shape, casts ? Shadow::Cast : Shadow::NoCast);
}

void Scene::setStatic(Entity shape, bool fixed)
{
    if (allowedHere("setStatic"))
        setShadow(shape, fixed ? Shadow::Static : Shadow::Dynamic);
}

void Scene::setShadowCached(Entity light, bool cached)
{
    if (allowedHere("setShadowCached"))
        if (app::LightComponent *component = componentOf(app(), app().components().light, light, "setShadowCached"))
            component->shadowCached = cached;
}

void Scene::setShadowResolution(Entity light, std::uint32_t pixels)
{
    if (allowedHere("setShadowResolution"))
        if (app::LightComponent *component = componentOf(app(), app().components().light, light, "setShadowResolution"))
        {
            component->shadowResolution = tileWithin(pixels);
            component->shadowSplit = false;
        }
}

void Scene::setShadowResolution(Entity light, ShadowResolution pixels)
{
    if (allowedHere("setShadowResolution"))
        if (app::LightComponent *component = componentOf(app(), app().components().light, light, "setShadowResolution"))
        {
            component->shadowResolution = tileWithin(pixels.fixed);
            component->shadowMovingResolution = tileWithin(pixels.moving);
            component->shadowSplit = pixels.fixed > 0 || pixels.moving > 0;
        }
}

bool Scene::applyReceive(Entity object, bool receives)
{
    scn::World &world = app().world();
    const app::RenderComponentTypes &types = app().components();
    if (app::MeshRenderer *mesh = world.get(object, types.mesh))
        mesh->receiveShadows = receives;
    else if (app::AnimatedModelComponent *model = world.get(object, types.animatedModel))
        model->receiveShadows = receives;
    else
        return false;
    return true;
}

bool Scene::applyDedicated(Entity object, bool dedicated)
{
    const auto sphere = owned_->spheres.find(keyOf(object));
    if (sphere == owned_->spheres.end() || !app().world().alive(object))
        return false;
    if (app().shadows() == nullptr)
        return true;
    const Vec3 center(sphere->second);
    const float radius = dedicated ? sphere->second.w : 0.0f;
    if (app::MeshRenderer *shape = app().world().get(object, app().components().mesh))
    {
        shape->dedicatedCenter = center;
        shape->dedicatedRadius = radius;
    }
    else if (app::AnimatedModelComponent *model = app().world().get(object, app().components().animatedModel))
    {
        model->dedicatedCenter = center;
        model->dedicatedRadius = radius;
    }
    if (!dedicated)
        owned_->dedicated.erase(keyOf(object));
    else if (owned_->dedicated.insert(keyOf(object)).second && owned_->dedicated.size() > 8 && !owned_->dedicatedWarned)
    {
        owned_->dedicatedWarned = true;
        LOG_WARNING("setShadow: more than 8 objects with a dedicated shadow : each one costs a picture, and those without room "
                    "keep the ordinary shadow");
    }
    return true;
}

void Scene::setShadow(Entity object, Shadow flags)
{
    if (allowedHere("setShadow") && !later(object, [object, flags](Scene &s) { s.setShadow(object, flags); }))
        (void)applyShadow(object, flags, true, true);
}

// All or nothing : a flag that does not suit the object, or two that contradict, change nothing.
bool Scene::applyShadow(Entity object, Shadow flags, bool mark, bool log)
{
    const auto refuse = [log](const char *why)
    {
        if (log)
            LOG_WARNING(std::string("setShadow: ") + why);
        return false;
    };
    const auto named = [flags](Shadow one) { return has(flags, one); };
    if ((named(Shadow::Ordinary) && named(Shadow::Dedicated)) || (named(Shadow::Cast) && named(Shadow::NoCast)) ||
        (named(Shadow::Receive) && named(Shadow::NoReceive)) || (named(Shadow::Static) && named(Shadow::Dynamic)) ||
        (named(Shadow::Cached) && named(Shadow::Uncached)))
        return refuse("two opposite flags in one call (nothing changed)");
    const int ranks =
        static_cast<int>(named(Shadow::Hero)) + static_cast<int>(named(Shadow::Normal)) + static_cast<int>(named(Shadow::Minor));
    if (ranks > 1)
        return refuse("Hero, Normal and Minor exclude each other (nothing changed)");
    const scn::World &world = std::as_const(app().world());
    const app::RenderComponentTypes &types = app().components();
    const bool shape = world.get(object, types.mesh) != nullptr;
    const bool model = world.get(object, types.animatedModel) != nullptr;
    const bool light = world.get(object, types.light) != nullptr;
    if (!shape && !model && !light)
        return refuse("this object does not exist or is not a shape, a model or a light");
    const bool picture = named(Shadow::Ordinary) || named(Shadow::Dedicated) || ranks == 1;
    if (light && named(Shadow::NoReceive)) // `Receive` on a light : accepted, as before (nothing to change)
        return refuse("NoReceive concerns shapes and models, not lights");
    if (light && (picture || named(Shadow::Static) || named(Shadow::Dynamic)))
        return refuse("Static, Dynamic, Ordinary, Dedicated, Hero, Normal and Minor concern shapes and models, not lights");
    if (!light && (named(Shadow::Cached) || named(Shadow::Uncached)))
        return refuse("Cached and Uncached concern lights");
    if (model && (named(Shadow::Static) || named(Shadow::Dynamic)))
        return refuse("Static and Dynamic concern shapes, not models");
    if (picture && !owned_->spheres.contains(keyOf(object)))
        return refuse("this object is not a shape or model of this scene");

    std::uint32_t chosenNow = 0;
    if (named(Shadow::Cast) || named(Shadow::NoCast))
    {
        (void)applyCast(object, named(Shadow::Cast));
        chosenNow |= bitOf(GroupSetting::Cast);
    }
    if (named(Shadow::Static) || named(Shadow::Dynamic))
    {
        (void)applyStatic(object, named(Shadow::Static));
        chosenNow |= bitOf(GroupSetting::Static);
    }
    if (!light && (named(Shadow::Receive) || named(Shadow::NoReceive)))
    {
        (void)applyReceive(object, named(Shadow::Receive));
        chosenNow |= bitOf(GroupSetting::Receive);
    }
    if (light && (named(Shadow::Cached) || named(Shadow::Uncached)))
        if (app::LightComponent *component = app().world().get(object, types.light))
            component->shadowCached = named(Shadow::Cached);
    if (ranks == 1) // first : `Minor | Dedicated` is Dedicated, with the distance of Minor
    {
        (void)applyDedicated(object, named(Shadow::Hero));
        // Hero and Normal have no distance of their own : the one of the scene or of the game applies to them.
        shadowDistance(object) = named(Shadow::Minor) ? 15.0f : -1.0f;
        chosenNow |= bitOf(GroupSetting::Dedicated) | bitOf(GroupSetting::ShadowDistance);
    }
    if (named(Shadow::Ordinary) || named(Shadow::Dedicated))
    {
        (void)applyDedicated(object, named(Shadow::Dedicated));
        chosenNow |= bitOf(GroupSetting::Dedicated);
    }
    if (mark)
        choose(object, chosenNow);
    return true;
}

void Scene::setShadowImportance(Entity object, ShadowImportance importance)
{
    if (!allowedHere("setShadowImportance") || later(object, [object, importance](Scene &s) { s.setShadowImportance(object, importance); }))
        return;
    const Shadow flag = importance == ShadowImportance::Hero    ? Shadow::Hero
                        : importance == ShadowImportance::Minor ? Shadow::Minor
                                                                : Shadow::Normal;
    (void)applyShadow(object, flag, true, true);
}

void Scene::setShadowPriority(Entity light, int priority)
{
    if (allowedHere("setShadowPriority"))
        if (app::LightComponent *component = componentOf(app(), app().components().light, light, "setShadowPriority"))
            component->shadowPriority = priority;
}

void Scene::setSourceRadius(Entity light, float metres)
{
    if (!std::isfinite(metres))
    {
        LOG_WARNING("setSourceRadius: the radius must be finite (nothing changed)");
        return;
    }
    if (allowedHere("setSourceRadius"))
        if (app::LightComponent *component = componentOf(app(), app().components().light, light, "setSourceRadius"))
            component->sourceRadius = metres < 0.0f ? -1.0f : metres;
}

void Scene::setSourceAngle(Entity sun, float degrees)
{
    if (!std::isfinite(degrees))
    {
        LOG_WARNING("setSourceAngle: the angle must be finite (nothing changed)");
        return;
    }
    if (allowedHere("setSourceAngle"))
        if (app::LightComponent *component = componentOf(app(), app().components().light, sun, "setSourceAngle"))
            component->sourceAngle = degrees < 0.0f ? -1.0f : degrees;
}

void Scene::setLightMode(Entity light, LightMode mode)
{
    if (!allowedHere("setLightMode"))
        return;
    if (mode != LightMode::Realtime && mode != LightMode::Mixed && mode != LightMode::Baked)
    {
        LOG_WARNING("setLightMode: unknown mode (nothing changed)");
        return;
    }
    if (app::LightComponent *component = componentOf(app(), app().components().light, light, "setLightMode"))
        component->lightMode = mode == LightMode::Baked   ? rd::LightBakeRole::kFull
                               : mode == LightMode::Mixed ? rd::LightBakeRole::kIndirect
                                                          : rd::LightBakeRole::kNone;
}

// M10 L7c-7 : a shape that contributes to the baked lighting gets a mesh of its own with lightmap UVs ; `Shadow::Static` unless
// it (or its group) chose `Static` or `Dynamic` (decision A138, point 9).
bool Scene::applyContributeGI(Entity object, bool contributes, bool quiet)
{
    const std::uint64_t key = keyOf(object);
    if (const auto found = owned_->models.find(key); found != owned_->models.end())
    {
        // M10 L7c-8 : a model. Nothing of its own to make : its meshes have their lightmap UVs or not since the file was read ;
        // the bake takes each of its draws, and each gets its place when the baked file is read.
        app::AnimatedModelComponent *component = app().world().get(object, app().components().animatedModel);
        const orosmo::anim::AnimatedModel *model = app().animatedModel(found->second);
        if (component == nullptr || model == nullptr)
            return false;
        if (!contributes)
        {
            component->contributeGI = false;
            return true;
        }
        if (app::detail::lightmapModelMoves(model->model()))
        {
            if (!quiet)
                LOG_WARNING("setContributeGI: an animated model (a skin or an animation in its file) gets no lightmap : lightmaps are for "
                            "static objects (nothing changed : it stays lit as a moving object)");
            return true;
        }
        const std::size_t lit = app::detail::lightmapModelItems(*model);
        const std::size_t draws = model->renderModel().drawCount();
        if (lit < draws && component->receiveGI == app::ReceiveGI::kLightmaps && !component->contributeGI)
            LOG_WARNING(
                "setContributeGI: ", draws - lit, " of the ", draws,
                " mesh(es) of the model have no lightmap UVs (TEXCOORD_1 within 0 and 1) : they hide and bounce the light of the bake "
                "but read no lightmap. Ask for them : ModelDesc::generateLightmapUvs, or \"generateLightmapUvs\": true in the object file");
        component->contributeGI = true;
        return true;
    }
    if (!owned_->shapes.contains(key) && !owned_->texturedShapes.contains(key))
        return false; // a light, or not of this scene
    if (!game_->setShapeLightmapped(*this, object, contributes))
        return false;
    app::MeshRenderer *mesh = app().world().get(object, app().components().mesh);
    if (mesh == nullptr)
        return false;
    mesh->contributeGI = contributes;
    if (!contributes)
        return true;
    const auto own = owned_->chosen.find(key);
    const bool chosen = own != owned_->chosen.end() && (own->second & bitOf(GroupSetting::Static)) != 0;
    const auto in = owned_->groupOf.find(key);
    const bool byGroup = in != owned_->groupOf.end() && owned_->groups[in->second].fixed.has_value();
    if (!chosen && !byGroup)
        (void)applyStatic(object, true);
    return true;
}

void Scene::setContributeGI(Entity object, bool contributes)
{
    if (!allowedHere("setContributeGI") || later(object, [object, contributes](Scene &s) { s.setContributeGI(object, contributes); }))
        return;
    if (!applyContributeGI(object, contributes))
    {
        LOG_WARNING("setContributeGI: only the cubes, spheres, planes and models of this scene contribute to the baked lighting");
        return;
    }
    choose(object, bitOf(GroupSetting::ContributeGI));
}

bool Scene::contributeGIOf(Entity object) const
{
    if (!allowedHere("contributeGI"))
        return false;
    const app::MeshRenderer *mesh = std::as_const(game_->app_->world()).get(object, game_->app_->components().mesh);
    if (mesh != nullptr)
        return mesh->contributeGI;
    const app::AnimatedModelComponent *model =
        std::as_const(game_->app_->world()).get(object, game_->app_->components().animatedModel); // M10 L7c-8
    return model != nullptr && model->contributeGI;
}

void Scene::setReceiveGI(Entity object, ReceiveGI receive)
{
    if (!allowedHere("setReceiveGI") || later(object, [object, receive](Scene &s) { s.setReceiveGI(object, receive); }))
        return;
    if (receive != ReceiveGI::Lightmaps && receive != ReceiveGI::LightProbes)
    {
        LOG_WARNING("setReceiveGI: unknown value (nothing changed)");
        return;
    }
    const app::ReceiveGI reads = receive == ReceiveGI::Lightmaps ? app::ReceiveGI::kLightmaps : app::ReceiveGI::kLightProbes;
    if (app::AnimatedModelComponent *model = app().world().get(object, app().components().animatedModel)) // M10 L7c-8
        model->receiveGI = reads;
    else if (app::MeshRenderer *mesh = componentOf(app(), app().components().mesh, object, "setReceiveGI"))
        mesh->receiveGI = reads;
}

void Scene::setLightmapScale(Entity object, float scale)
{
    if (!allowedHere("setLightmapScale") || later(object, [object, scale](Scene &s) { s.setLightmapScale(object, scale); }))
        return;
    if (!std::isfinite(scale) || !(scale > 0.0f))
    {
        LOG_WARNING("setLightmapScale: the scale must be finite and more than 0 (nothing changed)");
        return;
    }
    if (app::AnimatedModelComponent *model = app().world().get(object, app().components().animatedModel)) // M10 L7c-8
        model->lightmapScale = scale;
    else if (app::MeshRenderer *mesh = componentOf(app(), app().components().mesh, object, "setLightmapScale"))
        mesh->lightmapScale = scale;
}

void Scene::setLightmapResolution(Entity object, std::uint32_t texels)
{
    if (!allowedHere("setLightmapResolution") || later(object, [object, texels](Scene &s) { s.setLightmapResolution(object, texels); }))
        return;
    if (texels > 16384)
    {
        LOG_WARNING("setLightmapResolution: at most 16384 texels (nothing changed)");
        return;
    }
    if (app::AnimatedModelComponent *model = app().world().get(object, app().components().animatedModel)) // M10 L7c-8
        model->lightmapResolution = texels;
    else if (app::MeshRenderer *mesh = componentOf(app(), app().components().mesh, object, "setLightmapResolution"))
        mesh->lightmapResolution = texels;
}

void Scene::lightmapResolution(float texelsPerMetre)
{
    if (!allowedHere("lightmapResolution"))
        return;
    if (!std::isfinite(texelsPerMetre) || texelsPerMetre < 0.0f || texelsPerMetre > 1000.0f)
    {
        LOG_WARNING("lightmapResolution: more than 0 and at most 1000 texels per metre, or 0 (nothing changed)");
        return;
    }
    owned_->lightmapTexels = texelsPerMetre;
}

void Scene::setBakedPath(Entity light, std::vector<Position> points, int keyframes)
{
    if (!allowedHere("setBakedPath"))
        return;
    const app::BakedLightPath path{
        .light = light, .points = std::move(points), .keyframes = keyframes < 0 ? 0u : static_cast<std::uint32_t>(keyframes)};
    if (auto valid = path.validate(); !valid)
    {
        LOG_WARNING("setBakedPath: ", valid.error().message, " (nothing changed)");
        return;
    }
    app::LightComponent *component = componentOf(app(), app().components().light, light, "setBakedPath");
    if (component == nullptr)
        return;
    if (owned_->bakedPath && keyOf(owned_->bakedPath->light) != keyOf(light))
    {
        LOG_WARNING("setBakedPath: one light on a baked path per scene : the path moves to this light");
        if (app::LightComponent *before = app().world().get(owned_->bakedPath->light, app().components().light))
            before->bakedPath = false;
    }
    component->bakedPath = true;
    setPosition(light, path.positionAt(0.0));
    owned_->bakedPath = Owned::BakedPath{.light = light, .points = path.points, .keyframes = path.keyframes, .t = 0.0f};
    ++owned_->giRevision;
}

void Scene::setPathPosition(Entity light, float t)
{
    if (!allowedHere("setPathPosition") || std::isnan(t))
        return;
    if (!owned_->bakedPath || keyOf(owned_->bakedPath->light) != keyOf(light))
    {
        if (!owned_->pathWarned)
            LOG_WARNING("setPathPosition: this light has no baked path (setBakedPath first) : nothing changed (said once)");
        owned_->pathWarned = true;
        return;
    }
    if (app().bakingLighting())
        return; // the bake places the light at its keyframes
    Owned::BakedPath &path = *owned_->bakedPath;
    path.t = std::clamp(t, 0.0f, 1.0f);
    setPosition(light, app::pathPosition(path.points, path.t));
    app().setBakedLightingBlend(path.t);
}

void Scene::setShadowMaxDistance(Entity object, float metres)
{
    if (allowedHere("setShadowMaxDistance") && !later(object, [object, metres](Scene &s) { s.setShadowMaxDistance(object, metres); }))
    {
        shadowDistance(object) = metres > 0.0f ? metres : 0.0f;
        choose(object, bitOf(GroupSetting::ShadowDistance));
    }
}

float &Scene::shadowDistance(Entity object)
{
    Owned::ShadowState &shadow = owned_->shadows[keyOf(object)];
    if (shadow.entity == scn::kNullEntity) // first thing asked about it : what it does now is what is wanted
    {
        shadow.entity = object;
        const scn::World &world = std::as_const(app().world());
        if (const app::MeshRenderer *mesh = world.get(object, app().components().mesh))
            shadow.casts = shadow.written = mesh->castShadows;
        else if (const app::AnimatedModelComponent *model = world.get(object, app().components().animatedModel))
            shadow.casts = shadow.written = model->castShadows;
    }
    return shadow.maxDistance;
}

void Scene::setShadowMaxDistance(float metres)
{
    if (allowedHere("setShadowMaxDistance"))
        owned_->shadowMaxDistance = metres > 0.0f ? metres : 0.0f;
}

void Game::applyShadowDistances(Scene &scene)
{
    if (app_->shadows() == nullptr)
        return;
    scn::World &world = app_->world();
    const float common = scene.owned_->shadowMaxDistance >= 0.0f ? scene.owned_->shadowMaxDistance : shadowMaxDistance_;
    // Objects under a common limit are followed from their first picture.
    if (common > 0.0f)
    {
        for (const Entity entity : scene.owned_->entities)
        {
            const std::uint64_t key = keyOf(entity);
            if (scene.owned_->shadows.contains(key))
                continue;
            if (const app::MeshRenderer *mesh = std::as_const(world).get(entity, app_->components().mesh))
                scene.owned_->shadows.emplace(key, Scene::Owned::ShadowState{entity, mesh->castShadows, mesh->castShadows, false, -1.0f});
            else if (const app::AnimatedModelComponent *model = std::as_const(world).get(entity, app_->components().animatedModel))
                scene.owned_->shadows.emplace(key, Scene::Owned::ShadowState{entity, model->castShadows, model->castShadows, false, -1.0f});
        }
    }
    const Position eye(app_->camera().position());
    for (auto it = scene.owned_->shadows.begin(); it != scene.owned_->shadows.end();)
    {
        Scene::Owned::ShadowState &shadow = it->second;
        const scn::Transform *place = std::as_const(world).transform(shadow.entity);
        if (place == nullptr) // destroyed
        {
            it = scene.owned_->shadows.erase(it);
            continue;
        }
        const float limit = shadow.maxDistance >= 0.0f ? shadow.maxDistance : common;
        const double distance = glm::length(Position(place->worldPosition) - eye);
        // Back only a little inside the limit : no flicker on the edge.
        shadow.tooFar = limit > 0.0f && distance > static_cast<double>(shadow.tooFar ? limit * 0.95f : limit);
        // The choice of the game stays apart from what the distance hides.
        const auto apply = [&shadow](bool now, auto &&component)
        {
            if (now != shadow.written) // written by the game on the component since
                shadow.casts = now;
            shadow.written = shadow.casts && !shadow.tooFar;
            if (now != shadow.written)
                component()->castShadows = shadow.written;
        };
        if (const app::MeshRenderer *mesh = std::as_const(world).get(shadow.entity, app_->components().mesh))
            apply(mesh->castShadows, [&] { return world.get(shadow.entity, app_->components().mesh); });
        else if (const app::AnimatedModelComponent *model = std::as_const(world).get(shadow.entity, app_->components().animatedModel))
            apply(model->castShadows, [&] { return world.get(shadow.entity, app_->components().animatedModel); });
        ++it;
    }
}

void Scene::changeScene(std::string name, SceneChange change)
{
    if (!allowedHere("changeScene"))
        return;
    game_->nextScene_ = std::move(name);
    game_->nextChange_ = std::move(change);
    game_->nextPrepare_ = false;
}

void Scene::changeSceneWhenReady(std::string name)
{
    if (!allowedHere("changeSceneWhenReady"))
        return;
    game_->nextScene_ = std::move(name);
    game_->nextChange_ = {.whileLoading = WhileLoading::Stay};
    game_->nextPrepare_ = true;
}

bool Scene::sceneReady(std::string_view name) const { return game_->sceneReady(name); }

const std::string &Scene::loadingTarget() const { return game_->loadingTarget_; }

void Scene::prepareScene(const std::string &name)
{
    if (allowedHere("prepareScene"))
        game_->prepareScene(name);
}

SceneProgress Scene::sceneProgress(std::string_view name) const { return game_->sceneProgress(name); }

void Scene::dropPreparedScene(std::string_view name)
{
    if (allowedHere("dropPreparedScene"))
        game_->dropPreparedScene(name);
}
void Scene::quit()
{
    if (allowedHere("quit"))
        app().quit();
}

void Scene::hideView()
{
    if (!app().hasUi())
        return;
    if (monitor_)
    {
        if (overlay_ != nullptr)
            (void)app().removeOverlay(overlay_);
        overlay_ = nullptr;
        return;
    }
    if (auto cleared = app().views().clear(); !cleared)
        LOG_WARNING("hideView: ", cleared.error().message);
}

// ── Groups ───────────────────────────────────────────────────────────────────

Group Scene::group(std::string name)
{
    if (!allowedHere("group"))
        return {};
    if (link_ == nullptr)
    {
        LOG_WARNING("group: a group belongs in start() or later, not in the constructor");
        return {};
    }
    if (!name.empty())
        for (std::size_t i = 0; i < owned_->groups.size(); ++i)
            if (owned_->groups[i].alive && owned_->groups[i].name == name)
                return groupHandle(static_cast<std::uint32_t>(i));
    std::size_t id = 0;
    while (id < owned_->groups.size() && owned_->groups[id].alive)
        ++id;
    if (id == owned_->groups.size())
        owned_->groups.emplace_back();
    GroupState &made = owned_->groups[id];
    made.alive = true;
    made.name = std::move(name);
    return groupHandle(static_cast<std::uint32_t>(id));
}

Group Scene::groupHandle(std::uint32_t id) const
{
    Group group;
    group.link_ = link_;
    group.serial_ = serial_;
    group.id_ = id;
    group.generation_ = owned_->groups[id].generation;
    return group;
}

Scene::GroupState *Scene::groupState(const Group &group, const char *call)
{
    if (group.id_ < owned_->groups.size() && owned_->groups[group.id_].alive && owned_->groups[group.id_].generation == group.generation_)
        return &owned_->groups[group.id_];
    if (call != nullptr)
        LOG_WARNING(std::string("Group::") + call + ": this group no longer exists (destroyed, dissolved, or never made)");
    return nullptr;
}

void Scene::joinGroup(GroupState &state, std::uint32_t id, Entity object, std::uint32_t only)
{
    state.members.push_back(handle(object));
    owned_->groupOf[keyOf(object)] = id;
    applyGroup(state, object, only);
}

void Scene::leaveGroup(Entity object)
{
    const auto found = owned_->groupOf.find(keyOf(object));
    if (found == owned_->groupOf.end())
        return;
    if (found->second < owned_->groups.size())
        std::erase(owned_->groups[found->second].members, object);
    owned_->groupOf.erase(found);
}

Entity Scene::joinNew(const Group &group, Entity made)
{
    if (!made.isNull())
        if (GroupState *state = groupState(group, nullptr))
            joinGroup(*state, group.id_, made, kEverySetting);
    return made;
}

// What the group defines, for the settings asked, except the ones the object chose itself.
void Scene::applyGroup(GroupState &state, Entity object, std::uint32_t settings)
{
    const auto own = owned_->chosen.find(keyOf(object));
    const std::uint32_t mine = own != owned_->chosen.end() ? own->second : 0;
    const auto wants = [&](GroupSetting one) { return (settings & bitOf(one)) != 0 && (mine & bitOf(one)) == 0; };
    const bool known = owned_->spheres.contains(keyOf(object)); // a shape or a model of this scene
    if (wants(GroupSetting::Cast) && state.cast)
        (void)applyCast(object, *state.cast);
    if (wants(GroupSetting::Static) && state.fixed)
        (void)applyStatic(object, *state.fixed);
    if (wants(GroupSetting::Dedicated) && state.dedicated)
        (void)applyDedicated(object, *state.dedicated);
    if (wants(GroupSetting::ShadowDistance) && state.maxDistance && known)
        shadowDistance(object) = *state.maxDistance;
    if (wants(GroupSetting::Visible) && state.visible)
        (void)applyVisible(object, *state.visible);
    if (wants(GroupSetting::Receive) && state.receive)
        (void)applyReceive(object, *state.receive);
    if (wants(GroupSetting::Active) && state.active) // API-40 : its lights too (API-34 : they were not)
        (void)applyActive(object, *state.active);
    if (wants(GroupSetting::AnimationEndPose) && state.endPose && owned_->models.contains(keyOf(object))) // API-41 : models
        (void)applyEndPose(object, *state.endPose);
    if (wants(GroupSetting::ShadowLod) && state.shadowLod && known)
        (void)setDetails(object, *state.shadowLod, true);
    if (wants(GroupSetting::Lod) && state.lod && owned_->models.contains(keyOf(object)))
        (void)setDetails(object, *state.lod, false);
    // M10 L7c-7 : shapes (lights : nothing, without a warning) ; after Static, which it may imply. M10 L7c-8 : static models too.
    if (wants(GroupSetting::ContributeGI) && state.contributeGI &&
        (owned_->shapes.contains(keyOf(object)) || owned_->texturedShapes.contains(keyOf(object)) ||
         owned_->models.contains(keyOf(object))))
        (void)applyContributeGI(object, *state.contributeGI, true);
}

namespace
{
bool levelsAreValid(const std::vector<DetailLevel> &levels, const char *call)
{
    float previous = 0.0f;
    for (const DetailLevel &level : levels)
    {
        if (!std::isfinite(level.distance) || !(level.distance > previous) || (level.mesh.file.empty() && !level.mesh.data))
        {
            LOG_WARNING(std::string(call) + ": each level needs a mesh and a distance greater than the one before");
            return false;
        }
        previous = level.distance;
    }
    return true;
}

// The call is checked here once for a whole group ; `Scene::applyShadow` checks it for one object.
bool groupFlagsAreValid(Shadow flags)
{
    const auto named = [flags](Shadow one) { return has(flags, one); };
    const auto refuse = [](const char *why)
    {
        LOG_WARNING(std::string("Group::setShadow: ") + why);
        return false;
    };
    if ((named(Shadow::Ordinary) && named(Shadow::Dedicated)) || (named(Shadow::Cast) && named(Shadow::NoCast)) ||
        (named(Shadow::Static) && named(Shadow::Dynamic)) || (named(Shadow::Receive) && named(Shadow::NoReceive)))
        return refuse("two opposite flags in one call (nothing changed)");
    if (static_cast<int>(named(Shadow::Hero)) + static_cast<int>(named(Shadow::Normal)) + static_cast<int>(named(Shadow::Minor)) > 1)
        return refuse("Hero, Normal and Minor exclude each other (nothing changed)");
    if (named(Shadow::Cached) || named(Shadow::Uncached))
        return refuse("Cached and Uncached concern lights, which a group does not set (use the light's own setShadow)");
    return true;
}
} // namespace

// ── Entity ───────────────────────────────────────────────────────────────────

Scene *Entity::scene(const char *call) const
{
    if (link_ != nullptr && link_->scene != nullptr && link_->serial == serial_)
        return link_->scene;
    LOG_WARNING(std::string(call) + ": the scene of this object is gone, or the handle did not come from a scene (use the Scene call)");
    return nullptr;
}

Entity Entity::setPosition(Position where) const
{
    if (Scene *s = scene("setPosition"))
        s->setPosition(*this, where);
    return *this;
}
Entity Entity::teleport(Position where) const
{
    if (Scene *s = scene("teleport"))
        s->teleport(*this, where);
    return *this;
}
Entity Entity::setScale(Vec3 scale) const
{
    if (Scene *s = scene("setScale"))
        s->setScale(*this, scale);
    return *this;
}
Entity Entity::setScale(float uniform) const { return setScale(Vec3{uniform}); }
Entity Entity::setRotation(Vec3 degrees) const
{
    if (Scene *s = scene("setRotation"))
        s->setRotation(*this, degrees);
    return *this;
}
Entity Entity::rotate(Vec3 degrees) const
{
    if (Scene *s = scene("rotate"))
        s->rotate(*this, degrees);
    return *this;
}
Entity Entity::setActive(bool active) const
{
    if (Scene *s = scene("setActive"))
        s->setActive(*this, active);
    return *this;
}

bool Entity::active() const
{
    Scene *s = scene("active");
    return s != nullptr && s->activeOf(*this);
}

Entity Entity::setAnimationEndPose(AnimationEndPose pose) const
{
    if (Scene *s = scene("setAnimationEndPose"))
        s->setAnimationEndPose(*this, pose);
    return *this;
}

AnimationEndPose Entity::animationEndPose() const
{
    Scene *s = scene("animationEndPose");
    return s != nullptr ? s->animationEndPoseOf(*this) : AnimationEndPose::HoldLastPose;
}

Entity Entity::setVisible(bool visible) const
{
    if (Scene *s = scene("setVisible"))
        s->setVisible(*this, visible);
    return *this;
}
Entity Entity::setInstanced(bool instanced) const
{
    if (Scene *s = scene("setInstanced"))
        s->setInstanced(*this, instanced);
    return *this;
}
Entity Entity::setShadow(Shadow flags) const
{
    if (Scene *s = scene("setShadow"))
        s->setShadow(*this, flags);
    return *this;
}
Entity Entity::setShadowImportance(ShadowImportance importance) const
{
    if (Scene *s = scene("setShadowImportance"))
        s->setShadowImportance(*this, importance);
    return *this;
}
Entity Entity::setShadowResolution(std::uint32_t pixels) const
{
    if (Scene *s = scene("setShadowResolution"))
        s->setShadowResolution(*this, pixels);
    return *this;
}
Entity Entity::setShadowResolution(ShadowResolution pixels) const
{
    if (Scene *s = scene("setShadowResolution"))
        s->setShadowResolution(*this, pixels);
    return *this;
}
Entity Entity::setGlow(Color color, float strength) const
{
    if (Scene *s = scene("setGlow"))
        s->setGlow(*this, color, strength);
    return *this;
}
Entity Entity::setRoughness(float roughness) const
{
    if (Scene *s = scene("setRoughness"))
        s->setRoughness(*this, roughness);
    return *this;
}
Entity Entity::setMetallic(float metallic) const
{
    if (Scene *s = scene("setMetallic"))
        s->setMetallic(*this, metallic);
    return *this;
}
Entity Entity::setTransmission(float factor, float ior) const
{
    if (Scene *s = scene("setTransmission"))
        s->setTransmission(*this, factor, ior);
    return *this;
}
Entity Entity::setVolume(float thickness, Color attenuationColor, float attenuationDistance) const
{
    if (Scene *s = scene("setVolume"))
        s->setVolume(*this, thickness, attenuationColor, attenuationDistance);
    return *this;
}
Entity Entity::setTransmissionTexture(const std::string &path) const
{
    if (Scene *s = scene("setTransmissionTexture"))
        s->setTransmissionTexture(*this, path);
    return *this;
}
Entity Entity::setEmissiveLighting(bool lights) const
{
    if (Scene *s = scene("setEmissiveLighting"))
        s->setEmissiveLighting(*this, lights);
    return *this;
}
bool Entity::emissiveLighting() const
{
    Scene *s = scene("emissiveLighting");
    return s != nullptr && s->emissiveLightingOf(*this);
}
Entity Entity::removeGlow() const
{
    if (Scene *s = scene("removeGlow"))
        s->removeGlow(*this);
    return *this;
}
Entity Entity::setSpotAngle(float degrees) const
{
    if (Scene *s = scene("setSpotAngle"))
        s->setSpotAngle(*this, degrees);
    return *this;
}
Entity Entity::setSpotSoftness(float softness) const
{
    if (Scene *s = scene("setSpotSoftness"))
        s->setSpotSoftness(*this, softness);
    return *this;
}
Entity Entity::setLightSize(float width, float height) const
{
    if (Scene *s = scene("setLightSize"))
        s->setLightSize(*this, width, height);
    return *this;
}
Entity Entity::setTwoSided(bool twoSided) const
{
    if (Scene *s = scene("setTwoSided"))
        s->setTwoSided(*this, twoSided);
    return *this;
}
Entity Entity::setLightMode(LightMode mode) const
{
    if (Scene *s = scene("setLightMode"))
        s->setLightMode(*this, mode);
    return *this;
}
Entity Entity::setContributeGI(bool contributes) const
{
    if (Scene *s = scene("setContributeGI"))
        s->setContributeGI(*this, contributes);
    return *this;
}
bool Entity::contributeGI() const
{
    const Scene *s = scene("contributeGI");
    return s != nullptr && s->contributeGIOf(*this);
}
Entity Entity::setReceiveGI(ReceiveGI receive) const
{
    if (Scene *s = scene("setReceiveGI"))
        s->setReceiveGI(*this, receive);
    return *this;
}
Entity Entity::setLightmapScale(float scale) const
{
    if (Scene *s = scene("setLightmapScale"))
        s->setLightmapScale(*this, scale);
    return *this;
}
Entity Entity::setLightmapResolution(std::uint32_t texels) const
{
    if (Scene *s = scene("setLightmapResolution"))
        s->setLightmapResolution(*this, texels);
    return *this;
}
Entity Entity::setBakedPath(std::vector<Position> points, int keyframes) const
{
    if (Scene *s = scene("setBakedPath"))
        s->setBakedPath(*this, std::move(points), keyframes);
    return *this;
}
Entity Entity::setPathPosition(float t) const
{
    if (Scene *s = scene("setPathPosition"))
        s->setPathPosition(*this, t);
    return *this;
}
Entity Entity::setShadowPriority(int priority) const
{
    if (Scene *s = scene("setShadowPriority"))
        s->setShadowPriority(*this, priority);
    return *this;
}
Entity Entity::setSourceRadius(float metres) const
{
    if (Scene *s = scene("setSourceRadius"))
        s->setSourceRadius(*this, metres);
    return *this;
}
Entity Entity::setSourceAngle(float degrees) const
{
    if (Scene *s = scene("setSourceAngle"))
        s->setSourceAngle(*this, degrees);
    return *this;
}
Entity Entity::setShadowMaxDistance(float metres) const
{
    if (Scene *s = scene("setShadowMaxDistance"))
        s->setShadowMaxDistance(*this, metres);
    return *this;
}
Entity Entity::setLod(std::vector<DetailLevel> levels) const
{
    if (Scene *s = scene("setLod"))
        (void)s->setLod(*this, std::move(levels));
    return *this;
}
Entity Entity::setShadowLod(std::vector<DetailLevel> levels) const
{
    if (Scene *s = scene("setShadowLod"))
        (void)s->setShadowLod(*this, std::move(levels));
    return *this;
}

Group Entity::group() const
{
    Scene *s = scene("group");
    if (s == nullptr || !s->allowedHere("group"))
        return {};
    const auto found = s->owned_->groupOf.find(keyOf(*this));
    return found != s->owned_->groupOf.end() ? s->groupHandle(found->second) : Group{};
}

Entity Entity::inherit(GroupSetting setting) const
{
    Scene *s = scene("inherit");
    if (s == nullptr || !s->allowedHere("inherit"))
        return *this;
    if (s->later(*this, [self = *this, setting](Scene &) { (void)self.inherit(setting); }))
    {
        if (setting == GroupSetting::Active)
            s->owned_->activeAsked.erase(keyOf(*this)); // API-34 : read meanwhile as the group's
        return *this;                                   // API-32 : in order with the settings kept for when it arrives
    }
    const std::uint32_t bits = bitOf(setting);
    if (const auto found = s->owned_->chosen.find(keyOf(*this)); found != s->owned_->chosen.end())
    {
        found->second &= ~bits;
        if (found->second == 0)
            s->owned_->chosen.erase(found);
    }
    if (const auto in = s->owned_->groupOf.find(keyOf(*this)); in != s->owned_->groupOf.end())
        s->applyGroup(s->owned_->groups[in->second], *this, bits);
    return *this;
}

Entity Entity::inherit() const
{
    Scene *s = scene("inherit");
    if (s == nullptr || !s->allowedHere("inherit"))
        return *this;
    if (s->later(*this, [self = *this](Scene &) { (void)self.inherit(); }))
    {
        s->owned_->activeAsked.erase(keyOf(*this)); // API-34 : read meanwhile as the group's
        return *this;
    }
    s->owned_->chosen.erase(keyOf(*this));
    if (const auto in = s->owned_->groupOf.find(keyOf(*this)); in != s->owned_->groupOf.end())
        s->applyGroup(s->owned_->groups[in->second], *this, kEverySetting);
    return *this;
}

bool Entity::exists() const
{
    Scene *s = scene("exists");
    return s != nullptr && s->exists(*this);
}
Position Entity::position() const
{
    Scene *s = scene("position");
    return s != nullptr ? s->positionOf(*this) : Position{0.0};
}
Vec3 Entity::scale() const
{
    Scene *s = scene("scale");
    return s != nullptr ? s->scaleOf(*this) : Vec3{1.0f};
}
Vec3 Entity::rotation() const
{
    Scene *s = scene("rotation");
    return s != nullptr ? s->rotationOf(*this) : Vec3{0.0f};
}
bool Entity::visible() const
{
    Scene *s = scene("visible");
    return s != nullptr && s->visibleOf(*this);
}
void Entity::destroy() const
{
    if (Scene *s = scene("destroy"))
        s->destroy(*this);
}

// ── Group ────────────────────────────────────────────────────────────────────

Scene *Group::scene(const char *call) const
{
    if (link_ != nullptr && link_->scene != nullptr && link_->serial == serial_)
        return link_->scene;
    LOG_WARNING(std::string("Group::") + call + ": the scene of this group is gone, or this is no group (`Scene::group`)");
    return nullptr;
}

Group::operator bool() const
{
    return link_ != nullptr && link_->scene != nullptr && link_->serial == serial_ && link_->scene->groupState(*this, nullptr) != nullptr;
}

std::string Group::name() const
{
    if (Scene *s = scene("name"))
        if (const Scene::GroupState *state = s->groupState(*this, "name"))
        {
            if (const Scene::Waiting *waiting = s->waitingFor(*this)) // API-32 : named by its file
                s->early(*waiting, "Group::name");
            return state->name;
        }
    return {};
}

Entity Group::cube(const Shape &shape) const
{
    Scene *s = scene("cube");
    return s != nullptr && s->groupState(*this, "cube") != nullptr ? s->joinNew(*this, s->cube(shape)) : Entity{};
}
Entity Group::sphere(const Shape &shape) const
{
    Scene *s = scene("sphere");
    return s != nullptr && s->groupState(*this, "sphere") != nullptr ? s->joinNew(*this, s->sphere(shape)) : Entity{};
}
Entity Group::plane(const Shape &shape) const
{
    Scene *s = scene("plane");
    return s != nullptr && s->groupState(*this, "plane") != nullptr ? s->joinNew(*this, s->plane(shape)) : Entity{};
}
Entity Group::model(const std::string &path, const ModelDesc &desc) const
{
    Scene *s = scene("model");
    return s != nullptr && s->groupState(*this, "model") != nullptr ? s->joinNew(*this, s->model(path, desc)) : Entity{};
}
Entity Group::model(orosmo::assets::Model data, const ModelDesc &desc) const
{
    Scene *s = scene("model");
    return s != nullptr && s->groupState(*this, "model") != nullptr ? s->joinNew(*this, s->model(std::move(data), desc)) : Entity{};
}

bool Group::add(Entity object) const
{
    Scene *s = scene("add");
    if (s == nullptr || !s->allowedHere("Group::add"))
        return false;
    Scene::GroupState *state = s->groupState(*this, "add");
    if (state == nullptr)
        return false;
    if (object.isNull() || !s->app().world().alive(object) || std::ranges::find(s->owned_->entities, object) == s->owned_->entities.end())
    {
        LOG_WARNING("Group::add: this object does not exist, or was not made by the scene of the group");
        return false;
    }
    if (const auto in = s->owned_->groupOf.find(keyOf(object)); in != s->owned_->groupOf.end() && in->second == id_)
        return true;
    s->leaveGroup(object); // one group at most
    s->joinGroup(*state, id_, object, kEverySetting);
    return true;
}

bool Group::remove(Entity object) const
{
    Scene *s = scene("remove");
    if (s == nullptr || !s->allowedHere("Group::remove") || s->groupState(*this, "remove") == nullptr)
        return false;
    const auto in = s->owned_->groupOf.find(keyOf(object));
    if (in == s->owned_->groupOf.end() || in->second != id_)
        return false;
    s->leaveGroup(object);
    return true;
}

bool Group::contains(Entity object) const
{
    Scene *s = scene("contains");
    if (s == nullptr || s->groupState(*this, "contains") == nullptr)
        return false;
    const auto in = s->owned_->groupOf.find(keyOf(object));
    return in != s->owned_->groupOf.end() && in->second == id_;
}

std::vector<Entity> Group::members() const
{
    Scene *s = scene("members");
    if (s == nullptr)
        return {};
    const Scene::GroupState *state = s->groupState(*this, "members");
    if (const Scene::Waiting *waiting = state != nullptr ? s->waitingFor(*this) : nullptr) // API-32 : its objects come with its file
        s->early(*waiting, "Group::members");
    return state != nullptr ? state->members : std::vector<Entity>{};
}

Group Group::setShadow(Shadow flags) const
{
    Scene *s = scene("setShadow");
    if (s == nullptr || !s->allowedHere("Group::setShadow"))
        return *this;
    Scene::GroupState *state = s->groupState(*this, "setShadow");
    if (state == nullptr || !groupFlagsAreValid(flags))
        return *this;
    const auto named = [flags](Shadow one) { return has(flags, one); };
    std::uint32_t changed = 0;
    if (named(Shadow::Cast) || named(Shadow::NoCast))
    {
        state->cast = named(Shadow::Cast);
        changed |= bitOf(GroupSetting::Cast);
    }
    if (named(Shadow::Static) || named(Shadow::Dynamic))
    {
        state->fixed = named(Shadow::Static);
        changed |= bitOf(GroupSetting::Static);
    }
    if (named(Shadow::Receive) || named(Shadow::NoReceive))
    {
        state->receive = named(Shadow::Receive);
        changed |= bitOf(GroupSetting::Receive);
    }
    if (named(Shadow::Hero) || named(Shadow::Normal) || named(Shadow::Minor))
    {
        state->dedicated = named(Shadow::Hero);
        state->maxDistance = named(Shadow::Minor) ? 15.0f : -1.0f;
        changed |= bitOf(GroupSetting::Dedicated) | bitOf(GroupSetting::ShadowDistance);
    }
    if (named(Shadow::Ordinary) || named(Shadow::Dedicated))
    {
        state->dedicated = named(Shadow::Dedicated);
        changed |= bitOf(GroupSetting::Dedicated);
    }
    const std::vector<Entity> members = state->members;
    for (const Entity &member : members)
        s->applyGroup(*state, member, changed);
    return *this;
}

Group Group::setShadowMaxDistance(float metres) const
{
    Scene *s = scene("setShadowMaxDistance");
    if (s == nullptr || !s->allowedHere("Group::setShadowMaxDistance"))
        return *this;
    if (Scene::GroupState *state = s->groupState(*this, "setShadowMaxDistance"))
    {
        state->maxDistance = metres > 0.0f ? metres : 0.0f;
        const std::vector<Entity> members = state->members;
        for (const Entity &member : members)
            s->applyGroup(*state, member, bitOf(GroupSetting::ShadowDistance));
    }
    return *this;
}

Group Group::setLod(std::vector<DetailLevel> levels) const
{
    Scene *s = scene("setLod");
    if (s == nullptr || !s->allowedHere("Group::setLod"))
        return *this;
    if (Scene::GroupState *state = s->groupState(*this, "setLod"); state != nullptr && levelsAreValid(levels, "Group::setLod"))
    {
        state->lod = std::move(levels);
        const std::vector<Entity> members = state->members;
        for (const Entity &member : members)
            s->applyGroup(*state, member, bitOf(GroupSetting::Lod));
    }
    return *this;
}

Group Group::setShadowLod(std::vector<DetailLevel> levels) const
{
    Scene *s = scene("setShadowLod");
    if (s == nullptr || !s->allowedHere("Group::setShadowLod"))
        return *this;
    if (Scene::GroupState *state = s->groupState(*this, "setShadowLod"); state != nullptr && levelsAreValid(levels, "Group::setShadowLod"))
    {
        state->shadowLod = std::move(levels);
        const std::vector<Entity> members = state->members;
        for (const Entity &member : members)
            s->applyGroup(*state, member, bitOf(GroupSetting::ShadowLod));
    }
    return *this;
}

Group Group::setVisible(bool visible) const
{
    Scene *s = scene("setVisible");
    if (s == nullptr || !s->allowedHere("Group::setVisible"))
        return *this;
    if (Scene::GroupState *state = s->groupState(*this, "setVisible"))
    {
        state->visible = visible;
        const std::vector<Entity> members = state->members;
        for (const Entity &member : members)
            s->applyGroup(*state, member, bitOf(GroupSetting::Visible));
    }
    return *this;
}

Group Group::setActive(bool active) const
{
    Scene *s = scene("setActive");
    if (s == nullptr || !s->allowedHere("Group::setActive"))
        return *this;
    if (Scene::GroupState *state = s->groupState(*this, "setActive"))
    {
        state->active = active;
        const std::vector<Entity> members = state->members;
        for (const Entity &member : members)
            s->applyGroup(*state, member, bitOf(GroupSetting::Active));
    }
    return *this;
}

Group Group::setAnimationEndPose(AnimationEndPose pose) const
{
    Scene *s = scene("setAnimationEndPose");
    if (s == nullptr || !s->allowedHere("Group::setAnimationEndPose"))
        return *this;
    if (Scene::GroupState *state = s->groupState(*this, "setAnimationEndPose"))
    {
        state->endPose = pose;
        const std::vector<Entity> members = state->members;
        for (const Entity &member : members)
            s->applyGroup(*state, member, bitOf(GroupSetting::AnimationEndPose));
    }
    return *this;
}

Group Group::setContributeGI(bool contributes) const
{
    Scene *s = scene("setContributeGI");
    if (s == nullptr || !s->allowedHere("Group::setContributeGI"))
        return *this;
    if (Scene::GroupState *state = s->groupState(*this, "setContributeGI"))
    {
        state->contributeGI = contributes;
        const std::vector<Entity> members = state->members;
        for (const Entity &member : members)
            s->applyGroup(*state, member, bitOf(GroupSetting::ContributeGI));
    }
    return *this;
}

bool Group::active() const
{
    Scene *s = scene("active");
    if (s == nullptr || !s->allowedHere("Group::active"))
        return false;
    const Scene::GroupState *state = s->groupState(*this, "active");
    return state != nullptr && state->active.value_or(true);
}

Group Group::unset(GroupSetting setting) const
{
    Scene *s = scene("unset");
    if (s == nullptr || !s->allowedHere("Group::unset"))
        return *this;
    if (Scene::GroupState *state = s->groupState(*this, "unset"))
        switch (setting)
        {
            case GroupSetting::Cast:
                state->cast.reset();
                break;
            case GroupSetting::Static:
                state->fixed.reset();
                break;
            case GroupSetting::Dedicated:
                state->dedicated.reset();
                break;
            case GroupSetting::ShadowDistance:
                state->maxDistance.reset();
                break;
            case GroupSetting::ShadowLod:
                state->shadowLod.reset();
                break;
            case GroupSetting::Lod:
                state->lod.reset();
                break;
            case GroupSetting::Visible:
                state->visible.reset();
                break;
            case GroupSetting::Receive:
                state->receive.reset();
                break;
            case GroupSetting::Active:
                state->active.reset();
                break;
            case GroupSetting::AnimationEndPose:
                state->endPose.reset();
                break;
            case GroupSetting::ContributeGI:
                state->contributeGI.reset();
                break;
        }
    return *this;
}

Group Group::move(Position delta) const
{
    Scene *s = scene("move");
    if (s == nullptr || !s->allowedHere("Group::move"))
        return *this;
    Scene::GroupState *state = s->groupState(*this, "move");
    if (state == nullptr)
        return *this;
    state->origin += delta;
    const std::vector<Entity> members = state->members;
    for (const Entity &member : members)
    {
        const scn::Entity parent = s->app().world().parent(member);
        if (parent != scn::kNullEntity && s->owned_->groupOf.contains(keyOf(parent)) && s->owned_->groupOf.at(keyOf(parent)) == id_)
            continue; // follows its parent
        s->setPosition(member, s->positionOf(member) + delta);
    }
    return *this;
}

Group Group::setPosition(Position where) const
{
    Scene *s = scene("setPosition");
    if (s == nullptr || !s->allowedHere("Group::setPosition"))
        return *this;
    if (const Scene::GroupState *state = s->groupState(*this, "setPosition"))
        move(where - state->origin);
    return *this;
}

Position Group::position() const
{
    if (Scene *s = scene("position"))
        if (const Scene::GroupState *state = s->groupState(*this, "position"))
            return state->origin;
    return Position{0.0};
}

Entity Group::object(const std::string &name, const ModelDesc &desc) const
{
    Scene *s = scene("object");
    return s != nullptr && s->groupState(*this, "object") != nullptr ? s->joinNew(*this, s->object(name, desc)) : Entity{};
}

void Group::destroy() const
{
    Scene *s = scene("destroy");
    if (s == nullptr || !s->allowedHere("Group::destroy") || s->groupState(*this, "destroy") == nullptr)
        return;
    const std::vector<Entity> members = s->owned_->groups[id_].members;
    for (const Entity &member : members)
        if (s->app().world().alive(member)) // the child of an earlier member is gone with it
            s->destroy(member);
    dissolve();
}

void Group::dissolve() const
{
    Scene *s = scene("dissolve");
    if (s == nullptr || !s->allowedHere("Group::dissolve") || s->groupState(*this, "dissolve") == nullptr)
        return;
    Scene::GroupState &state = s->owned_->groups[id_];
    for (const Entity &member : state.members)
        s->owned_->groupOf.erase(keyOf(member));
    const std::uint32_t next = state.generation + 1;
    state = Scene::GroupState{};
    state.generation = next; // the handles of this group see another one
}

// ── What `desyncStart` asked (API-32) ─────────────────────────────────────────

Entity Scene::placeholder(Position position, Vec3 scale)
{
    scn::World &world = app().world();
    const scn::Entity made = world.create();
    scn::Transform transform;
    transform.position = position;
    transform.scale = Position(scale);
    if (auto placed = world.setTransform(made, transform); !placed)
    {
        (void)world.destroy(made);
        return game_->track(*this, scn::kNullEntity); // the game stops, as when any object cannot be made
    }
    return game_->track(*this, made);
}

Entity Scene::waitFor(Waiting waiting, Position position, Vec3 scale)
{
    const Entity made = placeholder(position, scale);
    if (made.isNull())
        return made;
    waiting.entity = made;
    owned_->waiting.push_back(std::move(waiting));
    return made;
}

bool Scene::later(Entity entity, std::function<void(Scene &)> call)
{
    if (owned_->waiting.empty() || entity.isNull())
        return false;
    for (Waiting &waiting : owned_->waiting)
        if (!waiting.entity.isNull() && keyOf(waiting.entity) == keyOf(entity))
        {
            waiting.calls.push_back(std::move(call));
            return true;
        }
    return false;
}

void Scene::arrive(Waiting &waiting)
{
    scn::World &world = app().world();
    if (waiting.kind != Preload::Kind::Group && waiting.kind != Preload::Kind::Sound && !world.alive(waiting.entity))
        return; // destroyed with what it hung on
    ++game_->loads_.arrivedLate;
    switch (waiting.kind)
    {
        case Preload::Kind::Model:
        {
            game_->graft_ = waiting.entity; // its place stays : the one given here is not used
            const std::filesystem::path file = assetPath(app(), waiting.name);
            (void)placeLoaded(waiting.lightmapUvs ? game_->modelWithLightmapUvs(*this, file) : game_->modelFromFile(*this, file),
                              ModelDesc{}, waiting.name, "model " + waiting.name);
            break;
        }
        case Preload::Kind::Object:
        {
            std::shared_ptr<const as::LoadedObject> opened = game_->preparedObject(*this, waiting.name);
            if (!opened) // its preparation failed : read now, as without preparation
            {
                ++game_->loads_.fromFiles;
                auto read = as::openObject(game_->assetDirectory(), waiting.name, toAssets(game_->assetFiles()));
                if (!read)
                {
                    game_->fail("object \"" + waiting.name + "\": " + read.error().message);
                    return;
                }
                opened = std::make_shared<const as::LoadedObject>(std::move(*read));
            }
            const FileObject file{waiting.name, opened.get(), as::shadowParamsOf(*opened),
                                  as::Transform{Vec3(positionOf(waiting.entity)), Vec3{0.0f}, scaleOf(waiting.entity)}};
            game_->graft_ = waiting.entity;
            (void)spawnFile(file, nullptr, 0);
            break;
        }
        case Preload::Kind::Texture:
            game_->graft_ = waiting.entity;
            (void)game_->spawnShape(*this, waiting.shapeKind, waiting.shape);
            break;
        case Preload::Kind::Group:
        {
            GroupState *state = waiting.group < owned_->groups.size() && owned_->groups[waiting.group].alive &&
                                        owned_->groups[waiting.group].generation == waiting.generation
                                    ? &owned_->groups[waiting.group]
                                    : nullptr;
            if (state == nullptr)
                return;                                            // destroyed or dissolved meanwhile
            const Position moved = state->origin - waiting.origin; // `Group::move` / `setPosition` meanwhile
            std::shared_ptr<const as::OpenedGroup> opened = game_->preparedGroup(*this, waiting.name);
            if (!opened)
            {
                ++game_->loads_.fromFiles;
                auto read = as::openGroup(game_->assetDirectory(), waiting.name, toAssets(game_->assetFiles()));
                if (!read)
                {
                    game_->fail("group \"" + waiting.name + "\": " + read.error().message);
                    return;
                }
                opened = std::make_shared<const as::OpenedGroup>(std::move(*read));
            }
            const Group made = groupHandle(waiting.group);
            if (fillGroup(*opened, waiting.group, waiting.where, true) && moved != Position{0.0})
                (void)made.move(moved);
            return;
        }
        case Preload::Kind::Sound:
        {
            if (waiting.on && !world.alive(*waiting.on))
                return; // the object it was asked on is gone
            SoundOptions options = waiting.sound;
            options.category = waiting.category;
            (void)game_->startSound(*this, waiting.name, options, waiting.at ? &*waiting.at : nullptr, waiting.on ? &*waiting.on : nullptr,
                                    waiting.music);
            return;
        }
    }
    game_->graft_ = {};
    game_->grafted_ = {};
    if (world.get(waiting.entity, app().components().mesh) == nullptr &&
        world.get(waiting.entity, app().components().animatedModel) == nullptr)
        return; // not made : its failure is reported
    // What the group it joined meanwhile sets, then what was asked of it, in order.
    if (const auto in = owned_->groupOf.find(keyOf(waiting.entity)); in != owned_->groupOf.end() && in->second < owned_->groups.size())
        applyGroup(owned_->groups[in->second], waiting.entity, kEverySetting);
    for (const std::function<void(Scene &)> &call : waiting.calls)
        call(*this);
}

void Game::deliverPending()
{
    if (!scene_ || !scene_->started_ || scene_->owned_->waiting.empty())
        return;
    Scene &scene = *scene_;
    std::vector<Scene::Waiting> &waiting = scene.owned_->waiting;
    for (std::size_t i = 0; i < waiting.size();)
    {
        if (!desyncMade(waiting[i].job) || desyncClock_ < waiting[i].due)
        {
            ++i;
            continue;
        }
        Scene::Waiting arrived = std::move(waiting[i]);
        waiting.erase(waiting.begin() + static_cast<std::ptrdiff_t>(i));
        arriving_ = true;
        scene.arrive(arrived);
        arriving_ = false;
        graft_ = grafted_ = {};
        if (app_ == nullptr || scene_.get() != &scene)
            return;
    }
}

bool Game::collectSound(Scene &owner, const std::string &file, const std::string &path, const SoundOptions &options, const Position *where,
                        const Entity *object, bool music)
{
    const auto job = collect(owner, Preload::Kind::Sound, file, path, path);
    if (!job)
        return false;
    Scene::Waiting waiting{.kind = Preload::Kind::Sound, .name = file, .key = path, .job = *job, .due = desyncDue()};
    waiting.sound = options;
    waiting.category = std::string(options.category); // the options only point to it
    waiting.music = music;
    if (where != nullptr)
        waiting.at = *where;
    if (object != nullptr)
        waiting.on = *object;
    owner.owned_->waiting.push_back(std::move(waiting));
    return true;
}

bool Game::desyncSkips(const Scene &owner, const std::string &path, const std::string &file)
{
    if (arriving_ || !scene_ || scene_->owned_->waiting.empty())
        return false;
    const std::vector<Scene::Waiting> &waiting = scene_->owned_->waiting;
    if (std::ranges::none_of(waiting, [&](const Scene::Waiting &w) { return w.kind == Preload::Kind::Sound && w.key == path; }))
        return false;
    ++loads_.soundsSkipped;
    if (debugToolsEnabled() && app_ != nullptr && desyncSaid_.insert("skipped:" + path).second)
        LOG_WARNING("desyncStart '", sceneName_, "': the sound ", file, " asked at picture ", app_->frameIndex(), " by ",
                    owner.monitor_ ? "a monitor" : "the scene", " has not arrived yet : not played (ready(\"", file,
                    "\"), need, loadNow ; said once)");
    return true;
}

Scene::Waiting *Scene::waitingFor(Entity object) const
{
    if (object.isNull())
        return nullptr;
    for (Waiting &waiting : owned_->waiting)
        if (!waiting.entity.isNull() && keyOf(waiting.entity) == keyOf(object))
            return &waiting;
    return nullptr;
}

Scene::Waiting *Scene::waitingFor(const Group &group) const
{
    for (Waiting &waiting : owned_->waiting)
        if (waiting.kind == Preload::Kind::Group && waiting.group == group.id_ && waiting.generation == group.generation_)
            return &waiting;
    return nullptr;
}

Scene::Waiting *Scene::waitingFor(const std::string &sound) const
{
    if (owned_->waiting.empty())
        return nullptr;
    // A declared name (the scene's, else the common one), else a file.
    const Sounds::Entry *declared = game_->findSound(const_cast<Scene &>(*this), sound);
    const std::string path = game_->soundPath(declared != nullptr ? declared->file : sound).string();
    for (Waiting &waiting : owned_->waiting)
        if (waiting.kind == Preload::Kind::Sound && waiting.key == path)
            return &waiting;
    return nullptr;
}

bool Scene::ready(Entity object) const { return !allowedHere("ready") || waitingFor(object) == nullptr; }
bool Scene::ready(const Group &group) const { return !allowedHere("ready") || waitingFor(group) == nullptr; }
bool Scene::ready(const std::string &sound) const { return !allowedHere("ready") || waitingFor(sound) == nullptr; }
bool Scene::desyncReady() const { return !allowedHere("desyncReady") || owned_->waiting.empty(); }

bool Scene::hurry(Waiting *waiting)
{
    if (waiting == nullptr)
        return true;
    game_->hurryJob(waiting->job);
    return false;
}

bool Scene::need(Entity object) { return !allowedHere("need") || hurry(waitingFor(object)); }
bool Scene::need(const Group &group) { return !allowedHere("need") || hurry(waitingFor(group)); }
bool Scene::need(const std::string &sound) { return !allowedHere("need") || hurry(waitingFor(sound)); }

void Scene::force(Waiting *waiting, const char *call)
{
    if (waiting == nullptr || !allowedHere(call))
        return;
    const auto began = std::chrono::steady_clock::now();
    game_->forceJob(waiting->job);
    if (game_->app_ == nullptr)
        return;
    // It arrives now, whatever the delay ; the others of the same file keep theirs.
    const auto index = static_cast<std::ptrdiff_t>(waiting - owned_->waiting.data());
    Waiting arrived = std::move(*waiting);
    owned_->waiting.erase(owned_->waiting.begin() + index);
    game_->arriving_ = true;
    arrive(arrived);
    game_->arriving_ = false;
    game_->graft_ = game_->grafted_ = {};
    ++game_->loads_.loadedNow;
    if (game_->debugToolsEnabled() && game_->app_ != nullptr)
        LOG_INFO(arrived.name, " loaded by force at picture ", game_->app_->frameIndex(), ", ",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count(), " ms (", call, ")");
}

void Scene::loadNow(Entity object) { force(waitingFor(object), "loadNow"); }
void Scene::loadNow(const Group &group) { force(waitingFor(group), "loadNow"); }
void Scene::loadNow(const std::string &sound) { force(waitingFor(sound), "loadNow"); }

void Scene::early(const Waiting &waiting, const char *call) const
{
    if (!game_->debugToolsEnabled() || game_->app_ == nullptr)
        return;
    const std::string kind = waiting.kind == Preload::Kind::Model    ? "model"
                             : waiting.kind == Preload::Kind::Object ? "object"
                             : waiting.kind == Preload::Kind::Group  ? "group"
                             : waiting.kind == Preload::Kind::Sound  ? "sound"
                                                                     : "texture";
    if (!game_->desyncSaid_.insert(kind + ":" + waiting.key + ":" + call).second)
        return;
    const std::uint64_t picture = game_->app_->frameIndex();
    LOG_WARNING("desyncStart '", game_->sceneName_, "': ", call, " at picture ", picture, " reads the ", kind, " \"", waiting.name,
                "\" before it arrived : what its file gives is not there yet (ready, need, loadNow)",
                picture <= game_->desyncFrame_ + 1 ? " ; used from the first picture : create it in start()" : "");
}

void Scene::earlyFind(std::string_view name) const
{
    for (const Waiting &waiting : owned_->waiting)
        if (waiting.kind == Preload::Kind::Group)
            early(waiting, ("find(\"" + std::string(name) + "\")").c_str());
}

} // namespace oro
