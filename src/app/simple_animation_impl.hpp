// API-39 (simple_animation.cpp) : what a scene keeps about the plays of its models (`Scene::play`, `playOn`, `playOver`,
// `oro::Animation`). Inside `Scene::Owned` : it goes with the scene (its `onEnd` are never run once the scene is gone) and moves
// with it at a reload. Lot 2 : a model has several plays at once, one per layer. API-41 : layer 0 is the default animation
// (`Default`, not a `Play` : it has no handle), layer 1 the plays of `play` ; both are the whole body of the engine player (its
// layer 0) ; layers 2 and above are those of the engine. The rules of `playWhile` (`Rule`) make plays on layer 1.
#pragma once

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/app/simple.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oro
{

namespace detail
{

// The players of a model : the one drawn now (only drawn models advance, `SceneRenderSystem::update`), the model's own (it has
// every clip `play` accepts), and every one of them (those two first, then its levels of detail), each once.
struct Players
{
    orosmo::anim::AnimatedModel *shown = nullptr;
    orosmo::anim::AnimatedModel *own = nullptr;
    std::vector<orosmo::anim::AnimatedModel *> all;
};

// The whole state of a model's players : the one drawn (it advances), with the clip of the whole body of the model's own when
// the level drawn has not that clip (it rests while its own keeps it). Lot 2 : the layers of the one drawn (kept by name).
orosmo::anim::Playback stateOf(const orosmo::anim::AnimatedModel &shown, const orosmo::anim::AnimatedModel *own);

enum class PlayKind : std::uint8_t
{
    Body, // `play` : the whole body (layer 0, or the layer of `.layer(n)`)
    On,   // `playOn` : the bones the clip animates (`.bones`), on a layer of its own
    Over, // `playOver` : added over the rest, with a weight
};

// A play of a model, what its `Animation` changes.
struct Play
{
    Entity model{};
    std::uint64_t id = 0; // in this scene, from 1
    std::string clip;
    orosmo::anim::PlayOptions options{};
    float fade = 0.0f;
    PlayKind kind = PlayKind::Body;
    float weight = 1.0f;            // `playOver`
    int layer = -1;                 // asked by `.layer(n)` ; -1 : none (`play` : the whole body ; the others : the smallest free)
    std::vector<std::string> keep;  // `.keep(...)` : clips `play` does not stop
    std::vector<std::string> bones; // `.bones({...})`
    int placed = 0;                 // the layer it plays on (API-41 numbers : 1 the whole body, 2 and above the engine's)
    std::function<void(AnimationEnd)> onEnd;
    bool waiting = false;            // API-32 : the model waits for its file ; made on arrival
    bool ended = false;              // its natural end was said (it may still hold its last pose : layer 0)
    std::uint64_t frame = 0;         // the picture it was made in, and the window of its chain (closed at each delivery of the
    std::uint64_t window = 0;        // ends) : while both still hold, its settings make it again
    orosmo::anim::Playback before{}; // what the model played before it : the chain makes it again from there
    std::uint64_t replacedBy = 0;    // the play that took its place (undone if the chain of that play changes it)
    std::uint64_t order = 0;         // when it was replaced : the order of the `Stopped` ends
    std::uint64_t rule = 0;          // API-41 : made by this rule of `playWhile` (0 : by the game)
    bool fromRule = false;           // made by a rule (kept at a reload, when the rules are dropped : the new rules may take it)
};

// API-41 : the default animation of a model (layer 0).
struct Default
{
    std::string clip;
    float fade = 0.0f;   // its fade in
    float time = 0.0f;   // where it stood when a play covered it : it goes on from there
    bool arrived = true; // false : asked before its model arrived (API-32), made then
};

// API-41 : a rule of `playWhile`.
struct Rule
{
    std::uint64_t id = 0; // in this scene, from 1 ; the order of declaration
    Entity model{};
    std::string clip;
    std::function<bool()> condition; // code of the game : dropped at a reload
    float fade = 0.0f;
    float speed = 1.0f;
    int priority = 0;
    std::uint64_t play = 0; // the play it made, while its clip plays because of it (0 : none)
};

struct Plays
{
    std::map<std::uint64_t, Play> byId; // live plays, and those replaced whose end is not said yet
    // The plays of each model, oldest first (G1467) : a scene of a thousand characters does not look at all of them for each play.
    // Ids of plays already erased from `byId` are dropped the next time the model is looked at.
    std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> idsOf;
    Play &add(std::uint64_t id, Play play)
    {
        idsOf[keyOf(play.model)].push_back(id);
        return byId[id] = std::move(play);
    }
    // `visit(id, play)` for each play of `model`, oldest first ; it must not add nor erase plays.
    template <typename Visit> void each(std::uint64_t model, Visit visit)
    {
        const auto found = idsOf.find(model);
        if (found == idsOf.end())
            return;
        std::erase_if(found->second,
                      [&](std::uint64_t id)
                      {
                          const auto play = byId.find(id);
                          if (play == byId.end())
                              return true;
                          visit(id, play->second);
                          return false;
                      });
        if (found->second.empty())
            idsOf.erase(found);
    }
    std::uint64_t next = 0;
    std::uint64_t window = 1;
    std::uint64_t order = 0;
    // Ends that are not natural (`Stopped`) of plays already gone, said at the next delivery, by `order`.
    std::vector<std::tuple<std::uint64_t, std::function<void(AnimationEnd)>, AnimationEnd>> stoppedEnds;
    // API-41
    std::map<std::uint64_t, Default> defaults;          // by model
    std::map<std::uint64_t, AnimationEndPose> endPoses; // by model ; absent : `HoldLastPose`
    std::vector<Rule> rules;                            // in the order of declaration
    std::uint64_t nextRule = 0;
    std::vector<std::uint64_t> ended; // plays of layer 1 that ended in this picture, settled after the rules

    Rule *rule(std::uint64_t id)
    {
        for (Rule &r : rules)
            if (r.id == id)
                return &r;
        return nullptr;
    }
    bool hasRules(std::uint64_t model) const
    {
        for (const Rule &r : rules)
            if (keyOf(r.model) == model)
                return true;
        return false;
    }
    // The live play of layer 1 of `model` (not waiting, not replaced) ; null : none (its default animation shows, if any).
    Play *body(std::uint64_t model, std::uint64_t except = 0)
    {
        Play *first = nullptr;
        each(model,
             [&](std::uint64_t id, Play &play)
             {
                 if (first == nullptr && id != except && play.placed == 1 && play.replacedBy == 0 && !play.waiting)
                     first = &play;
             });
        return first;
    }
    AnimationEndPose endPose(std::uint64_t model) const
    {
        const auto found = endPoses.find(model);
        return found != endPoses.end() ? found->second : AnimationEndPose::HoldLastPose;
    }

    // `play` is over without reaching its end : its `onEnd` is told `Stopped` ; the caller erases it.
    void stopped(Play &play)
    {
        if (play.onEnd && !play.ended)
            stoppedEnds.emplace_back(++order, std::move(play.onEnd), AnimationEnd::Stopped);
        play.onEnd = nullptr;
        play.ended = true;
    }
    // Every play of `model` (key of the entity) that `which` accepts is stopped and erased ; how many.
    template <typename Which> std::size_t stopIf(std::uint64_t model, Which which)
    {
        std::size_t count = 0;
        for (auto it = byId.begin(); it != byId.end();)
        {
            Play &play = it->second;
            if (keyOf(play.model) == model && which(play))
            {
                if (play.replacedBy != 0) // replaced : its end keeps its place in the order
                {
                    if (play.onEnd && !play.ended)
                        stoppedEnds.emplace_back(play.order, std::move(play.onEnd), AnimationEnd::Stopped);
                    play.onEnd = nullptr;
                }
                else
                    stopped(play);
                it = byId.erase(it);
                ++count;
            }
            else
                ++it;
        }
        return count;
    }
    // The model is gone : its plays are forgotten (said `Stopped`), its default animation, its setting and its rules too.
    void forget(std::uint64_t model)
    {
        (void)stopIf(model, [](const Play &) { return true; });
        idsOf.erase(model);
        defaults.erase(model);
        endPoses.erase(model);
        std::erase_if(rules, [model](const Rule &r) { return keyOf(r.model) == model; });
    }
    // A stop on the model : the chains of its plays no longer make them again (settings change them in place).
    void settle(std::uint64_t model)
    {
        each(model, [](std::uint64_t, Play &play) { play.window = 0; });
    }
    // Reload of the scenes : no code of the old library is kept. API-41 : the rules go (their conditions are code) ; the plays
    // they made stay, without a rule : the rules set again in `reloaded()` take them over (or the next picture stops them).
    void dropCode()
    {
        for (auto &[id, play] : byId)
        {
            play.onEnd = nullptr;
            play.rule = 0;
        }
        stoppedEnds.clear();
        rules.clear();
    }
    static std::uint64_t keyOf(Entity entity) { return (static_cast<std::uint64_t>(entity.generation) << 32) | entity.index; }
};

} // namespace detail
} // namespace oro
