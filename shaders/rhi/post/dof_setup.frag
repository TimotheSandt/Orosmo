#version 450
// REN-20a : profondeur de champ, préparation à demi-résolution. Couleur : moyenne des 2×2 pixels de rendu ; alpha : CoC signé
// (pixels de rendu) du plus proche des quatre (un premier plan flou garde son CoC à la demi-résolution).
// G1441 : une lecture bilinéaire et un textureGather, au coin commun des quatre pixels, au lieu de huit lectures.
#include "dof_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D scene; // échantillonneur linéaire
layout(set = 1, binding = 1) uniform sampler2D depthTexture;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

void main()
{
    const ivec2 full = textureSize(scene, 0);
    const ivec2 halfSize = (full + 1) / 2;
    const ivec2 p = clamp(ivec2(uv * vec2(halfSize)), ivec2(0), halfSize - 1);
    const vec2 corner = vec2(2 * p + 1) / vec2(full);
    const vec3 color = max(texture(scene, corner).rgb, vec3(0.0));
    const vec4 depths = textureGather(depthTexture, corner, 0);
    const vec2 pair = max(depths.xy, depths.zw);
    const float nearest = max(pair.x, pair.y); // reverse-Z : la plus grande profondeur
    outColor = vec4(color, dofCocRadius(pc.coc, linearizeDepth(nearest, pc.depth)));
}
