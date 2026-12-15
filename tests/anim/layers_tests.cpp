// API-39 (lot 2) : couches d'animation (`LayerStack`), sans GPU. Remplacement sur les os que le clip anime (masque, `only` et
// descendants), additif depuis la première image avec un poids, ordre des numéros ; fondu d'entrée depuis rien, fondu dans une
// couche sans laisser passer la base, fondu de sortie puis couche libre, fondu interrompu sans saut ; fin d'un clip joué une
// fois, vitesse et boucle en place, `freeLayer`, état porté (couche inerte gardée par son nom) ; erreurs sans changement.
#include <doctest/doctest.h>

#include <orosmo/anim/clip.hpp>
#include <orosmo/anim/layers.hpp>
#include <orosmo/anim/pose.hpp>
#include <orosmo/assets/model.hpp>

#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace an = orosmo::anim;
namespace as = orosmo::assets;
using orosmo::core::ErrorCode;

namespace
{

// Un clip d'une seconde qui déplace chacun des `nodes` en X, de `from` à `to` (linéaire).
as::AnimationData slide(const char *name, std::vector<int> nodes, float from, float to)
{
    as::AnimationData data;
    data.name = name;
    data.duration = 1.0f;
    for (const int node : nodes)
    {
        as::AnimationChannel c;
        c.node = node;
        c.path = as::AnimationPath::kTranslation;
        c.interpolation = as::Interpolation::kLinear;
        c.componentCount = 3;
        c.times = {0.0f, 1.0f};
        c.values = {from, 0.0f, 0.0f, to, 0.0f, 0.0f};
        data.channels.push_back(std::move(c));
    }
    return data;
}

// Squelette : racine (0) ; dos (1) sous elle ; bras (2) sous le dos ; main (3) sous le bras ; jambe (4) sous la racine.
// Clips : « walk » (dos 0 → 1, jambe 0 → 2), « wave » (bras et main 0 → 1), « wave2 » (bras et main 0 → -1), « breathe » (dos
// 0,5 → 1,5 : additif, sa différence à sa première image va de 0 à 1).
as::Model body(bool withWave = true)
{
    as::Model m;
    m.nodes.resize(5);
    const char *names[] = {"root", "spine", "arm", "hand", "leg"};
    const int parents[] = {-1, 0, 1, 2, 0};
    for (std::size_t i = 0; i < 5; ++i)
    {
        m.nodes[i].name = names[i];
        m.nodes[i].parent = parents[i];
    }
    m.nodes[0].children = {1, 4};
    m.nodes[1].children = {2};
    m.nodes[2].children = {3};
    m.animations.push_back(slide("walk", {1, 4}, 0.0f, 1.0f));
    m.animations.back().channels[1].values = {0.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0.0f};
    if (withWave)
    {
        m.animations.push_back(slide("wave", {2, 3}, 0.0f, 1.0f));
        m.animations.push_back(slide("wave2", {2, 3}, 0.0f, -1.0f));
    }
    m.animations.push_back(slide("breathe", {1}, 0.5f, 1.5f));
    return m;
}

std::vector<an::Clip> clipsOf(const as::Model &m)
{
    std::vector<an::Clip> out;
    for (std::size_t i = 0; i < m.animations.size(); ++i)
    {
        auto clip = an::Clip::fromModel(m, i);
        REQUIRE(clip.has_value());
        out.push_back(std::move(*clip));
    }
    return out;
}

// Pose de base : chaque nœud décalé en X de 10 × (indice + 1) (la base « se voit » partout où une couche la laisse passer).
an::Pose base()
{
    an::Pose p;
    p.nodes.resize(5);
    for (std::size_t i = 0; i < 5; ++i)
        p.nodes[i].translation.x = 10.0f * static_cast<float>(i + 1);
    return p;
}

// X de chaque nœud après les couches.
std::vector<float> xs(const an::LayerStack &layers)
{
    an::Pose p = base();
    REQUIRE(layers.apply(p).has_value());
    std::vector<float> out;
    for (const an::Transform &t : p.nodes)
        out.push_back(t.translation.x);
    return out;
}

void near(const std::vector<float> &got, const std::vector<float> &want)
{
    REQUIRE(got.size() == want.size());
    for (std::size_t i = 0; i < got.size(); ++i)
    {
        INFO("node ", i);
        CHECK(got[i] == doctest::Approx(want[i]).epsilon(1e-5));
    }
}

template <typename R> ErrorCode errorOf(const R &result)
{
    REQUIRE_FALSE(result.has_value());
    return result.error().code;
}

} // namespace

TEST_SUITE("anim/layers")
{
    TEST_CASE(
        "API-39 layers: replace on the bones the clip animates, over the base ; additive from its first picture, with a weight ; by number")
    {
        const as::Model model = body();
        const std::vector<an::Clip> clips = clipsOf(model);
        CHECK(clips[0].animatedNodes() == std::vector<float>{0, 1, 0, 0, 1});
        an::LayerStack layers(model, clips);
        CHECK(layers.empty());
        near(xs(layers), {10, 20, 30, 40, 50}); // rien : la base

        // Remplacement sur les os du clip (bras, main) ; le reste garde la base.
        REQUIRE(layers.play(1, "wave", 0.0f, {.bones = an::LayerBones::kAnimated}).has_value());
        near(xs(layers), {10, 20, 0, 0, 50});
        layers.advance(0.5f);
        near(xs(layers), {10, 20, 0.5f, 0.5f, 50});
        CHECK(layers.clip(1) == "wave");
        CHECK(layers.time(1) == doctest::Approx(0.5f));

        // Additif par-dessus (couche 2), poids 0,5 : le dos reçoit la moitié de la différence à la première image.
        REQUIRE(layers.play(2, "breathe", 0.0f, {.blend = an::LayerBlend::kAdditive, .weight = 0.5f, .bones = an::LayerBones::kAnimated})
                    .has_value());
        layers.advance(0.4f);
        near(xs(layers), {10, 20.0f + 0.5f * 0.4f, 0.9f, 0.9f, 50});
        CHECK(layers.playing() == std::vector<int>{1, 2});
        CHECK(layers.freeLayer() == 3);

        // Tous les nœuds (kAll) : ceux que le clip n'anime pas prennent leur pose de repos (0 ici).
        REQUIRE(layers.play(1, "wave", 0.0f).has_value());
        near(xs(layers), {0, 0.0f + 0.5f * 0.4f, 0, 0, 0}); // la couche 2 s'ajoute encore au dos, après
        // `only` : ces nœuds et leurs descendants, parmi ceux que le clip anime.
        REQUIRE(layers.play(1, "wave", 0.0f, {.bones = an::LayerBones::kAnimated, .only = {"hand"}}).has_value());
        near(xs(layers), {10, 20.2f, 30, 0, 50});
        REQUIRE(layers.play(1, "walk", 0.0f, {.bones = an::LayerBones::kAnimated, .only = {"spine"}}).has_value());
        layers.advance(0.5f);
        near(xs(layers), {10, 0.5f + 0.5f * 0.9f, 30, 40, 50}); // le dos seulement (la jambe n'est pas sous lui)

        // Erreurs : rien ne change.
        const std::vector<an::LayerPlayback> before = layers.playback();
        CHECK((errorOf(layers.play(1, "nope")) == ErrorCode::kNotFound));
        CHECK((errorOf(layers.play(1, "wave", 0.0f, {.only = {"tail"}})) == ErrorCode::kNotFound));
        CHECK((errorOf(layers.play(0, "wave")) == ErrorCode::kInvalidArgument));
        CHECK((errorOf(layers.play(1, "wave", 0.0f, {.weight = -1.0f})) == ErrorCode::kInvalidArgument));
        CHECK((errorOf(layers.play(1, "wave", std::numeric_limits<float>::infinity())) == ErrorCode::kInvalidArgument));
        CHECK((errorOf(layers.stop(1, std::numeric_limits<float>::quiet_NaN())) == ErrorCode::kInvalidArgument));
        CHECK(layers.playback().size() == before.size());
        CHECK(layers.clip(1) == "walk");
        an::Pose wrong;
        CHECK((errorOf(layers.apply(wrong)) == ErrorCode::kInvalidArgument));
    }

    TEST_CASE("API-39 layers: fade in from nothing, a fade inside a layer without the base, fade out then free ; an interrupted fade does "
              "not jump")
    {
        const as::Model model = body();
        const std::vector<an::Clip> clips = clipsOf(model);
        an::LayerStack layers(model, clips);
        const an::LayerOptions arm{.bones = an::LayerBones::kAnimated};

        // Monte de 0 à 1 en 0,4 s : au milieu, moitié base, moitié clip.
        REQUIRE(layers.play(1, "wave", 0.4f, arm).has_value());
        CHECK(layers.inTransition(1));
        near(xs(layers), {10, 20, 30, 40, 50});
        layers.advance(0.2f);
        near(xs(layers), {10, 20, 0.5f * 30 + 0.5f * 0.2f, 0.5f * 40 + 0.5f * 0.2f, 50});
        layers.advance(0.3f);
        CHECK_FALSE(layers.inTransition(1));
        near(xs(layers), {10, 20, 0.5f, 0.5f, 50});

        // Fondu dans la couche, mêmes os : de l'un à l'autre, la base (30, 40) ne passe pas.
        REQUIRE(layers.play(1, "wave2", 0.4f, arm).has_value());
        layers.advance(0.2f); // wave à 0,7 ; wave2 à 0,2 ; t = 0,5
        near(xs(layers), {10, 20, 0.5f * 0.7f - 0.5f * 0.2f, 0.5f * 0.7f - 0.5f * 0.2f, 50});
        layers.advance(0.2f);
        near(xs(layers), {10, 20, -0.4f, -0.4f, 50});

        // Arrêt en fondu : descend vers la base, puis la couche est libre.
        REQUIRE(layers.stop(1, 0.4f).has_value());
        CHECK(layers.clip(1).empty());
        CHECK(layers.playing().empty());
        CHECK(layers.freeLayer() == 2); // la couche 1 descend encore : pas libre
        layers.advance(0.2f);
        near(xs(layers), {10, 20, 0.5f * 30 - 0.5f * 0.6f, 0.5f * 40 - 0.5f * 0.6f, 50});
        REQUIRE(layers.stop(1, 0.4f).has_value()); // déjà en fondu de sortie : rien
        layers.advance(0.3f);
        CHECK(layers.empty());
        CHECK(layers.freeLayer() == 1);
        near(xs(layers), {10, 20, 30, 40, 50});

        // Un fondu interrompu repart du poids atteint : la pose ne saute pas au changement.
        REQUIRE(layers.play(1, "wave", 0.4f, arm).has_value());
        layers.advance(0.1f);
        const std::vector<float> at = xs(layers);
        REQUIRE(layers.play(1, "wave2", 0.4f, arm).has_value());
        near(xs(layers), at);
        REQUIRE(layers.stop(1, 0.4f).has_value());
        near(xs(layers), at);
        REQUIRE(layers.stop(1).has_value()); // déjà en fondu de sortie : rien
        near(xs(layers), at);
        REQUIRE(layers.play(1, "wave", 0.0f, arm).has_value());
        REQUIRE(layers.stop(1).has_value()); // tout de suite
        CHECK(layers.empty());

        // stopAll : chaque couche, de même.
        REQUIRE(layers.play(1, "wave", 0.0f, arm).has_value());
        REQUIRE(layers.play(3, "walk", 0.0f, {.bones = an::LayerBones::kAnimated}).has_value());
        CHECK(layers.freeLayer() == 2);
        CHECK(layers.freeLayer(2) == 2); // API-41 : à partir d'une couche donnée
        CHECK(layers.freeLayer(3) == 4);
        CHECK(layers.freeLayer(0) == 2); // jamais sous 1
        CHECK(layers.freeLayer(7) == 7);
        REQUIRE(layers.stopAll(0.2f).has_value());
        CHECK(layers.playing().empty());
        layers.advance(0.2f);
        CHECK(layers.empty());
    }

    TEST_CASE("API-39 layers: the end of a clip played once, speed and loop in place, the state carried (a layer kept inert by name)")
    {
        const as::Model model = body();
        const std::vector<an::Clip> clips = clipsOf(model);
        an::LayerStack layers(model, clips);
        an::LayerOptions once{.bones = an::LayerBones::kAnimated};
        once.play.loop = an::LoopMode::kOnce;
        REQUIRE(layers.play(1, "wave", 0.0f, once).has_value());
        layers.advance(0.6f);
        CHECK_FALSE(layers.finished(1));
        layers.advance(0.6f);
        CHECK(layers.finished(1));
        CHECK(layers.time(1) == doctest::Approx(1.0f));
        near(xs(layers), {10, 20, 1, 1, 50}); // sa dernière pose est tenue (la couche ne se retire pas d'elle-même)
        layers.setLoop(1, an::LoopMode::kLoop);
        CHECK_FALSE(layers.finished(1));
        REQUIRE(layers.setSpeed(1, 2.0f).has_value());
        CHECK((errorOf(layers.setSpeed(1, std::numeric_limits<float>::infinity())) == ErrorCode::kInvalidArgument));
        layers.advance(0.1f); // depuis 1, en boucle, vitesse 2 : 0,2
        CHECK(layers.time(1) == doctest::Approx(0.2f));

        // L'état porté, fondu compris, sur une autre pile ; puis sur un modèle sans « wave » : couche inerte, gardée par son nom.
        REQUIRE(layers.play(2, "breathe", 0.5f, {.blend = an::LayerBlend::kAdditive, .weight = 2.0f, .bones = an::LayerBones::kAnimated})
                    .has_value());
        layers.advance(0.25f);
        const std::vector<an::LayerPlayback> state = layers.playback();
        REQUIRE(state.size() == 2);
        CHECK(state[1].layer == 2);
        REQUIRE(state[1].clips.size() == 1);
        CHECK(state[1].clips[0].fadeElapsed == doctest::Approx(0.25f));
        CHECK(state[1].clips[0].part() == doctest::Approx(0.5f));
        an::LayerStack copy(model, clips);
        REQUIRE(copy.setPlayback(state).has_value());
        near(xs(copy), xs(layers));
        copy.advance(0.1f);
        layers.advance(0.1f);
        near(xs(copy), xs(layers));

        const as::Model lacking = body(false);
        const std::vector<an::Clip> fewer = clipsOf(lacking);
        an::LayerStack level(lacking, fewer);
        REQUIRE(level.setPlayback(layers.playback()).has_value());
        CHECK(level.clip(1) == "wave"); // inerte : sans effet, mais gardée
        CHECK_FALSE(level.finished(1));
        const std::vector<float> withWave = xs(layers);
        const std::vector<float> without = xs(level);
        CHECK(without[2] == doctest::Approx(30.0f));       // le bras : la base
        CHECK(without[1] == doctest::Approx(withWave[1])); // le dos : « breathe » s'applique
        level.advance(0.5f);
        an::LayerStack back(model, clips);
        REQUIRE(back.setPlayback(level.playback()).has_value());
        CHECK(back.clip(1) == "wave");
        CHECK(back.time(1) == doctest::Approx(layers.time(1))); // son temps n'a pas couru sur le modèle qui ne l'a pas

        // Refusés : une valeur non finie, une couche donnée deux fois, une couche < 1 ; rien ne change.
        std::vector<an::LayerPlayback> bad = layers.playback();
        bad[0].clips[0].time = std::numeric_limits<float>::quiet_NaN();
        CHECK((errorOf(copy.setPlayback(bad)) == ErrorCode::kInvalidArgument));
        bad = layers.playback();
        bad[1].layer = 1;
        CHECK((errorOf(copy.setPlayback(bad)) == ErrorCode::kInvalidArgument));
        bad[1].layer = 0;
        CHECK((errorOf(copy.setPlayback(bad)) == ErrorCode::kInvalidArgument));
        CHECK(copy.playing() == std::vector<int>{1, 2});
        REQUIRE(copy.setPlayback({}).has_value());
        CHECK(copy.empty());
    }
}
