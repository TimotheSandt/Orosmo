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
#define OROSMO_GI_MAX_GRIDS 12 // M10 bis L12 : kMaxGiGrids (8 volumes manuels, 4 cascades)

// M10 bis L12 : une grille de sondes (GpuGiVolume, gi_feature.hpp), dans l'ordre de lecture (la plus fine d'abord).
struct GiVolume
{
    vec4 origin; // xyz : sonde logique (0, 0, 0), repère des shaders ; w : intensité (0 : grille ignorée)
    vec4 cell;   // xyz : cellule ; w : décalage le long de la normale (m)
    vec4 bias;   // x : décalage vers l'observateur (m) ; y : demi-cellule la plus petite (fondu hors de la boîte) ; zw : 0
    ivec4 counts; // xyz : sondes par axe ; w : première sonde dans le tampon et l'atlas (rangement)
    ivec4 scroll; // xyz : décalage torique d'une cascade (sonde logique c rangée à (c + scroll) % counts) ; 0 pour un volume ; w : 0
};

// En-tête de la liaison GiData (gi.glsl, gi_project.comp) : même disposition std430 que GpuGiHeader.
#define OROSMO_GI_DATA_HEADER                                                                                                          \
    vec4 volumeInfo; /* x : grilles ; y : 0 ; zw : 1 / taille de l'atlas de visibilité */                                              \
    vec4 reflection; /* x : sondes de reflet ; y : dernier niveau (rugosité 1) ; z : intensité ; w : 0 */                              \
    vec4 reflectionPosition[OROSMO_GI_MAX_REFLECTION_PROBES]; /* xyz : point de capture ; w : couche */                                \
    vec4 reflectionBoxMin[OROSMO_GI_MAX_REFLECTION_PROBES];   /* xyz ; w : fondu (m) */                                                \
    vec4 reflectionBoxMax[OROSMO_GI_MAX_REFLECTION_PROBES];   /* xyz ; w : 1 une fois capturée ou chargée */                           \
    GiVolume volumes[OROSMO_GI_MAX_GRIDS];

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

// Position du texel (x, y) (ligne 0 en haut) d'une face de `size` texels, dans [-1, 1]² (y vers le haut).
vec2 giCaptureNdc(vec2 texel, float size) { return vec2(2.0 * (texel.x + 0.5) / size - 1.0, 1.0 - 2.0 * (texel.y + 0.5) / size); }

// Direction du texel (x, y) d'une face de `size` texels (captureTexelDirection).
vec3 giCaptureDirection(int face, vec2 texel, float size)
{
    vec2 ndc = giCaptureNdc(texel, size);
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

// Face et coordonnées (texels, continues) d'une direction : inverse de giCaptureDirection. Écrite par axe (droite, haut, avant de chaque
// face), sans passer par giFaceForward et giFaceUp : appelée pour chaque échantillon du préfiltrage des reflets.
void giCaptureFaceOf(vec3 d, float size, out int face, out vec2 texel)
{
    const vec3 a = abs(d);
    vec3 p; // droite, haut, avant
    if (a.x >= a.y && a.x >= a.z)
    {
        face = d.x > 0.0 ? 0 : 1;
        p = vec3(d.x > 0.0 ? d.z : -d.z, d.y, a.x);
    }
    else if (a.y >= a.z)
    {
        face = d.y > 0.0 ? 2 : 3;
        p = vec3(-d.x, d.y > 0.0 ? -d.z : d.z, a.y);
    }
    else
    {
        face = d.z > 0.0 ? 4 : 5;
        p = vec3(d.z > 0.0 ? -d.x : d.x, d.y, a.z);
    }
    texel = (vec2(p.x, -p.y) / p.z + 1.0) * (0.5 * size);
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
    const uvec2 tile = uvec2(uint(index) % uint(OROSMO_GI_TILES_PER_ROW), uint(index) / uint(OROSMO_GI_TILES_PER_ROW));
    return ivec2(tile) * OROSMO_GI_VISIBILITY_TILE;
}

#endif
