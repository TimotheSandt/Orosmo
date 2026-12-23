#version 450
// REN-20a : profondeur de champ, composition à pleine résolution. CoC c du pixel recalculé depuis sa profondeur :
//   1. net → champ du pixel selon saturate(|c| − 1), agrandi de la demi-résolution par un filtre bilatéral (les quatre texels
//      voisins pondérés par leur position et écartés si leur CoC diffère trop de c : pas de liseré d'un objet net sur un fond flou) ;
//   2. champ proche (prémultiplié, agrandi linéairement) par-dessus : couleur × (1 − alpha) + champ.
// Un pixel au point (|c| < 1) sans premier plan flou voisin garde sa couleur exacte.
// G1441 : mélangée sur place à la scène (source + scène × (1 − alpha), alpha de la scène intact), sur les seuls carrés flous
// (dof_squares.vert) : ni copie de la scène, ni lecture de sa couleur. OROSMO_DOF_REPLACE (G1493) : la scène ne peut pas être écrite (c'est
// l'historique du TAA) ; tous les carrés sont dessinés dans une autre texture et le mélange est fait ici.
#include "dof_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D ownField;     // rgb : couleur floutée, a : CoC (demi-résolution) ; linéaire
layout(set = 1, binding = 1) uniform sampler2D depthTexture;
layout(set = 1, binding = 2) uniform sampler2D nearField;    // linéaire

layout(location = 0) in vec2 uv;
layout(location = 1) flat in vec3 reach; // CoC proche maximal, CoC signés minimal et maximal du carré (dof_squares.vert)
layout(location = 2) flat in float even; // 1 : écarts de CoC du carré tous dans la tolérance
layout(location = 0) out vec4 outColor;
#ifdef OROSMO_DOF_REPLACE
layout(set = 1, binding = 3) uniform sampler2D scene;
layout(location = 3) flat in float sharp; // 1 : rien de flou n'atteint ce carré
#endif

vec3 bilateralOwn(float c)
{
    // Écarts de CoC tous dans la tolérance : rien à écarter, le filtre bilinéaire de la carte suffit.
    if (even > 0.5 && c >= reach.y - 0.01 && c <= reach.z + 0.01)
    {
        return texture(ownField, uv).rgb;
    }
    const ivec2 halfSize = textureSize(ownField, 0);
    const vec2 position = uv * vec2(halfSize) - 0.5;
    const ivec2 base = ivec2(floor(position));
    const float tolerance = dofTolerance(c);
    const vec4 cocs = textureGather(ownField, vec2(base + 1) / vec2(halfSize), 3);
    if (all(lessThanEqual(abs(cocs - c), vec4(tolerance))))
    {
        return texture(ownField, uv).rgb;
    }
    const vec2 f = position - vec2(base);
    vec3 sum = vec3(0.0);
    float total = 1e-9;
    for (int i = 0; i < 4; ++i)
    {
        const ivec2 o = ivec2(i & 1, i >> 1);
        const vec4 t = texelFetch(ownField, clamp(base + o, ivec2(0), halfSize - 1), 0);
        const float bilinear = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        const float accepted = abs(t.a - c) <= tolerance ? 1.0 : (t.a > 0.5 * kDofNoCoc ? 1e-3 : 0.0); // rien de dessiné : jamais lu
        const float w = bilinear * accepted + (t.a > 0.5 * kDofNoCoc ? 1e-6 : 0.0);
        sum += t.rgb * w;
        total += w;
    }
    return sum / total;
}

// Ce que ce pixel ajoute à la scène, et (alpha) la part de la scène qu'il cache.
vec4 blurOver()
{
    if (reach.x <= 1.0 && reach.y >= 2.0 && even > 0.5)
    {
        return vec4(texture(ownField, uv).rgb, 1.0); // carré entier loin derrière la mise au point : le champ du pixel seul
    }
    const ivec2 size = textureSize(depthTexture, 0);
    const ivec2 p = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    const float c = dofCocRadius(pc.coc, linearizeDepth(texelFetch(depthTexture, p, 0).r, pc.depth));
    const float ownBlend = saturate(abs(c) - 1.0);
    const vec4 nearColor = reach.x > 1.0 ? texture(nearField, uv) : vec4(0.0);
    const float kept = (1.0 - ownBlend) * (1.0 - nearColor.a); // part de la couleur nette
    vec3 color = nearColor.rgb;
    if (ownBlend > 0.0)
    {
        color += bilateralOwn(c) * (ownBlend * (1.0 - nearColor.a));
    }
    return vec4(color, 1.0 - kept);
}

void main()
{
#ifdef OROSMO_DOF_REPLACE
    const vec4 below = textureLod(scene, uv, 0.0);
    const vec4 over = sharp > 0.5 ? vec4(0.0) : blurOver();
    outColor = vec4(over.rgb + below.rgb * (1.0 - over.a), below.a);
#else
    outColor = blurOver();
#endif
}
