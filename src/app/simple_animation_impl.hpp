// API-39 (simple_animation.cpp) : what a scene keeps about the plays of its models (`Scene::play`, `oro::Animation`). Inside
// `Scene::Owned` : it goes with the scene (its `onEnd` are never run once the scene is gone) and moves with it at a reload.
#pragma once

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/app/simple.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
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

// The last `play` of a model, what its `Animation` changes.
struct Play
{
    Entity model{};
    std::uint64_t id = 0; // in this scene, from 1
    std::string clip;
    orosmo::anim::PlayOptions options{};
    float fade = 0.0f;
    std::function<void(AnimationEnd)> onEnd;
    bool waiting = false;            // API-32 : the model waits for its file ; started on arrival
    bool ended = false;              // over : its end was said (or nothing is left to say)
    std::uint64_t frame = 0;         // the picture it started in : `fade` may still be set
    orosmo::anim::Playback before{}; // what the leading player played then : a `fade` set by the chain starts from it
};

struct Plays
{
    std::map<std::uint64_t, Play> byModel; // by entity
    std::uint64_t next = 0;
    // Ends that are not natural (`Stopped`), said at the next delivery, in their order.
    std::vector<std::pair<std::function<void(AnimationEnd)>, AnimationEnd>> stoppedEnds;

    // `play` is over without reaching its end : its `onEnd` is told `Stopped`.
    void stopped(Play &play)
    {
        if (play.onEnd && !play.ended)
            stoppedEnds.emplace_back(std::move(play.onEnd), AnimationEnd::Stopped);
        play.onEnd = nullptr;
        play.ended = true;
    }
    // The model is gone : its play is forgotten (said `Stopped`).
    void forget(std::uint64_t key)
    {
        if (const auto found = byModel.find(key); found != byModel.end())
        {
            stopped(found->second);
            byModel.erase(found);
        }
    }
    // Reload of the scenes : no code of the old library is kept.
    void dropCode()
    {
        for (auto &[key, play] : byModel)
            play.onEnd = nullptr;
        stoppedEnds.clear();
    }
};

} // namespace detail
} // namespace oro
