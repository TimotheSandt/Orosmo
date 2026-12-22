#include "orosmo/anim/layers.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace orosmo::anim
{

using core::ErrorCode;
using core::makeError;

namespace
{

bool finite(const LayerOptions &options) { return std::isfinite(options.play.speed) && std::isfinite(options.weight); }

bool finite(const LayerClip &c)
{
    return std::isfinite(c.time) && std::isfinite(c.fadeStart) && std::isfinite(c.fadeElapsed) && std::isfinite(c.fadeDuration) &&
           finite(c.options);
}

const std::string kNone;

} // namespace

float LayerClip::part() const noexcept
{
    const float target = leaving ? 0.0f : 1.0f;
    if (!(fadeDuration > 0.0f))
    {
        return target;
    }
    const float t = std::clamp(fadeElapsed / fadeDuration, 0.0f, 1.0f);
    return std::clamp(fadeStart + (target - fadeStart) * t, 0.0f, 1.0f);
}

LayerStack::LayerStack(const assets::Model &model, const std::vector<Clip> &clips)
    : clips_(&clips), parents_(nodeParents(model)), rest_(restPose(model))
{
    names_.reserve(model.nodes.size());
    for (const assets::NodeData &node : model.nodes)
    {
        names_.push_back(node.name);
    }
}

LayerStack::Entry *LayerStack::Layer::current() noexcept
{
    return !entries.empty() && !entries.back().state.leaving ? &entries.back() : nullptr;
}

const LayerStack::Entry *LayerStack::Layer::current() const noexcept
{
    return !entries.empty() && !entries.back().state.leaving ? &entries.back() : nullptr;
}

LayerStack::Layer *LayerStack::find(int layer) noexcept
{
    const auto it = std::ranges::find(layers_, layer, &Layer::index);
    return it != layers_.end() ? &*it : nullptr;
}

const LayerStack::Layer *LayerStack::find(int layer) const noexcept
{
    const auto it = std::ranges::find(layers_, layer, &Layer::index);
    return it != layers_.end() ? &*it : nullptr;
}

LayerStack::Layer &LayerStack::slot(int layer)
{
    const auto at = std::ranges::lower_bound(layers_, layer, {}, &Layer::index);
    if (at != layers_.end() && at->index == layer)
    {
        return *at;
    }
    Layer made;
    made.index = layer;
    return *layers_.insert(at, std::move(made));
}

core::Result<LayerStack::Entry> LayerStack::makeEntry(const LayerClip &state, bool strict) const
{
    Entry entry;
    entry.state = state;
    const std::size_t count = rest_.nodes.size();
    const std::vector<Clip> empty;
    const std::vector<Clip> &clips = clips_ != nullptr ? *clips_ : empty;
    const auto found = std::ranges::find_if(clips, [&](const Clip &c) { return c.name() == state.clip; });
    if (found == clips.end())
    {
        if (strict)
        {
            return makeError(ErrorCode::kNotFound, "LayerStack::play: no clip named '" + state.clip + "'");
        }
        return entry; // inerte : gardé par son nom
    }
    const Clip &source = *found;
    const LayerOptions &options = state.options;
    // Nœuds de `only` et leurs descendants (on remonte la chaîne des parents de chaque nœud).
    std::vector<char> chosen(count, options.only.empty() ? 1 : 0);
    if (!options.only.empty())
    {
        std::vector<char> roots(count, 0);
        for (const std::string &name : options.only)
        {
            const auto node = std::ranges::find(names_, name);
            if (node == names_.end())
            {
                if (strict)
                {
                    return makeError(ErrorCode::kNotFound, "LayerStack::play: no node named '" + name + "'");
                }
                continue;
            }
            roots[static_cast<std::size_t>(node - names_.begin())] = 1;
        }
        for (std::size_t i = 0; i < count; ++i)
        {
            std::size_t steps = 0;
            for (int n = static_cast<int>(i); n >= 0 && static_cast<std::size_t>(n) < count && steps <= count;
                 n = parents_[static_cast<std::size_t>(n)], ++steps)
            {
                if (roots[static_cast<std::size_t>(n)] != 0)
                {
                    chosen[i] = 1;
                    break;
                }
            }
        }
    }
    const std::vector<float> animated = source.animatedNodes();
    entry.mask.resize(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        const float bone = options.bones == LayerBones::kAnimated ? (i < animated.size() ? animated[i] : 0.0f) : 1.0f;
        entry.mask[i] = chosen[i] != 0 ? bone : 0.0f;
    }
    entry.clip = static_cast<int>(found - clips.begin());
    if (options.blend == LayerBlend::kAdditive)
    {
        entry.reference = rest_;
        if (auto r = source.sample(0.0f, entry.reference); !r)
        {
            return std::unexpected(r.error());
        }
    }
    return entry;
}

core::Result<> LayerStack::play(int layer, std::string_view clip, float fadeSeconds, const LayerOptions &options)
{
    if (layer < 1)
    {
        return makeError(ErrorCode::kInvalidArgument, "LayerStack::play: layers start at 1 (0 is the base of the model)");
    }
    if (!std::isfinite(fadeSeconds) || !finite(options) || options.weight < 0.0f)
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "LayerStack::play: the fade, the speed or the weight is not finite, or the weight is negative");
    }
    const bool fade = fadeSeconds > 0.0f;
    LayerClip state;
    state.clip = std::string(clip);
    state.options = options;
    state.fadeStart = fade ? 0.0f : 1.0f;
    state.fadeDuration = fade ? fadeSeconds : 0.0f;
    auto entry = makeEntry(state, true);
    if (!entry)
    {
        return std::unexpected(entry.error());
    }
    Layer &target = slot(layer);
    if (!fade)
    {
        target.entries.clear(); // coupe nette : tout ce que montrait la couche
    }
    else if (Entry *was = target.current())
    {
        // Le clip joué s'en va depuis la part qu'il avait ; ceux qui s'en allaient déjà continuent à leur rythme.
        was->state.fadeStart = was->state.part();
        was->state.leaving = true;
        was->state.fadeElapsed = 0.0f;
        was->state.fadeDuration = fadeSeconds;
    }
    target.entries.push_back(std::move(*entry));
    return {};
}

core::Result<> LayerStack::stop(int layer, float fadeSeconds)
{
    if (!std::isfinite(fadeSeconds))
    {
        return makeError(ErrorCode::kInvalidArgument, "LayerStack::stop: the fade is not finite");
    }
    Layer *target = find(layer);
    if (target == nullptr || target->current() == nullptr)
    {
        return {}; // rien, ou déjà en fondu vers rien
    }
    if (!(fadeSeconds > 0.0f))
    {
        std::erase_if(layers_, [layer](const Layer &l) { return l.index == layer; });
        return {};
    }
    LayerClip &was = target->current()->state;
    was.fadeStart = was.part();
    was.leaving = true;
    was.fadeElapsed = 0.0f;
    was.fadeDuration = fadeSeconds;
    return {};
}

core::Result<> LayerStack::stopAll(float fadeSeconds)
{
    if (!std::isfinite(fadeSeconds))
    {
        return makeError(ErrorCode::kInvalidArgument, "LayerStack::stop: the fade is not finite");
    }
    for (const int layer : playing())
    {
        if (auto r = stop(layer, fadeSeconds); !r)
        {
            return r;
        }
    }
    return {};
}

void LayerStack::advance(float dt)
{
    for (Layer &layer : layers_)
    {
        for (Entry &entry : layer.entries)
        {
            LayerClip &state = entry.state;
            if (entry.clip >= 0)
            {
                const Clip &clip = (*clips_)[static_cast<std::size_t>(entry.clip)];
                state.time = advanceClipTime(state.time, dt * state.options.play.speed, clip.duration(), state.options.play.loop).time;
            }
            if (state.fadeDuration > 0.0f)
            {
                state.fadeElapsed += dt;
                if (state.fadeElapsed >= state.fadeDuration)
                {
                    state.fadeStart = state.leaving ? 0.0f : 1.0f;
                    state.fadeElapsed = 0.0f;
                    state.fadeDuration = 0.0f;
                }
            }
        }
        // Ceux qui s'en allaient et sont arrivés à 0 disparaissent.
        std::erase_if(layer.entries, [](const Entry &e) { return e.state.leaving && !(e.state.part() > 0.0f); });
    }
    std::erase_if(layers_, [](const Layer &l) { return l.entries.empty(); });
}

core::Result<Pose> LayerStack::sampled(const Entry &entry) const
{
    Pose pose = rest_;
    if (auto r = (*clips_)[static_cast<std::size_t>(entry.clip)].sample(entry.state.time, pose); !r)
    {
        return std::unexpected(r.error());
    }
    return pose;
}

core::Result<> LayerStack::apply(Pose &pose) const
{
    if (layers_.empty())
    {
        return {};
    }
    const std::size_t count = rest_.nodes.size();
    if (pose.nodes.size() != count)
    {
        return makeError(ErrorCode::kInvalidArgument, "LayerStack::apply: the pose does not have one transform per node of the model");
    }
    for (const Layer &layer : layers_)
    {
        // Remplacements : mélangés entre eux au prorata de leurs poids (part × poids × masque), puis posés au poids total.
        std::vector<float> sum(count, 0.0f);
        Pose mixed;
        mixed.nodes.resize(count);
        bool any = false;
        for (const Entry &entry : layer.entries)
        {
            const float weight = std::min(entry.state.options.weight, 1.0f) * entry.state.part();
            if (entry.clip < 0 || entry.state.options.blend != LayerBlend::kReplace || !(weight > 0.0f))
            {
                continue;
            }
            auto clip = sampled(entry);
            if (!clip)
            {
                return std::unexpected(clip.error());
            }
            for (std::size_t i = 0; i < count; ++i)
            {
                const float x = weight * std::clamp(entry.mask[i], 0.0f, 1.0f);
                if (!(x > 0.0f))
                {
                    continue;
                }
                const bool first = !(sum[i] > 0.0f);
                sum[i] += x;
                mixed.nodes[i] = first ? clip->nodes[i] : blend(mixed.nodes[i], clip->nodes[i], x / sum[i]);
                any = true;
            }
        }
        if (any)
        {
            for (std::size_t i = 0; i < count; ++i)
            {
                if (sum[i] > 0.0f)
                {
                    pose.nodes[i] = blend(pose.nodes[i], mixed.nodes[i], std::min(sum[i], 1.0f));
                }
            }
        }
        // Additifs : chacun ajoute sa différence à sa première image.
        for (const Entry &entry : layer.entries)
        {
            const float weight = entry.state.options.weight * entry.state.part();
            if (entry.clip < 0 || entry.state.options.blend != LayerBlend::kAdditive || !(weight > 0.0f))
            {
                continue;
            }
            auto clip = sampled(entry);
            if (!clip)
            {
                return std::unexpected(clip.error());
            }
            auto delta = additiveDelta(*clip, entry.reference);
            if (!delta)
            {
                return std::unexpected(delta.error());
            }
            auto out = applyAdditive(pose, *delta, weight, entry.mask);
            if (!out)
            {
                return std::unexpected(out.error());
            }
            pose = std::move(*out);
        }
    }
    return {};
}

std::vector<LayerPlayback> LayerStack::playback() const
{
    std::vector<LayerPlayback> out;
    out.reserve(layers_.size());
    for (const Layer &layer : layers_)
    {
        LayerPlayback state;
        state.layer = layer.index;
        for (const Entry &entry : layer.entries)
        {
            state.clips.push_back(entry.state);
        }
        out.push_back(std::move(state));
    }
    return out;
}

core::Result<> LayerStack::setPlayback(std::span<const LayerPlayback> layers)
{
    std::vector<Layer> made;
    for (const LayerPlayback &state : layers)
    {
        if (state.layer < 1)
        {
            return makeError(ErrorCode::kInvalidArgument, "LayerStack::setPlayback: layers start at 1");
        }
        Layer layer;
        layer.index = state.layer;
        for (const LayerClip &c : state.clips)
        {
            if (!finite(c))
            {
                return makeError(ErrorCode::kInvalidArgument, "LayerStack::setPlayback: a value is not finite");
            }
            if (c.clip.empty() || (c.leaving && !(c.part() > 0.0f)))
            {
                continue;
            }
            auto e = makeEntry(c, false);
            if (!e)
            {
                return std::unexpected(e.error());
            }
            // Temps ramené dans le clip de ce modèle (comme `AnimatedModel::setPlayback`).
            if (e->clip >= 0)
            {
                e->state.time =
                    advanceClipTime(c.time, 0.0f, (*clips_)[static_cast<std::size_t>(e->clip)].duration(), c.options.play.loop).time;
            }
            e->state.fadeElapsed = std::max(c.fadeElapsed, 0.0f);
            e->state.fadeStart = std::clamp(c.fadeStart, 0.0f, 1.0f);
            layer.entries.push_back(std::move(*e));
        }
        // Un seul clip joué par couche : le dernier ; ceux d'avant qui ne s'en vont pas sont coupés.
        for (std::size_t i = 0; i + 1 < layer.entries.size();)
        {
            if (!layer.entries[i].state.leaving)
            {
                layer.entries.erase(layer.entries.begin() + static_cast<std::ptrdiff_t>(i));
            }
            else
            {
                ++i;
            }
        }
        if (!layer.entries.empty())
        {
            made.push_back(std::move(layer));
        }
    }
    std::ranges::sort(made, {}, &Layer::index);
    const auto twice = std::ranges::adjacent_find(made, {}, &Layer::index);
    if (twice != made.end())
    {
        return makeError(ErrorCode::kInvalidArgument, "LayerStack::setPlayback: layer " + std::to_string(twice->index) + " is given twice");
    }
    layers_ = std::move(made);
    return {};
}

std::vector<int> LayerStack::playing() const
{
    std::vector<int> out;
    for (const Layer &layer : layers_)
    {
        if (layer.current() != nullptr)
        {
            out.push_back(layer.index);
        }
    }
    return out;
}

int LayerStack::freeLayer(int from) const
{
    int layer = std::max(from, 1);
    for (const Layer &l : layers_) // triées : le premier trou à partir de `from`
    {
        if (l.index < layer)
        {
            continue;
        }
        if (l.index != layer)
        {
            break;
        }
        ++layer;
    }
    return layer;
}

const std::string &LayerStack::clip(int layer) const
{
    const Layer *l = find(layer);
    return l != nullptr && l->current() != nullptr ? l->current()->state.clip : kNone;
}

float LayerStack::time(int layer) const
{
    const Layer *l = find(layer);
    return l != nullptr && l->current() != nullptr ? l->current()->state.time : 0.0f;
}

bool LayerStack::inTransition(int layer) const
{
    const Layer *l = find(layer);
    return l != nullptr && std::ranges::any_of(l->entries, [](const Entry &e) { return e.state.fadeDuration > 0.0f; });
}

bool LayerStack::finished(int layer) const
{
    const Layer *l = find(layer);
    const Entry *now = l != nullptr ? l->current() : nullptr;
    if (now == nullptr || now->clip < 0 || now->state.options.play.loop != LoopMode::kOnce)
    {
        return false;
    }
    const float duration = (*clips_)[static_cast<std::size_t>(now->clip)].duration();
    return duration <= 0.0f || now->state.time >= duration;
}

core::Result<> LayerStack::setSpeed(int layer, float speed)
{
    if (!std::isfinite(speed))
    {
        return makeError(ErrorCode::kInvalidArgument, "LayerStack::setSpeed: the speed is not finite");
    }
    if (Layer *l = find(layer); l != nullptr && l->current() != nullptr)
    {
        l->current()->state.options.play.speed = speed;
    }
    return {};
}

void LayerStack::setLoop(int layer, LoopMode loop) noexcept
{
    if (Layer *l = find(layer); l != nullptr && l->current() != nullptr)
    {
        l->current()->state.options.play.loop = loop;
    }
}

} // namespace orosmo::anim
