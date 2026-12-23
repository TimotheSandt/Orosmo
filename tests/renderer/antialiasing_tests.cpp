// REN-19 (anticrénelage). Suite CPU « aa/names » : noms des modes. Suite GPU « renderer/aa », sur chaque backend, validation à 0 :
//   - FXAA et SMAA lissent une arête en escalier (pixels intermédiaires comptés) sans toucher aux zones unies ;
//   - ordre dans le graphe : scène → TAA → post HDR → tonemapping → SMAA/FXAA → mise à l'échelle ;
//   - TAA : jitter seulement quand il est actif, une image fixe converge (écart entre images successives qui baisse) et son arête
//     est lissée, l'historique est rejeté sur un changement de scène brusque (profondeur), un objet en mouvement ne laisse pas de
//     traînée (borne ci-dessous) ;
//   - G1430 : le TAA donne son historique comme couleur de scène quand la suite ne fait que la lire puis la remplace, et l'écrit aussi
//     dans la couleur de rechange sinon : même image, jamais de passe de copie, un effet qui écrit sur place ne touche pas l'historique ;
//   - G1436 : profondeur du TAA, AOV par défaut ou profondeur de la scène : AOV demandés, même image sans foule, réglage changé en route ;
//   - G1490, G1491, G1492 : graphe gardé avec le TAA, sortie corrigée sur place par le SMAA, TAA qui écrit la sortie ;
//   - G1433, G1434 : FXAA et SMAA droit dans la sortie (même image), SMAA limité aux carrés qui ont un contour (même image que le
//     mélange plein écran, contours aux limites des carrés compris) ;
//   - SMAA complet (M10 bis L6) : diagonales (arête à 40° plus proche d'une référence suréchantillonnée, arête à 45° au dégradé plus
//     doux), arrondi des coins (carré), seuil prédiqué par la profondeur, SMAA éteint sans effet, coûts (horodatages GPU, indicatifs).
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/renderer/antialiasing.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/layer2d_feature.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/post_effects.hpp>
#include <orosmo/renderer/render_graph.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/texture.hpp>
#include <orosmo/renderer/transparent_feature.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;
namespace core = orosmo::core;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

// Traînée tolérée derrière un objet en mouvement (TAA) : pixels hors de l'objet (dilaté de 2 pixels) qui s'écartent du fond de plus
// de 0,1 (sur [0, 1]). Mesuré : 0 sur OpenGL et Vulkan ; la borne laisse une marge pour d'autres pilotes.
constexpr int kMaxGhostPixels = 4;

std::ptrdiff_t position(const std::vector<std::string> &names, const std::string &name)
{
    return std::distance(names.begin(), std::find(names.begin(), names.end(), name));
}

// Image RGBA8 en niveaux de gris (une valeur par pixel, 0 à 255).
std::vector<std::uint8_t> toRgba(const std::vector<std::uint8_t> &gray)
{
    std::vector<std::uint8_t> out;
    for (const std::uint8_t g : gray)
    {
        out.insert(out.end(), {g, g, g, 255});
    }
    return out;
}

std::vector<float> readGray(Gpu &gpu, TextureHandle texture)
{
    auto raw = gpu->readTexture(texture);
    REQUIRE(raw.has_value());
    std::vector<float> out(raw->size() / 4);
    for (std::size_t i = 0; i < out.size(); ++i)
    {
        out[i] = static_cast<float>(std::to_integer<std::uint8_t>((*raw)[i * 4 + 1])) / 255.0f; // vert
    }
    return out;
}

int countBetween(const std::vector<float> &image, float lo, float hi)
{
    return static_cast<int>(std::count_if(image.begin(), image.end(), [&](float v) { return v > lo && v < hi; }));
}

// Exécute `effect` dans un graphe dont la « scène » est `texture` (comme SceneRenderer après sa passe de scène) ; `timer` : mesure
// de l'exécution du graphe (horodatages GPU).
void runEffect(Gpu &gpu, rd::PostEffect &effect, TextureHandle texture, Extent2D size, rd::GpuTimer *timer = nullptr)
{
    rd::RenderGraph graph(*gpu.device);
    rd::RenderGraphBuilder::Resources res;
    res.sceneColor = graph.importTexture("scene.color", texture, {.format = Format::kRGBA8Unorm, .size = size});
    res.renderSize = size;
    res.outputSize = size;
    graph
        .addPass("scene", rd::PassType::kGeneric, [](rd::RenderPassContext &) -> core::Result<> { return {}; })
        .write(res.sceneColor);
    rd::RenderGraphBuilder builder(graph, res, gpu->capabilities(), "scene");
    REQUIRE(effect.prepare({}).has_value());
    auto declared = effect.declarePasses(builder);
    INFO((declared ? std::string() : declared.error().message));
    REQUIRE(declared.has_value());
    gpu.run(
        [&](CommandEncoder &e)
        {
            if (timer != nullptr)
            {
                timer->begin(e);
            }
            auto r = graph.execute(e);
            INFO((r ? std::string() : r.error().message));
            REQUIRE(r.has_value());
            if (timer != nullptr)
            {
                timer->end(e);
            }
        });
}

// Image en niveaux de gris (valeurs dans [0, 1], lignes de haut en bas) passée dans `effect` ; rend l'image traitée.
std::vector<float> applyEffect(Gpu &gpu, rd::PostEffect &effect, const std::vector<float> &gray, std::uint32_t size,
                               rd::GpuTimer *timer = nullptr)
{
    std::vector<std::uint8_t> bytes(gray.size());
    std::transform(gray.begin(), gray.end(), bytes.begin(),
                   [](float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); });
    const auto pixels = toRgba(bytes);
    TextureDesc desc;
    desc.format = Format::kRGBA8Unorm;
    desc.size = {size, size, 1};
    desc.usage = TextureUsage::kSampled | TextureUsage::kRenderTarget | TextureUsage::kCopySrc | TextureUsage::kCopyDst;
    auto texture = gpu->createTexture(desc);
    REQUIRE(texture.has_value());
    REQUIRE(gpu->updateTexture(*texture, {}, std::as_bytes(std::span(pixels))).has_value());
    runEffect(gpu, effect, *texture, {size, size}, timer);
    auto result = readGray(gpu, *texture);
    gpu->destroy(*texture);
    return result;
}

// Demi-plan blanc n·p > c (n à `normalDegrees` de l'axe x, c passe par le centre décalé de `offset` pixels) : image crénelée
// (centre des pixels) et référence suréchantillonnée 8 × 8 (couverture de chaque pixel).
struct HalfPlane
{
    std::vector<float> aliased;
    std::vector<float> reference;
};
HalfPlane halfPlane(std::uint32_t size, float normalDegrees, float offset)
{
    const float nx = std::cos(normalDegrees * 3.14159265f / 180.0f);
    const float ny = std::sin(normalDegrees * 3.14159265f / 180.0f);
    const float c = (nx + ny) * static_cast<float>(size) * 0.5f + offset;
    auto inside = [&](float x, float y) { return nx * x + ny * y > c; };
    HalfPlane out;
    for (std::uint32_t y = 0; y < size; ++y)
    {
        for (std::uint32_t x = 0; x < size; ++x)
        {
            const float fx = static_cast<float>(x);
            const float fy = static_cast<float>(y);
            out.aliased.push_back(inside(fx + 0.5f, fy + 0.5f) ? 1.0f : 0.0f);
            int covered = 0;
            for (int j = 0; j < 8; ++j)
            {
                for (int i = 0; i < 8; ++i)
                {
                    covered += inside(fx + (static_cast<float>(i) + 0.5f) / 8.0f, fy + (static_cast<float>(j) + 0.5f) / 8.0f) ? 1 : 0;
                }
            }
            out.reference.push_back(static_cast<float>(covered) / 64.0f);
        }
    }
    return out;
}

// Écart absolu moyen à la référence, sur les pixels du contour (loin du bord de 2 pixels).
float edgeError(const std::vector<float> &image, const std::vector<float> &reference, std::uint32_t size)
{
    double sum = 0.0;
    int count = 0;
    for (std::uint32_t y = 2; y + 2 < size; ++y)
    {
        for (std::uint32_t x = 2; x + 2 < size; ++x)
        {
            const std::size_t i = std::size_t{y} * size + x;
            const bool edge = (reference[i] > 0.0f && reference[i] < 1.0f) || (image[i] > 0.01f && image[i] < 0.99f);
            if (edge)
            {
                sum += std::abs(image[i] - reference[i]);
                ++count;
            }
        }
    }
    return count == 0 ? 0.0f : static_cast<float>(sum / count);
}

// Plus grand saut entre deux pixels voisins d'une ligne, moyenné sur les lignes du milieu : plus petit = dégradé plus doux.
float meanLargestStep(const std::vector<float> &image, std::uint32_t size)
{
    double sum = 0.0;
    for (std::uint32_t y = size / 4; y < 3 * size / 4; ++y)
    {
        float largest = 0.0f;
        for (std::uint32_t x = 1; x < size; ++x)
        {
            largest = std::max(largest, std::abs(image[std::size_t{y} * size + x] - image[std::size_t{y} * size + x - 1]));
        }
        sum += largest;
    }
    return static_cast<float>(sum / static_cast<double>(size / 2));
}

// Réglages du SMAA d'avant M10 bis L6 (ni diagonales ni coins) : la comparaison « avant / après » sur le même GPU.
rd::SmaaSettings smaaBeforeL6()
{
    rd::SmaaSettings before;
    before.maxDiagonalSearchSteps = 0;
    before.cornerRounding = 1.0f;
    return before;
}

// Quadrilatère de couleur unie dans le plan z, centré en (cx, cy), demi-côté `half`, normale +Z.
rd::MeshData quad(float cx, float cy, float z, float half, const glm::vec3 &color)
{
    rd::MeshData d;
    const float xs[4] = {cx - half, cx + half, cx + half, cx - half};
    const float ys[4] = {cy - half, cy - half, cy + half, cy + half};
    for (int i = 0; i < 4; ++i)
    {
        d.vertices.insert(d.vertices.end(), {xs[i], ys[i], z, 0.0f, 0.0f, 1.0f, color.r, color.g, color.b});
    }
    d.indices = {0, 1, 2, 0, 2, 3};
    d.attributeSizes = {3, 3, 3};
    d.name = "aa.quad";
    return d;
}

// Triangle incliné (arêtes non alignées sur la grille), à la profondeur `distance` (même place à l'écran quelle qu'elle soit).
rd::MeshData slantedTriangle(float distance = 1.0f, const glm::vec3 &color = {1, 1, 1})
{
    rd::MeshData d;
    const float xy[6] = {-0.9f, -0.6f, 0.8f, -0.3f, -0.2f, 0.7f};
    for (int i = 0; i < 3; ++i)
    {
        d.vertices.insert(d.vertices.end(),
                          {xy[2 * i] * distance, xy[2 * i + 1] * distance, -distance, 0, 0, 1, color.r, color.g, color.b});
    }
    d.indices = {0, 1, 2};
    d.attributeSizes = {3, 3, 3};
    d.name = "aa.triangle";
    return d;
}

// SceneRenderer + TAA (enregistré avant les effets) + effets + FXAA/SMAA, lumière ambiante 1 (couleur = couleur des sommets).
struct AaScene
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    std::shared_ptr<rd::PostContext> context;
    std::unique_ptr<rd::LightManager> lights;
    rd::AntiAliasing aa;
    rd::PostEffects fx;
    std::shared_ptr<rd::ShaderProgram> program;
    Extent2D size;
    TextureHandle out;
    // Scène mélangée (comme `--scene mixed` de la démo) : transparents et 2D monde AVANT le TAA, 2D en superposition après tout.
    rd::TransparentFeature *transparents = nullptr;
    rd::Layer2DFeature *world = nullptr;
    rd::Layer2DFeature *overlay = nullptr;

    rd::Layer2DFeature *addLayer(const char *name, rd::Layer2DMode mode)
    {
        auto feature = rd::Layer2DFeature::create(name, mode, *gpu.device, *library, *pipelines, shaderDir());
        INFO((feature ? std::string() : feature.error().message));
        REQUIRE(feature.has_value());
        auto added = renderer->addFeature(std::move(*feature));
        REQUIRE(added.has_value());
        return static_cast<rd::Layer2DFeature *>(*added);
    }

    AaScene(Backend backend, Extent2D extent, bool mixed = false) : gpu(backend, extent), size(extent)
    {
        if (!gpu.device)
        {
            return;
        }
        library = std::make_unique<rd::ShaderLibrary>(*gpu.device);
        pipelines = std::make_unique<rd::PipelineCache>(*gpu.device);
        auto created = rd::SceneRenderer::create(*gpu.device, *library, *pipelines, {.shaderDirectory = shaderDir()});
        REQUIRE(created.has_value());
        renderer = std::move(*created);
        renderer->setOutputResolution(static_cast<int>(size.width), static_cast<int>(size.height));
        auto ctx = rd::PostContext::create(*gpu.device, *library, *pipelines, shaderDir());
        REQUIRE(ctx.has_value());
        context = *ctx;
        if (mixed)
        {
            auto t = rd::TransparentFeature::create(*gpu.device, *library, *pipelines, shaderDir());
            REQUIRE(t.has_value());
            auto added = renderer->addFeature(std::move(*t));
            REQUIRE(added.has_value());
            transparents = static_cast<rd::TransparentFeature *>(*added);
            world = addLayer("aa.mix.world", rd::Layer2DMode::kWorld);
        }
        auto taa = rd::addTemporalAntiAliasing(*renderer, context);
        INFO((taa ? std::string() : taa.error().message));
        REQUIRE(taa.has_value());
        auto post = rd::addPostEffects(*renderer, *gpu.device, *library, *pipelines, shaderDir());
        REQUIRE(post.has_value());
        fx = *post;
        auto edge = rd::addEdgeAntiAliasing(*renderer, context);
        REQUIRE(edge.has_value());
        aa = *edge;
        aa.taa = *taa;
        if (mixed)
        {
            overlay = addLayer("aa.mix.overlay", rd::Layer2DMode::kOverlay);
        }
        auto l = rd::LightManager::create(*gpu.device);
        REQUIRE(l.has_value());
        lights = std::make_unique<rd::LightManager>(std::move(*l));
        lights->setAmbientLight({1, 1, 1}, 1.0f);
        REQUIRE(lights->upload().has_value());
        renderer->setLights(lights.get());
        // Programme compilé pour les AOV du TAA (mouvement, profondeur linéaire), exigés dès son enregistrement.
        auto p = library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", renderer->aovShaderDefines());
        INFO((p ? std::string() : p.error().message));
        REQUIRE(p.has_value());
        program = *p;
        out = gpu.target(Format::kRGBA8Unorm, size, "aa.output");
    }
    ~AaScene()
    {
        if (gpu.device)
        {
            gpu->destroy(out);
        }
        renderer.reset();
        context.reset();
    }

    rd::Mesh mesh(const rd::MeshData &data)
    {
        auto m = rd::Mesh::create(*gpu.device, data);
        REQUIRE(m.has_value());
        m->setProgram(program);
        return std::move(*m);
    }

    void frame(std::initializer_list<rd::Mesh *> meshes)
    {
        REQUIRE(fx.sync(*renderer).has_value());
        gpu.run(
            [&](CommandEncoder &e)
            {
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                rd::Camera camera;
                camera.setAspect(size.width, size.height);
                REQUIRE(renderer->setCamera(camera).has_value());
                for (rd::Mesh *m : meshes)
                {
                    auto drawn = renderer->drawMesh(*m, camera);
                    INFO((drawn ? std::string() : drawn.error().message));
                    REQUIRE(drawn.has_value());
                }
                auto ended = renderer->endFrame({out, Format::kRGBA8Unorm, size});
                INFO((ended ? std::string() : ended.error().message));
                REQUIRE(ended.has_value());
            });
    }

    std::vector<float> image() { return readGray(gpu, out); }
};

float meanAbsDifference(const std::vector<float> &a, const std::vector<float> &b)
{
    double sum = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        sum += std::abs(a[i] - b[i]);
    }
    return static_cast<float>(sum / static_cast<double>(a.size()));
}

// Plus grand écart entre deux images, en niveaux sur 255.
int worstStep(const std::vector<float> &a, const std::vector<float> &b)
{
    REQUIRE(a.size() == b.size());
    float worst = 0.0f;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        worst = std::max(worst, std::abs(a[i] - b[i]));
    }
    return static_cast<int>(std::lround(worst * 255.0f));
}

} // namespace

TEST_SUITE("aa/names")
{
    TEST_CASE("REN-19: anti-aliasing mode names")
    {
        for (const rd::AntiAliasingMode mode :
             {rd::AntiAliasingMode::kNone, rd::AntiAliasingMode::kFxaa, rd::AntiAliasingMode::kSmaa, rd::AntiAliasingMode::kTaa})
        {
            CHECK((rd::parseAntiAliasingMode(rd::toString(mode)) == mode));
        }
        CHECK((rd::parseAntiAliasingMode("SMAA") == rd::AntiAliasingMode::kSmaa));
        CHECK_FALSE(rd::parseAntiAliasingMode("msaa").has_value());
        rd::AntiAliasing none;
        CHECK((none.mode() == rd::AntiAliasingMode::kNone));
        CHECK(none.select(rd::AntiAliasingMode::kNone).has_value());
        CHECK_FALSE(none.select(rd::AntiAliasingMode::kTaa).has_value()); // non enregistré
    }
}

TEST_SUITE("renderer/aa")
{
    TEST_CASE("REN-19: FXAA and SMAA smooth a staircase edge (horizontal and vertical) and keep flat areas")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kSize = 64;
            Gpu gpu(backend, {kSize, kSize});
            REQUIRE(gpu.device);
            rd::ShaderLibrary library(*gpu.device);
            rd::PipelineCache pipelines(*gpu.device);
            auto context = rd::PostContext::create(*gpu.device, library, pipelines, shaderDir());
            REQUIRE(context.has_value());
            auto fxaa = rd::FxaaFeature::create(*context);
            REQUIRE(fxaa.has_value());
            auto smaa = rd::SmaaFeature::create(*context);
            REQUIRE(smaa.has_value());
            for (const bool transposed : {false, true})
            {
                // Demi-plan blanc sous une droite de pente 1/5 (paliers de 5 pixels) ; transposé : contour presque vertical.
                std::vector<std::uint8_t> gray(kSize * kSize);
                const int edgePixels = static_cast<int>(kSize); // une transition par colonne (ou par ligne)
                for (std::uint32_t y = 0; y < kSize; ++y)
                {
                    for (std::uint32_t x = 0; x < kSize; ++x)
                    {
                        const float u = static_cast<float>(transposed ? y : x);
                        const float v = static_cast<float>(transposed ? x : y);
                        gray[y * kSize + x] = v >= 20.0f + std::floor(u / 5.0f) ? 255 : 0;
                    }
                }
                const auto pixels = toRgba(gray);
                for (rd::PostEffect *effect : {static_cast<rd::PostEffect *>(fxaa->get()), static_cast<rd::PostEffect *>(smaa->get())})
                {
                    INFO(effect->name(), (transposed ? " (vertical edge)" : " (horizontal edge)"));
                    TextureDesc desc;
                    desc.format = Format::kRGBA8Unorm;
                    desc.size = {kSize, kSize, 1};
                    desc.usage = TextureUsage::kSampled | TextureUsage::kRenderTarget | TextureUsage::kCopySrc | TextureUsage::kCopyDst;
                    auto texture = gpu->createTexture(desc);
                    REQUIRE(texture.has_value());
                    REQUIRE(gpu->updateTexture(*texture, {}, std::as_bytes(std::span(pixels))).has_value());
                    CHECK(countBetween(readGray(gpu, *texture), 0.02f, 0.98f) == 0); // aucun pixel intermédiaire avant
                    runEffect(gpu, *effect, *texture, {kSize, kSize});
                    const auto result = readGray(gpu, *texture);
                    const int intermediate = countBetween(result, 0.02f, 0.98f);
                    MESSAGE(effect->name(), (transposed ? " vertical" : " horizontal"), ": ", intermediate, " intermediate pixels for ",
                            edgePixels, " edge transitions");
                    CHECK(intermediate >= edgePixels); // au moins un pixel intermédiaire par transition, en moyenne
                    // Zones unies loin du contour : inchangées.
                    auto at = [&](std::uint32_t u, std::uint32_t v) { return transposed ? result[u * kSize + v] : result[v * kSize + u]; };
                    CHECK(at(2, 2) == 0.0f);
                    CHECK(at(60, 2) == 0.0f);
                    CHECK(at(2, 60) == 1.0f);
                    CHECK(at(30, 60) == 1.0f);
                    gpu->destroy(*texture);
                }
            }
            fxaa->reset();
            smaa->reset();
            context->reset();
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-19: graph order scene -> TAA -> HDR post -> tonemapping -> SMAA/FXAA -> upscale; disabled AA adds no pass")
    {
        FOR_EACH_BACKEND(backend)
        {
            AaScene s(backend, {16, 16});
            REQUIRE(s.gpu.device);
            s.frame({});
            for (const std::string &pass : s.renderer->renderGraph().executionOrder())
            {
                CHECK_FALSE(pass.starts_with("aa."));
            }
            CHECK(s.renderer->cameraJitter() == glm::vec2(0.0f)); // TAA désactivé : aucun jitter
            REQUIRE(s.aa.select(rd::AntiAliasingMode::kTaa).has_value());
            s.aa.smaa->setEnabled(true); // les deux à la fois, pour l'ordre seulement
            s.aa.fxaa->setEnabled(true);
            s.fx.bloom->setEnabled(true);
            s.fx.tonemap->setEnabled(true);
            s.frame({});
            s.frame({});
            CHECK(s.renderer->cameraJitter() != glm::vec2(0.0f)); // TAA actif : jitter de Halton
            const auto order = s.renderer->renderGraph().executionOrder();
            // Chacun remplace la scène sans recopie (G1341), TAA compris (G1430) ; le SMAA y remet ses seuls carrés (G1434).
            CHECK(std::find(order.begin(), order.end(), "aa.taa.copy") == order.end());
            const char *chain[] = {"scene",         "aa.taa.resolve",  "post.bloom.down0", "post.tonemap", "aa.fxaa", "aa.smaa.edges",
                                   "aa.smaa.tiles", "aa.smaa.weights", "aa.smaa.blend",    "aa.smaa.copy", "upscale"};
            for (const char *name : chain)
            {
                INFO(name);
                REQUIRE(std::find(order.begin(), order.end(), name) != order.end()); // position() d'une passe absente ne ferait pas échouer
            }
            for (std::size_t i = 0; i + 1 < std::size(chain); ++i)
            {
                const std::string step = std::string(chain[i]) + " < " + chain[i + 1];
                INFO(step);
                CHECK(position(order, chain[i]) < position(order, chain[i + 1]));
            }
            CHECK(s.renderer->renderGraph().culledPasses().empty());
            CHECK(s.aa.taa->historyValid());
            REQUIRE(s.aa.select(rd::AntiAliasingMode::kNone).has_value());
            CHECK((s.aa.mode() == rd::AntiAliasingMode::kNone));
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-19: TAA converges on a still image and smooths its edges")
    {
        FOR_EACH_BACKEND(backend)
        {
            AaScene s(backend, {48, 48});
            REQUIRE(s.gpu.device);
            rd::Mesh triangle = s.mesh(slantedTriangle());
            s.frame({&triangle});
            const auto aliased = s.image();
            CHECK(countBetween(aliased, 0.02f, 0.98f) == 0); // sans anticrénelage : tout ou rien
            REQUIRE(s.aa.select(rd::AntiAliasingMode::kTaa).has_value());
            std::vector<std::vector<float>> frames;
            for (int i = 0; i < 32; ++i)
            {
                s.frame({&triangle});
                frames.push_back(s.image());
            }
            auto change = [&](int from, int to)
            {
                float sum = 0.0f;
                for (int i = from; i < to; ++i)
                {
                    sum += meanAbsDifference(frames[static_cast<std::size_t>(i)], frames[static_cast<std::size_t>(i + 1)]);
                }
                return sum / static_cast<float>(to - from);
            };
            const float early = change(1, 4);
            const float late = change(26, 31);
            MESSAGE("TAA mean change between frames: early ", early, ", late ", late);
            CHECK(early > 0.0f);
            CHECK(late < early * 0.5f); // l'écart entre images successives baisse : l'accumulation converge
            const int intermediate = countBetween(frames.back(), 0.02f, 0.98f);
            MESSAGE("TAA intermediate pixels: ", intermediate);
            CHECK(intermediate >= 30); // contours du triangle (≈ 100 pixels de long) lissés
            // L'intérieur et le fond restent unis.
            const auto &last = frames.back();
            CHECK(last[2 * 48 + 2] == 0.0f);
            CHECK(last[24 * 48 + 22] == 1.0f);
            const auto info = s.aa.taa->readHistoryInfo();
            REQUIRE(info.has_value());
            CHECK((*info)[24 * 48 + 22][3] == doctest::Approx(12.0f));              // maxAccumulatedFrames atteint
            CHECK((*info)[24 * 48 + 22][0] == doctest::Approx(1.0f).epsilon(0.01)); // profondeur linéaire du triangle
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-19: TAA rejects the history on an abrupt scene change (depth), keeps it otherwise unless reset")
    {
        FOR_EACH_BACKEND(backend)
        {
            AaScene s(backend, {16, 16});
            REQUIRE(s.gpu.device);
            REQUIRE(s.aa.select(rd::AntiAliasingMode::kTaa).has_value());
            s.aa.taa->settings().clampHistory = false; // sans écrêtage : seul le rejet peut effacer l'historique
            rd::Mesh red = s.mesh(quad(0, 0, -1.0f, 10.0f, {1, 0, 0}));
            rd::Mesh greenNear = s.mesh(quad(0, 0, -1.0f, 10.0f, {0, 1, 0}));
            rd::Mesh greenFar = s.mesh(quad(0, 0, -4.0f, 40.0f, {0, 1, 0}));
            auto center = [&]() { return rgba(s.gpu.pixel(s.out, 8, 8)); };
            auto accumulateRed = [&]()
            {
                s.aa.taa->resetHistory(); // départ propre : historique entièrement rouge
                for (int i = 0; i < 16; ++i)
                {
                    s.frame({&red});
                }
                CHECK(center()[0] == 255);
            };

            // Même profondeur, autre couleur, sans écrêtage : l'historique est gardé (mélange).
            accumulateRed();
            s.frame({&greenNear});
            const auto kept = center();
            MESSAGE("same depth: ", int(kept[0]), " ", int(kept[1]));
            CHECK(kept[0] > 128);

            // Coupure : la profondeur change (1 -> 4) : historique rejeté, image courante seule.
            accumulateRed();
            s.frame({&greenFar});
            const auto cut = center();
            CHECK(cut[0] <= 2);
            CHECK(cut[1] >= 253);
            const auto info = s.aa.taa->readHistoryInfo();
            REQUIRE(info.has_value());
            CHECK((*info)[8 * 16 + 8][3] == doctest::Approx(1.0f)); // accumulation repartie de 1
            CHECK((*info)[8 * 16 + 8][0] == doctest::Approx(4.0f).epsilon(0.01));

            // Coupure annoncée (resetHistory) à profondeur égale : historique ignoré.
            accumulateRed();
            s.aa.taa->resetHistory();
            s.frame({&greenNear});
            CHECK(center()[0] <= 2);
            // Avec l'écrêtage (défaut), la couleur seule suffit aussi à effacer l'historique à profondeur égale.
            s.aa.taa->settings().clampHistory = true;
            accumulateRed();
            s.frame({&greenNear});
            CHECK(center()[0] <= 2);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1430: TAA hands its history over as the scene color: same picture as when it writes the scene too, no copy pass, an effect "
              "that writes the scene in place leaves the history alone")
    {
        // Plugin placé après le TAA. Par défaut (kModifies), le TAA doit lui laisser une couleur de scène à part.
        struct InPlace final : rd::RenderFeature
        {
            explicit InPlace(float v) : value(v) {}
            std::string name() const override { return "test.in-place"; }
            bool postProcessesScene() const noexcept override { return true; }
            core::Result<> declarePasses(rd::RenderGraphBuilder &builder) override
            {
                allowed = builder.sceneColorHandOffAllowed();
                if (value > 0.0f) // remplit toute la scène
                {
                    builder.graph()
                        .addPass(name(), rd::PassType::kRaster, [](rd::RenderPassContext &) -> core::Result<> { return {}; })
                        .writeColor(builder.resources().sceneColor, LoadOp::kClear, {value, value, value, 1.0f});
                }
                return {};
            }
            float value;
            bool allowed = false;
        };
        FOR_EACH_BACKEND(backend)
        {
            const auto run = [&](std::optional<float> inPlace, float later, std::vector<std::string> &order)
            {
                AaScene s(backend, {48, 48});
                REQUIRE(s.gpu.device);
                InPlace *plugin = nullptr;
                if (inPlace)
                {
                    // Entre le TAA et les effets : les effets sont remis après lui.
                    const rd::TonemapSettings kept = s.fx.tonemap->settings();
                    s.renderer->removeFeature(rd::TonemapFeature::kName);
                    auto added = s.renderer->addFeature(std::make_unique<InPlace>(*inPlace));
                    REQUIRE(added.has_value());
                    plugin = static_cast<InPlace *>(*added);
                    auto tonemap = rd::TonemapFeature::create(s.context);
                    REQUIRE(tonemap.has_value());
                    (*tonemap)->settings() = kept;
                    auto again = s.renderer->addFeature(std::move(*tonemap));
                    REQUIRE(again.has_value());
                    s.fx.tonemap = static_cast<rd::TonemapFeature *>(*again);
                }
                rd::Mesh triangle = s.mesh(slantedTriangle());
                // Sans boucle d'images du périphérique (Device::beginFrame), rien ne retient le CPU : attendre le GPU, sinon une image
                // peut lire les constantes (jitter) d'une image suivante.
                const auto frame = [&]
                {
                    s.frame({&triangle});
                    s.gpu->waitIdle();
                };
                REQUIRE(s.aa.select(rd::AntiAliasingMode::kTaa).has_value());
                s.fx.tonemap->setEnabled(true);
                for (int i = 0; i < 10; ++i)
                {
                    frame();
                }
                if (plugin != nullptr && later > 0.0f)
                {
                    plugin->value = later; // une image entière remplie sur place...
                    frame();
                    CHECK(countBetween(s.image(), 0.0f, 1.0f) == 48 * 48);
                    plugin->value = 0.0f; // ... ne laisse rien dans la suivante
                }
                else
                {
                    frame();
                }
                frame();
                order = s.renderer->renderGraph().executionOrder();
                CHECK(s.aa.taa->historyValid());
                s.gpu.expectNoValidationErrors();
                return s.image();
            };
            std::vector<std::string> order;
            const auto handed = run(std::nullopt, 0.0f, order);
            CHECK(std::find(order.begin(), order.end(), "aa.taa.copy") == order.end());
            const auto written = run(0.0f, 0.0f, order);
            CHECK(std::find(order.begin(), order.end(), "aa.taa.copy") == order.end());
            CHECK(worstStep(handed, written) <= 1);          // deux variantes du shader : arrondis
            CHECK(countBetween(handed, 0.02f, 0.98f) >= 30); // contours lissés : l'historique sert
            CHECK(run(0.0f, 0.5f, order) == written);
        }
    }

    TEST_CASE("G1436: TAA reads the linear depth AOV by default, the scene depth with TaaSettings::sceneDepth: AOVs follow the setting, "
              "same picture without a crowd, switching while running is safe")
    {
        FOR_EACH_BACKEND(backend)
        {
            AaScene s(backend, {48, 48});
            REQUIRE(s.gpu.device);
            CHECK_FALSE(s.aa.taa->settings().sceneDepth);
            CHECK(s.renderer->activeAovs().has(rd::Aov::kLinearDepth));
            CHECK_FALSE(s.aa.taa->samplesSceneDepth());
            rd::Mesh background = s.mesh(quad(0, 0, -5.0f, 50.0f, {0.3f, 0.3f, 0.3f}));
            rd::Mesh object = s.mesh(quad(0, 0, -2.0f, 0.4f, {1, 1, 1}));
            const auto frame = [&](float x)
            {
                object.setPosition({x, 0.1f, 0.0f});
                s.frame({&background, &object});
                s.gpu->waitIdle(); // voir G1430
            };
            // Un objet qui avance, puis s'arrête : reprojection, désocclusion, accumulation.
            const auto run = [&]
            {
                s.aa.taa->resetHistory();
                REQUIRE(s.aa.select(rd::AntiAliasingMode::kNone).has_value());
                frame(-0.5f); // le jitter repart de zéro
                REQUIRE(s.aa.select(rd::AntiAliasingMode::kTaa).has_value());
                for (int i = 0; i < 12; ++i)
                {
                    frame(-0.5f + 0.05f * static_cast<float>(std::min(i, 8)));
                }
                return s.image();
            };
            // Le programme de maillage suit les AOV demandés.
            const auto choose = [&](bool sceneDepth)
            {
                s.aa.taa->settings().sceneDepth = sceneDepth;
                CHECK(s.renderer->activeAovs().has(rd::Aov::kLinearDepth) == !sceneDepth);
                auto program =
                    s.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", s.renderer->aovShaderDefines());
                REQUIRE(program.has_value());
                s.program = *program;
                background.setProgram(*program);
                object.setProgram(*program);
            };
            const auto fromAov = run();
            const auto depthOf = [&](std::size_t x, std::size_t y)
            {
                const auto info = s.aa.taa->readHistoryInfo();
                REQUIRE(info.has_value());
                return (*info)[y * 48 + x][0];
            };
            CHECK(depthOf(2, 2) == doctest::Approx(5.0f).epsilon(0.01));
            choose(true);
            const auto fromScene = run();
            CHECK(depthOf(2, 2) == doctest::Approx(5.0f).epsilon(0.01));
            CHECK(countBetween(fromAov, 0.35f, 0.95f) > 5); // contours lissés
            const int worst = worstStep(fromAov, fromScene);
            MESSAGE(std::string(tests::backendName(backend)), ": AOV against scene depth, worst difference ", worst, "/255");
            CHECK(worst <= 2);

            // Changé en cours de partie, historique gardé.
            choose(false);
            frame(-0.1f);
            CHECK(s.aa.taa->historyValid());
            CHECK(worstStep(s.image(), fromScene) <= 40);
            // Changé pendant l'image : elle garde la profondeur préparée par `beginFrame`, dans les deux sens.
            for (const bool sceneDepth : {true, false})
            {
                s.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(s.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                        rd::Camera camera;
                        camera.setAspect(48, 48);
                        REQUIRE(s.renderer->setCamera(camera).has_value());
                        REQUIRE(s.renderer->drawMesh(background, camera).has_value());
                        s.aa.taa->settings().sceneDepth = sceneDepth;
                        auto ended = s.renderer->endFrame({s.out, Format::kRGBA8Unorm, s.size});
                        INFO((ended ? std::string() : ended.error().message));
                        REQUIRE(ended.has_value());
                    });
                s.gpu->waitIdle();
                CHECK(s.aa.taa->historyValid());
                choose(sceneDepth);
            }

            // Plan proche à un dixième de millimètre : deux profondeurs sous le millimètre restent distinctes.
            for (const float close : {0.0002f, 0.0008f})
            {
                rd::Mesh tiny = s.mesh(quad(0, 0, -close, 1.0f, {0.3f, 0.3f, 0.3f}));
                s.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(s.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                        rd::Camera camera;
                        camera.setAspect(48, 48);
                        camera.setNearPlane(0.0001f);
                        REQUIRE(s.renderer->setCamera(camera).has_value());
                        REQUIRE(s.renderer->drawMesh(tiny, camera).has_value());
                        REQUIRE(s.renderer->endFrame({s.out, Format::kRGBA8Unorm, s.size}).has_value());
                    });
                s.gpu->waitIdle();
                CHECK(depthOf(24, 24) == doctest::Approx(close).epsilon(0.02).scale(0.0)); // écart relatif : sous le millimètre
            }

            // Vue orthographique immense : la profondeur gardée ne sature pas, deux plans lointains restent distincts.
            const auto orthographic = [&](rd::Mesh *mesh)
            {
                s.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(s.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                        rd::Camera camera;
                        camera.setAspect(48, 48);
                        camera.setOrthographic(10.0f);
                        camera.setFarPlane(1.0e7f);
                        REQUIRE(s.renderer->setCamera(camera).has_value());
                        if (mesh != nullptr)
                        {
                            REQUIRE(s.renderer->drawMesh(*mesh, camera).has_value());
                        }
                        REQUIRE(s.renderer->endFrame({s.out, Format::kRGBA8Unorm, s.size}).has_value());
                    });
                s.gpu->waitIdle();
            };
            for (const float far : {2.0e6f, 4.0e6f})
            {
                rd::Mesh distant = s.mesh(quad(0, 0, -far, 50.0f, {0.3f, 0.3f, 0.3f}));
                orthographic(&distant);
                CHECK(depthOf(24, 24) == doctest::Approx(far).epsilon(0.01));
            }
            // Le ciel n'est proche d'aucune surface, même avec une tolérance de 100 % : ce qui apparaît devant lui ne garde pas sa couleur.
            s.aa.taa->settings().depthTolerance = 1.0f;
            s.aa.taa->settings().clampHistory = false;
            rd::Mesh appears = s.mesh(quad(0, 0, -5.0f, 50.0f, {0.8f, 0.8f, 0.8f}));
            orthographic(nullptr);
            orthographic(nullptr);
            orthographic(&appears);
            const auto first = s.image();
            s.aa.taa->resetHistory();
            orthographic(&appears);
            CHECK(worstStep(first, s.image()) <= 1);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1430: a scene color handed over without the renderer's permission is refused and changes nothing")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            rd::RenderGraph graph(*gpu.device);
            rd::RenderGraphBuilder::Resources res;
            res.renderSize = res.outputSize = {8, 8};
            res.sceneColor = graph.createTexture("scene.color", {.format = Format::kRGBA16Float, .size = {8, 8}});
            const rd::RgTexture kept = graph.createTexture("kept", {.format = Format::kRGBA16Float, .size = {8, 8}});
            rd::RenderGraphBuilder builder(graph, res, gpu->capabilities(), "scene");
            CHECK_FALSE(builder.handOffSceneColor(kept));
            CHECK((builder.resources().sceneColor == res.sceneColor));
            builder.setSceneColorHandOffAllowed(true);
            CHECK(builder.handOffSceneColor(kept));
            CHECK((builder.resources().sceneColor == kept));
        }
    }

    TEST_CASE("G1433: FXAA and SMAA as the last effect write straight into the output with setRenderIntoOutput: same picture, no upscale "
              "pass")
    {
        FOR_EACH_BACKEND(backend)
        {
            for (const rd::AntiAliasingMode mode : {rd::AntiAliasingMode::kFxaa, rd::AntiAliasingMode::kSmaa})
            {
                CAPTURE(rd::toString(mode));
                AaScene s(backend, {80, 80});
                REQUIRE(s.gpu.device);
                rd::Mesh triangle = s.mesh(slantedTriangle());
                s.fx.tonemap->setEnabled(true);
                s.frame({&triangle});
                const auto aliased = s.image();
                REQUIRE(s.aa.select(mode).has_value());
                s.frame({&triangle});
                const auto copied = s.image();
                CHECK(meanAbsDifference(copied, aliased) > 0.001f); // l'effet agit
                CHECK_FALSE(s.renderer->renderedIntoOutput());
                s.renderer->setRenderIntoOutput(true);
                for (int i = 0; i < 2; ++i) // la seconde image réutilise le graphe
                {
                    s.frame({&triangle});
                    const auto order = s.renderer->renderGraph().executionOrder();
                    CHECK(s.renderer->renderedIntoOutput());
                    CHECK(s.renderer->graphReused() == (i == 1));
                    CHECK(std::find(order.begin(), order.end(), "upscale") == order.end());
                    CHECK(std::find(order.begin(), order.end(), mode == rd::AntiAliasingMode::kFxaa ? "aa.fxaa" : "aa.smaa") !=
                          order.end());
                    const auto direct = s.image();
                    // Même image à un niveau près. Un pixel où FXAA hésite entre deux directions (égalité au dernier bit) peut basculer
                    // selon le format de la cible : un sur 6 400 avec llvmpipe, aucun sur un vrai GPU.
                    std::size_t apart = 0;
                    for (std::size_t p = 0; p < direct.size(); ++p)
                    {
                        apart += std::abs(direct[p] - copied[p]) > 1.5f / 255.0f ? 1u : 0u;
                    }
                    CHECK(apart <= 2);
                }
                s.gpu.expectNoValidationErrors();
            }
        }
    }

    TEST_CASE("G1491: with SmaaSettings::onOutput, SMAA corrects in place an output written by the effect before it; blends into the "
              "output itself when no shader can "
              "read it, or when an overlay is drawn in between")
    {
        // Superposition enregistrée avant le SMAA.
        struct Overlay final : rd::RenderFeature
        {
            std::string name() const override { return "test.overlay"; }
            bool leavesSceneColor() const noexcept override { return true; }
            core::Result<> declarePasses(rd::RenderGraphBuilder &builder) override
            {
                builder.graph()
                    .addPass(name(), rd::PassType::kRaster, [](rd::RenderPassContext &) -> core::Result<> { return {}; })
                    .writeColor(builder.resources().output, LoadOp::kLoad);
                return {};
            }
        };
        FOR_EACH_BACKEND(backend)
        {
            AaScene s(backend, {80, 80});
            REQUIRE(s.gpu.device);
            rd::Mesh triangle = s.mesh(slantedTriangle());
            REQUIRE(s.aa.select(rd::AntiAliasingMode::kSmaa).has_value());
            CHECK_FALSE(s.aa.smaa->refinesOutput()); // éteint par défaut
            s.aa.smaa->settings().onOutput = true;
            s.fx.tonemap->setEnabled(true);
            const auto passes = [&](const char *name) { return std::ranges::count(s.renderer->renderGraph().executionOrder(), name); };
            s.frame({&triangle});
            CHECK(passes("upscale") == 1);
            const auto copied = s.image();
            CHECK(countBetween(copied, 0.02f, 0.98f) >= 30); // contours lissés
            s.renderer->setRenderIntoOutput(true);
            for (int i = 0; i < 2; ++i)
            {
                s.frame({&triangle});
                CHECK(s.renderer->renderedIntoOutput());
                CHECK(s.renderer->graphReused() == (i == 1));
                CHECK(passes("upscale") == 0);
                CHECK(passes("post.tonemap") == 1);
                CHECK(passes("aa.smaa.copy") == 1); // les carrés corrigés
                CHECK(passes("aa.smaa") == 0);      // aucune passe plein écran vers la sortie
                CHECK(worstStep(s.image(), copied) <= 1);
            }
            s.fx.vignette->setEnabled(true); // pris par le tonemapping (G1442)
            s.frame({&triangle});
            CHECK(passes("aa.smaa.copy") == 1);
            s.fx.vignette->setEnabled(false);
            s.aa.fxaa->setEnabled(true); // entre les deux : c'est lui qui écrit la sortie
            s.frame({&triangle});
            CHECK(passes("aa.fxaa") == 1);
            CHECK(passes("aa.smaa.copy") == 1);
            CHECK(passes("upscale") == 0);
            s.aa.fxaa->setEnabled(false);

            // Sortie qu'aucun shader ne lit, puis superposition enregistrée avant le SMAA : il écrit la sortie d'après la scène (G1433).
            const auto blendsItself = [&]
            {
                s.frame({&triangle});
                CHECK(s.renderer->renderedIntoOutput());
                CHECK(passes("aa.smaa") == 1);
                CHECK(passes("aa.smaa.copy") == 0);
                CHECK(worstStep(s.image(), copied) <= 1);
            };
            TextureDesc desc;
            desc.format = Format::kRGBA8Unorm;
            desc.size = {80, 80, 1};
            desc.usage = TextureUsage::kRenderTarget | TextureUsage::kCopySrc;
            auto closed = s.gpu->createTexture(desc);
            REQUIRE(closed.has_value());
            const TextureHandle readable = std::exchange(s.out, *closed);
            blendsItself();
            s.gpu->destroy(std::exchange(s.out, readable));

            s.renderer->removeFeature(rd::SmaaFeature::kName);
            REQUIRE(s.renderer->addFeature(std::make_unique<Overlay>()).has_value());
            auto smaa = rd::SmaaFeature::create(s.context);
            REQUIRE(smaa.has_value());
            auto added = s.renderer->addFeature(std::move(*smaa));
            REQUIRE(added.has_value());
            s.aa.smaa = static_cast<rd::SmaaFeature *>(*added);
            s.aa.smaa->settings().onOutput = true;
            blendsItself();
            const auto order = s.renderer->renderGraph().executionOrder();
            CHECK(position(order, "aa.smaa") < position(order, "test.overlay")); // la superposition n'est pas lissée
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1492: TAA as the last effect writes the output with its history in one pass: same picture, no upscale pass (Vulkan)")
    {
        FOR_EACH_BACKEND(backend)
        {
            const auto run = [&](bool intoOutput, bool caching)
            {
                AaScene s(backend, {80, 80});
                REQUIRE(s.gpu.device);
                rd::Mesh triangle = s.mesh(slantedTriangle());
                REQUIRE(s.aa.select(rd::AntiAliasingMode::kTaa).has_value());
                s.renderer->setRenderIntoOutput(intoOutput);
                s.renderer->setRenderGraphCaching(caching);
                std::vector<std::vector<float>> images;
                for (int i = 0; i < 8; ++i)
                {
                    if (i == 5)
                    {
                        s.aa.taa->resetHistory(); // lu par la passe d'un graphe gardé
                    }
                    s.frame({&triangle});
                    s.gpu->waitIdle();
                    CHECK(s.renderer->graphReused() == (caching && i > 0)); // G1490
                    CHECK(s.aa.taa->historyValid());
                    images.push_back(s.image());
                }
                const bool direct = intoOutput && backend == Backend::kVulkan;
                const auto order = s.renderer->renderGraph().executionOrder();
                CHECK(s.renderer->renderedIntoOutput() == direct);
                CHECK((std::ranges::count(order, "upscale") == 0) == direct);
                CHECK(std::ranges::count(order, direct ? "aa.taa" : "aa.taa.resolve") == 1);
                s.gpu.expectNoValidationErrors();
                return images;
            };
            const auto copied = run(false, true);
            CHECK(countBetween(copied[4], 0.02f, 0.98f) >= 30); // contours lissés par l'historique
            CHECK(copied[5] != copied[4]);                      // remis à zéro
            CHECK(run(false, false) == copied);                 // G1490 : graphe gardé ou refait, mêmes images
            const auto direct = run(true, true);
            for (std::size_t i = 0; i < copied.size(); ++i)
            {
                CAPTURE(i);
                CHECK(worstStep(direct[i], copied[i]) <= 1);
            }
        }
    }

    TEST_CASE("G1434: SMAA limited to the tiles that hold an edge gives the same picture as blending the whole screen, edges on tile "
              "borders included")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kSize = 131; // pas un multiple de 32 : derniers carrés coupés
            Gpu gpu(backend, {kSize, kSize});
            REQUIRE(gpu.device);
            rd::ShaderLibrary library(*gpu.device);
            rd::PipelineCache pipelines(*gpu.device);
            auto context = rd::PostContext::create(*gpu.device, library, pipelines, shaderDir());
            REQUIRE(context.has_value());
            auto smaa = rd::SmaaFeature::create(*context);
            REQUIRE(smaa.has_value());
            // Escaliers dont les marches tombent sur les limites des carrés (31, 32, 33, 63, 64...), dans un seul coin de l'image et
            // dans toute l'image.
            for (const std::uint32_t reach : {40u, kSize})
            {
                CAPTURE(reach);
                std::vector<std::uint8_t> gray(std::size_t{kSize} * kSize, 40);
                for (std::uint32_t y = 0; y < reach; ++y)
                {
                    for (std::uint32_t x = 0; x < reach; ++x)
                    {
                        const std::uint32_t step = 31 + (y / 5) % 3; // 31, 32 ou 33
                        const bool vertical = x >= step && x < step + 32;
                        const bool horizontal = y >= 63 + (x / 7) % 3 && y < 96;
                        gray[std::size_t{y} * kSize + x] = vertical != horizontal ? 220 : 40;
                    }
                }
                const auto pixels = toRgba(gray);
                TextureDesc desc;
                desc.format = Format::kRGBA8Unorm;
                desc.size = {kSize, kSize, 1};
                desc.usage = TextureUsage::kSampled | TextureUsage::kRenderTarget | TextureUsage::kCopySrc | TextureUsage::kCopyDst;
                auto scene = gpu->createTexture(desc);
                REQUIRE(scene.has_value());
                REQUIRE(gpu->updateTexture(*scene, {}, std::as_bytes(std::span(pixels))).has_value());
                const TextureHandle out = gpu.target(Format::kRGBA8Unorm, {kSize, kSize}, "smaa.whole");
                // Tout l'écran : le même effet, dans la sortie. Avant l'autre, qui modifie la scène.
                rd::RenderGraph graph(*gpu.device);
                rd::RenderGraphBuilder::Resources res;
                res.sceneColor = graph.importTexture("scene.color", *scene, {.format = Format::kRGBA8Unorm, .size = {kSize, kSize}});
                res.output = graph.importTexture("output", out, {.format = Format::kRGBA8Unorm, .size = {kSize, kSize}});
                res.renderSize = res.outputSize = {kSize, kSize};
                auto present = graph.addPass("aa.smaa", rd::PassType::kRaster,
                                             [&](rd::RenderPassContext &ctx) { return (*smaa)->presentScene(ctx, Format::kRGBA8Unorm); });
                present.writeColor(res.output, LoadOp::kDontCare);
                rd::RenderGraphBuilder builder(graph, res, gpu->capabilities(), "scene");
                builder.setPresentPass(smaa->get(), present);
                REQUIRE((*smaa)->declarePasses(builder).has_value());
                gpu.run([&](CommandEncoder &e) { REQUIRE(graph.execute(e).has_value()); });
                const auto whole = readGray(gpu, out);
                runEffect(gpu, **smaa, *scene, {kSize, kSize});
                const auto tiled = readGray(gpu, *scene);
                CHECK(worstStep(tiled, whole) <= 1); // le mélange des carrés passe par une texture RGBA16F avant la scène RGBA8
                int changed = 0;
                for (std::size_t i = 0; i < tiled.size(); ++i)
                {
                    changed += std::abs(tiled[i] - static_cast<float>(gray[i]) / 255.0f) > 0.01f ? 1 : 0;
                }
                CHECK(changed > 20);
                gpu->destroy(*scene);
                gpu->destroy(out);
            }
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-19: TAA leaves no excessive ghosting behind a moving object")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kSize = 64;
            AaScene s(backend, {kSize, kSize});
            REQUIRE(s.gpu.device);
            rd::Mesh background = s.mesh(quad(0, 0, -5.0f, 50.0f, {0.5f, 0.5f, 0.5f}));
            rd::Mesh object = s.mesh(quad(0, 0, -2.0f, 0.25f, {1, 1, 1}));
            REQUIRE(s.aa.select(rd::AntiAliasingMode::kTaa).has_value());
            constexpr int kFrames = 16;
            constexpr float kStep = 0.08f; // ≈ 1,8 pixel par image à 2 unités de la caméra (champ de 70°, 64 pixels)
            auto place = [&](int i) { object.setPosition({-0.6f + kStep * static_cast<float>(i), 0.0f, 0.0f}); };
            for (int i = 0; i < kFrames; ++i)
            {
                place(i);
                s.frame({&background, &object});
            }
            const auto taa = s.image();
            // Référence : la même image sans anticrénelage (sans jitter).
            REQUIRE(s.aa.select(rd::AntiAliasingMode::kNone).has_value());
            place(kFrames - 1);
            s.frame({&background, &object});
            const auto reference = s.image();
            auto covered = [&](int x, int y)
            {
                for (int dy = -2; dy <= 2; ++dy)
                {
                    for (int dx = -2; dx <= 2; ++dx)
                    {
                        const int u = std::clamp(x + dx, 0, int(kSize) - 1);
                        const int v = std::clamp(y + dy, 0, int(kSize) - 1);
                        if (reference[static_cast<std::size_t>(v) * kSize + static_cast<std::size_t>(u)] > 0.55f)
                        {
                            return true;
                        }
                    }
                }
                return false;
            };
            int objectPixels = 0;
            int ghosts = 0;
            float worst = 0.0f;
            for (int y = 0; y < int(kSize); ++y)
            {
                for (int x = 0; x < int(kSize); ++x)
                {
                    const std::size_t i = static_cast<std::size_t>(y) * kSize + static_cast<std::size_t>(x);
                    objectPixels += reference[i] > 0.55f ? 1 : 0;
                    if (!covered(x, y))
                    {
                        const float delta = std::abs(taa[i] - reference[i]);
                        worst = std::max(worst, delta);
                        ghosts += delta > 0.1f ? 1 : 0;
                    }
                }
            }
            MESSAGE("TAA ghosting: ", ghosts, " pixels off by more than 0.1 (worst ", worst, "), object of ", objectPixels, " pixels");
            CHECK(objectPixels > 20);
            CHECK(ghosts <= kMaxGhostPixels);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-19: each AA mode runs with transparents and 2D layers (world and overlay) of a mixed scene")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kSize = 32;
            AaScene s(backend, {kSize, kSize}, true);
            REQUIRE(s.gpu.device);
            REQUIRE(s.transparents != nullptr);
            rd::Mesh wall = s.mesh(quad(0, 0, -4.0f, 1.5f, {0, 1, 0}));
            rd::Mesh glass = s.mesh(quad(0.5f, 0, -2.0f, 0.6f, {0, 0, 1}));
            const std::uint8_t texel[4] = {255, 255, 255, 255};
            rd::TextureInfo info;
            info.filter = rd::FilterMode::kNearest;
            auto white = rd::Texture::create(*s.gpu.device, info, std::as_bytes(std::span(texel)));
            REQUIRE(white.has_value());
            for (const rd::AntiAliasingMode mode :
                 {rd::AntiAliasingMode::kTaa, rd::AntiAliasingMode::kFxaa, rd::AntiAliasingMode::kSmaa, rd::AntiAliasingMode::kNone})
            {
                INFO("mode ", rd::toString(mode));
                REQUIRE(s.aa.select(mode).has_value());
                for (int i = 0; i < 3; ++i)
                {
                    s.gpu.run(
                        [&](CommandEncoder &e)
                        {
                            REQUIRE(s.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                            rd::Camera camera;
                            camera.setAspect(kSize, kSize);
                            REQUIRE(s.renderer->setCamera(camera).has_value());
                            REQUIRE(s.renderer->drawMesh(wall, camera).has_value());
                            auto submitted = s.transparents->submit(*s.renderer, glass, {.mode = rd::BlendMode::kBlend, .alpha = 0.5f});
                            INFO((submitted ? std::string() : submitted.error().message));
                            REQUIRE(submitted.has_value());
                            s.world->begin({});
                            auto material = s.world->renderer().material(*white, true);
                            REQUIRE(material.has_value());
                            rd::Sprite sprite;
                            sprite.material = *material;
                            sprite.size = {0.5f, 0.5f};
                            sprite.color = {1, 0, 0, 1};
                            REQUIRE(s.world->renderer().draw(sprite).has_value());
                            rd::Camera2D screen;
                            screen.setViewport(kSize, kSize);
                            screen.setCenter({kSize * 0.5f, kSize * 0.5f});
                            s.overlay->begin(screen);
                            s.overlay->renderer().rect({0, 0}, {4, 4}, {1, 1, 1, 1});
                            auto ended = s.renderer->endFrame({s.out, Format::kRGBA8Unorm, s.size});
                            INFO((ended ? std::string() : ended.error().message));
                            REQUIRE(ended.has_value());
                        });
                }
                const auto order = s.renderer->renderGraph().executionOrder();
                CHECK(std::find(order.begin(), order.end(), "transparents") != order.end());
                CHECK(std::find(order.begin(), order.end(), "aa.mix.world") != order.end());
                REQUIRE(std::find(order.begin(), order.end(), "aa.mix.overlay") != order.end());
                if (mode != rd::AntiAliasingMode::kNone)
                {
                    const char *lastAaPass = mode == rd::AntiAliasingMode::kTaa    ? "aa.taa.resolve"
                                             : mode == rd::AntiAliasingMode::kFxaa ? "aa.fxaa.copy"
                                                                                   : "aa.smaa.copy";
                    REQUIRE(std::find(order.begin(), order.end(), lastAaPass) != order.end());
                    CHECK(position(order, lastAaPass) <
                          position(order, "aa.mix.overlay")); // la 2D en superposition vient après l'anticrénelage
                }
                if (mode == rd::AntiAliasingMode::kTaa)
                {
                    CHECK(position(order, "transparents") < position(order, "aa.taa.resolve"));
                    CHECK(position(order, "aa.mix.world") < position(order, "aa.taa.resolve"));
                    CHECK(s.aa.taa->historyValid());
                }
                CHECK(s.gpu->validationErrorCount() == 0);
            }
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-19 (M10 bis L6): SMAA diagonal detection: a 40 degree edge is closer to a supersampled reference, a 45 degree edge has "
              "a softer gradient")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kSize = 64;
            Gpu gpu(backend, {kSize, kSize});
            REQUIRE(gpu.device);
            rd::ShaderLibrary library(*gpu.device);
            rd::PipelineCache pipelines(*gpu.device);
            auto context = rd::PostContext::create(*gpu.device, library, pipelines, shaderDir());
            REQUIRE(context.has_value());
            auto smaa = rd::SmaaFeature::create(*context);
            REQUIRE(smaa.has_value());
            rd::SmaaFeature &effect = **smaa;
            for (const float degrees : {40.0f, 50.0f, 45.0f, 135.0f})
            {
                float errorBefore = 0.0f;
                float errorAfter = 0.0f;
                float stepBefore = 0.0f;
                float stepAfter = 0.0f;
                for (const float offset : {0.13f, 0.38f, 0.63f, 0.88f})
                {
                    const HalfPlane plane = halfPlane(kSize, degrees, offset);
                    effect.settings() = smaaBeforeL6();
                    const auto before = applyEffect(gpu, effect, plane.aliased, kSize);
                    effect.settings() = {};
                    const auto after = applyEffect(gpu, effect, plane.aliased, kSize);
                    errorBefore += edgeError(before, plane.reference, kSize) / 4.0f;
                    errorAfter += edgeError(after, plane.reference, kSize) / 4.0f;
                    stepBefore += meanLargestStep(before, kSize) / 4.0f;
                    stepAfter += meanLargestStep(after, kSize) / 4.0f;
                }
                MESSAGE(std::string(tests::backendName(backend)), " edge at ", degrees, " deg: mean error to the 8x8 reference ",
                        errorBefore, " before L6, ", errorAfter, " after; largest step along a row ", stepBefore, " before, ", stepAfter,
                        " after");
                if (degrees == 45.0f || degrees == 135.0f)
                {
                    // Ligne « nulle » de la référence (AreaTex, forme 0) : moyenne des deux droites possibles, 25 % de mélange au lieu
                    // de 12,5 % : le dégradé est plus doux (saut de 0,5 au lieu de 0,75 entre deux pixels).
                    CHECK(stepAfter < stepBefore - 0.2f);
                }
                else
                {
                    CHECK(errorAfter < errorBefore * 0.5f); // marches de 1 et 2 pixels lues comme une seule droite
                }
            }
            smaa->reset();
            context->reset();
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-19 (M10 bis L6): SMAA corner rounding keeps the corners of an axis-aligned square")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kSize = 32;
            Gpu gpu(backend, {kSize, kSize});
            REQUIRE(gpu.device);
            rd::ShaderLibrary library(*gpu.device);
            rd::PipelineCache pipelines(*gpu.device);
            auto context = rd::PostContext::create(*gpu.device, library, pipelines, shaderDir());
            REQUIRE(context.has_value());
            auto smaa = rd::SmaaFeature::create(*context);
            REQUIRE(smaa.has_value());
            std::vector<float> square(kSize * kSize, 0.0f);
            for (std::uint32_t y = 8; y < 24; ++y)
            {
                for (std::uint32_t x = 8; x < 24; ++x)
                {
                    square[y * kSize + x] = 1.0f;
                }
            }
            auto change = [&](const std::vector<float> &image)
            {
                float sum = 0.0f;
                for (std::size_t i = 0; i < image.size(); ++i)
                {
                    sum += std::abs(image[i] - square[i]);
                }
                return sum;
            };
            (*smaa)->settings() = smaaBeforeL6();
            const float before = change(applyEffect(gpu, **smaa, square, kSize));
            (*smaa)->settings() = {};
            const auto after = applyEffect(gpu, **smaa, square, kSize);
            MESSAGE(std::string(tests::backendName(backend)), ": square changed by ", before, " before L6, ", change(after),
                    " with corner rounding 25");
            CHECK(change(after) < before * 0.4f);
            CHECK(after[8 * kSize + 8] > 0.8f); // le coin reste presque blanc
            CHECK(after[2 * kSize + 2] == 0.0f);
            CHECK(after[16 * kSize + 16] == 1.0f);
            smaa->reset();
            context->reset();
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-19 (M10 bis L6): SMAA predicated threshold: a weak edge is kept on a depth edge, ignored on a flat surface; SMAA off "
              "changes nothing")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kSize = 48;
            AaScene s(backend, {kSize, kSize});
            REQUIRE(s.gpu.device);
            constexpr float kBack = 0.5f;
            constexpr float kFront = 0.64f; // contraste 0,14 : au-dessus du seuil 0,1, sous 2 × 0,1 (prédiqué hors contour de profondeur)
            rd::Mesh background = s.mesh(quad(0, 0, -3.0f, 10.0f, {kBack, kBack, kBack}));
            rd::Mesh near = s.mesh(slantedTriangle(1.0f, {kFront, kFront, kFront}));
            rd::Mesh flat = s.mesh(slantedTriangle(2.99f, {kFront, kFront, kFront})); // 0,3 % devant le fond : pas de contour de profondeur
            auto intermediate = [&](const std::vector<float> &image)
            {
                const float lo = std::min(image[2 * kSize + 2], image[24 * kSize + 22]);
                const float hi = std::max(image[2 * kSize + 2], image[24 * kSize + 22]);
                REQUIRE(hi - lo > 0.1f);
                return countBetween(image, lo + 0.01f, hi - 0.01f);
            };
            s.renderer->setDepthAsTextureEnabled(true);
            s.frame({&background, &near});
            const auto none = s.image();
            CHECK(intermediate(none) == 0);

            REQUIRE(s.aa.select(rd::AntiAliasingMode::kSmaa).has_value());
            s.frame({&background, &near});
            const int nearPlain = intermediate(s.image());
            s.frame({&background, &flat});
            const int flatPlain = intermediate(s.image());
            CHECK_FALSE(s.aa.smaa->lastFramePredicated());

            s.aa.smaa->settings().predication = true;
            s.frame({&background, &near});
            CHECK(s.aa.smaa->lastFramePredicated());
            const int nearPredicated = intermediate(s.image());
            s.frame({&background, &flat});
            const int flatPredicated = intermediate(s.image());
            MESSAGE(std::string(tests::backendName(backend)), ": intermediate pixels, depth edge ", nearPlain, " -> ", nearPredicated,
                    " predicated; flat ", flatPlain, " -> ", flatPredicated);
            CHECK(nearPlain > 10);
            CHECK(flatPlain > 10);
            CHECK(nearPredicated > 10);
            CHECK(flatPredicated == 0);

            // Profondeur non échantillonnable : seuil simple, sans erreur.
            s.renderer->setDepthAsTextureEnabled(false);
            s.frame({&background, &flat});
            CHECK_FALSE(s.aa.smaa->lastFramePredicated());
            CHECK(intermediate(s.image()) == flatPlain);

            // SMAA éteint : exactement l'image sans anticrénelage.
            REQUIRE(s.aa.select(rd::AntiAliasingMode::kNone).has_value());
            s.renderer->setDepthAsTextureEnabled(true);
            s.frame({&background, &near});
            CHECK(s.image() == none);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-19 (M10 bis L6): SMAA cost on a 1080x1080 image full of edges, before and after L6 (GPU timestamps, indicative)")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kSize = 1080; // carré 1080 × 1080 : ~1,17 Mpx (56 % de 1920 × 1080, rapporté ci-dessous)
            Gpu gpu(backend, {64, 64});
            REQUIRE(gpu.device);
            if (!gpu->capabilities().timestampQueries)
            {
                MESSAGE("Skipped: no timestamp queries on ", tests::backendName(backend));
                continue;
            }
            rd::ShaderLibrary library(*gpu.device);
            rd::PipelineCache pipelines(*gpu.device);
            auto context = rd::PostContext::create(*gpu.device, library, pipelines, shaderDir());
            REQUIRE(context.has_value());
            auto smaa = rd::SmaaFeature::create(*context);
            REQUIRE(smaa.has_value());
            // Soleil de 96 rayons alternés et anneaux : des contours dans toutes les directions.
            std::vector<float> image(std::size_t{kSize} * kSize);
            for (std::uint32_t y = 0; y < kSize; ++y)
            {
                for (std::uint32_t x = 0; x < kSize; ++x)
                {
                    const float dx = static_cast<float>(x) - kSize * 0.5f;
                    const float dy = static_cast<float>(y) - kSize * 0.5f;
                    const int ray = static_cast<int>(std::floor((std::atan2(dy, dx) + 3.14159265f) / (2.0f * 3.14159265f) * 96.0f));
                    const int ring = static_cast<int>(std::sqrt(dx * dx + dy * dy) / 40.0f);
                    image[std::size_t{y} * kSize + x] = ((ray + ring) % 2) != 0 ? 0.9f : 0.1f;
                }
            }
            auto measure = [&](const rd::SmaaSettings &settings)
            {
                (*smaa)->settings() = settings;
                double best = 1.0e9;
                for (int i = 0; i < 3; ++i)
                {
                    rd::GpuTimer timer(*gpu.device, "smaa");
                    (void)applyEffect(gpu, **smaa, image, kSize, &timer);
                    gpu->waitIdle();
                    const auto elapsed = timer.elapsed();
                    REQUIRE(elapsed.has_value());
                    best = std::min(best, std::chrono::duration<double, std::milli>(*elapsed).count());
                }
                return best;
            };
            const double before = measure(smaaBeforeL6());
            const double after = measure({});
            MESSAGE(std::string(tests::backendName(backend)), ": SMAA (edges + weights + blend + copy) on ", kSize, "x", kSize, ": ",
                    before, " ms before L6, ", after, " ms after (x 1.78 for 1920x1080, indicative)");
            CHECK(after >= 0.0);
            smaa->reset();
            context->reset();
            gpu.expectNoValidationErrors();
        }
    }
}
