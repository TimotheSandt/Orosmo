// G1312 : entrée des passes qui remplissent une tuile de l'éclairage à demi-résolution (HalfLighting, half_lighting.hpp). Groupe 1 :
// profondeur de la pré-passe (0), normales de la pré-passe (1), texture des tuiles (2). À inclure après frame_data.glsl et
// coords.glsl.
#ifndef OROSMO_HALF_COMMON_GLSL
#define OROSMO_HALF_COMMON_GLSL

layout(local_size_x = 8, local_size_y = 8) in; // kHalfWorkgroup

layout(set = 1, binding = 0) uniform sampler2D halfDepth;
layout(set = 1, binding = 1) uniform sampler2D halfNormals; // octaédrique dans [0, 1] ; < 0 : pas de géométrie
#ifndef OROSMO_HALF_TARGET_ACCESS
#define OROSMO_HALF_TARGET_ACCESS writeonly // une passe qui relit les autres tuiles la définit vide
#endif
layout(set = 1, binding = 2, rgba16f) uniform OROSMO_HALF_TARGET_ACCESS image2D halfTarget;

layout(push_constant) uniform HalfPush
{
    uint tileWidth;
    uint tileHeight;
    uint offsetX;
    uint emptied; // non nul : l'image ne se sert pas des tuiles (HalfLighting::setEmptied)
} halfPush;

// Surface vue par le pixel (2x, 2y) de la scène, dans le repère des shaders. Faux : hors de la tuile ou pas de géométrie (`inTile`).
bool halfSurface(out bool inTile, out vec3 position, out vec3 normal)
{
    const ivec2 texel = ivec2(gl_GlobalInvocationID.xy);
    inTile = texel.x < int(halfPush.tileWidth) && texel.y < int(halfPush.tileHeight);
    position = vec3(0.0);
    normal = vec3(0.0, 1.0, 0.0);
    if (!inTile)
    {
        return false;
    }
    const ivec2 size = textureSize(halfDepth, 0);
    const ivec2 pixel = min(texel * 2, size - 1);
    const float depth = texelFetch(halfDepth, pixel, 0).r; // reverse-Z : 0 au loin
    const vec2 encoded = texelFetch(halfNormals, pixel, 0).rg;
    if (depth <= 0.0 || encoded.x < 0.0)
    {
        return false;
    }
    const vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
    const vec4 p = frame.invViewProj * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    position = p.xyz / p.w;
    normal = octDecode(encoded);
    return true;
}

// Rayon (m), sur la surface, de ce que ce texel peut agrandir : les pixels à trois pixels de lui au plus. Vue rasante : étiré, dix fois au plus ;
// `grazing` : il l'est davantage, le rayon rendu ne le borne plus.
float halfFootprint(vec3 position, vec3 normal, vec3 eye, out bool grazing)
{
    const bool orthographic = frame.proj[2][3] == 0.0;
    const vec3 toEye = orthographic ? vec3(frame.view[0][2], frame.view[1][2], frame.view[2][2]) : normalize(eye - position);
    const float w = orthographic ? 1.0 : -(frame.view * vec4(position, 1.0)).z;
    const float pixel = 2.0 * w / (abs(frame.proj[1][1]) * frame.viewport.y);
    const float facing = abs(dot(normal, toEye));
    grazing = facing < 0.1;
    return 3.0 * pixel / max(facing, 0.1);
}

void halfStore(vec4 value) { imageStore(halfTarget, ivec2(gl_GlobalInvocationID.xy) + ivec2(int(halfPush.offsetX), 0), value); }

#endif
