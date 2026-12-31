// API-27 : a scene prepared in advance (`Preload`, `Game::prepareScene`, `sceneProgress`). A thread of the preparation reads and
// decodes the files (glTF, object and group files, images, sounds) ; the main thread makes the models, textures and meshes at
// the start of each picture, a few steps at a time within `prepareBudget_`, and warms the pipelines of the shapes up. The scene
// takes what was made when it starts (`takePreparation`) and frees what it did not use when it ends (`releasePrepared`).
#include <orosmo/app/simple.hpp>

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/app/scene_render_system.hpp>
#include <orosmo/assets/lightmap_uv.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/assets/model_loader.hpp>
#include <orosmo/assets/object_open.hpp>
#include <orosmo/assets/texture_cache.hpp>
#include <orosmo/audio/clip.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/core/parse.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/texture.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <limits>
#include <deque>
#include <exception>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <utility>

namespace oro
{

namespace as = orosmo::assets;
namespace au = orosmo::audio;
namespace rd = orosmo::renderer;
using ModelHandle = orosmo::core::Handle<orosmo::anim::AnimatedModel>;
using MeshHandle = orosmo::core::Handle<rd::Mesh>;

namespace detail
{
// What a preparation made, for the scene it was made for. Main thread only.
struct Prepared
{
    std::filesystem::path root; // the assets folder and the kind of files read : objects and groups are used only if they match
    as::AssetFiles files = as::AssetFiles::kSources;
    std::map<std::string, std::shared_ptr<const as::Model>, std::less<>> models;         // by file (resolved, generic)
    std::map<std::string, std::shared_ptr<const as::LoadedObject>, std::less<>> objects; // by logical name
    std::map<std::string, std::shared_ptr<const as::OpenedGroup>, std::less<>> groups;   // by logical name
    std::map<const as::Model *, std::vector<ModelHandle>> ready;                         // models made in advance, by their data
    std::vector<std::shared_ptr<rd::Texture>> textures;                                  // the cache keeps them too
    std::set<std::string, std::less<>> textureFiles;                                     // theirs (resolved, generic)
    std::array<MeshHandle, 3> units{};                                                   // warm-up : cube, sphere, plane
};
} // namespace detail

namespace
{
// `path` as given if it exists, else among the resources of the application (as `Scene::model` and `Shape::texture` find it).
std::filesystem::path resolved(const orosmo::app::Application &application, const std::string &path)
{
    std::error_code ignored;
    const std::filesystem::path given(path);
    return given.is_absolute() || std::filesystem::exists(given, ignored) ? given : application.resourcePath(given);
}

as::AssetFiles toAssets(AssetFiles files) { return files == AssetFiles::Compiled ? as::AssetFiles::kCompiled : as::AssetFiles::kSources; }

orosmo::core::Result<std::vector<std::byte>> readBytes(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return orosmo::core::makeError(orosmo::core::ErrorCode::kIo, "cannot open " + path.generic_string());
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad())
        return orosmo::core::makeError(orosmo::core::ErrorCode::kIo, "cannot read " + path.generic_string());
    const auto *p = reinterpret_cast<const std::byte *>(raw.data());
    return std::vector<std::byte>(p, p + raw.size());
}

const char *kindName(Preload::Kind kind)
{
    switch (kind)
    {
        case Preload::Kind::Model:
            return "model";
        case Preload::Kind::Object:
            return "object";
        case Preload::Kind::Group:
            return "group";
        case Preload::Kind::Texture:
            return "texture";
        case Preload::Kind::Sound:
            return "sound";
    }
    return "?";
}
} // namespace

// ── Preload ──────────────────────────────────────────────────────────────────

Preload &Preload::add(Kind kind, const std::string &name, int copies)
{
    if (name.empty())
    {
        LOG_WARNING("Preload::", kindName(kind), ": an empty name (ignored)");
        return *this;
    }
    const int wanted = copies < 0 ? 0 : copies;
    for (Item &item : items_)
        if (item.kind == kind && item.name == name)
        {
            item.copies = std::max(item.copies, wanted); // listed twice : the larger number
            return *this;
        }
    items_.push_back({kind, name, wanted});
    return *this;
}

Preload &Preload::model(const std::string &path, int copies) { return add(Kind::Model, path, copies); }
Preload &Preload::object(const std::string &name, int copies) { return add(Kind::Object, name, copies); }
Preload &Preload::group(const std::string &name, int copies) { return add(Kind::Group, name, copies); }
Preload &Preload::texture(const std::string &path) { return add(Kind::Texture, path, 1); }
Preload &Preload::sound(const std::string &file) { return add(Kind::Sound, file, 1); }

// ── The preparation ──────────────────────────────────────────────────────────

namespace detail
{
// An image of a model or object, decoded on a thread : given to the texture cache while the models are made.
struct ReadImage
{
    std::filesystem::path file; // an image file
    std::string encodedKey;     // or bytes inside a model (`TextureCache::encodedKey`)
    std::shared_ptr<const as::DecodedTexture> decoded;
};

// A file to read on a thread (a preparation, `desyncStart`, API-37 a `Loader`), and what it gave.
struct ReadJob
{
    Preload::Kind kind = Preload::Kind::Model;
    std::string name;           // as written by the game : messages, progress
    std::string key;            // resolved file, or logical name : where the scene finds it
    std::filesystem::path path; // models, textures, sounds
    int copies = 1;             // API-32 : under `mutex` in `desyncStart` (the thread reads it when it takes the job)
    int asked = 0;              // API-36 : times `desyncStart` asked it (a job seeded from the learned file : 0 at first)
    bool done = false;          // made (main thread)
    // API-40 (G810) : learned, not asked by `desyncStart` : released (main thread). A later call reads its file again.
    bool dropped = false;
    std::vector<std::shared_ptr<rd::Texture>> madeTextures; // API-40 : the textures it made (main thread), to release them
    // Written by the thread before it publishes `read` ; read by the main thread after.
    std::string error;
    std::shared_ptr<const as::Model> model;
    std::shared_ptr<const as::LoadedObject> object;
    std::shared_ptr<const as::OpenedGroup> group;
    std::shared_ptr<const au::Clip> clip;
    std::shared_ptr<const as::DecodedTexture> texture;
    std::vector<ReadImage> images;
    std::vector<std::shared_ptr<const as::Model>> toMake; // the models to make : one entry per copy, their data is shared (G1461)
    std::vector<std::pair<std::string, std::shared_ptr<const as::LoadedObject>>> shapeTextures; // `asset:<name>` of `spawnFile`
};

// Reading and decoding, nothing of the engine : what a thread does with a `ReadJob`.
struct Reader
{
    std::filesystem::path root; // the folder of the assets
    as::AssetFiles files = as::AssetFiles::kSources;
    orosmo::rhi::Capabilities caps{};
    bool shadows = false;

    void decodeImages(ReadJob &job, const as::Model &model) const
    {
        for (const as::ImageData &image : model.images)
        {
            if (!image.encoded.empty())
            {
                if (auto decoded = as::decodeTexture(image.encoded, caps, image.name))
                    job.images.push_back(
                        {{}, as::TextureCache::encodedKey(image.encoded), std::make_shared<const as::DecodedTexture>(std::move(*decoded))});
            }
            else if (!image.path.empty())
            {
                // A failure here is not reported : the main thread reads it again when it makes the model, and reports it then.
                if (auto bytes = readBytes(image.path))
                    if (auto decoded = as::decodeTexture(*bytes, caps, image.path.filename().generic_string()))
                        job.images.push_back({image.path, {}, std::make_shared<const as::DecodedTexture>(std::move(*decoded))});
            }
        }
    }

    // The models an object makes (itself, its levels, the levels of its shadow when there are shadows), `copies` times each.
    void count(std::map<const as::Model *, std::pair<std::shared_ptr<const as::Model>, int>> &counts, const as::LoadedObject &object,
               int copies) const
    {
        const auto add = [&](const std::shared_ptr<const as::Model> &model)
        {
            if (model)
            {
                auto &[shared, n] = counts[model.get()];
                shared = model;
                n += copies;
            }
        };
        add(object.model);
        for (const as::LoadedLevel &level : object.lod)
            add(level.model);
        if (shadows)
            for (const as::LoadedLevel &level : object.shadowLod)
                add(level.model);
    }

    void makeLater(ReadJob &job, const std::map<const as::Model *, std::pair<std::shared_ptr<const as::Model>, int>> &counts) const
    {
        for (const auto &[pointer, wanted] : counts)
        {
            decodeImages(job, *wanted.first);
            job.toMake.insert(job.toMake.end(), static_cast<std::size_t>(std::max(wanted.second, 0)), wanted.first);
        }
    }

    void shapeTexture(ReadJob &job, const std::string &name, const std::shared_ptr<const as::LoadedObject> &object) const
    {
        if (object->shapeTexture.empty())
            return;
        if (auto decoded = as::decodeTexture(object->shapeTexture, caps, name))
            job.images.push_back(
                {{}, as::TextureCache::encodedKey(object->shapeTexture), std::make_shared<const as::DecodedTexture>(std::move(*decoded))});
        job.shapeTextures.emplace_back(name, object);
    }

    void readJob(ReadJob &job, int copies) const
    {
        switch (job.kind)
        {
            case Preload::Kind::Model:
            {
                auto loaded = as::loadGltf(job.path);
                if (!loaded)
                {
                    job.error = "model " + job.name + ": " + loaded.error().message;
                    return;
                }
                job.model = std::make_shared<const as::Model>(std::move(*loaded));
                decodeImages(job, *job.model);
                job.toMake.insert(job.toMake.end(), static_cast<std::size_t>(std::max(copies, 0)), job.model);
                return;
            }
            case Preload::Kind::Object:
            {
                auto opened = as::openObject(root, job.name, files);
                if (!opened)
                {
                    job.error = "object \"" + job.name + "\": " + opened.error().message;
                    return;
                }
                job.object = std::make_shared<const as::LoadedObject>(std::move(*opened));
                std::map<const as::Model *, std::pair<std::shared_ptr<const as::Model>, int>> counts;
                count(counts, *job.object, copies);
                makeLater(job, counts);
                shapeTexture(job, job.name, job.object);
                return;
            }
            case Preload::Kind::Group:
            {
                auto opened = as::openGroup(root, job.name, files);
                if (!opened)
                {
                    job.error = "group \"" + job.name + "\": " + opened.error().message;
                    return;
                }
                job.group = std::make_shared<const as::OpenedGroup>(std::move(*opened));
                std::map<const as::Model *, std::pair<std::shared_ptr<const as::Model>, int>> counts;
                std::set<const as::LoadedObject *> textured;
                for (const as::OpenedEntry &entry : job.group->entries)
                    if (entry.object)
                    {
                        count(counts, *entry.object, copies);
                        if (textured.insert(entry.object.get()).second)
                            shapeTexture(job, entry.path, entry.object);
                    }
                makeLater(job, counts);
                return;
            }
            case Preload::Kind::Texture:
            {
                auto bytes = readBytes(job.path);
                if (!bytes)
                {
                    job.error = "texture " + job.name + ": " + bytes.error().message;
                    return;
                }
                auto decoded = as::decodeTexture(*bytes, caps, job.path.filename().generic_string());
                if (!decoded)
                {
                    job.error = "texture " + job.name + ": " + decoded.error().message;
                    return;
                }
                job.texture = std::make_shared<const as::DecodedTexture>(std::move(*decoded));
                return;
            }
            case Preload::Kind::Sound:
            {
                auto clip = au::loadClip(job.path);
                if (!clip)
                {
                    job.error = "sound " + job.name + ": " + clip.error().message;
                    return;
                }
                job.clip = std::move(*clip);
                return;
            }
        }
    }
};
} // namespace detail

struct Game::Preparation : detail::Reader
{
    using Image = detail::ReadImage;
    using Job = detail::ReadJob;

    std::string scene;
    // A deque : API-36, `desyncStart` adds jobs while the thread reads (under `mutex` ; a job never moves). A preparation of a
    // scene has all its jobs before its thread starts : [0, waited) are waited for (`start` part learned, `preload`, declared
    // sounds), the rest is the `desyncStart` part learned, made after the warm-up and not waited for.
    std::deque<Job> jobs;
    std::size_t waited = 0;
    std::shared_ptr<detail::Prepared> made = std::make_shared<detail::Prepared>();
    PrepareState state = PrepareState::Preparing;
    std::string error;

    // Between the thread and the main thread.
    std::thread thread;
    std::atomic<bool> cancel{false};
    mutable std::mutex mutex;
    std::size_t read = 0;  // jobs read (their results are complete)
    bool finished = false; // the thread has nothing more to do
    std::string reading;   // the job being read

    // Main thread.
    std::size_t next = 0; // next job to make
    std::size_t jobsMade = 0;
    std::deque<std::function<orosmo::core::Result<>()>> steps; // of the job being made
    std::size_t stepsOfJob = 0;
    std::size_t stepsDone = 0;
    std::string making;
    bool warmQueued = false;
    bool warmed = false;
    float fraction = 0.0f;

    // API-32 : what `desyncStart` asked. Read in the order of `pending` (`need` puts one first), each job made as soon as it is
    // read ; an error stays with its job (read again when it arrives, it fails there as it would without `desyncStart`).
    static constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    bool desync = false;
    std::deque<std::size_t> pending;    // under `mutex` : not taken by the thread yet
    std::vector<std::size_t> readOrder; // under `mutex` : read, in that order
    std::size_t readingJob = kNone;     // under `mutex`
    std::condition_variable readCv;     // a job read, or the thread finished
    std::size_t current = kNone;        // main thread : the job whose steps are queued
    std::vector<std::size_t> urgent;    // main thread : `need`, made first once read

    Preparation() = default;
    Preparation(const Preparation &) = delete;
    Preparation &operator=(const Preparation &) = delete;
    ~Preparation() { join(); }

    void join()
    {
        cancel.store(true);
        if (thread.joinable())
            thread.join();
    }

    void run()
    {
        if (desync)
        {
            runDesync();
            return;
        }
        for (std::size_t i = 0; i < jobs.size() && !cancel.load(); ++i)
        {
            {
                const std::lock_guard lock(mutex);
                reading = jobs[i].name;
            }
            readJob(jobs[i], jobs[i].copies);
            const std::lock_guard lock(mutex);
            read = i + 1;
            if (!jobs[i].error.empty() && i < waited)
                break; // the rest is not read : the preparation has failed (API-36 : a job of the `desyncStart` part fails alone)
        }
        const std::lock_guard lock(mutex);
        reading.clear();
        finished = true;
    }

    void runDesync()
    {
        for (;;)
        {
            std::size_t index = kNone;
            Job *job = nullptr;
            int copies = 1;
            {
                const std::lock_guard lock(mutex);
                if (cancel.load() || pending.empty())
                {
                    // Under the same lock as the check : a job added after it finds `finished` and starts a thread again.
                    reading.clear();
                    finished = true;
                    break;
                }
                index = pending.front();
                pending.pop_front();
                readingJob = index;
                job = &jobs[index];
                reading = job->name;
                copies = job->copies;
            }
            readJob(*job, copies);
            {
                const std::lock_guard lock(mutex);
                readOrder.push_back(index);
                ++read;
                readingJob = kNone;
            }
            readCv.notify_all();
        }
        readCv.notify_all();
    }

    std::size_t total() const noexcept { return 2 * (desync ? jobs.size() : waited) + 1; }
    // API-36 : the `desyncStart` part of a preparation, once the rest is ready : made within `prepareDesyncBudget_`.
    bool laterLeft() const noexcept { return !desync && state == PrepareState::Ready && (next < jobs.size() || !steps.empty()); }
};

// ── Starting, following, stopping ────────────────────────────────────────────

Game &Game::prepareScene(const std::string &scene)
{
    if (!allowedOnThread("prepareScene"))
        return *this;
    if (app_ == nullptr)
    {
        LOG_WARNING("prepareScene: the game is not attached (run, attach) : '", scene, "' is not prepared");
        return *this;
    }
    const auto factory = factories_.find(scene);
    if (factory == factories_.end())
    {
        LOG_WARNING("prepareScene: no scene named '", scene, "' (see addScene)");
        return *this;
    }
    if (const auto found = preparations_.find(scene); found != preparations_.end())
    {
        if (found->second->state != PrepareState::Failed)
            return *this;           // being prepared, or ready
        preparations_.erase(found); // stopped and freed when it failed : again
    }

    auto preparation = std::make_shared<Preparation>();
    Preparation &p = *preparation;
    p.scene = scene;
    p.root = assetDirectory();
    p.files = toAssets(assetFiles());
    p.caps = app_->device().capabilities();
    p.shadows = app_->shadows() != nullptr;
    p.made->root = p.root;
    p.made->files = p.files;
    std::map<std::pair<int, std::string>, std::size_t> seen;
    const auto job = [&](Preload::Kind kind, const std::string &name, std::string key, std::filesystem::path path, int copies)
    {
        if (const auto found = seen.find({static_cast<int>(kind), key}); found != seen.end())
        {
            p.jobs[found->second].copies = std::max(p.jobs[found->second].copies, copies); // learned and listed : the larger
            return;
        }
        seen.emplace(std::pair{static_cast<int>(kind), key}, p.jobs.size());
        Preparation::Job entry;
        entry.kind = kind;
        entry.name = name;
        entry.key = std::move(key);
        entry.path = std::move(path);
        entry.copies = copies;
        p.jobs.push_back(std::move(entry));
    };
    const auto item = [&](Preload::Kind kind, const std::string &name, int copies)
    {
        switch (kind)
        {
            case Preload::Kind::Model:
            {
                const std::filesystem::path file = resolved(*app_, name);
                job(kind, name, file.generic_string(), file, copies);
                break;
            }
            case Preload::Kind::Object:
            case Preload::Kind::Group:
            {
                auto stem = as::assetStem(name); // a wrong name : the thread reports it
                job(kind, name, stem ? *stem : name, {}, copies);
                break;
            }
            case Preload::Kind::Texture:
            {
                const std::filesystem::path file = resolved(*app_, name);
                job(kind, name, file.generic_string(), file, 1);
                break;
            }
            case Preload::Kind::Sound:
            {
                const std::filesystem::path file = soundPath(name);
                if (!hasClip(file)) // already read (common sounds, a scene before) : nothing to do
                    job(kind, name, file.string(), file, 1);
                break;
            }
        }
    };
    addLearnedJobs(scene, false, item); // API-33 : what playing taught `start` to load, in its order, first
    for (const Preload::Item &listed : factory->second.preload.items())
        item(listed.kind, listed.name, listed.copies);
    for (const auto &[name, entry] : factory->second.sounds.sounds_) // its declared sounds, without asking
    {
        const std::filesystem::path file = soundPath(entry.file);
        if (!hasClip(file))
            job(Preload::Kind::Sound, entry.file, file.string(), file, 1);
    }
    p.waited = p.jobs.size();
    addLearnedJobs(scene, true, item); // API-36 : what `desyncStart` loads, after the rest, not waited for
    ++loads_.preparations;
    p.thread = std::thread([raw = preparation.get()] { raw->run(); });
    preparations_.emplace(scene, std::move(preparation));
    return *this;
}

const Game::Preparation *Game::findPreparation(std::string_view scene) const
{
    if (const auto found = preparations_.find(scene); found != preparations_.end())
        return found->second.get();
    return nullptr;
}

SceneProgress Game::sceneProgress(std::string_view scene) const
{
    SceneProgress progress;
    const Preparation *found = findPreparation(scene);
    if (found == nullptr)
        return progress;
    const Preparation &p = *found;
    std::size_t read = 0;
    std::string reading;
    {
        const std::lock_guard lock(p.mutex);
        read = p.read;
        reading = p.reading;
    }
    progress.state = p.state;
    progress.total = p.total();
    progress.done = std::min(progress.total, std::min(read, p.waited) + std::min(p.jobsMade, p.waited) + (p.warmed ? 1 : 0));
    progress.desyncTotal = p.jobs.size() - p.waited; // API-36
    for (std::size_t i = p.waited; i < p.jobs.size(); ++i)
        progress.desyncDone += p.jobs[i].done ? 1 : 0;
    progress.fraction = p.state == PrepareState::Ready ? 1.0f : p.fraction;
    if (p.state == PrepareState::Preparing)
        progress.current = !p.making.empty() ? p.making : reading;
    progress.error = p.error;
    return progress;
}

void Game::stopPreparation(Preparation &p, bool free, bool engine)
{
    p.join();
    p.steps.clear();
    if (engine && app_ != nullptr)
    {
        if (auto loader = app_->modelLoader())
            (*loader)->textures().withdrawProvided();
        if (free)
            releasePrepared(*p.made);
    }
    p.made = std::make_shared<detail::Prepared>();
}

void Game::dropPreparedScene(std::string_view scene)
{
    if (!allowedOnThread("dropPreparedScene"))
        return;
    if (const auto found = preparations_.find(scene); found != preparations_.end())
    {
        const std::shared_ptr<Preparation> p = found->second;
        preparations_.erase(found);
        stopPreparation(*p, true);
    }
}

void Game::dropPreparations(bool engine)
{
    for (auto &[name, p] : std::exchange(preparations_, {}))
        stopPreparation(*p, engine, engine); // without the application, its pools are gone with it
    if (const std::shared_ptr<Preparation> p = std::exchange(desync_, {}))
        stopPreparation(*p, engine, engine);
}

void Game::dropDesync()
{
    if (const std::shared_ptr<Preparation> p = std::exchange(desync_, {}))
        stopPreparation(*p, true); // what was made and not taken yet is freed ; what the scene took goes with it
    desyncSaid_.clear();
}

void Game::releasePrepared(detail::Prepared &prepared)
{
    if (app_ != nullptr)
    {
        for (const auto &[data, handles] : prepared.ready)
            for (const ModelHandle handle : handles)
                (void)app_->resources().animatedModels.remove(handle);
        for (MeshHandle &unit : prepared.units)
            if (unit.valid())
                (void)app_->resources().meshes.remove(std::exchange(unit, {}));
    }
    prepared.ready.clear();
    prepared.models.clear();
    prepared.objects.clear();
    prepared.groups.clear();
    prepared.textures.clear();
    prepared.textureFiles.clear();
}

bool Game::waitingFor(std::string_view scene) const
{
    const auto found = preparations_.find(scene);
    return found != preparations_.end() && found->second->state == PrepareState::Preparing && factories_.contains(scene);
}

void Game::takePreparation(Scene &scene, const std::string &name)
{
    const auto found = preparations_.find(name);
    if (found == preparations_.end())
    {
        seedDesync(scene, nullptr); // API-36 : not prepared in advance : its learned `desyncStart` part is read from now on
        return;
    }
    const std::shared_ptr<Preparation> p = found->second;
    preparations_.erase(found);
    if (p->state != PrepareState::Ready)
    {
        stopPreparation(*p, true); // failed : the scene loads as if nothing had been prepared, and fails as it would
        seedDesync(scene, nullptr);
        return;
    }
    scene.prepared_ = std::exchange(p->made, std::make_shared<detail::Prepared>());
    adoptUnits(scene, scene.prepared_->units);
    seedDesync(scene, p.get()); // API-36 : what is left of its `desyncStart` part goes on with the scene
    stopPreparation(*p, false);
}

void Game::seedDesync(Scene &scene, Preparation *from)
{
    dropDesync(); // nothing should be left : what a scene before it asked
    if (app_ == nullptr)
        return;
    std::vector<std::pair<Preparation::Job, bool>> seeds; // and whether it was read already
    std::vector<Preparation::Job> made; // API-40 (G810) : made in advance : kept with what they made, released if not asked
    if (from != nullptr)
    {
        if (!from->steps.empty()) // the job being made : finished now (the texture cache holds its images)
            if (auto loader = app_->modelLoader())
                while (!from->steps.empty())
                {
                    auto step = std::move(from->steps.front());
                    from->steps.pop_front();
                    if (auto done = step(); !done)
                        desyncFailed(*from, done.error().message, (*loader)->textures());
                }
        from->join(); // what it read stays read : its results are complete
        std::size_t read = 0;
        {
            const std::lock_guard lock(from->mutex);
            read = from->read;
        }
        for (std::size_t i = from->waited; i < from->jobs.size(); ++i)
            if (!from->jobs[i].error.empty())
                continue;
            else if (!from->jobs[i].done)
                seeds.emplace_back(std::move(from->jobs[i]), i < read);
            else
                made.push_back(std::move(from->jobs[i]));
    }
    else
        addLearnedJobs(sceneName_, true,
                       [&](Preload::Kind kind, const std::string &name, int copies)
                       {
                           Preparation::Job job;
                           job.kind = kind;
                           job.name = name;
                           job.copies = copies;
                           switch (kind)
                           {
                               case Preload::Kind::Model:
                               case Preload::Kind::Texture:
                                   job.path = resolved(*app_, name);
                                   job.key = job.path.generic_string();
                                   break;
                               case Preload::Kind::Object:
                               case Preload::Kind::Group:
                               {
                                   const auto stem = as::assetStem(name);
                                   job.key = stem ? *stem : name;
                                   break;
                               }
                               case Preload::Kind::Sound:
                                   job.path = soundPath(name);
                                   job.key = job.path.string();
                                   if (hasClip(job.path))
                                       return; // already read
                                   break;
                           }
                           seeds.emplace_back(std::move(job), false);
                       });
    if (seeds.empty() && made.empty())
        return;
    Preparation &p = openDesync(scene);
    for (Preparation::Job &job : made)
    {
        job.asked = 0;
        p.jobs.push_back(std::move(job));
        p.readOrder.push_back(p.jobs.size() - 1);
        ++p.read;
        ++p.jobsMade;
    }
    for (auto &[job, read] : seeds)
    {
        job.asked = 0;
        p.jobs.push_back(std::move(job)); // no thread yet
        if (read)
        {
            p.readOrder.push_back(p.jobs.size() - 1);
            ++p.read;
        }
        else
            p.pending.push_back(p.jobs.size() - 1);
    }
    runDesyncThread(p); // read while `start` runs : `desyncStart` finds them on their way
}

Game::Preparation &Game::openDesync(Scene &owner)
{
    if (desync_)
        return *desync_;
    desync_ = std::make_shared<Preparation>();
    Preparation &p = *desync_;
    p.desync = true;
    p.scene = sceneName_;
    p.root = assetDirectory();
    p.files = toAssets(assetFiles());
    p.caps = app_->device().capabilities();
    p.shadows = app_->shadows() != nullptr;
    p.warmQueued = p.warmed = true; // the scene made its shapes before `start`
    (void)preparedOf(owner);
    p.made = owner.prepared_; // shared : the scene finds there what arrives
    return p;
}

detail::Prepared &Game::preparedOf(Scene &owner)
{
    const std::filesystem::path root = assetDirectory();
    const as::AssetFiles files = toAssets(assetFiles());
    if (!owner.prepared_ || owner.prepared_->root != root || owner.prepared_->files != files)
    {
        if (owner.prepared_)
            releasePrepared(*owner.prepared_);
        owner.prepared_ = std::make_shared<detail::Prepared>();
        owner.prepared_->root = root;
        owner.prepared_->files = files;
    }
    return *owner.prepared_;
}

void Game::runDesyncThread(Preparation &p)
{
    {
        const std::lock_guard lock(p.mutex);
        if (p.thread.joinable() && !p.finished)
            return; // it reads : it sees what was added (`finished` is set under the lock where it found nothing left)
        if (p.pending.empty())
            return;
    }
    if (p.thread.joinable())
        p.thread.join();
    {
        const std::lock_guard lock(p.mutex);
        p.finished = false;
    }
    p.cancel.store(false);
    p.thread = std::thread([raw = &p] { raw->run(); });
}

// ── The main thread's part ───────────────────────────────────────────────────

void Game::jobSteps(detail::ReadJob &job, detail::Prepared &made, as::TextureCache &textures,
                    std::deque<std::function<orosmo::core::Result<>()>> &steps)
{
    // First : the decoded images for the cache, and what the scene will find by name.
    steps.emplace_back(
        [&job, &made, &textures]
        {
            for (const detail::ReadImage &image : job.images)
                if (!image.file.empty())
                    textures.provide(image.file, image.decoded);
                else
                    textures.provideEncoded(image.encodedKey, image.decoded);
            if (job.model)
                made.models[job.key] = job.model;
            if (job.object)
                made.objects[job.key] = job.object;
            if (job.group)
                made.groups[job.key] = job.group;
            return orosmo::core::Result<>{};
        });
    for (const std::shared_ptr<const as::Model> &data : job.toMake)
        steps.emplace_back(
            [this, &made, data, &job]() -> orosmo::core::Result<>
            {
                auto handle = app_->addAnimatedModel(data);
                if (!handle)
                    return orosmo::core::makeError(handle.error().code,
                                                   std::string(kindName(job.kind)) + " " + job.name + ": " + handle.error().message);
                made.ready[data.get()].push_back(*handle);
                return {};
            });
    for (const auto &[name, object] : job.shapeTextures)
        steps.emplace_back(
            [&textures, &made, &job, name, object]() -> orosmo::core::Result<>
            {
                auto texture = textures.loadFromMemory("asset:" + name, object->shapeTexture);
                if (!texture)
                    return orosmo::core::makeError(texture.error().code, "object " + name + ": " + texture.error().message);
                made.textures.push_back(*texture);
                job.madeTextures.push_back(*texture);
                return {};
            });
    if (job.texture)
        steps.emplace_back(
            [&textures, &made, &job]() -> orosmo::core::Result<>
            {
                textures.provide(job.path, job.texture);
                auto texture = textures.load(job.path);
                if (!texture)
                    return orosmo::core::makeError(texture.error().code, "texture " + job.name + ": " + texture.error().message);
                made.textures.push_back(*texture);
                job.madeTextures.push_back(*texture);
                made.textureFiles.insert(job.key);
                return {};
            });
    if (job.clip)
        steps.emplace_back(
            [this, &job]
            {
                provideClip(job.path, job.clip);
                return orosmo::core::Result<>{};
            });
}

void Game::queueSteps(Preparation &q, std::size_t index, as::TextureCache &textures)
{
    Preparation::Job &job = q.jobs[index];
    q.current = index;
    q.making = job.name;
    jobSteps(job, *q.made, textures, q.steps);
    // Last : the cache forgets the images (the textures stay), the thread's copies go.
    q.steps.emplace_back(
        [this, &q, &job, &textures]
        {
            textures.withdrawProvided();
            job.images.clear();
            job.toMake.clear();
            job.done = true;
            ++q.jobsMade;
            q.making.clear();
            q.current = Preparation::kNone;
            if (job.dropped) // API-40 (G810) : nobody asked for it while it was made
                releaseJob(job, *q.made);
            return orosmo::core::Result<>{};
        });
    q.stepsOfJob = q.steps.size();
    q.stepsDone = 0;
}

void Game::desyncFailed(Preparation &q, std::string message, as::TextureCache &textures)
{
    LOG_WARNING("desyncStart '", q.scene, "': ", message, " (read again when it arrives)");
    q.steps.clear();
    textures.withdrawProvided();
    if (q.current != Preparation::kNone)
    {
        Preparation::Job &job = q.jobs[q.current];
        job.error = std::move(message);
        job.images.clear();
        job.toMake.clear();
        job.done = true;
        ++q.jobsMade;
    }
    q.current = Preparation::kNone;
    q.making.clear();
}

bool Game::queueDesync(Preparation &q, as::TextureCache &textures)
{
    std::vector<std::size_t> read;
    {
        const std::lock_guard lock(q.mutex);
        read = q.readOrder;
    }
    // `need` first, then in the order read.
    std::size_t next = Preparation::kNone;
    for (const std::size_t index : q.urgent)
        if (!q.jobs[index].done && std::ranges::find(read, index) != read.end())
        {
            next = index;
            break;
        }
    for (std::size_t i = 0; next == Preparation::kNone && i < read.size(); ++i)
        if (Preparation::Job &job = q.jobs[read[i]]; !job.done && job.dropped)
        {
            releaseJob(job, *q.made); // API-40 (G810) : read while nobody asked for it : not made
            job.done = true;
            ++q.jobsMade;
        }
        else if (!job.done)
            next = read[i];
    if (next == Preparation::kNone)
    {
        if (q.jobsMade == q.jobs.size())
        {
            q.join(); // all made : nothing left to wait for
            q.state = PrepareState::Ready;
            q.fraction = 1.0f;
        }
        return false;
    }
    std::erase(q.urgent, next);
    if (Preparation::Job &job = q.jobs[next]; !job.error.empty())
    {
        job.done = true; // read again when it arrives : it fails there, with its message
        ++q.jobsMade;
        return queueDesync(q, textures);
    }
    queueSteps(q, next, textures);
    return true;
}

void Game::pumpPreparations()
{
    if (app_ == nullptr || (preparations_.empty() && !desync_)) // API-32 : what `desyncStart` asked too
        return;
    // One at a time (the texture cache holds the images of one job) : API-36, a job whose steps are under way first ; then the
    // one `changeScene` waits for, else what the scene playing asked in `desyncStart`, else the first being prepared, else the
    // `desyncStart` part of a scene prepared in advance (within `prepareDesyncBudget_`).
    Preparation *p = nullptr;
    for (auto it = preparations_.begin(); p == nullptr && it != preparations_.end(); ++it)
        if (!it->second->steps.empty())
            p = it->second.get();
    if (p == nullptr && desync_ && !desync_->steps.empty())
        p = desync_.get();
    for (const std::string *name : {&loadingTarget_, &nextScene_}) // API-28 : the one a change waits for, or is about to
        if (const auto wanted = preparations_.find(*name);
            p == nullptr && wanted != preparations_.end() && wanted->second->state == PrepareState::Preparing)
            p = wanted->second.get();
    if (p == nullptr && desync_ && desync_->state == PrepareState::Preparing)
        p = desync_.get();
    for (auto it = preparations_.begin(); p == nullptr && it != preparations_.end(); ++it)
        if (it->second->state == PrepareState::Preparing)
            p = it->second.get();
    for (auto it = preparations_.begin(); p == nullptr && it != preparations_.end(); ++it)
        if (it->second->laterLeft())
            p = it->second.get();
    if (p == nullptr)
        return;
    const bool background = p->laterLeft(); // API-36 : ready, its `desyncStart` part goes on more slowly
    if (background && prepareDesyncBudget_ <= 0.0f && p->steps.empty())
        return; // 0 : nothing more made before the scene starts

    const auto failed = [this](Preparation &q, std::string message)
    {
        LOG_WARNING("prepareScene '", q.scene, "': ", message, " (changeScene loads it as if nothing had been prepared)");
        q.state = PrepareState::Failed;
        q.error = std::move(message);
        stopPreparation(q, true);
    };
    auto loader = app_->modelLoader();
    if (!loader)
    {
        failed(*p, loader.error().message);
        return;
    }
    as::TextureCache &textures = (*loader)->textures();

    // The steps of the next job read by the thread ; false when there is none yet (or the preparation ended, or became ready).
    const auto queue = [&](Preparation &q) -> bool
    {
        if (q.desync)
            return queueDesync(q, textures);
        std::size_t read = 0;
        bool finished = false;
        {
            const std::lock_guard lock(q.mutex);
            read = q.read;
            finished = q.finished;
        }
        if (q.next < q.waited)
        {
            if (q.next >= read)
                return false; // the thread is reading
            const std::size_t index = q.next++;
            if (!q.jobs[index].error.empty())
            {
                failed(q, q.jobs[index].error);
                return false;
            }
            queueSteps(q, index, textures);
            return true;
        }
        if (!q.warmQueued)
        {
            q.warmQueued = true;
            q.making = "warm-up";
            q.steps.emplace_back(
                [this, &q]
                {
                    // The meshes of the shapes and their pipelines (`setWarmUp`, API-26) : made now, the scene takes them.
                    if (warmUp_ && !shapesAlone())
                    {
                        for (const int kind : {0, 1, 2})
                            if (!(q.made->units[static_cast<std::size_t>(kind)] = buildShapeMesh(kind, Vec3{1.0f}, glm::vec4(1.0f), true))
                                     .valid())
                                return orosmo::core::Result<>{}; // failed : the game stops, as it would at the start of the scene
                        app_->sceneSystem().prepare(q.made->units);
                    }
                    q.warmed = true;
                    q.making.clear();
                    return orosmo::core::Result<>{};
                });
            q.stepsOfJob = 1;
            q.stepsDone = 0;
            return true;
        }
        if (q.state == PrepareState::Preparing)
        {
            q.state = PrepareState::Ready; // API-36 : what `start` waits for is made ; the `desyncStart` part is not waited for
            q.fraction = 1.0f;
            readyNotices_.push_back(q.scene); // API-28 : `onSceneReady`
            if (q.next >= q.jobs.size())
                q.join(); // nothing left to wait for
            return false;
        }
        // API-36 : the `desyncStart` part. A file that fails is not made here : read again when the scene asks for it, it fails
        // there with its message.
        while (q.next < read && !q.jobs[q.next].error.empty())
        {
            q.jobs[q.next].done = true;
            ++q.jobsMade;
            ++q.next;
        }
        if (q.next < read)
        {
            queueSteps(q, q.next++, textures);
            return true;
        }
        if (q.next >= q.jobs.size() && finished)
            q.join();
        return false;
    };
    const auto working = [](const Preparation &q) { return q.state == PrepareState::Preparing || q.laterLeft(); };

    const auto began = std::chrono::steady_clock::now();
    const std::chrono::duration<double, std::milli> budget(background ? prepareDesyncBudget_ : prepareBudget_);
    bool first = true;
    while (working(*p) && (first || std::chrono::steady_clock::now() - began < budget))
    {
        if (p->steps.empty() && !queue(*p))
            break;
        auto step = std::move(p->steps.front());
        p->steps.pop_front();
        if (auto done = step(); !done)
        {
            // API-32 : a failed step of `desyncStart` ; API-36 : or of the `desyncStart` part of a preparation : that one only.
            if (p->desync || (p->current != Preparation::kNone && p->current >= p->waited))
            {
                desyncFailed(*p, done.error().message, textures);
                continue;
            }
            failed(*p, done.error().message);
            break;
        }
        ++p->stepsDone;
        first = false;
    }
    if (p->state == PrepareState::Preparing)
    {
        std::size_t read = 0;
        {
            const std::lock_guard lock(p->mutex);
            read = p->read;
        }
        const std::size_t counted = p->desync ? p->jobs.size() : p->waited;
        const double partial =
            p->stepsOfJob > 0 && !p->steps.empty() ? static_cast<double>(p->stepsDone) / static_cast<double>(p->stepsOfJob) : 0.0;
        const double done = static_cast<double>(std::min(read, counted) + std::min(p->jobsMade, counted) + (p->warmed ? 1 : 0)) + partial;
        p->fraction = std::max(p->fraction, static_cast<float>(std::min(done / static_cast<double>(p->total()), 0.999)));
    }
}

// ── Changing to a scene that is not ready (API-28) ───────────────────────────

Game &Game::setLoadingScene(std::string scene)
{
    loadingScene_ = std::move(scene);
    whileLoading_ = loadingScene_.empty() ? WhileLoading::Stay : WhileLoading::LoadingScene;
    return *this;
}

WhileLoading Game::whileLoading() const noexcept
{
    if (whileLoading_ != WhileLoading::Default)
        return whileLoading_;
    return loadingScene_.empty() ? WhileLoading::Stay : WhileLoading::LoadingScene;
}

bool Game::hasToPrepare(const std::string &name) const
{
    const auto factory = factories_.find(name);
    if (factory == factories_.end())
        return false;
    if (!factory->second.preload.items().empty() || hasLearnedStart(name)) // API-33 ; API-36 : what `start` waits for only
        return true;
    for (const auto &[sound, entry] : factory->second.sounds.sounds_) // its declared sounds, unless already read
        if (!hasClip(soundPath(entry.file)))
            return true;
    return false;
}

void Game::noticeReady()
{
    for (const std::string &name : std::exchange(readyNotices_, {}))
    {
        if (scene_ && scene_->started_)
            scene_->onSceneReady(name);
        for (std::size_t i = 0; app_ != nullptr && i < monitors_.size(); ++i)
            monitors_[i]->onSceneReady(name);
        if (app_ == nullptr) // detached by one of them
            return;
    }
}

void Game::beginChange(const std::string &name, const SceneChange &change, bool prepareFirst)
{
    loadingTarget_.clear(); // a new request replaces the wait (the scene waited for goes on being prepared)
    if (!factories_.contains(name))
    {
        fail("changeScene: no scene named '" + name + "' (see addScene)");
        return;
    }
    WhileLoading mode = change.whileLoading;
    if (mode == WhileLoading::Default)
        mode = !change.loadingScene.empty() ? WhileLoading::LoadingScene : whileLoading();
    const std::string &loading = change.loadingScene.empty() ? loadingScene_ : change.loadingScene;
    if (mode == WhileLoading::LoadingScene && (loading.empty() || loading == name))
        mode = WhileLoading::Stay; // no loading scene, or a loading scene does not wait for itself
    if (mode == WhileLoading::LoadingScene && !factories_.contains(loading))
    {
        fail("changeScene: no loading scene named '" + loading + "' (see addScene, setLoadingScene)");
        return;
    }
    // Stay prepares nothing by itself (API-27) ; the others, and `changeSceneWhenReady`, start the preparation.
    if ((mode != WhileLoading::Stay || prepareFirst) && sceneProgress(name).state == PrepareState::None && hasToPrepare(name))
        prepareScene(name);
    if (!waitingFor(name))
    {
        switchScene(name); // ready, failed, or nothing to prepare : at once
        return;
    }
    loadingTarget_ = name;
    waitMode_ = mode;
    switch (mode)
    {
        case WhileLoading::LoadingScene:
            if (sceneName_ != loading || !scene_ || !scene_->started_) // already shown : it stays
                switchScene(loading);
            break;
        case WhileLoading::StartAnyway:
            if (sceneName_ != name || !scene_ || scene_->started_) // the same one, already waiting : it goes on waiting
                switchScene(name, false);
            break;
        default: // Stay : the current scene goes on
            break;
    }
}

void Game::advanceScenes()
{
    if (!nextScene_.empty())
    {
        const std::string name = std::exchange(nextScene_, {});
        const SceneChange change = std::exchange(nextChange_, {});
        beginChange(name, change, std::exchange(nextPrepare_, false));
    }
    if (loadingTarget_.empty() || app_ == nullptr || waitingFor(loadingTarget_))
        return;
    const std::string target = std::exchange(loadingTarget_, {});
    if (waitMode_ == WhileLoading::StartAnyway && scene_ && sceneName_ == target && !scene_->started_)
        startScene(); // ready (or failed : it reads its files)
    else
        switchScene(target);
}

// ── What `desyncStart` asked (API-32) ────────────────────────────────────────

void Game::startDesync(Scene &scene)
{
    // API-36 : `desync_` may hold what was seeded for this scene (`takePreparation`) : kept. API-37 : the clock of the debug delay
    // goes on from scene to scene (what is asked arrives `delay` after its call) ; its draw starts again in `startScene`.
    desyncFrame_ = app_->frameIndex();
    collectFrom(scene, [&scene] { scene.desyncStart(); });
    if (app_ != nullptr && scene_.get() == &scene)
        dropUnasked(); // API-40 (G810)
}

void Game::dropUnasked()
{
    if (!desync_)
        return;
    Preparation &p = *desync_;
    for (std::size_t i = 0; i < p.jobs.size(); ++i)
    {
        Preparation::Job &job = p.jobs[i];
        if (job.asked > 0 || job.dropped)
            continue;
        job.dropped = true;
        if (job.done) // made : released now (what the scene took in `start` stays its own)
        {
            releaseJob(job, *p.made);
            continue;
        }
        if (p.current == i)
            continue; // its steps go on : released at their end (`queueSteps`)
        bool reading = false, read = false;
        {
            const std::lock_guard lock(p.mutex);
            if (const auto found = std::ranges::find(p.pending, i); found != p.pending.end())
                p.pending.erase(found); // never read
            else
            {
                reading = p.readingJob == i;
                read = std::ranges::find(p.readOrder, i) != p.readOrder.end();
            }
        }
        if (reading)
            continue; // the thread writes it : released once read (`queueDesync`)
        if (read)
            releaseJob(job, *p.made); // read, not made : what it read goes
        else
        {
            // Not read : nothing to release. Counted as read, so the order of the others stays as it is.
            const std::lock_guard lock(p.mutex);
            p.readOrder.push_back(i);
            ++p.read;
        }
        job.done = true;
        ++p.jobsMade;
    }
    if (p.jobsMade == p.jobs.size() && p.steps.empty())
    {
        p.state = PrepareState::Ready; // nothing left to read or make
        p.fraction = 1.0f;
    }
}

void Game::releaseJob(detail::ReadJob &job, detail::Prepared &made)
{
    // The models made in advance from what it read : each kept in `ready` by its data.
    std::set<const as::Model *> data;
    const auto addObject = [&data](const as::LoadedObject &object)
    {
        data.insert(object.model.get());
        for (const as::LoadedLevel &level : object.lod)
            data.insert(level.model.get());
        for (const as::LoadedLevel &level : object.shadowLod)
            data.insert(level.model.get());
    };
    data.insert(job.model.get());
    if (job.object)
        addObject(*job.object);
    if (job.group)
        for (const as::OpenedEntry &entry : job.group->entries)
            if (entry.object)
                addObject(*entry.object);
    data.erase(nullptr);
    for (const as::Model *model : data)
        if (const auto found = made.ready.find(model); found != made.ready.end())
        {
            if (app_ != nullptr)
                for (const ModelHandle handle : found->second)
                    (void)app_->resources().animatedModels.remove(handle);
            made.ready.erase(found);
        }
    // What the scene finds by name : only if it is what this job read.
    if (const auto found = made.models.find(job.key); job.model && found != made.models.end() && found->second == job.model)
        made.models.erase(found);
    if (const auto found = made.objects.find(job.key); job.object && found != made.objects.end() && found->second == job.object)
        made.objects.erase(found);
    if (const auto found = made.groups.find(job.key); job.group && found != made.groups.end() && found->second == job.group)
        made.groups.erase(found);
    for (const std::shared_ptr<rd::Texture> &texture : job.madeTextures)
        if (const auto found = std::ranges::find(made.textures, texture); found != made.textures.end())
            made.textures.erase(found); // the texture cache may keep it, as `releasePrepared` leaves it
    if (job.kind == Preload::Kind::Texture)
        made.textureFiles.erase(job.key);
    // A sound read stays in the game's clips (`provideClip`) : G864.
    job.madeTextures.clear();
    job.images.clear();
    job.toMake.clear();
    job.shapeTextures.clear();
    job.model.reset();
    job.object.reset();
    job.group.reset();
    job.texture.reset();
}

void Game::collectFrom(Scene &scene, const std::function<void()> &code)
{
    if (collecting_ == &scene) // in `desyncStart`, or in another `inBackground`
    {
        code();
        return;
    }
    const std::size_t first = desync_ ? desync_->jobs.size() : 0;
    Scene *const before = std::exchange(collecting_, &scene);
    code();
    collecting_ = before;
    readCollected(scene, first);
}

void Game::readCollected(Scene &scene, std::size_t first)
{
    if (!desync_ || app_ == nullptr || scene_.get() != &scene)
        return; // nothing to read (or detached, or the scene changed meanwhile : `stopScene` dropped it)
    Preparation &p = *desync_;
    {
        // The jobs just added : `need` first (before what was there and not read yet), then in the order of the calls.
        const std::lock_guard lock(p.mutex);
        for (auto index = p.urgent.rbegin(); index != p.urgent.rend(); ++index)
            if (*index >= first)
                p.pending.push_front(*index);
        for (std::size_t i = first; i < p.jobs.size(); ++i)
            if (std::ranges::find(p.urgent, i) == p.urgent.end())
                p.pending.push_back(i);
    }
    if (first < p.jobs.size())
        p.state = PrepareState::Preparing; // API-37 : made again by `pumpPreparations` (all made before : `Ready`)
    runDesyncThread(p);
}

std::optional<std::size_t> Game::collect(Scene &owner, Preload::Kind kind, const std::string &name, std::string key,
                                         std::filesystem::path path)
{
    if (kind != Preload::Kind::Sound) // API-33 : asked by the scene, wherever (sounds : `startSound`)
        learnUse(owner, kind, name);
    if (collecting_ != &owner || app_ == nullptr)
        return std::nullopt;
    // API-40 (G810) : a job seeded from the learned file is asked, even when it is made already : kept.
    std::optional<std::size_t> seeded;
    if (desync_)
        for (std::size_t i = 0; !seeded && i < desync_->jobs.size(); ++i)
            if (const Preparation::Job &job = desync_->jobs[i]; job.kind == kind && job.key == key && !job.dropped)
                seeded = i;
    // Already there (its preparation, a scene before) : made now, as without `desyncStart`.
    if (const detail::Prepared *made = owner.prepared_.get();
        made != nullptr && made->root == assetDirectory() && made->files == toAssets(assetFiles()))
        if ((kind == Preload::Kind::Model && made->models.contains(key)) ||
            (kind == Preload::Kind::Object && made->objects.contains(key)) ||
            (kind == Preload::Kind::Group && made->groups.contains(key)) ||
            (kind == Preload::Kind::Texture && made->textureFiles.contains(key)))
        {
            if (seeded)
                ++desync_->jobs[*seeded].asked; // done : the thread no longer takes it
            return std::nullopt;
        }
    if (kind == Preload::Kind::Sound && hasClip(path))
    {
        if (seeded)
            ++desync_->jobs[*seeded].asked;
        return std::nullopt;
    }
    Preparation &p = openDesync(owner);
    if (seeded)
    {
        const std::size_t i = *seeded;
        // API-36 : a job seeded from the learned file counts what `desyncStart` asks from 0 (its learned copies first).
        const std::lock_guard lock(p.mutex); // the thread takes `copies` with the job
        ++p.jobs[i].asked;
        if (kind == Preload::Kind::Model || kind == Preload::Kind::Object || kind == Preload::Kind::Group)
            p.jobs[i].copies = std::max(p.jobs[i].copies, p.jobs[i].asked); // one more of the same : made in advance too
        return i;
    }
    Preparation::Job job;
    job.kind = kind;
    job.name = name;
    job.key = std::move(key);
    job.path = std::move(path);
    job.copies = 1;
    job.asked = 1;
    const std::lock_guard lock(p.mutex); // the thread may be reading what was seeded
    p.jobs.push_back(std::move(job));
    return p.jobs.size() - 1;
}

double Game::desyncDue()
{
    if (!desyncDelay_.on)
        return 0.0;
    if (desyncDelay_.never)
        return std::numeric_limits<double>::infinity();
    // splitmix64 : the same seed, the same delays on every platform (no `rand`, no clock).
    std::uint64_t z = (desyncDraw_ += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    z ^= z >> 31U;
    const double unit = static_cast<double>(z >> 11U) * 0x1.0p-53;
    return desyncClock_ + desyncDelay_.low + unit * (desyncDelay_.high - desyncDelay_.low);
}

bool Game::desyncMade(std::size_t job) const { return !desync_ || job >= desync_->jobs.size() || desync_->jobs[job].done; }

void Game::hurryJob(std::size_t job)
{
    if (!desync_ || job >= desync_->jobs.size() || desync_->jobs[job].done)
        return;
    Preparation &p = *desync_;
    {
        const std::lock_guard lock(p.mutex);
        if (const auto found = std::ranges::find(p.pending, job); found != p.pending.end())
        {
            p.pending.erase(found);
            p.pending.push_front(job); // the thread reads it next
        }
    }
    if (std::ranges::find(p.urgent, job) == p.urgent.end())
        p.urgent.insert(p.urgent.begin(), job); // made first once read
}

void Game::forceJob(std::size_t index)
{
    if (!desync_ || index >= desync_->jobs.size() || desync_->jobs[index].done || app_ == nullptr)
        return;
    const std::shared_ptr<Preparation> keep = desync_;
    Preparation &p = *keep;
    Preparation::Job &job = p.jobs[index];
    auto loader = app_->modelLoader();
    if (!loader)
        return; // made on arrival, from its file : the failure is reported there
    as::TextureCache &textures = (*loader)->textures();
    const auto finish = [&] { // the steps queued, to the end
        while (!p.steps.empty())
        {
            auto step = std::move(p.steps.front());
            p.steps.pop_front();
            if (auto done = step(); !done)
                desyncFailed(p, done.error().message, textures);
        }
    };
    if (p.current != index)
        finish(); // the job being made first : the cache holds the images of one job
    if (job.done)
        return;
    if (p.current != index)
    {
        // Read : by the thread already, or taken from its queue and read here ; being read : waited for.
        bool here = false;
        {
            std::unique_lock lock(p.mutex);
            p.readCv.wait(lock, [&] { return p.readingJob != index; });
            if (const auto found = std::ranges::find(p.pending, index); found != p.pending.end())
            {
                p.pending.erase(found);
                here = true;
            }
            else
                here = std::ranges::find(p.readOrder, index) == p.readOrder.end(); // the thread stopped before it
        }
        if (here)
        {
            p.readJob(job, job.copies);
            const std::lock_guard lock(p.mutex);
            p.readOrder.push_back(index);
            ++p.read;
        }
        std::erase(p.urgent, index);
        if (!job.error.empty())
        {
            job.done = true; // made on arrival, from its file : it fails there with its message
            ++p.jobsMade;
            return;
        }
        queueSteps(p, index, textures);
    }
    finish();
}

std::optional<Game::DesyncDelay> Game::parseDesyncDelay(std::string_view value)
{
    DesyncDelay delay;
    delay.on = true;
    if (value == "never")
    {
        delay.never = true;
        return delay;
    }
    // core::parseDouble et non std::from_chars : les flottants de from_chars manquent dans la libc++ des cibles macOS
    // anciennes (runner macOS Intel de la release, G891).
    const auto number = [](std::string_view text, double &out)
    {
        const std::optional<double> parsed = orosmo::core::parseDouble(text);
        if (!parsed)
            return false;
        out = *parsed;
        return std::isfinite(out) && out >= 0.0;
    };
    if (const std::size_t dots = value.find(".."); dots != std::string_view::npos)
    {
        if (!number(value.substr(0, dots), delay.low) || !number(value.substr(dots + 2), delay.high) || delay.high < delay.low)
            return std::nullopt;
        return delay;
    }
    if (!number(value, delay.low))
        return std::nullopt;
    delay.high = delay.low;
    return delay;
}

std::optional<std::uint64_t> Game::parseDesyncSeed(std::string_view value)
{
    std::uint64_t seed = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), seed);
    if (error != std::errc{} || end != value.data() + value.size() || value.empty())
        return std::nullopt;
    return seed;
}

void Game::readDesyncOptions()
{
    desyncDelay_ = {};
    std::optional<DesyncDelay> delay;
    std::optional<std::uint64_t> seed;
    bool asked = false;
    for (int i = 1; i + 1 < argc_ && argv_ != nullptr; ++i)
    {
        const std::string_view arg = argv_[i] != nullptr ? argv_[i] : "";
        if (arg != "--desync-delay" && arg != "--desync-seed")
            continue;
        asked = true;
        const std::string_view value = argv_[++i] != nullptr ? argv_[i] : "";
        if (arg == "--desync-delay" && !(delay = parseDesyncDelay(value)))
            LOG_WARNING("--desync-delay ", value, ": not a delay (seconds, low..high or never) : ignored");
        if (arg == "--desync-seed" && !(seed = parseDesyncSeed(value)))
            LOG_WARNING("--desync-seed ", value, ": not a whole number : ignored");
    }
    if (!asked)
        return;
    // API-35 : the build of the game (`NDEBUG` where `Game` was made), not the one of the engine nor `setDebugTools(true)`.
    if (build_ == GameBuild::Final)
    {
        LOG_WARNING("--desync-delay, --desync-seed: not in the final build of the game (make release, orosmo build --release), even "
                    "with Game::setDebugTools(true) : refused, ignored");
        return;
    }
    if (!debugToolsEnabled())
    {
        LOG_WARNING("--desync-delay, --desync-seed: the debug tools are off (Game::setDebugTools(false)) : refused, ignored");
        return;
    }
    if (delay)
        desyncDelay_ = *delay;
    if (seed)
        desyncDelay_.seed = *seed;
    if (delay)
        LOG_INFO("--desync-delay: what desyncStart asks arrives ", delay->never ? std::string("never (loadNow only)")
                                                                   : delay->low == delay->high
                                                                       ? std::to_string(delay->low) + " s later"
                                                                       : std::to_string(delay->low) + " to " + std::to_string(delay->high) +
                                                                             " s later (seed " + std::to_string(desyncDelay_.seed) + ")");
}

// ── What a scene takes ───────────────────────────────────────────────────────

orosmo::core::Result<ModelHandle> Game::modelFromData(Scene &owner, const std::shared_ptr<const as::Model> &data)
{
    if (!data)
        return orosmo::core::makeError(orosmo::core::ErrorCode::kInvalidArgument, "no model data");
    if (owner.prepared_)
        if (const auto found = owner.prepared_->ready.find(data.get()); found != owner.prepared_->ready.end() && !found->second.empty())
        {
            const ModelHandle handle = found->second.back();
            found->second.pop_back();
            if (app_->resources().animatedModels.contains(handle))
            {
                ++loads_.fromPreparation;
                return handle;
            }
        }
    return app_->addAnimatedModel(data);
}

orosmo::core::Result<ModelHandle> Game::modelFromFile(Scene &owner, const std::filesystem::path &file)
{
    if (owner.prepared_)
        if (const auto found = owner.prepared_->models.find(file.generic_string()); found != owner.prepared_->models.end())
        {
            const std::size_t before = loads_.fromPreparation;
            auto made = modelFromData(owner, found->second);
            loads_.fromPreparation = before + 1; // read in advance : one thing taken, made in advance or not
            return made;
        }
    ++loads_.fromFiles;
    return app_->loadAnimatedModel(file);
}

orosmo::core::Result<ModelHandle> Game::modelWithLightmapUvs(as::Model data, const std::string &name)
{
    if (!data.skins.empty() || !data.animations.empty())
        LOG_WARNING("model ", name,
                    ": generateLightmapUvs is ignored for an animated model (a skin or an animation) : lightmaps are for static objects");
    else if (auto made = as::generateModelLightmapUvs(data, {}, "model " + name); !made) // primitive refusée : un avertissement
        LOG_WARNING("model ", name, ": generateLightmapUvs: ", made.error().message, " (the model keeps the lightmap UVs it has)");
    return app_->addAnimatedModel(std::move(data));
}

orosmo::core::Result<ModelHandle> Game::modelWithLightmapUvs(Scene &owner, const std::filesystem::path &file)
{
    if (owner.prepared_)
        if (const auto found = owner.prepared_->models.find(file.generic_string()); found != owner.prepared_->models.end() && found->second)
        {
            ++loads_.fromPreparation; // read in advance ; the one made in advance (without these UVs) is not taken
            return modelWithLightmapUvs(as::Model(*found->second), file.generic_string());
        }
    ++loads_.fromFiles;
    auto read = as::loadGltf(file);
    if (!read)
        return std::unexpected(read.error());
    return modelWithLightmapUvs(std::move(*read), file.generic_string());
}

std::shared_ptr<const as::LoadedObject> Game::preparedObject(Scene &owner, const std::string &name)
{
    if (!owner.prepared_ || owner.prepared_->root != assetDirectory() || owner.prepared_->files != toAssets(assetFiles()))
        return nullptr;
    const auto stem = as::assetStem(name);
    const auto found = stem ? owner.prepared_->objects.find(*stem) : owner.prepared_->objects.end();
    if (found == owner.prepared_->objects.end())
        return nullptr;
    ++loads_.fromPreparation;
    return found->second;
}

std::shared_ptr<const as::OpenedGroup> Game::preparedGroup(Scene &owner, const std::string &name)
{
    if (!owner.prepared_ || owner.prepared_->root != assetDirectory() || owner.prepared_->files != toAssets(assetFiles()))
        return nullptr;
    const auto stem = as::assetStem(name);
    const auto found = stem ? owner.prepared_->groups.find(*stem) : owner.prepared_->groups.end();
    if (found == owner.prepared_->groups.end())
        return nullptr;
    ++loads_.fromPreparation;
    return found->second;
}

// ── Work in the background (API-37) ──────────────────────────────────────────
// `Scene::background(work)` : `work` runs on a thread of `detail::Background` (a few, `Game::setBackgroundThreads`) ; its value
// waits in the task, and `then` gets it at the start of a later picture, on the main thread (`Game::deliverBackground`). The code
// of the game (`work`, `then`, `onError`, the value) is dropped on the main thread only, and never kept past the end of its scene
// or a reload of the scenes (rule 13). `inBackground` is `desyncStart` again (`Game::collectFrom`).

namespace detail
{
// What a `Loader` read : a job of the same kind as those of a preparation, made in a scene by `Game::adopt`.
struct LoadedData
{
    ReadJob job;
    std::filesystem::path root; // the folder and the kind of files it was read from : objects and groups are used only there
    as::AssetFiles files = as::AssetFiles::kSources;
};

struct BackgroundTask
{
    enum class State : std::uint8_t
    {
        Queued,   // waits for a thread
        Running,  // `work` runs
        Finished, // `work` returned (or was skipped, cancelled before it started)
        Done,     // handled on the main thread : `then` or `onError` called, or dropped ; its code is gone
    };
    // Set at the call (main thread), read by the thread.
    std::function<std::string(Loader &)> work;
    std::shared_ptr<void> box; // the value of `work` (`WorkBox<T>`)
    Reader reader;             // the folder of the assets, the files, what the device decodes
    std::filesystem::path resources;
    // Main thread.
    std::uint64_t owner = 0; // serial of the scene or monitor that asked
    std::uint64_t frame = 0; // the picture of the call : `then` comes in a later one
    double due = 0.0;        // `--desync-delay` (on the clock of `Game::desyncClock_`)
    std::function<void(void *)> then;
    std::function<void(const std::string &)> onError;
    // Between them.
    std::atomic<State> state{State::Queued};
    std::atomic<bool> cancel{false};
    std::string error; // written by the thread before `Finished`

    // `path` as `Scene::model`, a textured shape and `playMusic` find it : as given if it exists, else among the resources.
    std::filesystem::path resolve(const std::string &path) const
    {
        std::error_code ignored;
        const std::filesystem::path given(path);
        return given.is_absolute() || std::filesystem::exists(given, ignored) ? given : resources / given;
    }
    // The code of the game, dropped (main thread).
    void forget()
    {
        work = {};
        box.reset();
        then = {};
        onError = {};
        state.store(State::Done);
    }
};

class Background
{
  public:
    explicit Background(unsigned threads)
    {
        for (unsigned i = 0; i < threads; ++i)
            workers_.start([this](const StopSignal &) { loop(); }); // `Workers` : the engine is refused on these threads
    }
    Background(const Background &) = delete;
    Background &operator=(const Background &) = delete;
    ~Background()
    {
        {
            const std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_all();
        workers_.stopAll();
    }

    void push(std::shared_ptr<BackgroundTask> task)
    {
        all.push_back(task);
        {
            const std::lock_guard lock(mutex_);
            queue_.push_back(std::move(task));
        }
        wake_.notify_one();
    }
    // `task` no longer runs : taken out of the queue if it waits there, else waited for (`wait`) ; false when it runs and
    // `wait` is false.
    bool settle(BackgroundTask &task, bool wait)
    {
        std::unique_lock lock(mutex_);
        if (task.state.load() == BackgroundTask::State::Queued)
        {
            std::erase_if(queue_, [&task](const std::shared_ptr<BackgroundTask> &queued) { return queued.get() == &task; });
            task.state.store(BackgroundTask::State::Finished);
            return true;
        }
        if (!wait)
            return task.state.load() != BackgroundTask::State::Running;
        finished_.wait(lock, [&task] { return task.state.load() != BackgroundTask::State::Running; });
        return true;
    }

    std::vector<std::shared_ptr<BackgroundTask>> all; // main thread : not handled yet, in the order of the calls

  private:
    void loop()
    {
        for (;;)
        {
            std::shared_ptr<BackgroundTask> task;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                if (stopping_)
                    return;
                task = std::move(queue_.front());
                queue_.pop_front();
                task->state.store(task->cancel.load() ? BackgroundTask::State::Finished : BackgroundTask::State::Running);
            }
            if (task->state.load() == BackgroundTask::State::Running)
            {
                std::string error;
                Loader load(*task);
                // The code of the game may throw : its message becomes the error of the work (the engine itself throws nothing).
                try
                {
                    error = task->work(load);
                }
                catch (const std::exception &thrown)
                {
                    error = std::string("an exception: ") + thrown.what();
                }
                catch (...)
                {
                    error = "an exception (not a std::exception)";
                }
                const std::lock_guard lock(mutex_);
                task->error = std::move(error);
                task->state.store(BackgroundTask::State::Finished);
            }
            finished_.notify_all();
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;     // a work to run, or the end
    std::condition_variable finished_; // a work finished
    std::deque<std::shared_ptr<BackgroundTask>> queue_;
    bool stopping_ = false;
    Workers workers_; // last : its threads stop before the rest goes
};
} // namespace detail

// ── Loaded, Loader, Job ──

namespace
{
const std::string kNothingLoaded = "nothing was read (an empty Loaded)";
const std::string kNoName;
} // namespace

bool Loaded::ok() const noexcept { return data_ && data_->job.error.empty(); }
const std::string &Loaded::error() const noexcept { return !data_ ? kNothingLoaded : data_->job.error; }
const std::string &Loaded::name() const noexcept { return data_ ? data_->job.name : kNoName; }
Preload::Kind Loaded::kind() const noexcept { return data_ ? data_->job.kind : Preload::Kind::Model; }

bool Loader::stopRequested() const noexcept { return task_->cancel.load(); }

Loaded Loader::read(Preload::Kind kind, const std::string &name, int copies)
{
    auto data = std::make_shared<detail::LoadedData>();
    data->root = task_->reader.root;
    data->files = task_->reader.files;
    detail::ReadJob &job = data->job;
    job.kind = kind;
    job.name = name;
    job.copies = copies < 0 ? 0 : copies;
    switch (kind)
    {
        case Preload::Kind::Model:
        case Preload::Kind::Texture:
            job.path = task_->resolve(name);
            job.key = job.path.generic_string();
            break;
        case Preload::Kind::Object:
        case Preload::Kind::Group:
        {
            const auto stem = as::assetStem(name); // a wrong name : `openObject` / `openGroup` say why
            job.key = stem ? *stem : name;
            break;
        }
        case Preload::Kind::Sound:
            job.path = task_->resolve(name);
            job.key = job.path.string(); // as `Game::soundPath`
            break;
    }
    if (name.empty())
        job.error = std::string(kindName(kind)) + ": an empty name";
    else if (stopRequested())
        job.error = std::string(kindName(kind)) + " " + name + ": the work was cancelled";
    else
        task_->reader.readJob(job, job.copies);
    if (!job.error.empty() && !stopRequested())
        LOG_WARNING("background: ", job.error);
    Loaded loaded;
    loaded.data_ = std::move(data);
    return loaded;
}

Loaded Loader::model(const std::string &path, int copies) { return read(Preload::Kind::Model, path, copies); }
Loaded Loader::object(const std::string &name, int copies) { return read(Preload::Kind::Object, name, copies); }
Loaded Loader::group(const std::string &name, int copies) { return read(Preload::Kind::Group, name, copies); }
Loaded Loader::texture(const std::string &path) { return read(Preload::Kind::Texture, path, 1); }
Loaded Loader::sound(const std::string &file) { return read(Preload::Kind::Sound, file, 1); }

void Job::cancel() const
{
    if (task_)
        task_->cancel.store(true);
}

bool Job::done() const noexcept { return !task_ || task_->cancel.load() || task_->state.load() == detail::BackgroundTask::State::Done; }
bool Job::cancelled() const noexcept { return task_ && task_->cancel.load(); }

void Job::setThen(std::function<void(void *)> code) const
{
    if (task_ && !task_->cancel.load() && task_->state.load() != detail::BackgroundTask::State::Done)
        task_->then = std::move(code); // read on the main thread only
}

void Job::setOnError(std::function<void(const std::string &)> code) const
{
    if (task_ && !task_->cancel.load() && task_->state.load() != detail::BackgroundTask::State::Done)
        task_->onError = std::move(code);
}

// ── Asked by a scene ──

void Scene::inBackground(const std::function<void()> &code)
{
    if (!code || !allowedHere("inBackground"))
        return;
    Game &game = *game_;
    if (monitor_ || !started_ || game.scene_.get() != this || game.app_ == nullptr)
    {
        if (!std::exchange(game.inBackgroundSaid_, true))
            LOG_WARNING("inBackground: ",
                        monitor_ ? "a monitor makes what it asks at once (desyncStart and inBackground are for the scene)"
                                 : "the scene has not started (loading) or is stopping : what it asks is made at once",
                        " (said once)");
        code();
        return;
    }
    game.collectFrom(*this, code);
}

Job Scene::startBackground(std::function<std::string(Loader &)> work, std::shared_ptr<void> box)
{
    if (!work || !allowedHere("background"))
        return {};
    Game &game = *game_;
    if (game.app_ == nullptr || link_ == nullptr)
    {
        LOG_WARNING("background: the scene is not playing (call it from start() or later) : nothing is done");
        return {};
    }
    if (!game.background_)
        game.background_ = std::make_shared<detail::Background>(game.backgroundThreads_);
    auto task = std::make_shared<detail::BackgroundTask>();
    task->work = std::move(work);
    task->box = std::move(box);
    task->reader.root = game.assetDirectory();
    task->reader.files = toAssets(game.assetFiles());
    task->reader.caps = game.app_->device().capabilities();
    task->reader.shadows = game.app_->shadows() != nullptr;
    task->resources = game.app_->resourcePath({});
    task->owner = serial_;
    task->frame = game.app_->frameIndex();
    task->due = game.desyncDue(); // API-32 : the debug delay, drawn in the order of the calls
    ++game.loads_.backgroundStarted;
    game.background_->push(task);
    Job job;
    job.task_ = std::move(task);
    return job;
}

bool Scene::takeLoaded(const Loaded &loaded, Preload::Kind kind, const char *call)
{
    if (!loaded.data_)
    {
        game_->fail(std::string(call) + ": " + kNothingLoaded);
        return false;
    }
    detail::LoadedData &data = *loaded.data_;
    if (!data.job.error.empty())
    {
        game_->fail(std::string(call) + ": " + data.job.error);
        return false;
    }
    if (data.job.kind != kind)
    {
        game_->fail(std::string(call) + ": \"" + data.job.name + "\" was read as a " + kindName(data.job.kind) +
                    " (Loader::" + kindName(data.job.kind) + ")");
        return false;
    }
    return game_->adopt(*this, data, call);
}

Entity Scene::object(const Loaded &loaded, const ModelDesc &desc)
{
    // A glTF file read by `Loader::model` makes an object too : `model(loaded)`.
    const Preload::Kind kind = loaded.kind() == Preload::Kind::Model ? Preload::Kind::Model : Preload::Kind::Object;
    if (!allowedHere("object") || !takeLoaded(loaded, kind, "object"))
        return Entity{};
    return kind == Preload::Kind::Model ? model(loaded.name(), desc) : object(loaded.name(), desc);
}

Entity Scene::model(const Loaded &loaded, const ModelDesc &desc)
{
    if (!allowedHere("model") || !takeLoaded(loaded, Preload::Kind::Model, "model"))
        return Entity{};
    return model(loaded.name(), desc);
}

Group Scene::loadGroup(const Loaded &loaded, const Placement &where)
{
    if (!allowedHere("loadGroup") || !takeLoaded(loaded, Preload::Kind::Group, "loadGroup"))
        return {};
    return loadGroup(loaded.name(), where);
}

void Scene::use(const Loaded &loaded)
{
    if (allowedHere("use"))
        (void)takeLoaded(loaded, loaded.kind(), "use");
}

// ── The main thread's part ──

bool Game::adopt(Scene &owner, detail::LoadedData &data, const char *call)
{
    if (app_ == nullptr)
        return false;
    detail::ReadJob &job = data.job;
    const bool file = job.kind == Preload::Kind::Object || job.kind == Preload::Kind::Group;
    if (file && (data.root != assetDirectory() || data.files != toAssets(assetFiles())))
        return true; // read from another folder (`setAssetDirectory` since) : the call reads its file again
    detail::Prepared &made = preparedOf(owner);
    const bool there = (job.kind == Preload::Kind::Model && made.models.contains(job.key)) ||
                       (job.kind == Preload::Kind::Object && made.objects.contains(job.key)) ||
                       (job.kind == Preload::Kind::Group && made.groups.contains(job.key)) ||
                       (job.kind == Preload::Kind::Texture && made.textureFiles.contains(job.key)) ||
                       (job.kind == Preload::Kind::Sound && hasClip(job.path));
    if (there)
        return true; // made here already (this `Loaded`, another, a preparation) : the call finds it
    auto loader = app_->modelLoader();
    if (!loader)
    {
        fail(std::string(call) + ": " + loader.error().message);
        return false;
    }
    as::TextureCache &textures = (*loader)->textures();
    std::deque<std::function<orosmo::core::Result<>()>> steps;
    jobSteps(job, made, textures, steps);
    for (auto &step : steps)
        if (auto done = step(); !done)
        {
            textures.withdrawProvided();
            job.toMake.clear();
            fail(std::string(call) + ": " + done.error().message);
            return false;
        }
    textures.withdrawProvided();
    job.toMake.clear(); // moved into the models made ; the images stay with the `Loaded` (another scene may make it)
    return true;
}

void Game::deliverBackground()
{
    if (!background_ || app_ == nullptr)
        return;
    const std::shared_ptr<detail::Background> keep = background_; // a callback may detach the game
    detail::Background &pool = *keep;
    const std::uint64_t picture = app_->frameIndex();
    const auto alive = [this](std::uint64_t owner)
    {
        return (scene_ && scene_->serial_ == owner) ||
               std::ranges::any_of(monitors_, [owner](const auto &m) { return m->serial_ == owner; });
    };
    std::vector<std::shared_ptr<detail::BackgroundTask>> due;
    for (auto it = pool.all.begin(); it != pool.all.end();)
    {
        detail::BackgroundTask &task = **it;
        if (task.cancel.load() || !alive(task.owner))
        {
            // Cancelled (or its scene gone without `release` : not expected) : dropped once it no longer runs.
            if (!pool.settle(task, false))
            {
                ++it;
                continue;
            }
            ++loads_.backgroundCancelled;
            task.cancel.store(true);
            task.forget();
            it = pool.all.erase(it);
            continue;
        }
        if (task.state.load() != detail::BackgroundTask::State::Finished || picture <= task.frame || desyncClock_ < task.due)
        {
            ++it;
            continue;
        }
        due.push_back(std::move(*it)); // in the order of the calls
        it = pool.all.erase(it);
    }
    for (const std::shared_ptr<detail::BackgroundTask> &task : due)
    {
        if (app_ == nullptr || task->cancel.load() || !alive(task->owner)) // detached, or cancelled by a `then` before it
        {
            ++loads_.backgroundCancelled;
            task->cancel.store(true);
            task->forget();
            continue;
        }
        std::function<void(void *)> then = std::move(task->then);
        std::function<void(const std::string &)> onError = std::move(task->onError);
        const std::shared_ptr<void> box = std::move(task->box);
        const std::string error = task->error;
        task->forget(); // done : `Job::done()` from now on
        if (!error.empty())
        {
            ++loads_.backgroundFailed;
            if (onError)
                onError(error);
            else
                fail("background: " + error + " (Background::onError handles it instead of stopping the game)");
        }
        else
        {
            ++loads_.backgroundDone;
            if (then)
                then(box.get());
        }
    }
}

void Game::dropBackground(std::uint64_t owner, std::span<const std::uint64_t> kept)
{
    const auto dropped = [&](const detail::BackgroundTask &task)
    { return owner == 0 ? std::ranges::find(kept, task.owner) == kept.end() : task.owner == owner; };
    if (!background_)
        return;
    const std::shared_ptr<detail::Background> keep = background_;
    detail::Background &pool = *keep;
    for (const std::shared_ptr<detail::BackgroundTask> &task : pool.all)
        if (dropped(*task))
            task->cancel.store(true); // all told first : their `Loader` calls stop while the first ones are waited for
    for (auto it = pool.all.begin(); it != pool.all.end();)
    {
        detail::BackgroundTask &task = **it;
        if (!dropped(task))
        {
            ++it;
            continue;
        }
        (void)pool.settle(task, true); // its code may use the scene : it ends before the scene goes
        ++loads_.backgroundCancelled;
        task.forget();
        it = pool.all.erase(it);
    }
}

void Game::stopBackground()
{
    dropBackground(0);
    background_.reset(); // the threads stop
}

} // namespace oro
