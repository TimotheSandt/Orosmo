#include "orosmo/renderer/dynamic_resolution.hpp"

#include "orosmo/renderer/scene_renderer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>

namespace orosmo::renderer
{

namespace
{

using core::ErrorCode;
using core::makeError;

// Tolérance des comparaisons d'échelles (grille calculée en double depuis des réglages en float).
constexpr double kScaleEpsilon = 1e-6;
// Une mesure toujours pas terminée après autant d'images est abandonnée (encodeur jamais soumis, image abandonnée).
constexpr std::uint64_t kAbandonFrames = 64;
// Niveau d'une mesure prise avant un changement de réglages : jamais égal au niveau courant.
constexpr std::uint32_t kStaleLevel = 0xFFFFFFFFu;

bool finite(float v) noexcept { return std::isfinite(v); }

} // namespace

core::Result<> DynamicResolution::validate(const DynamicResolutionSettings &s)
{
    const auto bad = [](const std::string &what) { return makeError(ErrorCode::kInvalidArgument, "DynamicResolution: " + what); };
    if (!finite(s.targetFrameTimeMs) || s.targetFrameTimeMs <= 0.0f)
    {
        return bad("targetFrameTimeMs must be finite and > 0");
    }
    if (!finite(s.minScale) || !finite(s.maxScale) || s.minScale <= 0.0f || s.maxScale > 1.0f || s.minScale > s.maxScale)
    {
        return bad("minScale and maxScale must be in (0, 1] with minScale <= maxScale");
    }
    if (!finite(s.scaleStep) || s.scaleStep < 0.01f || s.scaleStep > 1.0f)
    {
        return bad("scaleStep must be in [0.01, 1]");
    }
    if (s.historyFrames < 1 || s.historyFrames > 120)
    {
        return bad("historyFrames must be in [1, 120]");
    }
    if (!finite(s.headroom) || s.headroom < 0.0f || s.headroom > 0.5f)
    {
        return bad("headroom must be in [0, 0.5]");
    }
    if (s.cooldownFrames > 600)
    {
        return bad("cooldownFrames must be in [0, 600]");
    }
    if (s.maxStepsDown < 1 || s.maxStepsDown > 100 || s.maxStepsUp < 1 || s.maxStepsUp > 100)
    {
        return bad("maxStepsDown and maxStepsUp must be in [1, 100]");
    }
    return {};
}

core::Result<DynamicResolution> DynamicResolution::create(const DynamicResolutionSettings &settings)
{
    if (auto r = validate(settings); !r)
    {
        return std::unexpected(r.error());
    }
    return DynamicResolution(settings);
}

DynamicResolution::DynamicResolution(const DynamicResolutionSettings &settings) { configure(settings); }

DynamicResolution::~DynamicResolution() = default;

void DynamicResolution::configure(const DynamicResolutionSettings &settings)
{
    settings_ = settings;
    const double span = static_cast<double>(settings.maxScale) - static_cast<double>(settings.minScale);
    // Niveaux 0 .. lastLevel_ : maxScale − k · pas, le dernier ramené à minScale (grille irrégulière à la fin si le pas ne divise
    // pas l'écart).
    lastLevel_ = static_cast<std::uint32_t>(std::ceil(span / static_cast<double>(settings.scaleStep) - kScaleEpsilon));
    history_.assign(settings.historyFrames, 0.0);
    clearHistory();
}

float DynamicResolution::scaleOfLevel(std::uint32_t level) const noexcept
{
    if (level >= lastLevel_)
    {
        return settings_.minScale;
    }
    const double s = static_cast<double>(settings_.maxScale) - static_cast<double>(level) * static_cast<double>(settings_.scaleStep);
    return static_cast<float>(std::max(s, static_cast<double>(settings_.minScale)));
}

std::uint32_t DynamicResolution::levelAtOrBelow(double scale) const noexcept
{
    for (std::uint32_t k = 0; k < lastLevel_; ++k)
    {
        if (static_cast<double>(scaleOfLevel(k)) <= scale + kScaleEpsilon)
        {
            return k;
        }
    }
    return lastLevel_;
}

core::Result<> DynamicResolution::setSettings(const DynamicResolutionSettings &settings)
{
    if (auto r = validate(settings); !r)
    {
        return r;
    }
    const double current =
        std::clamp(static_cast<double>(scale()), static_cast<double>(settings.minScale), static_cast<double>(settings.maxScale));
    configure(settings);
    level_ = levelAtOrBelow(current);
    // Les mesures en vol ont été prises sur l'ancienne grille : leurs niveaux ne veulent plus rien dire.
    for (TimerSlot &slot : slots_)
    {
        slot.level = kStaleLevel;
    }
    return {};
}

void DynamicResolution::clearHistory() noexcept
{
    historyCount_ = 0;
    historyHead_ = 0;
}

void DynamicResolution::reset() noexcept
{
    level_ = 0;
    cooldown_ = 0;
    clearHistory();
}

float DynamicResolution::update(double frameTimeMs) noexcept
{
    if (!std::isfinite(frameTimeMs) || frameTimeMs <= 0.0)
    {
        ++stats_.rejectedSamples;
        return scale();
    }
    if (cooldown_ > 0)
    {
        --cooldown_;
        ++stats_.ignoredSamples;
        return scale();
    }
    ++stats_.samples;
    history_[historyHead_] = frameTimeMs;
    historyHead_ = (historyHead_ + 1) % settings_.historyFrames;
    historyCount_ = std::min(historyCount_ + 1, settings_.historyFrames);
    if (historyCount_ < settings_.historyFrames)
    {
        return scale();
    }
    // Somme dans un ordre fixe (du plus ancien au plus récent) : même résultat d'une plateforme à l'autre.
    double sum = 0.0;
    for (std::uint32_t i = 0; i < settings_.historyFrames; ++i)
    {
        sum += history_[(historyHead_ + i) % settings_.historyFrames];
    }
    const double average = sum / static_cast<double>(settings_.historyFrames);
    stats_.averageMs = average;

    const double budget = settings_.targetFrameTimeMs;
    const double headroom = settings_.headroom;
    const double low = budget * (1.0 - headroom);
    const double aim = budget * (1.0 - 0.5 * headroom);
    const double current = scale();
    // Coût supposé proportionnel au nombre de pixels : temps(s') ≈ temps(s) · (s' / s)², d'où l'échelle qui donne `aim`.
    const double wanted = current * std::sqrt(aim / average);
    std::uint32_t next = level_;
    if (average > budget && level_ < lastLevel_)
    {
        // Au moins un niveau (la moyenne dépasse le budget), au plus maxStepsDown.
        const std::uint32_t target = std::max(levelAtOrBelow(wanted), level_ + 1);
        next = std::min({target, level_ + settings_.maxStepsDown, lastLevel_});
    }
    else if (average < low && level_ > 0)
    {
        // Le plus grand niveau d'échelle sous `wanted` : la nouvelle échelle reste dans la bande (pas de retour au-dessus du budget
        // si le coût suit le nombre de pixels). Au plus maxStepsUp.
        const std::uint32_t target = levelAtOrBelow(std::min(wanted, static_cast<double>(settings_.maxScale)));
        if (target < level_)
        {
            next = std::max(target, level_ - std::min(level_, settings_.maxStepsUp));
        }
    }
    if (next != level_)
    {
        (next > level_ ? stats_.decreases : stats_.increases) += 1;
        level_ = next;
        clearHistory();
        cooldown_ = settings_.cooldownFrames;
    }
    return scale();
}

core::Result<> DynamicResolution::attachGpuTimer(rhi::Device &device, std::uint32_t framesInFlight)
{
    if (!device.capabilities().timestampQueries)
    {
        return makeError(ErrorCode::kUnsupported, "DynamicResolution::attachGpuTimer: the device has no timestamp queries "
                                                  "(Capabilities::timestampQueries); give the frame time to update() instead");
    }
    const std::uint32_t inFlight = framesInFlight != 0 ? framesInFlight : device.framesInFlight();
    std::vector<TimerSlot> slots(std::max<std::uint32_t>(inFlight, 1) + 1);
    for (TimerSlot &slot : slots)
    {
        slot.timer = std::make_unique<GpuTimer>(device, "dynamic-resolution.frame");
        if (!slot.timer->valid())
        {
            return makeError(ErrorCode::kInvalidArgument, "DynamicResolution::attachGpuTimer: a timestamp query pool could not be created");
        }
    }
    device_ = &device;
    slots_ = std::move(slots);
    nextSlot_ = 0;
    measuring_ = false;
    return {};
}

void DynamicResolution::collectGpuTimes()
{
    // Du plus ancien au plus récent (nextSlot_ est le plus ancien) ; la file du GPU est dans l'ordre : on s'arrête à la première
    // mesure pas encore terminée.
    const auto count = static_cast<std::uint32_t>(slots_.size());
    for (std::uint32_t i = 0; i < count; ++i)
    {
        TimerSlot &slot = slots_[(nextSlot_ + i) % count];
        if (!slot.pending)
        {
            continue;
        }
        const auto elapsed = slot.timer->elapsed();
        if (!elapsed)
        {
            if (frame_ - slot.frame > kAbandonFrames)
            {
                // Jamais terminée : une minuterie neuve (l'ancienne pourrait encore être écrite par le GPU ; sa destruction est
                // différée par le RHI).
                slot.timer = std::make_unique<GpuTimer>(*device_, "dynamic-resolution.frame");
                slot.pending = false;
                continue;
            }
            break;
        }
        slot.pending = false;
        if (slot.level != level_)
        {
            ++stats_.ignoredSamples; // mesurée à une autre échelle
            continue;
        }
        update(std::chrono::duration<double, std::milli>(*elapsed).count());
    }
}

void DynamicResolution::beginFrame(SceneRenderer &renderer, rhi::CommandEncoder &encoder)
{
    ++frame_;
    if (measuring_)
    {
        // endFrame manquant (image abandonnée) : la mesure ne se terminera pas.
        TimerSlot &slot = slots_[nextSlot_];
        slot.timer->reset();
        slot.pending = false;
        measuring_ = false;
    }
    if (!enabled_)
    {
        if (applied_)
        {
            renderer.setRenderScale(savedScale_);
            renderer.setUpscalingEnabled(savedUpscaling_);
            applied_ = false;
        }
        return;
    }
    if (!slots_.empty())
    {
        collectGpuTimes();
    }
    if (!applied_)
    {
        savedScale_ = renderer.renderScale();
        savedUpscaling_ = renderer.upscalingEnabled();
        applied_ = true;
    }
    renderer.setRenderScale(scale()); // 1 : mise à l'échelle coupée, copie 1:1
    if (slots_.empty())
    {
        return;
    }
    TimerSlot &slot = slots_[nextSlot_];
    if (slot.pending)
    {
        ++stats_.skippedMeasures; // toutes les minuteries sont encore en vol
        return;
    }
    slot.timer->begin(encoder);
    slot.pending = true;
    slot.level = level_;
    slot.frame = frame_;
    measuring_ = true;
}

void DynamicResolution::endFrame(rhi::CommandEncoder &encoder)
{
    if (!measuring_)
    {
        return;
    }
    slots_[nextSlot_].timer->end(encoder);
    nextSlot_ = (nextSlot_ + 1) % static_cast<std::uint32_t>(slots_.size());
    measuring_ = false;
}

} // namespace orosmo::renderer
