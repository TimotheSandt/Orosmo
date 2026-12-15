// M10 bis L8 (REN-12b) et L9 (REN-12c, transmission et volume) : les réglages de matériau des fichiers d'objet (`material.clearcoat`,
// `material.sheen`, `material.parallax`, puis `material.transmission`, `volume` et `ior`, posés par M10 bis L3) atteignent le rendu, par
// l'API simple (`Scene::object`) : forme (sphère, plan) et maillage glTF, depuis les sources (JSON) et depuis le `.asset` compilé. GPU
// (headless) : OpenGL et Vulkan. M10 bis L20 (A153 point 5) : le verre par l'API simple (`Entity::setTransmission`, `setVolume`,
// `setTransmissionTexture`) donne les images des mêmes réglages écrits dans un fichier d'objet.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/result_support.hpp"
#include "support/temp_dir.hpp"
#include "support/test_support.hpp"

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/assets/asset_build.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/image.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <algorithm>
#include <utility>
#include <vector>
#include <string>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

struct StepsL8
{
    std::function<void(Scene &)> start;
};

struct ProbeL8 : Scene
{
    void start() override
    {
        if (data<StepsL8>().start)
            data<StepsL8>().start(*this);
    }
    using Scene::ambientLight;
    using Scene::model;
    using Scene::object;
    using Scene::placeCamera;
    using Scene::pointLight;
    using Scene::sphere;
    using Scene::sunLight;
};

app::ApplicationSettings settingsL8(rhi::Backend backend, const orosmo::core::IClock *clock, int side = 96)
{
    app::ApplicationSettings s;
    s.title = "m10bis-l8 test";
    s.width = side;
    s.height = side;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = 100000;
    s.clock = clock;
    s.maxFrameDelta = std::chrono::seconds(2);
    return s;
}

struct DrivenL8
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit DrivenL8(rhi::Backend backend, int side = 96) : game(settingsL8(backend, &clock, side)) { game.addScene<ProbeL8>("probe"); }
    ~DrivenL8() { game.detach(); }
    DrivenL8(const DrivenL8 &) = delete;
    DrivenL8 &operator=(const DrivenL8 &) = delete;

    void start()
    {
        auto created = app::Application::create(game.settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        auto attached = game.attach(*application, "probe");
        INFO((attached ? std::string() : attached.error().message));
        REQUIRE(attached.has_value());
    }
    orosmo::renderer::Image picture()
    {
        for (int i = 0; i < 3; ++i)
        {
            clock.advance(std::chrono::microseconds(16667));
            auto frame = application->frame();
            INFO((frame ? std::string() : frame.error().message));
            REQUIRE(frame.has_value());
        }
        auto image = application->readOutput();
        REQUIRE(image.has_value());
        return *image;
    }
};

// Débogage : OROSMO_TEST_DUMP=<dossier> écrit les images comparées.
void dump(const orosmo::renderer::Image &image, const std::string &name)
{
    if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
    {
        // Images demandées : une écriture qui échoue fait échouer le test (chemin et message).
        const std::filesystem::path path = std::filesystem::path(folder) / (name + ".png");
        const auto saved = orosmo::renderer::savePng(image, path);
        CHECK_MESSAGE(saved.has_value(), (path.string() + ": " + (saved ? std::string() : saved.error().message)));
    }
}

// Une sphère glTF (maillage), matériau diélectrique bleu sombre.
orosmo::assets::Model blueBall()
{
    namespace as = orosmo::assets;
    as::Model m;
    as::MeshPrimitive prim;
    constexpr int kRings = 24, kSegments = 48;
    for (int r = 0; r <= kRings; ++r)
        for (int s = 0; s <= kSegments; ++s)
        {
            const float theta = 3.14159265f * float(r) / kRings, phi = 6.2831853f * float(s) / kSegments;
            const orosmo::core::Vec3 n(std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi));
            prim.positions.push_back(n * 0.5f);
            prim.normals.push_back(n);
            prim.uv0.emplace_back(float(s) / kSegments, float(r) / kRings);
        }
    for (int r = 0; r < kRings; ++r)
        for (int s = 0; s < kSegments; ++s)
        {
            const std::uint32_t a = std::uint32_t(r * (kSegments + 1) + s), b = a + kSegments + 1;
            prim.indices.insert(prim.indices.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
    prim.material = 0;
    m.meshes.push_back({"ball", {prim}});
    m.materials.push_back({});
    m.materials.back().baseColorFactor = {0.05f, 0.08f, 0.3f, 1.0f};
    m.materials.back().metallicFactor = 0.0f;
    m.materials.back().roughnessFactor = 0.8f;
    m.nodes.resize(1);
    m.nodes[0].name = "ball";
    m.nodes[0].mesh = 0;
    m.scenes.push_back({"s", {0}});
    m.defaultScene = 0;
    return m;
}

int difference(const orosmo::renderer::Image &a, const orosmo::renderer::Image &b)
{
    int worst = 0;
    for (std::size_t i = 0; i < a.rgba.size() && i < b.rgba.size(); ++i)
        worst = std::max(worst, std::abs(int(a.rgba[i]) - int(b.rgba[i])));
    return worst;
}

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("M10bis-L8 material.clearcoat, sheen and parallax of object files reach the picture (shape and mesh, JSON and .asset)")
    {
        REQUIRE_GPU_ALLOWED();
        tests::TempDir dir{"m10bis_l8_gpu"};
        const std::filesystem::path root = dir.path / "assets";
        const std::filesystem::path out = dir.path / "bin" / "assets";
        std::filesystem::create_directories(root / "props");
        const auto write = [&](const std::string &file, const std::string &text) { std::ofstream(root / file, std::ios::binary) << text; };
        REQUIRE(orosmo::assets::saveGltf(blueBall(), root / "props" / "ball.glb").has_value());
        // Carte de hauteur : bandes (1 et 0) le long de u, 64 × 64.
        orosmo::renderer::Image bands;
        bands.width = bands.height = 64;
        for (std::uint32_t y = 0; y < 64; ++y)
            for (std::uint32_t x = 0; x < 64; ++x)
            {
                const std::uint8_t h = (x / 8) % 2 == 0 ? 255 : 0;
                bands.rgba.insert(bands.rgba.end(), {h, h, h, 255});
            }
        REQUIRE(orosmo::renderer::savePng(bands, root / "props" / "bands.png").has_value());
        // Mêmes formes, l'une avec la couche, l'autre avec une couche presque sans effet (même chemin de dessin, seul le réglage
        // diffère ; une couche tout à fait nulle garde le chemin des formes ordinaires, cas suivant).
        write("props/coat.object.json",
              R"({"version":1,"shape":"sphere","material":{"tint":[0.8,0.1,0.1,1],"clearcoat":{"factor":1,"roughnessFactor":0.1}}})");
        write("props/nocoat.object.json",
              R"({"version":1,"shape":"sphere","material":{"tint":[0.8,0.1,0.1,1],"sheen":{"colorFactor":[0.001,0.001,0.001]}}})");
        write(
            "props/velvet.object.json",
            R"({"version":1,"shape":"sphere","material":{"tint":[0.05,0.05,0.3,1],"sheen":{"colorFactor":[1,0.4,0.4],"roughnessFactor":0.4}}})");
        write("props/novelvet.object.json",
              R"({"version":1,"shape":"sphere","material":{"tint":[0.05,0.05,0.3,1],"clearcoat":{"factor":0.001}}})");
        write(
            "props/relief.object.json",
            R"({"version":1,"shape":"plane","material":{"texture":"bands.png","parallax":{"heightMap":"bands.png","heightScale":0.08}}})");
        write("props/flat.object.json",
              R"({"version":1,"shape":"plane","material":{"texture":"bands.png","parallax":{"heightMap":"bands.png","heightScale":0}}})");
        write("props/ballsheen.object.json",
              R"({"version":1,"mesh":"ball.glb","material":{"sheen":{"colorFactor":[1,0.4,0.4],"roughnessFactor":0.4}}})");
        write("props/ball.object.json", R"({"version":1,"mesh":"ball.glb"})");
        orosmo::assets::BuildOptions options;
        options.root = root;
        options.out = out;
        options.compile.texture.uastcLevel = 0;
        options.compile.texture.zstd = false;
        const orosmo::assets::BuildReport report = tests::valueOf(orosmo::assets::buildAssets(options));
        for (const auto &failure : report.failures)
            MESSAGE(failure.file, ": ", failure.error.message);
        REQUIRE(report.ok());

        struct Pair
        {
            const char *with;
            const char *without;
            Vec3 camera;
        };
        const Pair pairs[] = {{"props/coat", "props/nocoat", {0.0f, 0.0f, 2.2f}},
                              {"props/velvet", "props/novelvet", {0.0f, 0.0f, 2.2f}},
                              {"props/relief", "props/flat", {0.0f, 0.9f, 0.7f}},
                              {"props/ballsheen", "props/ball", {0.0f, 0.0f, 2.2f}}};
        for (const rhi::Backend backend : tests::backendsToRun())
            for (const AssetFiles files : {AssetFiles::Sources, AssetFiles::Compiled})
                for (const Pair &pair : pairs)
                {
                    CAPTURE(rhi::toString(backend));
                    CAPTURE(static_cast<int>(files));
                    CAPTURE(pair.with);
                    orosmo::renderer::Image images[2];
                    for (int i = 0; i < 2; ++i)
                    {
                        DrivenL8 h(backend);
                        h.game.setAssetFiles(files).setAssetDirectory(files == AssetFiles::Sources ? root : out);
                        Entity made{};
                        h.game.data<StepsL8>().start = [&](Scene &scene)
                        {
                            ProbeL8 &s = static_cast<ProbeL8 &>(scene);
                            s.placeCamera(pair.camera, {0.0f, 0.0f, 0.0f});
                            s.sunLight({-0.5f, -0.4f, -1.0f});
                            s.ambientLight(0.15f);
                            made = s.object(i == 0 ? pair.with : pair.without);
                        };
                        h.start();
                        REQUIRE(h.game.error().empty());
                        REQUIRE(made.exists());
                        images[i] = h.picture();
                        dump(images[i], std::string(rhi::toString(backend)) + "-" + (i == 0 ? pair.with : pair.without) +
                                            (files == AssetFiles::Sources ? "-src" : "-asset"));
                        CHECK(h.application->device().validationErrorCount() == 0);
                    }
                    const int diff = difference(images[0], images[1]);
                    MESSAGE(std::string(rhi::toString(backend)), " ", std::string(pair.with),
                            std::string(files == AssetFiles::Sources ? " (JSON)" : " (.asset)"), ": max difference ", diff, "/255");
                    CHECK(diff > 20);
                }
    }
    // Revue CodeRabbit de #132 : une couche sans effet ne change pas le chemin d'une forme (elle garde setRoughness et setMetallic, et
    // l'image d'une forme sans couche) ; deux cartes de hauteur du même nom, dans deux dossiers, gardent chacune leur contenu.
    TEST_CASE("M10bis-L8 object files: a layer without effect keeps the ordinary shape; a height map is keyed by its content")
    {
        REQUIRE_GPU_ALLOWED();
        tests::TempDir dir{"m10bis_l8_keys"};
        const auto write = [&](const std::filesystem::path &file, const std::string &text)
        {
            std::filesystem::create_directories(file.parent_path());
            std::ofstream(file, std::ios::binary) << text;
        };
        const auto bands = [](std::uint32_t period)
        {
            orosmo::renderer::Image image;
            image.width = image.height = 64;
            for (std::uint32_t y = 0; y < 64; ++y)
                for (std::uint32_t x = 0; x < 64; ++x)
                {
                    const std::uint8_t h = (x / period) % 2 == 0 ? 255 : 0;
                    image.rgba.insert(image.rgba.end(), {h, h, h, 255});
                }
            return image;
        };
        const std::filesystem::path a = dir.path / "a", b = dir.path / "b";
        for (const auto &[root, period] : {std::pair{a, 8u}, std::pair{b, 3u}})
        {
            std::filesystem::create_directories(root / "props");
            REQUIRE(orosmo::renderer::savePng(bands(8), root / "props" / "bands.png").has_value());
            REQUIRE(orosmo::renderer::savePng(bands(period), root / "props" / "height.png").has_value());
            write(
                root / "props" / "relief.object.json",
                R"({"version":1,"shape":"plane","material":{"texture":"bands.png","parallax":{"heightMap":"height.png","heightScale":0.08}}})");
        }
        write(a / "props" / "plain.object.json", R"({"version":1,"shape":"sphere","material":{"tint":[0.8,0.1,0.1,1]}})");
        write(
            a / "props" / "zero.object.json",
            R"({"version":1,"shape":"sphere","material":{"tint":[0.8,0.1,0.1,1],"clearcoat":{"factor":0,"roughnessFactor":0.3},"sheen":{"colorFactor":[0,0,0],"roughnessFactor":0.5}}})");
        const auto setRoughnessWarnings = []
        {
            std::size_t count = 0;
            for (const auto &r : orosmo::core::Logger::RecordsSince(0))
                if (r.level == orosmo::core::LogLevel::L_WARNING &&
                    (r.message.find("setRoughness: only") != std::string::npos || r.message.find("setMetallic: only") != std::string::npos))
                    count += r.repetition;
            return count;
        };
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            // Une image : `first` (s'il y en a un) chargé depuis le dossier a puis écarté hors de vue, `object` chargé depuis `root`.
            const auto shoot = [&](const char *first, const std::filesystem::path &root, const char *object, Vec3 camera, bool surface)
            {
                DrivenL8 h(backend);
                h.game.setAssetFiles(AssetFiles::Sources).setAssetDirectory(a);
                Entity made{};
                h.game.data<StepsL8>().start = [&](Scene &scene)
                {
                    ProbeL8 &s = static_cast<ProbeL8 &>(scene);
                    s.placeCamera(camera, {0.0f, 0.0f, 0.0f});
                    s.sunLight({-0.5f, -0.4f, -1.0f});
                    s.ambientLight(0.15f);
                    if (first != nullptr)
                    {
                        Entity away = s.object(first);
                        REQUIRE(away.exists());
                        away.setPosition({1000.0, 0.0, 0.0});
                    }
                    h.game.setAssetDirectory(root);
                    made = s.object(object);
                    if (surface)
                    {
                        made.setRoughness(0.3f);
                        made.setMetallic(0.5f);
                    }
                };
                h.start();
                REQUIRE(h.game.error().empty());
                REQUIRE(made.exists());
                auto image = h.picture();
                dump(image, std::string(rhi::toString(backend)) + "-keys-" + (first ? "after-a-" : "") + object);
                CHECK(h.application->device().validationErrorCount() == 0);
                return image;
            };
            const Vec3 front{0.0f, 0.0f, 2.2f}, above{0.0f, 0.9f, 0.7f};
            // Couche nulle : même image qu'une forme sans couche, et les réglages de surface sont acceptés (aucun avertissement).
            CHECK(difference(shoot(nullptr, a, "props/plain", front, false), shoot(nullptr, a, "props/zero", front, false)) == 0);
            const std::size_t before = setRoughnessWarnings();
            (void)shoot(nullptr, a, "props/zero", front, true);
            CHECK(setRoughnessWarnings() == before);
            // Carte de hauteur : b seul, puis b après a (même nom de fichier, autre contenu) : même image ; a et b diffèrent.
            const auto onlyA = shoot(nullptr, a, "props/relief", above, false);
            const auto onlyB = shoot(nullptr, b, "props/relief", above, false);
            const auto bAfterA = shoot("props/relief", b, "props/relief", above, false);
            const int ab = difference(onlyA, onlyB);
            MESSAGE(std::string(rhi::toString(backend)), ": relief of a vs b, max difference ", ab, "/255");
            CHECK(ab > 20);
            CHECK(difference(bAfterA, onlyB) <= 1);
        }
    }

    // M10 bis L9 : `material.transmission`, `volume` et `ior` d'un fichier d'objet atteignent l'image (forme et maillage glTF,
    // JSON et .asset). Une sphère de verre au-dessus d'un sol rayé montre le sol déplacé ; transmission 0 = l'image d'une sphère
    // ordinaire, au bit près, sans passe de transmission dans le graphe.
    TEST_CASE("M10bis-L9 material.transmission, volume and ior of object files reach the picture (shape and mesh, JSON and .asset)")
    {
        REQUIRE_GPU_ALLOWED();
        tests::TempDir dir{"m10bis_l9_gpu"};
        const std::filesystem::path root = dir.path / "assets";
        const std::filesystem::path out = dir.path / "bin" / "assets";
        std::filesystem::create_directories(root / "props");
        const auto write = [&](const std::string &file, const std::string &text) { std::ofstream(root / file, std::ios::binary) << text; };
        REQUIRE(orosmo::assets::saveGltf(blueBall(), root / "props" / "ball.glb").has_value());
        orosmo::renderer::Image stripes;
        stripes.width = stripes.height = 64;
        for (std::uint32_t y = 0; y < 64; ++y)
            for (std::uint32_t x = 0; x < 64; ++x)
            {
                const bool on = (x / 4) % 2 == 0;
                stripes.rgba.insert(stripes.rgba.end(),
                                    {std::uint8_t(on ? 240 : 20), std::uint8_t(on ? 200 : 40), std::uint8_t(on ? 40 : 160), 255});
            }
        REQUIRE(orosmo::renderer::savePng(stripes, root / "props" / "stripes.png").has_value());
        write("props/floor.object.json", R"({"version":1,"shape":"plane","scale":[3,3,3],"material":{"texture":"stripes.png"}})");
        write(
            "props/glass.object.json",
            R"({"version":1,"shape":"sphere","material":{"tint":[1,1,1,1],"transmission":{"factor":1},"volume":{"thicknessFactor":0.5},"ior":1.5}})");
        write(
            "props/tinted.object.json",
            R"({"version":1,"shape":"sphere","material":{"tint":[1,1,1,1],"transmission":{"factor":1},"volume":{"thicknessFactor":0.5,"attenuationDistance":0.3,"attenuationColor":[0.2,0.9,0.3]},"ior":1.3}})");
        write("props/zero.object.json",
              R"({"version":1,"shape":"sphere","material":{"tint":[0.8,0.1,0.1,1],"transmission":{"factor":0}}})");
        write("props/plain.object.json", R"({"version":1,"shape":"sphere","material":{"tint":[0.8,0.1,0.1,1]}})");
        write("props/glassball.object.json",
              R"({"version":1,"mesh":"ball.glb","material":{"transmission":{"factor":1},"volume":{"thicknessFactor":0.4},"ior":1.5}})");
        write("props/ball.object.json", R"({"version":1,"mesh":"ball.glb"})");
        orosmo::assets::BuildOptions options;
        options.root = root;
        options.out = out;
        options.compile.texture.uastcLevel = 0;
        options.compile.texture.zstd = false;
        const orosmo::assets::BuildReport report = tests::valueOf(orosmo::assets::buildAssets(options));
        for (const auto &failure : report.failures)
            MESSAGE(failure.file, ": ", failure.error.message);
        REQUIRE(report.ok());

        const auto hasPass = [](const std::vector<std::string> &order, const std::string &name)
        { return std::find(order.begin(), order.end(), name) != order.end(); };
        for (const rhi::Backend backend : tests::backendsToRun())
            for (const AssetFiles files : {AssetFiles::Sources, AssetFiles::Compiled})
            {
                CAPTURE(rhi::toString(backend));
                CAPTURE(static_cast<int>(files));
                // Une image : le sol rayé et `object` (sphère de rayon 0,25 à 0,35 m au-dessus du sol), vus d'en haut.
                const auto shoot = [&](const char *object, bool transmissive)
                {
                    DrivenL8 h(backend);
                    h.game.setAssetFiles(files).setAssetDirectory(files == AssetFiles::Sources ? root : out);
                    Entity made{};
                    h.game.data<StepsL8>().start = [&](Scene &scene)
                    {
                        ProbeL8 &s = static_cast<ProbeL8 &>(scene);
                        s.placeCamera({0.0f, 1.8f, 0.5f}, {0.0f, 0.0f, 0.0f});
                        s.sunLight({-0.3f, -1.0f, -0.4f});
                        s.ambientLight(0.3f);
                        REQUIRE(s.object("props/floor").exists());
                        made = s.object(object);
                        made.setPosition({0.0, 0.35, 0.0});
                        made.setScale(0.5f);
                    };
                    h.start();
                    REQUIRE(h.game.error().empty());
                    REQUIRE(made.exists());
                    auto image = h.picture();
                    dump(image, std::string(rhi::toString(backend)) + "-l9-" + std::string(object).substr(6) +
                                    (files == AssetFiles::Sources ? "-src" : "-asset"));
                    CHECK(h.application->device().validationErrorCount() == 0);
                    const auto order = h.application->scene().renderGraph().executionOrder();
                    CHECK(hasPass(order, "transmission") == transmissive);
                    CHECK(hasPass(order, "transmission.copy") == transmissive);
                    CHECK(h.application->scene().transmissionDrawCount() == (transmissive ? 1u : 0u));
                    return image;
                };
                const auto plain = shoot("props/plain", false);
                CHECK(difference(shoot("props/zero", false), plain) == 0);
                const auto glass = shoot("props/glass", true);
                const auto tinted = shoot("props/tinted", true);
                const auto ball = shoot("props/ball", false);
                const auto glassBall = shoot("props/glassball", true);
                const int dGlass = difference(glass, plain), dTint = difference(tinted, glass), dBall = difference(glassBall, ball);
                MESSAGE(std::string(rhi::toString(backend)), std::string(files == AssetFiles::Sources ? " (JSON)" : " (.asset)"),
                        ": glass vs plain ", dGlass, "/255, tinted vs glass ", dTint, "/255, glass ball vs ball ", dBall, "/255");
                CHECK(dGlass > 20);
                CHECK(dTint > 20);
                CHECK(dBall > 20);
            }
    }

    TEST_CASE("M10bis-L20 Entity::setTransmission, setVolume and setTransmissionTexture: a shape and a model become glass as the same "
              "settings of an object file; a mask over the transmission; 0 and refusals")
    {
        REQUIRE_GPU_ALLOWED();
        tests::TempDir dir{"m10bis_l20_gpu"};
        const std::filesystem::path root = dir.path / "assets";
        std::filesystem::create_directories(root / "props");
        const auto write = [&](const std::string &file, const std::string &text) { std::ofstream(root / file, std::ios::binary) << text; };
        REQUIRE(orosmo::assets::saveGltf(blueBall(), root / "props" / "ball.glb").has_value());
        orosmo::renderer::Image stripes;
        stripes.width = stripes.height = 64;
        for (std::uint32_t y = 0; y < 64; ++y)
            for (std::uint32_t x = 0; x < 64; ++x)
            {
                const bool on = (x / 4) % 2 == 0;
                stripes.rgba.insert(stripes.rgba.end(),
                                    {std::uint8_t(on ? 240 : 20), std::uint8_t(on ? 200 : 40), std::uint8_t(on ? 40 : 160), 255});
            }
        REQUIRE(orosmo::renderer::savePng(stripes, root / "props" / "stripes.png").has_value());
        // Masques de transmission : tout blanc (transmissif) et tout noir (opaque).
        const auto flat = [](std::uint8_t v)
        {
            orosmo::renderer::Image image;
            image.width = image.height = 4;
            for (int i = 0; i < 16; ++i)
                image.rgba.insert(image.rgba.end(), {v, v, v, 255});
            return image;
        };
        REQUIRE(orosmo::renderer::savePng(flat(255), root / "props" / "white.png").has_value());
        REQUIRE(orosmo::renderer::savePng(flat(0), root / "props" / "black.png").has_value());
        const std::string white = (root / "props" / "white.png").string(), black = (root / "props" / "black.png").string();
        write("props/floor.object.json", R"({"version":1,"shape":"plane","scale":[3,3,3],"material":{"texture":"stripes.png"}})");
        // Les références : les mêmes réglages écrits dans des fichiers d'objet (M10 bis L9).
        write(
            "props/glass.object.json",
            R"({"version":1,"shape":"sphere","material":{"tint":[1,1,1,1],"transmission":{"factor":1},"volume":{"thicknessFactor":0.5},"ior":1.5}})");
        write(
            "props/tinted.object.json",
            R"({"version":1,"shape":"sphere","material":{"tint":[1,1,1,1],"transmission":{"factor":1},"volume":{"thicknessFactor":0.5,"attenuationDistance":0.3,"attenuationColor":[0.2,0.9,0.3]},"ior":1.3}})");
        write("props/glassball.object.json",
              R"({"version":1,"mesh":"ball.glb","material":{"transmission":{"factor":1},"volume":{"thicknessFactor":0.4},"ior":1.5}})");
        const auto hasPass = [](const std::vector<std::string> &order, const std::string &name)
        { return std::find(order.begin(), order.end(), name) != order.end(); };
        const auto warnings = [](const char *text)
        {
            std::size_t count = 0;
            for (const auto &r : orosmo::core::Logger::RecordsSince(0))
                if (r.level == orosmo::core::LogLevel::L_WARNING && r.message.find(text) != std::string::npos)
                    count += r.repetition;
            return count;
        };
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            const std::string api(rhi::toString(backend));
            CAPTURE(api);
            // Une image : le sol rayé et l'objet fait par `make` (rayon 0,25 m, à 0,35 m au-dessus du sol), vus d'en haut.
            const auto shoot = [&](const std::string &name, const std::function<Entity(ProbeL8 &)> &make, std::uint32_t transmissive)
            {
                DrivenL8 h(backend);
                h.game.setAssetFiles(AssetFiles::Sources).setAssetDirectory(root);
                Entity made{};
                h.game.data<StepsL8>().start = [&](Scene &scene)
                {
                    ProbeL8 &s = static_cast<ProbeL8 &>(scene);
                    s.placeCamera({0.0f, 1.8f, 0.5f}, {0.0f, 0.0f, 0.0f});
                    s.sunLight({-0.3f, -1.0f, -0.4f});
                    s.ambientLight(0.3f);
                    REQUIRE(s.object("props/floor").exists());
                    made = make(s);
                    made.setPosition({0.0, 0.35, 0.0});
                    made.setScale(0.5f);
                };
                h.start();
                REQUIRE(h.game.error().empty());
                REQUIRE(made.exists());
                auto image = h.picture();
                dump(image, api + "-l20-" + name);
                CHECK(h.application->device().validationErrorCount() == 0);
                const auto order = h.application->scene().renderGraph().executionOrder();
                CHECK(hasPass(order, "transmission") == (transmissive > 0));
                CHECK(h.application->scene().transmissionDrawCount() == transmissive);
                return image;
            };
            const auto sphere = [](ProbeL8 &s) { return s.sphere({.color = Color::white}); };
            const auto plain = shoot("plain", sphere, 0);
            // Une sphère ordinaire (instanciée) devient du verre : les images du fichier d'objet, à l'octet près.
            const auto glassFile = shoot("glass-file", [](ProbeL8 &s) { return s.object("props/glass"); }, 1);
            const auto glass = shoot("glass", [&](ProbeL8 &s) { return sphere(s).setTransmission(1.0f).setVolume(0.5f); }, 1);
            const auto tintedFile = shoot("tinted-file", [](ProbeL8 &s) { return s.object("props/tinted"); }, 1);
            const auto tinted = shoot(
                "tinted", [&](ProbeL8 &s) { return sphere(s).setVolume(0.5f, {0.2f, 0.9f, 0.3f}, 0.3f).setTransmission(1.0f, 1.3f); }, 1);
            const int dGlass = difference(glass, plain), dFile = difference(glass, glassFile), dTint = difference(tinted, glass),
                      dTintFile = difference(tinted, tintedFile);
            CHECK(dGlass > 20);
            CHECK(dFile <= 1);
            CHECK(dTint > 20);
            CHECK(dTintFile <= 1);
            // Une forme du fichier d'objet (déjà PBR) se règle de même : le verre teinté du fichier, rendu clair par l'API.
            const auto cleared =
                shoot("cleared", [](ProbeL8 &s) { return s.object("props/tinted").setTransmission(1.0f, 1.5f).setVolume(0.5f); }, 1);
            CHECK(difference(cleared, glassFile) <= 1);
            // Masque : blanc, le verre ; noir, opaque (le verre reste dans la passe « transmission », sans rien laisser passer). Sans
            // `setTransmission` avant, le facteur devient 1.
            const auto whiteMask =
                shoot("white-mask", [&](ProbeL8 &s) { return sphere(s).setVolume(0.5f).setTransmissionTexture(white); }, 1);
            const auto blackMask = shoot(
                "black-mask", [&](ProbeL8 &s) { return sphere(s).setTransmission(1.0f).setVolume(0.5f).setTransmissionTexture(black); }, 1);
            const auto unmasked = shoot(
                "unmasked", [&](ProbeL8 &s)
                { return sphere(s).setTransmission(1.0f).setVolume(0.5f).setTransmissionTexture(black).setTransmissionTexture(""); }, 1);
            const int dWhite = difference(whiteMask, glass), dBlack = difference(blackMask, glass), dUnmasked = difference(unmasked, glass);
            CHECK(dWhite <= 1);
            CHECK(dBlack > 20);
            CHECK(dUnmasked <= 1);
            // Transmission 0 : la forme garde son matériau PBR à elle, sans passe de transmission.
            (void)shoot("zero", [&](ProbeL8 &s) { return sphere(s).setTransmission(1.0f).setTransmission(0.0f); }, 0);
            // Un modèle glTF : tous ses matériaux, comme le fichier d'objet qui le rend verre.
            const auto ball = shoot("ball", [&](ProbeL8 &s) { return s.model((root / "props" / "ball.glb").string()); }, 0);
            const auto ballFile = shoot("glassball-file", [](ProbeL8 &s) { return s.object("props/glassball"); }, 1);
            const auto glassBall = shoot(
                "glassball",
                [&](ProbeL8 &s) { return s.model((root / "props" / "ball.glb").string()).setTransmission(1.0f).setVolume(0.4f); }, 1);
            const int dBall = difference(glassBall, ball), dBallFile = difference(glassBall, ballFile);
            CHECK(dBall > 20);
            CHECK(dBallFile <= 1);
            const auto ballBlack = shoot(
                "glassball-black",
                [&](ProbeL8 &s)
                {
                    return s.model((root / "props" / "ball.glb").string())
                        .setTransmission(1.0f)
                        .setVolume(0.4f)
                        .setTransmissionTexture(black);
                },
                1);
            CHECK(difference(ballBlack, glassBall) > 20);
            MESSAGE(api, ": glass vs plain ", dGlass, "/255, vs file ", dFile, ", tinted vs glass ", dTint, ", vs file ", dTintFile,
                    "; masks white ", dWhite, ", black ", dBlack, ", taken off ", dUnmasked, "; ball glass vs ball ", dBall, ", vs file ",
                    dBallFile);

            // Refus : une lumière, des nombres non finis, une image absente (journal, rien ne change).
            const std::size_t before =
                warnings("only the shapes and models") + warnings("finite numbers") + warnings("setTransmissionTexture: ");
            (void)shoot(
                "refused",
                [&](ProbeL8 &s)
                {
                    s.pointLight({0.0f, 2.0f, 0.0f}).setTransmission(1.0f);
                    const float nan = std::numeric_limits<float>::quiet_NaN();
                    return sphere(s).setTransmission(nan).setVolume(nan).setTransmissionTexture((root / "missing.png").string());
                },
                0);
            CHECK(warnings("only the shapes and models") + warnings("finite numbers") + warnings("setTransmissionTexture: ") == before + 4);
        }
    }

    // Revue de la PR #156 : le masque retiré ne change ni le facteur ni le volume ; après `setTransmission(0)`, un masque garde le 0 ;
    // le même masque n'est ajouté qu'une fois au modèle ; une image illisible est refusée avant tout changement, sur tous les
    // matériaux (modèle à deux matériaux).
    TEST_CASE("M10bis-L20 glass of the simple API (review of #156): taking the mask off keeps the factor, a mask after "
              "setTransmission(0) keeps 0, one texture per mask file, a refused mask changes no material")
    {
        REQUIRE_GPU_ALLOWED();
        tests::TempDir dir{"m10bis_l20_review"};
        const std::filesystem::path root = dir.path / "assets";
        std::filesystem::create_directories(root / "props");
        REQUIRE(orosmo::assets::saveGltf(blueBall(), root / "props" / "ball.glb").has_value());
        // La même boule en deux matériaux : l'hémisphère du haut (0) et celui du bas (1, la même couleur).
        orosmo::assets::Model halves = blueBall();
        {
            orosmo::assets::MeshPrimitive bottom = halves.meshes[0].primitives[0];
            const std::size_t half = (halves.meshes[0].primitives[0].indices.size() / 6 / 2) * 6;
            auto &top = halves.meshes[0].primitives[0].indices;
            bottom.indices.assign(top.begin() + static_cast<std::ptrdiff_t>(half), top.end());
            top.resize(half);
            bottom.material = 1;
            halves.meshes[0].primitives.push_back(std::move(bottom));
            halves.materials.push_back(halves.materials[0]);
        }
        REQUIRE(orosmo::assets::saveGltf(halves, root / "props" / "halves.glb").has_value());
        orosmo::renderer::Image stripes;
        stripes.width = stripes.height = 64;
        for (std::uint32_t y = 0; y < 64; ++y)
            for (std::uint32_t x = 0; x < 64; ++x)
            {
                const bool on = (x / 4) % 2 == 0;
                stripes.rgba.insert(stripes.rgba.end(),
                                    {std::uint8_t(on ? 240 : 20), std::uint8_t(on ? 200 : 40), std::uint8_t(on ? 40 : 160), 255});
            }
        REQUIRE(orosmo::renderer::savePng(stripes, root / "props" / "stripes.png").has_value());
        const auto flat = [](std::uint8_t v)
        {
            orosmo::renderer::Image image;
            image.width = image.height = 4;
            for (int i = 0; i < 16; ++i)
                image.rgba.insert(image.rgba.end(), {v, v, v, 255});
            return image;
        };
        REQUIRE(orosmo::renderer::savePng(flat(255), root / "props" / "white.png").has_value());
        REQUIRE(orosmo::renderer::savePng(flat(0), root / "props" / "black.png").has_value());
        const std::string white = (root / "props" / "white.png").string(), black = (root / "props" / "black.png").string();
        const std::string ballFile = (root / "props" / "ball.glb").string(), halvesFile = (root / "props" / "halves.glb").string();
        std::ofstream(root / "props" / "floor.object.json", std::ios::binary)
            << R"({"version":1,"shape":"plane","scale":[3,3,3],"material":{"texture":"stripes.png"}})";
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            const std::string api(rhi::toString(backend));
            CAPTURE(api);
            // `check` lit le modèle fait (nul pour une forme) après la première image.
            const auto shoot = [&](const std::string &name, const std::function<Entity(ProbeL8 &)> &make, std::uint32_t transmissive,
                                   const std::function<void(const orosmo::anim::AnimatedModel &)> &check = {})
            {
                DrivenL8 h(backend);
                h.game.setAssetFiles(AssetFiles::Sources).setAssetDirectory(root);
                Entity made{};
                h.game.data<StepsL8>().start = [&](Scene &scene)
                {
                    ProbeL8 &s = static_cast<ProbeL8 &>(scene);
                    s.placeCamera({0.0f, 1.8f, 0.5f}, {0.0f, 0.0f, 0.0f});
                    s.sunLight({-0.3f, -1.0f, -0.4f});
                    s.ambientLight(0.3f);
                    REQUIRE(s.object("props/floor").exists());
                    made = make(s);
                    made.setPosition({0.0, 0.35, 0.0});
                    made.setScale(0.5f);
                };
                h.start();
                REQUIRE(h.game.error().empty());
                REQUIRE(made.exists());
                auto image = h.picture();
                dump(image, api + "-l20-review-" + name);
                CHECK(h.application->device().validationErrorCount() == 0);
                CHECK(h.application->scene().transmissionDrawCount() == transmissive);
                if (check)
                {
                    const auto *component = std::as_const(h.application->world()).get(made, h.application->components().animatedModel);
                    REQUIRE(component != nullptr);
                    const orosmo::anim::AnimatedModel *model = h.application->animatedModel(component->model);
                    REQUIRE(model != nullptr);
                    check(*model);
                }
                return image;
            };
            const auto sphere = [](ProbeL8 &s) { return s.sphere({.color = Color::white}); };
            // (d) Forme : après `setTransmission(0)`, un masque (puis son retrait) garde le 0 : pas de verre.
            const auto zero = shoot("zero", [&](ProbeL8 &s) { return sphere(s).setTransmission(0.0f); }, 0);
            const auto zeroMask =
                shoot("zero-mask", [&](ProbeL8 &s) { return sphere(s).setTransmission(0.0f).setTransmissionTexture(white); }, 0);
            const auto zeroOff = shoot(
                "zero-mask-off",
                [&](ProbeL8 &s) { return sphere(s).setTransmission(0.0f).setTransmissionTexture(white).setTransmissionTexture(""); }, 0);
            CHECK(difference(zeroMask, zero) == 0);
            CHECK(difference(zeroOff, zero) == 0);
            // Retirer un masque jamais posé d'une forme ordinaire : rien ne change.
            const auto plain = shoot("plain", sphere, 0);
            CHECK(difference(shoot("plain-off", [&](ProbeL8 &s) { return sphere(s).setTransmissionTexture(""); }, 0), plain) == 0);
            // (d) Modèle : un volume puis le retrait d'un masque ne font pas de verre (avant la revue : facteur 1) ; un masque après
            // `setTransmission(0)` non plus.
            const std::size_t ownTextures = blueBall().textures.size();
            const auto ball = shoot("ball", [&](ProbeL8 &s) { return s.model(ballFile); }, 0);
            const auto ballOff = shoot(
                "ball-volume-off", [&](ProbeL8 &s) { return s.model(ballFile).setVolume(0.4f).setTransmissionTexture(""); }, 0,
                [&](const orosmo::anim::AnimatedModel &model)
                {
                    REQUIRE(model.model().materials[0].transmission.has_value() == false);
                    CHECK(model.model().textures.size() == ownTextures);
                });
            CHECK(difference(ballOff, ball) == 0);
            const auto ballZero = shoot(
                "ball-zero-mask", [&](ProbeL8 &s) { return s.model(ballFile).setTransmission(0.0f).setTransmissionTexture(white); }, 0,
                [](const orosmo::anim::AnimatedModel &model)
                {
                    REQUIRE(model.model().materials[0].transmission.has_value());
                    CHECK(model.model().materials[0].transmission->factor == 0.0f);
                    CHECK(model.model().materials[0].transmission->texture.valid());
                });
            CHECK(difference(ballZero, ball) == 0);
            // (c) Masques alternés : une texture par fichier, pas plus.
            const auto glassBall =
                shoot("ball-glass", [&](ProbeL8 &s) { return s.model(ballFile).setTransmission(1.0f).setVolume(0.4f); }, 1);
            const auto alternated = shoot(
                "ball-alternated",
                [&](ProbeL8 &s)
                {
                    Entity e = s.model(ballFile).setTransmission(1.0f).setVolume(0.4f);
                    for (int i = 0; i < 3; ++i)
                        e.setTransmissionTexture(black).setTransmissionTexture(white);
                    return e;
                },
                1, [&](const orosmo::anim::AnimatedModel &model) { CHECK(model.model().textures.size() == ownTextures + 2); });
            CHECK(difference(alternated, glassBall) <= 1); // le dernier masque, blanc : le verre sans masque
            // (e) Deux matériaux en verre, puis une image illisible : refusée avant tout changement (les deux matériaux, aucune
            // texture ajoutée), l'image est celle du verre.
            const auto halvesGlass =
                shoot("halves-glass", [&](ProbeL8 &s) { return s.model(halvesFile).setTransmission(1.0f).setVolume(0.4f); }, 2);
            const auto halvesRefused = shoot(
                "halves-refused",
                [&](ProbeL8 &s)
                {
                    return s.model(halvesFile)
                        .setTransmission(1.0f)
                        .setVolume(0.4f)
                        .setTransmissionTexture((root / "missing.png").string());
                },
                2,
                [&](const orosmo::anim::AnimatedModel &model)
                {
                    REQUIRE(model.model().materials.size() == 2);
                    for (const auto &material : model.model().materials)
                    {
                        REQUIRE(material.transmission.has_value());
                        CHECK(material.transmission->factor == 1.0f);
                        CHECK_FALSE(material.transmission->texture.valid());
                    }
                    CHECK(model.model().textures.size() == ownTextures);
                });
            CHECK(difference(halvesRefused, halvesGlass) == 0);
            CHECK(difference(halvesGlass, ball) > 20);
        }
    }

    TEST_CASE("M10bis-L20 pictures of the glass of the simple API for the devlog (OROSMO_TEST_DUMP=<folder> ; skipped without it)")
    {
        REQUIRE_GPU_ALLOWED();
        const char *folder = std::getenv("OROSMO_TEST_DUMP");
        if (folder == nullptr || *folder == '\0')
            return;
        tests::TempDir dir{"m10bis_l20_pictures"};
        const std::filesystem::path root = dir.path / "assets";
        std::filesystem::create_directories(root / "props");
        orosmo::renderer::Image stripes, mask;
        stripes.width = stripes.height = mask.width = mask.height = 64;
        for (std::uint32_t y = 0; y < 64; ++y)
            for (std::uint32_t x = 0; x < 64; ++x)
            {
                const bool on = (x / 4) % 2 == 0;
                stripes.rgba.insert(stripes.rgba.end(),
                                    {std::uint8_t(on ? 240 : 20), std::uint8_t(on ? 200 : 40), std::uint8_t(on ? 40 : 160), 255});
                const std::uint8_t m = (y / 16) % 2 == 0 ? 255 : 0; // bandes horizontales : verre, opaque
                mask.rgba.insert(mask.rgba.end(), {m, m, m, 255});
            }
        REQUIRE(orosmo::renderer::savePng(stripes, root / "props" / "stripes.png").has_value());
        REQUIRE(orosmo::renderer::savePng(mask, root / "props" / "bands.png").has_value());
        std::ofstream(root / "props" / "floor.object.json", std::ios::binary)
            << R"({"version":1,"shape":"plane","scale":[3,3,3],"material":{"texture":"stripes.png"}})";
        const std::string bands = (root / "props" / "bands.png").string();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            const std::string api(rhi::toString(backend));
            const auto shoot = [&](const std::string &name, const std::function<void(Entity)> &glass)
            {
                DrivenL8 h(backend, 384);
                h.game.setAssetFiles(AssetFiles::Sources).setAssetDirectory(root);
                h.game.data<StepsL8>().start = [&](Scene &scene)
                {
                    ProbeL8 &s = static_cast<ProbeL8 &>(scene);
                    s.placeCamera({0.0f, 1.4f, 1.2f}, {0.0f, 0.2f, 0.0f});
                    s.sunLight({-0.3f, -1.0f, -0.4f});
                    s.ambientLight(0.3f);
                    REQUIRE(s.object("props/floor").exists());
                    Entity ball = s.sphere({.position = {0.0f, 0.4f, 0.0f}, .size = Vec3{0.7f}, .color = Color::white});
                    glass(ball);
                };
                h.start();
                REQUIRE(h.game.error().empty());
                dump(h.picture(), api + "-l20-picture-" + name);
                CHECK(h.application->device().validationErrorCount() == 0);
            };
            shoot("plain", [](Entity) {});
            shoot("glass", [](Entity e) { e.setTransmission(1.0f).setVolume(0.6f); });
            shoot("tinted", [](Entity e) { e.setTransmission(1.0f, 1.3f).setVolume(0.6f, {0.2f, 0.9f, 0.3f}, 0.3f); });
            shoot("mask", [&](Entity e) { e.setTransmission(1.0f).setVolume(0.6f).setTransmissionTexture(bands); });
        }
    }
}
