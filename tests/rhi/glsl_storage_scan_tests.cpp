// M10 bis L15 : lecture des qualificatifs de stockage d'un source GLSL (backend OpenGL, glslMayWriteStorage). Des dessins qui ne
// font que lire le stockage n'ont pas besoin de barrière entre eux ; dans le doute, le source compte comme une écriture.
#include <doctest/doctest.h>

#include "../../src/rhi/opengl/gl_device.hpp"

using orosmo::rhi::gl::glslMayWriteStorage;

TEST_SUITE("rhi/glsl-storage")
{
    TEST_CASE("M10bis-L15 glslMayWriteStorage: read-only blocks and images are reads, anything else or any doubt is a write")
    {
        // Sans stockage.
        CHECK_FALSE(glslMayWriteStorage("#version 430\nlayout(binding = 0) uniform sampler2D tex;\nvoid main() {}\n"));
        CHECK_FALSE(glslMayWriteStorage("layout(std140, binding = 2) uniform Frame { mat4 viewProj; } frame;"));
        // Blocs de stockage en lecture seule (forme de translateToGlsl430 et forme écrite à la main).
        CHECK_FALSE(glslMayWriteStorage("layout(binding = 8, std430) readonly buffer GiData { vec4 probes[]; } gi;\n"
                                        "layout(std430, binding = 1) restrict readonly buffer LightBlock { int size; } lights;\n"
                                        "void main() { vec4 p = gi.probes[lights.size]; }\n"));
        CHECK_FALSE(glslMayWriteStorage("layout(binding = 3, rgba8) readonly uniform image2D src;"));
        // Écritures possibles.
        CHECK(glslMayWriteStorage("layout(std430, binding = 1) buffer LightBlock { int size; } lights;"));
        CHECK(glslMayWriteStorage(
            "layout(binding = 8, std430) readonly buffer A { int a; };\nlayout(binding = 9, std430) buffer B { int b; };"));
        CHECK(glslMayWriteStorage("layout(binding = 3, rgba8) uniform writeonly image2D dst;"));
        CHECK(glslMayWriteStorage("layout(binding = 3, r32ui) uniform uimage2D counts;"));
        CHECK(glslMayWriteStorage("layout(binding = 3, r32f) uniform imageCube faces;"));
        CHECK(glslMayWriteStorage("layout(binding = 0, offset = 0) uniform atomic_uint counter;"));
        // Le doute : qualificatif venu d'une macro, macro qui déclare un bloc.
        CHECK(glslMayWriteStorage("#define ACCESS readonly\nlayout(binding = 4, std430) ACCESS buffer Clusters { uint c[]; };"));
        CHECK(glslMayWriteStorage("#define DECLARE layout(binding = 4, std430) buffer Clusters { uint c[]; }\nDECLARE;"));
        // Revue de la PR #153 : `uniform` apporté par une macro, mot collé par `##`, macro sur plusieurs lignes, `#include` du pilote.
        CHECK(glslMayWriteStorage(
            "#define U uniform\nlayout(r32ui, binding = 0) U uimage2D img;\nvoid main() { imageStore(img, ivec2(0), uvec4(1)); }"));
        CHECK(glslMayWriteStorage("#define JOIN(a, b) a ## b\nlayout(std430, binding = 0) JOIN(buf, fer) B { uint x; };"));
        CHECK(glslMayWriteStorage("#define U \\\n    uniform\nvoid f() {}\nlayout(r32ui, binding = 0) U uimage2D img;"));
        CHECK(glslMayWriteStorage("#define U \\\r\n    uniform\r\nvoid f() {}\r\nlayout(r32ui, binding = 0) U uimage2D img;"));
        CHECK(glslMayWriteStorage("#extension GL_ARB_shading_language_include : require\n#include \"/storage.glsl\"\nvoid main() {}"));
        // Un mot de stockage coupé par une suite de ligne hors directive (GLSL joint les lignes avant tout le reste).
        CHECK(glslMayWriteStorage("layout(std430, binding = 0) buf\\\nfer B { uint x; };"));
        CHECK(glslMayWriteStorage("layout(std430, binding = 0) buf\\\r\nfer B { uint x; };"));
        CHECK(glslMayWriteStorage(
            "layout(std430, binding = 0) read\\\nonly buffer A { uint a; };\nlayout(r32ui, binding = 1) uni\\\nform uimage2D img;"));
        CHECK_FALSE(glslMayWriteStorage("layout(std430, binding = 0) read\\\nonly buf\\\nfer A { uint a; };"));
        // Les macros sans mot de stockage (constantes de spécialisation de SPIRV-Cross, options) gardent la lecture seule.
        CHECK_FALSE(glslMayWriteStorage("#define SPIRV_CROSS_CONSTANT_ID_0 8\n#define OROSMO_SHADOWS\n"
                                        "layout(binding = 8, std430) readonly buffer GiData { vec4 probes[]; } gi;\n"));
        // Les commentaires ne comptent pas, ni un `readonly` d'une autre déclaration, ni un nom qui contient « buffer ».
        CHECK_FALSE(glslMayWriteStorage("// layout(binding = 1) buffer Old { int x; };\n/* buffer B { int y; }; */\nint bufferSize = 2;"));
        CHECK(glslMayWriteStorage("readonly uniform image2D a;\nlayout(std430, binding = 1) buffer B { int y; };"));
        // Une image en paramètre de fonction n'est pas une déclaration de ressource.
        CHECK_FALSE(glslMayWriteStorage("layout(binding = 3, rgba8) readonly uniform image2D src;\nvec4 readAt(readonly image2D img, ivec2 "
                                        "p) { return imageLoad(img, p); }"));
    }
}
