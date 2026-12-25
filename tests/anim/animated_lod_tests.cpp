// ANIM-07 : niveaux de détail des modèles animés. Un niveau réduit joue les clips du modèle, par leurs noms et au même temps :
// (a) même animation : sans clip à lui, il reprend ceux du modèle sur un squelette aux mêmes noms d'os (il peut en avoir moins :
// `Clip::remapped`) ; (b) ses propres clips aux mêmes noms, étirés à la durée de ceux du modèle (`Clip::stretched` : même temps
// normalisé, même fin). Un niveau qui ne peut ni l'un ni l'autre est refusé par `AnimatedModel::useClipsOf`, avec les clips et les
// os en cause, et rien ne change. Clips seuls : sans GPU ; modèles animés : OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/anim/clip.hpp>
#include <orosmo/assets/model_loader.hpp>
#include <orosmo/renderer/render_context.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace an = orosmo::anim;
namespace as = orosmo::assets;
namespace rd = orosmo::renderer;
using orosmo::core::ErrorCode;
using orosmo::core::Mat4;
using orosmo::core::Vec3;

namespace
{

// Clip qui tourne le nœud `node` de 0 à `angle` autour de `axis` en `duration` secondes (5 clés linéaires).
as::AnimationData turn(const char *name, int node, const Vec3 &axis, float angle, float duration = 1.0f)
{
    as::AnimationData anim;
    anim.name = name;
    anim.duration = duration;
    as::AnimationChannel ch;
    ch.node = node;
    ch.path = as::AnimationPath::kRotation;
    ch.interpolation = as::Interpolation::kLinear;
    ch.componentCount = 4;
    for (int i = 0; i <= 4; ++i)
    {
        const float t = static_cast<float>(i) / 4.0f;
        const glm::quat q = glm::angleAxis(angle * t * t, axis); // pas linéaire : un temps faux se voit
        ch.times.push_back(t * duration);
        ch.values.insert(ch.values.end(), {q.x, q.y, q.z, q.w});
    }
    anim.channels.push_back(std::move(ch));
    return anim;
}

// Bande skinnée de `rows` segments sur Y, une articulation par nœud de `joints` (dans cet ordre), poids partagés par paires.
as::MeshPrimitive band(int rows, std::size_t joints)
{
    as::MeshPrimitive prim;
    for (int y = 0; y <= rows; ++y)
    {
        for (int x = 0; x <= 1; ++x)
        {
            prim.positions.emplace_back(static_cast<float>(x) * 0.5f - 0.25f, 2.0f * static_cast<float>(y) / static_cast<float>(rows),
                                        0.0f);
            prim.normals.emplace_back(0.0f, 0.0f, 1.0f);
            prim.uv0.emplace_back(static_cast<float>(x), static_cast<float>(y) / static_cast<float>(rows));
            const auto j = static_cast<std::uint16_t>(
                std::min<std::size_t>(static_cast<std::size_t>(y) * joints / static_cast<std::size_t>(rows + 1), joints - 1));
            prim.joints.emplace_back(j, 0, 0, 0);
            prim.weights.emplace_back(1.0f, 0.0f, 0.0f, 0.0f);
        }
    }
    for (int s = 0; s < rows; ++s)
    {
        const auto a = static_cast<std::uint32_t>(s * 2);
        prim.indices.insert(prim.indices.end(), {a, a + 1, a + 3, a, a + 3, a + 2});
    }
    prim.material = 0;
    return prim;
}

struct Bone
{
    const char *name;
    int parent; // indice dans la liste des os (-1 : racine)
    float height;
};

// Modèle : un nœud de maillage (0) puis les os, chacun articulation de la peau ; `clips` dans l'ordre.
as::Model skinned(const std::vector<Bone> &bones, int rows, std::vector<as::AnimationData> clips)
{
    as::Model m;
    m.meshes.push_back({"band", {band(rows, bones.size())}});
    m.materials.push_back({});
    m.materials.back().doubleSided = true;
    m.nodes.resize(1 + bones.size());
    m.nodes[0].name = "mesh";
    m.nodes[0].mesh = 0;
    m.nodes[0].skin = 0;
    as::SkinData skin;
    std::vector<int> roots{0};
    for (std::size_t b = 0; b < bones.size(); ++b)
    {
        as::NodeData &node = m.nodes[1 + b];
        node.name = bones[b].name;
        const float below = bones[b].parent >= 0 ? bones[static_cast<std::size_t>(bones[b].parent)].height : 0.0f;
        node.translation = Vec3(0.0f, bones[b].height - below, 0.0f);
        if (bones[b].parent >= 0)
        {
            node.parent = 1 + bones[b].parent;
            m.nodes[static_cast<std::size_t>(node.parent)].children.push_back(static_cast<int>(1 + b));
        }
        else
        {
            roots.push_back(static_cast<int>(1 + b));
        }
        skin.joints.push_back(static_cast<int>(1 + b));
        skin.inverseBindMatrices.push_back(glm::translate(Mat4(1.0f), Vec3(0.0f, -bones[b].height, 0.0f)));
    }
    m.skins.push_back(skin);
    m.animations = std::move(clips);
    m.scenes.push_back({"s", roots});
    m.defaultScene = 0;
    return m;
}

// Le modèle : épaule > coude > poignet (nœuds 1, 2, 3), trois clips d'une seconde.
as::Model fullArm()
{
    return skinned({{"shoulder", -1, 0.0f}, {"elbow", 0, 0.8f}, {"wrist", 1, 1.6f}}, 8,
                   {turn("bend", 2, Vec3(0, 0, 1), 1.5f), turn("twist", 1, Vec3(0, 1, 0), 1.0f), turn("wave", 3, Vec3(1, 0, 0), 0.7f)});
}

// Cas (a) : sans clip, deux os seulement (pas de poignet), donnés dans l'autre ordre (coude avant épaule), moins de segments.
as::Model reducedArm() { return skinned({{"elbow", 1, 0.8f}, {"shoulder", -1, 0.0f}}, 2, {}); }

// Cas (b) : un autre squelette (autres noms), ses propres clips aux mêmes noms, deux fois plus longs.
as::Model ownClipsArm()
{
    return skinned({{"a", -1, 0.0f}, {"b", 0, 1.0f}}, 2,
                   {turn("bend", 2, Vec3(0, 0, 1), 1.5f, 2.0f), turn("twist", 1, Vec3(0, 1, 0), 1.0f, 2.0f),
                    turn("wave", 2, Vec3(1, 0, 0), 0.7f, 2.0f)});
}

float angleBetween(const glm::quat &a, const glm::quat &b) { return 2.0f * std::acos(std::min(1.0f, std::abs(glm::dot(a, b)))); }

struct Models
{
    explicit Models(orosmo::rhi::Backend backend) : gpu(backend)
    {
        REQUIRE(gpu.device);
        context = rd::RenderContext::create(*gpu.device, tests::repoRoot(__FILE__) / "shaders" / "rhi");
        auto made = as::ModelLoader::create(*context);
        REQUIRE(made.has_value());
        loader = std::make_unique<as::ModelLoader>(std::move(*made));
    }
    ~Models()
    {
        if (gpu.device)
        {
            gpu->waitIdle();
        }
    }
    Models(const Models &) = delete;
    Models &operator=(const Models &) = delete;

    std::unique_ptr<an::AnimatedModel> make(as::Model model)
    {
        auto made = an::AnimatedModel::create(*context, *loader, std::move(model));
        INFO((made ? std::string() : made.error().message));
        REQUIRE(made.has_value());
        return std::move(*made);
    }

    Gpu gpu;
    std::unique_ptr<rd::RenderContext> context;
    std::unique_ptr<as::ModelLoader> loader;
};

std::string messageOf(const orosmo::core::Result<an::LevelClips> &result)
{
    REQUIRE_FALSE(result.has_value());
    CHECK((result.error().code == ErrorCode::kInvalidArgument));
    return result.error().message;
}

} // namespace

TEST_SUITE("anim/clip-lod")
{
    TEST_CASE("ANIM-07 Clip::stretched keeps the curve over another length: keys, cubic tangents and events")
    {
        // Linéaire : la même pose au même temps normalisé, l'événement suit.
        auto linear = an::Clip::fromData(turn("bend", 0, Vec3(0, 0, 1), 1.5f), 1);
        REQUIRE(linear.has_value());
        linear->addEvent(0.5f, "half");
        const an::Clip longer = linear->stretched(2.0f);
        CHECK(longer.duration() == doctest::Approx(2.0f));
        CHECK(longer.name() == "bend");
        REQUIRE(longer.events().size() == 1);
        CHECK(longer.events()[0].time == doctest::Approx(1.0f));
        for (const float t : {0.0f, 0.1f, 0.37f, 0.5f, 0.9f, 1.0f})
        {
            an::Pose a{{an::Transform{}}};
            an::Pose b{{an::Transform{}}};
            REQUIRE(linear->sample(t, a).has_value());
            REQUIRE(longer.sample(2.0f * t, b).has_value());
            CHECK(angleBetween(a.nodes[0].rotation, b.nodes[0].rotation) < 1e-4f);
        }
        // Cubique : tangentes divisées par le facteur, la courbe est la même.
        as::AnimationData cubic;
        cubic.name = "slide";
        as::AnimationChannel ch;
        ch.node = 0;
        ch.path = as::AnimationPath::kTranslation;
        ch.interpolation = as::Interpolation::kCubicSpline;
        ch.componentCount = 3;
        ch.times = {0.0f, 0.4f, 1.0f};
        // Par clé : tangente d'entrée, valeur, tangente de sortie.
        ch.values = {0, 0, 0, 0, 0, 0, 3, 1, 0, /**/ 2, 0, 0, 1, 2, 0, -1, 4, 0, /**/ 0, 1, 0, 2, 0, 1, 0, 0, 0};
        cubic.channels.push_back(ch);
        auto curve = an::Clip::fromData(cubic, 1);
        REQUIRE(curve.has_value());
        const an::Clip shorter = curve->stretched(0.25f);
        CHECK(shorter.duration() == doctest::Approx(0.25f));
        for (const float t : {0.05f, 0.2f, 0.4f, 0.55f, 0.8f, 0.97f})
        {
            an::Pose a{{an::Transform{}}};
            an::Pose b{{an::Transform{}}};
            REQUIRE(curve->sample(t, a).has_value());
            REQUIRE(shorter.sample(0.25f * t, b).has_value());
            CHECK(glm::length(a.nodes[0].translation - b.nodes[0].translation) < 1e-4f);
        }
        // Durée visée non finie ou négative : le clip tel quel (une durée nulle : voir le cas de la revue de #167).
        CHECK(linear->stretched(std::nanf("")).duration() == doctest::Approx(1.0f));
        CHECK(linear->stretched(-1.0f).duration() == doctest::Approx(1.0f));
    }

    TEST_CASE("ANIM-07 Clip::remapped moves the tracks to the nodes of another model and drops those of missing bones")
    {
        as::AnimationData data = turn("bend", 1, Vec3(0, 0, 1), 1.5f);
        as::AnimationData wave = turn("x", 2, Vec3(1, 0, 0), 0.7f);
        data.channels.push_back(wave.channels[0]);
        auto clip = an::Clip::fromData(data, 3);
        REQUIRE(clip.has_value());
        clip->addEvent(0.25f, "step");
        const std::vector<int> map{-1, 0, -1}; // node 1 -> node 0 ; node 2 (absent) dropped
        auto moved = clip->remapped(map, 1);
        REQUIRE(moved.has_value());
        CHECK(moved->name() == "bend");
        CHECK(moved->duration() == doctest::Approx(1.0f));
        CHECK(moved->nodeCount() == 1);
        CHECK(moved->data().channels.size() == 1);
        CHECK(moved->events().size() == 1);
        an::Pose full{std::vector<an::Transform>(3)};
        an::Pose reduced{std::vector<an::Transform>(1)};
        REQUIRE(clip->sample(0.6f, full).has_value());
        REQUIRE(moved->sample(0.6f, reduced).has_value());
        CHECK(angleBetween(full.nodes[1].rotation, reduced.nodes[0].rotation) < 1e-6f);
        // Mauvaise table : refusée.
        CHECK((clip->remapped(std::vector<int>{0, 1}, 3).error().code == ErrorCode::kInvalidArgument));
        CHECK((clip->remapped(std::vector<int>{-1, 4, -1}, 3).error().code == ErrorCode::kInvalidArgument));
    }
    TEST_CASE("ANIM-07 Clip::stretched and remapped: zero and non-finite lengths, extreme ratios, unchecked weight tracks (review of #167)")
    {
        // Depuis une durée nulle : la pose tenue jusqu'à la nouvelle durée.
        as::AnimationData still;
        still.name = "still";
        still.channels.push_back({.node = 0,
                                  .path = as::AnimationPath::kTranslation,
                                  .interpolation = as::Interpolation::kLinear,
                                  .componentCount = 3,
                                  .times = {0.0f},
                                  .values = {1.0f, 2.0f, 3.0f}});
        auto held = an::Clip::fromData(still, 1);
        REQUIRE(held.has_value());
        REQUIRE(held->duration() == 0.0f);
        const an::Clip longer = held->stretched(1.0f);
        CHECK(longer.duration() == doctest::Approx(1.0f));
        an::Pose pose{{an::Transform{}}};
        REQUIRE(longer.sample(0.7f, pose).has_value());
        CHECK(glm::length(pose.nodes[0].translation - Vec3(1.0f, 2.0f, 3.0f)) < 1e-6f);
        // Vers une durée nulle : clés à 0, première pose.
        auto bend = an::Clip::fromData(turn("bend", 0, Vec3(0, 0, 1), 1.5f), 1);
        REQUIRE(bend.has_value());
        bend->addEvent(0.5f, "half");
        const an::Clip zero = bend->stretched(0.0f);
        CHECK(zero.duration() == 0.0f);
        CHECK(zero.events()[0].time == 0.0f);
        for (const float t : zero.data().channels[0].times)
        {
            CHECK(t == 0.0f);
        }
        // Durée source non finie : le clip tel quel.
        as::AnimationData endless = turn("endless", 0, Vec3(0, 0, 1), 1.0f);
        endless.duration = std::numeric_limits<float>::infinity();
        auto infinite = an::Clip::fromData(endless, 1);
        REQUIRE(infinite.has_value());
        CHECK(std::isinf(infinite->stretched(2.0f).duration()));
        CHECK(infinite->stretched(2.0f).data().channels[0].times == infinite->data().channels[0].times);
        // Rapport extrême (1e-30 -> 1e30) : des clés finies, la dernière pose à la fin.
        as::AnimationData tiny;
        tiny.name = "tiny";
        tiny.channels.push_back({.node = 0,
                                 .path = as::AnimationPath::kTranslation,
                                 .interpolation = as::Interpolation::kCubicSpline,
                                 .componentCount = 3,
                                 .times = {0.0f, 1e-30f},
                                 .values = {0, 0, 0, 0, 0, 0, 1, 1, 1, /**/ 1, 1, 1, 5, 6, 7, 0, 0, 0}});
        auto small = an::Clip::fromData(tiny, 1);
        REQUIRE(small.has_value());
        const an::Clip huge = small->stretched(1e30f);
        CHECK(huge.duration() == doctest::Approx(1e30f));
        for (const float t : huge.data().channels[0].times)
        {
            CHECK(std::isfinite(t));
        }
        for (const float v : huge.data().channels[0].values)
        {
            CHECK(std::isfinite(v));
        }
        REQUIRE(huge.sample(1e30f, pose).has_value());
        CHECK(glm::length(pose.nodes[0].translation - Vec3(5.0f, 6.0f, 7.0f)) < 1e-5f);
        // Piste `kWeights` non validée par `fromData` (nœud -1, valeurs absentes) : ni étirée hors limites, ni lue par `remapped`.
        as::AnimationData weighted = turn("weighted", 0, Vec3(0, 0, 1), 1.0f);
        weighted.channels.push_back({.node = -1,
                                     .path = as::AnimationPath::kWeights,
                                     .interpolation = as::Interpolation::kCubicSpline,
                                     .componentCount = 3,
                                     .times = {0.0f},
                                     .values = {}});
        auto odd = an::Clip::fromData(weighted, 1);
        REQUIRE(odd.has_value());
        const an::Clip slow = odd->stretched(2.0f);
        CHECK(slow.duration() == doctest::Approx(2.0f));
        REQUIRE(slow.sample(1.0f, pose).has_value());
        auto moved = odd->remapped(std::vector<int>{0}, 1);
        REQUIRE(moved.has_value());
        CHECK(moved->data().channels.size() == 1);
    }
}

TEST_SUITE("anim/animated-lod/gpu")
{
    TEST_CASE("ANIM-07 (a) a level without clips, with fewer bones of the same names, plays the clips of the model at the same time")
    {
        FOR_EACH_BACKEND(backend)
        {
            Models m(backend);
            auto model = m.make(fullArm());
            auto level = m.make(reducedArm());
            auto done = level->useClipsOf(*model);
            INFO((done ? std::string() : done.error().message));
            REQUIRE(done.has_value());
            CHECK(done->shared == 3);
            CHECK(done->own == 0);
            REQUIRE(level->clips().size() == 3);
            for (const char *name : {"bend", "twist", "wave"})
            {
                REQUIRE(level->clipIndex(name) >= 0);
                CHECK(level->clips()[static_cast<std::size_t>(level->clipIndex(name))].duration() == doctest::Approx(1.0f));
            }
            // Le coude du modèle (nœud 2) est le nœud 1 du niveau ; l'épaule (1), le nœud 2.
            for (const char *name : {"bend", "twist"})
            {
                CAPTURE(name);
                REQUIRE(model->play(name).has_value());
                REQUIRE(model->update(0.6f).has_value());
                REQUIRE(level->setPlayback(model->playback()).has_value()); // le changement de niveau de l'API simple
                CHECK(level->current() == name);
                CHECK(level->currentTime() == doctest::Approx(0.6f));
                CHECK(angleBetween(model->pose().nodes[2].rotation, level->pose().nodes[1].rotation) < 1e-5f);
                CHECK(angleBetween(model->pose().nodes[1].rotation, level->pose().nodes[2].rotation) < 1e-5f);
                REQUIRE(model->update(0.25f).has_value());
                REQUIRE(level->update(0.25f).has_value());
                CHECK(angleBetween(model->pose().nodes[2].rotation, level->pose().nodes[1].rotation) < 1e-5f);
            }
            // « wave » n'anime que le poignet, absent du niveau : il joue sans rien bouger (piste retirée).
            REQUIRE(level->play("wave").has_value());
            REQUIRE(level->update(0.5f).has_value());
            CHECK(level->pose().nodes == an::restPose(level->model()).nodes);
            // Une seconde fois : rien à ajouter.
            auto again = level->useClipsOf(*model);
            REQUIRE(again.has_value());
            CHECK(again->own == 3);
            CHECK(again->shared == 0);
            CHECK(level->clips().size() == 3);
            CHECK(m.gpu->validationErrorCount() == 0);
        }
    }

    TEST_CASE(
        "ANIM-07 (b) a level with its own clips of the same names plays them stretched to the same length: same normalized time, same end")
    {
        FOR_EACH_BACKEND(backend)
        {
            Models m(backend);
            auto model = m.make(fullArm());
            auto level = m.make(ownClipsArm());
            auto reference = m.make(ownClipsArm()); // ses clips tels qu'il les a (2 s)
            auto done = level->useClipsOf(*model);
            INFO((done ? std::string() : done.error().message));
            REQUIRE(done.has_value());
            CHECK(done->own == 3);
            CHECK(done->stretched == 3);
            CHECK(done->shared == 0);
            for (const an::Clip &clip : level->clips())
            {
                CHECK(clip.duration() == doctest::Approx(1.0f));
            }
            // Joué une fois : au temps 0,3 du modèle, le niveau montre sa pose de 0,6 s ; la fin vient au même moment.
            REQUIRE(model->play("bend", {.loop = an::LoopMode::kOnce}).has_value());
            REQUIRE(model->update(0.3f).has_value());
            REQUIRE(level->setPlayback(model->playback()).has_value());
            REQUIRE(reference->play("bend", {.loop = an::LoopMode::kOnce}).has_value());
            REQUIRE(reference->update(0.6f).has_value());
            CHECK(level->currentTime() == doctest::Approx(0.3f));
            CHECK(angleBetween(level->pose().nodes[2].rotation, reference->pose().nodes[2].rotation) < 1e-5f);
            REQUIRE(model->update(0.69f).has_value());
            REQUIRE(level->update(0.69f).has_value());
            CHECK_FALSE(model->finished());
            CHECK_FALSE(level->finished());
            REQUIRE(model->update(0.02f).has_value());
            REQUIRE(level->update(0.02f).has_value());
            CHECK(model->finished());
            CHECK(level->finished());
            // La vitesse est la même : au double, la moitié du temps.
            REQUIRE(model->play("twist", {.loop = an::LoopMode::kLoop, .speed = 2.0f}).has_value());
            REQUIRE(level->setPlayback(model->playback()).has_value());
            REQUIRE(model->update(0.2f).has_value());
            REQUIRE(level->update(0.2f).has_value());
            CHECK(level->currentTime() == doctest::Approx(model->currentTime()));
            CHECK(m.gpu->validationErrorCount() == 0);
        }
    }

    TEST_CASE("ANIM-07 a level that can play the clips neither way is refused, with the clips and the bones at fault; nothing changes")
    {
        FOR_EACH_BACKEND(backend)
        {
            Models m(backend);
            auto model = m.make(fullArm());

            // Un os que le modèle n'a pas.
            auto hand = m.make(skinned({{"shoulder", -1, 0.0f}, {"hand", 0, 1.0f}}, 2, {}));
            std::string message = messageOf(hand->useClipsOf(*model));
            CHECK(message.find("'hand'") != std::string::npos);
            CHECK(message.find("'bend'") != std::string::npos);
            CHECK(hand->clips().empty());

            // Un os pendu à un autre parent (le coude à la racine).
            auto loose = m.make(skinned({{"shoulder", -1, 0.0f}, {"elbow", -1, 0.8f}}, 2, {}));
            message = messageOf(loose->useClipsOf(*model));
            CHECK(message.find("'elbow' hangs from nothing here, from 'shoulder' in the model") != std::string::npos);
            CHECK(loose->clips().empty());

            // L'épaule, racine dans le modèle, pendue ici à un nœud sans nom (le nœud du maillage) : pas au même endroit.
            as::Model underAnonymous = fullArm();
            underAnonymous.animations.clear();
            underAnonymous.nodes[0].name.clear();
            underAnonymous.nodes[1].parent = 0;
            underAnonymous.nodes[0].children.push_back(1);
            underAnonymous.scenes[0].roots = {0};
            auto anonymous = m.make(std::move(underAnonymous));
            message = messageOf(anonymous->useClipsOf(*model));
            CHECK(message.find("'shoulder' hangs from an unnamed node here, from nothing in the model") != std::string::npos);
            CHECK(anonymous->clips().empty());

            // Rien en commun (autres noms, pas de clip).
            auto other = m.make(skinned({{"a", -1, 0.0f}, {"b", 0, 1.0f}}, 2, {}));
            message = messageOf(other->useClipsOf(*model));
            CHECK(message.find("'a'") != std::string::npos);
            CHECK(message.find("'b'") != std::string::npos);

            // Une partie des clips seulement, sur un autre squelette : seuls les noms qui manquent sont dits ; son clip ne change pas.
            auto partial = m.make(skinned({{"a", -1, 0.0f}, {"b", 0, 1.0f}}, 2, {turn("bend", 2, Vec3(0, 0, 1), 1.5f, 2.0f)}));
            message = messageOf(partial->useClipsOf(*model));
            CHECK(message.find("'twist', 'wave'") != std::string::npos);
            CHECK(message.find("'bend'") == std::string::npos);
            REQUIRE(partial->clips().size() == 1);
            CHECK(partial->clips()[0].duration() == doctest::Approx(2.0f));

            // Un modèle sans clip : rien à vérifier (un modèle fixe garde ses niveaux de toute forme).
            auto still = m.make(reducedArm());
            auto none = hand->useClipsOf(*still);
            REQUIRE(none.has_value());
            CHECK(none->own + none->shared == 0);
            CHECK(m.gpu->validationErrorCount() == 0);
        }
    }

    TEST_CASE("ANIM-07 a level with some clips of its own and a skeleton of the same names takes the others from the model")
    {
        FOR_EACH_BACKEND(backend)
        {
            Models m(backend);
            auto model = m.make(fullArm());
            auto level = m.make(skinned({{"shoulder", -1, 0.0f}, {"elbow", 0, 0.8f}}, 2, {turn("bend", 2, Vec3(0, 0, 1), -1.0f, 0.5f)}));
            auto done = level->useClipsOf(*model);
            INFO((done ? std::string() : done.error().message));
            REQUIRE(done.has_value());
            CHECK(done->own == 1);
            CHECK(done->stretched == 1);
            CHECK(done->shared == 2);
            REQUIRE(level->clipIndex("bend") == 0); // indices gardés
            CHECK(level->clips()[0].duration() == doctest::Approx(1.0f));
            REQUIRE(level->play("twist").has_value());
            REQUIRE(model->play("twist").has_value());
            REQUIRE(level->update(0.4f).has_value());
            REQUIRE(model->update(0.4f).has_value());
            CHECK(angleBetween(model->pose().nodes[1].rotation, level->pose().nodes[1].rotation) < 1e-5f);
            CHECK(m.gpu->validationErrorCount() == 0);
        }
    }

    TEST_CASE(
        "ANIM-07 prepareClipsOf changes nothing until applyClips ; an own clip of length 0 is held to the model's length (review of #167)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Models m(backend);
            auto model = m.make(fullArm());
            auto level = m.make(ownClipsArm());
            auto change = level->prepareClipsOf(*model);
            REQUIRE(change.has_value());
            CHECK(change->summary.stretched == 3);
            CHECK(level->clips()[0].duration() == doctest::Approx(2.0f)); // rien n'a changé
            level->applyClips(std::move(*change));
            CHECK(level->clips()[0].duration() == doctest::Approx(1.0f));

            as::AnimationData frozen;
            frozen.name = "bend";
            const glm::quat q = glm::angleAxis(0.4f, Vec3(0, 0, 1));
            frozen.channels.push_back({.node = 2,
                                       .path = as::AnimationPath::kRotation,
                                       .interpolation = as::Interpolation::kLinear,
                                       .componentCount = 4,
                                       .times = {0.0f},
                                       .values = {q.x, q.y, q.z, q.w}});
            auto still = m.make(skinned({{"shoulder", -1, 0.0f}, {"elbow", 0, 0.8f}}, 2, {frozen}));
            auto done = still->useClipsOf(*model);
            INFO((done ? std::string() : done.error().message));
            REQUIRE(done.has_value());
            CHECK(done->stretched == 1);
            CHECK(still->clips()[0].duration() == doctest::Approx(1.0f));
            REQUIRE(model->play("bend", {.loop = an::LoopMode::kOnce}).has_value());
            REQUIRE(model->update(0.5f).has_value());
            REQUIRE(still->setPlayback(model->playback()).has_value());
            CHECK_FALSE(still->finished()); // pas fini avant le modèle
            CHECK(angleBetween(still->pose().nodes[2].rotation, q) < 1e-5f);
            CHECK(m.gpu->validationErrorCount() == 0);
        }
    }
}
