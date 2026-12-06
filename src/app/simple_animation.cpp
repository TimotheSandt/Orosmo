// API-39 : animation of a model in the simple API. `Scene::play(model, clip, fade)` (once by default) gives an `Animation` set
// by chained calls (`loop`, `speed`, `onEnd` ; lot 2 : `layer`, `keep`, `bones`), applied together : in the picture of `play`,
// each setter makes the play again from the state kept at `play` with every setting so far, then the later plays of the model
// in that picture (`Scene::redo`). `stopAnimation` by the name of the clip, `stopAnimations` ; `animation`, `animationTime` ;
// pause. Lot 2 : a model plays one clip per layer (`AnimatedModel::playLayer`) : `play` on the whole body (layer 0, and it stops
// the others but `.keep`), `playOn` on the bones its clip animates, `playOver` added with a weight, each on the smallest free
// layer from 1 unless `.layer(n)`. A model has several players (its own, those of its levels of detail) : the one changed is
// the one drawn when it holds the whole state, else the model's own brought up to date first ; the others take its whole
// state after every change (`AnimatedModel::setPlayback`, fade, pause and layers included), so that a change of level goes on in
// step (G614).
#include <orosmo/app/simple.hpp>

#include "simple_animation_impl.hpp"

#include <orosmo/app/application.hpp>
#include <orosmo/app/render_components.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/scene/world.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace oro
{

namespace an = orosmo::anim;

namespace
{

std::uint64_t keyOf(Entity entity) { return detail::Plays::keyOf(entity); }

an::PlayOptions playedOnce()
{
    an::PlayOptions options;
    options.loop = an::LoopMode::kOnce; // API-39 : once by default, `.loop()` for a loop
    return options;
}

bool contains(const std::vector<std::string> &names, const std::string &name) { return std::ranges::find(names, name) != names.end(); }

const char *callOf(detail::PlayKind kind)
{
    switch (kind)
    {
        case detail::PlayKind::Body: return "play";
        case detail::PlayKind::On: return "playOn";
        case detail::PlayKind::Over: return "playOver";
    }
    return "play";
}

// The player that holds what the model plays now on its whole body : the one drawn if it plays something (or fades), else the
// model's own (the level drawn has not the clip : it rests while its own keeps the clip), else the one drawn (nothing played).
an::AnimatedModel *leading(const detail::Players &players)
{
    if (players.shown == nullptr)
        return nullptr;
    if (!players.shown->current().empty() || players.shown->inTransition())
        return players.shown;
    if (players.own != nullptr && !players.own->current().empty())
        return players.own;
    return players.shown;
}

// The others take the state of `lead` : a level without its clip rests (a layer without its clip is kept, inert).
void follow(const detail::Players &players, const an::AnimatedModel &lead)
{
    const an::Playback state = lead.playback();
    for (an::AnimatedModel *player : players.all)
        if (player != &lead)
            if (auto followed = player->setPlayback(state); !followed)
                LOG_WARNING("animation (level of detail): ", followed.error().message);
}

// The player to change : the one drawn when it holds the whole state (the clip of the whole body that its own keeps) and has
// `clip` (if given) ; else the model's own (it has every clip), brought up to date first with `stateOf`.
an::AnimatedModel *pick(const detail::Players &players, const std::string &clip = {})
{
    an::AnimatedModel *shown = players.shown;
    an::AnimatedModel *own = players.own;
    if (shown == nullptr || own == nullptr || own == shown)
        return shown;
    const bool holdsBase = own->current().empty() || shown->clipIndex(own->current()) >= 0;
    if (holdsBase && (clip.empty() || shown->clipIndex(clip) >= 0))
        return shown;
    if (auto synced = own->setPlayback(detail::stateOf(*shown, own)); !synced)
        LOG_WARNING("animation (level of detail): ", synced.error().message);
    return own;
}

// The player that plays `clip` on `layer` now (null : none does).
const an::AnimatedModel *playingOn(const detail::Players &players, int layer, const std::string &clip)
{
    for (const an::AnimatedModel *player : {players.shown, players.own})
        if (player != nullptr && player->clipIndex(clip) >= 0 && player->layerClip(layer) == clip)
            return player;
    return nullptr;
}

// Where a play asked before its model arrived goes, when it is known then (-1 : the smallest free layer, known on arrival).
int asked(const detail::Play &play) { return play.kind == detail::PlayKind::Body ? std::max(play.layer, 0) : play.layer; }

} // namespace

namespace detail
{

an::Playback stateOf(const an::AnimatedModel &shown, const an::AnimatedModel *own)
{
    an::Playback state = shown.playback();
    if (own == nullptr || own == &shown || own->current().empty() || shown.clipIndex(own->current()) >= 0)
        return state;
    // The level drawn has not the clip of the whole body : it rests, its own keeps it (its time stands still, G832).
    an::Playback base = own->playback();
    base.paused = state.paused;
    base.layers = std::move(state.layers);
    return base;
}

} // namespace detail

// ── Animation ────────────────────────────────────────────────────────────────

Scene *Animation::scene(const char *call) const { return id_ != 0 ? model_.scene(call) : nullptr; }

Animation Animation::loop(bool loop) const
{
    if (Scene *s = scene("Animation::loop"))
        if (detail::Play *play = s->playOf(*this, "Animation::loop"))
        {
            play->options.loop = loop ? an::LoopMode::kLoop : an::LoopMode::kOnce;
            s->replay(*play, "Animation::loop");
        }
    return *this;
}

Animation Animation::speed(float speed) const
{
    if (Scene *s = scene("Animation::speed"))
    {
        if (!std::isfinite(speed))
        {
            LOG_WARNING("Animation::speed: the speed is not finite (nothing changed)");
            return *this;
        }
        if (detail::Play *play = s->playOf(*this, "Animation::speed"))
        {
            play->options.speed = speed;
            s->replay(*play, "Animation::speed");
        }
    }
    return *this;
}

Animation Animation::onEnd(std::function<void()> code) const
{
    if (!code)
        return onEnd(std::function<void(AnimationEnd)>{});
    return onEnd([code = std::move(code)](AnimationEnd why) {
        if (why == AnimationEnd::Finished)
            code();
    });
}

Animation Animation::onEnd(std::function<void(AnimationEnd why)> code) const
{
    if (Scene *s = scene("Animation::onEnd"))
        if (detail::Play *play = s->playOf(*this, "Animation::onEnd"))
            if (!play->ended)
                play->onEnd = std::move(code);
    return *this;
}

Animation Animation::layer(int layer) const
{
    Scene *s = scene("Animation::layer");
    detail::Play *play = s != nullptr ? s->playOf(*this, "Animation::layer") : nullptr;
    if (play == nullptr)
        return *this;
    if (layer < 0 || (layer == 0 && play->kind != detail::PlayKind::Body))
    {
        LOG_WARNING("Animation::layer: ", callOf(play->kind), " ", play->clip, " goes on layer ", play->kind == detail::PlayKind::Body ? "0" : "1",
                    " or above, not ", layer, " (nothing changed)");
        return *this;
    }
    if (play->layer == layer)
        return *this;
    if (!play->waiting && !s->freshPlay(*play))
    {
        if (s->game_->build() == GameBuild::Debug)
            LOG_INFO("Animation::layer: only in the picture of ", callOf(play->kind), " (nothing changed)");
        return *this;
    }
    play->layer = layer;
    s->replay(*play, "Animation::layer");
    return *this;
}

Animation Animation::keepClips(std::vector<std::string> clips) const
{
    Scene *s = scene("Animation::keep");
    detail::Play *play = s != nullptr ? s->playOf(*this, "Animation::keep") : nullptr;
    if (play == nullptr)
        return *this;
    if (play->kind != detail::PlayKind::Body)
    {
        if (s->game_->build() == GameBuild::Debug)
            LOG_INFO("Animation::keep: ", callOf(play->kind), " stops nothing : nothing to keep");
        return *this;
    }
    if (!play->waiting && !s->freshPlay(*play))
    {
        if (s->game_->build() == GameBuild::Debug)
            LOG_INFO("Animation::keep: only in the picture of play (nothing changed)");
        return *this;
    }
    for (std::string &clip : clips)
        if (!contains(play->keep, clip))
            play->keep.push_back(std::move(clip));
    s->replay(*play, "Animation::keep");
    return *this;
}

Animation Animation::bones(std::vector<std::string> bones) const
{
    Scene *s = scene("Animation::bones");
    detail::Play *play = s != nullptr ? s->playOf(*this, "Animation::bones") : nullptr;
    if (play == nullptr)
        return *this;
    if (play->kind == detail::PlayKind::Body)
    {
        LOG_WARNING("Animation::bones: play ", play->clip, " moves the whole body (playOn or playOver for some bones ; nothing changed)");
        return *this;
    }
    if (!play->waiting && !s->freshPlay(*play))
    {
        if (s->game_->build() == GameBuild::Debug)
            LOG_INFO("Animation::bones: only in the picture of ", callOf(play->kind), " (nothing changed)");
        return *this;
    }
    if (!play->waiting)
    {
        // A bone the model has not : the play is undone (as a clip it has not), false.
        const detail::Players models = s->players(play->model);
        for (const std::string &bone : bones)
            if (models.own != nullptr &&
                std::ranges::none_of(models.own->model().nodes, [&bone](const orosmo::assets::NodeData &node) { return node.name == bone; }))
            {
                LOG_WARNING(callOf(play->kind), " ", play->clip, ": Animation::bones: no bone named '", bone, "' (the play is undone)");
                s->redo(*play, true, "Animation::bones");
                return {};
            }
    }
    play->bones = std::move(bones);
    s->replay(*play, "Animation::bones");
    return *this;
}

// ── Scene ────────────────────────────────────────────────────────────────────

detail::Play *Scene::playOf(const Animation &animation, const char *call)
{
    if (!allowedHere(call))
        return nullptr;
    detail::Plays &all = plays();
    const auto found = all.byId.find(animation.id_);
    if (found != all.byId.end() && found->second.replacedBy == 0 && keyOf(found->second.model) == keyOf(animation.model_))
        return &found->second;
    if (game_->build() == GameBuild::Debug)
        LOG_INFO(call, ": this play of the model was replaced by another play, or stopped : nothing done");
    return nullptr;
}

bool Scene::freshPlay(const detail::Play &play) { return play.frame == app().frameIndex() && play.window == plays().window; }

Animation Scene::play(Entity entity, const std::string &clip, float fadeSeconds)
{
    return startPlay(entity, clip, fadeSeconds, detail::PlayKind::Body, 1.0f, "play");
}

Animation Scene::playOn(Entity entity, const std::string &clip, float fadeSeconds)
{
    return startPlay(entity, clip, fadeSeconds, detail::PlayKind::On, 1.0f, "playOn");
}

Animation Scene::playOver(Entity entity, const std::string &clip, float weight, float fadeSeconds)
{
    if (!std::isfinite(weight) || weight < 0.0f)
    {
        if (allowedHere("playOver"))
            LOG_WARNING("playOver " + clip + ": the weight is negative or not finite (nothing done)");
        return {};
    }
    return startPlay(entity, clip, fadeSeconds, detail::PlayKind::Over, weight, "playOver");
}

Animation Scene::startPlay(Entity entity, const std::string &clip, float fadeSeconds, detail::PlayKind kind, float weight, const char *call)
{
    if (!allowedHere(call))
        return {};
    if (!std::isfinite(fadeSeconds) || fadeSeconds < 0.0f)
    {
        LOG_WARNING(std::string(call) + " " + clip + ": the fade is negative or not finite (nothing done)");
        return {};
    }
    detail::Plays &all = plays();
    const bool waiting = waitingFor(entity) != nullptr;
    if (!waiting)
    {
        const detail::Players models = players(entity);
        if (models.own == nullptr)
        {
            LOG_WARNING(std::string(call) + ": this object is not a model of this scene");
            return {};
        }
        if (models.own->clipIndex(clip) < 0)
        {
            LOG_WARNING(std::string(call) + " " + clip + ": AnimatedModel::play: no clip named '" + clip + "'");
            return {};
        }
    }
    detail::Play next;
    next.model = handle(entity);
    next.id = ++all.next;
    next.clip = clip;
    next.options = playedOnce();
    next.fade = fadeSeconds;
    next.kind = kind;
    next.weight = weight;
    next.waiting = waiting;
    const std::uint64_t id = next.id;
    detail::Play &slot = all.byId[id] = std::move(next);
    if (waiting)
    {
        // API-32 : made when the model arrives, with what the chain set meanwhile.
        (void)later(entity, [entity, id](Scene &s) { s.arrive(entity, id); });
        return Animation(handle(entity), id);
    }
    if (!makePlay(slot))
    {
        all.byId.erase(id);
        return {};
    }
    return Animation(handle(entity), id);
}

void Scene::arrive(Entity entity, std::uint64_t id)
{
    detail::Plays &all = plays();
    const auto found = all.byId.find(id);
    if (found == all.byId.end() || found->second.replacedBy != 0)
        return; // stopped before the model arrived
    detail::Play &play = found->second;
    play.waiting = false;
    // A later play asked before the arrival takes its place : it is not made (as if replaced at once).
    for (const auto &[otherId, other] : all.byId)
    {
        if (otherId <= id || !other.waiting || other.replacedBy != 0 || keyOf(other.model) != keyOf(play.model))
            continue;
        const bool whole = other.kind == detail::PlayKind::Body && other.layer < 0 && !contains(other.keep, play.clip);
        if (whole || (asked(play) >= 0 && asked(play) == asked(other)))
        {
            play.replacedBy = otherId;
            play.order = ++all.order;
            return;
        }
    }
    const detail::Players models = players(entity);
    if (models.own == nullptr || models.own->clipIndex(play.clip) < 0)
    {
        LOG_WARNING(std::string(callOf(play.kind)) + " " + play.clip + ": " +
                    (models.own == nullptr ? std::string("this object is not a model of this scene") : "AnimatedModel::play: no clip named '" + play.clip + "'"));
        all.stopped(play);
        all.byId.erase(found);
        return;
    }
    if (!makePlay(play))
    {
        all.stopped(play);
        all.byId.erase(found);
    }
}

bool Scene::makePlay(detail::Play &play)
{
    detail::Plays &all = plays();
    const detail::Players models = players(play.model);
    if (models.own == nullptr || models.own->clipIndex(play.clip) < 0)
        return false;
    an::AnimatedModel *lead = pick(models, play.clip);
    play.before = lead->playback();
    play.frame = app().frameIndex();
    play.window = all.window;
    const bool body = play.kind == detail::PlayKind::Body;
    const bool whole = body && play.layer < 0; // the whole body : everything else stops, but `keep`
    const int layer = body ? std::max(play.layer, 0) : (play.layer >= 1 ? play.layer : lead->freeLayer());
    an::LayerOptions options;
    options.play = play.options;
    if (!body)
    {
        options.bones = an::LayerBones::kAnimated;
        options.only = play.bones;
        if (play.kind == detail::PlayKind::Over)
        {
            options.blend = an::LayerBlend::kAdditive;
            options.weight = play.weight;
        }
    }
    lead->setPaused(false); // a play lifts a pause
    if (whole)
        for (const int other : lead->layers())
            if (!contains(play.keep, lead->layerClip(other)))
                if (auto stopped = lead->stopLayer(other, play.fade); !stopped)
                    LOG_WARNING(callOf(play.kind), " ", play.clip, ": ", stopped.error().message);
    if (auto started = lead->playLayer(layer, play.clip, play.fade, options); !started)
    {
        LOG_WARNING(std::string(callOf(play.kind)) + " " + play.clip + ": " + started.error().message);
        if (auto back = lead->setPlayback(play.before); !back)
            LOG_WARNING(callOf(play.kind), ": ", back.error().message);
        follow(models, *lead);
        return false;
    }
    follow(models, *lead);
    play.placed = layer;
    // The earlier plays of the model it takes the place of : said `Stopped` at the next delivery (unless its chain changes it).
    for (auto &[id, other] : all.byId)
    {
        if (id >= play.id || other.replacedBy != 0 || other.waiting || keyOf(other.model) != keyOf(play.model))
            continue;
        if (other.placed == layer || (whole && other.placed >= 1 && !contains(play.keep, other.clip)))
        {
            other.replacedBy = play.id;
            other.order = ++all.order;
        }
    }
    return true;
}

void Scene::replay(detail::Play &play, const char *call)
{
    if (play.waiting)
        return; // everything is made on arrival
    if (freshPlay(play))
    {
        // The picture of the play : nothing has moved ; made again from what was shown then, with every setting given so far.
        redo(play, false, call);
        return;
    }
    // Later : changed where it is (time and fade kept).
    const detail::Players models = players(play.model);
    an::AnimatedModel *lead = pick(models, play.clip);
    if (lead != nullptr && lead->layerClip(play.placed) == play.clip)
    {
        lead->setLayerLoop(play.placed, play.options.loop);
        if (auto set = lead->setLayerSpeed(play.placed, play.options.speed); !set)
            LOG_WARNING(call, ": ", set.error().message);
        follow(models, *lead);
    }
}

void Scene::redo(detail::Play &play, bool drop, const char *call)
{
    detail::Plays &all = plays();
    const std::uint64_t model = keyOf(play.model);
    const std::uint64_t from = play.id;
    // What this play and the later ones of its picture did to the others is undone ; the model shows what it showed before it.
    for (auto &[id, other] : all.byId)
        if (keyOf(other.model) == model && other.replacedBy >= from)
        {
            other.replacedBy = 0;
            other.order = 0;
        }
    const detail::Players models = players(play.model);
    an::AnimatedModel *lead = pick(models, play.clip);
    if (lead == nullptr)
        return;
    if (auto back = lead->setPlayback(play.before); !back)
        LOG_WARNING(call, ": ", back.error().message);
    follow(models, *lead);
    std::vector<std::uint64_t> again;
    for (const auto &[id, other] : all.byId)
        if (id >= from && keyOf(other.model) == model && !other.waiting && freshPlay(other) && !(drop && id == from))
            again.push_back(id);
    if (drop)
    {
        all.stopped(play);
        all.byId.erase(from);
    }
    for (const std::uint64_t id : again) // in the order of the plays (`byId` is sorted)
    {
        const auto found = all.byId.find(id);
        if (found != all.byId.end() && found->second.replacedBy == 0 && !makePlay(found->second))
        {
            all.stopped(found->second);
            all.byId.erase(found);
        }
    }
}

bool Scene::stopAnimation(Entity entity, const std::string &clip, float fadeSeconds)
{
    if (!allowedHere("stopAnimation"))
        return false;
    if (!std::isfinite(fadeSeconds) || fadeSeconds < 0.0f)
    {
        LOG_WARNING("stopAnimation: the fade is negative or not finite (nothing done)");
        return false;
    }
    detail::Plays &all = plays();
    const std::uint64_t key = keyOf(entity);
    const auto notPlaying = [&] {
        if (game_->build() == GameBuild::Debug)
            LOG_INFO("stopAnimation: the model does not play \"", clip, "\" (", animation(entity).empty() ? std::string("nothing") : "\"" + animation(entity) + "\"",
                     ") : nothing done");
        return false;
    };
    if (waitingFor(entity) != nullptr) // API-32 : what is asked of it is made on arrival
    {
        if (all.stopIf(key, [&clip](const detail::Play &p) { return p.waiting && p.replacedBy == 0 && p.clip == clip; }) == 0)
            return notPlaying();
        return true;
    }
    const detail::Players models = players(entity);
    if (models.own == nullptr)
    {
        LOG_WARNING("stopAnimation: this object is not a model of this scene");
        return false;
    }
    if (clip.empty())
        return notPlaying();
    an::AnimatedModel *lead = pick(models, clip);
    bool stopped = false;
    // On whatever layer it plays : the whole body to rest, a layer to nothing.
    std::vector<int> layers = lead->layers();
    layers.insert(layers.begin(), 0);
    for (const int layer : layers)
        if (lead->layerClip(layer) == clip)
        {
            if (auto done = lead->stopLayer(layer, fadeSeconds); !done)
                LOG_WARNING("stopAnimation " + clip + ": " + done.error().message);
            stopped = true;
        }
    if (!stopped)
        return notPlaying();
    follow(models, *lead);
    all.settle(key);
    (void)all.stopIf(key, [&clip](const detail::Play &p) { return p.replacedBy == 0 && p.clip == clip; });
    return true;
}

bool Scene::stopAnimations(Entity entity, float fadeSeconds)
{
    if (!allowedHere("stopAnimations"))
        return false;
    if (!std::isfinite(fadeSeconds) || fadeSeconds < 0.0f)
    {
        LOG_WARNING("stopAnimations: the fade is negative or not finite (nothing done)");
        return false;
    }
    detail::Plays &all = plays();
    const std::uint64_t key = keyOf(entity);
    if (waitingFor(entity) != nullptr) // API-32 : nothing plays yet ; what was asked is dropped
        return all.stopIf(key, [](const detail::Play &p) { return p.waiting; }) > 0;
    const detail::Players models = players(entity);
    an::AnimatedModel *lead = pick(models);
    if (lead == nullptr)
    {
        LOG_WARNING("stopAnimations: this object is not a model of this scene");
        return false;
    }
    if (lead->current().empty() && lead->layers().empty())
        return false; // nothing played (or already fading to rest)
    if (auto stopped = lead->stop(fadeSeconds); !stopped)
        LOG_WARNING("stopAnimations: " + stopped.error().message);
    follow(models, *lead);
    all.settle(key);
    all.forget(key);
    return true;
}

std::string Scene::animation(Entity entity) const
{
    if (!allowedHere("animation"))
        return {};
    if (waitingFor(entity) != nullptr)
    {
        // The last play asked for the whole body.
        const detail::Plays &all = plays();
        for (auto it = all.byId.rbegin(); it != all.byId.rend(); ++it)
            if (keyOf(it->second.model) == keyOf(entity) && it->second.waiting && it->second.replacedBy == 0 && it->second.kind == detail::PlayKind::Body &&
                it->second.layer <= 0)
                return it->second.clip;
        return {};
    }
    const an::AnimatedModel *lead = leading(players(entity));
    return lead != nullptr ? lead->current() : std::string();
}

std::string Scene::animation(Entity entity, int layer) const
{
    if (layer == 0)
        return animation(entity);
    if (!allowedHere("animation") || layer < 0)
        return {};
    if (waitingFor(entity) != nullptr)
    {
        const detail::Plays &all = plays();
        for (auto it = all.byId.rbegin(); it != all.byId.rend(); ++it)
            if (keyOf(it->second.model) == keyOf(entity) && it->second.waiting && it->second.replacedBy == 0 && asked(it->second) == layer)
                return it->second.clip;
        return {};
    }
    const detail::Players models = players(entity);
    return models.shown != nullptr ? models.shown->layerClip(layer) : std::string(); // layers are kept by name on every level
}

float Scene::animationTime(Entity entity) const
{
    if (!allowedHere("animationTime") || waitingFor(entity) != nullptr)
        return 0.0f;
    const an::AnimatedModel *lead = leading(players(entity));
    return lead != nullptr && !lead->current().empty() ? lead->currentTime() : 0.0f;
}

void Scene::pauseAnimation(Entity entity)
{
    if (!allowedHere("pauseAnimation"))
        return;
    if (later(entity, [entity](Scene &s) { s.pauseAnimation(entity); }))
        return; // API-32 : on arrival
    const detail::Players models = players(entity);
    an::AnimatedModel *lead = pick(models);
    if (lead == nullptr)
    {
        LOG_WARNING("pauseAnimation: this object is not a model of this scene");
        return;
    }
    lead->setPaused(true);
    follow(models, *lead);
}

void Scene::resumeAnimation(Entity entity)
{
    if (!allowedHere("resumeAnimation"))
        return;
    if (later(entity, [entity](Scene &s) { s.resumeAnimation(entity); }))
        return;
    const detail::Players models = players(entity);
    an::AnimatedModel *lead = pick(models);
    if (lead == nullptr)
    {
        LOG_WARNING("resumeAnimation: this object is not a model of this scene");
        return;
    }
    lead->setPaused(false);
    follow(models, *lead);
}

bool Scene::animationPaused(Entity entity) const
{
    if (!allowedHere("animationPaused") || waitingFor(entity) != nullptr)
        return false;
    const an::AnimatedModel *lead = leading(players(entity));
    return lead != nullptr && lead->paused();
}

void Scene::collectAnimationEnds(std::vector<std::pair<std::function<void(AnimationEnd)>, AnimationEnd>> &ends)
{
    detail::Plays &all = plays();
    ++all.window; // the chains of the plays made so far are over : later, their settings change them in place
    // Ends that are not natural : those stopped, and those replaced, in the order it happened.
    auto stopped = std::move(all.stoppedEnds);
    all.stoppedEnds.clear();
    for (auto it = all.byId.begin(); it != all.byId.end();)
    {
        detail::Play &play = it->second;
        if (play.replacedBy == 0)
        {
            ++it;
            continue;
        }
        if (play.onEnd && !play.ended)
            stopped.emplace_back(play.order, std::move(play.onEnd), AnimationEnd::Stopped);
        it = all.byId.erase(it);
    }
    std::ranges::stable_sort(stopped, {}, [](const auto &end) { return std::get<0>(end); });
    for (auto &[order, code, why] : stopped)
        ends.emplace_back(std::move(code), why);
    // Those played to their end, in the order of their play. Lot 2 : a layer from 1 then fades out over the fade of its play
    // and is free again (the whole body holds its last pose).
    std::vector<std::uint64_t> finished;
    for (auto &[id, play] : all.byId)
    {
        if (play.ended || play.waiting || play.options.loop != an::LoopMode::kOnce || (play.placed == 0 && !play.onEnd))
            continue;
        const an::AnimatedModel *lead = playingOn(players(play.model), play.placed, play.clip);
        if (lead != nullptr && lead->layerFinished(play.placed))
            finished.push_back(id);
    }
    for (const std::uint64_t id : finished)
    {
        detail::Play &play = all.byId.at(id);
        if (play.onEnd)
            ends.emplace_back(std::move(play.onEnd), AnimationEnd::Finished);
        play.onEnd = nullptr;
        play.ended = true;
        if (play.placed == 0)
            continue;
        const detail::Players models = players(play.model);
        if (an::AnimatedModel *lead = pick(models, play.clip); lead != nullptr && lead->layerClip(play.placed) == play.clip)
        {
            if (auto out = lead->stopLayer(play.placed, play.fade); !out)
                LOG_WARNING("animation ", play.clip, ": ", out.error().message);
            follow(models, *lead);
        }
        all.byId.erase(id);
    }
}

// ── Game ─────────────────────────────────────────────────────────────────────

bool Game::endAnimations()
{
    std::vector<std::pair<std::function<void(AnimationEnd)>, AnimationEnd>> ends;
    if (scene_)
        scene_->collectAnimationEnds(ends);
    for (const auto &monitor : monitors_)
        monitor->collectAnimationEnds(ends);
    // Held here : the code may play, stop, destroy, change the scene (made at the next picture) or detach the game.
    const std::shared_ptr<Link> link = link_.lock();
    for (auto &[code, why] : ends)
    {
        if (!link || link->game == nullptr || app_ == nullptr)
            return false;
        code(why);
    }
    return link && link->game != nullptr && app_ != nullptr;
}

void Game::dropAnimationCallbacks()
{
    if (scene_)
        scene_->plays().dropCode();
    for (const auto &monitor : monitors_)
        monitor->plays().dropCode();
}

} // namespace oro
