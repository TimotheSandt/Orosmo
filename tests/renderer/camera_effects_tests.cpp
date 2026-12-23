// REN-20a (M10 bis L2) : profondeur de champ et flou de mouvement.
// Suite CPU « renderer/camera-effects » : cercle de confusion comparé à la lentille mince (dérivée de l'équation des lentilles),
// focale déduite du champ de vision, vecteur de flou, TileMax et NeighborMax sur des données synthétiques.
// Suite GPU « renderer/camera-effects/gpu », sur chaque backend, validation à 0 :
//   - ordre dans le graphe : TAA → profondeur de champ → flou de mouvement → bloom → tonemapping ;
//   - éteints : image identique au pixel près à celle d'un renderer sans les effets ;
//   - un plan au point reste net (gradient conservé), un plan lointain devient flou ;
//   - le premier plan flou déborde sur le fond net ;
//   - caméra et scène fixes : image identique avec ou sans flou de mouvement ;
//   - un objet qui bouge laisse une traînée de longueur vitesse × shutter, à un pixel près ;
//   - coût de chaque effet (minuteries GPU) sur une scène de 960 × 540, images avant/après (OROSMO_TEST_DUMP=<dossier>).
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/core/profiler.hpp>
#include <orosmo/renderer/antialiasing.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/camera_effects.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/post_effects.hpp>
#include <orosmo/renderer/scene_renderer.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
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

// Champ de vision vertical (degrés) d'un objectif de `focalMm` sur un capteur de 24 mm : la focale déduite vaut alors `focalMm`.
float fovForFocal(float focalMm) { return glm::degrees(2.0f * std::atan(12.0f / focalMm)); }

// Diamètre du cercle de confusion par l'équation des lentilles minces, indépendamment de la formule fermée de l'effet : image d'un
// point à z derrière la lentille en v(z) = 1 / (1/f − 1/z) ; capteur en v(S) ; les rayons d'une pupille de diamètre A = f / N
// convergent en v(z) et couvrent sur le capteur A · (v(S) − v(z)) / v(z) (positif derrière la mise au point).
double lensEquationCoc(double zM, double sM, double n, double fMm)
{
    const double z = zM * 1000.0;
    const double s = sM * 1000.0;
    const double vz = 1.0 / (1.0 / fMm - 1.0 / z);
    const double vs = 1.0 / (1.0 / fMm - 1.0 / s);
    return (fMm / n) * (vs - vz) / vz;
}

// Quadrilatère dans le plan z, de (x0, y0) à (x1, y1), couleurs par sommet (bas gauche, bas droit, haut droit, haut gauche).
void addQuad(rd::MeshData &d, float x0, float y0, float x1, float y1, float z, const glm::vec3 (&colors)[4])
{
    const auto base = static_cast<std::uint32_t>(d.vertices.size() / 9);
    const float xs[4] = {x0, x1, x1, x0};
    const float ys[4] = {y0, y0, y1, y1};
    for (int i = 0; i < 4; ++i)
    {
        d.vertices.insert(d.vertices.end(), {xs[i], ys[i], z, 0.0f, 0.0f, 1.0f, colors[i].r, colors[i].g, colors[i].b});
    }
    d.indices.insert(d.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
}

rd::MeshData quad(float x0, float y0, float x1, float y1, float z, const glm::vec3 &color, const char *name)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = name;
    addQuad(d, x0, y0, x1, y1, z, {color, color, color, color});
    return d;
}

// Dégradé horizontal du noir (x0) au blanc (x1).
rd::MeshData gradient(float x0, float y0, float x1, float y1, float z)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = "camfx.gradient";
    const glm::vec3 black(0.0f);
    const glm::vec3 white(1.0f);
    addQuad(d, x0, y0, x1, y1, z, {black, white, white, black});
    return d;
}

// Damier vertical de `cell` de côté, dans le plan z.
rd::MeshData checker(float x0, float y0, float x1, float y1, float z, float cell, const glm::vec3 &a, const glm::vec3 &b)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = "camfx.checker";
    int row = 0;
    for (float y = y0; y < y1; y += cell, ++row)
    {
        int column = 0;
        for (float x = x0; x < x1; x += cell, ++column)
        {
            const glm::vec3 &c = ((row + column) & 1) != 0 ? a : b;
            addQuad(d, x, y, std::min(x + cell, x1), std::min(y + cell, y1), z, {c, c, c, c});
        }
    }
    return d;
}

// Damier horizontal (sol, normale +Y) de `cell` de côté, en y = 0.
rd::MeshData floorChecker(float x0, float x1, float z0, float z1, float cell, const glm::vec3 &a, const glm::vec3 &b)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = "camfx.floor";
    int row = 0;
    for (float z = z0; z < z1; z += cell, ++row)
    {
        int column = 0;
        for (float x = x0; x < x1; x += cell, ++column)
        {
            const glm::vec3 &c = ((row + column) & 1) != 0 ? a : b;
            const auto base = static_cast<std::uint32_t>(d.vertices.size() / 9);
            const float xs[4] = {x, x, x + cell, x + cell};
            const float zs[4] = {z, z + cell, z + cell, z};
            for (int i = 0; i < 4; ++i)
            {
                d.vertices.insert(d.vertices.end(), {xs[i], 0.0f, zs[i], 0.0f, 1.0f, 0.0f, c.r, c.g, c.b});
            }
            d.indices.insert(d.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
    }
    return d;
}

// Boîte de demi-côtés `half` centrée en `center`, une couleur.
rd::MeshData box(const glm::vec3 &center, const glm::vec3 &half, const glm::vec3 &color, const char *name)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = name;
    const glm::vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int a = 0; a < 3; ++a)
    {
        for (const float sign : {-1.0f, 1.0f})
        {
            const glm::vec3 n = axes[a] * sign;
            const glm::vec3 u = axes[(a + 1) % 3];
            const glm::vec3 v = axes[(a + 2) % 3] * sign;
            const auto base = static_cast<std::uint32_t>(d.vertices.size() / 9);
            for (const glm::vec2 c : {glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1)})
            {
                const glm::vec3 p = center + (n + u * c.x + v * c.y) * half;
                d.vertices.insert(d.vertices.end(), {p.x, p.y, p.z, n.x, n.y, n.z, color.r, color.g, color.b});
            }
            d.indices.insert(d.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
    }
    return d;
}

// Placé juste après le TAA, note si ce qui le suit laisserait la couleur de scène à un effet qui la garde (G1430).
struct HandOffProbe final : rd::RenderFeature
{
    std::string name() const override { return "test.hand-off"; }
    bool leavesSceneColor() const noexcept override { return !blocks; }
    std::optional<std::uint64_t> passSignature() const override { return 0; }
    core::Result<> declarePasses(rd::RenderGraphBuilder &builder) override
    {
        allowed = builder.sceneColorHandOffAllowed();
        handedOff = builder.sceneColorHandedOff();
        return {};
    }
    bool allowed = false;
    bool handedOff = false; // la couleur de scène est l'historique du TAA
    bool blocks = false; // dit écrire la scène (n'écrit rien) : l'effet d'avant garde sa copie
};

struct Options
{
    bool effects = true;     // enregistre la profondeur de champ et le flou de mouvement
    bool chain = false;      // TAA avant, post-traitements après (ordre du graphe)
    bool ambientOnly = true; // lumière ambiante 1 : couleur affichée = couleur des sommets
    bool probe = false;      // HandOffProbe entre le TAA et les effets de caméra
};

// SceneRenderer + effets de caméra (éteints), sortie RGBA8.
struct CamScene
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    std::shared_ptr<rd::PostContext> context;
    std::unique_ptr<rd::LightManager> lights;
    rd::CameraEffects fx;
    rd::PostEffects post;
    rd::TaaFeature *taa = nullptr;
    HandOffProbe *probe = nullptr;
    std::shared_ptr<rd::ShaderProgram> program;
    rd::Camera camera;
    Extent2D size;
    TextureHandle out;
    std::optional<Format> sceneFormat; // vide : celui que demande la chaîne d'effets

    CamScene(Backend backend, Extent2D extent, Options options = {}) : gpu(backend, extent), size(extent)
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
        if (options.chain)
        {
            auto t = rd::addTemporalAntiAliasing(*renderer, context);
            REQUIRE(t.has_value());
            taa = *t;
        }
        if (options.probe)
        {
            auto added = renderer->addFeature(std::make_unique<HandOffProbe>());
            REQUIRE(added.has_value());
            probe = static_cast<HandOffProbe *>(*added);
        }
        if (options.effects)
        {
            auto added = rd::addCameraEffects(*renderer, context);
            INFO((added ? std::string() : added.error().message));
            REQUIRE(added.has_value());
            fx = *added;
            REQUIRE(fx.depthOfField != nullptr);
            REQUIRE(fx.motionBlur != nullptr);
            CHECK_FALSE(fx.depthOfField->enabled());
            CHECK_FALSE(fx.motionBlur->enabled());
        }
        if (options.chain)
        {
            auto p = rd::addPostEffects(*renderer, *gpu.device, *library, *pipelines, shaderDir());
            REQUIRE(p.has_value());
            post = *p;
        }
        auto l = rd::LightManager::create(*gpu.device);
        REQUIRE(l.has_value());
        lights = std::make_unique<rd::LightManager>(std::move(*l));
        if (options.ambientOnly)
        {
            lights->setAmbientLight({1, 1, 1}, 1.0f);
        }
        else
        {
            lights->setAmbientLight({0.55f, 0.6f, 0.7f}, 0.45f);
            lights->addLight(rd::directionalLight(glm::normalize(glm::vec3(0.4f, 1.0f, 0.6f)), {1.0f, 0.95f, 0.85f}, 0.9f));
        }
        REQUIRE(lights->upload().has_value());
        renderer->setLights(lights.get());
        auto p = library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", renderer->aovShaderDefines());
        INFO((p ? std::string() : p.error().message));
        REQUIRE(p.has_value());
        program = *p;
        out = gpu.target(Format::kRGBA8Unorm, size, "camfx.output");
        camera.setAspect(size.width, size.height);
    }
    ~CamScene()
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

    void frame(std::initializer_list<rd::Mesh *> meshes, rd::ProfilerGpuTimerFactory *timers = nullptr)
    {
        REQUIRE((sceneFormat ? renderer->setSceneColorFormat(*sceneFormat) : post.sync(*renderer)).has_value());
        gpu.run(
            [&](CommandEncoder &e)
            {
                if (timers != nullptr)
                {
                    timers->setEncoder(&e);
                }
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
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
                if (timers != nullptr)
                {
                    timers->setEncoder(nullptr);
                }
            });
    }

    rd::Image image()
    {
        auto img = rd::readImage(*gpu.device, out);
        REQUIRE(img.has_value());
        return std::move(*img);
    }
};

// Valeur (0 à 1) du canal vert d'un pixel.
float green(const rd::Image &image, int x, int y)
{
    return static_cast<float>(image.rgba[(static_cast<std::size_t>(y) * image.width + static_cast<std::size_t>(x)) * 4 + 1]) / 255.0f;
}

int largestDifference(const rd::Image &a, const rd::Image &b, int x0, int y0, int x1, int y1)
{
    int largest = 0;
    for (int y = y0; y < y1; ++y)
    {
        for (int x = x0; x < x1; ++x)
        {
            for (int c = 0; c < 3; ++c)
            {
                const std::size_t i =
                    (static_cast<std::size_t>(y) * a.width + static_cast<std::size_t>(x)) * 4 + static_cast<std::size_t>(c);
                largest = std::max(largest, std::abs(int(a.rgba[i]) - int(b.rgba[i])));
            }
        }
    }
    return largest;
}

// Écart moyen à la moyenne (canal vert) d'une région : mesure du contraste.
float contrast(const rd::Image &image, int x0, int y0, int x1, int y1)
{
    double sum = 0.0;
    int count = 0;
    for (int y = y0; y < y1; ++y)
    {
        for (int x = x0; x < x1; ++x)
        {
            sum += green(image, x, y);
            ++count;
        }
    }
    const double mean = sum / count;
    double deviation = 0.0;
    for (int y = y0; y < y1; ++y)
    {
        for (int x = x0; x < x1; ++x)
        {
            deviation += std::abs(green(image, x, y) - mean);
        }
    }
    return static_cast<float>(deviation / count);
}

// Débogage et journal : OROSMO_TEST_DUMP=<dossier> écrit les images comparées.
void dump(const rd::Image &image, const std::string &name)
{
    if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
    {
        (void)rd::savePng(image, fs::path(folder) / (name + ".png"));
    }
}

double milliseconds(std::chrono::nanoseconds t) { return std::chrono::duration<double, std::milli>(t).count(); }

} // namespace

TEST_SUITE("renderer/camera-effects")
{
    TEST_CASE("REN-20a: the circle of confusion follows the thin lens equation")
    {
        for (const float f : {35.0f, 50.0f, 85.0f})
        {
            for (const float n : {1.4f, 2.8f, 8.0f})
            {
                for (const float s : {1.5f, 4.0f, 10.0f})
                {
                    for (const float z : {0.5f, 1.0f, 2.0f, 4.0f, 9.0f, 30.0f, 1000.0f})
                    {
                        const double expected = lensEquationCoc(z, s, n, f);
                        const float got = rd::thinLensCocDiameter(z, s, n, f);
                        INFO("f ", f, " N ", n, " S ", s, " z ", z);
                        CHECK(got == doctest::Approx(expected).epsilon(1e-4).scale(1e-6));
                        CHECK((z < s ? got < 0.0f : (z > s ? got > 0.0f : got == 0.0f))); // négatif devant, positif derrière
                    }
                }
            }
        }
        CHECK(rd::thinLensCocDiameter(3.0f, 3.0f, 2.0f, 50.0f) == 0.0f); // au point
    }

    TEST_CASE("REN-20a: CoC in pixels: sensor scale, focal length from the field of view, clamp")
    {
        rd::DepthOfFieldSettings s;
        s.focusDistance = 2.0f;
        s.aperture = 1.4f;
        s.maxCocRadius = 64.0f;
        rd::Camera camera;
        camera.setFovDegrees(fovForFocal(85.0f));
        const float projY = camera.projectionMatrix()[1][1];
        CHECK(rd::focalLengthFromProjection(projY, 24.0f) == doctest::Approx(85.0f).epsilon(1e-4));
        const float height = 540.0f;
        const rd::DofCoc coc = rd::depthOfFieldCoc(s, projY, height);
        CHECK(coc.focalLength == doctest::Approx(85.0f).epsilon(1e-4));
        for (const float z : {0.8f, 1.5f, 2.0f, 3.0f, 10.0f, 100.0f})
        {
            const double expected = 0.5 * lensEquationCoc(z, 2.0, 1.4, 85.0) / 24.0 * height; // rayon en pixels
            INFO("z ", z);
            CHECK(rd::dofCocRadius(coc, z) == doctest::Approx(std::clamp(expected, -64.0, 64.0)).epsilon(1e-3).scale(1e-3));
        }
        // Focale explicite : elle l'emporte sur le champ de vision ; capteur plus petit, flou plus grand en pixels.
        s.focalLength = 50.0f;
        CHECK(rd::depthOfFieldCoc(s, projY, height).focalLength == 50.0f);
        s.focalLength = 0.0f;
        s.sensorHeight = 12.0f;
        const rd::DofCoc small = rd::depthOfFieldCoc(s, projY, height);
        CHECK(small.focalLength == doctest::Approx(42.5f).epsilon(1e-4));
        // Borne du rayon.
        s.sensorHeight = 24.0f;
        s.maxCocRadius = 4.0f;
        const rd::DofCoc clamped = rd::depthOfFieldCoc(s, projY, height);
        CHECK(rd::dofCocRadius(clamped, 1000.0f) == 4.0f);
        CHECK(rd::dofCocRadius(clamped, 0.5f) == -4.0f);
        CHECK(rd::dofCocRadius(clamped, 2.0f) == doctest::Approx(0.0f).scale(1e-4));
    }

    TEST_CASE("REN-20a: motion blur vector, tile size, TileMax and NeighborMax on synthetic data")
    {
        rd::MotionBlurSettings s; // shutter 0,5, 32 pixels au plus
        // Mouvement de (0,1 ; 0,05) en NDC / 2 sur 200 × 100 : 20 pixels à droite, 5 pixels vers le haut de l'image.
        const glm::vec2 v = rd::motionBlurVector({0.1f, 0.05f}, 200.0f, 100.0f, s);
        CHECK(v.x == doctest::Approx(10.0f));
        CHECK(v.y == doctest::Approx(-2.5f));
        const glm::vec2 fast = rd::motionBlurVector({1.0f, 0.0f}, 200.0f, 100.0f, s);
        CHECK(glm::length(fast) == doctest::Approx(32.0f)); // borné à maxBlurPixels
        CHECK(rd::motionBlurTileSize(s) == 16u);
        s.maxBlurPixels = 7.0f;
        CHECK(rd::motionBlurTileSize(s) == 4u);
        s.shutter = 0.0f;
        CHECK(rd::motionBlurVector({0.3f, 0.2f}, 200.0f, 100.0f, s) == glm::vec2(0.0f));

        // 10 × 7 pixels, tuiles de 4 : 3 × 2 tuiles (la dernière colonne et la dernière ligne sont partielles).
        constexpr std::uint32_t kW = 10;
        constexpr std::uint32_t kH = 7;
        std::vector<glm::vec2> field(kW * kH, glm::vec2(0.0f));
        auto at = [&](std::uint32_t x, std::uint32_t y) -> glm::vec2 & { return field[y * kW + x]; };
        at(1, 1) = {1.0f, 0.0f};
        at(2, 3) = {0.0f, -2.0f}; // le plus long de la tuile (0, 0)
        at(9, 6) = {3.0f, 4.0f};  // tuile partielle (2, 1)
        at(5, 0) = {0.5f, 0.5f};
        at(6, 2) = {-0.5f, -0.5f}; // même longueur : le premier dans l'ordre des lignes reste
        const auto tiles = rd::motionBlurTileMax(field, kW, kH, 4);
        REQUIRE(tiles.size() == 6u);
        CHECK(tiles[0] == glm::vec2(0.0f, -2.0f));
        CHECK(tiles[1] == glm::vec2(0.5f, 0.5f));
        CHECK(tiles[2] == glm::vec2(0.0f));
        CHECK(tiles[3] == glm::vec2(0.0f));
        CHECK(tiles[4] == glm::vec2(0.0f));
        CHECK(tiles[5] == glm::vec2(3.0f, 4.0f));
        const auto neighbors = rd::motionBlurNeighborMax(tiles, 3, 2);
        REQUIRE(neighbors.size() == 6u);
        for (const glm::vec2 &n : {neighbors[1], neighbors[2], neighbors[4], neighbors[5]})
        {
            CHECK(n == glm::vec2(3.0f, 4.0f)); // voisines de la tuile (2, 1)
        }
        CHECK(neighbors[0] == glm::vec2(0.0f, -2.0f)); // la tuile (2, 1) n'est pas voisine de (0, 0)
        CHECK(neighbors[3] == glm::vec2(0.0f, -2.0f));
    }
}

TEST_SUITE("renderer/camera-effects/gpu")
{
    TEST_CASE("G1430: the TAA hands its history over when what follows only reads the scene then replaces it: not with a motion blur "
              "composited in place, effects applied by the tonemapping pass do not count; a depth of field replaces it (G1493)")
    {
        FOR_EACH_BACKEND(backend)
        {
            CamScene s(backend, {64, 64}, {.chain = true, .probe = true});
            REQUIRE(s.gpu.device);
            REQUIRE(s.probe != nullptr);
            s.taa->setEnabled(true);
            s.post.bloom->setEnabled(true);
            s.post.tonemap->setEnabled(true);
            const auto allowed = [&]
            {
                s.frame({});
                const auto order = s.renderer->renderGraph().executionOrder();
                CHECK(std::find(order.begin(), order.end(), "aa.taa.copy") == order.end()); // jamais de passe de copie sur une scène HDR
                CHECK(s.taa->historyValid());
                return s.probe->allowed;
            };
            CHECK(allowed());
            s.post.colorGrading->setEnabled(true);
            s.post.vignette->setEnabled(true); // les deux dans la passe du tonemapping (G1442)
            CHECK(allowed());
            const auto order = s.renderer->renderGraph().executionOrder();
            CHECK(std::find(order.begin(), order.end(), "post.vignette") == order.end());

            s.fx.depthOfField->setEnabled(true); // composée dans la couleur de rechange (G1493), pas sur place (G1441)
            CHECK(allowed());
            CHECK((s.fx.depthOfField->sceneColorUse(false) == rd::SceneColorUse::kModifiesOrReplaces));
            s.camera.setOrthographic(4.0f); // pas de lentille, donc aucune passe : c'est l'effet d'après qui compte
            CHECK(allowed());
            CHECK((s.fx.depthOfField->sceneColorUse(false) == rd::SceneColorUse::kNone));
            s.camera = {};
            s.camera.setAspect(64, 64);
            s.fx.depthOfField->setEnabled(false);

            s.fx.motionBlur->setEnabled(true);
            allowed();
            CHECK_FALSE(allowed()); // caméra immobile : carrés remis dans la scène (G1444)
            s.camera.setPosition({0.1f, 0.0f, 0.0f});
            CHECK(allowed()); // caméra qui bouge : image remplacée
            CHECK_FALSE(allowed());
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20a: graph order TAA -> depth of field -> motion blur -> bloom -> tonemapping; disabled effects add no pass")
    {
        FOR_EACH_BACKEND(backend)
        {
            CamScene s(backend, {32, 32}, {.chain = true});
            REQUIRE(s.gpu.device);
            REQUIRE(s.taa != nullptr);
            CHECK(s.renderer->depthAsTextureEnabled());
            s.frame({});
            for (const std::string &pass : s.renderer->renderGraph().executionOrder())
            {
                CHECK_FALSE(pass.starts_with("post.dof"));
                CHECK_FALSE(pass.starts_with("post.motion-blur"));
            }
            s.taa->setEnabled(true);
            s.fx.depthOfField->setEnabled(true);
            s.fx.motionBlur->setEnabled(true);
            s.post.bloom->setEnabled(true);
            s.post.tonemap->setEnabled(true);
            s.frame({});
            s.frame({});
            const auto order = s.renderer->renderGraph().executionOrder();
            const char *chain[] = {"scene",
                                   "aa.taa.resolve",
                                   "post.dof.setup",
                                   "post.dof.tiles-x",
                                   "post.dof.tiles",
                                   "post.dof.dilate",
                                   "post.dof.gather",
                                   "post.dof.composite",
                                   "post.motion-blur.tiles-x",
                                   "post.motion-blur.tiles",
                                   "post.motion-blur.neighbor",
                                   "post.motion-blur.reconstruct",
                                   "post.bloom.down0",
                                   "post.tonemap",
                                   "upscale"};
            auto position = [&](const char *name) { return std::distance(order.begin(), std::find(order.begin(), order.end(), name)); };
            for (const char *name : chain)
            {
                INFO(name);
                REQUIRE(std::find(order.begin(), order.end(), name) != order.end());
            }
            for (std::size_t i = 0; i + 1 < std::size(chain); ++i)
            {
                INFO(chain[i], " < ", chain[i + 1]);
                CHECK(position(chain[i]) < position(chain[i + 1]));
            }
            CHECK(s.renderer->renderGraph().culledPasses().empty());
            s.fx.disableAll();
            CHECK_FALSE(s.fx.depthOfField->enabled());
            CHECK_FALSE(s.fx.motionBlur->enabled());
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20a: disabled camera effects leave the image identical to the pixel")
    {
        FOR_EACH_BACKEND(backend)
        {
            const Extent2D size{96, 64};
            rd::Image reference;
            {
                CamScene plain(backend, size, {.effects = false});
                REQUIRE(plain.gpu.device);
                rd::Mesh far = plain.mesh(checker(-4, -3, 4, 3, -12.0f, 0.4f, {0.9f, 0.2f, 0.1f}, {0.1f, 0.3f, 0.8f}));
                rd::Mesh near = plain.mesh(gradient(-0.6f, -0.3f, 0.2f, 0.4f, -1.5f));
                plain.frame({&far, &near});
                plain.frame({&far, &near});
                reference = plain.image();
                plain.gpu.expectNoValidationErrors();
            }
            CamScene s(backend, size);
            REQUIRE(s.gpu.device);
            rd::Mesh far = s.mesh(checker(-4, -3, 4, 3, -12.0f, 0.4f, {0.9f, 0.2f, 0.1f}, {0.1f, 0.3f, 0.8f}));
            rd::Mesh near = s.mesh(gradient(-0.6f, -0.3f, 0.2f, 0.4f, -1.5f));
            s.frame({&far, &near});
            s.frame({&far, &near});
            const rd::Image off = s.image();
            CHECK(off.rgba == reference.rgba);
            // Allumés puis éteints : de nouveau identique.
            s.fx.depthOfField->setEnabled(true);
            s.fx.motionBlur->setEnabled(true);
            s.fx.depthOfField->settings().aperture = 1.0f;
            s.fx.depthOfField->settings().focalLength = 85.0f; // champ de vision large : focale explicite pour un flou visible
            s.fx.depthOfField->settings().focusDistance = 1.5f;
            s.frame({&far, &near});
            CHECK(s.image().rgba != reference.rgba);
            s.fx.disableAll();
            s.frame({&far, &near});
            CHECK(s.image().rgba == reference.rgba);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20a: depth of field keeps the focus plane sharp and blurs a far plane")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr int kSize = 128;
            CamScene s(backend, {kSize, kSize});
            REQUIRE(s.gpu.device);
            s.camera.setFovDegrees(fovForFocal(85.0f)); // objectif de 85 mm, focale déduite
            // Gauche : dégradé au point (2 m). Droite : damier à 20 m (cellules de 0,2 m, environ 4,6 pixels).
            rd::Mesh sharp = s.mesh(gradient(-0.4f, -0.4f, 0.0f, 0.4f, -2.0f));
            rd::Mesh far = s.mesh(checker(0.0f, -4.0f, 4.0f, 4.0f, -20.0f, 0.2f, {1, 1, 1}, {0, 0, 0}));
            s.frame({&sharp, &far});
            const rd::Image before = s.image();
            s.fx.depthOfField->setEnabled(true);
            rd::DepthOfFieldSettings &dof = s.fx.depthOfField->settings();
            dof.focusDistance = 2.0f;
            dof.aperture = 1.4f;
            s.frame({&sharp, &far});
            const rd::Image after = s.image();
            dump(before, "dof_focus_before_" + std::string(tests::backendName(backend)));
            dump(after, "dof_focus_after_" + std::string(tests::backendName(backend)));
            const rd::DofCoc coc = s.fx.depthOfField->lastCoc();
            CHECK(coc.focalLength == doctest::Approx(85.0f).epsilon(1e-3));
            MESSAGE("CoC at 20 m: ", rd::dofCocRadius(coc, 20.0f), " px");
            CHECK(rd::dofCocRadius(coc, 20.0f) > 5.0f);
            // Le dégradé au point : identique (au plus 1/255 d'écart), loin du bord du damier.
            CHECK(largestDifference(before, after, 4, 8, kSize / 2 - 8, kSize - 8) <= 1);
            CHECK(green(after, 10, 64) < green(after, 50, 64)); // le dégradé est toujours là
            // Le damier lointain : contraste divisé par plus de trois.
            const float c0 = contrast(before, kSize / 2 + 12, 8, kSize - 4, kSize - 8);
            const float c1 = contrast(after, kSize / 2 + 12, 8, kSize - 4, kSize - 8);
            MESSAGE("far checker contrast: ", c0, " -> ", c1);
            CHECK(c0 > 0.4f);
            CHECK(c1 < c0 / 3.0f);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1441 depth of field: the sharp part of the picture is untouched, a flat blurred part keeps its color")
    {
        FOR_EACH_BACKEND(backend)
        {
            const Extent2D size{317, 211}; // ni pair, ni multiple d'une tuile (16) ou d'un carré (64)
            CamScene s(backend, size);
            REQUIRE(s.gpu.device);
            s.camera.setFovDegrees(fovForFocal(85.0f));
            // Damier net à 2 m sur la gauche ; à droite, un fond uni à 20 m, très flou.
            rd::Mesh sharp = s.mesh(checker(-0.5f, -0.4f, 0.0f, 0.4f, -2.0f, 0.02f, {1, 0.8f, 0.2f}, {0.05f, 0.1f, 0.3f}));
            rd::Mesh far = s.mesh(quad(-8, -8, 8, 8, -20.0f, {0.3f, 0.5f, 0.7f}, "camfx.far"));
            s.frame({&sharp, &far});
            const rd::Image before = s.image();
            s.fx.depthOfField->setEnabled(true);
            rd::DepthOfFieldSettings &dof = s.fx.depthOfField->settings();
            dof.focusDistance = 2.0f;
            dof.aperture = 1.4f;
            s.frame({&sharp, &far});
            const rd::Image after = s.image();
            const int middle = static_cast<int>(size.width) / 2;
            const int height = static_cast<int>(size.height);
            CHECK(rd::dofCocRadius(s.fx.depthOfField->lastCoc(), 20.0f) > 10.0f);
            CHECK(contrast(before, 8, 8, middle - 8, height - 8) > 0.3f);
            CHECK(largestDifference(before, after, 0, 0, middle - 2, height) == 0);
            CHECK(largestDifference(before, after, middle + 2, 0, static_cast<int>(size.width), height) <= 1);
            // Tout est au point : l'image est exactement celle d'avant.
            dof.focusDistance = 20.0f;
            s.frame({&far});
            const rd::Image focused = s.image();
            s.fx.depthOfField->setEnabled(false);
            s.frame({&far});
            CHECK(s.image().rgba == focused.rgba);

            // Scène RGBA32F : ni filtrage ni mélange garantis, l'effet travaille sur une copie RGBA16F. Même image.
            s.fx.depthOfField->setEnabled(true);
            dof.focusDistance = 2.0f;
            const auto passes = [&](const char *name) { return std::ranges::count(s.renderer->renderGraph().executionOrder(), name); };
            s.sceneFormat = Format::kRGBA16Float;
            s.frame({&sharp, &far});
            const rd::Image half = s.image();
            CHECK(passes("post.dof.copy") == 0);
            s.sceneFormat = Format::kRGBA32Float;
            s.frame({&sharp, &far});
            CHECK(passes("post.dof.scene") == 1);
            CHECK(passes("post.dof.copy") == 1);
            CHECK(largestDifference(half, s.image(), 0, 0, static_cast<int>(size.width), height) <= 1);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1493 depth of field after the TAA: composed into the other scene color, same picture as blended in place, the history "
              "stays sharp")
    {
        FOR_EACH_BACKEND(backend)
        {
            const Extent2D size{317, 211}; // derniers carrés coupés
            // L'image floue, puis la suivante sans l'effet : l'historique tel quel.
            const auto run = [&](bool inPlace, float focus)
            {
                CamScene s(backend, size, {.chain = true, .probe = true});
                REQUIRE(s.gpu.device);
                s.camera.setFovDegrees(fovForFocal(85.0f));
                rd::Mesh sharp = s.mesh(checker(-0.5f, -0.4f, 0.0f, 0.4f, -2.0f, 0.02f, {1, 0.8f, 0.2f}, {0.05f, 0.1f, 0.3f}));
                rd::Mesh far = s.mesh(checker(-8, -8, 8, 8, -20.0f, 0.9f, {0.3f, 0.5f, 0.7f}, {0.9f, 0.4f, 0.1f}));
                s.probe->blocks = inPlace;
                s.taa->setEnabled(true);
                s.post.tonemap->setEnabled(true);
                s.fx.depthOfField->setEnabled(true);
                s.fx.depthOfField->settings().focusDistance = focus;
                const auto frame = [&]
                {
                    s.frame({&sharp, &far});
                    s.gpu->waitIdle(); // sinon une image peut lire le décalage de sous-pixel de la suivante
                    return s.image();
                };
                for (int i = 0; i < 5; ++i)
                {
                    frame();
                }
                rd::Image blurred = frame();
                CHECK(s.probe->handedOff == !inPlace);
                CHECK(s.renderer->graphReused()); // G1490
                s.fx.depthOfField->setEnabled(false);
                rd::Image history = frame();
                CHECK(s.taa->historyValid());
                s.gpu.expectNoValidationErrors();
                return std::pair{std::move(blurred), std::move(history)};
            };
            const int width = static_cast<int>(size.width);
            const int height = static_cast<int>(size.height);
            for (const float focus : {2.0f, 20.0f}) // fond flou, premier plan flou
            {
                CAPTURE(focus);
                const auto replaced = run(false, focus);
                const auto inPlace = run(true, focus);
                CHECK(largestDifference(replaced.first, inPlace.first, 0, 0, width, height) <= 1);
                CHECK(largestDifference(replaced.second, inPlace.second, 0, 0, width, height) <= 1);
                CHECK(largestDifference(replaced.first, replaced.second, 0, 0, width, height) > 30); // le flou agit
            }
        }
    }

    TEST_CASE("REN-20a: an out-of-focus foreground bleeds over the sharp background")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr int kSize = 128;
            CamScene s(backend, {kSize, kSize});
            REQUIRE(s.gpu.device);
            s.camera.setFovDegrees(fovForFocal(85.0f));
            // Fond gris au point (2 m) ; premier plan blanc à 1 m sur la moitié gauche de l'image (bord en x = 64).
            rd::Mesh background = s.mesh(quad(-2, -2, 2, 2, -2.0f, {0.25f, 0.25f, 0.25f}, "camfx.background"));
            rd::Mesh foreground = s.mesh(quad(-1, -1, 0, 1, -1.0f, {1, 1, 1}, "camfx.foreground"));
            s.frame({&background, &foreground});
            const rd::Image before = s.image();
            s.fx.depthOfField->setEnabled(true);
            s.fx.depthOfField->settings().focusDistance = 2.0f;
            s.fx.depthOfField->settings().aperture = 1.4f;
            s.frame({&background, &foreground});
            const rd::Image after = s.image();
            dump(after, "dof_bleed_after_" + std::string(tests::backendName(backend)));
            const float radius = -rd::dofCocRadius(s.fx.depthOfField->lastCoc(), 1.0f);
            MESSAGE("foreground CoC radius: ", radius, " px; background at +2, +4, +12 px: ", green(after, 66, 64), " ",
                    green(after, 68, 64), " ", green(after, 76, 64));
            CHECK(radius > 6.0f);
            CHECK(green(before, 66, 64) == doctest::Approx(green(before, 100, 64)).epsilon(0.01)); // avant : fond uni jusqu'au bord
            CHECK(green(after, 66, 64) > green(before, 66, 64) + 0.15f);                           // le premier plan déborde sur le fond
            CHECK(green(after, 68, 64) > green(before, 68, 64) + 0.05f);
            CHECK(green(after, 66, 64) > green(after, 68, 64)); // de moins en moins loin du bord
            // Au-delà du disque (et d'une tuile d'extension) : fond intact.
            CHECK(largestDifference(before, after, 100, 8, kSize - 4, kSize - 8) <= 1);
            // Au cœur du premier plan : blanc.
            CHECK(green(after, 20, 64) > 0.95f);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20a: a still camera and scene look the same with or without motion blur")
    {
        FOR_EACH_BACKEND(backend)
        {
            CamScene s(backend, {96, 64});
            REQUIRE(s.gpu.device);
            rd::Mesh far = s.mesh(checker(-4, -3, 4, 3, -8.0f, 0.3f, {0.9f, 0.6f, 0.1f}, {0.1f, 0.2f, 0.5f}));
            rd::Mesh object = s.mesh(box({0.2f, 0.0f, -3.0f}, glm::vec3(0.4f), {0.2f, 0.9f, 0.3f}, "camfx.box"));
            s.camera.setPosition({0.3f, 0.2f, 0.5f});
            s.frame({&far, &object});
            s.frame({&far, &object});
            const rd::Image without = s.image();
            s.fx.motionBlur->setEnabled(true);
            s.frame({&far, &object});
            s.frame({&far, &object});
            CHECK(s.image().rgba == without.rgba);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1444 motion blur: with a still camera only the squares that move are rebuilt, same picture as rebuilding everything")
    {
        FOR_EACH_BACKEND(backend)
        {
            const Extent2D size{317, 211}; // ni pair, ni multiple d'une tuile (16) ou d'un carré (64)
            CamScene s(backend, size);
            REQUIRE(s.gpu.device);
            rd::Mesh background = s.mesh(checker(-6, -4, 6, 4, -5.0f, 0.25f, {0.9f, 0.6f, 0.1f}, {0.1f, 0.2f, 0.5f}));
            rd::Mesh object = s.mesh(box({0.0f, 0.0f, -3.0f}, glm::vec3(0.3f), {0.2f, 0.9f, 0.3f}, "camfx.box"));
            s.fx.motionBlur->setEnabled(true);
            const auto passes = [&] { return s.renderer->renderGraph().executionOrder(); };
            const auto has = [](const std::vector<std::string> &names, const char *name)
            { return std::find(names.begin(), names.end(), name) != names.end(); };
            // Le même mouvement de l'objet, la caméra immobile ou déplacée d'un rien (assez pour refaire toute l'image).
            const auto moved = [&](bool nudge)
            {
                s.camera.setPosition({0.0f, 0.0f, 0.0f});
                object.setPosition({-0.7f, 0.1f, 0.0f});
                s.frame({&background, &object});
                s.frame({&background, &object});
                object.setPosition({-0.4f, 0.0f, 0.0f});
                s.camera.setPosition({nudge ? 1e-6f : 0.0f, 0.0f, 0.0f});
                s.frame({&background, &object});
                CHECK(has(passes(), "post.motion-blur.reconstruct") == s.fx.motionBlur->enabled());
                return s.image();
            };
            const rd::Image squares = moved(false);
            const rd::Image whole = moved(true);
            CHECK(largestDifference(squares, whole, 0, 0, static_cast<int>(size.width), static_cast<int>(size.height)) <= 1);
            s.fx.motionBlur->setEnabled(false);
            const rd::Image sharp = moved(false);
            CHECK(largestDifference(squares, sharp, 0, 0, static_cast<int>(size.width), static_cast<int>(size.height)) > 20);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1447 motion blur: one reading per sample where the whole neighbourhood moves gives the same picture as three")
    {
        FOR_EACH_BACKEND(backend)
        {
            const Extent2D size{320, 192};
            CamScene s(backend, size);
            REQUIRE(s.gpu.device);
            rd::Mesh background = s.mesh(checker(-9, -6, 9, 6, -5.0f, 0.25f, {0.9f, 0.6f, 0.1f}, {0.1f, 0.2f, 0.5f}));
            rd::Mesh carried = s.mesh(box({0.0f, 0.0f, -3.0f}, glm::vec3(0.1f), {0.2f, 0.9f, 0.3f}, "camfx.carried"));
            s.fx.motionBlur->setEnabled(true);
            // The camera slides sideways. `carried` moves with it, so it stands still in the picture : the shortest motion of the tiles
            // around it is zero, their samples read the motion and the depth ; everywhere else they do not.
            const auto slide = [&](bool withCarried)
            {
                for (const float x : {0.0f, 0.0f, 0.25f})
                {
                    s.camera.setPosition({x, 0.0f, 0.0f});
                    carried.setPosition({x, 0.0f, 0.0f});
                    if (withCarried)
                    {
                        s.frame({&background, &carried});
                    }
                    else
                    {
                        s.frame({&background});
                    }
                }
                return s.image();
            };
            const rd::Image alone = slide(false);
            const rd::Image with = slide(true);
            const int w = static_cast<int>(size.width);
            const int h = static_cast<int>(size.height);
            // The motion is along the rows : a row without `carried` reads none of its pixels, whatever the tile.
            const int top = h / 2 - 10;
            const int bottom = h / 2 + 10;
            CHECK(largestDifference(alone, with, 0, top, w, bottom) > 40); // it is there
            CHECK(largestDifference(alone, with, 0, 0, w, top) <= 1);
            CHECK(largestDifference(alone, with, 0, bottom, w, h) <= 1);
            s.fx.motionBlur->setEnabled(false);
            CHECK(largestDifference(alone, slide(false), 0, 0, w, h) > 40); // and the picture is blurred
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20a: a moving object leaves a trail of length speed x shutter")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr int kW = 256;
            constexpr int kH = 128;
            CamScene s(backend, {kW, kH});
            REQUIRE(s.gpu.device);
            rd::Mesh background = s.mesh(quad(-20, -20, 20, 20, -5.0f, {0.2f, 0.2f, 0.2f}, "camfx.background"));
            rd::Mesh object = s.mesh(quad(-0.25f, -0.25f, 0.25f, 0.25f, -2.0f, {1, 1, 1}, "camfx.object"));
            constexpr int kRow = kH / 2;
            // Étendue de l'objet : colonnes dont la moyenne sur les lignes du milieu (le bruit des échantillons s'y moyenne) s'écarte
            // du fond de plus de 2/255.
            auto extent = [&](const rd::Image &image)
            {
                auto column = [&](int x)
                {
                    float sum = 0.0f;
                    for (int y = kRow - 8; y <= kRow + 8; ++y)
                    {
                        sum += green(image, x, y);
                    }
                    return sum / 17.0f;
                };
                const float background = column(2);
                int first = -1;
                int last = -1;
                for (int x = 0; x < kW; ++x)
                {
                    if (column(x) > background + 2.0f / 255.0f)
                    {
                        first = first < 0 ? x : first;
                        last = x;
                    }
                }
                return std::pair{first, last};
            };
            for (const float shutter : {0.5f, 1.0f})
            {
                for (const float step : {0.25f, 0.5f})
                {
                    // Vitesse en pixels : déplacement du bord gauche entre deux images nettes.
                    s.fx.motionBlur->setEnabled(false);
                    object.setPosition({-0.6f, 0.0f, 0.0f});
                    s.frame({&background, &object});
                    const auto a = extent(s.image());
                    object.setPosition({-0.6f + step, 0.0f, 0.0f});
                    s.frame({&background, &object});
                    const rd::Image sharp = s.image();
                    const auto b = extent(sharp);
                    const int speed = b.first - a.first;
                    // Même mouvement, avec le flou.
                    s.fx.motionBlur->setEnabled(true);
                    s.fx.motionBlur->settings().shutter = shutter;
                    object.setPosition({-0.6f, 0.0f, 0.0f});
                    s.frame({&background, &object});
                    object.setPosition({-0.6f + step, 0.0f, 0.0f});
                    s.frame({&background, &object});
                    const rd::Image blurred = s.image();
                    const auto c = extent(blurred);
                    const int trail = (c.second - c.first) - (b.second - b.first);
                    const float expected = std::min(static_cast<float>(speed) * shutter, s.fx.motionBlur->settings().maxBlurPixels);
                    MESSAGE(std::string(tests::backendName(backend)), " shutter ", shutter, ": speed ", speed, " px, trail ", trail,
                            " px (expected ", expected, "), sharp [", b.first, ", ", b.second, "], blurred [", c.first, ", ", c.second,
                            "]");
                    CHECK(speed > 5);
                    CHECK(std::abs(static_cast<float>(trail) - expected) <= 1.0f);
                    // Traînée symétrique autour de la position courante (moitié de chaque côté), à un pixel près.
                    CHECK(std::abs((c.first + c.second) - (b.first + b.second)) <= 2);
                    if (shutter == 0.5f && step == 0.5f)
                    {
                        dump(sharp, "motion_blur_trail_before_" + std::string(tests::backendName(backend)));
                        dump(blurred, "motion_blur_trail_after_" + std::string(tests::backendName(backend)));
                    }
                }
            }
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20a GPU cost: depth of field and motion blur at 960x540, measured with the GPU timers (images for the devlog)")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kW = 960;
            constexpr std::uint32_t kH = 540;
            CamScene s(backend, {kW, kH}, {.ambientOnly = false});
            REQUIRE(s.gpu.device);
            // Objectif de 85 mm, mise au point sur la boîte jaune (5,5 m), ouverture f/1.2 ; poteau rouge au premier plan (2,6 m).
            s.camera.setFovDegrees(fovForFocal(85.0f));
            s.camera.setPosition({0.0f, 1.5f, 0.0f});
            s.camera.lookAt({0.0f, 0.6f, -6.0f});
            rd::Mesh floor = s.mesh(floorChecker(-8.0f, 8.0f, -60.0f, -0.5f, 0.5f, {0.75f, 0.72f, 0.66f}, {0.32f, 0.3f, 0.28f}));
            rd::Mesh pole = s.mesh(box({-0.45f, 1.2f, -2.6f}, glm::vec3(0.1f, 1.2f, 0.1f), {0.85f, 0.2f, 0.15f}, "camfx.pole"));
            rd::Mesh focusBox = s.mesh(box({0.35f, 0.45f, -5.5f}, glm::vec3(0.45f), {0.95f, 0.75f, 0.2f}, "camfx.focus"));
            rd::Mesh farBox = s.mesh(box({1.6f, 0.8f, -14.0f}, glm::vec3(0.8f), {0.2f, 0.45f, 0.9f}, "camfx.far"));
            rd::Mesh farther = s.mesh(box({-2.5f, 1.5f, -30.0f}, glm::vec3(1.5f), {0.3f, 0.8f, 0.4f}, "camfx.farther"));
            rd::Mesh mover = s.mesh(box({0.0f, 0.25f, -4.5f}, glm::vec3(0.25f), {0.9f, 0.9f, 0.95f}, "camfx.mover"));
            const auto scene = [&](rd::ProfilerGpuTimerFactory *timers = nullptr)
            { s.frame({&floor, &pole, &focusBox, &farBox, &farther, &mover}, timers); };
            const std::string name(tests::backendName(backend));

            // Images avant/après : même cadrage, seul l'effet change. La boîte blanche avance de 0,12 m par image (environ 50 pixels).
            mover.setPosition({-0.62f, 0.0f, 0.0f});
            scene();
            mover.setPosition({-0.5f, 0.0f, 0.0f});
            scene();
            dump(s.image(), "devlog_motion_blur_before_" + name);
            s.fx.motionBlur->setEnabled(true);
            mover.setPosition({-0.62f, 0.0f, 0.0f});
            scene();
            mover.setPosition({-0.5f, 0.0f, 0.0f});
            scene();
            dump(s.image(), "devlog_motion_blur_after_" + name);
            s.fx.motionBlur->setEnabled(false);
            scene(); // objet immobile : image nette de référence de la profondeur de champ
            const rd::Image dofBefore = s.image();
            dump(dofBefore, "devlog_dof_before_" + name);
            s.fx.depthOfField->setEnabled(true);
            rd::DepthOfFieldSettings &dof = s.fx.depthOfField->settings();
            dof.focusDistance = 5.5f;
            dof.aperture = 1.2f;
            dof.maxCocRadius = 16.0f;
            scene();
            const rd::Image dofAfter = s.image();
            dump(dofAfter, "devlog_dof_after_" + name);
            CHECK(dofAfter.rgba != dofBefore.rgba);

            if (!s.gpu.device->capabilities().timestampQueries)
            {
                MESSAGE("no timestamp queries: cost not measured");
                s.gpu.expectNoValidationErrors();
                continue;
            }
            rd::ProfilerGpuTimerFactory timers(*s.gpu.device);
            core::Profiler::SetGpuTimerFactory(&timers);
            struct GpuTimerReset
            {
                GpuTimerReset() = default;
                GpuTimerReset(const GpuTimerReset &) = delete;
                GpuTimerReset &operator=(const GpuTimerReset &) = delete;
                ~GpuTimerReset()
                {
                    core::Profiler::ClearGpuQueries();
                    core::Profiler::SetGpuTimerFactory(nullptr);
                }
            };
            const GpuTimerReset timersReset;
            s.fx.motionBlur->setEnabled(true);
            const std::string prefix = s.renderer->renderGraph().profilePrefix();
            for (int i = 0; i < 8; ++i)
            {
                mover.setPosition({-0.62f + 0.12f * static_cast<float>(i & 1), 0.0f, 0.0f});
                scene(&timers);
                s.gpu.device->waitIdle();
                core::Profiler::Process();
            }
            auto total = [&](std::initializer_list<const char *> passes)
            {
                double sum = 0.0;
                std::string detail;
                for (const char *pass : passes)
                {
                    const double ms = milliseconds(core::Profiler::GetLastTime(prefix + pass));
                    sum += ms;
                    detail += std::string(" ") + pass + " " + std::to_string(ms);
                }
                return std::pair{sum, detail};
            };
            const auto [dofMs, dofDetail] = total({"post.dof.setup", "post.dof.tiles-x", "post.dof.tiles", "post.dof.dilate",
                                                   "post.dof.gather", "post.dof.composite", "post.dof.copy"});
            const auto [blurMs, blurDetail] = total({"post.motion-blur.tiles-x", "post.motion-blur.tiles", "post.motion-blur.neighbor",
                                                     "post.motion-blur.reconstruct", "post.motion-blur.copy"});
            const double sceneMs = milliseconds(core::Profiler::GetLastTime(prefix + "scene"));
            MESSAGE(name, " 960x540 (shared GPU, indicative): depth of field ", dofMs, " ms (", dofDetail, "), motion blur ", blurMs,
                    " ms (", blurDetail, "), scene pass ", sceneMs, " ms");
            CHECK(dofMs > 0.0);
            CHECK(blurMs > 0.0);
            s.gpu.expectNoValidationErrors();
        }
    }
}
