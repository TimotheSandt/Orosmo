// API-39 : animation of a model in the simple API. `Scene::play(model, clip, fade)` (once by default) gives an `Animation` set
// by chained calls (`loop`, `speed`, `onEnd`), applied together : in the picture of `play`, each setter makes the play again
// from the state kept at `play` with every setting so far (`Scene::replay`). `stopAnimation` by the name of the clip, `stopAnimations` ;
// `animation`, `animationTime` ; pause. A model has several
// players (its own, those of its levels of detail) : the one that leads is the one drawn now when it has the clip (only drawn
// models advance), else the model's own ; the others take its whole state after every change (`AnimatedModel::setPlayback`,
// fade and pause included), so that a change of level goes on in step (G614).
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

std::uint64_t keyOf(Entity entity) { return (static_cast<std::uint64_t>(entity.generation) << 32) | entity.index; }

an::PlayOptions playedOnce()
{
    an::PlayOptions options;
    options.loop = an::LoopMode::kOnce; // API-39 : once by default, `.loop()` for a loop
    return options;
}

// The player that holds what the model plays now : the one drawn if it plays something (or fades), else the model's own (the
// level drawn has not the clip : it rests while its own keeps the clip), else the one drawn (nothing played).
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

// The player that plays `clip` now (null : none does).
an::AnimatedModel *playing(const detail::Players &players, const std::string &clip)
{
    for (an::AnimatedModel *player : {players.shown, players.own})
        if (player != nullptr && player->current() == clip)
            return player;
    return nullptr;
}

// The others take the state of `lead` : a level without its clip rests.
void follow(const detail::Players &players, const an::AnimatedModel &lead)
{
    const an::Playback state = lead.playback();
    for (an::AnimatedModel *player : players.all)
        if (player != &lead)
            if (auto followed = player->setPlayback(state); !followed)
                LOG_WARNING("animation (level of detail): ", followed.error().message);
}

// Starts `play` on `lead` (the others follow) : cut or fade, a pause lifted.
bool begin(const detail::Players &players, an::AnimatedModel &lead, const detail::Play &play)
{
    lead.setPaused(false);
    auto started = play.fade > 0.0f ? lead.crossFade(play.clip, play.fade, play.options) : lead.play(play.clip, play.options);
    if (!started)
    {
        LOG_WARNING("play " + play.clip + ": " + started.error().message);
        return false;
    }
    follow(players, lead);
    return true;
}

} // namespace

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

// ── Scene ────────────────────────────────────────────────────────────────────

detail::Play *Scene::playOf(const Animation &animation, const char *call)
{
    if (!allowedHere(call))
        return nullptr;
    detail::Plays &all = plays();
    const auto found = all.byModel.find(keyOf(animation.model_));
    if (found != all.byModel.end() && found->second.id == animation.id_)
        return &found->second;
    if (game_->build() == GameBuild::Debug)
        LOG_INFO(call, ": this play of the model was replaced by another play, or stopped : nothing done");
    return nullptr;
}

Animation Scene::play(Entity entity, const std::string &clip, float fadeSeconds)
{
    if (!allowedHere("play"))
        return {};
    if (!std::isfinite(fadeSeconds) || fadeSeconds < 0.0f)
    {
        LOG_WARNING("play " + clip + ": the fade is negative or not finite (nothing done)");
        return {};
    }
    detail::Plays &all = plays();
    const bool waiting = waitingFor(entity) != nullptr;
    if (!waiting)
    {
        const detail::Players models = players(entity);
        if (models.own == nullptr)
        {
            LOG_WARNING("play: this object is not a model of this scene");
            return {};
        }
        if (models.own->clipIndex(clip) < 0)
        {
            LOG_WARNING("play " + clip + ": AnimatedModel::play: no clip named '" + clip + "'");
            return {};
        }
    }
    detail::Play next;
    next.model = handle(entity);
    next.id = ++all.next;
    next.clip = clip;
    next.options = playedOnce();
    next.fade = fadeSeconds;
    next.waiting = waiting;
    const std::uint64_t id = next.id;
    detail::Play &slot = all.byModel[keyOf(entity)];
    all.stopped(slot); // the play it replaces : `Stopped`
    slot = std::move(next);
    if (waiting)
    {
        // API-32 : made when the model arrives, with what the chain set meanwhile.
        (void)later(entity, [entity, id](Scene &s) { (void)s.startPlay(entity, id); });
        return Animation(handle(entity), id);
    }
    if (!startPlay(entity, id))
        return {};
    return Animation(handle(entity), id);
}

bool Scene::startPlay(Entity entity, std::uint64_t id)
{
    detail::Plays &all = plays();
    const auto found = all.byModel.find(keyOf(entity));
    if (found == all.byModel.end() || found->second.id != id)
        return false; // replaced or stopped before the model arrived
    detail::Play &play = found->second;
    play.waiting = false;
    const detail::Players models = players(entity);
    if (models.own == nullptr || models.own->clipIndex(play.clip) < 0)
    {
        LOG_WARNING("play " + play.clip + ": " + (models.own == nullptr ? std::string("this object is not a model of this scene")
                                                                        : "AnimatedModel::play: no clip named '" + play.clip + "'"));
        all.stopped(play);
        all.byModel.erase(found);
        return false;
    }
    // The one drawn leads when it has the clip ; else the model's own, and the level drawn rests.
    an::AnimatedModel &lead = models.shown->clipIndex(play.clip) >= 0 ? *models.shown : *models.own;
    play.before = lead.playback();
    play.frame = app().frameIndex();
    if (begin(models, lead, play))
        return true;
    all.stopped(play);
    all.byModel.erase(found);
    return false;
}

void Scene::replay(detail::Play &play, const char *call)
{
    if (play.waiting)
        return; // everything is made on arrival
    const detail::Players models = players(play.model);
    if (play.frame == app().frameIndex())
    {
        // The picture of `play` : nothing has moved ; made again from what was shown then, with every setting given so far.
        an::AnimatedModel *lead = models.shown != nullptr && models.shown->clipIndex(play.clip) >= 0 ? models.shown : models.own;
        if (lead == nullptr)
            return;
        if (auto back = lead->setPlayback(play.before); !back)
            LOG_WARNING(call, ": ", back.error().message);
        (void)begin(models, *lead, play);
        return;
    }
    // Later : changed where it is (time and fade kept).
    if (an::AnimatedModel *lead = playing(models, play.clip))
    {
        lead->setLoop(play.options.loop);
        if (auto set = lead->setSpeed(play.options.speed); !set)
            LOG_WARNING(call, ": ", set.error().message);
        follow(models, *lead);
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
    const auto found = all.byModel.find(keyOf(entity));
    const auto notPlaying = [&] {
        if (game_->build() == GameBuild::Debug)
            LOG_INFO("stopAnimation: the model does not play \"", clip, "\" (", animation(entity).empty() ? std::string("nothing") : "\"" + animation(entity) + "\"",
                     ") : nothing done");
        return false;
    };
    if (waitingFor(entity) != nullptr) // API-32 : what is asked of it is made on arrival
    {
        if (found == all.byModel.end() || found->second.clip != clip || !found->second.waiting)
            return notPlaying();
        all.stopped(found->second);
        all.byModel.erase(found);
        return true;
    }
    const detail::Players models = players(entity);
    if (models.own == nullptr)
    {
        LOG_WARNING("stopAnimation: this object is not a model of this scene");
        return false;
    }
    an::AnimatedModel *lead = playing(models, clip);
    if (lead == nullptr || clip.empty())
        return notPlaying();
    if (auto stopped = lead->stop(fadeSeconds); !stopped)
        LOG_WARNING("stopAnimation " + clip + ": " + stopped.error().message);
    follow(models, *lead);
    if (found != all.byModel.end())
    {
        all.stopped(found->second);
        all.byModel.erase(found);
    }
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
    if (waitingFor(entity) != nullptr) // API-32 : nothing plays yet ; what was asked is dropped
    {
        const auto found = all.byModel.find(keyOf(entity));
        if (found == all.byModel.end() || !found->second.waiting)
            return false;
        all.stopped(found->second);
        all.byModel.erase(found);
        return true;
    }
    const detail::Players models = players(entity);
    an::AnimatedModel *lead = leading(models);
    if (lead == nullptr)
    {
        LOG_WARNING("stopAnimations: this object is not a model of this scene");
        return false;
    }
    if (lead->current().empty())
        return false; // nothing played (or already fading to rest)
    if (auto stopped = lead->stop(fadeSeconds); !stopped)
        LOG_WARNING("stopAnimations: " + stopped.error().message);
    follow(models, *lead);
    all.forget(keyOf(entity));
    return true;
}

std::string Scene::animation(Entity entity) const
{
    if (!allowedHere("animation"))
        return {};
    if (waitingFor(entity) != nullptr)
    {
        const detail::Plays &all = plays();
        const auto found = all.byModel.find(keyOf(entity));
        return found != all.byModel.end() && found->second.waiting ? found->second.clip : std::string();
    }
    const an::AnimatedModel *lead = leading(players(entity));
    return lead != nullptr ? lead->current() : std::string();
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
    an::AnimatedModel *lead = leading(models);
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
    an::AnimatedModel *lead = leading(models);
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
    for (auto &end : all.stoppedEnds)
        ends.push_back(std::move(end));
    all.stoppedEnds.clear();
    // Those played to their end, in the order of their `play`.
    std::vector<detail::Play *> finished;
    for (auto &[key, play] : all.byModel)
    {
        if (!play.onEnd || play.ended || play.waiting || play.options.loop != an::LoopMode::kOnce)
            continue;
        const an::AnimatedModel *lead = playing(players(play.model), play.clip);
        if (lead != nullptr && lead->finished())
            finished.push_back(&play);
    }
    std::ranges::sort(finished, {}, &detail::Play::id);
    for (detail::Play *play : finished)
    {
        ends.emplace_back(std::move(play->onEnd), AnimationEnd::Finished);
        play->onEnd = nullptr;
        play->ended = true;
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
