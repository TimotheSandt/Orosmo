#version 450
// REN-20a : profondeur de champ, préparation à demi-résolution. Couleur : moyenne des 2×2 pixels de rendu ; alpha : CoC signé
// (pixels de rendu) du plus proche des quatre (un premier plan flou garde son CoC à la demi-résolution).
#include "camera_effects_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D scene;
layout(set = 1, binding = 1) uniform sampler2D depthTexture;

layout(push_constant) uniform Push
{
    vec4 coc;   // K, S, rayon maximal, -
    vec4 depth; // linéarisation (linearizeDepth)
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

void main()
{
    const ivec2 full = textureSize(scene, 0);
    const ivec2 halfSize = (full + 1) / 2;
    const ivec2 p = clamp(ivec2(uv * vec2(halfSize)), ivec2(0), halfSize - 1);
    vec3 color = vec3(0.0);
    float nearest = -1.0; // profondeur reverse-Z la plus grande = le plus proche
    for (int i = 0; i < 4; ++i)
    {
        const ivec2 q = min(2 * p + ivec2(i & 1, i >> 1), full - 1);
        color += max(texelFetch(scene, q, 0).rgb, vec3(0.0));
        nearest = max(nearest, texelFetch(depthTexture, q, 0).r);
    }
    outColor = vec4(color * 0.25, dofCocRadius(pc.coc, linearizeDepth(nearest, pc.depth)));
}
