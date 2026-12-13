#version 450
// REN-19 : SMAA 1x, passe 1/3 : contours de luminance (seuil + adaptation au contraste local, comme SMAALumaEdgeDetectionPS).
// Sortie RG8 : r = contour entre le pixel et son voisin de gauche, g = entre le pixel et son voisin du dessus (ligne précédente ;
// v = 0 est la première ligne, repère du RHI A26). Coordonnées entières : aucune dépendance au filtrage.
// OROSMO_SMAA_PREDICATION (M10 bis L6, SMAACalculatePredicatedThreshold) : seuil prédiqué par la profondeur de la scène (liaison 1,
// profondeur reverse-Z ramenée en profondeur de vue linéaire par `invProj`). Là où la profondeur ne change pas (écart relatif sous
// `predication.x`), le seuil vaut `predication.y` × seuil (2 par défaut : moins de faux contours dans les textures) ; sur un
// contour géométrique, il est diminué de `predication.z` (0,4 : seuil × 2 × 0,6).
#include "post_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D scene;
#ifdef OROSMO_SMAA_PREDICATION
layout(set = 1, binding = 1) uniform sampler2D depthTexture;
#endif

layout(push_constant) uniform Push
{
    vec4 params;     // x : seuil, y : facteur d'adaptation au contraste local
    vec4 predication; // x : écart relatif de profondeur d'un contour, y : échelle du seuil, z : force (variante prédiquée)
    mat4 invProj;     // projection inverse de la caméra (variante prédiquée)
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 FragColor;

ivec2 gSize;

float lumaAt(ivec2 p) { return luminance(saturate(texelFetch(scene, clamp(p, ivec2(0), gSize - 1), 0).rgb)); }

#ifdef OROSMO_SMAA_PREDICATION
const float kFarDepth = 1.0e6; // fond (profondeur 0 en reverse-Z) et au-delà

// Profondeur de vue linéaire (positive) du pixel `p`.
float viewDepthAt(ivec2 p)
{
    const ivec2 q = clamp(p, ivec2(0), gSize - 1);
    const float depth = texelFetch(depthTexture, q, 0).r;
    if (depth <= 0.0)
    {
        return kFarDepth;
    }
    const vec2 ndc = (vec2(q) + 0.5) / vec2(gSize) * 2.0 - 1.0;
    const vec4 v = pc.invProj * vec4(ndc, depth, 1.0);
    return abs(v.w) > 1.0e-12 ? min(abs(v.z / v.w), kFarDepth) : kFarDepth;
}

// Seuil (gauche, dessus) prédiqué : SMAA_PREDICATION_SCALE × SMAA_THRESHOLD × (1 - SMAA_PREDICATION_STRENGTH × contour de profondeur).
vec2 predicatedThreshold(ivec2 p)
{
    const float c = viewDepthAt(p);
    const vec2 n = vec2(viewDepthAt(p - ivec2(1, 0)), viewDepthAt(p - ivec2(0, 1)));
    const vec2 relative = abs(c - n) / max(min(vec2(c), n), vec2(1.0e-6));
    const vec2 depthEdges = step(vec2(pc.predication.x), relative);
    return pc.predication.y * pc.params.x * (1.0 - pc.predication.z * depthEdges);
}
#endif

void main()
{
    gSize = textureSize(scene, 0);
    const ivec2 p = clamp(ivec2(uv * vec2(gSize)), ivec2(0), gSize - 1);
    const float c = lumaAt(p);
    const float l = lumaAt(p - ivec2(1, 0));
    const float t = lumaAt(p - ivec2(0, 1));
    const vec2 delta = abs(c - vec2(l, t));
#ifdef OROSMO_SMAA_PREDICATION
    vec2 edges = step(predicatedThreshold(p), delta);
#else
    vec2 edges = step(vec2(pc.params.x), delta);
#endif
    if (p.x == 0)
    {
        edges.x = 0.0; // bord de l'image : pas de voisin
    }
    if (p.y == 0)
    {
        edges.y = 0.0;
    }
    if (edges.x + edges.y > 0.0)
    {
        // Adaptation au contraste local : un contour nettement plus faible qu'un contour voisin est ignoré.
        const float r = lumaAt(p + ivec2(1, 0));
        const float b = lumaAt(p + ivec2(0, 1));
        const float ll = lumaAt(p - ivec2(2, 0));
        const float tt = lumaAt(p - ivec2(0, 2));
        vec2 maxDelta = max(delta, abs(vec2(r, b) - c));
        maxDelta = max(maxDelta, abs(vec2(ll, tt) - vec2(l, t)));
        const float finalDelta = max(maxDelta.x, maxDelta.y);
        edges *= step(vec2(finalDelta), pc.params.y * delta);
    }
    FragColor = vec4(edges, 0.0, 1.0);
}
