// M10 L6 (REN-15) : conventions partagées de l'éclairage global par sondes (include/orosmo/renderer/probe_volume.hpp, références
// CPU dans src/renderer/probe_volume.cpp) : faces des captures, poids de Chebyshev, tuiles de l'atlas de visibilité.
#ifndef OROSMO_GI_COMMON_GLSL
#define OROSMO_GI_COMMON_GLSL

#include "../include/orosmo/math.glsl"
#include "../include/orosmo/coords.glsl"
#include "ibl_common.glsl"

#define OROSMO_GI_VISIBILITY_TEXELS 8
#define OROSMO_GI_VISIBILITY_TILE 10
#define OROSMO_GI_TILES_PER_ROW 64
#define OROSMO_GI_MAX_REFLECTION_PROBES 8

// Face f d'une capture : avant, haut (captureFaceForward / captureFaceUp).
vec3 giFaceForward(int f)
{
    return f == 0 ? vec3(1.0, 0.0, 0.0)
         : f == 1 ? vec3(-1.0, 0.0, 0.0)
         : f == 2 ? vec3(0.0, 1.0, 0.0)
         : f == 3 ? vec3(0.0, -1.0, 0.0)
         : f == 4 ? vec3(0.0, 0.0, 1.0)
                  : vec3(0.0, 0.0, -1.0);
}

vec3 giFaceUp(int f) { return f == 2 ? vec3(0.0, 0.0, -1.0) : f == 3 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0); }

// Direction du texel (x, y) (ligne 0 en haut) d'une face de `size` texels (captureTexelDirection).
vec3 giCaptureDirection(int face, vec2 texel, float size)
{
    vec2 ndc = vec2(2.0 * (texel.x + 0.5) / size - 1.0, 1.0 - 2.0 * (texel.y + 0.5) / size);
    vec3 forward = giFaceForward(face);
    vec3 up = giFaceUp(face);
    return normalize(forward + cross(forward, up) * ndc.x + up * ndc.y);
}

// Angle solide d'un texel (captureTexelSolidAngle).
float giTexelSolidAngle(vec2 texel, float size)
{
    vec2 uv = 2.0 * (texel + 0.5) / size - 1.0;
    float r2 = 1.0 + dot(uv, uv);
    return 4.0 / (size * size) / (r2 * sqrt(r2));
}

// Face et coordonnées (texels, continues) d'une direction : inverse de giCaptureDirection.
void giCaptureFaceOf(vec3 d, float size, out int face, out vec2 texel)
{
    vec3 a = abs(d);
    if (a.x >= a.y && a.x >= a.z)
    {
        face = d.x > 0.0 ? 0 : 1;
    }
    else if (a.y >= a.z)
    {
        face = d.y > 0.0 ? 2 : 3;
    }
    else
    {
        face = d.z > 0.0 ? 4 : 5;
    }
    vec3 forward = giFaceForward(face);
    vec3 up = giFaceUp(face);
    vec3 p = d / dot(d, forward);
    vec2 ndc = vec2(dot(p, cross(forward, up)), dot(p, up));
    texel = vec2((ndc.x + 1.0) * 0.5 * size, (1.0 - ndc.y) * 0.5 * size);
}

// Poids de Chebyshev (chebyshevVisibility).
float giChebyshev(vec2 moments, float distance)
{
    if (distance <= moments.x)
    {
        return 1.0;
    }
    float variance = abs(moments.y - moments.x * moments.x);
    float d = distance - moments.x;
    float p = variance / (variance + d * d);
    return max(p * p * p, 0.0);
}

// Coin (bordure comprise) de la tuile de visibilité de la sonde `index` (visibilityTileOrigin).
ivec2 giVisibilityTile(int index)
{
    return ivec2(index % OROSMO_GI_TILES_PER_ROW, index / OROSMO_GI_TILES_PER_ROW) * OROSMO_GI_VISIBILITY_TILE;
}

#endif
