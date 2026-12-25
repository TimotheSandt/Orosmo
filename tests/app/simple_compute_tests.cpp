// API-42 : compute shaders in the simple API (orosmo/app/simple_compute.hpp). A kernel against a CPU reference, several runs of a
// picture in the order of the calls, ping-pong (`swap`), asynchronous `read` (called once, later, with the right values), a GPU image
// shown on a shape (and followed through a swap), a plane displaced by a GPU image, `addEffect` (and `remove`), the clean refusal of
// a program that does not compile, hot reload. GPU (headless), OpenGL and Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/image.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;
namespace fs = std::filesystem;

namespace
{

app::ApplicationSettings settings42(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "api-42 test";
    s.width = 160;
    s.height = 120;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = 100000;
    s.clock = clock;
    return s;
}

struct Steps42
{
    std::function<void(Scene &)> start;
    std::function<void(Scene &)> update;
};

struct Probe42 : Scene
{
    void start() override
    {
        if (data<Steps42>().start)
            data<Steps42>().start(*this);
    }
    void update(float) override
    {
        if (data<Steps42>().update)
            data<Steps42>().update(*this);
    }
    using Scene::addEffect;
    using Scene::ambientLight;
    using Scene::areaLight;
    using Scene::compute;
    using Scene::computeAvailable;
    using Scene::gpuBuffer;
    using Scene::gpuImage;
    using Scene::heightPlane;
    using Scene::placeCamera;
    using Scene::plane;
};

// A folder of assets of its own, `shaders/` in it.
struct Assets42
{
    fs::path root;
    explicit Assets42(const std::string &name)
    {
        root = fs::temp_directory_path() / ("orosmo-api42-" + name);
        fs::remove_all(root);
        fs::create_directories(root / "shaders");
    }
    ~Assets42()
    {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
    // Writes `assets/shaders/<name>` ; its date moves forward : the hot reload sees it even on a coarse clock.
    void write(const std::string &name, const std::string &text, int secondsLater = 0) const
    {
        const fs::path file = root / "shaders" / name;
        {
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << text;
        }
        if (secondsLater != 0)
            fs::last_write_time(file, fs::file_time_type::clock::now() + std::chrono::seconds(secondsLater));
    }
};

struct Driven42
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    Driven42(rhi::Backend backend, const fs::path &assets) : game(settings42(backend, &clock), 0, nullptr, GameBuild::Debug)
    {
        game.setAssetDirectory(assets);
        game.addScene<Probe42>("probe");
    }
    ~Driven42() { game.detach(); }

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
    void frames(int count)
    {
        for (int i = 0; i < count; ++i)
        {
            clock.advance(std::chrono::microseconds(16667));
            auto frame = application->frame();
            INFO((frame ? std::string() : frame.error().message));
            REQUIRE(frame.has_value());
        }
    }
    orosmo::renderer::Image picture()
    {
        auto image = application->readOutput();
        REQUIRE(image.has_value());
        return *image;
    }
    std::uint64_t validationErrors() { return application->device().validationErrorCount(); }
};

// The rgba of a pixel of `image`.
std::array<int, 4> pixel(const orosmo::renderer::Image &image, std::uint32_t x, std::uint32_t y)
{
    const std::size_t at = (static_cast<std::size_t>(y) * image.width + x) * 4;
    return {image.rgba[at], image.rgba[at + 1], image.rgba[at + 2], image.rgba[at + 3]};
}

// Pixels whose red is strong and green and blue weak (a red object lit by a white ambient light).
std::size_t reddish(const orosmo::renderer::Image &image, std::uint32_t firstRow, std::uint32_t lastRow)
{
    std::size_t count = 0;
    for (std::uint32_t y = firstRow; y < lastRow; ++y)
        for (std::uint32_t x = 0; x < image.width; ++x)
        {
            const auto p = pixel(image, x, y);
            if (p[0] > 120 && p[1] < 60 && p[2] < 60)
                ++count;
        }
    return count;
}

// out[i] = in[i] * scale + offset (named parameters) ; 64 threads a group.
const char *kAffine = R"(#version 450
layout(local_size_x = 64) in;
layout(set = 0, binding = 0, std430) readonly buffer In { float values[]; } src;
layout(set = 0, binding = 1, std430) writeonly buffer Out { float values[]; } dst;
layout(push_constant) uniform Params { float scale; float offset; uint count; } p;
void main()
{
    const uint i = gl_GlobalInvocationID.x;
    if (i < p.count)
        dst.values[i] = src.values[i] * p.scale + p.offset;
}
)";

// x[i] = x[i] * mul + add.
const char *kMulAdd = R"(#version 450
layout(local_size_x = 64) in;
layout(set = 0, binding = 0, std430) buffer Values { float values[]; } x;
layout(push_constant) uniform Params { float mul; float add; } p;
void main()
{
    const uint i = gl_GlobalInvocationID.x;
    if (i < uint(x.values.length()))
        x.values[i] = x.values[i] * p.mul + p.add;
}
)";

// Ping-pong on images : next = previous + 1 (R32F).
const char *kStep = R"(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0, r32f) readonly uniform image2D previous;
layout(set = 0, binding = 1, r32f) writeonly uniform image2D next;
void main()
{
    const ivec2 at = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(at, imageSize(next))))
        return;
    imageStore(next, at, vec4(imageLoad(previous, at).r + 1.0));
}
)";

// Fills an RGBA8 image with one colour.
const char *kFill = R"(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0, rgba8) writeonly uniform image2D target;
layout(push_constant) uniform Params { vec4 color; } p;
void main()
{
    const ivec2 at = ivec2(gl_GlobalInvocationID.xy);
    if (all(lessThan(at, imageSize(target))))
        imageStore(target, at, p.color);
}
)";

// Fills an R32F image with one height.
const char *kHeights = R"(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0, r32f) writeonly uniform image2D heights;
layout(push_constant) uniform Params { float height; } p;
void main()
{
    const ivec2 at = ivec2(gl_GlobalInvocationID.xy);
    if (all(lessThan(at, imageSize(heights))))
        imageStore(heights, at, vec4(p.height));
}
)";

// The effect contract : slot 0 the picture, slot 1 the result ; here a green tint.
const char *kGreen = R"(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 0, binding = 1, OROSMO_EFFECT_FORMAT) writeonly uniform image2D result;
layout(push_constant) uniform Params { float amount; } p;
void main()
{
    const ivec2 at = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(at, imageSize(result))))
        return;
    const vec4 c = texelFetch(scene, at, 0);
    imageStore(result, at, vec4(mix(c.rgb, vec3(0.0, 1.0, 0.0), p.amount), 1.0));
}
)";

// Writes `value` in x[0].
std::string constantKernel(int value)
{
    return "#version 450\nlayout(local_size_x = 1) in;\nlayout(set = 0, binding = 0, std430) buffer Values { float values[]; } x;\n"
           "void main() { x.values[0] = " +
           std::to_string(value) + ".0; }\n";
}

// A block of code of the guide (site/.../calcul-gpu.md) by its title : the shaders of the erosion example, run as the reader
// copies them.
std::string guideBlock(const std::string &title)
{
    std::ifstream in(tests::repoRoot(__FILE__) / "site" / "src" / "content" / "docs" / "guides" / "application" / "calcul-gpu.md");
    std::string line, text;
    bool inside = false;
    while (std::getline(in, line))
    {
        if (!inside)
            inside = line.rfind("```", 0) == 0 && line.find("title=\"" + title + "\"") != std::string::npos;
        else if (line.rfind("```", 0) == 0)
            return text;
        else
            text += line + "\n";
    }
    return {};
}

// The same erosion on the CPU (assets/shaders/erosion.comp of the guide), in float.
struct CellRef
{
    float height = 0.0f;
    float water = 0.0f;
    float sediment = 0.0f;
    float unused = 0.0f;
};
struct ErosionParams
{
    std::uint32_t size;
    float rain, flow, capacity, erosion, deposit, evaporation;
};
std::vector<CellRef> erosionStep(const std::vector<CellRef> &now, const ErosionParams &p)
{
    const int n = static_cast<int>(p.size);
    const int dx[4] = {1, -1, 0, 0};
    const int dy[4] = {0, 0, 1, -1};
    const auto inside = [n](int x, int y) { return x >= 0 && y >= 0 && x < n && y < n; };
    const auto at = [&](int x, int y) -> const CellRef & { return now[static_cast<std::size_t>(y * n + x)]; };
    const auto outflow = [&](int x, int y, int d)
    {
        const CellRef &self = at(x, y);
        const float level = self.height + self.water;
        float drops[4];
        float total = 0.0f;
        for (int i = 0; i < 4; ++i)
        {
            drops[i] = 0.0f;
            if (inside(x + dx[i], y + dy[i]))
            {
                const CellRef &other = at(x + dx[i], y + dy[i]);
                drops[i] = std::max(level - (other.height + other.water), 0.0f) * p.flow;
            }
            total += drops[i];
        }
        return total > 0.0f ? drops[d] * std::min(1.0f, self.water / total) : 0.0f;
    };
    std::vector<CellRef> next(now.size());
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
        {
            CellRef cell = at(x, y);
            float sent = 0.0f, received = 0.0f, sedimentIn = 0.0f;
            for (int i = 0; i < 4; ++i)
            {
                sent += outflow(x, y, i);
                if (!inside(x + dx[i], y + dy[i]))
                    continue;
                const float came = outflow(x + dx[i], y + dy[i], i ^ 1);
                const CellRef &other = at(x + dx[i], y + dy[i]);
                received += came;
                sedimentIn += other.water > 0.0f ? other.sediment * came / other.water : 0.0f;
            }
            const float sedimentOut = cell.water > 0.0f ? cell.sediment * sent / cell.water : 0.0f;
            cell.water += received - sent + p.rain;
            cell.sediment += sedimentIn - sedimentOut;
            const float carried = p.capacity * (received + sent);
            if (cell.sediment < carried)
            {
                const float taken = p.erosion * (carried - cell.sediment);
                cell.height -= taken;
                cell.sediment += taken;
            }
            else
            {
                const float laid = p.deposit * (cell.sediment - carried);
                cell.height += laid;
                cell.sediment -= laid;
            }
            cell.water *= 1.0f - p.evaporation;
            next[static_cast<std::size_t>(y * n + x)] = cell;
        }
    return next;
}

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-42 a compute program gives what the CPU computes ; params by name and by struct")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            Assets42 assets("affine");
            assets.write("affine.comp", kAffine);
            Driven42 d(backend, assets.root);
            constexpr std::size_t kCount = 1000;
            std::vector<float> input(kCount);
            for (std::size_t i = 0; i < kCount; ++i)
                input[i] = static_cast<float>(i) * 0.25f - 40.0f;
            std::vector<float> named, raw;
            int calls = 0;
            d.game.data<Steps42>().start = [&](Scene &scene)
            {
                auto &s = static_cast<Probe42 &>(scene);
                REQUIRE(s.computeAvailable());
                Compute affine = s.compute("shaders/affine.comp");
                REQUIRE(affine.ok());
                CHECK(affine.localSize() == std::array<std::uint32_t, 3>{64, 1, 1});
                GpuBuffer in = s.gpuBuffer<float>(kCount);
                GpuBuffer out = s.gpuBuffer<float>(kCount);
                GpuBuffer out2 = s.gpuBuffer<float>(kCount);
                CHECK(in.count() == kCount);
                CHECK(in.elementSize() == sizeof(float));
                in.write(input);
                affine.bind(0, in).bind(1, out).set("scale", 3).set("offset", 0.5f).set("count", kCount).runOver(kCount);
                out.read(
                    [&](std::span<const float> values)
                    {
                        named.assign(values.begin(), values.end());
                        ++calls;
                    });
                struct Params
                {
                    float scale;
                    float offset;
                    std::uint32_t count;
                };
                Compute again = s.compute("shaders/affine.comp");
                again.bind(0, in).bind(1, out2).params(Params{-2.0f, 1.0f, 500}).run(16);
                out2.read(
                    [&](std::span<const float> values)
                    {
                        raw.assign(values.begin(), values.end());
                        ++calls;
                    });
            };
            d.start();
            d.frames(6);
            CHECK(calls == 2);
            REQUIRE(named.size() == kCount);
            REQUIRE(raw.size() == kCount);
            for (std::size_t i = 0; i < kCount; ++i)
            {
                CHECK(named[i] == doctest::Approx(input[i] * 3.0f + 0.5f));
                // Only the first 500 by `count` ; the rest stays zero.
                CHECK(raw[i] == doctest::Approx(i < 500 ? input[i] * -2.0f + 1.0f : 0.0f));
            }
            CHECK(d.game.error().empty());
            CHECK(d.validationErrors() == 0);
        }
    }

    TEST_CASE("API-42 the runs of a picture follow the order of the calls ; a read is called once, pictures later")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            Assets42 assets("order");
            assets.write("muladd.comp", kMulAdd);
            Driven42 d(backend, assets.root);
            std::vector<float> got;
            int calls = 0;
            std::uint64_t frameOfRun = 0;
            std::uint64_t frameOfCall = 0;
            d.game.data<Steps42>().start = [&](Scene &scene)
            {
                auto &s = static_cast<Probe42 &>(scene);
                Compute step = s.compute("shaders/muladd.comp");
                GpuBuffer x = s.gpuBuffer<float>(128);
                step.bind(0, x);
                // ((0 + 1) * 3 + 2) * 0.5 = 2.5 ; any other order gives another number.
                step.set("mul", 1).set("add", 1).run(2);
                step.set("mul", 3).set("add", 2).run(2);
                step.set("mul", 0.5f).set("add", 0).run(2);
                x.read(
                    [&](std::span<const float> values)
                    {
                        got.assign(values.begin(), values.end());
                        ++calls;
                        frameOfCall = d.application->frameIndex();
                    });
                frameOfRun = d.application->frameIndex();
                CHECK(calls == 0); // never at once
            };
            d.start();
            d.frames(1);
            CHECK(calls == 0);
            d.frames(8);
            CHECK(calls == 1);
            // Delivered `framesInFlight + 1` pictures after the picture that ran it, at the start of a picture.
            CHECK(frameOfCall - frameOfRun == d.application->device().framesInFlight() + 1);
            REQUIRE(got.size() == 128);
            for (const float v : got)
                CHECK(v == doctest::Approx(2.5f));
            CHECK(d.game.error().empty());
            CHECK(d.validationErrors() == 0);
        }
    }

    TEST_CASE("API-42 ping-pong : swap(a, b) between the runs of a picture, and across pictures")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            Assets42 assets("pingpong");
            assets.write("step.comp", kStep);
            Driven42 d(backend, assets.root);
            std::vector<float> got;
            struct Kept
            {
                Compute step;
                GpuImage a, b;
            };
            auto kept = std::make_shared<Kept>();
            auto steps = [kept](int count)
            {
                for (int i = 0; i < count; ++i)
                {
                    kept->step.bind(0, kept->a).bind(1, kept->b).runOver(kept->a.width(), kept->a.height());
                    swap(kept->a, kept->b); // the newest is `a` again
                }
            };
            d.game.data<Steps42>().start = [&](Scene &scene)
            {
                auto &s = static_cast<Probe42 &>(scene);
                kept->step = s.compute("shaders/step.comp");
                kept->a = s.gpuImage(20, 12, GpuFormat::R32F);
                kept->b = s.gpuImage(20, 12, GpuFormat::R32F);
                CHECK(kept->a.format() == GpuFormat::R32F);
                steps(7);
            };
            int updates = 0;
            d.game.data<Steps42>().update = [&](Scene &)
            {
                if (++updates <= 3)
                    steps(1); // three pictures, one step each : 10 in all
                if (updates == 3)
                    kept->a.read([&](std::span<const float> v) { got.assign(v.begin(), v.end()); });
            };
            d.start();
            d.frames(8);
            REQUIRE(got.size() == 20u * 12u);
            for (const float v : got)
                CHECK(v == doctest::Approx(10.0f));
            CHECK(d.game.error().empty());
            CHECK(d.validationErrors() == 0);
            kept.reset();
        }
    }

    TEST_CASE("API-42 a GPU image is the texture of a shape, with no CPU ; a swap is followed")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            Assets42 assets("shown");
            assets.write("fill.comp", kFill);
            Driven42 d(backend, assets.root);
            struct Kept
            {
                GpuImage shown, other;
            };
            auto kept = std::make_shared<Kept>();
            d.game.data<Steps42>().start = [&](Scene &scene)
            {
                auto &s = static_cast<Probe42 &>(scene);
                Compute fill = s.compute("shaders/fill.comp");
                kept->shown = s.gpuImage(16, 16);
                kept->other = s.gpuImage(16, 16, GpuFormat::RGBA8);
                fill.bind(0, kept->shown).set("color", Vec4{1.0f, 0.0f, 0.0f, 1.0f}).runOver(16, 16);
                fill.bind(0, kept->other).set("color", Vec4{0.0f, 0.0f, 1.0f, 1.0f}).runOver(16, 16);
                s.plane({.size = {40.0f, 1.0f, 40.0f}, .image = kept->shown});
                s.ambientLight(1.0f);
                s.placeCamera({0.0f, 5.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            d.frames(3);
            const auto red = pixel(d.picture(), 80, 60);
            CHECK(red[0] > 150);
            CHECK(red[1] < 40);
            CHECK(red[2] < 40);
            swap(kept->shown, kept->other);
            d.frames(2);
            const auto blue = pixel(d.picture(), 80, 60);
            CHECK(blue[0] < 40);
            CHECK(blue[2] > 150);
            CHECK(d.game.error().empty());
            CHECK(d.validationErrors() == 0);
            kept.reset();
        }
    }

    TEST_CASE("API-42 heightPlane : a plane raised by a GPU image, lit")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            Assets42 assets("plane");
            assets.write("heights.comp", kHeights);
            auto picture = [&](float height)
            {
                Driven42 d(backend, assets.root);
                d.game.data<Steps42>().start = [&](Scene &scene)
                {
                    auto &s = static_cast<Probe42 &>(scene);
                    GpuImage heights = s.gpuImage(32, 32, GpuFormat::R32F);
                    s.compute("shaders/heights.comp").bind(0, heights).set("height", height).runOver(32, 32);
                    const Entity e = s.heightPlane(heights, {.size = {8.0f, 3.0f, 8.0f}, .color = Color::red, .resolution = 16});
                    CHECK(!e.isNull());
                    s.ambientLight(1.0f);
                    // From the side, a little above the ground : the raised plane hides the top of the picture.
                    s.placeCamera({0.0f, 1.5f, 10.0f}, {0.0f, 1.5f, 0.0f});
                };
                d.start();
                d.frames(3);
                CHECK(d.game.error().empty());
                CHECK(d.validationErrors() == 0);
                return d.picture();
            };
            const auto flat = picture(0.0f);
            const auto raised = picture(1.0f);
            const std::size_t topFlat = reddish(flat, 0, 50);
            const std::size_t topRaised = reddish(raised, 0, 50);
            CAPTURE(topFlat);
            CAPTURE(topRaised);
            CHECK(topFlat == 0);
            CHECK(topRaised > 300);
        }
    }

    TEST_CASE("G1463 heightPlane : its tiles cover the whole plane at any resolution ; out of the picture it is not drawn")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            Assets42 assets("plane-tiles");
            assets.write("heights.comp", kHeights);
            // One cell, one tile exactly, one tile and a cell, several tiles : the same plane seen from above, no hole.
            const auto seen = [&](std::uint32_t resolution, bool away, bool lamp)
            {
                Driven42 d(backend, assets.root);
                d.game.data<Steps42>().start = [&](Scene &scene)
                {
                    auto &s = static_cast<Probe42 &>(scene);
                    const GpuImage heights = s.gpuImage(32, 32, GpuFormat::RGBA8); // all at 0 : flat, its height known to stay in [0, 1]
                    const Entity e = s.heightPlane(heights, {.size = {6.0f, 3.0f, 6.0f}, .color = Color::red, .resolution = resolution});
                    CHECK(!e.isNull());
                    s.ambientLight(1.0f);
                    if (lamp) // the program with the calculation of area lights
                        s.areaLight({0.0f, 40.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 0.5f, 0.5f, Color::white, 0.01f, 5.0f);
                    s.placeCamera({0.0f, 6.0f, 0.01f}, {0.0f, away ? 12.0f : 0.0f, 0.0f});
                };
                d.start();
                d.frames(3);
                CHECK(d.game.error().empty());
                CHECK(d.validationErrors() == 0);
                const auto picture = d.picture();
                return reddish(picture, 0, picture.height);
            };
            const std::size_t whole = seen(2, false, false);
            CHECK(whole > 1000);
            for (const std::uint32_t resolution : {16u, 17u, 18u, 40u})
            {
                CAPTURE(resolution);
                const std::size_t now = seen(resolution, false, false);
                CHECK(now + 4 >= whole);
                CHECK(now <= whole + 4);
            }
            const std::size_t lit = seen(18, false, true);
            CHECK(lit + 4 >= whole);
            CHECK(seen(17, true, false) == 0);
        }
    }

    TEST_CASE("G1463 heightPlane far from the origin with a camera-relative drawing : what the picture shows is not left out")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            Assets42 assets("plane-far");
            assets.write("heights.comp", kHeights);
            const auto seen = [&](float far)
            {
                Driven42 d(backend, assets.root);
                d.game.data<Steps42>().start = [&](Scene &scene)
                {
                    auto &s = static_cast<Probe42 &>(scene);
                    const GpuImage heights = s.gpuImage(32, 32, GpuFormat::RGBA8);
                    // Seen mostly along z. At a hundred million metres a float moves by 8 m : `position + direction` loses the direction's
                    // z.
                    const Entity e = s.heightPlane(
                        heights,
                        {.position = {16.0f, -16.0f, far + 48.0f}, .size = {16.0f, 1.0f, 16.0f}, .color = Color::red, .resolution = 16});
                    CHECK(!e.isNull());
                    s.ambientLight(1.0f);
                    s.placeCamera({0.0f, 0.0f, far}, {16.0f, -16.0f, far + 48.0f});
                };
                d.start();
                d.application->scene().setCameraRelative(true);
                d.frames(3);
                CHECK(d.game.error().empty());
                CHECK(d.validationErrors() == 0);
                const auto picture = d.picture();
                return reddish(picture, 0, picture.height);
            };
            const std::size_t near = seen(0.0f);
            CHECK(near > 100);
            CHECK(seen(1.0e8f) == near);
        }
    }

    TEST_CASE("API-42 addEffect changes the picture of the scene ; remove gives it back")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            Assets42 assets("effect");
            assets.write("green.comp", kGreen);
            Driven42 d(backend, assets.root);
            Effect effect;
            d.game.data<Steps42>().start = [&](Scene &scene)
            {
                auto &s = static_cast<Probe42 &>(scene);
                s.plane({.size = {40.0f, 1.0f, 40.0f}, .color = Color::red});
                s.ambientLight(1.0f);
                s.placeCamera({0.0f, 5.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
                effect = s.addEffect("shaders/green.comp");
                CHECK(effect.ok());
                effect.set("amount", 1.0f);
            };
            d.start();
            d.frames(3);
            const auto green = pixel(d.picture(), 80, 60);
            CHECK(green[0] < 40);
            CHECK(green[1] > 200);
            effect.set("amount", 0.5f);
            d.frames(2);
            const auto half = pixel(d.picture(), 80, 60);
            CHECK(half[0] > 60);
            CHECK(half[1] > 60);
            effect.remove();
            CHECK(!effect.ok());
            d.frames(2);
            const auto red = pixel(d.picture(), 80, 60);
            CHECK(red[0] > 150);
            CHECK(red[1] < 80); // Color::red : green 0.18
            CHECK(d.game.error().empty());
            CHECK(d.validationErrors() == 0);
            effect = {};
        }
    }

    TEST_CASE("API-42 a program that does not compile : an empty Compute, file:line in the error, the game goes on ; reload")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            Assets42 assets("reload");
            assets.write("broken.comp", "#version 450\nlayout(local_size_x = 1) in;\nvoid main() { undeclared = 1; }\n");
            assets.write("value.comp", constantKernel(1));
            Driven42 d(backend, assets.root);
            struct Kept
            {
                Compute broken, value, missing;
                GpuBuffer x;
            };
            auto kept = std::make_shared<Kept>();
            std::vector<float> got;
            d.game.data<Steps42>().start = [&](Scene &scene)
            {
                auto &s = static_cast<Probe42 &>(scene);
                kept->broken = s.compute("shaders/broken.comp");
                kept->value = s.compute("shaders/value.comp");
                kept->missing = s.compute("shaders/none.comp");
                kept->x = s.gpuBuffer<float>(1);
            };
            d.game.data<Steps42>().update = [&](Scene &)
            {
                kept->broken.bind(0, kept->x).run(1); // logged once, nothing run
                kept->value.bind(0, kept->x).run(1);
            };
            d.start();
            CHECK(!kept->broken.ok());
            CHECK(!kept->broken);
            CHECK(kept->broken.error().find("broken.comp:3") != std::string::npos);
            CHECK(!kept->missing.ok());
            CHECK(kept->missing.error().find("not found") != std::string::npos);
            REQUIRE(kept->value.ok());
            d.frames(3);
            CHECK(d.game.error().empty()); // the game goes on
            auto readValue = [&]
            {
                got.clear();
                kept->x.read([&](std::span<const float> v) { got.assign(v.begin(), v.end()); });
                d.frames(5);
                REQUIRE(got.size() == 1);
                return got[0];
            };
            CHECK(readValue() == doctest::Approx(1.0f));

            // The file changes : the next pictures run the new program.
            assets.write("value.comp", constantKernel(2), 2);
            d.frames(2);
            CHECK(readValue() == doctest::Approx(2.0f));

            // The broken program, fixed : compiled again, then run.
            assets.write("broken.comp", constantKernel(7), 2);
            d.frames(2);
            CHECK(kept->broken.ok());
            kept->value = {}; // only the fixed one writes now
            d.game.data<Steps42>().update = [&](Scene &) { kept->broken.bind(0, kept->x).run(1); };
            d.frames(1);
            CHECK(readValue() == doctest::Approx(7.0f));
            CHECK(d.game.error().empty());
            CHECK(d.validationErrors() == 0);
            kept.reset();
        }
    }
    TEST_CASE("API-42 the erosion of the guide : its shaders, read in the page, give what the CPU computes")
    {
        const std::string erosion = guideBlock("assets/shaders/erosion.comp");
        const std::string terrain = guideBlock("assets/shaders/terrain.comp");
        REQUIRE(erosion.find("#version 450") == 0);
        REQUIRE(terrain.find("#version 450") == 0);
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            Assets42 assets("erosion");
            assets.write("erosion.comp", erosion);
            assets.write("terrain.comp", terrain);
            Driven42 d(backend, assets.root);
            constexpr std::uint32_t kSize = 32;
            constexpr int kSteps = 12;
            const ErosionParams params{kSize, 0.0005f, 0.2f, 0.8f, 0.3f, 0.3f, 0.01f};
            std::vector<CellRef> ground(kSize * kSize);
            for (std::uint32_t y = 0; y < kSize; ++y)
                for (std::uint32_t x = 0; x < kSize; ++x)
                {
                    const float u = static_cast<float>(x) / kSize - 0.5f;
                    const float v = static_cast<float>(y) / kSize - 0.5f;
                    ground[y * kSize + x].height =
                        0.6f * std::exp(-12.0f * (u * u + v * v)) + 0.05f * std::sin(23.0f * u) * std::cos(19.0f * v);
                    ground[y * kSize + x].water = 0.01f; // already wet : the first steps move water and sediment
                }
            std::vector<CellRef> gotCells;
            std::vector<float> gotHeights;
            struct Kept
            {
                Compute step, terrain;
                GpuBuffer cells, next;
                GpuImage heights, colors;
            };
            auto kept = std::make_shared<Kept>();
            d.game.data<Steps42>().start = [&](Scene &scene)
            {
                auto &s = static_cast<Probe42 &>(scene);
                Kept &k = *kept;
                k.step = s.compute("shaders/erosion.comp");
                k.terrain = s.compute("shaders/terrain.comp");
                REQUIRE(k.step.ok());
                REQUIRE(k.terrain.ok());
                k.cells = s.gpuBuffer<CellRef>(kSize * kSize);
                k.next = s.gpuBuffer<CellRef>(kSize * kSize);
                k.heights = s.gpuImage(kSize, kSize, GpuFormat::R32F);
                k.colors = s.gpuImage(kSize, kSize, GpuFormat::RGBA8);
                k.cells.write(ground);
                k.step.set("size", params.size).set("rain", params.rain).set("flow", params.flow).set("capacity", params.capacity);
                k.step.set("erosion", params.erosion).set("deposit", params.deposit).set("evaporation", params.evaporation);
                for (int i = 0; i < kSteps; ++i)
                {
                    k.step.bind(0, k.cells).bind(1, k.next).runOver(kSize, kSize);
                    swap(k.cells, k.next);
                }
                k.terrain.set("size", kSize).bind(0, k.cells).bind(1, k.heights).bind(2, k.colors).runOver(kSize, kSize);
                k.cells.read([&](std::span<const CellRef> c) { gotCells.assign(c.begin(), c.end()); });
                k.heights.read([&](std::span<const float> h) { gotHeights.assign(h.begin(), h.end()); });
                s.heightPlane(k.heights, {.size = {20.0f, 4.0f, 20.0f}, .colors = k.colors});
                s.ambientLight(0.5f);
                s.placeCamera({0.0f, 14.0f, 22.0f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            d.frames(6);
            REQUIRE(gotCells.size() == kSize * kSize);
            REQUIRE(gotHeights.size() == kSize * kSize);
            std::vector<CellRef> reference = ground;
            for (int i = 0; i < kSteps; ++i)
                reference = erosionStep(reference, params);
            double moved = 0.0;
            for (std::size_t i = 0; i < reference.size(); ++i)
            {
                CHECK(gotCells[i].height == doctest::Approx(reference[i].height).epsilon(1e-4));
                CHECK(gotCells[i].water == doctest::Approx(reference[i].water).epsilon(1e-3));
                CHECK(gotCells[i].sediment == doctest::Approx(reference[i].sediment).epsilon(1e-3));
                CHECK(gotHeights[i] == doctest::Approx(gotCells[i].height + gotCells[i].water).epsilon(1e-6));
                moved += std::abs(reference[i].height - ground[i].height);
            }
            CHECK(moved > 1e-3); // the ground did change
            CHECK(d.game.error().empty());
            CHECK(d.validationErrors() == 0);
            kept.reset();
        }
    }
}
