// G1460 à G1462 : copies d'un même modèle. Un seul programme de skinning ; données du fichier, géométrie et groupes des matériaux
// partagés tant qu'une copie ne change pas les siens ; un tampon de sommets déformés commun, une place par personnage, un dispatch pour
// tous ; dessins des copies regroupés, même image à l'octet. Sans erreur de validation, sur chaque backend.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/assets/geometry_cache.hpp>
#include <orosmo/assets/model_loader.hpp>
#include <orosmo/assets/render_model.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/render_context.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace an = orosmo::anim;
namespace as = orosmo::assets;
namespace rd = orosmo::renderer;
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

fs::path writeArm(const fs::path &dir)
{
    const fs::path path = dir / "arm.gltf";
    REQUIRE(as::saveGltf(makeArm(), path).has_value());
    return path;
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

// Sommets déformés d'une copie, lus à sa place dans le tampon commun, et ceux que le calcul du processeur donne pour sa pose.
void checkSkinned(Device &device, const as::Model &data, const rd::Mesh &mesh, const an::Pose &pose)
{
    const std::size_t floats = 8 * rd::kPbrVertexFloats;
    auto bytes =
        device.readBuffer(mesh.vertexBuffer(), static_cast<std::uint64_t>(mesh.vertexOffset()) * rd::kPbrVertexFloats * 4, floats * 4);
    REQUIRE(bytes.has_value());
    std::vector<float> got(floats);
    std::memcpy(got.data(), bytes->data(), bytes->size());
    const as::MeshPrimitive &prim = data.meshes[0].primitives[0];
    auto world = an::worldMatrices(an::nodeParents(data), pose);
    REQUIRE(world.has_value());
    auto expected = an::skinVertices(as::pbrVertices(prim), prim.joints, prim.weights, an::jointPalette(data.skins[0], *world, 0));
    REQUIRE(expected.has_value());
    float worst = 0.0f;
    for (std::size_t i = 0; i < floats; ++i)
    {
        worst = std::max(worst, std::abs(got[i] - (*expected)[i]));
    }
    CHECK(worst <= 1e-4f);
}

void checkSkinned(Device &device, const an::AnimatedModel &model)
{
    checkSkinned(device, model.model(), model.renderModel().mesh(0), model.pose());
}

glm::mat4 placed(int i, int count)
{
    const float x = (static_cast<float>(i) + 0.5f) / static_cast<float>(count) * 5.0f - 2.5f;
    return glm::scale(
        glm::translate(glm::mat4(1.0f), glm::vec3(x, 0.5f + 0.1f * static_cast<float>(i % 3), 0.3f * static_cast<float>(i % 2))),
        glm::vec3(0.6f));
}

} // namespace

TEST_SUITE("anim/model-copies/gpu")
{
    TEST_CASE("G1460 ShaderLibrary::sharedCompute gives one program; variant adds a define once")
    {
        const std::vector<Backend> backends = tests::backendsToRun();
        if (backends.empty())
        {
            MESSAGE("no GPU device: skipped");
            return;
        }
        Gpu gpu(backends.front());
        REQUIRE(gpu.device);
        rd::ShaderLibrary library(*gpu.device);
        auto a = library.sharedCompute(shaderDir() / "skin.comp");
        auto b = library.sharedCompute(shaderDir() / "skin.comp");
        REQUIRE(a.has_value());
        REQUIRE(b.has_value());
        CHECK(*a == *b);
        CHECK(library.watchedStageCount() == 1);
        CHECK_FALSE(library.sharedCompute(shaderDir() / "absent.comp").has_value());
        CHECK_FALSE(library.variant(*a, {"OROSMO_DRAW_TABLE", "1"}).has_value()); // un calcul n'a pas de variante de dessin
        auto mesh = library.loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag");
        REQUIRE(mesh.has_value());
        auto table = library.variant(*mesh, {"OROSMO_DRAW_TABLE", "1"});
        REQUIRE(table.has_value());
        CHECK(*table != *mesh);
        CHECK(*library.variant(*mesh, {"OROSMO_DRAW_TABLE", "1"}) == *table);
        const std::size_t before = library.programCount();
        table->reset();
        mesh->reset(); // la variante part avec son programme
        CHECK(library.programCount() == before - 2);
    }

    TEST_CASE("G1461 ModelLoader::loadShared: the same data while a copy holds it, read again when the file or its buffer changes")
    {
        const std::vector<Backend> backends = tests::backendsToRun();
        if (backends.empty())
        {
            MESSAGE("no GPU device: skipped");
            return;
        }
        tests::TempDir dir("model_copies");
        const fs::path path = writeArm(dir.path);
        Gpu gpu(backends.front());
        REQUIRE(gpu.device);
        auto context = rd::RenderContext::create(*gpu.device, shaderDir());
        auto loader = as::ModelLoader::create(*context);
        REQUIRE(loader.has_value());
        auto first = loader->loadShared(path);
        REQUIRE(first.has_value());
        auto second = loader->loadShared(path);
        REQUIRE(second.has_value());
        CHECK(*first == *second);
        const fs::path buffer = dir.path / "arm.bin";
        for (const fs::path &file : {path, buffer})
        {
            if (!fs::exists(file)) // tampons inclus dans le fichier
            {
                continue;
            }
            const auto held = loader->loadShared(path);
            fs::last_write_time(file, fs::last_write_time(file) + std::chrono::seconds(2));
            auto again = loader->loadShared(path);
            REQUIRE(again.has_value());
            CHECK(*again != *held);
        }
        CHECK_FALSE(loader->loadShared(dir.path / "absent.gltf").has_value());

        // Un chemin relatif : le même nom, la même taille et la même date dans un autre dossier courant font un autre fichier.
        tests::TempDir other("model_copies_other");
        const fs::path twin = writeArm(other.path);
        fs::last_write_time(twin, fs::last_write_time(path));
        if (fs::exists(buffer))
        {
            fs::last_write_time(other.path / "arm.bin", fs::last_write_time(buffer));
        }
        const struct CurrentPath
        {
            fs::path before = fs::current_path();
            ~CurrentPath()
            {
                std::error_code ignored;
                fs::current_path(before, ignored);
            }
        } restore;
        fs::current_path(dir.path);
        const auto here = loader->loadShared(path.filename());
        fs::current_path(other.path);
        const auto there = loader->loadShared(path.filename());
        REQUIRE(here.has_value());
        REQUIRE(there.has_value());
        CHECK(*here != *there);
    }

    TEST_CASE("G1461 copies of a character: one geometry, one buffer, each its own place, pose and material")
    {
        FOR_EACH_BACKEND(backend)
        {
            tests::TempDir dir("model_copies");
            const fs::path path = writeArm(dir.path);
            Stage s(backend);
            if (!an::SkinnedModel::supportedBy(s.gpu->capabilities()))
            {
                MESSAGE("no compute skinning on this device: skipped");
                continue;
            }
            auto loader = as::ModelLoader::create(*s.context);
            REQUIRE(loader.has_value());
            constexpr int kCount = 12;
            std::vector<std::unique_ptr<an::AnimatedModel>> arms;
            std::vector<const an::AnimatedModel *> all;
            const auto add = [&](int i)
            {
                auto arm = an::AnimatedModel::create(*s.context, *loader, path);
                REQUIRE(arm.has_value());
                REQUIRE((*arm)->play(i % 2 == 0 ? "bend" : "twist").has_value());
                REQUIRE((*arm)->update(0.07f * static_cast<float>(i)).has_value());
                (*arm)->setTransform(placed(i, kCount));
                arms.push_back(std::move(*arm));
            };
            for (int i = 0; i < kCount; ++i)
            {
                add(i);
            }
            CHECK(loader->geometry().primitiveCount() == 1);
            CHECK(&arms[0]->model() == &arms[1]->model()); // les données du fichier, une fois
            const auto &output = arms[0]->renderModel().skinOutput(0);
            REQUIRE(output != nullptr);
            CHECK(output->geometry().outputCount() == kCount);
            CHECK(output->geometry().blockCount() == 5); // 1, 1, 2, 4, 8 places
            // Deux copies n'ont jamais la même place.
            for (int i = 0; i < kCount; ++i)
            {
                for (int j = i + 1; j < kCount; ++j)
                {
                    const rd::Mesh &a = arms[static_cast<std::size_t>(i)]->renderModel().mesh(0);
                    const rd::Mesh &b = arms[static_cast<std::size_t>(j)]->renderModel().mesh(0);
                    CHECK_FALSE((a.vertexBuffer() == b.vertexBuffer() && a.vertexOffset() == b.vertexOffset()));
                    CHECK(a.indexBuffer() == b.indexBuffer());
                }
            }
            const auto dispatchAll = [&](CommandEncoder &e)
            {
                all.clear();
                for (const auto &arm : arms)
                {
                    all.push_back(arm.get());
                }
                REQUIRE(an::AnimatedModel::dispatchAll(e, all).has_value());
            };
            s.gpu.run(dispatchAll);
            for (const auto &arm : arms)
            {
                checkSkinned(*s.gpu.device, *arm);
            }

            // Une copie détruite rend sa place à la suivante ; les autres gardent leurs sommets.
            const std::int32_t freed = arms[9]->renderModel().mesh(0).vertexOffset();
            const BufferHandle buffer = arms[9]->renderModel().mesh(0).vertexBuffer();
            arms.erase(arms.begin() + 9);
            add(9);
            CHECK(arms.back()->renderModel().mesh(0).vertexBuffer() == buffer);
            CHECK(arms.back()->renderModel().mesh(0).vertexOffset() == freed);
            // Une seule copie déformée dans cet envoi : les autres ne changent pas.
            REQUIRE(arms[4]->update(0.11f).has_value());
            s.gpu.run([&](CommandEncoder &e) { REQUIRE(arms[4]->dispatch(e).has_value()); });
            for (std::size_t i = 0; i + 1 < arms.size(); ++i) // la dernière n'a pas encore été déformée
            {
                checkSkinned(*s.gpu.device, *arms[i]);
            }

            // Matériaux : le même groupe tant qu'ils sont identiques ; une copie qui change le sien (paramètres, ou données) le garde
            // pour elle, et son maillage le suit au dessin.
            const auto groupOf = [&](std::size_t i) { return arms[i]->renderModel().materials()[0]->group(); };
            CHECK(groupOf(0) == groupOf(1));
            CHECK(arms[0]->renderModel().materials()[0] != arms[1]->renderModel().materials()[0]);
            const BindGroupHandle common = groupOf(1);
            rd::PbrParams red = arms[0]->renderModel().materials()[0]->params();
            red.baseColorFactor = {1.0f, 0.0f, 0.0f, 1.0f};
            REQUIRE(arms[0]->renderModel().materials()[0]->setParams(red).has_value());
            CHECK(groupOf(0) != common);
            CHECK(groupOf(1) == common);
            CHECK(arms[1]->renderModel().materials()[0]->params().baseColorFactor.y == doctest::Approx(1.0f));
            as::MaterialData green = arms[2]->model().materials[0];
            green.baseColorFactor = {0.0f, 1.0f, 0.0f, 1.0f};
            REQUIRE(arms[2]->setMaterial(0, green).has_value());
            CHECK(&arms[2]->model() != &arms[1]->model());
            CHECK(arms[1]->model().materials[0].baseColorFactor.x == doctest::Approx(1.0f));
            const auto onlyRed = s.frame(dispatchAll, [&] { REQUIRE(arms[0]->draw(*s.renderer, s.camera).has_value()); });
            CHECK(arms[0]->renderModel().mesh(0).textureGroup() == groupOf(0));
            int wrong = 0;
            for (std::size_t p = 0; p + 3 < onlyRed.size(); p += 4)
            {
                wrong += static_cast<std::uint8_t>(onlyRed[p + 1]) > 0 ? 1 : 0;
            }
            CHECK(litPixels(onlyRed) > 0);
            CHECK(wrong == 0);
            // La dernière copie partie, plus rien n'est tenu.
            arms.clear();
            CHECK(loader->geometry().primitiveCount() == 0);
            CHECK(s.gpu->validationErrorCount() == 0);
        }
    }

    TEST_CASE("G1461 materials of a pool: once shared, a buffer is never written again; a group set by hand on a mesh stays")
    {
        const std::vector<Backend> backends = tests::backendsToRun();
        if (backends.empty())
        {
            MESSAGE("no GPU device: skipped");
            return;
        }
        Stage s(backends.front());
        auto defaults = rd::PbrDefaults::create(*s.gpu.device);
        REQUIRE(defaults.has_value());
        rd::PbrMaterialPool pool;
        auto a = pool.create(*s.gpu.device, {}, *defaults);
        auto b = pool.create(*s.gpu.device, {}, *defaults);
        REQUIRE(a.has_value());
        REQUIRE(b.has_value());
        const BindGroupHandle common = (*a)->group();
        REQUIRE((*b)->group() == common);
        rd::PbrParams params;
        params.baseColorFactor = {1.0f, 0.0f, 0.0f, 1.0f};
        REQUIRE((*a)->setParams(params).has_value());
        CHECK((*a)->group() != common);
        // Seul à tenir les ressources communes : un dessin de `a`, enregistré avant, les lit peut-être encore.
        REQUIRE((*b)->setParams(params).has_value());
        CHECK((*b)->group() != common);
        const BindGroupHandle own = (*b)->group();
        params.roughness = 0.25f;
        REQUIRE((*b)->setParams(params).has_value()); // à lui seul depuis le début : réécrites sur place
        CHECK((*b)->group() == own);

        auto loader = as::ModelLoader::create(*s.context);
        REQUIRE(loader.has_value());
        auto model = loader->createRenderModel(makeArm());
        REQUIRE(model.has_value());
        const auto &material = model->materials()[0];
        params = material->params();
        auto instance = material->instantiate(params, "by hand");
        REQUIRE(instance.has_value());
        model->mesh(0).setMaterialGroup((*instance)->group());
        REQUIRE(material->rebuild(nullptr).has_value()); // nouveau groupe du matériau d'origine
        model->placeMeshes();
        CHECK(model->mesh(0).textureGroup() == (*instance)->group());
        CHECK(s.gpu->validationErrorCount() == 0);
    }

    TEST_CASE("G1461 updateVertices on one copy of a still model leaves the others alone")
    {
        FOR_EACH_BACKEND(backend)
        {
            Stage s(backend);
            auto loader = as::ModelLoader::create(*s.context);
            REQUIRE(loader.has_value());
            as::Model still = makeArm();
            still.nodes[0].skin = -1;
            auto a = loader->createRenderModel(still);
            auto b = loader->createRenderModel(still);
            REQUIRE(a.has_value());
            REQUIRE(b.has_value());
            CHECK(a->mesh(0).vertexBuffer() == b->mesh(0).vertexBuffer());
            CHECK(a->mesh(0).staticVertices());
            const std::vector<float> moved(3, 9.0f);
            REQUIRE(a->mesh(0).updateVertices(moved).has_value());
            CHECK(a->mesh(0).vertexBuffer() != b->mesh(0).vertexBuffer());
            CHECK_FALSE(a->mesh(0).staticVertices());
            CHECK(b->mesh(0).staticVertices());
            const std::vector<float> rest = as::pbrVertices(still.meshes[0].primitives[0]);
            for (const auto &[mesh, first] : {std::pair{&a->mesh(0), 9.0f}, std::pair{&b->mesh(0), rest[0]}})
            {
                auto bytes = s.gpu->readBuffer(mesh->vertexBuffer(), 0, rest.size() * 4);
                REQUIRE(bytes.has_value());
                std::vector<float> got(rest.size());
                std::memcpy(got.data(), bytes->data(), bytes->size());
                CHECK(got[0] == first);
                CHECK(got.back() == rest.back());
            }
            CHECK(s.gpu->validationErrorCount() == 0);
        }
    }

    TEST_CASE("G1462 draws of the copies are merged: same picture to the byte, with and without a depth pre-pass")
    {
        FOR_EACH_BACKEND(backend)
        {
            tests::TempDir dir("model_copies");
            const fs::path path = writeArm(dir.path);
            Stage s(backend);
            auto loader = as::ModelLoader::create(*s.context);
            REQUIRE(loader.has_value());
            constexpr int kCount = 16;
            std::vector<std::unique_ptr<an::AnimatedModel>> arms;
            std::vector<as::RenderModel> still;
            as::Model rigid = makeArm();
            rigid.nodes[0].skin = -1;
            for (int i = 0; i < kCount; ++i)
            {
                auto arm = an::AnimatedModel::create(*s.context, *loader, path);
                REQUIRE(arm.has_value());
                REQUIRE((*arm)->play("bend").has_value());
                REQUIRE((*arm)->update(0.06f * static_cast<float>(i)).has_value());
                (*arm)->setTransform(placed(i, kCount));
                arms.push_back(std::move(*arm));
                auto model = loader->createRenderModel(rigid);
                REQUIRE(model.has_value());
                model->setRootTransform(glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -1.6f, -0.5f)) * placed(i, kCount));
                still.push_back(std::move(*model));
            }
            // Une copie à la couleur changée au milieu : son groupe la sort du regroupement, pas de l'image.
            as::MaterialData red = arms[5]->model().materials[0];
            red.baseColorFactor = {1.0f, 0.1f, 0.1f, 1.0f};
            REQUIRE(arms[5]->setMaterial(0, red).has_value());
            const auto picture = [&](bool merged)
            {
                s.renderer->setDrawMerging(merged);
                return s.frame(
                    [&](CommandEncoder &e)
                    {
                        for (const auto &arm : arms)
                        {
                            REQUIRE(arm->dispatch(e).has_value());
                        }
                    },
                    [&]
                    {
                        for (int i = 0; i < kCount; ++i)
                        {
                            REQUIRE(arms[static_cast<std::size_t>(i)]->draw(*s.renderer, s.camera).has_value());
                            REQUIRE(still[static_cast<std::size_t>(i)].draw(*s.renderer, s.camera).has_value());
                        }
                    });
            };
            for (const bool prepass : {false, true})
            {
                CAPTURE(prepass);
                s.renderer->setDepthPrepass(prepass);
                const auto one = picture(false);
                CHECK(s.renderer->mergedDrawCount() == 0);
                const auto merged = picture(true);
                if (s.renderer->drawMerging())
                {
                    // Les 16 immobiles, et le dernier bloc des personnages (8 places ; les blocs de 1, 1, 2 et 4 restent un par un).
                    CHECK(s.renderer->mergedDrawCount() >= 16);
                }
                CHECK(litPixels(one) > 0);
                CHECK(one == merged);
            }
            CHECK(s.gpu->validationErrorCount() == 0);
        }
    }

    TEST_CASE("G1461 model(): a reference taken before a copy changes its data stays valid")
    {
        const std::vector<Backend> backends = tests::backendsToRun();
        if (backends.empty())
        {
            MESSAGE("no GPU device: skipped");
            return;
        }
        tests::TempDir dir("model_copies");
        const fs::path path = writeArm(dir.path);
        Gpu gpu(backends.front());
        REQUIRE(gpu.device);
        auto context = rd::RenderContext::create(*gpu.device, shaderDir());
        auto loader = as::ModelLoader::create(*context);
        REQUIRE(loader.has_value());
        std::weak_ptr<const as::Model> data;
        {
            auto shared = loader->loadShared(path);
            REQUIRE(shared.has_value());
            data = *shared;
        }
        CHECK(data.expired()); // le chargeur ne garde rien vivant
        auto arm = an::AnimatedModel::create(*context, *loader, path);
        REQUIRE(arm.has_value());
        {
            auto shared = loader->loadShared(path);
            REQUIRE(shared.has_value());
            data = *shared;
        }
        REQUIRE_FALSE(data.expired()); // tenues par le personnage seul
        const as::Model &before = (*arm)->model();
        as::MaterialData green = before.materials[0];
        green.baseColorFactor = {0.0f, 1.0f, 0.0f, 1.0f};
        REQUIRE((*arm)->setMaterial(0, green).has_value());
        REQUIRE_FALSE(data.expired());
        CHECK(before.nodes.size() == 3);
        CHECK(before.materials[0].baseColorFactor.x == doctest::Approx(1.0f));
        CHECK((*arm)->model().materials[0].baseColorFactor.x == doctest::Approx(0.0f));
        arm->reset();
        CHECK(data.expired());
    }

    TEST_CASE("G1461 loadGltf names each file before it reads it: a buffer replaced after its date was taken is the one read")
    {
        tests::TempDir dir("model_copies");
        const fs::path path = writeArm(dir.path);
        const fs::path buffer = dir.path / "arm.bin";
        REQUIRE(fs::exists(buffer));
        as::Model moved = makeArm();
        for (Vec3 &position : moved.meshes[0].primitives[0].positions)
        {
            position.x += 10.0f;
        }
        REQUIRE(as::saveGltf(moved, dir.path / "moved.gltf").has_value());
        std::vector<fs::path> files;
        auto model = as::loadGltf(path,
                                  [&](const fs::path &file)
                                  {
                                      files.push_back(file.filename());
                                      if (file.filename() == "arm.bin") // un éditeur l'enregistre juste après qu'il a été daté
                                      {
                                          fs::copy_file(dir.path / "moved.bin", buffer, fs::copy_options::overwrite_existing);
                                      }
                                  });
        REQUIRE(model.has_value());
        CHECK(files == std::vector<fs::path>{"arm.gltf", "arm.bin"});
        CHECK(model->meshes[0].primitives[0].positions[0].x == doctest::Approx(9.75f));
    }

    TEST_CASE("G1461 a skinned model that shares nothing (shareVertices off) is deformed on the GPU too")
    {
        FOR_EACH_BACKEND(backend)
        {
            Stage s(backend);
            if (!an::SkinnedModel::supportedBy(s.gpu->capabilities()))
            {
                MESSAGE("no compute skinning on this device: skipped");
                continue;
            }
            auto loader = as::ModelLoader::create(*s.context);
            REQUIRE(loader.has_value());
            const as::Model data = makeArm();
            as::RenderModelOptions options;
            options.skinnable = true;
            options.shareVertices = false;
            auto render = loader->createRenderModel(data, options);
            INFO((render ? std::string() : render.error().message));
            REQUIRE(render.has_value());
            auto skinned = an::SkinnedModel::create(*s.context, data, *render);
            REQUIRE(skinned.has_value());
            an::Pose pose = an::restPose(data);
            pose.nodes[2].rotation = glm::angleAxis(1.0f, Vec3(0, 0, 1));
            REQUIRE(skinned->setPose(pose).has_value());
            s.gpu.run([&](CommandEncoder &e) { REQUIRE(skinned->dispatch(e).has_value()); });
            checkSkinned(*s.gpu.device, data, render->mesh(0), pose);
            CHECK(s.gpu->validationErrorCount() == 0);
        }
    }

    TEST_CASE("G1461 the second UVs of a character are read at its own vertices, wherever its place is")
    {
        FOR_EACH_BACKEND(backend)
        {
            Stage s(backend);
            auto loader = as::ModelLoader::create(*s.context);
            REQUIRE(loader.has_value());
            as::Model data = makeArm();
            for (const auto &uv : data.meshes[0].primitives[0].uv0)
            {
                data.meshes[0].primitives[0].uv1.emplace_back(0.25f + 0.5f * uv.x, 0.9f - 0.6f * uv.y);
            }
            std::vector<std::unique_ptr<an::AnimatedModel>> arms;
            for (int i = 0; i < 4; ++i) // blocs de 1, 1 et 2 places : la dernière commence à son neuvième sommet
            {
                auto arm = an::AnimatedModel::create(*s.context, *loader, data);
                REQUIRE(arm.has_value());
                arms.push_back(std::move(*arm));
            }
            if (an::SkinnedModel::supportedBy(s.gpu->capabilities()))
            {
                CHECK(arms.back()->renderModel().mesh(0).vertexOffset() == 8);
            }
            REQUIRE(s.renderer->setDebugView(rd::DebugView::kLightmapUv).has_value());
            const auto alone = [&](std::size_t i)
            {
                return s.frame([&](CommandEncoder &e) { REQUIRE(arms[i]->dispatch(e).has_value()); },
                               [&] { REQUIRE(arms[i]->draw(*s.renderer, s.camera).has_value()); });
            };
            const auto first = alone(0);
            CHECK(litPixels(first) > 0);
            // La vue ne lit ni la tangente ni la couleur d'un sommet PBR : le pipeline du premier dessin en est averti, pas les suivants.
            const std::uint64_t warned = s.gpu->validationErrorCount();
            for (std::size_t i = 1; i < arms.size(); ++i)
            {
                CAPTURE(i);
                CHECK(alone(i) == first);
            }
            CHECK(s.gpu->validationErrorCount() == warned);
        }
    }

    TEST_CASE("G1461 a dispatch deforms the characters it is given, not one between them whose next pose is ready")
    {
        FOR_EACH_BACKEND(backend)
        {
            tests::TempDir dir("model_copies");
            const fs::path path = writeArm(dir.path);
            Stage s(backend);
            if (!an::SkinnedModel::supportedBy(s.gpu->capabilities()))
            {
                MESSAGE("no compute skinning on this device: skipped");
                continue;
            }
            auto loader = as::ModelLoader::create(*s.context);
            REQUIRE(loader.has_value());
            std::vector<std::unique_ptr<an::AnimatedModel>> arms;
            std::vector<const an::AnimatedModel *> all;
            for (int i = 0; i < 7; ++i) // 4, 5 et 6 : trois places de suite du bloc de quatre
            {
                auto arm = an::AnimatedModel::create(*s.context, *loader, path);
                REQUIRE(arm.has_value());
                REQUIRE((*arm)->play("bend").has_value());
                REQUIRE((*arm)->update(0.1f).has_value());
                all.push_back(arm->get());
                arms.push_back(std::move(*arm));
            }
            s.gpu.run([&](CommandEncoder &e) { REQUIRE(an::AnimatedModel::dispatchAll(e, all).has_value()); });
            const an::Pose drawn = arms[5]->pose();
            for (std::size_t i = 4; i < 7; ++i)
            {
                REQUIRE(arms[i]->update(0.5f).has_value());
            }
            all = {arms[4].get(), arms[6].get()};
            s.gpu.run([&](CommandEncoder &e) { REQUIRE(an::AnimatedModel::dispatchAll(e, all).has_value()); });
            checkSkinned(*s.gpu.device, *arms[4]);
            checkSkinned(*s.gpu.device, arms[5]->model(), arms[5]->renderModel().mesh(0), drawn); // sa pose d'avant
            checkSkinned(*s.gpu.device, *arms[6]);
            CHECK(s.gpu->validationErrorCount() == 0);
        }
    }

    TEST_CASE("G1461 GeometryCache: two devices never share a geometry")
    {
        if (std::ranges::count(tests::backendsToRun(), Backend::kVulkan) == 0)
        {
            MESSAGE("needs two Vulkan devices: skipped");
            return;
        }
        Gpu a(Backend::kVulkan);
        Gpu b(Backend::kVulkan);
        REQUIRE(a.device);
        REQUIRE(b.device);
        const as::MeshPrimitive prim = makeArm().meshes[0].primitives[0];
        as::GeometryCache cache;
        const auto first = cache.primitive(*a.device, prim, false, "arm");
        const auto other = cache.primitive(*b.device, prim, false, "arm");
        REQUIRE(first.has_value());
        REQUIRE(other.has_value());
        CHECK(*first != *other);
        CHECK(cache.primitiveCount() == 2);
        CHECK(*cache.primitive(*a.device, prim, false, "arm") == *first); // toujours partagée sur le sien
    }

    TEST_CASE("G1480 Mesh::vertexBounds follows the skinned vertices the draw reads: rest, posed, dispatched, neighbour and CPU path")
    {
        FOR_EACH_BACKEND(backend)
        {
            tests::TempDir dir("model_copies");
            const fs::path path = writeArm(dir.path);
            Stage s(backend);
            auto loader = as::ModelLoader::create(*s.context);
            REQUIRE(loader.has_value());
            for (const bool cpu : {false, true})
            {
                CAPTURE(cpu);
                std::vector<std::unique_ptr<an::AnimatedModel>> arms;
                for (int i = 0; i < 16; ++i)
                {
                    auto arm = an::AnimatedModel::create(*s.context, *loader, path, {.forceCpuSkinning = cpu});
                    REQUIRE(arm.has_value());
                    REQUIRE((*arm)->play(i % 2 == 0 ? "bend" : "twist").has_value());
                    arms.push_back(std::move(*arm));
                }
                // Tous les sommets lus sur le GPU sont dans la boîte ; `slack` : agrandissement permis de leur propre boîte.
                const auto check = [&](std::size_t i, float slack)
                {
                    CAPTURE(i);
                    const rd::Mesh &mesh = arms[i]->renderModel().mesh(0);
                    CHECK_FALSE(mesh.staticVertices());
                    const rd::Aabb box = mesh.vertexBounds();
                    REQUIRE(box.valid());
                    const std::size_t floats = 8 * rd::kPbrVertexFloats;
                    auto bytes = s.gpu->readBuffer(mesh.vertexBuffer(),
                                                   static_cast<std::uint64_t>(mesh.vertexOffset()) * rd::kPbrVertexFloats * 4, floats * 4);
                    REQUIRE(bytes.has_value());
                    std::vector<float> got(floats);
                    std::memcpy(got.data(), bytes->data(), bytes->size());
                    rd::Aabb real = rd::Aabb::empty();
                    for (std::size_t v = 0; v < floats; v += rd::kPbrVertexFloats)
                    {
                        real.merge({{got[v], got[v + 1], got[v + 2]}, {got[v], got[v + 1], got[v + 2]}});
                    }
                    CHECK(glm::all(glm::lessThanEqual(box.min, real.min + 1e-4f)));
                    CHECK(glm::all(glm::greaterThanEqual(box.max, real.max - 1e-4f)));
                    CHECK(glm::all(glm::greaterThanEqual(box.min, real.min - slack)));
                    CHECK(glm::all(glm::lessThanEqual(box.max, real.max + slack)));
                };
                const auto poseAll = [&](float step)
                {
                    for (const auto &arm : arms)
                    {
                        REQUIRE(arm->update(step).has_value());
                    }
                };
                poseAll(0.6f);
                if (!cpu)
                {
                    check(3, 4.0f); // posé, pas encore déformé : les sommets au repos sont lus
                }
                s.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        for (const auto &arm : arms)
                        {
                            REQUIRE(arm->dispatch(e).has_value());
                        }
                    });
                for (std::size_t i = 0; i < arms.size(); ++i)
                {
                    check(i, 0.8f);
                }
                poseAll(0.35f); // sommets d'avant sur le GPU, nouvelle palette sur le processeur
                check(5, 4.0f);
                // Deux copies du même bloc envoyées ensemble : celle qui est entre elles garde ses sommets d'avant.
                if (!cpu)
                {
                    const std::array<const an::AnimatedModel *, 2> pair{arms[9].get(), arms[11].get()};
                    s.gpu.run([&](CommandEncoder &e) { REQUIRE(an::AnimatedModel::dispatchAll(e, pair).has_value()); });
                    check(9, 0.8f);
                    check(10, 4.0f);
                    check(11, 0.8f);
                    // Des sommets écrits par l'application : boîte inconnue.
                    rd::Mesh &mesh = arms[0]->renderModel().mesh(0);
                    const std::vector<float> moved(3, 9.0f);
                    REQUIRE(mesh.updateVertices(moved).has_value());
                    CHECK_FALSE(mesh.vertexBounds().valid());
                    // Une nouvelle pose ne la rend pas connue : le dessin lit encore ces sommets. Le calcul suivant, si.
                    REQUIRE(arms[0]->update(0.1f).has_value());
                    CHECK_FALSE(mesh.vertexBounds().valid());
                    s.gpu.run([&](CommandEncoder &e) { REQUIRE(arms[0]->dispatch(e).has_value()); });
                    CHECK(mesh.vertexBounds().valid());
                    // Une copie faite par l'application ne suit pas les poses ; l'original détaché de sa place non plus.
                    auto copy = mesh.share("copy");
                    REQUIRE(copy.has_value());
                    CHECK_FALSE(copy->vertexBounds().valid());
                    REQUIRE(mesh.updateVertices(moved).has_value());
                    REQUIRE(arms[0]->update(0.1f).has_value());
                    s.gpu.run([&](CommandEncoder &e) { REQUIRE(arms[0]->dispatch(e).has_value()); });
                    CHECK_FALSE(mesh.vertexBounds().valid());
                }
            }
            CHECK(s.gpu->validationErrorCount() == 0);
        }
    }
}
