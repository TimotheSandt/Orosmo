// API-39 (lot 2) : couches d'animation. Par-dessus une pose de base (le clip du corps entier d'`AnimatedModel`, couche 0), une
// pile de couches numérotées à partir de 1, appliquées dans l'ordre de leurs numéros. Chaque couche joue un clip (temps, boucle,
// vitesse), avec un poids, un fondu d'entrée et de sortie, un masque d'os facultatif, en remplacement (`blendPoses` avec masque)
// ou en additif (`additiveDelta` depuis la première image du clip, puis `applyAdditive`). Tout est déterministe : le temps est
// fourni par `advance`, sans horloge ni aléa.
//
//     LayerStack layers(model, clips);                            // `clips` doit survivre à la pile
//     layers.play(1, "salut", 0.2f, {.bones = LayerBones::kAnimated, .only = {"epaule_d"}});
//     layers.play(2, "respire", 0.5f, {.blend = LayerBlend::kAdditive, .weight = 0.5f});
//     layers.advance(dt);
//     layers.apply(pose);                                         // `pose` : la base ; elle reçoit les couches
//
// Fondu dans une couche : chaque clip a sa part (0 à 1) ; le nouveau monte de 0 à 1, ceux qu'il remplace descendent de la part
// qu'ils avaient vers 0, chacun à son rythme, puis disparaissent. En remplacement, les clips d'une couche se mélangent nœud par
// nœud au prorata de leurs parts (et masques) avant d'être posés sur ce qui est en dessous : la base ne passe pas entre eux là
// où leurs masques se recouvrent. Une couche qui part de rien monte de 0 à son poids ; arrêtée en fondu, elle descend à 0 puis
// disparaît. Un fondu interrompu repart de la part atteinte : jamais de saut.
#pragma once

#include "orosmo/anim/clip.hpp"
#include "orosmo/anim/pose.hpp"
#include "orosmo/assets/model.hpp"
#include "orosmo/core/error.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace orosmo::anim
{

struct PlayOptions
{
    LoopMode loop = LoopMode::kLoop;
    float speed = 1.0f;
    friend bool operator==(const PlayOptions &, const PlayOptions &) = default;
};

enum class LayerBlend : std::uint8_t
{
    kReplace,  // la pose du clip remplace celle d'en dessous, au poids de la couche (et du masque)
    kAdditive, // la différence du clip à sa première image s'ajoute à celle d'en dessous, au poids de la couche
};

enum class LayerBones : std::uint8_t
{
    kAll,      // tous les nœuds du modèle (ceux que le clip n'anime pas prennent leur pose de repos)
    kAnimated, // seulement les nœuds que le clip anime (`Clip::animatedNodes`)
};

struct LayerOptions
{
    PlayOptions play{};
    LayerBlend blend = LayerBlend::kReplace;
    float weight = 1.0f; // >= 0 ; borné à 1 en remplacement
    LayerBones bones = LayerBones::kAll;
    std::vector<std::string> only{}; // restreint aux nœuds de ces noms et à leurs descendants (vide : pas de restriction)
    friend bool operator==(const LayerOptions &, const LayerOptions &) = default;
};

// Un clip d'une couche, par son nom (un autre modèle aux mêmes noms le reprend : niveaux de détail).
struct LayerClip
{
    std::string clip;
    float time = 0.0f;
    LayerOptions options{};
    bool leaving = false;      // arrêté ou remplacé : sa part descend vers 0, puis il disparaît
    float fadeStart = 1.0f;    // sa part au début de son fondu, dans [0, 1]
    float fadeElapsed = 0.0f;
    float fadeDuration = 0.0f; // 0 : pas de fondu (part 1)
    // Sa part maintenant : de `fadeStart` vers 1 (ou 0 s'il s'en va) en `fadeDuration` secondes.
    float part() const noexcept;
};

// L'état d'une couche : ceux qui s'en vont d'abord, puis le clip joué (le dernier, s'il ne s'en va pas).
struct LayerPlayback
{
    int layer = 1;
    std::vector<LayerClip> clips;
};

class LayerStack
{
  public:
    LayerStack() = default;
    // `clips` (ceux de `model`) doit survivre à la pile ; noms et parents des nœuds et pose de repos sont copiés.
    LayerStack(const assets::Model &model, const std::vector<Clip> &clips);

    // Joue `clip` sur la couche `layer` (>= 1) depuis 0, en fondu de `fadeSeconds` depuis ce que la couche montrait (rien : la
    // couche monte de 0 à son poids). kInvalidArgument : couche < 1, valeur non finie, poids négatif ; kNotFound : clip ou nœud
    // de `only` absent. En cas d'erreur, rien ne change.
    core::Result<> play(int layer, std::string_view clip, float fadeSeconds = 0.0f, const LayerOptions &options = {});
    // Arrête la couche : tout de suite (0) ou en fondu vers rien. Sans clip sur la couche : rien. kInvalidArgument (non fini).
    core::Result<> stop(int layer, float fadeSeconds = 0.0f);
    // Toutes les couches, de même.
    core::Result<> stopAll(float fadeSeconds = 0.0f);
    void clear() noexcept { layers_.clear(); }

    // Avance temps et fondus de `dt` secondes (>= 0, fini : à vérifier par l'appelant) ; les fondus finis sont retirés.
    void advance(float dt);
    // Applique les couches à `pose` (une transformation par nœud), dans l'ordre de leurs numéros.
    core::Result<> apply(Pose &pose) const;

    // État par noms, et sa reprise : un clip ou un nœud que ce modèle n'a pas laisse la couche inerte (gardée par son nom, sans
    // effet, son temps arrêté) au lieu de l'effacer, pour qu'un autre modèle qui l'a la reprenne. kInvalidArgument (non fini).
    std::vector<LayerPlayback> playback() const;
    core::Result<> setPlayback(std::span<const LayerPlayback> layers);

    bool empty() const noexcept { return layers_.empty(); }
    // Couches qui jouent un clip (pas celles qui descendent vers rien), dans l'ordre.
    std::vector<int> playing() const;
    // La plus petite couche >= `from` (et >= 1) sans rien (ni clip ni fondu de sortie). API-41 : `from` (l'API simple garde la
    // couche 1 pour `play`, ses couches libres partent de 2).
    int freeLayer(int from = 1) const;
    const std::string &clip(int layer) const; // vide : aucun
    float time(int layer) const;
    bool inTransition(int layer) const;
    // Clip joué une fois (kOnce) arrivé à sa fin (comme `AnimatedModel::finished`) ; faux pour une couche inerte.
    bool finished(int layer) const;
    // Vitesse et mode du clip de la couche, changés sans le relancer. kInvalidArgument (non fini).
    core::Result<> setSpeed(int layer, float speed);
    void setLoop(int layer, LoopMode loop) noexcept;

  private:
    struct Entry
    {
        LayerClip state;
        int clip = -1;           // -1 : inerte (clip absent de ce modèle)
        std::vector<float> mask; // un poids par nœud
        Pose reference;          // additif : le clip à sa première image
    };
    struct Layer
    {
        int index = 1;
        std::vector<Entry> entries; // ceux qui s'en vont, puis le clip joué
        Entry *current() noexcept;
        const Entry *current() const noexcept;
    };
    core::Result<Entry> makeEntry(const LayerClip &state, bool strict) const;
    Layer *find(int layer) noexcept;
    const Layer *find(int layer) const noexcept;
    Layer &slot(int layer);
    core::Result<Pose> sampled(const Entry &entry) const;

    const std::vector<Clip> *clips_ = nullptr;
    std::vector<std::string> names_;
    std::vector<int> parents_;
    Pose rest_;
    std::vector<Layer> layers_; // triées par numéro
};

} // namespace orosmo::anim
