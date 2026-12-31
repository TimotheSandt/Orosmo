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
// API-41 : layer 0 is the default animation (`setDefaultAnimation`, a loop), layer 1 the plays of `play` (it pauses layer 0 :
// the time of the default animation is kept and it goes on from there at the end, `resumeDefault`), layers 2 and above those of
// `playOn` / `playOver`. Layers 0 and 1 are both the whole body of the engine player (its layer 0, `engineOf`). The rules of
// `playWhile` make plays on layer 1, asked each picture after the `onEnd` (`askRules`) ; then the plays of layer 1 that ended
// are settled (`settleEnded` : the default animation, the rest pose or the last pose, `AnimationEndPose`).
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
        case detail::PlayKind::Body:
            return "play";
        case detail::PlayKind::On:
            return "playOn";
        case detail::PlayKind::Over:
            return "playOver";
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
int asked(const detail::Play &play) { return play.kind == detail::PlayKind::Body ? (play.layer < 0 ? 1 : play.layer) : play.layer; }

// API-41 : the layer of the engine player for a layer of the simple API (1, the plays of `play`, is its whole body, 0).
int engineOf(int layer) { return layer == 1 ? 0 : layer; }

an::PlayOptions looping(float speed = 1.0f)
{
    an::PlayOptions options;
    options.loop = an::LoopMode::kLoop;
    options.speed = speed;
    return options;
}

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
    return onEnd(
        [code = std::move(code)](AnimationEnd why)
        {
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
    // API-41 : 0 is the default animation (`setDefaultAnimation`), 1 the layer of `play`.
    const int lowest = play->kind == detail::PlayKind::Body ? 1 : 2;
    if (layer < lowest)
    {
        LOG_WARNING("Animation::layer: ", callOf(play->kind), " ", play->clip, " goes on layer ", lowest, " or above, not ", layer,
                    layer == 0 ? " (layer 0 is the default animation : setDefaultAnimation ; nothing changed)" : " (nothing changed)");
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
            if (models.own != nullptr && std::ranges::none_of(models.own->model().nodes,
                                                              [&bone](const orosmo::assets::NodeData &node) { return node.name == bone; }))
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
    detail::Play &slot = all.add(id, std::move(next));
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
                    (models.own == nullptr ? std::string("this object is not a model of this scene")
                                           : "AnimatedModel::play: no clip named '" + play.clip + "'"));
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
    const bool whole = body && play.layer < 0; // the whole body : everything else stops, but `keep` (and the default animation)
    const int layer = body ? (play.layer < 0 ? 1 : play.layer) : (play.layer >= 2 ? play.layer : lead->freeLayer(2));
    const int engine = engineOf(layer);
    if (layer == 1)
        if (const auto found = all.defaults.find(keyOf(play.model));
            found != all.defaults.end() && all.body(keyOf(play.model), play.id) == nullptr)
            if (lead->current() == found->second.clip) // API-41 : the default animation showed : paused where it is
                found->second.time = lead->currentTime();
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
    if (auto started = lead->playLayer(engine, play.clip, play.fade, options); !started)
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
    all.each(keyOf(play.model),
             [&](std::uint64_t id, detail::Play &other)
             {
                 if (id >= play.id || other.replacedBy != 0 || other.waiting)
                     return;
                 if (other.placed == layer || (whole && other.placed >= 2 && !contains(play.keep, other.clip)))
                 {
                     other.replacedBy = play.id;
                     other.order = ++all.order;
                 }
             });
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
    if (lead != nullptr && lead->layerClip(engineOf(play.placed)) == play.clip)
    {
        lead->setLayerLoop(engineOf(play.placed), play.options.loop);
        if (auto set = lead->setLayerSpeed(engineOf(play.placed), play.options.speed); !set)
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
    all.each(model,
             [from](std::uint64_t, detail::Play &other)
             {
                 if (other.replacedBy >= from)
                 {
                     other.replacedBy = 0;
                     other.order = 0;
                 }
             });
    const detail::Players models = players(play.model);
    an::AnimatedModel *lead = pick(models, play.clip);
    if (lead == nullptr)
        return;
    if (auto back = lead->setPlayback(play.before); !back)
        LOG_WARNING(call, ": ", back.error().message);
    follow(models, *lead);
    std::vector<std::uint64_t> again;
    all.each(model,
             [&](std::uint64_t id, const detail::Play &other)
             {
                 if (id >= from && !other.waiting && freshPlay(other) && !(drop && id == from))
                     again.push_back(id);
             });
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
    const auto notPlaying = [&]
    {
        if (game_->build() == GameBuild::Debug)
            LOG_INFO("stopAnimation: the model does not play \"", clip, "\" (",
                     animation(entity).empty() ? std::string("nothing") : "\"" + animation(entity) + "\"", ") : nothing done");
        return false;
    };
    const auto named = all.defaults.find(key);
    const bool defaultNamed = !clip.empty() && named != all.defaults.end() && named->second.clip == clip; // API-41 : removed
    if (waitingFor(entity) != nullptr) // API-32 : what is asked of it is made on arrival
    {
        if (defaultNamed)
            all.defaults.erase(named);
        if (all.stopIf(key, [&clip](const detail::Play &p) { return p.waiting && p.replacedBy == 0 && p.clip == clip; }) == 0 &&
            !defaultNamed)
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
    bool resume = false;
    // On whatever layer it plays : a layer to nothing ; the whole body to rest, or (API-41) a play of layer 1 back to the
    // default animation, if there is one and it is not the one named.
    for (const int layer : lead->layers())
        if (lead->layerClip(layer) == clip)
        {
            if (auto done = lead->stopLayer(layer, fadeSeconds); !done)
                LOG_WARNING("stopAnimation " + clip + ": " + done.error().message);
            stopped = true;
        }
    if (lead->current() == clip)
    {
        resume = all.body(key) != nullptr && named != all.defaults.end() && named->second.arrived && !defaultNamed;
        if (!resume)
            if (auto done = lead->stopLayer(0, fadeSeconds); !done)
                LOG_WARNING("stopAnimation " + clip + ": " + done.error().message);
        stopped = true;
    }
    if (defaultNamed) // API-41 : the default animation, named : stopped (above, if it showed) and removed
    {
        all.defaults.erase(named);
        stopped = true;
    }
    if (!stopped)
        return notPlaying();
    follow(models, *lead);
    all.settle(key);
    (void)all.stopIf(key, [&clip](const detail::Play &p) { return p.replacedBy == 0 && p.clip == clip; });
    if (resume)
        (void)resumeDefault(entity, fadeSeconds);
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
    const auto found = all.defaults.find(key);
    if (found != all.defaults.end() && found->second.arrived)
    {
        // API-41 : everything but the default animation, which goes on where it was.
        const bool covered = all.body(key) != nullptr;
        if (!covered && lead->layers().empty())
            return false; // only the default animation plays
        for (const int layer : lead->layers())
            if (auto stopped = lead->stopLayer(layer, fadeSeconds); !stopped)
                LOG_WARNING("stopAnimations: " + stopped.error().message);
        follow(models, *lead);
        all.settle(key);
        (void)all.stopIf(key, [](const detail::Play &) { return true; });
        if (covered)
            (void)resumeDefault(entity, fadeSeconds);
        return true;
    }
    if (lead->current().empty() && lead->layers().empty())
        return false; // nothing played (or already fading to rest)
    if (auto stopped = lead->stop(fadeSeconds); !stopped)
        LOG_WARNING("stopAnimations: " + stopped.error().message);
    follow(models, *lead);
    all.settle(key);
    (void)all.stopIf(key, [](const detail::Play &) { return true; });
    return true;
}

std::string Scene::animation(Entity entity) const
{
    if (!allowedHere("animation"))
        return {};
    if (waitingFor(entity) != nullptr)
    {
        // The last play asked for the whole body (API-41 : layer 1), else the default animation asked.
        const detail::Plays &all = plays();
        for (auto it = all.byId.rbegin(); it != all.byId.rend(); ++it)
            if (keyOf(it->second.model) == keyOf(entity) && it->second.waiting && it->second.replacedBy == 0 && asked(it->second) == 1)
                return it->second.clip;
        const auto found = all.defaults.find(keyOf(entity));
        return found != all.defaults.end() ? found->second.clip : std::string();
    }
    const an::AnimatedModel *lead = leading(players(entity));
    return lead != nullptr ? lead->current() : std::string();
}

std::string Scene::animation(Entity entity, int layer) const
{
    if (!allowedHere("animation") || layer < 0)
        return {};
    detail::Plays &all = plays();
    if (layer == 0) // API-41 : the default animation, even paused under a play
    {
        const auto found = all.defaults.find(keyOf(entity));
        return found != all.defaults.end() ? found->second.clip : std::string();
    }
    if (waitingFor(entity) != nullptr)
    {
        for (auto it = all.byId.rbegin(); it != all.byId.rend(); ++it)
            if (keyOf(it->second.model) == keyOf(entity) && it->second.waiting && it->second.replacedBy == 0 && asked(it->second) == layer)
                return it->second.clip;
        return {};
    }
    const detail::Players models = players(entity);
    if (layer == 1) // API-41 : the whole body, while a play holds it
    {
        const an::AnimatedModel *lead = leading(models);
        return lead != nullptr && all.body(keyOf(entity)) != nullptr ? lead->current() : std::string();
    }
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
    // Those played to their end, in the order of their play. Lot 2 : a layer from 2 then fades out over the fade of its play
    // and is free again. API-41 : the whole body (layer 1) is settled after the rules of `playWhile` (`settleEnded`).
    const auto settled = [&all](std::uint64_t model)
    { return all.defaults.contains(model) || all.endPose(model) == AnimationEndPose::RestPose || all.hasRules(model); };
    std::vector<std::uint64_t> finished;
    for (auto &[id, play] : all.byId)
    {
        if (play.ended || play.waiting || play.options.loop != an::LoopMode::kOnce ||
            (play.placed == 1 && !play.onEnd && !settled(keyOf(play.model))))
            continue;
        const an::AnimatedModel *lead = playingOn(players(play.model), engineOf(play.placed), play.clip);
        if (lead != nullptr && lead->layerFinished(engineOf(play.placed)))
            finished.push_back(id);
    }
    for (const std::uint64_t id : finished)
    {
        detail::Play &play = all.byId.at(id);
        if (play.onEnd)
            ends.emplace_back(std::move(play.onEnd), AnimationEnd::Finished);
        play.onEnd = nullptr;
        play.ended = true;
        if (play.placed == 1)
        {
            all.ended.push_back(id);
            continue;
        }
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

// ── Default animation, end pose (API-41) ─────────────────────────────────────

bool Scene::resumeDefault(Entity entity, float fadeSeconds)
{
    detail::Plays &all = plays();
    const auto found = all.defaults.find(keyOf(entity));
    if (found == all.defaults.end() || !found->second.arrived)
        return false;
    const detail::Default &base = found->second;
    const detail::Players models = players(entity);
    an::AnimatedModel *lead = pick(models, base.clip);
    if (lead == nullptr || lead->clipIndex(base.clip) < 0)
        return false;
    // Where it was, faded from what the whole body shows now (the clip that ends, or one already fading out).
    const an::Playback state = lead->playback();
    an::Playback next = state;
    next.clip = base.clip;
    next.time = base.time;
    next.options = looping();
    if (fadeSeconds > 0.0f && !state.clip.empty())
    {
        next.from = state.clip;
        next.fromTime = state.time;
        next.fromOptions = state.options;
        next.fadeElapsed = 0.0f;
        next.fadeDuration = fadeSeconds;
    }
    else if (!(fadeSeconds > 0.0f))
    {
        next.from.clear();
        next.fadeElapsed = 0.0f;
        next.fadeDuration = 0.0f;
    }
    if (auto set = lead->setPlayback(next); !set)
        LOG_WARNING("animation ", base.clip, ": ", set.error().message);
    follow(models, *lead);
    return true;
}

void Scene::showDefault(Entity entity)
{
    detail::Plays &all = plays();
    const auto found = all.defaults.find(keyOf(entity));
    if (found == all.defaults.end())
        return;
    detail::Default &base = found->second;
    base.time = 0.0f;
    const detail::Players models = players(entity);
    an::AnimatedModel *lead = pick(models, base.clip);
    if (lead == nullptr)
        return;
    an::LayerOptions options;
    options.play = looping();
    if (auto started = lead->playLayer(0, base.clip, base.fade, options); !started)
        LOG_WARNING("setDefaultAnimation ", base.clip, ": ", started.error().message);
    follow(models, *lead);
}

bool Scene::setDefaultAnimation(Entity entity, const std::string &clip, float fadeSeconds)
{
    if (!allowedHere("setDefaultAnimation"))
        return false;
    if (!std::isfinite(fadeSeconds) || fadeSeconds < 0.0f)
    {
        LOG_WARNING("setDefaultAnimation " + clip + ": the fade is negative or not finite (nothing done)");
        return false;
    }
    detail::Plays &all = plays();
    const std::uint64_t key = keyOf(entity);
    const auto found = all.defaults.find(key);
    if (waitingFor(entity) != nullptr) // API-32 : made on arrival, in order with what is asked of it meanwhile
    {
        if (clip.empty())
        {
            const bool had = found != all.defaults.end();
            all.defaults.erase(key);
            return had;
        }
        all.defaults[key] = detail::Default{.clip = clip, .fade = fadeSeconds, .time = 0.0f, .arrived = false};
        (void)later(entity,
                    [entity, clip](Scene &s)
                    {
                        detail::Plays &plays = s.plays();
                        const auto asked = plays.defaults.find(keyOf(entity));
                        if (asked == plays.defaults.end() || asked->second.arrived || asked->second.clip != clip)
                            return; // removed or changed meanwhile
                        const detail::Players models = s.players(entity);
                        if (models.own == nullptr || models.own->clipIndex(clip) < 0)
                        {
                            LOG_WARNING("setDefaultAnimation " + clip + ": " +
                                        (models.own == nullptr ? std::string("this object is not a model of this scene")
                                                               : "no clip named '" + clip + "'"));
                            plays.defaults.erase(asked);
                            return;
                        }
                        asked->second.arrived = true;
                        if (plays.body(keyOf(entity)) == nullptr)
                            s.showDefault(entity);
                    });
        return true;
    }
    const detail::Players models = players(entity);
    if (models.own == nullptr)
    {
        LOG_WARNING("setDefaultAnimation: this object is not a model of this scene");
        return false;
    }
    detail::Play *cover = all.body(key);
    if (clip.empty()) // removed : the model fades to its rest pose if it showed it
    {
        if (found == all.defaults.end())
            return false;
        const std::string old = found->second.clip;
        all.defaults.erase(found);
        if (cover == nullptr)
            if (an::AnimatedModel *lead = pick(models, old); lead != nullptr && lead->current() == old)
            {
                if (auto stopped = lead->stopLayer(0, fadeSeconds); !stopped)
                    LOG_WARNING("setDefaultAnimation: " + stopped.error().message);
                follow(models, *lead);
            }
        return true;
    }
    if (models.own->clipIndex(clip) < 0)
    {
        LOG_WARNING("setDefaultAnimation " + clip + ": no clip named '" + clip + "'");
        return false;
    }
    if (found != all.defaults.end() && found->second.clip == clip && found->second.arrived)
        return true; // the same : nothing changes
    all.defaults[key] = detail::Default{.clip = clip, .fade = fadeSeconds, .time = 0.0f, .arrived = true};
    const auto heldEnd = [&models](const detail::Play &play)
    {
        // Ended, its last pose held : said (`ended`), or not looked at (no `onEnd`, nothing to settle at its end).
        if (play.ended)
            return true;
        const an::AnimatedModel *lead = leading(models);
        return !play.onEnd && play.options.loop == an::LoopMode::kOnce && lead != nullptr && lead->current() == play.clip &&
               lead->finished();
    };
    if (cover != nullptr && heldEnd(*cover))
    {
        // A play of layer 1 ended, its last pose held : the default animation takes its place (its end was said).
        (void)all.byId.erase(cover->id);
        cover = nullptr;
    }
    if (cover == nullptr)
        showDefault(entity);
    return true;
}

std::string Scene::defaultAnimation(Entity entity) const
{
    if (!allowedHere("defaultAnimation"))
        return {};
    const detail::Plays &all = plays();
    const auto found = all.defaults.find(keyOf(entity));
    return found != all.defaults.end() ? found->second.clip : std::string();
}

bool Scene::applyEndPose(Entity object, AnimationEndPose pose)
{
    if (players(object).own == nullptr)
        return false;
    detail::Plays &all = plays();
    if (pose == AnimationEndPose::HoldLastPose)
        all.endPoses.erase(keyOf(object));
    else
        all.endPoses[keyOf(object)] = pose;
    return true;
}

AnimationEndPose Scene::animationEndPoseOf(Entity object) const
{
    if (!allowedHere("animationEndPoseOf"))
        return AnimationEndPose::HoldLastPose;
    return plays().endPose(keyOf(object));
}

void Scene::settleEnded()
{
    detail::Plays &all = plays();
    const std::vector<std::uint64_t> ended = std::move(all.ended);
    all.ended.clear();
    for (const std::uint64_t id : ended)
    {
        const auto found = all.byId.find(id);
        if (found == all.byId.end() || found->second.replacedBy != 0 || !found->second.ended)
            continue; // replaced (another play, a rule) or stopped meanwhile
        const detail::Play play = found->second;
        const std::uint64_t key = keyOf(play.model);
        if (const auto base = all.defaults.find(key); base != all.defaults.end() && base->second.arrived)
        {
            all.byId.erase(found);
            (void)resumeDefault(play.model, play.fade); // the fade of the play that paused it
        }
        else if (all.endPose(key) == AnimationEndPose::RestPose)
        {
            all.byId.erase(found);
            const detail::Players models = players(play.model);
            if (an::AnimatedModel *lead = pick(models, play.clip); lead != nullptr && lead->current() == play.clip)
            {
                if (auto out = lead->stopLayer(0, play.fade); !out)
                    LOG_WARNING("animation ", play.clip, ": ", out.error().message);
                follow(models, *lead);
            }
        }
        // else : its last pose is held (`HoldLastPose`), the play stays the one of layer 1.
    }
}

// ── playWhile (API-41) ───────────────────────────────────────────────────────

Scene *PlayRule::scene(const char *call) const { return id_ != 0 ? model_.scene(call) : nullptr; }

PlayRule::operator bool() const
{
    if (id_ == 0 || model_.link_ == nullptr || model_.link_->scene == nullptr || model_.link_->serial != model_.serial_)
        return false;
    Scene *s = model_.link_->scene;
    return s->allowedHere("PlayRule") && s->plays().rule(id_) != nullptr;
}

PlayRule PlayRule::priority(int priority) const
{
    if (Scene *s = scene("PlayRule::priority"); s != nullptr && s->allowedHere("PlayRule::priority"))
        if (detail::Rule *rule = s->plays().rule(id_))
            rule->priority = priority;
    return *this;
}

PlayRule PlayRule::speed(float speed) const
{
    Scene *s = scene("PlayRule::speed");
    if (s == nullptr || !s->allowedHere("PlayRule::speed"))
        return *this;
    if (!std::isfinite(speed))
    {
        LOG_WARNING("PlayRule::speed: the speed is not finite (nothing changed)");
        return *this;
    }
    detail::Plays &all = s->plays();
    detail::Rule *rule = all.rule(id_);
    if (rule == nullptr)
        return *this;
    rule->speed = speed;
    if (const auto found = all.byId.find(rule->play); found != all.byId.end() && found->second.replacedBy == 0 && found->second.rule == id_)
    {
        found->second.options.speed = speed;
        s->replay(found->second, "PlayRule::speed");
    }
    return *this;
}

void PlayRule::stop() const
{
    if (Scene *s = scene("PlayRule::stop"); s != nullptr && s->allowedHere("PlayRule::stop"))
    {
        detail::Plays &all = s->plays();
        // Its play stays, without a rule : the next picture stops it, or another rule of the model takes it.
        for (auto &[id, play] : all.byId)
            if (play.rule == id_)
                play.rule = 0;
        std::erase_if(all.rules, [this](const detail::Rule &r) { return r.id == id_; });
    }
}

bool PlayRule::playing() const
{
    if (!*this)
        return false;
    detail::Plays &all = model_.link_->scene->plays();
    const detail::Rule *rule = all.rule(id_);
    const auto found = rule != nullptr ? all.byId.find(rule->play) : all.byId.end();
    return found != all.byId.end() && found->second.replacedBy == 0 && found->second.rule == id_;
}

PlayRule Scene::playWhile(Entity entity, const std::string &clip, std::function<bool()> condition, float fadeSeconds)
{
    if (!allowedHere("playWhile"))
        return {};
    if (!std::isfinite(fadeSeconds) || fadeSeconds < 0.0f)
    {
        LOG_WARNING("playWhile " + clip + ": the fade is negative or not finite (nothing done)");
        return {};
    }
    if (!condition)
    {
        LOG_WARNING("playWhile " + clip + ": no condition (nothing done)");
        return {};
    }
    if (waitingFor(entity) == nullptr) // API-32 : waiting, its clip is checked on arrival (asked then)
    {
        const detail::Players models = players(entity);
        if (models.own == nullptr)
        {
            LOG_WARNING("playWhile: this object is not a model of this scene");
            return {};
        }
        if (models.own->clipIndex(clip) < 0)
        {
            LOG_WARNING("playWhile " + clip + ": no clip named '" + clip + "'");
            return {};
        }
    }
    detail::Plays &all = plays();
    detail::Rule rule;
    rule.id = ++all.nextRule;
    rule.model = handle(entity);
    rule.clip = clip;
    rule.condition = std::move(condition);
    rule.fade = fadeSeconds;
    all.rules.push_back(std::move(rule));
    return PlayRule(handle(entity), all.nextRule);
}

bool Scene::askRules(const std::function<bool()> &attached)
{
    detail::Plays &all = plays();
    // The models to look at : those with rules, and those that play the clip of a rule gone (stopped, or a reload).
    std::vector<Entity> models;
    const auto add = [&models](Entity model)
    {
        if (std::ranges::none_of(models, [model](Entity m) { return keyOf(m) == keyOf(model); }))
            models.push_back(model);
    };
    for (const detail::Rule &rule : all.rules)
        add(rule.model);
    for (const auto &[id, play] : all.byId)
        if (play.fromRule && play.replacedBy == 0 && play.placed == 1)
            add(play.model);
    for (const Entity model : models)
    {
        const std::uint64_t key = keyOf(model);
        if (waitingFor(model) != nullptr || !activeOf(model) || animationPaused(model))
            continue; // waiting for its file, inactive (`setActive(false)`), paused, or gone : not asked
        const auto explicitPlay = [&all, key]
        {
            const detail::Play *body = all.body(key);
            return body != nullptr && !body->fromRule && !body->ended;
        };
        if (explicitPlay())
            continue; // a `play` wins while it plays
        // The highest priority first ; between equal ones, the first declared.
        std::vector<std::pair<int, std::uint64_t>> order;
        for (const detail::Rule &rule : all.rules)
            if (keyOf(rule.model) == key)
                order.emplace_back(-rule.priority, rule.id);
        std::ranges::sort(order);
        std::uint64_t winner = 0;
        for (const auto &[priority, id] : order)
        {
            const detail::Rule *rule = all.rule(id);
            if (rule == nullptr)
                continue;                                            // removed by a condition asked before
            const std::function<bool()> condition = rule->condition; // a copy : the code may add or remove rules
            const bool yes = condition();
            if (!attached())
                return false;
            if (yes)
            {
                winner = id;
                break;
            }
        }
        // The conditions may have played, stopped, destroyed : looked at again.
        if (!app().world().alive(model) || explicitPlay())
            continue;
        if (winner != 0 && all.rule(winner) == nullptr)
            winner = 0;
        detail::Play *current = all.body(key);
        if (current != nullptr && !current->fromRule)
            current = nullptr; // a play that ended, its last pose held : a rule may take its place, nothing to stop
        if (winner == 0)
        {
            if (current == nullptr)
                continue;
            // No condition is true : its clip stops, faded over the fade of its rule ; the default animation goes on.
            const detail::Play gone = *current;
            all.byId.erase(gone.id);
            if (!resumeDefault(model, gone.fade))
            {
                const detail::Players held = players(model);
                if (an::AnimatedModel *lead = pick(held, gone.clip); lead != nullptr && lead->current() == gone.clip)
                {
                    if (auto out = lead->stopLayer(0, gone.fade); !out)
                        LOG_WARNING("playWhile ", gone.clip, ": ", out.error().message);
                    follow(held, *lead);
                }
            }
            continue;
        }
        detail::Rule &rule = *all.rule(winner);
        if (current != nullptr && (current->rule == winner || current->clip == rule.clip))
        {
            // The same clip : it goes on (taken by this rule, its speed and fade).
            current->rule = winner;
            current->fade = rule.fade;
            rule.play = current->id;
            if (current->options.speed != rule.speed)
            {
                current->options.speed = rule.speed;
                replay(*current, "playWhile");
            }
            continue;
        }
        // Its clip, in a loop on layer 1 (the other layers go on), faded directly from what the whole body shows.
        detail::Play next;
        next.model = handle(model);
        next.id = ++all.next;
        next.clip = rule.clip;
        next.options = looping(rule.speed);
        next.fade = rule.fade;
        next.kind = detail::PlayKind::Body;
        next.layer = 1;
        next.rule = winner;
        next.fromRule = true;
        const std::uint64_t id = next.id;
        detail::Play &slot = all.add(id, std::move(next));
        if (!makePlay(slot))
        {
            all.byId.erase(id);
            LOG_WARNING("playWhile ", rule.clip, ": the model has no clip of that name (the rule is removed)");
            std::erase_if(all.rules, [winner](const detail::Rule &r) { return r.id == winner; });
            continue;
        }
        rule.play = id;
    }
    return true;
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
    const std::function<bool()> attached = [this, &link] { return link && link->game != nullptr && app_ != nullptr; };
    for (auto &[code, why] : ends)
    {
        if (!attached())
            return false;
        code(why);
    }
    // API-41 : the rules of `playWhile` (after the `onEnd` : a `play` made there wins), then the plays of layer 1 that ended
    // and that no rule took.
    if (!attached() || (scene_ && !scene_->askRules(attached)))
        return false;
    for (std::size_t i = 0; i < monitors_.size(); ++i)
        if (!attached() || !monitors_[i]->askRules(attached))
            return false;
    if (scene_)
        scene_->settleEnded();
    for (const auto &monitor : monitors_)
        monitor->settleEnded();
    return attached();
}

void Game::dropAnimationCallbacks(std::span<const std::uint64_t> kept)
{
    if (scene_)
        scene_->plays().dropCode();
    for (const auto &monitor : monitors_)
        if (std::ranges::find(kept, monitor->serial_) == kept.end())
            monitor->plays().dropCode();
}

} // namespace oro
