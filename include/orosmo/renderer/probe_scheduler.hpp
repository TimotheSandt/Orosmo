// M10 L6b (REN-15) : ordonnanceur des captures des sondes de l'éclairage global (décision A136 de l'auteur, 2026-12-10, points 5 et 7).
// Code CPU seul, sans GPU (tests/renderer/probe_scheduler_tests.cpp) ; `GiFeature` en tire chaque image les sondes à capturer.
//
// Deux modes (`GiUpdateMode`, comme le « Refresh Mode » d'une Reflection Probe d'Unity, « Every Frame » / « On Demand », ou
// `UPDATE_ALWAYS` / `UPDATE_ONCE` de Godot) :
//   - kContinuous : une phase de mise à jour sans fin, `budget` sondes par image (ancien comportement de L6) ;
//   - kOnChange (hybride) : rien n'est capturé tant que rien ne change ; `wake()` (un changement détecté) ouvre une phase qui dure
//     jusqu'à ce que chaque sonde ait été capturée `convergencePasses` fois depuis le dernier changement, puis l'ordonnanceur se
//     rendort. Une sonde sans valeur d'avant (jamais capturée) n'a pas de fondu à faire : elle saute `fadePasses` captures.
//
// Ordre (`prioritizeCamera`) :
//   - faux : tour à tour dans l'ordre des indices (L6, déterministe ; la cuisson de L7 l'impose) ;
//   - vrai : d'abord les sondes proches de la caméra et devant elle (score (âge + 1) / (1 + distance en cellules)², une sonde
//     derrière la caméra compte double distance), avec une GARANTIE D'ÂGE : pendant une phase, aucune sonde en attente ne reste plus
//     de `effectiveMaxAge()` images sans capture. Chaque image, les sondes dont l'échéance l'exige sont prises d'abord (au plus
//     juste : le nombre minimal qui garde toutes les échéances tenables, ordonnancement « au plus tôt l'échéance », EDF), le reste
//     du budget va au score. L'ordre dépend de la caméra mais reste reproductible : mêmes positions de caméra, mêmes sondes (aucune
//     horloge ni hasard ; égalités départagées par l'indice).
//
// Invariant de `gi_project.comp` : une sonde n'apparaît jamais deux fois dans un lot (vérifié par les tests).
//
// Plusieurs grilles (M10 bis L12, G966) : les positions de toutes les grilles mises bout à bout partagent un budget, la priorité caméra
// et l'âge maximum ; la distance de chaque sonde se compte en cellules de sa grille (`units`). `rebuild` garde l'état des sondes qui
// restent quand une grille est ajoutée ou retirée ; `relocate` déplace les sondes d'une cascade qui défile et ne redemande des
// captures que pour elles. Un âge maximum par grille demanderait une échéance par sonde (non codé, G1175).
#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace orosmo::renderer
{

// Plus grand âge maximum accepté (images ; environ 18 min à 60 images/s). `GiSettings::maxProbeAge` au-delà est refusé
// (kInvalidArgument) ; `ProbeScheduler` le ramène à cette borne.
inline constexpr std::uint32_t kMaxProbeAgeLimit = 65535;

enum class GiUpdateMode : std::uint8_t
{
    kContinuous, // recapture sans fin (L6)
    kOnChange,   // hybride : capture après un changement, jusqu'à convergence, puis plus rien
};

struct ProbeScheduleSettings
{
    std::uint32_t budget = 8; // sondes par image (au plus le nombre de sondes)
    GiUpdateMode mode = GiUpdateMode::kOnChange;
    std::uint32_t convergencePasses = 1; // kOnChange : captures de chaque sonde après un changement avant de se rendormir (>= 1)
    std::uint32_t fadePasses = 0; // kOnChange : parmi elles, celles du fondu, comptées comme faites pour une sonde sans valeur d'avant
    bool prioritizeCamera = true;
    std::uint32_t maxProbeAge = 120; // images ; ramené à kMaxProbeAgeLimit, relevé à ceil(sondes / budget) si plus petit
};

// Caméra de l'image : position, direction de visée (unitaire), unité de distance (la plus petite cellule de la grille).
struct ProbeScheduleView
{
    glm::vec3 position{0.0f};
    glm::vec3 forward{0.0f, 0.0f, -1.0f};
    float unit = 1.0f;
};

class ProbeScheduler
{
  public:
    // Nouvelle grille (positions copiées) : phase ouverte, tout est à capturer. M10 bis L12 : `units` (vide, ou une par sonde) donne
    // l'unité de distance de chaque sonde (la plus petite cellule de sa grille) ; vide : celle de la vue (`ProbeScheduleView::unit`).
    void reset(std::span<const glm::vec3> positions, std::span<const float> units = {});
    // M10 bis L12 : nouvelles positions (et unités) ; la sonde i reprend l'état (âge, passages) de l'ancienne sonde `from[i]`, ou
    // attend des captures si `from[i]` est négatif (sonde nouvelle : une phase s'ouvre ; kProbeWithValue : nouvelle ici, mais avec une
    // valeur d'avant, chargée). L'ordre tour à tour repart de 0.
    static constexpr std::int64_t kProbeWithValue = -2;
    void rebuild(std::span<const glm::vec3> positions, std::span<const float> units, std::span<const std::int64_t> from);
    // M10 bis L12 : sondes déplacées (cascade qui défile) : nouvelle position, âge remis à zéro, `passesDone` passages comptés comme
    // faits (kOnChange : elles attendent convergencePasses − passesDone captures ; les autres sondes ne bougent pas). Ouvre une phase
    // si l'ordonnanceur dormait, sans réveiller les autres sondes.
    void relocate(std::span<const std::uint32_t> probes, std::span<const glm::vec3> positions, std::uint32_t passesDone);
    void clear() noexcept;
    // Un changement : ouvre une phase (endormi) ou la relance (chaque sonde redemande `convergencePasses` captures ; l'âge des
    // sondes encore en attente est gardé, pour que la garantie d'âge tienne sous des changements continus).
    void wake() noexcept;
    // Recommence au début (ordre tour à tour depuis la sonde 0) et ouvre une phase : `GiFeature::invalidate`, cuisson.
    void restart() noexcept;

    // Sondes de cette image (`out` vidé puis rempli, au plus `budget`, chacune une fois) ; vide si endormi. Après l'appel, `active()`
    // dit si la phase continue à l'image suivante.
    void select(const ProbeScheduleSettings &settings, const ProbeScheduleView &view, std::vector<std::uint32_t> &out);

    bool active() const noexcept { return active_; }
    std::uint32_t probeCount() const noexcept { return static_cast<std::uint32_t>(positions_.size()); }
    // Sondes qui attendent encore des captures dans la phase (kOnChange) ; toutes en kContinuous.
    std::uint32_t pendingCount() const noexcept { return pending_; }
    // Images sans capture de la sonde depuis sa dernière capture (ou depuis l'ouverture de la phase).
    std::uint32_t age(std::uint32_t probe) const noexcept { return ages_[probe]; }
    std::uint32_t passes(std::uint32_t probe) const noexcept { return passes_[probe]; }
    // Plus grand écart (images) entre deux captures d'une même sonde observé à la dernière image (âge + 1 des sondes prises) ; 0 sans
    // capture.
    std::uint32_t lastLargestGap() const noexcept { return lastLargestGap_; }
    // Âge maximum réellement garanti : max(min(maxProbeAge, kMaxProbeAgeLimit), ceil(sondes / budget)).
    static std::uint32_t effectiveMaxAge(const ProbeScheduleSettings &settings, std::uint32_t probeCount) noexcept;
    // Fondu d'un changement en kOnChange (G1330). La capture d'une sonde ne dépend que de la scène et de la grille : aucun bruit à
    // moyenner, l'hystérésis ne sert qu'à étaler le changement. Le fondu est donc linéaire : chaque capture avance d'au plus
    // 1 - `hysteresis` du changement (le pas de la première), la valeur d'avant a disparu après ceil(1 / (1 - hysteresis)) captures,
    // et les suivantes sont prises telles quelles (un rebond de plus chacune).
    // Part de l'ancienne valeur gardée par la capture `pass` (0 : la première après le changement) ; `passes` captures en tout : si
    // le fondu n'y tient pas, son pas s'allonge pour finir avec elles.
    static float fadeHysteresis(std::uint32_t pass, std::uint32_t passes, float hysteresis) noexcept;
    // Captures qui gardent une part de l'ancienne valeur (6 à 0,85 ; 1 à 0,5 ; 0 à 0).
    static std::uint32_t fadePassesFor(float hysteresis) noexcept;
    // Nombre de captures par sonde après un changement : `convergencePasses` s'il est donné, sinon (0) déduit de l'hystérésis
    // (voir GiSettings::convergencePasses).
    static std::uint32_t convergencePassesFor(std::uint32_t convergencePasses, float hysteresis) noexcept;

  private:
    // target : passages visés en kOnChange (sondes en attente d'abord), 0 en kContinuous (tour complet).
    void selectSequential(std::uint32_t n, std::uint32_t target, std::vector<std::uint32_t> &out);
    void selectByCamera(const ProbeScheduleSettings &settings, std::uint32_t n, bool converging, const ProbeScheduleView &view,
                        std::vector<std::uint32_t> &out);

    std::vector<glm::vec3> positions_;
    std::vector<float> units_; // M10 bis L12 : unité de distance par sonde (vide : celle de la vue)
    std::vector<std::uint32_t> ages_;
    std::vector<std::uint32_t> passes_; // captures depuis le dernier changement (kOnChange)
    std::vector<std::uint8_t> blank_;   // 1 : sonde sans valeur d'avant (pas de fondu : `fadePasses` comptées comme faites)
    std::uint32_t cursor_ = 0;          // ordre tour à tour
    std::uint32_t pending_ = 0;
    std::uint32_t lastLargestGap_ = 0;
    bool active_ = false;
    bool restartPasses_ = false; // `wake` pendant une phase : remise à zéro des passages à la prochaine sélection
    bool fresh_ = false;         // `wake` endormi ou `reset` : âges remis à zéro à la prochaine sélection
    // Tampons réutilisés (aucune allocation par image une fois la taille atteinte). `buckets_` : une case par échéance utile,
    // au plus ceil(sondes / budget) + 2, quel que soit maxProbeAge.
    std::vector<std::uint32_t> buckets_;
    std::vector<std::uint32_t> candidates_;
    std::vector<float> scores_;
    std::vector<std::uint8_t> chosen_;
};

} // namespace orosmo::renderer
