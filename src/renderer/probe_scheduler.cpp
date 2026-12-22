// M10 L6b (REN-15) : ordonnanceur des captures des sondes (voir probe_scheduler.hpp). Aucune horloge ni hasard : mêmes positions de
// caméra, mêmes sondes choisies (égalités départagées par l'indice).
#include "orosmo/renderer/probe_scheduler.hpp"

#include <algorithm>
#include <cmath>

namespace orosmo::renderer
{

void ProbeScheduler::reset(std::span<const glm::vec3> positions, std::span<const float> units)
{
    positions_.assign(positions.begin(), positions.end());
    units_.assign(units.begin(), units.end());
    if (units_.size() != positions_.size())
    {
        units_.clear();
    }
    const std::size_t n = positions_.size();
    ages_.assign(n, 0);
    passes_.assign(n, 0);
    blank_.assign(n, 1);
    chosen_.assign(n, 0);
    scores_.assign(n, 0.0f);
    cursor_ = 0;
    pending_ = static_cast<std::uint32_t>(n);
    lastLargestGap_ = 0;
    active_ = n > 0;
    restartPasses_ = false;
    fresh_ = false;
}

void ProbeScheduler::rebuild(std::span<const glm::vec3> positions, std::span<const float> units, std::span<const std::int64_t> from)
{
    const std::vector<std::uint32_t> oldAges = std::move(ages_);
    const std::vector<std::uint32_t> oldPasses = std::move(passes_);
    const std::vector<std::uint8_t> oldBlank = std::move(blank_);
    const bool wasActive = active_;
    const bool wasFresh = fresh_;
    const bool wasRestarting = restartPasses_;
    reset(positions, units);
    const std::size_t n = positions_.size();
    bool anyNew = false;
    for (std::size_t i = 0; i < n; ++i)
    {
        const std::int64_t old = i < from.size() ? from[i] : -1;
        if (old >= 0 && static_cast<std::size_t>(old) < oldAges.size())
        {
            ages_[i] = oldAges[static_cast<std::size_t>(old)];
            passes_[i] = oldPasses[static_cast<std::size_t>(old)];
            blank_[i] = oldBlank[static_cast<std::size_t>(old)];
        }
        else
        {
            anyNew = true; // passes_ à 0 : attend ses captures
            blank_[i] = old == kProbeWithValue ? 0 : 1;
        }
    }
    // Les sondes gardées convergées le restent (kOnChange) ; une phase s'ouvre s'il y a des sondes nouvelles ou si elle l'était.
    active_ = n > 0 && (wasActive || anyNew);
    fresh_ = wasFresh && wasActive;
    restartPasses_ = wasRestarting;
    // Recalculé à la prochaine sélection d'une phase ouverte ; endormi (sondes gardées toutes convergées) : aucune en attente (revue de
    // la PR #148).
    pending_ = active_ ? static_cast<std::uint32_t>(n) : 0u;
}

void ProbeScheduler::relocate(std::span<const std::uint32_t> probes, std::span<const glm::vec3> positions, std::uint32_t passesDone)
{
    bool any = false;
    for (std::size_t k = 0; k < probes.size() && k < positions.size(); ++k)
    {
        const std::uint32_t i = probes[k];
        if (i >= positions_.size())
        {
            continue;
        }
        positions_[i] = positions[k];
        ages_[i] = 0;
        passes_[i] = passesDone;
        blank_[i] = 1;
        any = true;
    }
    if (any && !active_)
    {
        // Phase ouverte pour ces sondes seulement : pas de `fresh_` (il remettrait à zéro les passages de toutes les sondes).
        active_ = true;
    }
}

void ProbeScheduler::clear() noexcept
{
    positions_.clear();
    units_.clear();
    ages_.clear();
    passes_.clear();
    blank_.clear();
    chosen_.clear();
    scores_.clear();
    cursor_ = 0;
    pending_ = 0;
    lastLargestGap_ = 0;
    active_ = false;
    restartPasses_ = false;
    fresh_ = false;
}

void ProbeScheduler::wake() noexcept
{
    if (positions_.empty())
    {
        return;
    }
    if (!active_)
    {
        // Endormi : rien n'a été capturé depuis la fin de la phase, l'âge repart de zéro pour toutes.
        active_ = true;
        fresh_ = true;
        return;
    }
    restartPasses_ = true;
}

void ProbeScheduler::restart() noexcept
{
    cursor_ = 0;
    if (!positions_.empty())
    {
        active_ = true;
        fresh_ = true;
    }
}

std::uint32_t ProbeScheduler::effectiveMaxAge(const ProbeScheduleSettings &settings, std::uint32_t probeCount) noexcept
{
    const std::uint32_t n = std::max(1u, std::min(settings.budget, probeCount));
    const std::uint32_t sweep = (probeCount + n - 1) / n;
    return std::max({std::min(settings.maxProbeAge, kMaxProbeAgeLimit), sweep, 1u});
}

std::uint32_t ProbeScheduler::convergencePassesFor(std::uint32_t convergencePasses, float hysteresis) noexcept
{
    if (convergencePasses > 0)
    {
        return convergencePasses;
    }
    // Le fondu, puis des captures prises telles quelles : chacune ajoute un rebond pris dans la grille, l'écart au point fixe se réduit
    // de l'albédo moyen. Supposé 0,5 : 8 captures pour tomber sous 1/256 du changement (un niveau d'une image 8 bits), sans compter ce
    // que le fondu a déjà fait. h = 0,85 : 14 ; h = 0,5 : 9 ; h = 0 : 8.
    constexpr std::uint32_t kBouncePasses = 8;
    return std::min(fadePassesFor(hysteresis) + kBouncePasses, 1000u);
}

namespace
{
// Pas du fondu : part du changement prise par chaque capture.
double fadeStep(float hysteresis) noexcept { return 1.0 - std::clamp(static_cast<double>(hysteresis), 0.0, 0.999); }
constexpr double kFadeRounding = 1e-4; // 1 / (1 - 0,8f) vaut 5,0000003 : cinq captures, pas six
} // namespace

std::uint32_t ProbeScheduler::fadePassesFor(float hysteresis) noexcept
{
    return static_cast<std::uint32_t>(std::max(std::ceil(1.0 / fadeStep(hysteresis) - kFadeRounding), 1.0)) - 1u;
}

float ProbeScheduler::fadeHysteresis(std::uint32_t pass, std::uint32_t passes, float hysteresis) noexcept
{
    const double step = std::max(fadeStep(hysteresis), 1.0 / static_cast<double>(std::max(passes, 1u)));
    const double left = 1.0 - static_cast<double>(pass) * step; // part de la valeur d'avant encore là
    return left <= step * (1.0 + kFadeRounding) ? 0.0f : static_cast<float>(1.0 - step / left);
}

void ProbeScheduler::select(const ProbeScheduleSettings &settings, const ProbeScheduleView &view, std::vector<std::uint32_t> &out)
{
    out.clear();
    lastLargestGap_ = 0;
    const auto count = static_cast<std::uint32_t>(positions_.size());
    if (count == 0 || !active_)
    {
        return;
    }
    const bool converging = settings.mode == GiUpdateMode::kOnChange;
    const std::uint32_t target = std::max(1u, settings.convergencePasses);
    if (fresh_)
    {
        std::ranges::fill(ages_, 0u);
        std::ranges::fill(passes_, 0u);
        fresh_ = false;
        restartPasses_ = false;
    }
    if (restartPasses_)
    {
        // Relance : une sonde déjà convergée était à jour pour l'état d'avant, son âge repart de zéro (ce qui garde les échéances
        // tenables) ; une sonde encore en attente garde le sien.
        for (std::uint32_t i = 0; i < count; ++i)
        {
            if (passes_[i] >= target)
            {
                ages_[i] = 0;
            }
            passes_[i] = 0;
        }
        restartPasses_ = false;
    }
    if (converging && settings.fadePasses > 0)
    {
        const std::uint32_t skipped = std::min(settings.fadePasses, target - 1);
        for (std::uint32_t i = 0; i < count; ++i)
        {
            passes_[i] = blank_[i] != 0 ? std::max(passes_[i], skipped) : passes_[i];
        }
    }
    const std::uint32_t n = std::max(1u, std::min(settings.budget, count));
    if (settings.prioritizeCamera)
    {
        selectByCamera(settings, n, converging, view, out);
    }
    else
    {
        selectSequential(n, converging ? target : 0u, out);
    }

    std::ranges::fill(chosen_, std::uint8_t{0});
    for (const std::uint32_t i : out)
    {
        chosen_[i] = 1;
        blank_[i] = 0;
        lastLargestGap_ = std::max(lastLargestGap_, ages_[i] + 1);
        passes_[i] = passes_[i] < target ? passes_[i] + 1 : passes_[i];
    }
    std::uint32_t pending = 0;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        ages_[i] = chosen_[i] != 0 ? 0u : ages_[i] + 1;
        pending += passes_[i] < target ? 1u : 0u;
    }
    pending_ = converging ? pending : count;
    if (converging && pending == 0)
    {
        active_ = false; // convergé : plus rien à capturer jusqu'au prochain changement
    }
}

void ProbeScheduler::selectSequential(std::uint32_t n, std::uint32_t target, std::vector<std::uint32_t> &out)
{
    // Tour à tour : chaque sonde reçoit autant de passages que les autres (à un près), toutes finissent ensemble.
    const auto count = static_cast<std::uint32_t>(positions_.size());
    if (target == 0)
    {
        // kContinuous (cuisson comprise) : le tour complet, sans regarder les passages.
        for (std::uint32_t k = 0; k < n; ++k)
        {
            out.push_back((cursor_ + k) % count);
        }
        cursor_ = (cursor_ + n) % count;
        return;
    }
    // kOnChange (revue de la PR #148) : d'abord les sondes en attente dans l'ordre du tour, puis le lot complété par les suivantes.
    // Pendant une convergence ordinaire, les sondes en attente sont celles qui suivent le curseur : même lot que le tour complet ;
    // après un défilement (relocate), les sondes entrées passent avant les convergées.
    std::uint32_t next = cursor_;
    for (std::uint32_t k = 0; k < count && out.size() < n; ++k)
    {
        const std::uint32_t i = (cursor_ + k) % count;
        if (passes_[i] < target)
        {
            out.push_back(i);
            next = (i + 1) % count;
        }
    }
    // Origine du complément figée (revue de la PR #148) : `next` avance à chaque ajout, `(next + k)` revisiterait une sonde.
    const std::uint32_t fill = next;
    for (std::uint32_t k = 0; k < count && out.size() < n; ++k)
    {
        const std::uint32_t i = (fill + k) % count;
        if (passes_[i] >= target)
        {
            out.push_back(i);
            next = (i + 1) % count;
        }
    }
    cursor_ = next;
}

void ProbeScheduler::selectByCamera(const ProbeScheduleSettings &settings, std::uint32_t n, bool converging, const ProbeScheduleView &view,
                                    std::vector<std::uint32_t> &out)
{
    const auto count = static_cast<std::uint32_t>(positions_.size());
    const std::uint32_t target = std::max(1u, settings.convergencePasses);
    const std::uint32_t maxAge = effectiveMaxAge(settings, count);
    const auto pending = [&](std::uint32_t i) { return !converging || passes_[i] < target; };

    // Score : (âge + 1) / (1 + distance en cellules)², distance doublée derrière la caméra.
    const float viewUnit = view.unit > 0.0f ? view.unit : 1.0f;
    const bool perProbe = units_.size() == count;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const glm::vec3 toProbe = positions_[i] - view.position;
        const float unit = perProbe && units_[i] > 0.0f ? units_[i] : viewUnit;
        float distance = glm::length(toProbe) / unit;
        if (glm::dot(toProbe, view.forward) < 0.0f)
        {
            distance *= 2.0f;
        }
        const float falloff = 1.0f + distance;
        scores_[i] = static_cast<float>(ages_[i] + 1) / (falloff * falloff);
    }
    const auto better = [&](std::uint32_t a, std::uint32_t b) { return scores_[a] != scores_[b] ? scores_[a] > scores_[b] : a < b; };
    // Échéance d'une sonde en attente : images (celle-ci comprise) avant qu'elle ne dépasse l'âge maximum (1 : maintenant). Au-delà
    // de `horizon`, (k - 1) × n >= sondes : une échéance aussi lointaine n'oblige jamais à rien ; elles partagent la dernière case
    // (tampon et boucle bornés par le nombre de sondes, pas par maxProbeAge).
    const std::uint32_t horizon = std::min(maxAge, (count + n - 1) / n + 1);
    const auto deadline = [&](std::uint32_t i) { return std::min(ages_[i] < maxAge ? maxAge - ages_[i] : 1u, horizon); };

    // 1. Échéances (EDF) : m = max_k (C(k) - (k - 1) × n), C(k) = sondes en attente d'échéance <= k. Prendre maintenant les m plus
    //    pressées garde, pour l'image suivante, C(k) <= k × n pour tout k : aucune échéance ne sera manquée.
    buckets_.resize(std::size_t{horizon} + 1); // capacité gardée d'une image à l'autre
    std::ranges::fill(buckets_, 0u);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        if (pending(i))
        {
            ++buckets_[deadline(i)];
        }
    }
    std::uint32_t mandatory = 0;
    std::uint32_t threshold = 0; // plus petite échéance k telle que C(k) >= mandatory
    {
        std::uint64_t cumulative = 0;
        for (std::uint32_t k = 1; k <= horizon; ++k)
        {
            cumulative += buckets_[k];
            const std::uint64_t allowed = std::uint64_t{k - 1} * n;
            if (cumulative > allowed)
            {
                mandatory = std::max(mandatory, static_cast<std::uint32_t>(std::min<std::uint64_t>(cumulative - allowed, n)));
            }
        }
        cumulative = 0;
        for (std::uint32_t k = 1; k <= horizon && mandatory > 0; ++k)
        {
            cumulative += buckets_[k];
            if (cumulative >= mandatory)
            {
                threshold = k;
                break;
            }
        }
    }
    std::ranges::fill(chosen_, std::uint8_t{0});
    const auto take = [&](std::uint32_t i)
    {
        out.push_back(i);
        chosen_[i] = 1;
    };
    // Plus pressées que le seuil : toutes ; au seuil : les meilleurs scores.
    candidates_.clear();
    for (std::uint32_t i = 0; i < count && mandatory > 0; ++i)
    {
        if (!pending(i))
        {
            continue;
        }
        const std::uint32_t d = deadline(i);
        if (d < threshold)
        {
            take(i);
        }
        else if (d == threshold)
        {
            candidates_.push_back(i);
        }
    }
    const auto takeBest = [&](std::uint32_t wanted)
    {
        const auto k = std::min<std::size_t>(wanted, candidates_.size());
        std::partial_sort(candidates_.begin(), candidates_.begin() + static_cast<std::ptrdiff_t>(k), candidates_.end(), better);
        for (std::size_t j = 0; j < k; ++j)
        {
            take(candidates_[j]);
        }
    };
    if (mandatory > out.size())
    {
        takeBest(mandatory - static_cast<std::uint32_t>(out.size()));
    }

    // 2. Le reste du budget : les sondes en attente de meilleur score (proches de la caméra, devant elle, anciennes).
    candidates_.clear();
    for (std::uint32_t i = 0; i < count; ++i)
    {
        if (chosen_[i] == 0 && pending(i))
        {
            candidates_.push_back(i);
        }
    }
    if (out.size() < n)
    {
        takeBest(n - static_cast<std::uint32_t>(out.size()));
    }
    // 3. kOnChange : lot complété par des sondes déjà convergées (même taille de lot pendant toute la phase : le graphe de passes
    //    n'est pas reconstruit ; une capture de plus ne fait que converger davantage).
    if (out.size() < n)
    {
        candidates_.clear();
        for (std::uint32_t i = 0; i < count; ++i)
        {
            if (chosen_[i] == 0)
            {
                candidates_.push_back(i);
            }
        }
        takeBest(n - static_cast<std::uint32_t>(out.size()));
    }
}

} // namespace orosmo::renderer
