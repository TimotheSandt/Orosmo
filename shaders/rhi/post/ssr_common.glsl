// REN-15 (M10 L3) : fonctions pures des réflexions écran. Mêmes formules que les références CPU de
// include/orosmo/renderer/ssr.hpp (src/renderer/post/ssr.cpp) : toute modification se reporte dans les deux.
#ifndef OROSMO_SSR_COMMON_GLSL
#define OROSMO_SSR_COMMON_GLSL

const float kSsrFar = 1.0e30;

float ssrRoughnessFade(float roughness, float fadeStart, float maxRoughness)
{
    if (!(maxRoughness > 0.0) || !(roughness < maxRoughness))
    {
        return 0.0;
    }
    float start = min(fadeStart, maxRoughness);
    if (roughness <= start)
    {
        return 1.0;
    }
    return clamp((maxRoughness - roughness) / (maxRoughness - start), 0.0, 1.0);
}

float ssrEdgeFade(vec2 uv, float border)
{
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
    {
        return 0.0;
    }
    if (!(border > 0.0))
    {
        return 1.0;
    }
    float nearest = min(min(uv.x, 1.0 - uv.x), min(uv.y, 1.0 - uv.y));
    return clamp(nearest / border, 0.0, 1.0);
}

float ssrDistanceFade(float fraction) { return clamp((1.0 - fraction) * 4.0, 0.0, 1.0); }

// Confiance selon la profondeur du rayon derrière la surface touchée : 1 jusqu'à la moitié de l'épaisseur, 0 à l'épaisseur.
float ssrThicknessFade(float penetration, float thickness)
{
    if (!(thickness > 0.0))
    {
        return penetration <= 0.0 ? 1.0 : 0.0;
    }
    float halfThickness = 0.5 * thickness;
    float x = clamp((penetration - halfThickness) / halfThickness, 0.0, 1.0);
    return 1.0 - x * x * (3.0 - 2.0 * x);
}

// Rayon qui revient vers la caméra (z de vue de sa direction) : 1 jusqu'à 0,25, 0 à partir de 0,75.
float ssrTowardCameraFade(float directionZ)
{
    float x = clamp((directionZ - 0.25) / 0.5, 0.0, 1.0);
    return 1.0 - x * x * (3.0 - 2.0 * x);
}

// Rayon du cône du reflet en pixels : rugosité² × longueur du rayon à l'écran, borné.
const float kSsrMaxConeRadius = 8.0;
float ssrConeRadius(float roughness, float rayPixels)
{
    float r = clamp(roughness, 0.0, 1.0);
    return clamp(r * r * max(rayPixels, 0.0), 0.0, kSsrMaxConeRadius);
}

vec3 ssrEnvBrdfApprox(vec3 f0, float roughness, float nDotV)
{
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = clamp(roughness, 0.0, 1.0) * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * clamp(nDotV, 0.0, 1.0))) * r.x + r.y;
    float a = -1.04 * a004 + r.z;
    float b = 1.04 * a004 + r.w;
    return f0 * a + vec3(b);
}

// Rayon en espace écran (voir SsrRay) : s0, s1 (uv), k = 1/w, q = z vue / w, tMax, valide.
struct SsrRay
{
    vec2 s0;
    vec2 s1;
    float k0;
    float k1;
    float q0;
    float q1;
    float tMax;
    bool valid;
};

SsrRay ssrMakeRay(vec3 viewPosition, vec3 direction, mat4 projection, float maxDistance, float nearZ)
{
    float len = maxDistance;
    if (direction.z > 0.0)
    {
        len = min(len, 0.99 * (nearZ - viewPosition.z) / direction.z);
    }
    vec3 end = viewPosition + direction * len;
    vec4 h0 = projection * vec4(viewPosition, 1.0);
    vec4 h1 = projection * vec4(end, 1.0);
    SsrRay ray;
    ray.k0 = 1.0 / h0.w;
    ray.k1 = 1.0 / h1.w;
    ray.q0 = viewPosition.z * ray.k0;
    ray.q1 = end.z * ray.k1;
    ray.s0 = vec2(0.5) + vec2(0.5, -0.5) * h0.xy * ray.k0; // uv : v = 0 en haut
    ray.s1 = vec2(0.5) + vec2(0.5, -0.5) * h1.xy * ray.k1;
    // Fin dans l'écran : premier bord atteint dans le sens du rayon (dalle [0, 1]²).
    vec2 d = ray.s1 - ray.s0;
    vec2 exits = (vec2(greaterThan(d, vec2(0.0))) - ray.s0) / mix(d, vec2(1e-12), equal(d, vec2(0.0)));
    ray.tMax = clamp(min(abs(exits.x), abs(exits.y)), 0.0, 1.0);
    vec2 fromCenter = abs(ray.s0 - 0.5);
    ray.valid = viewPosition.z < nearZ && maxDistance > 0.0 && min(h0.w, h1.w) > 0.0 && max(fromCenter.x, fromCenter.y) <= 0.5;
    return ray;
}

// Grandeur linéaire en t le long d'un rayon à l'écran, décroissante avec la profondeur : son inverse en perspective, son opposé en
// orthographique. La marche Hi-Z compare des valeurs de ssrScreenDepth, sans division. Deux fois : la profondeur.
vec2 ssrScreenDepth(vec2 depth, bool orthographic) { return orthographic ? -depth : 1.0 / depth; }

// G1411 : les réflexions lisent la profondeur de la scène elle-même (D32F, z inversé : 0 au loin et sans géométrie), pas une copie
// linéaire. ssrScreenDepth en est une fonction affine, sans division : x + y × profondeur (`terms`, deux termes de la projection).
vec2 ssrDepthTerms(mat4 projection)
{
    return projection[3][3] == 1.0 ? vec2(-projection[3][2], 1.0) / projection[2][2] : vec2(projection[2][2], 1.0) / projection[3][2];
}

// Profondeur linéaire (distance le long de l'axe de la vue) d'une profondeur de la scène ; 0 sans géométrie.
float ssrLinearDepth(float sceneDepth, vec2 terms, bool orthographic)
{
    float screen = terms.x + terms.y * sceneDepth;
    return sceneDepth > 0.0 ? (orthographic ? -screen : 1.0 / screen) : 0.0;
}

// Ce qu'un rayon peut toucher dans un pixel de profondeur `sceneDepth` (0 : pas de géométrie, rien) : ssrScreenDepth de la surface, et de
// la profondeur à partir de laquelle le rayon passe derrière elle.
vec2 ssrScreenRange(float sceneDepth, vec2 terms, float thickness, bool orthographic)
{
    if (sceneDepth <= 0.0)
    {
        return ssrScreenDepth(vec2(kSsrFar, thickness), orthographic);
    }
    float screen = terms.x + terms.y * sceneDepth;
    return vec2(screen, orthographic ? screen - thickness : screen / (1.0 + thickness * screen));
}

float ssrRayDepth(SsrRay ray, float t)
{
    float k = ray.k0 + (ray.k1 - ray.k0) * t;
    float q = ray.q0 + (ray.q1 - ray.q0) * t;
    return -q / k;
}

float ssrRayTAtDepth(SsrRay ray, float depth, float fallback)
{
    float denominator = (ray.q1 - ray.q0) + depth * (ray.k1 - ray.k0);
    if (abs(denominator) < 1e-12)
    {
        return fallback;
    }
    return -(ray.q0 + depth * ray.k0) / denominator;
}

vec2 ssrRayUv(SsrRay ray, float t) { return ray.s0 + (ray.s1 - ray.s0) * t; }

#endif
