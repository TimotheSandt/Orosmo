// A75.2 et A75.11 (M8-L12a) : API des contenus. Un modèle glTF animé se charge et se joue en cinq lignes
// (`AnimatedModel::create`, `play`, `update`, `dispatch`, `draw`) ; le repli CPU (`skinVertices`) donne les mêmes sommets que le
// skinning en compute à 1e-4 près ; le lecteur (`play`, `crossFade`) donne la même pose que `StateMachine` ; une foule se crée
// depuis le modèle (`CrowdRenderer::create(context, model)`) et joue ses clips par indice et temps, avec la même image que la foule
// construite à la main. Sans erreur de validation, sur chaque backend.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/anim/crowd.hpp>
#include <orosmo/anim/state_machine.hpp>
#include <orosmo/assets/model_loader.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/render_context.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <chrono>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace an = orosmo::anim;
namespace as = orosmo::assets;
namespace rd = orosmo::renderer;
using orosmo::core::ErrorCode;
using orosmo::core::Vec3;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

constexpr float kHalfPi = 1.57079632679f;

// Clip d'une seconde qui tourne le nœud `node` de 0 à `angle` autour de `axis` (5 clés linéaires).
as::AnimationData bendClip(const char *name, int node, const Vec3 &axis, float angle)
{
    as::AnimationData anim;
    anim.name = name;
    anim.duration = 1.0f;
    as::AnimationChannel ch;
    ch.node = node;
    ch.path = as::AnimationPath::kRotation;
    ch.interpolation = as::Interpolation::kLinear;
    ch.componentCount = 4;
    for (int i = 0; i <= 4; ++i)
    {
        const float t = static_cast<float>(i) / 4.0f;
        const glm::quat q = glm::angleAxis(angle * std::sin(t * kHalfPi), axis);
        ch.times.push_back(t);
        ch.values.insert(ch.values.end(), {q.x, q.y, q.z, q.w});
    }
    anim.channels.push_back(std::move(ch));
    return anim;
}

// Bras à deux os (comme tests/anim/skinning_tests.cpp) : bande de 3 segments sur Y, épaule (nœud 1) et coude (nœud 2) ; deux clips.
as::Model makeArm()
{
    as::Model m;
    as::MeshPrimitive prim;
    for (int y = 0; y <= 3; ++y)
    {
        for (int x = 0; x <= 1; ++x)
        {
            prim.positions.emplace_back(static_cast<float>(x) * 0.5f - 0.25f, static_cast<float>(y), 0.0f);
            prim.normals.emplace_back(0.0f, 0.0f, 1.0f);
            prim.uv0.emplace_back(static_cast<float>(x), static_cast<float>(y) / 3.0f);
            const float w = y <= 1 ? 0.0f : (y == 2 ? 0.5f : 1.0f);
            prim.joints.emplace_back(0, 1, 0, 0);
            prim.weights.emplace_back(1.0f - w, w, 0.0f, 0.0f);
        }
    }
    for (std::uint32_t s = 0; s < 3; ++s)
    {
        const std::uint32_t a = s * 2;
        prim.indices.insert(prim.indices.end(), {a, a + 1, a + 3, a, a + 3, a + 2});
    }
    prim.material = 0;
    m.meshes.push_back({"arm", {prim}});
    m.materials.push_back({});
    m.materials.back().doubleSided = true;
    m.materials.back().metallicFactor = 0.0f;
    m.nodes.resize(3);
    m.nodes[0].name = "mesh";
    m.nodes[0].mesh = 0;
    m.nodes[0].skin = 0;
    m.nodes[1].name = "shoulder";
    m.nodes[1].children = {2};
    m.nodes[2].name = "elbow";
    m.nodes[2].parent = 1;
    m.nodes[2].translation = Vec3(0.0f, 1.5f, 0.0f);
    as::SkinData skin;
    skin.joints = {1, 2};
    skin.inverseBindMatrices = {orosmo::core::Mat4(1.0f), glm::translate(orosmo::core::Mat4(1.0f), Vec3(0.0f, -1.5f, 0.0f))};
    m.skins.push_back(skin);
    m.animations.push_back(bendClip("bend", 2, Vec3(0, 0, 1), kHalfPi));
    m.animations.push_back(bendClip("twist", 1, Vec3(0, 1, 0), 2.0f * kHalfPi));
    m.scenes.push_back({"s", {0, 1}});
    m.defaultScene = 0;
    return m;
}

// Code et message d'un résultat qui doit être une erreur (échec propre du test sinon, pas d'accès à `.error()` d'un succès).
template <typename R> ErrorCode errorOf(const R &result)
{
    REQUIRE_FALSE(result.has_value());
    return result.error().code;
}
template <typename R> std::string messageOf(const R &result)
{
    REQUIRE_FALSE(result.has_value());
    return result.error().message;
}

// Image de couleur unie `size`×`size` (PNG).
void writeTexture(const fs::path &path, std::uint32_t size)
{
    rd::Image image;
    image.width = size;
    image.height = size;
    image.rgba.assign(static_cast<std::size_t>(size) * size * 4, 220);
    REQUIRE(rd::savePng(image, path).has_value());
}

// Bras dont le matériau prend sa couleur d'une image externe (partagée par le cache du chargeur).
fs::path writeTexturedArm(const fs::path &dir, const fs::path &texture)
{
    as::Model m = makeArm();
    m.images.push_back({.name = "arm_albedo", .path = texture, .encoded = {}, .mimeType = "image/png"});
    m.textures.push_back({.image = 0, .sampler = -1});
    m.materials[0].baseColor.texture = 0;
    const fs::path path = dir / "textured_arm.gltf";
    REQUIRE(as::saveGltf(m, path).has_value());
    return path;
}

fs::path writeArm(const fs::path &dir)
{
    const fs::path path = dir / "arm.gltf";
    REQUIRE(as::saveGltf(makeArm(), path).has_value());
    return path;
}

std::vector<float> readVertices(Device &device, BufferHandle buffer, std::size_t floats)
{
    auto bytes = device.readBuffer(buffer, 0, floats * sizeof(float));
    REQUIRE(bytes.has_value());
    std::vector<float> out(floats);
    std::memcpy(out.data(), bytes->data(), bytes->size());
    return out;
}

std::vector<std::byte> readImage(Device &device, TextureHandle texture, Extent2D size)
{
    TextureCopy c;
    c.size = {size.width, size.height, 1};
    auto bytes = device.readTexture(texture, c);
    REQUIRE(bytes.has_value());
    return *bytes;
}

int litPixels(const std::vector<std::byte> &image)
{
    int lit = 0;
    for (std::size_t i = 0; i + 3 < image.size(); i += 4)
    {
        lit += static_cast<std::uint8_t>(image[i]) > 0 ? 1 : 0;
    }
    return lit;
}

// Scène minimale : contexte (qui possède bibliothèque et cache), renderer, lumière ambiante, caméra devant le bras.
struct Stage
{
    explicit Stage(Backend backend) : gpu(backend)
    {
        REQUIRE(gpu.device);
        context = rd::RenderContext::create(*gpu.device, shaderDir());
        auto r = rd::SceneRenderer::create(*context);
        REQUIRE(r.has_value());
        renderer = std::move(*r);
        auto l = rd::LightManager::create(*gpu.device);
        REQUIRE(l.has_value());
        lights.emplace(std::move(*l));
        lights->setAmbientLight(Vec3(1.0f), 1.0f);
        REQUIRE(lights->upload().has_value());
        renderer->setLights(&*lights);
        camera.setAspect(kSize.width, kSize.height);
        camera.setPosition({0.0f, 1.5f, 6.0f});
        camera.setOrientation({0.0f, 0.0f, -1.0f});
        camera.setFarPlane(100.0f);
        renderer->setOutputResolution(static_cast<int>(kSize.width), static_cast<int>(kSize.height));
        out = gpu.target(Format::kRGBA8Unorm, kSize, "output");
    }
    ~Stage()
    {
        if (gpu.device)
        {
            gpu->waitIdle();
        }
    }

    // `before` : hors passe (skinning en compute), puis `draw` dans la passe de scène.
    template <typename B, typename F> std::vector<std::byte> frame(B &&before, F &&draw)
    {
        gpu.run(
            [&](CommandEncoder &e)
            {
                before(e);
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                REQUIRE(renderer->setCamera(camera).has_value());
                draw();
                REQUIRE(renderer->endFrame({out, Format::kRGBA8Unorm, kSize}).has_value());
            });
        return readImage(*gpu.device, out, kSize);
    }

    static constexpr Extent2D kSize{32, 32};
    Gpu gpu;
    std::unique_ptr<rd::RenderContext> context;
    std::unique_ptr<rd::SceneRenderer> renderer;
    std::optional<rd::LightManager> lights;
    rd::Camera camera;
    TextureHandle out;
};

} // namespace

TEST_SUITE("anim/animated-model")
{
    TEST_CASE("ModelLoader: a missing file is an error naming it; a loaded model becomes a RenderModel")
    {
        tests::TempDir dir("animated_model");
        // Un seul backend suffit (logique CPU, le périphérique ne sert qu'aux ressources) ; sans périphérique, le cas est sauté
        // comme ceux de FOR_EACH_BACKEND (CI sans affichage).
        const std::vector<Backend> backends = tests::backendsToRun();
        if (backends.empty())
        {
            MESSAGE("no GPU device: skipped");
            return;
        }
        Gpu gpu(backends.front());
        REQUIRE(gpu.device);
        auto context = rd::RenderContext::create(*gpu.device, shaderDir());
        auto loader = as::ModelLoader::create(*context);
        REQUIRE(loader.has_value());
        auto missing = loader->load(dir.path / "absent.gltf");
        REQUIRE_FALSE(missing.has_value());
        CHECK(missing.error().message.find("absent.gltf") != std::string::npos);
        auto model = loader->load(writeArm(dir.path));
        REQUIRE(model.has_value());
        auto render = loader->createRenderModel(*model);
        INFO((render ? std::string() : render.error().message));
        REQUIRE(render.has_value());
        CHECK(render->drawCount() == 1);
        CHECK(loader->reloadChanged() == 0);
    }

    TEST_CASE("an animated glTF model is loaded and played in five lines")
    {
        FOR_EACH_BACKEND(backend)
        {
            tests::TempDir dir("animated_model");
            const fs::path path = writeArm(dir.path);
            Stage s(backend);

            // Les cinq lignes d'A75.2 (le contexte et la scène existent déjà).
            auto arm = an::AnimatedModel::create(*s.context, path);
            REQUIRE(arm.has_value());
            REQUIRE((*arm)->play("bend").has_value());
            REQUIRE((*arm)->update(0.5f).has_value());
            const auto image = s.frame([&](CommandEncoder &e) { REQUIRE((*arm)->dispatch(e).has_value()); },
                                       [&] { REQUIRE((*arm)->draw(*s.renderer, s.camera).has_value()); });

            CHECK((*arm)->current() == "bend");
            CHECK((*arm)->currentTime() == doctest::Approx(0.5f));
            CHECK((*arm)->clips().size() == 2);
            CHECK((*arm)->skinnedVertexCount() == 8);
            CHECK((*arm)->skinningPath() ==
                  (an::SkinnedModel::supportedBy(s.gpu->capabilities()) ? an::SkinningPath::kGpu : an::SkinningPath::kCpu));
            CHECK_FALSE(((*arm)->pose().nodes[2].rotation == an::restPose((*arm)->model()).nodes[2].rotation));
            CHECK(litPixels(image) > 0);
            CHECK((errorOf((*arm)->play("absent")) == ErrorCode::kNotFound));
            CHECK((errorOf((*arm)->crossFade("absent", 0.2f)) == ErrorCode::kNotFound));
            CHECK(messageOf(an::AnimatedModel::create(*s.context, dir.path / "absent.gltf")).find("absent.gltf") != std::string::npos);
            CHECK(s.gpu->validationErrorCount() == 0);
        }
    }

    TEST_CASE("the CPU fallback deforms the vertices like the compute skinning, to 1e-4")
    {
        FOR_EACH_BACKEND(backend)
        {
            tests::TempDir dir("animated_model");
            const fs::path path = writeArm(dir.path);
            Stage s(backend);
            auto gpuArm = an::AnimatedModel::create(*s.context, path);
            REQUIRE(gpuArm.has_value());
            if ((*gpuArm)->skinningPath() != an::SkinningPath::kGpu)
            {
                MESSAGE("no compute skinning on this device: GPU/CPU comparison skipped");
                continue;
            }
            auto cpuArm = an::AnimatedModel::create(*s.context, (*gpuArm)->loader(), path, {.forceCpuSkinning = true});
            REQUIRE(cpuArm.has_value());
            CHECK((*cpuArm)->skinningPath() == an::SkinningPath::kCpu);
            for (an::AnimatedModel *arm : {gpuArm->get(), cpuArm->get()})
            {
                REQUIRE(arm->play("bend").has_value());
                REQUIRE(arm->update(0.3f).has_value());
                REQUIRE(arm->crossFade("twist", 0.5f).has_value());
                REQUIRE(arm->update(0.2f).has_value()); // au milieu du fondu : deux clips mélangés
                REQUIRE(arm->inTransition());
            }
            s.gpu.run(
                [&](CommandEncoder &e)
                {
                    REQUIRE((*gpuArm)->dispatch(e).has_value());
                    REQUIRE((*cpuArm)->dispatch(e).has_value()); // rien à enregistrer en repli CPU
                });
            const std::size_t floats = 8 * rd::kPbrVertexFloats;
            const std::vector<float> gpu = readVertices(*s.gpu.device, (*gpuArm)->renderModel().mesh(0).vertexBuffer(), floats);
            const std::vector<float> cpu = readVertices(*s.gpu.device, (*cpuArm)->renderModel().mesh(0).vertexBuffer(), floats);
            const std::vector<float> rest = as::pbrVertices(makeArm().meshes[0].primitives[0]);
            bool moved = false;
            for (std::size_t i = 0; i < floats; ++i)
            {
                INFO("float ", i);
                CHECK(std::abs(cpu[i] - gpu[i]) <= 1e-4f);
                moved = moved || std::abs(cpu[i] - rest[i]) > 1e-3f;
            }
            CHECK(moved);
            CHECK(s.gpu->validationErrorCount() == 0);
        }
    }

    TEST_CASE("play and crossFade give the same poses as a StateMachine with the same transitions")
    {
        tests::TempDir dir("animated_model");
        const fs::path path = writeArm(dir.path);
        // Un seul backend suffit (logique CPU, le périphérique ne sert qu'aux ressources) ; sans périphérique, le cas est sauté
        // comme ceux de FOR_EACH_BACKEND (CI sans affichage).
        const std::vector<Backend> backends = tests::backendsToRun();
        if (backends.empty())
        {
            MESSAGE("no GPU device: skipped");
            return;
        }
        Gpu gpu(backends.front());
        REQUIRE(gpu.device);
        auto context = rd::RenderContext::create(*gpu.device, shaderDir());
        auto arm = an::AnimatedModel::create(*context, path);
        REQUIRE(arm.has_value());
        CHECK((*arm)->current().empty());
        REQUIRE((*arm)->update(0.1f).has_value()); // sans clip : pose de repos

        const as::Model &model = (*arm)->model();
        const auto &clips = (*arm)->clips();
        an::StateMachine machine(an::restPose(model));
        REQUIRE(machine.addState({"bend", &clips[0], an::LoopMode::kLoop, 1.0f}).has_value());
        REQUIRE(machine.addState({"twist", &clips[1], an::LoopMode::kLoop, 1.5f}).has_value());
        REQUIRE(machine.addTransition({.from = "bend", .to = "twist", .duration = 0.4f, .condition = "go"}).has_value());
        REQUIRE(machine.start("bend").has_value());
        REQUIRE((*arm)->play("bend").has_value());
        // La machine part au `update` qui suit le déclencheur, après avoir avancé : le lecteur fait `update` puis `crossFade`.
        for (int frame = 0; frame < 60; ++frame)
        {
            const float dt = 1.0f / 30.0f;
            if (frame == 20)
            {
                machine.setTrigger("go");
            }
            REQUIRE(machine.update(dt).has_value());
            REQUIRE((*arm)->update(dt).has_value());
            if (frame == 20)
            {
                REQUIRE((*arm)->crossFade("twist", 0.4f, {.speed = 1.5f}).has_value());
            }
            INFO("frame ", frame);
            CHECK((*arm)->current() == machine.current());
            CHECK((*arm)->inTransition() == machine.inTransition());
            CHECK((*arm)->blendWeight() == doctest::Approx(machine.blendWeight()));
            for (std::size_t n = 0; n < model.nodes.size(); ++n)
            {
                const glm::quat a = (*arm)->pose().nodes[n].rotation;
                const glm::quat b = machine.pose().nodes[n].rotation;
                CHECK(a.x == b.x);
                CHECK(a.y == b.y);
                CHECK(a.z == b.z);
                CHECK(a.w == b.w);
            }
        }
        // setPose impose une pose et arrête le lecteur.
        an::Pose pose = an::restPose(model);
        pose.nodes[2].rotation = glm::angleAxis(0.3f, Vec3(0, 0, 1));
        REQUIRE((*arm)->setPose(pose).has_value());
        CHECK((*arm)->current().empty());
        REQUIRE((*arm)->update(1.0f).has_value());
        CHECK(((*arm)->pose().nodes[2].rotation == pose.nodes[2].rotation));
        CHECK((errorOf((*arm)->setPose(an::Pose{})) == ErrorCode::kInvalidArgument));
        // Temps non finis refusés (un NaN irait jusqu'à l'échantillonnage du clip).
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        REQUIRE((*arm)->play("bend").has_value());
        CHECK((errorOf((*arm)->update(nan)) == ErrorCode::kInvalidArgument));
        CHECK((errorOf((*arm)->update(inf)) == ErrorCode::kInvalidArgument));
        CHECK((errorOf((*arm)->play("bend", {.speed = nan})) == ErrorCode::kInvalidArgument));
        CHECK((errorOf((*arm)->crossFade("twist", inf)) == ErrorCode::kInvalidArgument));
        CHECK((errorOf((*arm)->crossFade("twist", 0.2f, {.speed = nan})) == ErrorCode::kInvalidArgument));
        CHECK((*arm)->current() == "bend"); // lecteur inchangé
        REQUIRE((*arm)->update(0.25f).has_value());
        CHECK((*arm)->currentTime() == doctest::Approx(0.25f));
    }

    TEST_CASE("a crowd created from an animated model plays its clips and draws like a hand-built crowd")
    {
        FOR_EACH_BACKEND(backend)
        {
            tests::TempDir dir("animated_model");
            const fs::path path = writeArm(dir.path);
            Stage s(backend);
            if (!an::CrowdRenderer::supportedBy(s.gpu->capabilities()))
            {
                MESSAGE("no crowd on this device");
                continue;
            }
            auto arm = an::AnimatedModel::create(*s.context, path);
            REQUIRE(arm.has_value());
            auto crowd = an::CrowdRenderer::create(*s.context, **arm);
            INFO((crowd ? std::string() : crowd.error().message));
            REQUIRE(crowd.has_value());
            CHECK((*crowd)->batchCount() == 1);

            // Foule de référence, construite à la main : second RenderModel, poses échantillonnées ici.
            as::RenderModelOptions referenceOptions;
            referenceOptions.sourceKey = "reference";
            auto render = (*arm)->loader().createRenderModel((*arm)->model(), referenceOptions);
            REQUIRE(render.has_value());
            auto reference = an::CrowdRenderer::create(*s.context, (*arm)->model(), *render);
            REQUIRE(reference.has_value());

            const std::vector<glm::mat4> worlds{glm::translate(glm::mat4(1.0f), Vec3(-1.2f, 0.0f, 0.0f)),
                                                glm::translate(glm::mat4(1.0f), Vec3(1.2f, 0.0f, 0.0f)),
                                                glm::translate(glm::mat4(1.0f), Vec3(0.0f, -1.0f, -2.0f))};
            const std::vector<std::uint32_t> clips{0, 1, 0};
            const std::vector<float> times{0.25f, 0.6f, 1.75f}; // 1,75 s bouclé sur un clip d'1 s : 0,75 s
            std::vector<an::Pose> poses;
            for (std::size_t a = 0; a < worlds.size(); ++a)
            {
                poses.push_back(an::restPose((*arm)->model()));
                REQUIRE((*arm)->clips()[clips[a]].sample(std::fmod(times[a], 1.0f), poses.back()).has_value());
            }
            REQUIRE((*crowd)->setAgents(worlds, clips, times).has_value());
            REQUIRE((*reference)->setAgents(worlds, poses).has_value());
            CHECK((*crowd)->agentCount() == 3);

            const auto fromModel = s.frame([](CommandEncoder &) {}, [&] { REQUIRE((*crowd)->draw(*s.renderer).has_value()); });
            const auto byHand = s.frame([](CommandEncoder &) {}, [&] { REQUIRE((*reference)->draw(*s.renderer).has_value()); });
            CHECK(litPixels(fromModel) > 0);
            CHECK((fromModel == byHand));

            CHECK((errorOf((*crowd)->setAgents(worlds, std::vector<std::uint32_t>{0, 2, 0}, times)) == ErrorCode::kOutOfRange));
            CHECK((errorOf((*crowd)->setAgents(worlds, clips, std::vector<float>{0.0f})) == ErrorCode::kInvalidArgument));
            CHECK((errorOf((*reference)->setAgents(worlds, clips, times)) == ErrorCode::kInvalidArgument)); // pas de clips
            CHECK((errorOf((*crowd)->setAgents(worlds, clips, std::vector<float>{0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f})) ==
                   ErrorCode::kInvalidArgument));
            CHECK(s.gpu->validationErrorCount() == 0);
        }
    }

    TEST_CASE("a texture recreated through a shared loader is rebuilt in every model; a stale model draws nothing")
    {
        FOR_EACH_BACKEND(backend)
        {
            tests::TempDir dir("animated_model");
            const fs::path texture = dir.path / "arm_albedo.png";
            writeTexture(texture, 4);
            const fs::path path = writeTexturedArm(dir.path, texture);
            Stage s(backend);
            auto loader = as::ModelLoader::create(*s.context);
            REQUIRE(loader.has_value());
            auto a = an::AnimatedModel::create(*s.context, *loader, path);
            auto b = an::AnimatedModel::create(*s.context, *loader, path);
            REQUIRE(a.has_value());
            REQUIRE(b.has_value());
            CHECK_FALSE((*a)->texturesStale());
            CHECK_FALSE((*b)->texturesStale());
            auto drawB = [&]
            {
                return s.frame([&](CommandEncoder &e) { REQUIRE((*b)->dispatch(e).has_value()); },
                               [&] { REQUIRE((*b)->draw(*s.renderer, s.camera).has_value()); });
            };
            auto drawA = [&]
            {
                return s.frame([&](CommandEncoder &e) { REQUIRE((*a)->dispatch(e).has_value()); },
                               [&] { REQUIRE((*a)->draw(*s.renderer, s.camera).has_value()); });
            };
            CHECK(litPixels(drawB()) > 0);
            CHECK(litPixels(drawA()) > 0);

            // Taille changée : le cache recrée la texture. A la relit et se reconstruit ; B, qui partage le chargeur, voit que sa
            // texture a été remplacée alors que le cache n'a plus rien à relire.
            writeTexture(texture, 8);
            fs::last_write_time(texture, fs::last_write_time(texture) + std::chrono::seconds(2));
            auto reloadedA = (*a)->reloadChanged();
            REQUIRE(reloadedA.has_value());
            CHECK(*reloadedA == 1);
            CHECK_FALSE((*a)->texturesStale());
            CHECK(litPixels(drawA()) > 0); // A reconstruit dessine encore le bras (revue PR #37)
            CHECK((*b)->texturesStale());
            CHECK(litPixels(drawB()) == 0); // B ne dessine pas avec des groupes liés à l'ancienne texture

            auto reloadedB = (*b)->reloadChanged();
            REQUIRE(reloadedB.has_value());
            CHECK(*reloadedB == 0); // rien à relire, mais B se reconstruit quand même
            CHECK_FALSE((*b)->texturesStale());
            CHECK(litPixels(drawB()) > 0);
            CHECK(s.gpu->validationErrorCount() == 0);
        }
    }

    // M10 bis L20, revue de la PR #156 : `setMaterial` et ses deux temps (`prepareMaterial`, `applyMaterial`).
    TEST_CASE("M10bis-L20 AnimatedModel::setMaterial (review of #156): indices below -1 refused; prepareMaterial changes nothing; "
              "only the material set is marked up to date; addTexture gives the same texture for the same file")
    {
        FOR_EACH_BACKEND(backend)
        {
            tests::TempDir dir("animated_model");
            const fs::path texture = dir.path / "arm_albedo.png";
            const fs::path other = dir.path / "other.png";
            writeTexture(texture, 4);
            writeTexture(other, 4);
            // Deux matériaux : le 0 (sans texture) dessine le bras, le 1 prend sa couleur d'une image du disque.
            as::Model m = makeArm();
            m.images.push_back({.name = "arm_albedo", .path = texture, .encoded = {}, .mimeType = "image/png"});
            m.textures.push_back({.image = 0, .sampler = -1});
            m.materials.push_back(m.materials[0]);
            m.materials[1].baseColor.texture = 0;
            Stage s(backend);
            auto loader = as::ModelLoader::create(*s.context);
            REQUIRE(loader.has_value());
            auto made = an::AnimatedModel::create(*s.context, *loader, m);
            REQUIRE(made.has_value());
            an::AnimatedModel &model = **made;
            REQUIRE(model.model().materials.size() == 2);
            CHECK_FALSE(model.texturesStale());

            // (a) Un indice de texture sous -1 est refusé avant tout changement ; le modèle se reconstruit encore.
            as::MaterialData bad = model.model().materials[0];
            bad.baseColor.texture = -5;
            CHECK((errorOf(model.setMaterial(0, bad)) == ErrorCode::kInvalidArgument));
            CHECK(model.model().materials[0].baseColor.texture == -1);
            CHECK(model.rebuild().has_value());

            // `prepareMaterial` seul ne change rien ; `applyMaterial` pose le matériau préparé.
            const auto before = model.renderModel().materials()[0];
            as::MaterialData red = model.model().materials[0];
            red.baseColorFactor = {1.0f, 0.0f, 0.0f, 1.0f};
            auto change = model.prepareMaterial(0, red);
            REQUIRE(change.has_value());
            CHECK(model.renderModel().materials()[0] == before);
            CHECK(model.model().materials[0].baseColorFactor.y == doctest::Approx(1.0f));
            model.applyMaterial(std::move(*change));
            CHECK(model.renderModel().materials()[0] != before);
            CHECK(model.model().materials[0].baseColorFactor.y == doctest::Approx(0.0f));

            // (b) La texture du matériau 1 recréée par le cache (taille changée) : changer le matériau 0 ne la note pas à jour ;
            // `reloadChanged` refait donc le modèle.
            writeTexture(texture, 8);
            fs::last_write_time(texture, fs::last_write_time(texture) + std::chrono::seconds(2));
            CHECK(loader->reloadChanged() == 1);
            CHECK(model.texturesStale());
            REQUIRE(model.setMaterial(0, model.model().materials[0]).has_value());
            CHECK(model.texturesStale()); // avant la revue : faux, et le matériau 1 gardait l'ancienne texture
            auto reloaded = model.reloadChanged();
            REQUIRE(reloaded.has_value());
            CHECK_FALSE(model.texturesStale());

            // (b2) Une texture recréée (taille changée : nouveau handle) entre `prepareMaterial` et `applyMaterial` : le groupe
            // préparé lie celle de la préparation, les poignées notées sont donc celles de la préparation et le modèle reste à
            // refaire (revue de #156 : avant, les poignées relues à l'application cachaient la reconstruction).
            auto prepared = model.prepareMaterial(1, model.model().materials[1]);
            REQUIRE(prepared.has_value());
            writeTexture(texture, 16);
            fs::last_write_time(texture, fs::last_write_time(texture) + std::chrono::seconds(2));
            CHECK(loader->reloadChanged() == 1);
            model.applyMaterial(std::move(*prepared));
            CHECK(model.texturesStale());
            REQUIRE(model.reloadChanged().has_value());
            CHECK_FALSE(model.texturesStale());
            // Le matériau 1 lui-même changé : ses textures sont à jour.
            writeTexture(texture, 4);
            fs::last_write_time(texture, fs::last_write_time(texture) + std::chrono::seconds(4));
            CHECK(loader->reloadChanged() == 1);
            CHECK(model.texturesStale());
            REQUIRE(model.setMaterial(1, model.model().materials[1]).has_value());
            CHECK_FALSE(model.texturesStale());

            // (c) `addTexture` : le même fichier rend sa texture d'avant (et la texture du fichier du modèle) ; un autre en ajoute une.
            const std::size_t textures = model.model().textures.size();
            const int first = model.addTexture({.name = "mask", .path = other, .encoded = {}, .mimeType = {}});
            CHECK(model.model().textures.size() == textures + 1);
            CHECK(model.addTexture({.name = "mask again", .path = other, .encoded = {}, .mimeType = {}}) == first);
            CHECK(model.addTexture({.name = "albedo", .path = texture, .encoded = {}, .mimeType = {}}) == 0);
            CHECK(model.model().textures.size() == textures + 1);
            CHECK(model.model().images.size() == textures + 1);
            CHECK(model.rebuild().has_value());
            CHECK(s.gpu->validationErrorCount() == 0);
        }
    }

    TEST_CASE("followPlayer: a shorter looped clip resumes at the same phase, a clip played once holds its last pose")
    {
        FOR_EACH_BACKEND(backend)
        {
            tests::TempDir dir("animated_model");
            as::Model longer = makeArm();
            longer.animations[0].duration = 2.0f;
            for (float &time : longer.animations[0].channels[0].times)
            {
                time *= 2.0f;
            }
            const fs::path longPath = dir.path / "long_arm.gltf";
            REQUIRE(as::saveGltf(longer, longPath).has_value());
            Stage s(backend);
            auto source = an::AnimatedModel::create(*s.context, longPath);
            auto target = an::AnimatedModel::create(*s.context, writeArm(dir.path)); // le même clip en une seconde
            REQUIRE(source.has_value());
            REQUIRE(target.has_value());
            for (const an::LoopMode mode : {an::LoopMode::kLoop, an::LoopMode::kOnce})
            {
                an::PlayOptions options;
                options.loop = mode;
                REQUIRE((*source)->play("bend", options).has_value());
                REQUIRE((*source)->update(1.5f).has_value());
                REQUIRE((*target)->followPlayer(**source).has_value());
                CHECK((*target)->currentTime() == doctest::Approx(mode == an::LoopMode::kLoop ? 0.5f : 1.0f));
            }
        }
    }

    TEST_CASE("API-39 (frozen before the change) the player: a clip played once holds its last pose, stop rests, followPlayer drops a fade")
    {
        tests::TempDir dir("animated_model");
        const std::vector<Backend> backends = tests::backendsToRun();
        if (backends.empty())
        {
            MESSAGE("no GPU device: skipped");
            return;
        }
        Gpu gpu(backends.front());
        REQUIRE(gpu.device);
        auto context = rd::RenderContext::create(*gpu.device, shaderDir());
        auto arm = an::AnimatedModel::create(*context, writeArm(dir.path));
        auto other = an::AnimatedModel::create(*context, writeArm(dir.path));
        REQUIRE(arm.has_value());
        REQUIRE(other.has_value());
        const an::Pose rest = an::restPose((*arm)->model());

        // Joué une fois : le temps s'arrête à la durée, le clip reste le clip courant, sa dernière pose est tenue.
        REQUIRE((*arm)->play("bend", {.loop = an::LoopMode::kOnce}).has_value());
        REQUIRE((*arm)->update(0.6f).has_value());
        REQUIRE((*arm)->update(0.6f).has_value());
        CHECK((*arm)->current() == "bend");
        CHECK((*arm)->currentTime() == doctest::Approx(1.0f));
        const glm::quat held = (*arm)->pose().nodes[2].rotation;
        REQUIRE((*arm)->update(5.0f).has_value());
        CHECK(((*arm)->pose().nodes[2].rotation == held));
        CHECK_FALSE((*arm)->inTransition());

        // Fondu : poids = temps écoulé / durée, puis fini (plus de transition) ; pose entre les deux clips au milieu.
        REQUIRE((*arm)->crossFade("twist", 0.4f).has_value());
        CHECK((*arm)->inTransition());
        CHECK((*arm)->blendWeight() == doctest::Approx(0.0f));
        REQUIRE((*arm)->update(0.2f).has_value());
        CHECK((*arm)->blendWeight() == doctest::Approx(0.5f));
        CHECK((*arm)->current() == "twist");

        // followPlayer reprend clip, temps et vitesse, sans le fondu (G614).
        REQUIRE((*other)->followPlayer(**arm).has_value());
        CHECK((*other)->current() == "twist");
        CHECK((*other)->currentTime() == doctest::Approx((*arm)->currentTime()));
        CHECK_FALSE((*other)->inTransition());

        REQUIRE((*arm)->update(0.2f).has_value());
        CHECK_FALSE((*arm)->inTransition());

        // stop : plus de clip, pose de repos tout de suite, et `update` la garde.
        REQUIRE((*arm)->stop().has_value());
        CHECK((*arm)->current().empty());
        CHECK_FALSE((*arm)->inTransition());
        REQUIRE((*arm)->update(0.5f).has_value());
        CHECK(((*arm)->pose().nodes[2].rotation == rest.nodes[2].rotation));
        CHECK(((*arm)->pose().nodes[1].rotation == rest.nodes[1].rotation));
        // followPlayer d'un modèle qui ne joue rien : rien ne change.
        REQUIRE((*other)->followPlayer(**arm).has_value());
        CHECK((*other)->current() == "twist");
    }

    TEST_CASE("API-39 the player: finished, stop with a fade to rest, speed and loop in place, pause, playback carried with its fade")
    {
        tests::TempDir dir("animated_model");
        const std::vector<Backend> backends = tests::backendsToRun();
        if (backends.empty())
        {
            MESSAGE("no GPU device: skipped");
            return;
        }
        Gpu gpu(backends.front());
        REQUIRE(gpu.device);
        auto context = rd::RenderContext::create(*gpu.device, shaderDir());
        auto arm = an::AnimatedModel::create(*context, writeArm(dir.path));
        auto other = an::AnimatedModel::create(*context, writeArm(dir.path));
        REQUIRE(arm.has_value());
        REQUIRE(other.has_value());
        const an::Pose rest = an::restPose((*arm)->model());

        // finished : only a clip played once, at its end.
        CHECK_FALSE((*arm)->finished());
        REQUIRE((*arm)->play("bend").has_value());
        REQUIRE((*arm)->update(3.0f).has_value());
        CHECK_FALSE((*arm)->finished());      // loops
        (*arm)->setLoop(an::LoopMode::kOnce); // in place : time kept
        CHECK((*arm)->playOptions().loop == an::LoopMode::kOnce);
        REQUIRE((*arm)->update(0.5f).has_value());
        CHECK_FALSE((*arm)->finished());
        REQUIRE((*arm)->setSpeed(4.0f).has_value());
        CHECK((errorOf((*arm)->setSpeed(std::numeric_limits<float>::quiet_NaN())) == ErrorCode::kInvalidArgument));
        REQUIRE((*arm)->update(0.2f).has_value());
        CHECK((*arm)->finished());
        CHECK((*arm)->current() == "bend");

        // Pause : neither the time nor the fade move.
        REQUIRE((*arm)->crossFade("twist", 0.4f).has_value());
        REQUIRE((*arm)->update(0.1f).has_value());
        (*arm)->setPaused(true);
        const float time = (*arm)->currentTime();
        const float weight = (*arm)->blendWeight();
        REQUIRE((*arm)->update(1.0f).has_value());
        CHECK((*arm)->currentTime() == time);
        CHECK((*arm)->blendWeight() == weight);

        // The whole state, fade and pause included, on another model ; then on with it.
        REQUIRE((*other)->setPlayback((*arm)->playback()).has_value());
        CHECK((*other)->current() == "twist");
        CHECK((*other)->inTransition());
        CHECK((*other)->blendWeight() == doctest::Approx(weight));
        CHECK((*other)->paused());
        (*arm)->setPaused(false);
        (*other)->setPaused(false);
        REQUIRE((*arm)->update(0.1f).has_value());
        REQUIRE((*other)->update(0.1f).has_value());
        for (std::size_t n = 0; n < rest.nodes.size(); ++n)
            CHECK(((*arm)->pose().nodes[n].rotation == (*other)->pose().nodes[n].rotation));
        // A clip this model has not : rest. Not finite : refused.
        an::Playback missing = (*arm)->playback();
        missing.clip = "nope";
        REQUIRE((*other)->setPlayback(missing).has_value());
        CHECK((*other)->current().empty());
        CHECK_FALSE((*other)->inTransition());
        missing.time = std::numeric_limits<float>::infinity();
        CHECK((errorOf((*other)->setPlayback(missing)) == ErrorCode::kInvalidArgument));

        // stop(seconds) : no clip at once, a fade to the rest pose, then rest.
        REQUIRE((*arm)->update(0.5f).has_value());
        const float bent = std::abs((*arm)->pose().nodes[1].rotation.y);
        CHECK(bent > 0.05f);
        REQUIRE((*arm)->stop(0.4f).has_value());
        CHECK((*arm)->current().empty());
        CHECK((*arm)->inTransition());
        REQUIRE((*arm)->stop(0.4f).has_value()); // already fading : unchanged
        REQUIRE((*arm)->update(0.2f).has_value());
        CHECK(std::abs((*arm)->pose().nodes[1].rotation.y) < bent);
        CHECK(std::abs((*arm)->pose().nodes[1].rotation.y) > 0.0f);
        REQUIRE((*other)->setPlayback((*arm)->playback()).has_value()); // the fade to rest is carried too
        CHECK((*other)->inTransition());
        REQUIRE((*arm)->update(0.3f).has_value());
        CHECK_FALSE((*arm)->inTransition());
        CHECK(((*arm)->pose().nodes[1].rotation == rest.nodes[1].rotation));
        CHECK((errorOf((*arm)->stop(std::numeric_limits<float>::infinity())) == ErrorCode::kInvalidArgument));
    }

    TEST_CASE("API-39 (frozen before the layers) the player: poses of a play, a fade, a fade to rest and a carried playback, node by node")
    {
        // Règle 2 : la pose rendue par le lecteur à un seul clip (et son fondu) avant l'arrivée des couches (lot 2), calculée ici
        // à la main depuis les clips (`Clip::sample` sur la pose de repos, `blendPoses`) : les couches ne doivent rien y changer.
        tests::TempDir dir("animated_model");
        const std::vector<Backend> backends = tests::backendsToRun();
        if (backends.empty())
        {
            MESSAGE("no GPU device: skipped");
            return;
        }
        Gpu gpu(backends.front());
        REQUIRE(gpu.device);
        auto context = rd::RenderContext::create(*gpu.device, shaderDir());
        auto arm = an::AnimatedModel::create(*context, writeArm(dir.path));
        auto other = an::AnimatedModel::create(*context, writeArm(dir.path));
        REQUIRE(arm.has_value());
        REQUIRE(other.has_value());
        const an::Pose rest = an::restPose((*arm)->model());
        const auto &clips = (*arm)->clips();
        const auto sampled = [&](std::size_t clip, float time)
        {
            an::Pose pose = rest;
            REQUIRE(clips[clip].sample(time, pose).has_value());
            return pose;
        };
        const auto same = [](const an::Pose &a, const an::Pose &b)
        {
            REQUIRE(a.nodes.size() == b.nodes.size());
            for (std::size_t n = 0; n < a.nodes.size(); ++n)
            {
                INFO("node ", n);
                CHECK(a.nodes[n].rotation.x == doctest::Approx(b.nodes[n].rotation.x).epsilon(1e-5));
                CHECK(a.nodes[n].rotation.y == doctest::Approx(b.nodes[n].rotation.y).epsilon(1e-5));
                CHECK(a.nodes[n].rotation.z == doctest::Approx(b.nodes[n].rotation.z).epsilon(1e-5));
                CHECK(a.nodes[n].rotation.w == doctest::Approx(b.nodes[n].rotation.w).epsilon(1e-5));
                CHECK(a.nodes[n].translation == b.nodes[n].translation);
                CHECK(a.nodes[n].scale == b.nodes[n].scale);
            }
        };

        REQUIRE((*arm)->play("bend").has_value()); // en boucle par défaut (PlayOptions)
        same((*arm)->pose(), sampled(0, 0.0f));
        REQUIRE((*arm)->update(0.3f).has_value());
        same((*arm)->pose(), sampled(0, 0.3f));
        REQUIRE((*arm)->crossFade("twist", 0.5f).has_value());
        REQUIRE((*arm)->update(0.2f).has_value());
        same((*arm)->pose(), *an::blendPoses(sampled(0, 0.5f), sampled(1, 0.2f), 0.4f));
        REQUIRE((*arm)->update(0.4f).has_value());
        CHECK_FALSE((*arm)->inTransition());
        same((*arm)->pose(), sampled(1, 0.6f));
        REQUIRE((*arm)->stop(0.4f).has_value());
        REQUIRE((*arm)->update(0.1f).has_value());
        same((*arm)->pose(), *an::blendPoses(sampled(1, 0.7f), rest, 0.25f));

        // L'état porté : champs du fondu vers le repos, et la même pose sur l'autre modèle.
        const an::Playback state = (*arm)->playback();
        CHECK(state.clip.empty());
        CHECK(state.from == "twist");
        CHECK(state.fromTime == doctest::Approx(0.7f));
        CHECK(state.fadeElapsed == doctest::Approx(0.1f));
        CHECK(state.fadeDuration == doctest::Approx(0.4f));
        CHECK_FALSE(state.paused);
        REQUIRE((*other)->setPlayback(state).has_value());
        same((*other)->pose(), (*arm)->pose());
        REQUIRE((*arm)->update(0.5f).has_value());
        REQUIRE((*other)->update(0.5f).has_value());
        same((*arm)->pose(), rest);
        same((*other)->pose(), rest);
        CHECK_FALSE((*arm)->inTransition());

        // Joué une fois à rebours depuis 0 : le temps reste à 0, ce n'est pas une fin.
        REQUIRE((*arm)->play("bend", {.loop = an::LoopMode::kOnce, .speed = -1.0f}).has_value());
        REQUIRE((*arm)->update(0.5f).has_value());
        CHECK((*arm)->currentTime() == 0.0f);
        CHECK_FALSE((*arm)->finished());
        // Une pose imposée arrête le lecteur ; `update` la garde ; `stop()` rend le repos.
        an::Pose pose = rest;
        pose.nodes[1].rotation = glm::angleAxis(0.4f, Vec3(0, 1, 0));
        REQUIRE((*arm)->setPose(pose).has_value());
        REQUIRE((*arm)->update(0.5f).has_value());
        same((*arm)->pose(), pose);
        REQUIRE((*arm)->stop().has_value());
        same((*arm)->pose(), rest);
        CHECK((*arm)->playback().clip.empty());
        CHECK((*arm)->playback().from.empty());
    }

    TEST_CASE(
        "API-39 layers on the player: layer 0 is crossFade, layers over the base, stop(seconds) fades them, setPose and stop() clear them")
    {
        tests::TempDir dir("animated_model");
        const std::vector<Backend> backends = tests::backendsToRun();
        if (backends.empty())
        {
            MESSAGE("no GPU device: skipped");
            return;
        }
        Gpu gpu(backends.front());
        REQUIRE(gpu.device);
        auto context = rd::RenderContext::create(*gpu.device, shaderDir());
        auto arm = an::AnimatedModel::create(*context, writeArm(dir.path));
        auto other = an::AnimatedModel::create(*context, writeArm(dir.path));
        REQUIRE(arm.has_value());
        REQUIRE(other.has_value());
        const an::Pose rest = an::restPose((*arm)->model());
        const auto &clips = (*arm)->clips();
        const auto sampled = [&](std::size_t clip, float time)
        {
            an::Pose pose = rest;
            REQUIRE(clips[clip].sample(time, pose).has_value());
            return pose;
        };
        // Une couche pose son clip par `blend` (slerp normalisé) : égal à 1e-5 près, pas au bit.
        const auto close = [](const glm::quat &a, const glm::quat &b)
        {
            return std::abs(a.x - b.x) < 1e-5f && std::abs(a.y - b.y) < 1e-5f && std::abs(a.z - b.z) < 1e-5f && std::abs(a.w - b.w) < 1e-5f;
        };

        // Layer 0 : the whole body, as crossFade ; options other than replace / weight 1 / every node refused there.
        REQUIRE((*arm)->playLayer(0, "twist").has_value());
        CHECK((*arm)->current() == "twist");
        CHECK((*arm)->layerClip(0) == "twist");
        CHECK((errorOf((*arm)->playLayer(0, "bend", 0.0f, {.weight = 0.5f})) == ErrorCode::kInvalidArgument));
        CHECK((errorOf((*arm)->playLayer(-1, "bend")) == ErrorCode::kInvalidArgument));
        CHECK((errorOf((*arm)->playLayer(1, "nope")) == ErrorCode::kNotFound));
        // Layer 1 : « bend » on the elbow only, over « twist » on the shoulder.
        REQUIRE((*arm)->playLayer(1, "bend", 0.0f, {.bones = an::LayerBones::kAnimated}).has_value());
        CHECK((*arm)->layers() == std::vector<int>{1});
        CHECK((*arm)->freeLayer() == 2);
        REQUIRE((*arm)->update(0.4f).has_value());
        CHECK((*arm)->layerTime(1) == doctest::Approx(0.4f));
        CHECK(((*arm)->pose().nodes[1].rotation == sampled(1, 0.4f).nodes[1].rotation));
        CHECK(close((*arm)->pose().nodes[2].rotation, sampled(0, 0.4f).nodes[2].rotation));

        // The state carries the layers ; pause holds them.
        REQUIRE((*other)->setPlayback((*arm)->playback()).has_value());
        CHECK((*other)->layers() == std::vector<int>{1});
        CHECK(((*other)->pose().nodes[2].rotation == (*arm)->pose().nodes[2].rotation));
        (*arm)->setPaused(true);
        REQUIRE((*arm)->update(0.3f).has_value());
        CHECK((*arm)->layerTime(1) == doctest::Approx(0.4f));
        (*arm)->setPaused(false);

        // stopLayer(0) : the base only ; stop(seconds) : the base and the layers fade out ; then nothing.
        REQUIRE((*arm)->stopLayer(0, 0.0f).has_value());
        CHECK((*arm)->current().empty());
        CHECK((*arm)->layers() == std::vector<int>{1});
        CHECK(((*arm)->pose().nodes[1].rotation == rest.nodes[1].rotation));
        REQUIRE((*arm)->playLayer(0, "twist").has_value());
        REQUIRE((*arm)->stop(0.2f).has_value());
        CHECK((*arm)->layers().empty());
        CHECK((*arm)->layerInTransition(1));
        REQUIRE((*arm)->update(0.25f).has_value());
        CHECK((*arm)->layerStack().empty());
        CHECK(((*arm)->pose().nodes[2].rotation == rest.nodes[2].rotation));

        // stop() and setPose : the layers go at once.
        REQUIRE((*other)->stop().has_value());
        CHECK((*other)->layerStack().empty());
        REQUIRE((*other)->playLayer(2, "bend").has_value());
        an::Pose pose = rest;
        pose.nodes[1].rotation = glm::angleAxis(0.4f, Vec3(0, 1, 0));
        REQUIRE((*other)->setPose(pose).has_value());
        CHECK((*other)->layerStack().empty());
        // A layer played over a model that plays nothing : over its held pose.
        REQUIRE((*other)->playLayer(1, "bend", 0.0f, {.bones = an::LayerBones::kAnimated}).has_value());
        REQUIRE((*other)->update(0.5f).has_value());
        CHECK(((*other)->pose().nodes[1].rotation == pose.nodes[1].rotation));
        CHECK(close((*other)->pose().nodes[2].rotation, sampled(0, 0.5f).nodes[2].rotation));
        CHECK(gpu->validationErrorCount() == 0);
    }
}
