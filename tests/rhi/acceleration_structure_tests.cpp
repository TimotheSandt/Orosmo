// EXT-03 (M10 bis L1) : structures d'accélération sans périphérique : validation des descriptions et des instances, cible
// SPIR-V par shader (1.4 seulement pour les ray queries) et réflexion des liaisons de TLAS.
#include <doctest/doctest.h>

#include <orosmo/rhi/device.hpp>
#include <orosmo/rhi/shader_compiler.hpp>

#include <cmath>
#include <limits>

using namespace orosmo::rhi;
using orosmo::core::ErrorCode;

namespace
{

constexpr std::uint32_t kSpirv13 = 0x00010300u;
constexpr std::uint32_t kSpirv14 = 0x00010400u;

AccelerationStructureGeometry triangleGeometry()
{
    AccelerationStructureGeometry g;
    g.vertexBuffer = BufferHandle{0, 1}; // handle non nul : la validation sans périphérique ne regarde pas le tampon
    g.vertexCount = 8;
    g.indexBuffer = BufferHandle{1, 1};
    g.indexType = IndexType::kUint16;
    g.indexCount = 36;
    return g;
}

AccelerationStructureDesc blasDesc()
{
    AccelerationStructureDesc d;
    d.type = AccelerationStructureType::kBottomLevel;
    d.geometries = {triangleGeometry()};
    d.debugName = "blas";
    return d;
}

ErrorCode codeOf(const AccelerationStructureDesc &d)
{
    auto r = validateAccelerationStructureDesc(d);
    REQUIRE_FALSE(r.has_value());
    return r.error().code;
}

constexpr const char *kRayQueryCompute = R"(#version 460
#extension GL_EXT_ray_query : require
layout(local_size_x = 8) in;
layout(set = 0, binding = 0) uniform accelerationStructureEXT scene;
layout(std430, set = 0, binding = 1) writeonly buffer Out { float t[]; };
void main()
{
    rayQueryEXT q;
    rayQueryInitializeEXT(q, scene, gl_RayFlagsOpaqueEXT, 0xFF, vec3(0.0), 0.0, vec3(0.0, 0.0, -1.0), 10.0);
    while (rayQueryProceedEXT(q)) {}
    t[gl_GlobalInvocationID.x] = rayQueryGetIntersectionTEXT(q, true);
})";

// Même forme sans ray query : sa cible reste SPIR-V 1.3 (aucun changement pour les shaders existants).
constexpr const char *kPlainCompute = R"(#version 450
// GL_EXT_ray_query dans un commentaire ne change rien
layout(local_size_x = 8) in;
layout(std430, set = 0, binding = 1) writeonly buffer Out { float t[]; };
void main() { t[gl_GlobalInvocationID.x] = 1.0; })";

} // namespace

TEST_SUITE("rhi/raytracing")
{
    TEST_CASE("EXT-03: valid BLAS and TLAS descriptions are accepted")
    {
        CHECK(validateAccelerationStructureDesc(blasDesc()).has_value());
        AccelerationStructureDesc nonIndexed = blasDesc();
        nonIndexed.geometries[0].indexBuffer = {};
        nonIndexed.geometries[0].indexCount = 0;
        nonIndexed.geometries[0].vertexCount = 9;
        nonIndexed.geometries[0].vertexStride = 16;
        nonIndexed.flags = AccelerationStructureFlags::kPreferFastBuild | AccelerationStructureFlags::kAllowUpdate;
        CHECK(validateAccelerationStructureDesc(nonIndexed).has_value());
        CHECK(triangleCount(nonIndexed.geometries[0]) == 3);
        CHECK(triangleCount(blasDesc().geometries[0]) == 12);

        AccelerationStructureDesc tlas;
        tlas.type = AccelerationStructureType::kTopLevel;
        tlas.maxInstances = 4;
        CHECK(validateAccelerationStructureDesc(tlas).has_value());
    }

    TEST_CASE("EXT-03: malformed descriptions are refused with the reason")
    {
        AccelerationStructureDesc d = blasDesc();
        d.flags = AccelerationStructureFlags::kPreferFastTrace | AccelerationStructureFlags::kPreferFastBuild;
        CHECK((codeOf(d) == ErrorCode::kInvalidArgument));

        d = blasDesc();
        d.maxInstances = 2; // champ de TLAS
        CHECK((codeOf(d) == ErrorCode::kInvalidArgument));
        d = blasDesc();
        d.geometries.clear();
        CHECK((codeOf(d) == ErrorCode::kInvalidArgument));

        AccelerationStructureDesc tlas;
        tlas.type = AccelerationStructureType::kTopLevel;
        CHECK((codeOf(tlas) == ErrorCode::kInvalidArgument)); // maxInstances 0
        tlas.maxInstances = 1;
        tlas.geometries = {triangleGeometry()}; // une TLAS n'a pas de géométrie
        CHECK((codeOf(tlas) == ErrorCode::kInvalidArgument));

        struct Case
        {
            const char *what;
            void (*edit)(AccelerationStructureGeometry &);
        };
        const Case cases[] = {
            {"null vertex buffer", [](AccelerationStructureGeometry &g) { g.vertexBuffer = {}; }},
            {"vertex format", [](AccelerationStructureGeometry &g) { g.vertexFormat = VertexFormat::kFloat2; }},
            {"stride too small", [](AccelerationStructureGeometry &g) { g.vertexStride = 8; }},
            {"stride not multiple of 4", [](AccelerationStructureGeometry &g) { g.vertexStride = 14; }},
            {"vertex offset", [](AccelerationStructureGeometry &g) { g.vertexOffset = 2; }},
            {"no vertex", [](AccelerationStructureGeometry &g) { g.vertexCount = 0; }},
            {"index count", [](AccelerationStructureGeometry &g) { g.indexCount = 4; }},
            {"no index", [](AccelerationStructureGeometry &g) { g.indexCount = 0; }},
            {"index offset", [](AccelerationStructureGeometry &g) { g.indexOffset = 1; }},
            {"uint32 index offset",
             [](AccelerationStructureGeometry &g)
             {
                 g.indexType = IndexType::kUint32;
                 g.indexOffset = 2;
             }},
            {"non-indexed vertex count",
             [](AccelerationStructureGeometry &g)
             {
                 g.indexBuffer = {};
                 g.indexCount = 0;
                 g.vertexCount = 4;
             }},
            {"index count without indices",
             [](AccelerationStructureGeometry &g)
             {
                 g.indexBuffer = {};
                 g.vertexCount = 3;
             }},
        };
        for (const Case &c : cases)
        {
            INFO(c.what);
            AccelerationStructureDesc bad = blasDesc();
            c.edit(bad.geometries[0]);
            auto r = validateAccelerationStructureDesc(bad);
            REQUIRE_FALSE(r.has_value());
            CHECK((r.error().code == ErrorCode::kInvalidArgument));
            CHECK(r.error().message.find("blas") != std::string::npos); // le nom de débogage est cité
        }
    }

    TEST_CASE("EXT-03: TLAS instances: 24-bit id, finite transform, non-null BLAS")
    {
        AccelerationStructureInstance instance;
        instance.blas = AccelerationStructureHandle{0, 1};
        instance.instanceId = kMaxAccelerationStructureInstanceId;
        CHECK(validateAccelerationStructureInstance(instance).has_value());

        instance.instanceId = kMaxAccelerationStructureInstanceId + 1;
        auto tooBig = validateAccelerationStructureInstance(instance);
        REQUIRE_FALSE(tooBig.has_value());
        CHECK((tooBig.error().code == ErrorCode::kOutOfRange));

        instance.instanceId = 0;
        instance.transform[5] = std::numeric_limits<float>::quiet_NaN();
        CHECK((validateAccelerationStructureInstance(instance).error().code == ErrorCode::kInvalidArgument));

        AccelerationStructureInstance noBlas;
        CHECK((validateAccelerationStructureInstance(noBlas).error().code == ErrorCode::kInvalidArgument));
        // Identité 3 × 4 par défaut.
        CHECK(noBlas.transform == std::array<float, 12>{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0});
        CHECK(noBlas.mask == 0xFF);
    }

    TEST_CASE("EXT-03: only shaders with GL_EXT_ray_query target SPIR-V 1.4; the TLAS binding is reflected")
    {
        auto rq = compileGlsl(ShaderStage::kCompute, kRayQueryCompute, {.name = "rq.comp"});
        INFO("error: ", rq ? "" : rq.error().message);
        REQUIRE(rq.has_value());
        REQUIRE(rq->spirv.size() > 2);
        CHECK(rq->spirv[1] == kSpirv14);
        CHECK(rq->reflection.rayQuery);
        REQUIRE(rq->reflection.bindings.size() == 2);
        CHECK((rq->reflection.bindings[0].type == BindingType::kAccelerationStructure));
        CHECK(rq->reflection.bindings[0].set == 0);
        CHECK(rq->reflection.bindings[0].binding == 0);
        CHECK((rq->reflection.bindings[1].type == BindingType::kStorageBuffer));

        auto plain = compileGlsl(ShaderStage::kCompute, kPlainCompute, {.name = "plain.comp"});
        REQUIRE(plain.has_value());
        CHECK(plain->spirv[1] == kSpirv13);
        CHECK_FALSE(plain->reflection.rayQuery);

        // Le même cache sert les deux cibles (la clé est le source prétraité, qui diffère).
        ShaderCache cache;
        auto cachedRq = cache.compile(ShaderStage::kCompute, kRayQueryCompute, {.name = "rq.comp"});
        auto cachedPlain = cache.compile(ShaderStage::kCompute, kPlainCompute, {.name = "plain.comp"});
        REQUIRE(cachedRq.has_value());
        REQUIRE(cachedPlain.has_value());
        CHECK(cachedRq->spirv == rq->spirv);
        CHECK(cachedPlain->spirv == plain->spirv);
    }
}
