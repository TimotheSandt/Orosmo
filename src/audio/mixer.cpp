#include <orosmo/audio/mixer.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace orosmo::audio
{
namespace
{
float sane(float volume) { return std::isfinite(volume) ? std::clamp(volume, 0.0f, 4.0f) : 0.0f; }
std::int64_t framesIn(float seconds)
{
    if (!(seconds > 0.0f))
        return 0;
    return static_cast<std::int64_t>(std::llround(std::min(static_cast<double>(seconds), 1.0e9) * kSampleRate));
}
// A sound stops turning away from one ear below this distance, so that it does not jump from side to side at the listener.
constexpr double kNearPan = 0.5;
// The ear on the other side still hears : the head does not stop everything.
constexpr float kFarEar = 0.8f;
} // namespace

Mixer::Voice *Mixer::find(Id id)
{
    const auto found = std::find_if(voices_.begin(), voices_.end(), [id](const Voice &v) { return v.id == id && !v.releasing; });
    return found != voices_.end() ? &*found : nullptr;
}

const Mixer::Voice *Mixer::find(Id id) const { return const_cast<Mixer *>(this)->find(id); }

Mixer::Id Mixer::play(std::shared_ptr<const Clip> clip, const PlayDesc &desc)
{
    if (!clip || clip->frames() == 0)
        return 0;
    const std::lock_guard lock(mutex_);
    Voice voice;
    voice.id = next_++;
    voice.clip = std::move(clip);
    voice.desc = desc;
    voice.desc.volume = sane(desc.volume);
    if (const std::int64_t frames = framesIn(desc.fadeIn); frames > 0)
    {
        voice.fade = 0.0;
        voice.fadeStep = 1.0 / static_cast<double>(frames);
    }
    voices_.push_back(std::move(voice));
    return voices_.back().id;
}

bool Mixer::alive(Id id) const
{
    const std::lock_guard lock(mutex_);
    return find(id) != nullptr;
}

void Mixer::stop(Id id)
{
    const std::lock_guard lock(mutex_);
    if (Voice *voice = find(id))
        voice->releasing = true;
    std::erase_if(voices_, [](const Voice &v) { return v.releasing && (!v.started || v.paused); }); // nothing heard to bring down
}

void Mixer::stopAll()
{
    const std::lock_guard lock(mutex_);
    for (Voice &voice : voices_)
        voice.releasing = true;
    std::erase_if(voices_, [](const Voice &v) { return !v.started || v.paused; });
}

void Mixer::clear()
{
    const std::lock_guard lock(mutex_);
    voices_.clear();
    owners_.clear();
    owed_ = 0.0;
}

void Mixer::fadeOut(Id id, float seconds)
{
    const std::lock_guard lock(mutex_);
    Voice *voice = find(id);
    if (voice == nullptr)
        return;
    const std::int64_t frames = framesIn(seconds);
    if (frames == 0 || voice->paused) // a paused sound would never reach the end of its fade
        voice->releasing = true;
    else
        voice->fadeStep = -std::max(voice->fade, 1.0e-6) / static_cast<double>(frames);
    std::erase_if(voices_, [](const Voice &v) { return v.releasing && (!v.started || v.paused); });
}

void Mixer::stopAfter(Id id, float seconds)
{
    const std::lock_guard lock(mutex_);
    if (Voice *voice = find(id))
        voice->limit = framesIn(seconds);
}

void Mixer::setPaused(Id id, bool paused)
{
    const std::lock_guard lock(mutex_);
    if (Voice *voice = find(id))
        voice->paused = paused;
}

bool Mixer::paused(Id id) const
{
    const std::lock_guard lock(mutex_);
    const Voice *voice = find(id);
    return voice != nullptr && voice->paused;
}

void Mixer::setVolume(Id id, float volume)
{
    const std::lock_guard lock(mutex_);
    if (Voice *voice = find(id))
        voice->desc.volume = sane(volume);
}

float Mixer::volume(Id id) const
{
    const std::lock_guard lock(mutex_);
    const Voice *voice = find(id);
    return voice != nullptr ? voice->desc.volume : 0.0f;
}

void Mixer::setPosition(Id id, const core::DVec3 &position)
{
    const std::lock_guard lock(mutex_);
    if (Voice *voice = find(id); voice != nullptr && voice->desc.position)
        voice->desc.position = position;
}

void Mixer::setOcclusion(Id id, const Occlusion &occlusion)
{
    const std::lock_guard lock(mutex_);
    if (Voice *voice = find(id))
        voice->desc.occlusion = occlusion;
}

Occlusion Mixer::occlusion(Id id) const
{
    const std::lock_guard lock(mutex_);
    const Voice *voice = find(id);
    return voice != nullptr ? voice->desc.occlusion : Occlusion{};
}

std::vector<Mixer::Id> Mixer::ids() const
{
    const std::lock_guard lock(mutex_);
    std::vector<Id> out;
    out.reserve(voices_.size());
    for (const Voice &voice : voices_)
        if (!voice.releasing)
            out.push_back(voice.id);
    return out;
}

void Mixer::setListener(const Listener &listener)
{
    const std::lock_guard lock(mutex_);
    listener_ = listener;
}

Listener Mixer::listener() const
{
    const std::lock_guard lock(mutex_);
    return listener_;
}

void Mixer::createCategory(std::string_view name, Mix parent)
{
    const std::lock_guard lock(mutex_);
    categories_[std::string(name)].parent = parent;
}

std::optional<Mix> Mixer::categoryParent(std::string_view name) const
{
    const std::lock_guard lock(mutex_);
    const auto found = categories_.find(name);
    return found != categories_.end() ? std::optional(found->second.parent) : std::nullopt;
}

void Mixer::setVolume(Mix mix, float volume)
{
    const std::lock_guard lock(mutex_);
    if (static_cast<std::size_t>(mix) < kMixCount)
        volumes_[static_cast<std::size_t>(mix)] = sane(volume);
}

float Mixer::volume(Mix mix) const
{
    const std::lock_guard lock(mutex_);
    return static_cast<std::size_t>(mix) < kMixCount ? volumes_[static_cast<std::size_t>(mix)] : 0.0f;
}

bool Mixer::setCategoryVolume(std::string_view name, float volume)
{
    const std::lock_guard lock(mutex_);
    const auto found = categories_.find(name);
    if (found == categories_.end())
        return false;
    found->second.volume = sane(volume);
    return true;
}

float Mixer::categoryVolume(std::string_view name) const
{
    const std::lock_guard lock(mutex_);
    const auto found = categories_.find(name);
    return found != categories_.end() ? found->second.volume : 0.0f;
}

void Mixer::setOwnerVolume(std::uint64_t owner, float volume)
{
    const std::lock_guard lock(mutex_);
    owners_[owner] = sane(volume);
}

void Mixer::forgetOwner(std::uint64_t owner)
{
    const std::lock_guard lock(mutex_);
    owners_.erase(owner);
}

void Mixer::mix(Voice &voice, std::span<float> stereo)
{
    const std::size_t frames = stereo.size() / 2;
    const PlayDesc &desc = voice.desc;

    float gain = desc.volume * volumes_[static_cast<std::size_t>(Mix::Master)];
    Mix bus = desc.mix;
    if (!desc.category.empty())
        if (const auto found = categories_.find(desc.category); found != categories_.end())
        {
            gain *= found->second.volume;
            bus = found->second.parent;
        }
    if (bus != Mix::Master && static_cast<std::size_t>(bus) < kMixCount)
        gain *= volumes_[static_cast<std::size_t>(bus)];
    if (desc.owner != 0)
        if (const auto found = owners_.find(desc.owner); found != owners_.end())
            gain *= found->second;

    float pan = 0.0f; // -1 left, 1 right
    if (desc.position)
    {
        const core::DVec3 to = *desc.position - listener_.position;
        const double distance = glm::length(to);
        const double reference = std::max(0.01, static_cast<double>(desc.distance));
        if (distance > reference)
            gain *= static_cast<float>(reference / distance);
        if (desc.range > 0.0f) // down to silence over the last quarter
            gain *= static_cast<float>(std::clamp((static_cast<double>(desc.range) - distance) / (0.25 * desc.range), 0.0, 1.0));
        const core::DVec3 right = glm::cross(core::DVec3(listener_.forward), core::DVec3(listener_.up));
        const double length = glm::length(right);
        if (distance > 1.0e-6 && length > 1.0e-6)
            pan = static_cast<float>(std::clamp(glm::dot(to / distance, right / length) * std::min(1.0, distance / kNearPan), -1.0, 1.0));
    }
    gain *= std::clamp(desc.occlusion.transmission, 0.0f, 1.0f);
    if (voice.releasing)
        gain = 0.0f;
    if (!std::isfinite(gain) || !std::isfinite(pan))
        gain = pan = 0.0f;
    const float targetLeft = gain * (1.0f - kFarEar * std::max(pan, 0.0f));
    const float targetRight = gain * (1.0f - kFarEar * std::max(-pan, 0.0f));
    const float targetMuffle = std::clamp(desc.occlusion.muffle, 0.0f, 1.0f);
    if (!voice.started) // a new sound starts where it is
    {
        voice.left = targetLeft;
        voice.right = targetRight;
        voice.muffle = targetMuffle;
        voice.started = true;
    }
    const std::size_t ramp = std::max<std::size_t>(1, std::min(frames, kRampFrames));
    const float fromLeft = voice.left, fromRight = voice.right, fromMuffle = voice.muffle;
    const float smoothing = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * kMuffleCutoff / static_cast<float>(kSampleRate));

    const Clip &clip = *voice.clip;
    const std::size_t length = clip.frames();
    const bool downmix = desc.position.has_value() && clip.channels == 2; // a placed sound comes from one point
    std::size_t played = 0;
    for (; played < frames; ++played)
    {
        if (voice.cursor >= length)
        {
            if (!desc.loop)
                break;
            voice.cursor = 0;
        }
        if (voice.limit == 0)
            break;
        std::array<float, 2> in{};
        in[0] = clip.samples[voice.cursor * clip.channels];
        in[1] = clip.channels == 2 ? clip.samples[voice.cursor * 2 + 1] : in[0];
        if (downmix)
            in[0] = in[1] = 0.5f * (in[0] + in[1]);
        const float t = played + 1 >= ramp ? 1.0f : static_cast<float>(played + 1) / static_cast<float>(ramp);
        const float muffle = fromMuffle + (targetMuffle - fromMuffle) * t;
        const float left = fromLeft + (targetLeft - fromLeft) * t;
        const float right = fromRight + (targetRight - fromRight) * t;
        std::array<float, 2> out{};
        for (std::size_t c = 0; c < 2; ++c)
        {
            voice.low[c] += smoothing * (in[c] - voice.low[c]);
            // The low part whole, the rest (the treble) less `muffle` of it.
            out[c] = in[c] - muffle * (in[c] - voice.low[c]);
        }
        const auto fade = static_cast<float>(voice.fade);
        stereo[played * 2] += out[0] * left * fade;
        stereo[played * 2 + 1] += out[1] * right * fade;
        ++voice.cursor;
        if (voice.limit > 0)
            --voice.limit;
        if (voice.fadeStep != 0.0)
        {
            voice.fade = std::clamp(voice.fade + voice.fadeStep, 0.0, 1.0);
            if (voice.fade >= 1.0 && voice.fadeStep > 0.0)
                voice.fadeStep = 0.0;
            else if (voice.fade <= 0.0 && voice.fadeStep < 0.0)
            {
                voice.releasing = true;
                ++played;
                break;
            }
        }
    }
    voice.left = targetLeft;
    voice.right = targetRight;
    voice.muffle = targetMuffle;
    if (voice.limit == 0 || (!desc.loop && voice.cursor >= length))
        voice.releasing = true;
}

void Mixer::renderLocked(std::span<float> stereo)
{
    std::fill(stereo.begin(), stereo.end(), 0.0f);
    if (stereo.size() < 2)
        return;
    for (Voice &voice : voices_)
        if (!voice.paused)
            mix(voice, stereo);
    std::erase_if(voices_, [](const Voice &v) { return v.releasing; });
    for (float &sample : stereo)
        sample = std::clamp(sample, -1.0f, 1.0f);
}

void Mixer::render(std::span<float> stereo)
{
    const std::lock_guard lock(mutex_);
    renderLocked(stereo);
}

void Mixer::advance(double seconds)
{
    if (!(seconds > 0.0))
        return;
    const std::lock_guard lock(mutex_);
    owed_ += std::min(seconds, 10.0) * kSampleRate;
    auto frames = static_cast<std::size_t>(owed_);
    owed_ -= static_cast<double>(frames);
    scratch_.resize(2 * 1024);
    while (frames > 0)
    {
        const std::size_t now = std::min<std::size_t>(frames, 1024);
        renderLocked(std::span(scratch_).first(now * 2));
        frames -= now;
    }
}

} // namespace orosmo::audio
