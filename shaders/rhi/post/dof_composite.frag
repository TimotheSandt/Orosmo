#version 450
// REN-20a : profondeur de champ, composition à pleine résolution. CoC c du pixel recalculé depuis sa profondeur :
//   1. net → champ du pixel selon saturate(|c| − 1), agrandi de la demi-résolution par un filtre bilatéral (les quatre texels
//      voisins pondérés par leur position et écartés si leur CoC diffère trop de c : pas de liseré d'un objet net sur un fond flou) ;
//   2. champ proche (prémultiplié, agrandi linéairement) par-dessus : couleur × (1 − alpha) + champ.
// Un pixel au point (|c| < 1) sans premier plan flou voisin garde sa couleur exacte.
#include "camera_effects_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D scene;
layout(set = 1, binding = 1) uniform sampler2D depthTexture;
layout(set = 1, binding = 2) uniform sampler2D nearField; // échantillonneur linéaire
layout(set = 1, binding = 3) uniform sampler2D ownField;  // rgb : couleur floutée, a : CoC (demi-résolution)

layout(push_constant) uniform Push
{
    vec4 coc;   // K, S, rayon maximal, -
    vec4 depth; // linéarisation
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

vec3 bilateralOwn(float c)
{
    const ivec2 halfSize = textureSize(ownField, 0);
    const vec2 position = uv * vec2(halfSize) - 0.5;
    const ivec2 base = ivec2(floor(position));
    const vec2 f = position - vec2(base);
    const float tolerance = max(1.0, 0.5 * abs(c));
    vec3 sum = vec3(0.0);
    float total = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        const ivec2 o = ivec2(i & 1, i >> 1);
        const vec4 t = texelFetch(ownField, clamp(base + o, ivec2(0), halfSize - 1), 0);
        const float bilinear = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        const float w = bilinear * (abs(t.a - c) <= tolerance ? 1.0 : 1e-3) + 1e-6;
        sum += t.rgb * w;
        total += w;
    }
    return sum / total;
}

void main()
{
    const ivec2 size = textureSize(scene, 0);
    const ivec2 p = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    const vec4 sharp = texelFetch(scene, p, 0);
    const float c = dofCocRadius(pc.coc, linearizeDepth(texelFetch(depthTexture, p, 0).r, pc.depth));
    vec3 color = sharp.rgb;
    const float ownBlend = saturate(abs(c) - 1.0);
    if (ownBlend > 0.0)
    {
        color = mix(color, bilateralOwn(c), ownBlend);
    }
    const vec4 nearColor = texture(nearField, uv);
    if (nearColor.a > 0.0)
    {
        color = color * (1.0 - nearColor.a) + nearColor.rgb;
    }
    outColor = vec4(color, sharp.a);
}
