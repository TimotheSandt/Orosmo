#version 450
// REN-20a : flou de mouvement, reconstruction (structure de McGuire, Hennessy, Bukowski, Osman, « A Reconstruction Filter for
// Plausible Motion Blur », I3D 2012). Le pixel X est filtré le long du demi-vecteur vN de son voisinage (NeighborMax) : S échantillons
// Y en X + t · vN, un par strate de ]-1, 1[ (position dans la strate : bruit déterministe), chacun de poids 1. Un échantillon donne
// sa couleur avec la part
//     a = devant(Y, X) · cylindre(|X − Y|, |v(Y)|)   Y, plus proche, passe sur X pendant l'ouverture ;
//       + devant(X, Y) · cylindre(|X − Y|, |v(X)|)   X, qui bouge, laisse voir Y derrière lui ;
// (bornée à 1) et la couleur de X avec la part 1 − a. devant(A, B) = saturate(1 − (z(A) − z(B)) / étendue douce) ; cylindre(d, r) =
// 1 − smoothstep(0,95 r, 1,05 r, d). Différence avec l'article : ses cônes (1 − d / r), son poids 1 / |v(X)| du pixel et son terme
// 2 · cylindre · cylindre raccourcissent la traînée ; ces parts « tout ou rien » donnent la couverture d'un obturateur ouvert
// (rampe linéaire de largeur vitesse × shutter de part et d'autre du bord). |X − Y| est la distance le long de vN avant l'arrondi au
// pixel lu (sinon la rampe perd jusqu'à un demi-pixel de chaque côté). Demi-vecteurs bornés à 0,5 pixel au moins. Un voisinage
// immobile (|vN| < 0,5 pixel) garde la couleur exacte du pixel.
// G1447 : à une distance d d'au plus 0,95 fois le plus court demi-vecteur du voisinage, les deux cylindres valent 1, et l'un des deux
// « devant » aussi : la part vaut 1 sans lire ni mouvement ni profondeur (une lecture au lieu de trois quand tout bouge ensemble).
#include "camera_effects_common.glsl"
#include "motion_blur_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D scene;
layout(set = 1, binding = 1) uniform sampler2D motionTexture;
layout(set = 1, binding = 2) uniform sampler2D depthTexture;
layout(set = 1, binding = 3) uniform sampler2D neighborMax;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

float cylinder(float d, float r) { return 1.0 - smoothstep(0.95 * r, 1.05 * r, d); }
// 1 si A est devant B (ou à la même profondeur), 0 s'il est nettement derrière ; étendue douce : 2 % de la distance.
float inFront(float za, float zb) { return saturate(1.0 - (za - zb) / (0.02 * min(za, zb) + 1e-4)); }

void main()
{
    const ivec2 size = textureSize(scene, 0);
    const vec2 sizeF = vec2(size);
    const ivec2 p = clamp(ivec2(uv * sizeF), ivec2(0), size - 1);
    const vec4 center = texelFetch(scene, p, 0);
    const int k = int(pc.params.z);
    const vec3 neighbor = texelFetch(neighborMax, min(p / k, textureSize(neighborMax, 0) - 1), 0).rgb;
    const vec2 vn = neighbor.rg;
    const float certain = 0.95 * max(neighbor.b, 0.5);
    const float vnLength = length(vn);
    if (vnLength < 0.5)
    {
        outColor = center;
        return;
    }
    const vec2 vx = motionBlurHalfVector(texelFetch(motionTexture, p, 0).rg, sizeF, pc.params.x, pc.params.y);
    const float rx = max(length(vx), 0.5);
    const float zx = linearizeDepth(texelFetch(depthTexture, p, 0).r, pc.depth);
    const int n = int(pc.params.w);
    const float jitter = interleavedGradientNoise(vec2(p)) - 0.5;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < n; ++i)
    {
        const float t = mix(-1.0, 1.0, (float(i) + 0.5 + jitter) / float(n));
        const ivec2 q = clamp(ivec2(round(vec2(p) + vn * t)), ivec2(0), size - 1);
        const float d = abs(t) * vnLength; // distance avant l'arrondi au pixel : la rampe garde sa largeur exacte
        const vec3 color = texelFetch(scene, q, 0).rgb;
        if (d <= certain)
        {
            sum += color;
            continue;
        }
        const float ry = max(length(motionBlurHalfVector(texelFetch(motionTexture, q, 0).rg, sizeF, pc.params.x, pc.params.y)), 0.5);
        const float zy = linearizeDepth(texelFetch(depthTexture, q, 0).r, pc.depth);
        const float a = saturate(inFront(zy, zx) * cylinder(d, ry) + inFront(zx, zy) * cylinder(d, rx));
        sum += mix(center.rgb, color, a);
    }
    outColor = vec4(sum / float(n), center.a);
}
