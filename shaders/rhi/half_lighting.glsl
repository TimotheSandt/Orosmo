// G1312 : lecture de l'éclairage à demi-résolution par un matériau (HalfLighting, half_lighting.hpp ; définition
// OROSMO_HALF_LIGHTING : nombre de tuiles). Quatre texels voisins, pondérés comme un filtre bilinéaire, gardés seulement s'ils sont sur
// la même surface que le pixel : même orientation, et profondeur que le plan de la surface aurait à leur place. Pas assez de voisins
// gardés (bord d'objet, transparent, dessin absent de la pré-passe) : `orosmoHalfUsable` est faux et le matériau fait le calcul entier.
// À inclure après frame_data.glsl.
#ifndef OROSMO_HALF_LIGHTING_GLSL
#define OROSMO_HALF_LIGHTING_GLSL

#include "../include/orosmo/coords.glsl"
#include "half_match.glsl"

layout(set = 0, binding = 13) uniform sampler2D orosmoHalfLighting; // kHalfLightingBinding

#define OROSMO_HALF_GI_TILE 1     // kHalfGiTile
#define OROSMO_HALF_SHADOW_TILE 2 // kHalfShadowTile
#define OROSMO_HALF_AREA_TILE 3   // kHalfAreaTile (définition OROSMO_AREA_HALF)
// Rangées de tuiles : la seconde porte les bords de la tuile des lumières locales (G1471, area_edges.comp, définition OROSMO_AREA_EDGES).
#ifdef OROSMO_AREA_EDGES
#define OROSMO_HALF_ROWS 2
#else
#define OROSMO_HALF_ROWS 1
#endif
// Bords rapides (HalfLightingEdges::kFast, définition OROSMO_HALF_FAST_EDGES) : aucun calcul entier dans le programme, un pixel sans voisin
// sur sa surface prend le plus ressemblant. Seulement pour ce qui est dans la pré-passe : un objet transparent, ou dessiné hors d'elle
// (OROSMO_OUTSIDE_PREPASS : foules, objets pilotés par le GPU), lirait la lumière de ce qui est derrière lui.
#if defined(OROSMO_HALF_FAST_EDGES) && !defined(OROSMO_TRANSPARENT) && !defined(OROSMO_PBR_ALPHA_BLEND) && !defined(OROSMO_PBR_TRANSMISSION) &&     \
    !defined(OROSMO_OUTSIDE_PREPASS)
#define OROSMO_HALF_ONLY 1
#endif

bool orosmoHalfUsable = false;
bool orosmoHalfSameSurface = false; // assez de voisins sur la surface du pixel ; en bords rapides, orosmoHalfUsable est vrai même sans eux
ivec2 orosmoHalfTile;
float orosmoHalfDepth = 0.0; // profondeur linéaire du pixel
// G1471 : pixel que le triangle ne couvre pas, calculé par le GPU pour les dérivées des trois autres de son carré de 2 × 2 : son résultat est
// jeté. Au bord d'un objet, ce qu'il verrait est derrière : sans ce test, il ferait tout le calcul entier, et ses voisins l'attendraient.
bool orosmoHalfHelper() { return gl_SampleMaskIn[0] == 0; }
ivec2 orosmoHalfTexels[4];
vec4 orosmoHalfWeights;

// À appeler une fois par pixel, en flot uniforme (dérivées), avant orosmoHalfRead. `position`, `n` : ceux de l'éclairage (repère des
// shaders, normale unitaire).
void orosmoHalfPrepare(vec3 position, vec3 n)
{
    // Inverse de la profondeur linéaire (troisième ligne de la vue) : affine à l'écran sur un plan.
    const vec4 forward = vec4(frame.view[0][2], frame.view[1][2], frame.view[2][2], frame.view[3][2]);
    const float inverseDepth = -1.0 / dot(forward, vec4(position, 1.0));
    const vec2 encoded = octEncode(n);
    const vec2 slope = vec2(dFdx(inverseDepth), dFdy(inverseDepth));
    const ivec2 size = textureSize(orosmoHalfLighting, 0);
    orosmoHalfTile = ivec2(size.x / OROSMO_HALF_LIGHTING, size.y / OROSMO_HALF_ROWS);
    orosmoHalfDepth = 1.0 / inverseDepth;
    const vec2 at = (gl_FragCoord.xy - 0.5) * 0.5; // le texel (x, y) vaut pour le pixel (2x, 2y)
    const vec2 base = floor(at);
    const vec2 f = at - base;
    vec4 weights = vec4(0.0);
#ifdef OROSMO_HALF_ONLY
    float closest = 1.0e30;
    int nearest = 0;
#endif
    for (int k = 0; k < 4; ++k)
    {
        const vec2 corner = vec2(float(k & 1), float(k >> 1));
        const ivec2 texel = min(ivec2(base + corner), orosmoHalfTile - 1);
        orosmoHalfTexels[k] = texel;
        const vec4 guide = texelFetch(orosmoHalfLighting, texel, 0);
        const vec2 offset = vec2(texel) * 2.0 + 0.5 - gl_FragCoord.xy;
        const float expected = 1.0 / (inverseDepth + dot(slope, offset));
        const vec2 w = mix(vec2(1.0) - f, f, corner);
        weights[k] = halfSameSurface(guide, expected, encoded) ? w.x * w.y : 0.0;
#ifdef OROSMO_HALF_ONLY
        const vec2 turned = guide.xy - encoded;
        const float gap = abs(guide.z - expected) / max(guide.z, 1.0e-3) + dot(turned, turned);
        nearest = gap < closest ? k : nearest;
        closest = min(gap, closest);
#endif
    }
    if (orosmoHalfHelper())
    {
        weights = vec4(1.0, 0.0, 0.0, 0.0); // n'importe quelle valeur, pourvu qu'elle soit lue et non calculée
    }
    const float total = weights.x + weights.y + weights.z + weights.w;
    orosmoHalfSameSurface = total >= kHalfMinWeight;
#ifdef OROSMO_HALF_ONLY
    orosmoHalfUsable = true;
    orosmoHalfWeights = total > 0.0 ? weights / total : vec4(equal(ivec4(nearest), ivec4(0, 1, 2, 3)));
#else
    orosmoHalfUsable = orosmoHalfSameSurface;
    orosmoHalfWeights = orosmoHalfUsable ? weights / total : vec4(0.0);
#endif
}

// Valeur agrandie de la tuile `tile` (seulement si orosmoHalfUsable).
vec4 orosmoHalfRead(int tile)
{
    vec4 sum = vec4(0.0);
    for (int k = 0; k < 4; ++k)
    {
        sum += orosmoHalfWeights[k] * texelFetch(orosmoHalfLighting, orosmoHalfTexels[k] + ivec2(tile * orosmoHalfTile.x, 0), 0);
    }
    return sum;
}

#endif
