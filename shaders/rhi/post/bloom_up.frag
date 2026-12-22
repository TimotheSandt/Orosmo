#version 450
// REN-18 : agrandissement du bloom (filtre tente 3×3), ajouté au niveau supérieur par mélange additif.
#include "bloom_tent.glsl"

layout(set = 1, binding = 0) uniform sampler2D source;

layout(push_constant) uniform Push
{
    vec4 params; // xy : taille d'un texel de la source, z : rayon du filtre (en texels), w : facteur appliqué
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 FragColor;

void main()
{
    FragColor = vec4(bloomTent(source, uv, pc.params.xy, pc.params.z) * pc.params.w, 0.0);
}
