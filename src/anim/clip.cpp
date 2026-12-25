#include "orosmo/anim/clip.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

namespace orosmo::anim
{

using core::ErrorCode;
using core::makeError;

namespace
{

core::Vec3 vec3At(const std::vector<float> &v, std::size_t i) { return {v[i], v[i + 1], v[i + 2]}; }
core::Quat quatAt(const std::vector<float> &v, std::size_t i) { return {v[i + 3], v[i], v[i + 1], v[i + 2]}; } // glTF : x, y, z, w

template <typename T> T hermite(const T &v0, const T &out0, const T &in1, const T &v1, float t, float dt)
{
    const float t2 = t * t;
    const float t3 = t2 * t;
    return (2.0f * t3 - 3.0f * t2 + 1.0f) * v0 + (t3 - 2.0f * t2 + t) * dt * out0 + (-2.0f * t3 + 3.0f * t2) * v1 + (t3 - t2) * dt * in1;
}

// Valeur d'une piste (3 ou 4 composantes) au temps `time`.
template <typename T, typename Read, typename Lerp> T evaluate(const assets::AnimationChannel &ch, float time, Read read, Lerp lerp)
{
    const std::size_t keys = ch.times.size();
    const std::size_t n = ch.componentCount;
    const bool cubic = ch.interpolation == assets::Interpolation::kCubicSpline;
    // Valeur de la clé k (en cubique : groupe du milieu, après la tangente d'entrée).
    auto value = [&](std::size_t k) { return read(ch.values, cubic ? (k * 3 + 1) * n : k * n); };
    if (keys == 1 || time <= ch.times.front())
    {
        return value(0);
    }
    if (time >= ch.times.back())
    {
        return value(keys - 1);
    }
    const auto upper = std::upper_bound(ch.times.begin(), ch.times.end(), time);
    const std::size_t k1 = static_cast<std::size_t>(upper - ch.times.begin());
    const std::size_t k0 = k1 - 1;
    const float dt = ch.times[k1] - ch.times[k0];
    const float t = dt > 0.0f ? (time - ch.times[k0]) / dt : 0.0f;
    switch (ch.interpolation)
    {
        case assets::Interpolation::kStep:
            return value(k0);
        case assets::Interpolation::kLinear:
            return lerp(value(k0), value(k1), t);
        case assets::Interpolation::kCubicSpline:
        {
            const T out0 = read(ch.values, (k0 * 3 + 2) * n);
            const T in1 = read(ch.values, (k1 * 3) * n);
            return hermite(value(k0), out0, in1, value(k1), t, dt);
        }
    }
    return value(k0);
}

} // namespace

core::Result<Clip> Clip::fromModel(const assets::Model &model, std::size_t animation)
{
    if (animation >= model.animations.size())
    {
        return makeError(ErrorCode::kOutOfRange, "Clip::fromModel: animation " + std::to_string(animation) + " does not exist");
    }
    return fromData(model.animations[animation], model.nodes.size());
}

core::Result<Clip> Clip::fromData(assets::AnimationData data, std::size_t nodeCount)
{
    for (const assets::AnimationChannel &ch : data.channels)
    {
        if (ch.path == assets::AnimationPath::kWeights)
        {
            continue;
        }
        const std::size_t expected = ch.path == assets::AnimationPath::kRotation ? 4 : 3;
        const std::size_t groups = ch.interpolation == assets::Interpolation::kCubicSpline ? 3 : 1;
        if (ch.node < 0 || static_cast<std::size_t>(ch.node) >= nodeCount || ch.times.empty() || ch.componentCount != expected ||
            ch.values.size() != ch.times.size() * groups * expected || !std::is_sorted(ch.times.begin(), ch.times.end()))
        {
            return makeError(ErrorCode::kParse,
                             "Clip: animation '" + data.name + "' has a channel with a bad node, key count or component count");
        }
        data.duration = std::max(data.duration, ch.times.back());
    }
    Clip clip;
    clip.data_ = std::move(data);
    clip.nodeCount_ = nodeCount;
    return clip;
}

core::Result<Clip> Clip::remapped(std::span<const int> nodes, std::size_t nodeCount) const
{
    if (nodes.size() != nodeCount_)
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "Clip::remapped: expected " + std::to_string(nodeCount_) + " nodes, got " + std::to_string(nodes.size()));
    }
    assets::AnimationData data;
    data.name = data_.name;
    data.duration = data_.duration; // la durée du clip, même si ses dernières clés visaient un os retiré
    for (const assets::AnimationChannel &ch : data_.channels)
    {
        // Une piste `kWeights` n'est pas validée par `fromData` (ignorée, ANIM-05) : son nœud peut être hors limites.
        if (ch.node < 0 || static_cast<std::size_t>(ch.node) >= nodes.size())
        {
            continue;
        }
        const int to = nodes[static_cast<std::size_t>(ch.node)];
        if (to < 0)
        {
            continue;
        }
        if (static_cast<std::size_t>(to) >= nodeCount)
        {
            return makeError(ErrorCode::kInvalidArgument,
                             "Clip::remapped: node " + std::to_string(to) + " of " + std::to_string(nodeCount));
        }
        assets::AnimationChannel moved = ch;
        moved.node = to;
        data.channels.push_back(std::move(moved));
    }
    auto out = fromData(std::move(data), nodeCount);
    if (out)
    {
        out->events_ = events_;
    }
    return out;
}

Clip Clip::stretched(float duration) const
{
    Clip out = *this;
    if (!std::isfinite(duration) || duration < 0.0f || !std::isfinite(data_.duration) || data_.duration < 0.0f ||
        duration == data_.duration)
    {
        return out;
    }
    if (!(data_.duration > 0.0f) || !(duration > 0.0f))
    {
        // Une durée nulle d'un côté : pas de rapport. Depuis 0, les clés (toutes à 0) restent : la même pose est tenue jusqu'à la
        // nouvelle durée. Vers 0, les clés et les événements vont à 0 : la première pose, finie tout de suite comme le clip visé.
        if (!(duration > 0.0f))
        {
            for (assets::AnimationChannel &ch : out.data_.channels)
            {
                std::fill(ch.times.begin(), ch.times.end(), 0.0f);
            }
            for (AnimationEvent &e : out.events_)
            {
                e.time = 0.0f;
            }
        }
        out.data_.duration = duration;
        return out;
    }
    // En double : le rapport de deux durées float finies (1e-30 et 1e30) déborderait en float. Un temps reste dans [0, duration]
    // (une clé est au plus à la durée du clip) ; une tangente est bornée aux valeurs finies d'un float.
    const double factor = static_cast<double>(duration) / static_cast<double>(data_.duration);
    constexpr double kMax = static_cast<double>(std::numeric_limits<float>::max());
    for (assets::AnimationChannel &ch : out.data_.channels)
    {
        for (float &t : ch.times)
        {
            t = static_cast<float>(std::clamp(static_cast<double>(t) * factor, 0.0, static_cast<double>(duration)));
        }
        const std::size_t n = ch.componentCount;
        // Tangentes d'entrée et de sortie (groupes 0 et 2 de chaque clé) : dérivées par seconde, divisées par le facteur. Une piste
        // dont les valeurs n'ont pas la taille attendue (`kWeights`, non validée par `fromData`) garde les siennes.
        if (ch.interpolation == assets::Interpolation::kCubicSpline && n > 0 && ch.values.size() == ch.times.size() * 3 * n)
        {
            for (std::size_t k = 0; k < ch.times.size(); ++k)
            {
                for (std::size_t c = 0; c < n; ++c)
                {
                    for (const std::size_t at : {k * 3 * n + c, (k * 3 + 2) * n + c})
                    {
                        ch.values[at] = static_cast<float>(std::clamp(static_cast<double>(ch.values[at]) / factor, -kMax, kMax));
                    }
                }
            }
        }
    }
    out.data_.duration = duration;
    for (AnimationEvent &e : out.events_)
    {
        e.time = static_cast<float>(std::clamp(static_cast<double>(e.time) * factor, 0.0, static_cast<double>(duration)));
    }
    return out;
}

void Clip::addEvent(float time, std::string name)
{
    AnimationEvent e{std::clamp(time, 0.0f, data_.duration), std::move(name)};
    const auto at = std::upper_bound(events_.begin(), events_.end(), e.time, [](float t, const AnimationEvent &x) { return t < x.time; });
    events_.insert(at, std::move(e));
}

core::Result<> Clip::sample(float time, Pose &pose) const
{
    if (pose.nodes.size() != nodeCount_)
    {
        return makeError(ErrorCode::kInvalidArgument, "Clip::sample: the pose has " + std::to_string(pose.nodes.size()) +
                                                          " nodes, the clip " + std::to_string(nodeCount_));
    }
    time = std::clamp(time, 0.0f, data_.duration);
    const auto mix3 = [](const core::Vec3 &a, const core::Vec3 &b, float t) { return glm::mix(a, b, t); };
    for (const assets::AnimationChannel &ch : data_.channels)
    {
        if (ch.path == assets::AnimationPath::kWeights)
        {
            continue; // ANIM-05 ; son nœud n'est pas validé par `fromData`
        }
        Transform &node = pose.nodes[static_cast<std::size_t>(ch.node)];
        switch (ch.path)
        {
            case assets::AnimationPath::kTranslation:
                node.translation = evaluate<core::Vec3>(ch, time, vec3At, mix3);
                break;
            case assets::AnimationPath::kScale:
                node.scale = evaluate<core::Vec3>(ch, time, vec3At, mix3);
                break;
            case assets::AnimationPath::kRotation:
                node.rotation = glm::normalize(evaluate<core::Quat>(ch, time, quatAt, [](const core::Quat &a, const core::Quat &b, float t)
                                                                    { return glm::slerp(a, b, t); }));
                break;
            case assets::AnimationPath::kWeights:
                break; // ANIM-05
        }
    }
    return {};
}

std::vector<float> Clip::animatedNodes() const
{
    std::vector<float> out(nodeCount_, 0.0f);
    for (const assets::AnimationChannel &ch : data_.channels)
    {
        if (ch.path != assets::AnimationPath::kWeights)
        {
            out[static_cast<std::size_t>(ch.node)] = 1.0f;
        }
    }
    return out;
}

void Clip::collectEvents(float from, float to, std::size_t laps, std::vector<AnimationEvent> &out) const
{
    // events_ est trié par temps ; chaque intervalle est émis dans l'ordre du parcours.
    if (laps == 0)
    {
        for (const AnimationEvent &e : events_)
        {
            if (e.time > from && e.time <= to)
            {
                out.push_back(e);
            }
        }
        return;
    }
    for (const AnimationEvent &e : events_) // (from, duration]
    {
        if (e.time > from)
        {
            out.push_back(e);
        }
    }
    for (std::size_t lap = 1; lap < laps; ++lap) // passages complets
    {
        out.insert(out.end(), events_.begin(), events_.end());
    }
    for (const AnimationEvent &e : events_) // [0, to]
    {
        if (e.time <= to)
        {
            out.push_back(e);
        }
    }
}

ClipTime advanceClipTime(float time, float delta, float duration, LoopMode mode)
{
    ClipTime out;
    float t = time + delta;
    if (duration <= 0.0f)
    {
        out.finished = mode == LoopMode::kOnce;
        return out;
    }
    if (mode == LoopMode::kOnce)
    {
        out.time = std::clamp(t, 0.0f, duration);
        out.finished = t >= duration;
        return out;
    }
    if (t >= duration || t < 0.0f)
    {
        out.wrapped = true;
        // Quotient contrôlé avant conversion : non fini ou énorme -> plafonné à kMaxLaps (borne aussi les événements émis).
        const float quotient = std::floor(std::abs(t) / duration) + (t < 0.0f ? 1.0f : 0.0f);
        out.laps = std::isfinite(quotient) ? static_cast<std::size_t>(std::clamp(quotient, 1.0f, static_cast<float>(kMaxLaps))) : kMaxLaps;
        if (!std::isfinite(t))
        {
            out.time = 0.0f; // temps non fini : retombe au début du clip
            return out;
        }
        t = std::fmod(t, duration);
        if (t < 0.0f)
        {
            t += duration;
        }
    }
    out.time = t;
    return out;
}

} // namespace orosmo::anim
