// Sound of the simple API : who plays what, from where, behind which obstacles ; the mixing itself is `orosmo::audio`.
#include <orosmo/app/simple.hpp>

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/app/render_components.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/audio/clip.hpp>
#include <orosmo/audio/device.hpp>
#include <orosmo/audio/occlusion.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/scene/world.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <limits>
#include <utility>
#include <vector>

namespace oro
{

namespace au = orosmo::audio;
namespace app = orosmo::app;
namespace scn = orosmo::scene;

namespace detail
{

struct SoundState
{
    Game *game = nullptr;
    std::shared_ptr<au::Mixer> mixer = std::make_shared<au::Mixer>();
    std::unique_ptr<au::Device> device;
    bool deviceTried = false;
    bool manual = false; // the program renders the samples itself
    std::unique_ptr<au::OcclusionWorker> worker;
    std::map<std::string, std::shared_ptr<const au::Clip>, std::less<>> clips; // by path

    struct Playing
    {
        std::string file;
        std::string category;
        Mix mix = Mix::Effects;
        std::uint64_t owner = 0; // the object it was played on (0 : none), still named once destroyed
        Entity object{};
        bool follows = false;
        bool placed = false;
        orosmo::core::DVec3 position{0.0};
        std::optional<AfterDestroy> afterDestroy;
        // API-31 : run when it is seen over (`Game::endSounds`) ; `stopped` : ended by the game, not by itself.
        std::function<void(SoundEnd)> onEnd;
        bool stopped = false;
        // API-34 : `held` while its object is inactive (paused for that) ; `paused` : asked by the game (`pause`, `pauseSounds...`).
        // The mixer pauses it when either is true : each one is given back alone.
        bool held = false;
        bool paused = false;
    };
    std::map<au::Mixer::Id, Playing> sounds;
    std::uint64_t drops = 0; // API-31 : callbacks dropped (change of scene, reload, detach) : those being run stop there

    AfterDestroy afterDestroy; // of the game
    struct Object              // what was asked about an object
    {
        Entity entity{};
        std::optional<AfterDestroy> afterDestroy;
        bool volume = false;
        std::optional<Acoustic> acoustic;
        AcousticShape shape = AcousticShape::Box;
        std::shared_ptr<const au::AcousticMesh> mesh;
        std::optional<std::pair<Vec3, Vec3>> bounds; // centre and half extents, in its space
        bool inactive = false;                       // API-34 : `setActive(false)` : no obstacle, its sounds held
    };
    std::map<std::uint64_t, Object> objects; // by owner
    std::optional<au::Listener> listener;    // else the camera
    bool obstaclesSent = false;
    std::set<std::string, std::less<>> unknownCategories; // already logged

    // The clip of a file (relative : from the program, then its resources), read once ; null and `error` set if it cannot be.
    std::shared_ptr<const au::Clip> clipOf(const std::string &file, std::string &error)
    {
        const std::filesystem::path path = game->soundPath(file);
        auto &clip = clips[path.string()];
        if (!clip)
        {
            ++game->loads_.fromFiles; // API-27 : not prepared in advance
            auto loaded = au::loadClip(path);
            if (!loaded)
            {
                clips.erase(path.string());
                error = loaded.error().message;
                return nullptr;
            }
            clip = std::move(*loaded);
        }
        return clip;
    }

    static std::uint64_t ownerOf(Entity entity)
    {
        return (std::uint64_t{1} << 63) | (static_cast<std::uint64_t>(entity.generation) << 32) | entity.index;
    }
    Object &object(Entity entity)
    {
        Object &found = objects[ownerOf(entity)];
        found.entity = entity;
        return found;
    }

    // Where an object is, in the world. One just made has not been through the transforms of a picture : its own are taken.
    static bool placeOf(const scn::World &world, Entity entity, orosmo::core::DVec3 &position, orosmo::core::DMat3 &linear)
    {
        const scn::Transform *t = world.alive(entity) ? world.transform(entity) : nullptr;
        if (t == nullptr)
            return false;
        if (world.parent(entity) == scn::kNullEntity)
        {
            position = t->position;
            linear = glm::mat3_cast(t->rotation);
            for (int axis = 0; axis < 3; ++axis)
                linear[axis] *= t->scale[axis];
        }
        else
        {
            position = t->worldPosition;
            linear = t->worldLinear;
        }
        return true;
    }

    au::Listener heardFrom() const
    {
        if (listener)
            return *listener;
        const orosmo::renderer::Camera &camera = game->app_->camera();
        return {orosmo::core::DVec3(camera.position()), camera.forward(), camera.up()};
    }

    std::vector<au::Occluder> occluders() const
    {
        std::vector<au::Occluder> out;
        const scn::World &world = std::as_const(game->app_->world());
        for (const auto &[owner, object] : objects)
        {
            au::Occluder occluder;
            if (!object.acoustic || object.inactive || !placeOf(world, object.entity, occluder.position, occluder.linear))
                continue;
            occluder.owner = owner;
            occluder.transmission = object.acoustic->transmission;
            occluder.muffle = object.acoustic->muffle;
            if (object.bounds)
            {
                occluder.centre = object.bounds->first;
                occluder.halfExtents = object.bounds->second;
            }
            if (object.mesh)
            {
                occluder.shape = au::OccluderShape::Mesh;
                occluder.mesh = object.mesh;
            }
            else if (!object.bounds)
                continue;
            else
                occluder.shape = object.shape == AcousticShape::Sphere ? au::OccluderShape::Sphere : au::OccluderShape::Box;
            out.push_back(std::move(occluder));
        }
        return out;
    }

    // Sounds of a category, a mix (`Master` : all) and an object, each when given.
    std::vector<au::Mixer::Id> matching(const std::string_view *category, const Mix *mix, const Entity *object) const
    {
        std::vector<au::Mixer::Id> out;
        for (const auto &[id, sound] : sounds)
        {
            if (!mixer->alive(id))
                continue;
            if (category != nullptr && sound.category != *category)
                continue;
            if (mix != nullptr && *mix != Mix::Master)
            {
                const auto parent = sound.category.empty() ? std::nullopt : mixer->categoryParent(sound.category);
                if (parent.value_or(sound.mix) != *mix)
                    continue;
            }
            if (object != nullptr && sound.owner != ownerOf(*object))
                continue;
            out.push_back(id);
        }
        return out;
    }
};

} // namespace detail

namespace
{
using State = detail::SoundState;

// The triangles of a model, where its nodes put them.
au::AcousticMesh trianglesOf(const orosmo::assets::Model &model)
{
    au::AcousticMesh out;
    const auto matrices = model.worldMatrices();
    for (std::size_t n = 0; n < model.nodes.size(); ++n)
    {
        const int index = model.nodes[n].mesh;
        if (index < 0 || static_cast<std::size_t>(index) >= model.meshes.size())
            continue;
        for (const auto &primitive : model.meshes[static_cast<std::size_t>(index)].primitives)
        {
            const auto base = static_cast<std::uint32_t>(out.vertices.size());
            for (const auto &p : primitive.positions)
                out.vertices.emplace_back(matrices[n] * glm::vec4(p, 1.0f));
            for (const std::uint32_t i : primitive.indices)
                out.indices.push_back(base + i);
        }
    }
    return out;
}

std::optional<std::pair<Vec3, Vec3>> boundsOf(const au::AcousticMesh &mesh)
{
    if (mesh.vertices.empty())
        return std::nullopt;
    Vec3 low(std::numeric_limits<float>::max());
    Vec3 high(std::numeric_limits<float>::lowest());
    for (const Vec3 &v : mesh.vertices)
    {
        low = glm::min(low, v);
        high = glm::max(high, v);
    }
    return std::pair{(low + high) * 0.5f, (high - low) * 0.5f};
}

bool finite(const orosmo::core::DVec3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
float share(float value) { return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f; }
} // namespace

// ── Sound ────────────────────────────────────────────────────────────────────

std::shared_ptr<detail::SoundState> Sound::use(const char *call) const
{
    std::shared_ptr<State> state = state_.lock();
    if (!state || state->game == nullptr || id_ == 0 || !state->game->allowedOnThread(call))
        return nullptr;
    return state;
}

bool Sound::playing() const
{
    const auto state = use("Sound::playing");
    return state && state->mixer->alive(id_);
}
void Sound::setVolume(float volume)
{
    if (const auto state = use("Sound::setVolume"))
        state->mixer->setVolume(id_, volume);
}
float Sound::volume() const
{
    const auto state = use("Sound::volume");
    return state ? state->mixer->volume(id_) : 0.0f;
}
void Sound::pause()
{
    if (const auto state = use("Sound::pause"))
    {
        if (const auto found = state->sounds.find(id_); found != state->sounds.end())
            found->second.paused = true;
        state->mixer->setPaused(id_, true);
    }
}
void Sound::resume()
{
    if (const auto state = use("Sound::resume"))
    {
        if (const auto found = state->sounds.find(id_); found != state->sounds.end())
        {
            found->second.paused = false;
            if (found->second.held) // API-34 : its object is inactive : it goes on when the object is active again
                return;
        }
        state->mixer->setPaused(id_, false);
    }
}
bool Sound::paused() const
{
    const auto state = use("Sound::paused");
    return state && state->mixer->paused(id_);
}
void Sound::stop()
{
    if (const auto state = use("Sound::stop"))
    {
        if (const auto found = state->sounds.find(id_); found != state->sounds.end() && state->mixer->alive(id_))
            found->second.stopped = true;
        state->mixer->stop(id_);
    }
}
void Sound::fadeOut(float seconds)
{
    if (const auto state = use("Sound::fadeOut"))
    {
        if (const auto found = state->sounds.find(id_); found != state->sounds.end() && state->mixer->alive(id_))
            found->second.stopped = true;
        state->mixer->fadeOut(id_, seconds);
    }
}
Sound &Sound::onEnd(std::function<void()> code)
{
    if (!code)
        return onEnd(std::function<void(SoundEnd)>{});
    return onEnd(
        [code = std::move(code)](SoundEnd why)
        {
            if (why == SoundEnd::Finished)
                code();
        });
}
Sound &Sound::onEnd(std::function<void(SoundEnd why)> code)
{
    if (const auto state = use("Sound::onEnd"))
        if (const auto found = state->sounds.find(id_); found != state->sounds.end())
            found->second.onEnd = std::move(code);
    return *this;
}
std::string Sound::file() const
{
    const auto state = use("Sound::file");
    if (!state)
        return {};
    const auto found = state->sounds.find(id_);
    return found != state->sounds.end() ? found->second.file : std::string{};
}
std::string Sound::category() const
{
    const auto state = use("Sound::category");
    if (!state)
        return {};
    const auto found = state->sounds.find(id_);
    return found != state->sounds.end() ? found->second.category : std::string{};
}
orosmo::scene::Entity Sound::object() const
{
    const auto state = use("Sound::object");
    if (!state)
        return Entity{};
    const auto found = state->sounds.find(id_);
    return found != state->sounds.end() && found->second.follows ? found->second.object : Entity{};
}

// ── Game ─────────────────────────────────────────────────────────────────────

std::filesystem::path Game::soundPath(const std::string &file) const
{
    std::error_code ignored;
    const std::filesystem::path given(file);
    return given.is_absolute() || std::filesystem::exists(given, ignored) || app_ == nullptr ? given : app_->resourcePath(given);
}

bool Game::hasClip(const std::filesystem::path &path) const { return sounds_->clips.contains(path.string()); }

void Game::provideClip(const std::filesystem::path &path, std::shared_ptr<const au::Clip> clip)
{
    if (clip)
        sounds_->clips[path.string()] = std::move(clip);
}

void Game::initAudio()
{
    // The `Sound`s hold the state weakly ; the destructor of the game releases it.
    sounds_ = std::make_shared<State>();
    sounds_->game = this;
}

void Game::releaseAudio()
{
    sounds_->game = nullptr;
    sounds_->worker.reset();
    sounds_->device.reset();
    sounds_.reset();
}

Sound Game::startSound(Scene &owner, const std::string &file, const SoundOptions &options, const Position *where, const Entity *object,
                       bool music)
{
    State &state = *sounds_;
    if (app_ == nullptr)
        return {};
    learnUse(owner, Preload::Kind::Sound, file); // API-33 (a declared sound is not noted : it is always read before `start`)
    // API-32 : asked in `desyncStart`, its file not read yet : read in the background, played when it arrives. Asked elsewhere
    // while `desyncStart` still reads it : not played (late, it would be out of time).
    if (const std::string path = soundPath(file).string(); collecting_ == &owner && !hasClip(path))
    {
        if (collectSound(owner, file, path, options, where, object, music))
            return {};
    }
    else if (desyncSkips(owner, path, file))
        return {};
    State::Playing playing;
    playing.file = file;
    playing.mix = options.mix.value_or(music ? Mix::Music : Mix::Effects);
    playing.afterDestroy = options.afterDestroy;
    if (!options.category.empty())
    {
        if (state.mixer->categoryParent(options.category))
            playing.category = options.category;
        else if (state.unknownCategories.emplace(options.category).second)
            LOG_WARNING("sound: no category named '" + std::string(options.category) + "' (createSoundCategory)");
    }
    if (object != nullptr)
    {
        orosmo::core::DMat3 linear{1.0};
        if (!State::placeOf(std::as_const(app_->world()), *object, playing.position, linear))
        {
            LOG_WARNING("playSoundOn: this object does not exist (destroyed ?)");
            return {};
        }
        playing.object = *object;
        playing.owner = State::ownerOf(*object);
        playing.follows = playing.placed = true;
    }
    else if (where != nullptr)
    {
        if (!finite(*where))
        {
            LOG_WARNING("playSoundAt: the position must be finite numbers");
            return {};
        }
        playing.position = *where;
        playing.placed = true;
    }

    std::string error;
    const std::shared_ptr<const au::Clip> clip = state.clipOf(file, error);
    if (!clip)
    {
        owner.game_->fail(error);
        return {};
    }

    if (!state.manual && !state.deviceTried && app_->window() != nullptr) // without a window (tests, captures) : silence
    {
        state.deviceTried = true;
        if (auto opened = au::Device::open(state.mixer))
            state.device = std::move(*opened);
        else
            LOG_WARNING(opened.error().message + " : the game goes on in silence");
    }

    au::PlayDesc desc;
    desc.mix = playing.mix;
    desc.category = playing.category;
    desc.owner = playing.owner;
    desc.volume = options.volume;
    desc.loop = options.loop.value_or(music);
    desc.fadeIn = options.fadeIn;
    desc.distance = std::isfinite(options.distance) ? options.distance : 2.0f;
    desc.range = std::isfinite(options.range) ? options.range : 0.0f;
    state.mixer->setListener(state.heardFrom());
    if (playing.placed)
    {
        desc.position = playing.position;
        // At once : not even the first instants go through a wall.
        desc.occlusion = au::occlusionBetween(playing.position, state.heardFrom().position, state.occluders(), playing.owner);
    }
    const au::Mixer::Id id = state.mixer->play(clip, desc);
    if (id == 0)
        return {};
    // API-34 : played on an inactive object : it waits, paused, for the object to be active again.
    if (const auto found = state.objects.find(playing.owner); playing.owner != 0 && found != state.objects.end() && found->second.inactive)
    {
        state.mixer->setPaused(id, true);
        playing.held = true;
    }
    state.sounds.emplace(id, std::move(playing));
    return Sound(sounds_, id);
}

void Game::noteShape(Entity shape, Vec3 halfExtents)
{
    if (shape != scn::kNullEntity)
        sounds_->object(shape).bounds = std::pair{Vec3{0.0f}, glm::abs(halfExtents)};
}

void Game::holdSoundsOf(Entity object, bool hold)
{
    State &state = *sounds_;
    const std::uint64_t owner = State::ownerOf(object);
    if (hold)
        state.object(object).inactive = true;
    else if (const auto found = state.objects.find(owner); found != state.objects.end())
        found->second.inactive = false;
    for (auto &[id, sound] : state.sounds)
    {
        if (sound.owner != owner || !sound.follows || sound.held == hold || !state.mixer->alive(id))
            continue;
        sound.held = hold;
        if (hold || !sound.paused)
            state.mixer->setPaused(id, hold);
    }
}

void Game::updateAudio(float dt)
{
    if (!endSounds()) // API-31 : those over since the last picture (stopped by the game, or played out on the sound card)
        return;
    State &state = *sounds_;
    const scn::World &world = std::as_const(app_->world());
    const au::Listener listener = state.heardFrom();
    state.mixer->setListener(listener);
    for (auto &[id, sound] : state.sounds)
    {
        if (!sound.follows)
            continue;
        orosmo::core::DMat3 linear{1.0};
        if (State::placeOf(world, sound.object, sound.position, linear))
        {
            state.mixer->setPosition(id, sound.position);
            continue;
        }
        sound.follows = false; // destroyed : it stays where it was, as long as asked
        if (sound.held)        // API-34 : its object was inactive : silent, it would never go on
        {
            state.mixer->stop(id);
            sound.stopped = true;
            continue;
        }
        AfterDestroy after = state.afterDestroy;
        if (const auto found = state.objects.find(sound.owner); found != state.objects.end() && found->second.afterDestroy)
            after = *found->second.afterDestroy;
        after = sound.afterDestroy.value_or(after);
        if (!after.keep)
            state.mixer->stop(id);
        else if (after.maxSeconds > 0.0f)
            state.mixer->stopAfter(id, after.maxSeconds);
        if (!after.keep || after.maxSeconds > 0.0f) // API-31 : cut by the game (even if the limit is longer than what is left)
            sound.stopped = true;
    }
    // What was asked about destroyed objects goes ; their volume stays while one of their sounds does.
    std::erase_if(state.objects,
                  [&](const auto &entry)
                  {
                      if (world.alive(entry.second.entity))
                          return false;
                      const bool heard = std::any_of(state.sounds.begin(), state.sounds.end(), [&](const auto &s)
                                                     { return s.second.owner == entry.first && state.mixer->alive(s.first); });
                      if (heard && entry.second.volume)
                          return false;
                      state.mixer->forgetOwner(entry.first);
                      return true;
                  });

    au::OcclusionScene scene;
    scene.occluders = state.occluders();
    // Once more after the last obstacle has gone, to clear what it did.
    if (!scene.occluders.empty() || state.obstaclesSent)
    {
        state.obstaclesSent = !scene.occluders.empty();
        scene.listener = listener.position;
        for (const auto &[id, sound] : state.sounds)
            if (sound.placed)
                scene.sources.push_back({id, sound.position, sound.owner});
        if (!state.worker)
            state.worker = std::make_unique<au::OcclusionWorker>(state.mixer);
        state.worker->submit(std::move(scene));
    }

    if (!state.manual && (!state.device || !state.device->running()))
    {
        state.mixer->advance(static_cast<double>(dt));
        (void)endSounds(); // API-31 : those played out just now, in this picture
    }
}

bool Game::endSounds()
{
    State &state = *sounds_;
    std::vector<std::pair<std::function<void(SoundEnd)>, SoundEnd>> ended;
    for (auto it = state.sounds.begin(); it != state.sounds.end();)
    {
        if (state.mixer->alive(it->first))
        {
            ++it;
            continue;
        }
        if (it->second.onEnd)
            ended.emplace_back(std::move(it->second.onEnd), it->second.stopped ? SoundEnd::Stopped : SoundEnd::Finished);
        it = state.sounds.erase(it);
    }
    // In the order they were played. Held here : the code may play, stop, or change everything.
    const std::uint64_t drops = state.drops;
    const std::shared_ptr<Link> link = link_.lock();
    for (auto &[code, why] : ended)
    {
        if (!link || link->game == nullptr || app_ == nullptr)
            return false; // detached by the previous one
        if (state.drops != drops)
            break; // dropped meanwhile : what is left belongs to code that is gone
        code(why);
    }
    return link && link->game != nullptr && app_ != nullptr;
}

void Game::dropSoundCallbacks()
{
    ++sounds_->drops;
    for (auto &[id, sound] : sounds_->sounds)
        sound.onEnd = nullptr;
}

void Game::stopAllSounds()
{
    State &state = *sounds_;
    ++state.drops; // API-31 : their `onEnd` is never run (the scene that set it is gone)
    state.mixer->stopAll();
    state.sounds.clear();
    state.listener.reset();
}

void Game::closeAudio()
{
    State &state = *sounds_;
    ++state.drops; // API-31
    state.worker.reset();
    state.device.reset(); // before the voices go
    state.deviceTried = false;
    state.mixer->clear();
    state.sounds.clear();
    state.objects.clear();
    state.clips.clear();
    state.listener.reset();
    state.obstaclesSent = false;
    state.unknownCategories.clear();
}

void Game::createSoundCategory(std::string_view name, Mix parent)
{
    if (!allowedOnThread("createSoundCategory"))
        return;
    if (name.empty())
        LOG_WARNING("createSoundCategory: the name is empty");
    else
        sounds_->mixer->createCategory(name, parent);
}

void Game::setVolume(Mix mix, float volume)
{
    if (allowedOnThread("setVolume"))
        sounds_->mixer->setVolume(mix, volume);
}

void Game::setVolume(std::string_view category, float volume)
{
    if (allowedOnThread("setVolume") && !sounds_->mixer->setCategoryVolume(category, volume))
        LOG_WARNING("setVolume: no category named '" + std::string(category) + "' (createSoundCategory)");
}

float Game::volumeOf(Mix mix) const { return sounds_->mixer->volume(mix); }
float Game::volumeOf(std::string_view category) const { return sounds_->mixer->categoryVolume(category); }

void Game::setSoundsAfterDestroy(AfterDestroy after)
{
    if (allowedOnThread("setSoundsAfterDestroy"))
        sounds_->afterDestroy = after;
}

orosmo::audio::Mixer &Game::mixer() noexcept { return *sounds_->mixer; }

Game &Game::setManualSoundRendering(bool manual) noexcept
{
    State &state = *sounds_;
    state.manual = manual;
    if (manual) // only one producer
        state.device.reset();
    state.deviceTried = false;
    return *this;
}
std::uint64_t Game::occlusionsComputed() const noexcept { return sounds_->worker ? sounds_->worker->computed() : 0u; }

// ── Declared sounds ──────────────────────────────────────────────────────────

Sounds &Sounds::add(const std::string &name, const std::string &file, const SoundDesc &desc)
{
    if (name.empty() || file.empty())
    {
        LOG_WARNING("Sounds::add: a name and a file are needed (sound '" + name + "', file '" + file + "')");
        return *this;
    }
    // Field by field, not `entry = {}` : GCC 16 (MinGW, -O3) sees the temporary's strings as maybe uninitialized (-Werror).
    Entry &entry = sounds_[name];
    entry.recent.clear();
    entry.voices.clear();
    entry.stats = {};
    entry.file = file;
    entry.desc = desc;
    // Nonsense becomes no rule rather than a sound that is never heard.
    entry.desc.cooldown = std::isfinite(desc.cooldown) && desc.cooldown > 0.0f ? desc.cooldown : 0.0f;
    entry.desc.radius = std::isfinite(desc.radius) && desc.radius > 0.0f ? desc.radius : 0.0f;
    entry.desc.maxVoices = std::max(desc.maxVoices, 0);
    entry.desc.maxPerCooldown = std::max(desc.maxPerCooldown, 1);
    return *this;
}

bool Game::preloadSounds(Sounds &sounds, const std::string &owner)
{
    if (app_ == nullptr)
        return false;
    for (const auto &[name, entry] : sounds.sounds_)
    {
        std::string error;
        if (!sounds_->clipOf(entry.file, error))
        {
            fail("sound '" + name + "' of " + owner + " : " + error);
            return false;
        }
    }
    return true;
}

double Game::soundClock() const noexcept { return inFixedStep_ ? stepClock_ : stepClock_ + frameAlpha_ * frameStep_; }

Sounds::Entry *Game::findSound(Scene &owner, std::string_view name)
{
    if (const auto found = owner.sounds_.sounds_.find(name); found != owner.sounds_.sounds_.end())
        return &found->second;
    if (const auto found = commonSounds_.sounds_.find(name); found != commonSounds_.sounds_.end())
        return &found->second;
    return nullptr;
}

Sound Game::playNamed(Scene &owner, const std::string &sound, const SoundOptions *options, const Position *where, const Entity *object,
                      const char *call)
{
    if (app_ == nullptr)
        return {};
    // A declared name first (the scene's, else the common one), then a file.
    if (Sounds::Entry *entry = findSound(owner, sound))
        return playDeclared(owner, *entry, options, where, object);
    std::error_code ignored;
    const std::filesystem::path path = soundPath(sound);
    if (sound.empty() || (!hasClip(path) && !std::filesystem::is_regular_file(path, ignored)))
    {
        if (unknownSounds_.emplace(sound).second)
            LOG_WARNING(std::string(call) + ": no sound named '" + sound + "' in " +
                        (owner.monitor_ ? std::string("this monitor") : "scene '" + sceneName_ + "'") +
                        " (static void sounds, game.sounds()) and no such file (" + path.string() + ") : nothing is played");
        return {};
    }
    return startSound(owner, sound, options != nullptr ? *options : SoundOptions{}, where, object, false);
}

Sound Game::playDeclared(Scene &owner, Sounds::Entry &declared, const SoundOptions *given, const Position *where, const Entity *object)
{
    State &state = *sounds_;
    Sounds::Entry *entry = &declared;
    const SoundDesc &desc = entry->desc;
    // Where it would be heard from, for the rule of distance.
    Position at{0.0};
    bool placed = false;
    if (object != nullptr)
    {
        orosmo::core::DMat3 linear{1.0};
        placed = State::placeOf(std::as_const(app_->world()), *object, at, linear);
    }
    else if (where != nullptr && finite(*where))
    {
        at = *where;
        placed = true;
    }
    if ((object != nullptr || where != nullptr) && !placed)
        return startSound(owner, entry->file, {}, where, object, false); // refused there, with its message

    const double now = soundClock();
    if (desc.cooldown > 0.0f)
    {
        const double cooldown = desc.cooldown;
        // Older plays no longer count ; a clock that went back (a new attach) forgets them all.
        std::erase_if(entry->recent, [&](const Sounds::Recent &r) { return now - r.time >= cooldown || r.time > now; });
        const double radius = desc.radius;
        const auto nearby = std::count_if(entry->recent.begin(), entry->recent.end(), [&](const Sounds::Recent &r)
                                          { return radius <= 0.0 || !r.placed || !placed || glm::length(r.where - at) < radius; });
        if (nearby >= std::max(desc.maxPerCooldown, 1)) // API-28 : so many together, then the rest is ignored
        {
            ++entry->stats.tooSoon;
            return {};
        }
    }
    std::erase_if(entry->voices, [&](std::uint64_t id) { return !state.mixer->alive(id); });
    if (desc.maxVoices > 0 && entry->voices.size() >= static_cast<std::size_t>(desc.maxVoices))
    {
        if (desc.whenFull == WhenFull::Refuse)
        {
            ++entry->stats.tooMany;
            return {};
        }
        while (entry->voices.size() >= static_cast<std::size_t>(desc.maxVoices))
        {
            if (const auto cut = state.sounds.find(entry->voices.front()); cut != state.sounds.end())
                cut->second.stopped = true;                     // API-31
            state.mixer->fadeOut(entry->voices.front(), 0.01f); // no click ; no longer one of its voices
            entry->voices.erase(entry->voices.begin());
            ++entry->stats.cut;
        }
    }

    SoundOptions options;
    options.category = desc.category;
    options.mix = desc.mix;
    options.volume = desc.volume;
    options.loop = desc.loop;
    options.fadeIn = desc.fadeIn;
    options.distance = desc.distance;
    options.range = desc.range;
    options.afterDestroy = desc.afterDestroy;
    if (given != nullptr) // API-28 : what the call says (not a default) wins over the declaration ; the rules stay
    {
        const SoundOptions plain{};
        if (!given->category.empty())
            options.category = given->category;
        if (given->mix)
            options.mix = given->mix;
        if (given->volume != plain.volume)
            options.volume = given->volume;
        if (given->loop)
            options.loop = given->loop;
        if (given->fadeIn != plain.fadeIn)
            options.fadeIn = given->fadeIn;
        if (given->distance != plain.distance)
            options.distance = given->distance;
        if (given->range != plain.range)
            options.range = given->range;
        if (given->afterDestroy)
            options.afterDestroy = given->afterDestroy;
    }
    Sound sound = startSound(owner, entry->file, options, where, object, false);
    if (sound.id_ == 0)
        return sound;
    entry->voices.push_back(sound.id_);
    if (desc.cooldown > 0.0f)
        entry->recent.push_back({now, at, placed});
    ++entry->stats.played;
    return sound;
}

// ── Scene ────────────────────────────────────────────────────────────────────

SoundStats Scene::soundStats(std::string_view sound) const
{
    if (!allowedHere("soundStats"))
        return {};
    if (const auto found = sounds_.sounds_.find(sound); found != sounds_.sounds_.end())
        return found->second.stats;
    if (const auto found = game_->commonSounds_.sounds_.find(sound); found != game_->commonSounds_.sounds_.end())
        return found->second.stats;
    return {};
}

Sound Scene::playSound(const std::string &sound)
{
    return allowedHere("playSound") ? game_->playNamed(*this, sound, nullptr, nullptr, nullptr, "playSound") : Sound{};
}
Sound Scene::playSound(const std::string &sound, const SoundOptions &options)
{
    return allowedHere("playSound") ? game_->playNamed(*this, sound, &options, nullptr, nullptr, "playSound") : Sound{};
}
Sound Scene::playSoundAt(const std::string &sound, Position where)
{
    return allowedHere("playSoundAt") ? game_->playNamed(*this, sound, nullptr, &where, nullptr, "playSoundAt") : Sound{};
}
Sound Scene::playSoundAt(const std::string &sound, Position where, const SoundOptions &options)
{
    return allowedHere("playSoundAt") ? game_->playNamed(*this, sound, &options, &where, nullptr, "playSoundAt") : Sound{};
}
Sound Scene::playSoundOn(const std::string &sound, Entity object)
{
    return allowedHere("playSoundOn") ? game_->playNamed(*this, sound, nullptr, nullptr, &object, "playSoundOn") : Sound{};
}
Sound Scene::playSoundOn(const std::string &sound, Entity object, const SoundOptions &options)
{
    return allowedHere("playSoundOn") ? game_->playNamed(*this, sound, &options, nullptr, &object, "playSoundOn") : Sound{};
}
Sound Scene::playMusic(const std::string &file, const SoundOptions &options)
{
    return allowedHere("playMusic") ? game_->startSound(*this, file, options, nullptr, nullptr, true) : Sound{};
}

void Scene::createSoundCategory(std::string_view name, Mix parent) { game_->createSoundCategory(name, parent); }
void Scene::setVolume(Mix mix, float volume) { game_->setVolume(mix, volume); }
void Scene::setVolume(std::string_view category, float volume) { game_->setVolume(category, volume); }
float Scene::volumeOf(Mix mix) const { return allowedHere("volumeOf") ? game_->volumeOf(mix) : 0.0f; }
float Scene::volumeOf(std::string_view category) const { return allowedHere("volumeOf") ? game_->volumeOf(category) : 0.0f; }

std::vector<Sound> Game::soundsMatching(const char *call, const std::string_view *category, const Mix *mix, const Entity *object)
{
    std::vector<Sound> out;
    if (allowedOnThread(call))
        for (const au::Mixer::Id id : sounds_->matching(category, mix, object))
            out.push_back(Sound(sounds_, id));
    return out;
}

std::vector<Sound> Scene::playingSounds() const { return game_->soundsMatching("playingSounds", nullptr, nullptr, nullptr); }
std::vector<Sound> Scene::playingSounds(std::string_view category) const
{
    return game_->soundsMatching("playingSounds", &category, nullptr, nullptr);
}
std::vector<Sound> Scene::playingSounds(Mix mix) const { return game_->soundsMatching("playingSounds", nullptr, &mix, nullptr); }
std::vector<Sound> Scene::playingSoundsOf(Entity object) const
{
    return game_->soundsMatching("playingSoundsOf", nullptr, nullptr, &object);
}

void Scene::stopSounds()
{
    for (Sound &sound : game_->soundsMatching("stopSounds", nullptr, nullptr, nullptr))
        sound.stop();
}
void Scene::stopSounds(std::string_view category)
{
    for (Sound &sound : game_->soundsMatching("stopSounds", &category, nullptr, nullptr))
        sound.stop();
}
void Scene::stopSounds(Mix mix)
{
    for (Sound &sound : game_->soundsMatching("stopSounds", nullptr, &mix, nullptr))
        sound.stop();
}
void Scene::stopSoundsOf(Entity object)
{
    for (Sound &sound : game_->soundsMatching("stopSoundsOf", nullptr, nullptr, &object))
        sound.stop();
}
void Scene::pauseSounds()
{
    for (Sound &sound : game_->soundsMatching("pauseSounds", nullptr, nullptr, nullptr))
        sound.pause();
}
void Scene::pauseSounds(std::string_view category)
{
    for (Sound &sound : game_->soundsMatching("pauseSounds", &category, nullptr, nullptr))
        sound.pause();
}
void Scene::pauseSounds(Mix mix)
{
    for (Sound &sound : game_->soundsMatching("pauseSounds", nullptr, &mix, nullptr))
        sound.pause();
}
void Scene::pauseSoundsOf(Entity object)
{
    for (Sound &sound : game_->soundsMatching("pauseSoundsOf", nullptr, nullptr, &object))
        sound.pause();
}
void Scene::resumeSounds()
{
    for (Sound &sound : game_->soundsMatching("resumeSounds", nullptr, nullptr, nullptr))
        sound.resume();
}
void Scene::resumeSounds(std::string_view category)
{
    for (Sound &sound : game_->soundsMatching("resumeSounds", &category, nullptr, nullptr))
        sound.resume();
}
void Scene::resumeSounds(Mix mix)
{
    for (Sound &sound : game_->soundsMatching("resumeSounds", nullptr, &mix, nullptr))
        sound.resume();
}
void Scene::resumeSoundsOf(Entity object)
{
    for (Sound &sound : game_->soundsMatching("resumeSoundsOf", nullptr, nullptr, &object))
        sound.resume();
}

void Scene::setSoundsVolumeOf(Entity object, float volume)
{
    if (!allowedHere("setSoundsVolumeOf"))
        return;
    if (!app().world().alive(object))
    {
        LOG_WARNING("setSoundsVolumeOf: this object does not exist (destroyed ?)");
        return;
    }
    game_->sounds_->object(object).volume = true;
    game_->sounds_->mixer->setOwnerVolume(detail::SoundState::ownerOf(object), volume);
}

void Scene::setSoundsAfterDestroy(Entity object, AfterDestroy after)
{
    if (!allowedHere("setSoundsAfterDestroy"))
        return;
    if (app().world().alive(object))
        game_->sounds_->object(object).afterDestroy = after;
    else
        LOG_WARNING("setSoundsAfterDestroy: this object does not exist (destroyed ?)");
}

void Scene::setListener(Position position, Vec3 direction)
{
    if (!allowedHere("setListener"))
        return;
    const float length = glm::length(direction);
    if (!finite(position) || !std::isfinite(length) || !(length > 0.0f))
    {
        LOG_WARNING("setListener: a finite position and a direction are needed");
        return;
    }
    const Vec3 forward = direction / length;
    // Looking straight up or down : the right ear stays on the side of +x.
    const Vec3 up = std::abs(forward.y) < 0.99f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.0f, 0.0f, forward.y > 0.0f ? 1.0f : -1.0f};
    game_->sounds_->listener = orosmo::audio::Listener{position, forward, up};
}

void Scene::listenWithCamera()
{
    if (allowedHere("listenWithCamera"))
        game_->sounds_->listener.reset();
}

void Scene::setAcoustic(Entity object, Acoustic acoustic)
{
    if (!allowedHere("setAcoustic") || later(object, [object, acoustic](Scene &s) { s.setAcoustic(object, acoustic); }))
        return; // API-32 : a placeholder takes it when its mesh arrives
    scn::World &world = app().world();
    const app::AnimatedModelComponent *model =
        world.alive(object) ? std::as_const(world).get(object, app().components().animatedModel) : nullptr;
    const auto found = game_->sounds_->objects.find(detail::SoundState::ownerOf(object));
    const bool sized = found != game_->sounds_->objects.end() && (found->second.bounds || found->second.mesh);
    if (!world.alive(object) || (model == nullptr && !sized))
    {
        LOG_WARNING("setAcoustic: this object is not a shape or model of the game (or give it a mesh : setAcousticShape)");
        return;
    }
    detail::SoundState::Object &entry = game_->sounds_->object(object);
    if (!entry.bounds && model != nullptr)
        if (const orosmo::anim::AnimatedModel *animated = app().animatedModel(model->model))
            entry.bounds = boundsOf(trianglesOf(animated->model()));
    entry.acoustic = Acoustic{share(acoustic.transmission), share(acoustic.muffle)};
}

void Scene::removeAcoustic(Entity object)
{
    if (!allowedHere("removeAcoustic") || later(object, [object](Scene &s) { s.removeAcoustic(object); }))
        return;
    if (const auto found = game_->sounds_->objects.find(detail::SoundState::ownerOf(object)); found != game_->sounds_->objects.end())
        found->second.acoustic.reset();
}

void Scene::setAcousticShape(Entity object, AcousticShape shape)
{
    if (!allowedHere("setAcousticShape"))
        return;
    if (!app().world().alive(object))
    {
        LOG_WARNING("setAcousticShape: this object does not exist (destroyed ?)");
        return;
    }
    detail::SoundState::Object &entry = game_->sounds_->object(object);
    entry.shape = shape;
    entry.mesh.reset();
}

void Scene::setAcousticShape(Entity object, MeshSource source)
{
    if (!allowedHere("setAcousticShape"))
        return;
    if (!app().world().alive(object))
    {
        LOG_WARNING("setAcousticShape: this object does not exist (destroyed ?)");
        return;
    }
    au::AcousticMesh triangles;
    if (source.data)
        triangles = trianglesOf(*source.data);
    else
    {
        std::error_code ignored;
        const std::filesystem::path given(source.file);
        auto loaded =
            orosmo::assets::loadGltf(given.is_absolute() || std::filesystem::exists(given, ignored) ? given : app().resourcePath(given));
        if (!loaded)
        {
            game_->fail("setAcousticShape " + source.file + ": " + loaded.error().message);
            return;
        }
        triangles = trianglesOf(*loaded);
    }
    if (triangles.indices.size() < 3)
    {
        LOG_WARNING("setAcousticShape: the mesh has no triangle");
        return;
    }
    if (triangles.indices.size() > 3 * 2000)
        LOG_WARNING("setAcousticShape: " + std::to_string(triangles.indices.size() / 3) + " triangles ; a simplified mesh costs far less");
    game_->sounds_->object(object).mesh = std::make_shared<const au::AcousticMesh>(std::move(triangles));
}

} // namespace oro
