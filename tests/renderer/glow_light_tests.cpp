// REN-43 (M10 L5) : objets lumineux qui éclairent. Conversion forme -> lumières (glow_light.hpp) : taille, orientation, aire,
// intensité (facteur de forme pour les surfaces, r² / d² pour une sphère), pas d'auto-éclairage, budget et repli ; puis l'aire
// d'un maillage (`Mesh::localArea`) et la couleur moyenne d'une texture (`Texture::average`) sur le GPU (Vulkan et OpenGL).
#include <doctest/doctest.h>

#include "rhi/gpu_fixture.hpp"

#include <orosmo/renderer/area_light.hpp>
#include <orosmo/renderer/forward_plus.hpp>
#include <orosmo/renderer/glow_light.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/texture.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace rd = orosmo::renderer;

namespace
{

rd::Aabb box(const glm::vec3 &min, const glm::vec3 &max) { return {min, max}; }

// Ce qu'une surface blanche mate reçoit d'une lumière (mesh.frag sans spéculaire) : intensité × facteur de forme pour une surface,
// intensité × atténuation × N · L pour une ponctuelle.
glm::vec3 received(const rd::Light &light, const glm::vec3 &point, const glm::vec3 &normal)
{
    if (rd::isAreaLight(light.type))
    {
        return light.color * light.strength * rd::areaLightWindow(light, point) * rd::areaLightFormFactor(light, point, normal);
    }
    const glm::vec3 toLight = light.position - point;
    const float d = glm::length(toLight);
    const float cosine = std::max(glm::dot(normal, toLight / d), 0.0f);
    return light.color * light.strength * rd::lightAttenuation(d, light.a, light.b, rd::lightRange(light)) * cosine;
}

glm::vec3 receivedAll(const std::vector<rd::Light> &lights, const glm::vec3 &point, const glm::vec3 &normal)
{
    glm::vec3 sum(0.0f);
    for (const rd::Light &l : lights)
    {
        sum += received(l, point, normal);
    }
    return sum;
}

bool near(const glm::vec3 &a, const glm::vec3 &b, float tolerance = 1e-4f) { return glm::length(a - b) <= tolerance; }

} // namespace

TEST_SUITE("renderer/glow-light")
{
    TEST_CASE("REN-43 a glowing plane becomes two back-to-back rect lights of its size and orientation ; one side : one")
    {
        rd::GlowSource plane{.shape = rd::GlowShape::kPlane,
                             .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 2.0f, 0.0f)),
                             .bounds = box({-1.0f, 0.0f, -0.5f}, {1.0f, 0.0f, 0.5f}),
                             .emission = {2.0f, 1.0f, 0.5f},
                             .twoSided = true};
        CHECK(rd::glowLightCount(plane) == 2);
        CHECK(rd::glowArea(plane) == doctest::Approx(4.0)); // 2 m², two faces
        CHECK(rd::glowPower(plane) == doctest::Approx(8.0));
        std::vector<rd::Light> lights;
        REQUIRE(rd::appendGlowLights(plane, true, lights) == 2);
        const float offset = rd::kGlowLightOffset * 2.0f; // 1 + largest half size (1 m)
        for (std::size_t i = 0; i < 2; ++i)
        {
            const rd::Light &l = lights[i];
            const float side = i == 0 ? 1.0f : -1.0f;
            CHECK(l.type == rd::LightType::kRect);
            CHECK_FALSE(l.twoSided);
            CHECK(near(l.direction, {0.0f, side, 0.0f}));
            CHECK(near(l.position, {0.0f, 2.0f + side * offset, 0.0f}));
            CHECK(l.halfWidth * l.halfHeight == doctest::Approx(0.5)); // 2 × 1 m
            CHECK(std::max(l.halfWidth, l.halfHeight) == doctest::Approx(1.0));
            CHECK(near(l.color, {1.0f, 0.5f, 0.25f})); // emission / its peak
            CHECK(l.strength == doctest::Approx(2.0));
            CHECK(l.shadowMode == rd::ShadowMode::kNone);
            CHECK(rd::areaLightRange(l) > 5.0f);
        }

        plane.twoSided = false;
        lights.clear();
        CHECK(rd::glowLightCount(plane) == 1);
        REQUIRE(rd::appendGlowLights(plane, true, lights) == 1);
        CHECK(near(lights[0].direction, {0.0f, 1.0f, 0.0f}));

        // Turned (90° about x : +y goes to +z) and stretched (x × 3, z × 2) : the light follows.
        plane.transform =
            glm::scale(glm::rotate(glm::mat4(1.0f), glm::half_pi<float>(), glm::vec3(1.0f, 0.0f, 0.0f)), glm::vec3(3.0f, 1.0f, 2.0f));
        lights.clear();
        REQUIRE(rd::appendGlowLights(plane, true, lights) == 1);
        CHECK(near(lights[0].direction, {0.0f, 0.0f, 1.0f}));
        CHECK(lights[0].halfWidth * lights[0].halfHeight == doctest::Approx(3.0)); // 6 m × 2 m / 4
        CHECK(rd::glowArea(plane) == doctest::Approx(12.0));
    }

    TEST_CASE("REN-43 a white matte point under a glowing plane receives emission × form factor ; the plane does not light itself")
    {
        const rd::GlowSource plane{.shape = rd::GlowShape::kPlane,
                                   .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 2.0f, 0.0f)),
                                   .bounds = box({-1.0f, 0.0f, -0.5f}, {1.0f, 0.0f, 0.5f}),
                                   .emission = {3.0f, 3.0f, 3.0f},
                                   .twoSided = true};
        std::vector<rd::Light> lights;
        REQUIRE(rd::appendGlowLights(plane, true, lights) == 2);
        // Reference : a one-sided rectangle exactly in the plane, of the same size, facing down.
        const rd::Light reference = rd::rectLight({.position = {0.0f, 2.0f, 0.0f},
                                                   .direction = {0.0f, -1.0f, 0.0f},
                                                   .width = 2.0f,
                                                   .height = 1.0f,
                                                   .intensity = 3.0f,
                                                   .range = 1e5f});
        for (const glm::vec3 &p : {glm::vec3(0.0f), glm::vec3(1.5f, 0.0f, 0.3f), glm::vec3(-0.4f, 1.0f, 0.0f)})
        {
            const float want = 3.0f * rd::areaLightFormFactor(reference, p, {0.0f, 1.0f, 0.0f});
            const float got = receivedAll(lights, p, {0.0f, 1.0f, 0.0f}).x;
            CAPTURE(p.x);
            CAPTURE(p.y);
            CHECK(want > 0.05f);
            CHECK(got == doctest::Approx(want).epsilon(0.03)); // window and the 2 mm offset
        }
        // Above it : the same, from the other face.
        CHECK(receivedAll(lights, {0.0f, 4.0f, 0.0f}, {0.0f, -1.0f, 0.0f}).x ==
              doctest::Approx(receivedAll(lights, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}).x));
        // On the plane itself (inside, on an edge, at a corner), either face : nothing.
        for (const glm::vec3 &p :
             {glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.7f, 2.0f, -0.2f), glm::vec3(1.0f, 2.0f, 0.0f), glm::vec3(-1.0f, 2.0f, 0.5f)})
        {
            CHECK(glm::length(receivedAll(lights, p, {0.0f, 1.0f, 0.0f})) <= 1e-6f);
            CHECK(glm::length(receivedAll(lights, p, {0.0f, -1.0f, 0.0f})) <= 1e-6f);
        }
    }

    TEST_CASE("REN-43 a glowing cube : one outward rect light per face ; it does not light itself ; beside it, its face lights")
    {
        const glm::mat4 placed = glm::scale(
            glm::rotate(glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.5f, -2.0f)), glm::radians(30.0f), glm::vec3(0.0f, 1.0f, 0.0f)),
            glm::vec3(2.0f, 1.0f, 1.0f));
        const rd::GlowSource cube{.shape = rd::GlowShape::kBox,
                                  .transform = placed,
                                  .bounds = box(glm::vec3(-0.5f), glm::vec3(0.5f)),
                                  .emission = {1.0f, 0.0f, 0.0f}};
        CHECK(rd::glowLightCount(cube) == 6);
        CHECK(rd::glowArea(cube) == doctest::Approx(2.0 * (2.0 + 2.0 + 1.0))); // 2 × 1 × 1 m
        std::vector<rd::Light> lights;
        REQUIRE(rd::appendGlowLights(cube, true, lights) == 6);
        const glm::vec3 center(1.0f, 0.5f, -2.0f);
        const glm::mat3 turn(glm::rotate(glm::mat4(1.0f), glm::radians(30.0f), glm::vec3(0.0f, 1.0f, 0.0f)));
        const glm::vec3 half(1.0f, 0.5f, 0.5f);
        for (const rd::Light &l : lights)
        {
            CHECK(l.type == rd::LightType::kRect);
            // Outward : the light is on the face its direction points out of.
            const glm::vec3 local = glm::transpose(turn) * (l.position - center);
            const glm::vec3 axis = glm::transpose(turn) * l.direction;
            const int k = std::abs(axis.x) > 0.9f ? 0 : std::abs(axis.y) > 0.9f ? 1 : 2;
            CHECK(std::abs(axis[k]) == doctest::Approx(1.0).epsilon(1e-4));
            CHECK(local[k] * axis[k] > half[k]); // just in front of its face
            CHECK(local[k] * axis[k] < half[k] + 0.01f);
        }
        // Points on every face, with their outward normal : nothing.
        for (int k = 0; k < 3; ++k)
            for (const float side : {-1.0f, 1.0f})
                for (const float s : {-0.9f, 0.0f, 0.6f})
                    for (const float t : {-0.8f, 0.3f, 1.0f})
                    {
                        glm::vec3 local(0.0f);
                        local[k] = side * half[k];
                        local[(k + 1) % 3] = s * half[(k + 1) % 3];
                        local[(k + 2) % 3] = t * half[(k + 2) % 3];
                        glm::vec3 normal(0.0f);
                        normal[k] = side;
                        const glm::vec3 p = center + turn * local;
                        CHECK(glm::length(receivedAll(lights, p, turn * normal)) <= 1e-6f);
                    }
        // In front of the +x face, facing it : only that face lights, as the reference rectangle would.
        const glm::vec3 p = center + turn * glm::vec3(2.5f, 0.0f, 0.0f);
        const rd::Light face = rd::rectLight({.position = center + turn * glm::vec3(1.0f, 0.0f, 0.0f),
                                              .direction = turn * glm::vec3(1.0f, 0.0f, 0.0f),
                                              .widthAxis = turn * glm::vec3(0.0f, 0.0f, 1.0f),
                                              .width = 1.0f,
                                              .height = 1.0f,
                                              .range = 1e5f});
        const float want = rd::areaLightFormFactor(face, p, turn * glm::vec3(-1.0f, 0.0f, 0.0f));
        CHECK(want > 0.02f);
        CHECK(receivedAll(lights, p, turn * glm::vec3(-1.0f, 0.0f, 0.0f)).x == doctest::Approx(want).epsilon(0.03));
    }

    TEST_CASE("REN-43 a glowing sphere is a point light of the same area : emission × r² / d² ; a disk is a disk light of the same area")
    {
        const rd::GlowSource ball{.shape = rd::GlowShape::kSphere,
                                  .transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 3.0f, 0.0f)),
                                  .bounds = box(glm::vec3(-0.5f), glm::vec3(0.5f)),
                                  .emission = {2.0f, 2.0f, 2.0f}};
        CHECK(rd::glowLightCount(ball) == 1);
        CHECK(rd::glowArea(ball) == doctest::Approx(glm::pi<double>()).epsilon(1e-4)); // 4π r², r = 0.5
        std::vector<rd::Light> lights;
        REQUIRE(rd::appendGlowLights(ball, true, lights) == 1);
        CHECK(lights[0].type == rd::LightType::kPoint);
        CHECK(near(lights[0].position, {0.0f, 3.0f, 0.0f}));
        // A Lambertian sphere lights a point that faces it as a point at its centre would : emission × r² / d².
        for (const float d : {1.0f, 2.0f, 3.0f})
        {
            const float want = 2.0f * 0.25f / (d * d);
            CAPTURE(d);
            CHECK(received(lights[0], {0.0f, 3.0f - d, 0.0f}, {0.0f, 1.0f, 0.0f}).x == doctest::Approx(want).epsilon(0.03));
        }
        CHECK(rd::lightRange(lights[0]) > 5.0f);
        // An ellipsoid : the area of Knud Thomsen's formula (within 1.1 %) ; a prolate spheroid of semi-axes 0.5, 2, 0.5 m :
        // 2π a² (1 + c / (a e) asin e), e = √(1 - a² / c²), 10.125 m².
        rd::GlowSource egg = ball;
        egg.transform = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 4.0f, 1.0f));
        CHECK(rd::glowArea(egg) == doctest::Approx(10.125).epsilon(0.011));

        const rd::GlowSource disk{.shape = rd::GlowShape::kDisk,
                                  .bounds = box({-0.5f, 0.0f, -0.5f}, {0.5f, 0.0f, 0.5f}),
                                  .emission = {1.0f, 1.0f, 1.0f},
                                  .twoSided = true};
        lights.clear();
        REQUIRE(rd::appendGlowLights(disk, true, lights) == 2);
        CHECK(lights[0].type == rd::LightType::kDisk);
        CHECK(lights[0].halfWidth == doctest::Approx(0.5));
        CHECK(near(lights[1].direction, {0.0f, -1.0f, 0.0f}));
        CHECK(rd::glowArea(disk) == doctest::Approx(2.0 * glm::pi<double>() * 0.25));
    }

    TEST_CASE("REN-43 any other mesh : flat, a two-sided rectangle ; else a point light of its area ; kPoint ; nothing to light")
    {
        // A panel 2 × 2 m facing z (as a glTF quad) : flat along z.
        const rd::GlowSource panel{.bounds = box({-1.0f, -1.0f, 0.0f}, {1.0f, 1.0f, 0.0f}), .area = 4.0f, .emission = {1.0f, 0.5f, 0.0f}};
        CHECK(rd::glowLightCount(panel) == 2);
        std::vector<rd::Light> lights;
        REQUIRE(rd::appendGlowLights(panel, true, lights) == 2);
        CHECK(near(glm::abs(lights[0].direction), {0.0f, 0.0f, 1.0f}));
        CHECK(lights[0].halfWidth * lights[0].halfHeight == doctest::Approx(1.0));

        // Thick : a point light at the centre of its box, of the mesh's area scaled by the transform (× 2 : area × 4).
        const rd::GlowSource rock{.transform = glm::scale(glm::translate(glm::mat4(1.0f), glm::vec3(5.0f, 0.0f, 0.0f)), glm::vec3(2.0f)),
                                  .bounds = box({-1.0f, 0.0f, -1.0f}, {1.0f, 2.0f, 1.0f}),
                                  .area = 10.0f,
                                  .emission = {1.0f, 1.0f, 1.0f}};
        CHECK(rd::glowLightCount(rock) == 1);
        CHECK(rd::glowArea(rock) == doctest::Approx(40.0).epsilon(1e-4));
        lights.clear();
        REQUIRE(rd::appendGlowLights(rock, true, lights) == 1);
        CHECK(lights[0].type == rd::LightType::kPoint);
        CHECK(near(lights[0].position, {5.0f, 2.0f, 0.0f}));
        rd::GlowSource unknown = rock;
        unknown.area = 0.0f; // no area : the box's (2 × 2 × 2 m, × 2) 24 × 4
        CHECK(rd::glowArea(unknown) == doctest::Approx(96.0));

        const rd::GlowSource point{.shape = rd::GlowShape::kPoint,
                                   .transform = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f)),
                                   .area = 4.0f * glm::pi<float>(),
                                   .emission = {1.0f, 1.0f, 1.0f}};
        lights.clear();
        REQUIRE(rd::appendGlowLights(point, true, lights) == 1);
        CHECK(near(lights[0].position, {1.0f, 2.0f, 3.0f}));
        CHECK(received(lights[0], {1.0f, 2.0f, 7.0f}, {0.0f, 0.0f, -1.0f}).x == doctest::Approx(1.0f / 16.0f).epsilon(0.03)); // r = 1

        // Nothing to light : no emission, negative or not finite, an empty shape.
        rd::GlowSource dark = rock;
        dark.emission = {0.0f, 0.0f, 0.0f};
        CHECK(rd::glowLightCount(dark) == 0);
        dark.emission = {-1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()};
        CHECK(rd::glowLightCount(dark) == 0);
        dark.emission = {-1.0f, 2.0f, 0.0f};
        lights.clear();
        REQUIRE(rd::appendGlowLights(dark, true, lights) == 1);
        CHECK(near(lights[0].color, {0.0f, 1.0f, 0.0f})); // negative : 0
        rd::GlowSource empty = rock;
        empty.bounds = rd::Aabb::empty();
        CHECK(rd::glowLightCount(empty) == 0);
        lights.clear();
        CHECK(rd::appendGlowLights(empty, true, lights) == 0);
        CHECK(lights.empty());
    }

    TEST_CASE("REN-43 budget : one light each first, the brightest get their whole shape, the others a point, none beyond ; stable")
    {
        const rd::Aabb unit = box(glm::vec3(-0.5f), glm::vec3(0.5f));
        const std::vector<rd::GlowSource> sources{
            {.shape = rd::GlowShape::kBox, .bounds = unit, .emission = {0.5f, 0.5f, 0.5f}}, // power 3
            {.shape = rd::GlowShape::kPlane,
             .bounds = box({-1.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 1.0f}),
             .emission = {1.0f, 1.0f, 1.0f},
             .twoSided = true},                                                                // power 8
            {.shape = rd::GlowShape::kSphere, .bounds = unit, .emission = {3.0f, 3.0f, 3.0f}}, // power 3π
            {.shape = rd::GlowShape::kBox, .bounds = unit, .emission = {4.0f, 0.0f, 0.0f}},    // power 24
            {.shape = rd::GlowShape::kBox, .bounds = unit, .emission = {0.0f, 0.0f, 0.0f}},    // nothing
        };
        std::vector<rd::Light> lights;
        rd::GlowLightStats all = rd::glowLights(sources, 100, lights);
        CHECK(all.sources == 4);
        CHECK(all.lights == 15);
        CHECK(all.reduced == 0);
        CHECK(all.dropped == 0);
        CHECK(lights.size() == 15);
        CHECK(lights.front().color.x == doctest::Approx(1.0)); // the brightest (the red cube) first
        CHECK(lights.front().color.y == doctest::Approx(0.0));

        lights.clear();
        const rd::GlowLightStats nine = rd::glowLights(sources, 9, lights);
        CHECK(nine.lights == 9); // red cube 6, sphere 1, plane and grey cube : a point each
        CHECK(nine.reduced == 2);
        CHECK(lights[6].type == rd::LightType::kPoint); // the sphere
        CHECK(lights[7].type == rd::LightType::kPoint); // the plane, reduced
        CHECK(lights[8].type == rd::LightType::kPoint);

        lights.clear();
        const rd::GlowLightStats four = rd::glowLights(sources, 4, lights);
        CHECK(four.lights == 4);
        CHECK(four.reduced == 3);
        CHECK(lights[0].type == rd::LightType::kPoint); // the red cube, a point at its centre of the same area
        CHECK(lights[0].strength / lights[0].a == doctest::Approx(4.0f * 6.0f / (4.0f * glm::pi<float>())).epsilon(1e-4)); // peak r²

        lights.clear();
        const rd::GlowLightStats two = rd::glowLights(sources, 2, lights);
        CHECK(two.lights == 2);
        CHECK(two.dropped == 2);
        lights.clear();
        CHECK(rd::glowLights(sources, 0, lights).dropped == 4);
        CHECK(lights.empty());

        // The same input gives the same lights (deterministic, no clock or random).
        std::vector<rd::Light> again;
        lights.clear();
        (void)rd::glowLights(sources, 9, lights);
        (void)rd::glowLights(sources, 9, again);
        REQUIRE(lights.size() == again.size());
        for (std::size_t i = 0; i < lights.size(); ++i)
        {
            CHECK(lights[i] == again[i]);
        }
    }

    TEST_CASE("REN-43 a mesh knows its area and a texture its average colour (Vulkan, OpenGL)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            rd::MeshBuilder builder(rd::MeshLayout::kColored);
            builder.addPlane({2.0f, 3.0f});
            builder.addBox(glm::vec3(0.5f), glm::vec4(1.0f), glm::vec3(5.0f, 0.0f, 0.0f));
            auto data = builder.build();
            REQUIRE(data.has_value());
            auto mesh = rd::Mesh::create(*gpu.device, *data);
            REQUIRE(mesh.has_value());
            CHECK(mesh->localArea() == doctest::Approx(6.0 + 6.0).epsilon(1e-5));

            // 2 × 2 RGBA8 sRGB : white, black, two mid greys (188 : about 0.5 linear) ; RGBA8 unorm : as read ; float : none.
            const std::vector<std::byte> texels{std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255},
                                                std::byte{0},   std::byte{0},   std::byte{0},   std::byte{255},
                                                std::byte{188}, std::byte{188}, std::byte{188}, std::byte{255},
                                                std::byte{188}, std::byte{188}, std::byte{188}, std::byte{255}};
            auto srgb =
                rd::Texture::create(*gpu.device, {.format = Format::kRGBA8Srgb, .width = 2, .height = 2, .debugName = "srgb"}, texels);
            REQUIRE(srgb.has_value());
            REQUIRE(srgb->average().has_value());
            CHECK(srgb->average()->r == doctest::Approx((1.0 + 0.0 + 2.0 * 0.5029) / 4.0).epsilon(0.01));
            CHECK(srgb->average()->a == doctest::Approx(1.0));
            auto linear =
                rd::Texture::create(*gpu.device, {.format = Format::kRGBA8Unorm, .width = 2, .height = 2, .debugName = "unorm"}, texels);
            REQUIRE(linear.has_value());
            CHECK(linear->average()->g == doctest::Approx((255.0 + 0.0 + 2.0 * 188.0) / (4.0 * 255.0)).epsilon(1e-4));
            auto empty = rd::Texture::create(*gpu.device, {.format = Format::kRGBA16Float, .width = 2, .height = 2, .debugName = "float"});
            REQUIRE(empty.has_value());
            CHECK_FALSE(empty->average().has_value());
            gpu.expectNoValidationErrors();
        }
    }
}
