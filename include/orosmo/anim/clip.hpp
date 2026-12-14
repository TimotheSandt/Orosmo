// ANIM-02 : clips d'animation. Un `Clip` lit une animation glTF (`assets::AnimationData`) : pistes de translation, rotation et
// échelle par nœud, interpolations STEP, LINEAR (slerp pour la rotation) et CUBICSPLINE (Hermite de glTF), et porte des
// événements nommés à des temps donnés. Les pistes `weights` (cibles de forme, ANIM-05) sont ignorées.
#pragma once

#include "orosmo/anim/pose.hpp"
#include "orosmo/assets/model.hpp"
#include "orosmo/core/error.hpp"

#include <span>
#include <string>
#include <vector>

namespace orosmo::anim
{

enum class LoopMode : std::uint8_t
{
    kOnce, // le temps s'arrête à la fin (dernière pose tenue)
    kLoop, // le temps revient à 0
};

struct AnimationEvent
{
    float time = 0.0f;
    std::string name;
};

class Clip
{
  public:
    // kOutOfRange : animation absente ; kParse : piste qui vise un nœud absent ou au nombre de valeurs faux.
    static core::Result<Clip> fromModel(const assets::Model &model, std::size_t animation);
    static core::Result<Clip> fromData(assets::AnimationData data, std::size_t nodeCount);

    const std::string &name() const noexcept { return data_.name; }
    float duration() const noexcept { return data_.duration; }
    std::size_t nodeCount() const noexcept { return nodeCount_; }
    const assets::AnimationData &data() const noexcept { return data_; }

    // ANIM-07 (niveaux de détail d'un modèle animé) : le même clip pour un autre modèle. `nodes[i]` est le nœud de l'autre modèle
    // qui reçoit les pistes du nœud `i` de celui-ci (-1 : pistes retirées, os absent du niveau réduit) ; `nodeCount` : nœuds de
    // l'autre modèle. Même nom, même durée, mêmes événements. kInvalidArgument : `nodes` n'a pas `nodeCount()` valeurs, ou vise
    // un nœud hors de `nodeCount`. Une piste `kWeights` (ignorée, ANIM-05) dont le nœud est hors limites est retirée.
    core::Result<Clip> remapped(std::span<const int> nodes, std::size_t nodeCount) const;
    // ANIM-07 : le même clip étiré (ou resserré) à `duration` secondes : temps des clés et des événements multipliés par
    // duration / duration() (calcul en double, bornés à [0, duration]), tangentes CUBICSPLINE divisées d'autant et bornées aux
    // valeurs finies (même courbe, parcourue plus vite ou plus lentement). Depuis une durée nulle : la pose du clip tenue jusqu'à
    // `duration` ; vers 0 : clés et événements à 0. Une durée (avant ou après) négative ou non finie : le clip tel quel.
    Clip stretched(float duration) const;

    // Événement au temps `time` (borné à [0, duration]) ; gardés triés par temps.
    void addEvent(float time, std::string name);
    const std::vector<AnimationEvent> &events() const noexcept { return events_; }

    // Écrit les nœuds animés de `pose` au temps `time` (borné à [0, duration]) ; les nœuds sans piste ne changent pas.
    // kInvalidArgument si la pose n'a pas `nodeCount()` nœuds.
    core::Result<> sample(float time, Pose &pose) const;
    // API-39 (lot 2) : 1 pour chaque nœud qu'une piste de translation, rotation ou échelle anime, 0 sinon (`nodeCount()` valeurs) ;
    // le masque des couches qui ne touchent que les os du clip (`LayerBones::kAnimated`).
    std::vector<float> animatedNodes() const;

    // Ajoute à `out` les événements franchis en avançant de `from` (exclu) à `to` (inclus). `laps` : nombre de tours de boucle
    // faits (0 : sans bouclage). Les événements sortent dans l'ordre du parcours. Avec laps >= 1 : (from, duration], puis laps-1 passages complets, puis [0, to] ; un événement
    // est donc restitué une fois par franchissement (2,25 s d'avance sur un clip d'1 s depuis 0,25 : le marqueur 0,75 sort 2 fois).
    // Un `from` négatif inclut les événements à 0 (premier passage).
    void collectEvents(float from, float to, std::size_t laps, std::vector<AnimationEvent> &out) const;

  private:
    assets::AnimationData data_;
    std::size_t nodeCount_ = 0;
    std::vector<AnimationEvent> events_;
};

// Temps local d'un clip après avoir avancé : borné (kOnce) ou ramené dans [0, duration) (kLoop). `laps` compte les tours de boucle
// faits (`wrapped` : laps > 0).
// Plafond de `ClipTime::laps` (entrées extrêmes : delta énorme, durée minuscule, temps non fini).
inline constexpr std::size_t kMaxLaps = 4096;
struct ClipTime
{
    float time = 0.0f;
    bool wrapped = false;
    std::size_t laps = 0;
    bool finished = false; // kOnce : la fin est atteinte
};
ClipTime advanceClipTime(float time, float delta, float duration, LoopMode mode);

} // namespace orosmo::anim
