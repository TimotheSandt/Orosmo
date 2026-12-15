// REN-40 (M10 bis L5) : OIT pondéré (weighted blended order-independent transparency, McGuire et Bavoil 2013) dans
// `TransparentFeature`. Références CPU (`oitWeight`, `oitComposite`, `oitPassesFor`), puis sur le GPU, sur chaque backend
// (FOR_EACH_BACKEND), couches de validation à 0 :
//   - sans activation, mêmes passes et mêmes octets qu'avant (règle 2) ;
//   - plans qui se croisent : le tri laisse un artefact qui dépend de l'ordre de dépôt, l'OIT donne la même image dans les deux
//     ordres (tolérance : 1 sur 255, arrondi des demi-flottants) ;
//   - composition : une couche à alpha 1 rend la couleur opaque ; deux couches parallèles suivent la référence CPU (poids GLSL =
//     poids CPU) ;
//   - repli en deux passes (sans independentBlend) : même image ;
//   - ordre des passes avec objets qui écrivent la profondeur et additifs ;
//   - coût GPU indicatif (minuteries), rapporté sans seuil ; images du journal avec OROSMO_TEST_DUMP=<dossier>.
// Caméra orthographique (une unité = un pixel), éclairage ambiant 1 : couleur affichée = couleur du sommet.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/oit.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/transparent_feature.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

using Color = std::array<float, 3>;

struct OitScene
{
    Gpu gpu;
    Extent2D size;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    rd::TransparentFeature *feature = nullptr;
    rd::LightManager lights;
    rd::Camera camera;
    std::shared_ptr<rd::ShaderProgram> meshProgram;
    TextureHandle output;

    OitScene(Backend backend, Extent2D extent) : gpu(backend, extent), size(extent)
    {
        if (!gpu.device)
        {
            return;
        }
        library = std::make_unique<rd::ShaderLibrary>(*gpu.device);
        pipelines = std::make_unique<rd::PipelineCache>(*gpu.device);
        auto created = rd::SceneRenderer::create(*gpu.device, *library, *pipelines, {.shaderDirectory = shaderDir()});
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        renderer = std::move(*created);
        auto f = rd::TransparentFeature::create(*gpu.device, *library, *pipelines, shaderDir());
        INFO((f ? std::string() : f.error().message));
        REQUIRE(f.has_value());
        auto added = renderer->addFeature(std::move(*f));
        REQUIRE(added.has_value());
        feature = static_cast<rd::TransparentFeature *>(*added);
        auto l = rd::LightManager::create(*gpu.device);
        REQUIRE(l.has_value());
        lights = std::move(*l);
        lights.setAmbientLight({1, 1, 1}, 1.0f);
        REQUIRE(lights.upload().has_value());
        renderer->setLights(&lights);
        renderer->setOutputResolution(static_cast<int>(size.width), static_cast<int>(size.height));
        camera.setAspect(static_cast<int>(size.width), static_cast<int>(size.height));
        camera.setNearPlane(0.1f);
        camera.setFarPlane(200.0f);
        camera.setOrthographic(static_cast<float>(size.width));
        auto program = library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag");
        REQUIRE(program.has_value());
        meshProgram = *program;
        output = gpu.target(Format::kRGBA8Unorm, size, "output");
    }
    ~OitScene() { renderer.reset(); }
    OitScene(const OitScene &) = delete;
    OitScene &operator=(const OitScene &) = delete;

    // Carré de côté `side` (plan z = 0, normale +Z), couleur des sommets donnée ; placé en `position`.
    rd::Mesh quad(float side, const Color &c, const glm::vec3 &position, const char *name)
    {
        const float h = side * 0.5f;
        rd::MeshData d;
        d.vertices = {-h, -h, 0, 0, 0, 1, c[0], c[1], c[2], //
                      h,  -h, 0, 0, 0, 1, c[0], c[1], c[2], //
                      h,  h,  0, 0, 0, 1, c[0], c[1], c[2], //
                      -h, h,  0, 0, 0, 1, c[0], c[1], c[2]};
        d.indices = {0, 1, 2, 0, 2, 3};
        d.attributeSizes = {3, 3, 3};
        d.name = name;
        auto mesh = rd::Mesh::create(*gpu.device, d);
        REQUIRE(mesh.has_value());
        mesh->setProgram(meshProgram);
        mesh->setPosition(position);
        return std::move(*mesh);
    }

    struct Item
    {
        rd::Mesh *mesh;
        rd::TransparentMaterial material;
    };
    // Une image : `opaque` par drawMesh (passe « scene »), `items` déposés dans le plugin dans cet ordre ; rendue lue entière.
    rd::Image render(const Color &clear, const std::vector<Item> &items, const std::vector<rd::Mesh *> &opaque = {},
                     rd::GpuTimer *timer = nullptr)
    {
        gpu.run(
            [&](CommandEncoder &e)
            {
                if (timer != nullptr)
                {
                    timer->reset();
                    timer->begin(e);
                }
                REQUIRE(renderer->beginFrame(e, {.clearColor = {clear[0], clear[1], clear[2], 1.0f}}).has_value());
                REQUIRE(renderer->setCamera(camera).has_value());
                for (rd::Mesh *mesh : opaque)
                {
                    REQUIRE(renderer->drawMesh(*mesh, camera).has_value());
                }
                for (const Item &item : items)
                {
                    auto submitted = feature->submit(*renderer, *item.mesh, item.material);
                    INFO((submitted ? std::string() : submitted.error().message));
                    REQUIRE(submitted.has_value());
                }
                const auto ended = renderer->endFrame({output, Format::kRGBA8Unorm, size});
                INFO((ended ? std::string() : ended.error().message));
                REQUIRE(ended.has_value());
                if (timer != nullptr)
                {
                    timer->end(e);
                }
            });
        auto image = rd::readImage(*gpu.device, output);
        REQUIRE(image.has_value());
        return *image;
    }

    std::vector<std::string> order() const { return renderer->renderGraph().executionOrder(); }
};

using Rgb = std::array<int, 3>;
Rgb at(const rd::Image &image, std::uint32_t x, std::uint32_t y)
{
    const std::size_t i = (static_cast<std::size_t>(y) * image.width + x) * 4;
    return {image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]};
}
Rgb byte(const glm::vec3 &c)
{
    return {static_cast<int>(c.r * 255.0f + 0.5f), static_cast<int>(c.g * 255.0f + 0.5f), static_cast<int>(c.b * 255.0f + 0.5f)};
}
bool close(const Rgb &a, const Rgb &b, int tolerance)
{
    return std::abs(a[0] - b[0]) <= tolerance && std::abs(a[1] - b[1]) <= tolerance && std::abs(a[2] - b[2]) <= tolerance;
}
int largestDifference(const rd::Image &a, const rd::Image &b)
{
    REQUIRE(a.rgba.size() == b.rgba.size());
    int largest = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
    {
        largest = std::max(largest, std::abs(static_cast<int>(a.rgba[i]) - static_cast<int>(b.rgba[i])));
    }
    return largest;
}

// Journal : OROSMO_TEST_DUMP=<dossier> écrit les images comparées.
void dump(const rd::Image &image, const std::string &name)
{
    if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
    {
        (void)rd::savePng(image, fs::path(folder) / (name + ".png"));
    }
}

bool contains(const std::vector<std::string> &names, const char *name) { return std::ranges::find(names, name) != names.end(); }

std::ptrdiff_t indexOf(const std::vector<std::string> &names, const char *name) { return std::ranges::find(names, name) - names.begin(); }

} // namespace

TEST_SUITE("renderer/oit")
{
    TEST_CASE("REN-40 oitWeight follows equation (7) of McGuire and Bavoil; oitComposite is the weighted mean, one layer = blend")
    {
        // α · clamp(10 / (1e-5 + (z/5)² + (z/200)⁶), 1e-2, 3e3)
        const auto reference = [](double z, double a)
        { return a * std::clamp(10.0 / (1e-5 + std::pow(z / 5.0, 2.0) + std::pow(z / 200.0, 6.0)), 1e-2, 3e3); };
        for (const float z : {0.05f, 0.5f, 1.0f, 3.0f, 8.0f, 25.0f, 100.0f, 400.0f, 2000.0f})
        {
            for (const float a : {0.1f, 0.5f, 1.0f})
            {
                INFO("z = ", z, ", alpha = ", a);
                CHECK(rd::oitWeight(z, a) == doctest::Approx(reference(z, a)).epsilon(1e-5));
            }
        }
        CHECK(rd::oitWeight(0.01f, 1.0f) == doctest::Approx(3e3f));     // plafond
        CHECK(rd::oitWeight(5000.0f, 1.0f) == doctest::Approx(1e-2f));  // plancher
        CHECK(rd::oitWeight(-8.0f, 0.5f) == rd::oitWeight(8.0f, 0.5f)); // |z|
        CHECK(rd::oitWeight(3.0f, 1.0f) > rd::oitWeight(8.0f, 1.0f));   // le plus proche compte davantage

        // Une couche : exactement src × a + dst × (1 − a), quelle que soit la profondeur.
        const glm::vec3 background(0.0f, 0.0f, 1.0f);
        const std::array<rd::OitLayer, 1> one{{{{1.0f, 0.0f, 0.0f}, 0.4f, 12.0f}}};
        const glm::vec3 single = rd::oitComposite(one, background);
        CHECK(single.r == doctest::Approx(0.4f));
        CHECK(single.b == doctest::Approx(0.6f));
        // Aucune couche, ou des couches transparentes : le fond.
        CHECK(rd::oitComposite({}, background) == background);
        // Deux couches : même résultat dans les deux ordres ; moyenne pondérée × couverture 1 − (1 − a1)(1 − a2).
        const std::array<rd::OitLayer, 2> ab{{{{1, 0, 0}, 0.5f, 3.0f}, {{0, 1, 0}, 0.7f, 8.0f}}};
        const std::array<rd::OitLayer, 2> ba{{ab[1], ab[0]}};
        const glm::vec3 x = rd::oitComposite(ab, background);
        const glm::vec3 y = rd::oitComposite(ba, background);
        CHECK(x.r == doctest::Approx(y.r));
        CHECK(x.g == doctest::Approx(y.g));
        const float w0 = rd::oitWeight(3.0f, 0.5f);
        const float w1 = rd::oitWeight(8.0f, 0.7f);
        const float coverage = 1.0f - 0.5f * 0.3f;
        CHECK(x.r == doctest::Approx(0.5f * w0 / (0.5f * w0 + 0.7f * w1) * coverage));
        CHECK(x.g == doctest::Approx(0.7f * w1 / (0.5f * w0 + 0.7f * w1) * coverage));
        CHECK(x.b == doctest::Approx(1.0f - coverage));
    }

    TEST_CASE("REN-40 oitPassesFor: one pass with independentBlend, two without (fallback), kTwoPasses forced; names")
    {
        orosmo::rhi::Capabilities caps;
        caps.independentBlend = true;
        CHECK((rd::oitPassesFor(caps, rd::OitPasses::kAuto) == rd::OitPasses::kSinglePass));
        CHECK((rd::oitPassesFor(caps, rd::OitPasses::kSinglePass) == rd::OitPasses::kSinglePass));
        CHECK((rd::oitPassesFor(caps, rd::OitPasses::kTwoPasses) == rd::OitPasses::kTwoPasses));
        caps.independentBlend = false; // simulé : le pipeline à deux mélanges serait refusé
        CHECK((rd::oitPassesFor(caps, rd::OitPasses::kAuto) == rd::OitPasses::kTwoPasses));
        CHECK((rd::oitPassesFor(caps, rd::OitPasses::kSinglePass) == rd::OitPasses::kTwoPasses));
        CHECK((rd::transparencyModeName(rd::TransparencyMode::kSorted) == "sorted"));
        CHECK((rd::transparencyModeName(rd::TransparencyMode::kWeightedBlended) == "weighted_blended"));
        CHECK((rd::transparencyModeFromName("weighted_blended").value() == rd::TransparencyMode::kWeightedBlended));
        CHECK((rd::transparencyModeFromName("sorted").value() == rd::TransparencyMode::kSorted));
        CHECK_FALSE(rd::transparencyModeFromName("moments").has_value());
    }

    TEST_CASE("REN-40 not enabled: the default is kSorted, same passes and the same bytes; back to kSorted, the same bytes again")
    {
        FOR_EACH_BACKEND(backend)
        {
            INFO("backend ", std::string(tests::backendName(backend)));
            constexpr Extent2D kSize{32, 32};
            const rd::TransparentMaterial half{.mode = rd::BlendMode::kBlend, .alpha = 0.5f};
            const rd::TransparentMaterial glow{.mode = rd::BlendMode::kAdditive, .alpha = 0.5f};
            rd::Image reference;
            {
                OitScene plain(backend, kSize);
                REQUIRE(plain.gpu.device);
                auto far = plain.quad(32.0f, {1, 0, 0}, {0, 0, -6}, "far");
                auto near = plain.quad(16.0f, {0, 1, 0}, {4, 0, -3}, "near");
                auto add = plain.quad(8.0f, {0, 0, 1}, {-6, 0, -4}, "glow");
                reference = plain.render({0.1f, 0.1f, 0.1f}, {{&near, half}, {&far, half}, {&add, glow}});
                plain.gpu.expectNoValidationErrors();
            }
            OitScene s(backend, kSize);
            REQUIRE(s.gpu.device);
            CHECK((s.renderer->transparencyMode() == rd::TransparencyMode::kSorted));
            CHECK((s.feature->oitPasses() == rd::OitPasses::kAuto));
            auto far = s.quad(32.0f, {1, 0, 0}, {0, 0, -6}, "far");
            auto near = s.quad(16.0f, {0, 1, 0}, {4, 0, -3}, "near");
            auto add = s.quad(8.0f, {0, 0, 1}, {-6, 0, -4}, "glow");
            const std::vector<OitScene::Item> items{{&near, half}, {&far, half}, {&add, glow}};
            const rd::Image sorted = s.render({0.1f, 0.1f, 0.1f}, items);
            CHECK(sorted.rgba == reference.rgba);
            // Passes d'avant REN-40 : une seule passe de transparents, aucune passe d'OIT.
            const auto order = s.order();
            CHECK(contains(order, rd::TransparentFeature::kPassName));
            CHECK_FALSE(contains(order, rd::TransparentFeature::kOitAccumulatePass));
            CHECK_FALSE(contains(order, rd::TransparentFeature::kOitResolvePass));
            CHECK_FALSE(contains(order, rd::TransparentFeature::kAdditivePass));
            CHECK(s.feature->stats().weightedBlended == 0);
            CHECK((s.feature->stats().oitPasses == rd::OitPasses::kAuto));
            // Activé : l'image change (les deux plans mélangés se moyennent) ; désactivé de nouveau : mêmes octets.
            s.renderer->setTransparencyMode(rd::TransparencyMode::kWeightedBlended);
            const rd::Image weighted = s.render({0.1f, 0.1f, 0.1f}, items);
            CHECK(weighted.rgba != reference.rgba);
            CHECK(s.feature->stats().weightedBlended == 2);
            s.renderer->setTransparencyMode(rd::TransparencyMode::kSorted);
            const rd::Image again = s.render({0.1f, 0.1f, 0.1f}, items);
            CHECK(again.rgba == reference.rgba);
            CHECK_FALSE(contains(s.order(), rd::TransparentFeature::kOitAccumulatePass));
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-40 crossing planes: sorting shows an order artefact, weighted blended gives the same picture in both orders")
    {
        FOR_EACH_BACKEND(backend)
        {
            INFO("backend ", std::string(tests::backendName(backend)));
            constexpr Extent2D kSize{128, 128};
            OitScene s(backend, kSize);
            REQUIRE(s.gpu.device);
            const float side = static_cast<float>(kSize.width);
            // Trois plans de même centre : un de face, deux tournés de ±40° autour de Y (élargis pour couvrir la largeur). Le
            // tri par centre ne peut pas les départager : l'ordre de dépôt décide, chaque moitié de l'image a un plan dessiné
            // dans le mauvais ordre.
            auto facing = s.quad(side * 0.75f, {1.0f, 0.15f, 0.1f}, {0, 0, -80}, "facing");
            auto left = s.quad(side, {0.1f, 0.9f, 0.2f}, {0, 0, -80}, "left");
            left.setScale({1.3f, 0.75f, 1.0f});
            left.setRotation({0.0f, 40.0f, 0.0f});
            auto right = s.quad(side, {0.15f, 0.3f, 1.0f}, {0, 0, -80}, "right");
            right.setScale({1.3f, 0.5f, 1.0f});
            right.setRotation({0.0f, -40.0f, 0.0f});
            const rd::TransparentMaterial glass{.mode = rd::BlendMode::kBlend, .alpha = 0.5f};
            const Color background{0.08f, 0.08f, 0.1f};
            const std::vector<OitScene::Item> forward{{&facing, glass}, {&left, glass}, {&right, glass}};
            const std::vector<OitScene::Item> backward{{&right, glass}, {&left, glass}, {&facing, glass}};

            const rd::Image sortedForward = s.render(background, forward);
            const rd::Image sortedBackward = s.render(background, backward);
            const int sortedGap = largestDifference(sortedForward, sortedBackward);
            MESSAGE(std::string(tests::backendName(backend)), " sorted: largest difference between the two orders = ", sortedGap, " / 255");
            CHECK(sortedGap > 20); // artefact de tri : l'image dépend de l'ordre de dépôt

            s.renderer->setTransparencyMode(rd::TransparencyMode::kWeightedBlended);
            const rd::Image oitForward = s.render(background, forward);
            const auto order = s.order();
            CHECK(contains(order, rd::TransparentFeature::kOitAccumulatePass));
            CHECK(contains(order, rd::TransparentFeature::kOitResolvePass));
            CHECK(s.feature->stats().weightedBlended == 3);
            const rd::Image oitBackward = s.render(background, backward);
            const int oitGap = largestDifference(oitForward, oitBackward);
            MESSAGE(std::string(tests::backendName(backend)), " weighted blended: largest difference between the two orders = ", oitGap,
                    " / 255");
            CHECK(oitGap <= 1); // indépendant de l'ordre, à l'arrondi des demi-flottants près
            CHECK(largestDifference(oitForward, sortedForward) > 0);
            if (backend == Backend::kVulkan)
            {
                dump(sortedForward, "l5bis-oit-1-sorted-order-a");
                dump(sortedBackward, "l5bis-oit-2-sorted-order-b");
                dump(oitForward, "l5bis-oit-3-weighted-order-a");
                dump(oitBackward, "l5bis-oit-4-weighted-order-b");
            }
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-40 composition: one layer at alpha 1 gives the opaque colour; two layers follow the CPU reference (GLSL = CPU weight)")
    {
        FOR_EACH_BACKEND(backend)
        {
            INFO("backend ", std::string(tests::backendName(backend)));
            constexpr Extent2D kSize{16, 16};
            OitScene s(backend, kSize);
            REQUIRE(s.gpu.device);
            const Color background{0.0f, 0.0f, 1.0f};
            auto plane = s.quad(16.0f, {0.8f, 0.4f, 0.2f}, {0, 0, -5}, "plane");
            const rd::Image opaque = s.render(background, {{&plane, {.mode = rd::BlendMode::kOpaque}}});
            s.renderer->setTransparencyMode(rd::TransparencyMode::kWeightedBlended);
            for (const rd::BlendMode mode : {rd::BlendMode::kBlend, rd::BlendMode::kPremultiplied, rd::BlendMode::kTransmission})
            {
                INFO("mode ", std::string(rd::blendModeName(mode)));
                const rd::Image full = s.render(background, {{&plane, {.mode = mode, .alpha = 1.0f}}});
                CHECK(s.feature->stats().weightedBlended == 1);
                CHECK(largestDifference(full, opaque) <= 1);
                // Une couche à 0,5 : exactement le mélange src × a + dst × (1 − a).
                const rd::Image half = s.render(background, {{&plane, {.mode = mode, .alpha = 0.5f}}});
                CHECK(close(at(half, 8, 8), byte({0.4f, 0.2f, 0.6f}), 1));
            }
            // Deux couches parallèles (profondeurs 3 et 8 en espace vue), opacités différentes : moyenne pondérée de la référence
            // CPU, dans les deux ordres de dépôt.
            auto near = s.quad(16.0f, {1, 0, 0}, {0, 0, -3}, "near");
            auto far = s.quad(16.0f, {0, 1, 0}, {0, 0, -8}, "far");
            const std::array<rd::OitLayer, 2> layers{{{{1, 0, 0}, 0.5f, 3.0f}, {{0, 1, 0}, 0.7f, 8.0f}}};
            const Rgb expected = byte(rd::oitComposite(layers, {background[0], background[1], background[2]}));
            for (const bool reversed : {false, true})
            {
                const rd::TransparentMaterial a{.mode = rd::BlendMode::kBlend, .alpha = 0.5f};
                const rd::TransparentMaterial b{.mode = rd::BlendMode::kBlend, .alpha = 0.7f};
                const rd::Image two =
                    reversed ? s.render(background, {{&far, b}, {&near, a}}) : s.render(background, {{&near, a}, {&far, b}});
                const Rgb got = at(two, 8, 8);
                INFO("reversed ", reversed, ": got ", got[0], " ", got[1], " ", got[2], ", expected ", expected[0], " ", expected[1], " ",
                     expected[2]);
                CHECK(close(got, expected, 2));
            }
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-40 overflow: thirty layers at alpha 1 close to the camera, the half-float sum overflows, no NaN nor black pixel")
    {
        FOR_EACH_BACKEND(backend)
        {
            INFO("backend ", std::string(tests::backendName(backend)));
            constexpr Extent2D kSize{16, 16};
            OitScene s(backend, kSize);
            REQUIRE(s.gpu.device);
            // À 0,2 m, le poids atteint son plafond (3e3) : 30 couches donnent a = 9e4 et r = 7,2e4, au-delà de 65504.
            auto plane = s.quad(16.0f, {0.8f, 0.4f, 0.2f}, {0, 0, -0.2f}, "close");
            CHECK(rd::oitWeight(0.2f, 1.0f) * 30.0f > 65504.0f);
            s.renderer->setTransparencyMode(rd::TransparencyMode::kWeightedBlended);
            const std::vector<OitScene::Item> items(30, {&plane, {.mode = rd::BlendMode::kBlend, .alpha = 1.0f}});
            const rd::Image image = s.render({0.0f, 0.0f, 1.0f}, items);
            const Rgb got = at(image, 8, 8);
            INFO("got ", got[0], " ", got[1], " ", got[2]);
            // Moyenne bornée (65504, 3,6e4, 1,8e4) / 65504 ≈ (1, 0,55, 0,27) : ni NaN (lu 0), ni noir, ni le fond bleu.
            CHECK(got[0] >= 200);
            CHECK(got[1] >= 80);
            CHECK(got[1] <= 180);
            CHECK(got[2] >= 30);
            CHECK(got[2] <= 110);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-40 fallback without independentBlend: two accumulation passes, the same picture, geometry drawn twice")
    {
        FOR_EACH_BACKEND(backend)
        {
            INFO("backend ", std::string(tests::backendName(backend)));
            constexpr Extent2D kSize{32, 32};
            OitScene s(backend, kSize);
            REQUIRE(s.gpu.device);
            s.renderer->setTransparencyMode(rd::TransparencyMode::kWeightedBlended);
            auto a = s.quad(32.0f, {1, 0, 0}, {0, 0, -4}, "a");
            auto b = s.quad(20.0f, {0, 1, 0}, {3, 0, -9}, "b");
            auto c = s.quad(12.0f, {0, 0, 1}, {-5, 0, -2}, "c");
            const std::vector<OitScene::Item> items{{&a, {.alpha = 0.4f}}, {&b, {.alpha = 0.6f}}, {&c, {.alpha = 0.8f}}};
            const rd::Image single = s.render({0.2f, 0.2f, 0.2f}, items);
            const rd::OitPasses automatic = rd::oitPassesFor(s.gpu->capabilities(), rd::OitPasses::kAuto);
            CHECK((s.feature->stats().oitPasses == automatic));
            CHECK((contains(s.order(), rd::TransparentFeature::kOitRevealagePass) == (automatic == rd::OitPasses::kTwoPasses)));
            MESSAGE(std::string(tests::backendName(backend)), ": independentBlend = ", s.gpu->capabilities().independentBlend);

            s.feature->setOitPasses(rd::OitPasses::kTwoPasses); // ce que donne kAuto sans independentBlend
            const rd::Image two = s.render({0.2f, 0.2f, 0.2f}, items);
            CHECK((s.feature->stats().oitPasses == rd::OitPasses::kTwoPasses));
            CHECK(s.feature->stats().drawCalls == 6);
            const auto order = s.order();
            REQUIRE(contains(order, rd::TransparentFeature::kOitRevealagePass));
            CHECK(indexOf(order, rd::TransparentFeature::kOitAccumulatePass) < indexOf(order, rd::TransparentFeature::kOitRevealagePass));
            CHECK(indexOf(order, rd::TransparentFeature::kOitRevealagePass) < indexOf(order, rd::TransparentFeature::kOitResolvePass));
            CHECK(largestDifference(single, two) == 0);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-40 with depth writers and additives: depth writers first and hiding, accumulation, composition, additives last")
    {
        FOR_EACH_BACKEND(backend)
        {
            INFO("backend ", std::string(tests::backendName(backend)));
            constexpr Extent2D kSize{8, 8};
            OitScene s(backend, kSize);
            REQUIRE(s.gpu.device);
            s.renderer->setTransparencyMode(rd::TransparencyMode::kWeightedBlended);
            auto wall = s.quad(4.0f, {0, 1, 0}, {-2, 0, -4}, "wall"); // colonnes 0 à 3, écrit la profondeur
            wall.setScale({1.0f, 2.0f, 1.0f});
            auto glass = s.quad(8.0f, {1, 0, 0}, {0, 0, -6}, "glass"); // derrière le mur
            auto glow = s.quad(8.0f, {0, 0, 1}, {0, 0, -8}, "glow");   // additif, le plus loin, ajouté après la composition
            const rd::Image image = s.render({0, 0, 0}, {{&glow, {.mode = rd::BlendMode::kAdditive, .alpha = 0.5f}},
                                                         {&glass, {.mode = rd::BlendMode::kBlend, .alpha = 0.5f}},
                                                         {&wall, {.mode = rd::BlendMode::kOpaque}}});
            const auto order = s.order();
            const auto scene = indexOf(order, "scene");
            const auto depthWriters = indexOf(order, rd::TransparentFeature::kPassName);
            const auto accumulate = indexOf(order, rd::TransparentFeature::kOitAccumulatePass);
            const auto resolve = indexOf(order, rd::TransparentFeature::kOitResolvePass);
            const auto additive = indexOf(order, rd::TransparentFeature::kAdditivePass);
            REQUIRE(additive < static_cast<std::ptrdiff_t>(order.size()));
            CHECK(scene < depthWriters);
            CHECK(depthWriters < accumulate);
            CHECK(accumulate < resolve);
            CHECK(resolve < additive);
            CHECK(s.feature->stats().opaque == 1);
            CHECK(s.feature->stats().weightedBlended == 1);
            CHECK(s.feature->stats().additive == 1);
            CHECK(close(at(image, 1, 1), byte({0.0f, 1.0f, 0.0f}), 2)); // mur : verre et additif (derrière lui) cachés
            CHECK(close(at(image, 6, 1), byte({0.5f, 0.0f, 0.5f}), 2)); // verre sur le fond, puis additif
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-40 GPU cost (indicative, no threshold): sorted, weighted blended in one pass and in two passes")
    {
        FOR_EACH_BACKEND(backend)
        {
            INFO("backend ", std::string(tests::backendName(backend)));
            constexpr Extent2D kSize{640, 360};
            OitScene s(backend, kSize);
            REQUIRE(s.gpu.device);
            if (!s.gpu->capabilities().timestampQueries)
            {
                MESSAGE("no timestamp queries: cost not measured");
                continue;
            }
            // 16 plans plein écran les uns derrière les autres, alpha 0,3.
            std::vector<rd::Mesh> planes;
            planes.reserve(16);
            for (int i = 0; i < 16; ++i)
            {
                const float t = static_cast<float>(i) / 15.0f;
                planes.push_back(s.quad(640.0f, {t, 1.0f - t, 0.5f}, {0, 0, -3.0f - static_cast<float>(i)}, "layer"));
            }
            std::vector<OitScene::Item> items;
            for (rd::Mesh &plane : planes)
            {
                items.push_back({&plane, {.mode = rd::BlendMode::kBlend, .alpha = 0.3f}});
            }
            rd::GpuTimer timer(*s.gpu.device, "oit.frame");
            const auto measure = [&]() -> std::optional<double>
            {
                double best = 1e30;
                for (int i = 0; i < 4; ++i) // la première image compile les pipelines : on garde la plus courte
                {
                    (void)s.render({0, 0, 0}, items, {}, &timer);
                    s.gpu->waitIdle();
                    const auto elapsed = timer.elapsed();
                    if (!elapsed)
                    {
                        return std::nullopt;
                    }
                    best = std::min(best, std::chrono::duration<double, std::milli>(*elapsed).count());
                }
                return best;
            };
            const auto sorted = measure();
            s.renderer->setTransparencyMode(rd::TransparencyMode::kWeightedBlended);
            const auto single = measure();
            s.feature->setOitPasses(rd::OitPasses::kTwoPasses);
            const auto two = measure();
            if (sorted && single && two)
            {
                MESSAGE(std::string(tests::backendName(backend)), " (", s.gpu->capabilities().deviceName, "), 640x360, 16 layers: sorted ",
                        *sorted, " ms, weighted blended one pass ", *single, " ms, two passes ", *two, " ms (whole frame)");
            }
            s.gpu.expectNoValidationErrors();
        }
    }
}
