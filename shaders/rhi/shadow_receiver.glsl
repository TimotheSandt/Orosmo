// REN-06 à REN-08 : lecture des ombres par un matériau (récepteur). À inclure par un fragment shader qui définit
// OROSMO_SHADOWS (mesh.frag le fait). Le groupe 1 du matériau porte l'atlas (binding 6, échantillonneur de comparaison), le bloc
// des ombres (binding 7) et le même atlas lu sans comparaison (binding 8, M10 L4b : profondeur des bloqueurs du PCSS) :
// ShadowFeature::receiverGroup(), ou ShadowFeature::appendReceiverBindings dans le groupe du matériau.
// Disposition std140 identique à orosmo::renderer::ShadowGpuData (shadow_feature.hpp, vérifiée par static_assert).
// Positions dans le repère des shaders (monde, ou relatif à la caméra en rendu relatif : les matrices en tiennent compte).
#ifndef OROSMO_SHADOW_RECEIVER_GLSL
#define OROSMO_SHADOW_RECEIVER_GLSL

#include "../include/orosmo/shadow.glsl"

#define OROSMO_SHADOW_CASCADES 4
#define OROSMO_SHADOW_SPOTS 8
#define OROSMO_SHADOW_DEDICATED 128
#define OROSMO_SHADOW_POINTS 4
#define OROSMO_SHADOW_POINT_FACES 24

// Tuile de plus (casters mobiles d'une lumière à deux résolutions, ombre dédiée) : orosmo::renderer::ShadowTileData.
struct OrosmoShadowTile
{
    mat4 matrix;
    vec4 rect;
    vec4 params;
};

layout(set = 1, binding = 6) uniform sampler2DShadow orosmoShadowAtlas;
// M10 L4b : le même atlas, échantillonneur au plus proche sans comparaison (liaison haute, rhi::flatBinding) : profondeur lue.
layout(set = 1, binding = 8) uniform sampler2D orosmoShadowDepth;

layout(set = 1, binding = 7, std140) uniform OrosmoShadowBlock
{
    mat4 cascadeMatrix[OROSMO_SHADOW_CASCADES]; // repère des shaders -> (u, v, profondeur) dans l'atlas
    vec4 cascadeRect[OROSMO_SHADOW_CASCADES];   // tuile : u0, v0, u1, v1
    vec4 cascadeParams[OROSMO_SHADOW_CASCADES]; // x : texel (m), y : 1 / profondeur couverte (m), z : 1 si dessinée, w : zone de fondu (uv)
    vec4 directional;                           // x : index de la lumière (-1 : aucune), y : cascades, z, w : fondu (m)
    vec4 filtering;                                // x : rayon PCF, y : biais constant, z : biais de pente, w : décalage normal (texels)
    vec4 atlas;                                 // x : 1 / taille, y : taille, z : projecteurs, w : ombres dédiées
    mat4 spotMatrix[OROSMO_SHADOW_SPOTS];       // repère des shaders -> clip (u, v après division par w)
    vec4 spotRect[OROSMO_SHADOW_SPOTS];
    vec4 spotParams[OROSMO_SHADOW_SPOTS];       // x : index de la lumière, y : proche, z : lointain, w : texel à 1 m
    vec4 spotPosition[OROSMO_SHADOW_SPOTS];     // xyz : position (repère des shaders), w : début du fondu (distance à la caméra)
    vec4 spotDirection[OROSMO_SHADOW_SPOTS];    // xyz : direction, w : fin du fondu
    OrosmoShadowTile cascadeMoving[OROSMO_SHADOW_CASCADES];
    OrosmoShadowTile spotMoving[OROSMO_SHADOW_SPOTS];
    vec4 points;                                       // x : ombres omnidirectionnelles (REN-09) ; y : ombres dédiées locales (M10 L8)
    vec4 pointPosition[OROSMO_SHADOW_POINTS];          // xyz : position (repère des shaders), w : début du fondu
    vec4 pointParams[OROSMO_SHADOW_POINTS];            // x : index de la lumière, y : proche, z : lointain, w : fin du fondu
    vec4 pointFaceRect[OROSMO_SHADOW_POINT_FACES];     // face f de l'ombre p : p * 6 + f
    vec4 pointFaceParams[OROSMO_SHADOW_POINT_FACES];   // x : tangente du demi-angle, y : texel à 1 m, z : 1 si dessinée, w : rayon de la source (m)
    vec4 soft;          // M10 L4 (PCSS) : x : échantillons du filtre (0 : éteinte), y : de la recherche, z : rayon maximal (texels), w : 1 si tourné
    vec4 softSun;       // x : tangente du rayon apparent du soleil
    vec4 spotSource[2]; // rayon de la source (m) du projecteur s : [s / 4][s % 4]
    mat4 contactMatrix; // M10 bis L11 : repère des shaders -> clip de l'image précédente (profondeur relue des ombres de contact)
    vec4 contact;       // x : longueur (m), y : pas, z : épaisseur (m), w : 1 si la profondeur relue est valide
    vec4 contactDepth;  // x : A = P[2][2], y : B = P[3][2] de l'image précédente, z : 1 si orthographique
    OrosmoShadowTile dedicated[OROSMO_SHADOW_DEDICATED]; // directionnelle (atlas.w), puis lumières locales (points.y)
} orosmoShadows;

// API-24 : réglages d'ombre de l'objet (shadow_flags.glsl) ; bit 0 : l'objet ne reçoit pas d'ombre. Un bit par dessin, pas de
// variante de pipeline.
#include "shadow_flags.glsl"
// Pixel qui choisit la rotation du disque de la pénombre : celui du fragment, ou celui que donne un shader de calcul (shadow_half.comp).
#ifndef OROSMO_SHADOW_PIXEL
#define OROSMO_SHADOW_PIXEL gl_FragCoord.xy
#endif

// M10 bis L11 : profondeur (reverse-Z) de la scène de l'image précédente, recopiée par ShadowFeature (kContactDepthBinding du groupe 0,
// seulement avec OROSMO_CONTACT_SHADOWS, que ShadowFeature::shaderDefines donne quand les ombres de contact sont allumées).
#ifdef OROSMO_CONTACT_SHADOWS
layout(set = 0, binding = 15) uniform sampler2D orosmoContactDepth;
#endif

bool orosmoInsideTile(vec2 uv, vec4 rect, float margin)
{
    return all(greaterThanEqual(uv, rect.xy + vec2(margin))) && all(lessThanEqual(uv, rect.zw - vec2(margin)));
}

float orosmoFade(float distanceToEye, float fadeStart, float fadeEnd)
{
    return saturate((fadeEnd - distanceToEye) / max(fadeEnd - fadeStart, 1e-4));
}

// REN-09 : faces d'un cube (+X, -X, +Y, -Y, +Z, -Z), même table que orosmo::renderer::pointFaceBasis ; face d'une direction :
// axe dominant, à égalité x puis y puis z (pointShadowFace).
const vec3 kOrosmoCubeForward[6] = vec3[6](vec3(1, 0, 0), vec3(-1, 0, 0), vec3(0, 1, 0), vec3(0, -1, 0), vec3(0, 0, 1), vec3(0, 0, -1));
const vec3 kOrosmoCubeUp[6] = vec3[6](vec3(0, 1, 0), vec3(0, 1, 0), vec3(0, 0, 1), vec3(0, 0, 1), vec3(0, 1, 0), vec3(0, 1, 0));
const vec3 kOrosmoCubeRight[6] = vec3[6](vec3(0, 0, 1), vec3(0, 0, -1), vec3(1, 0, 0), vec3(-1, 0, 0), vec3(-1, 0, 0), vec3(1, 0, 0));

int orosmoCubeFace(vec3 v)
{
    const vec3 a = abs(v);
    if (a.x >= a.y && a.x >= a.z)
    {
        return v.x >= 0.0 ? 0 : 1;
    }
    if (a.y >= a.z)
    {
        return v.y >= 0.0 ? 2 : 3;
    }
    return v.z >= 0.0 ? 4 : 5;
}

// ── M10 L4 (REN-09) : pénombre variable (PCSS) ─────────────────────────────────────────────────────────────────────────
// Allumée quand soft.x > 0 (ShadowSettings::softShadows) ; sinon chaque vue garde son PCF (shadowPcf), à l'identique. PCSS classique
// (M10 L4b) : la recherche lit la profondeur des bloqueurs (orosmoShadowDepth, sans comparaison) et en fait la moyenne ; la pénombre
// vient de cette profondeur moyenne. Copies CPU des formules : shadows.hpp (pcssPerspectivePenumbra, pcssOrthoPenumbra,
// pcssPerspectiveLinearDepth, pcssAverageBlockerDepth, vogelDiskSample, pointShadowKernelBound).
#define OROSMO_PCSS_ORTHO 0
#define OROSMO_PCSS_SPOT 1
#define OROSMO_PCSS_FACE 2

// Vue lue par le PCSS : projection d'un point du repère des shaders en (u, v, profondeur linéaire), retour à la profondeur de l'atlas.
struct OrosmoPcssView
{
    int kind;
    mat4 matrix;      // orthographique : repère des shaders -> (u, v, z) ; projecteur : -> clip (u, v après division par w, w : profondeur)
    vec3 origin;      // face : position de la lumière
    int face;         // face : rang dans les tables du cube
    float tanHalf;    // face
    vec4 rect;        // tuile
    float nearPlane;  // projecteur, face
    float farPlane;
    float texel;      // orthographique : côté d'un texel (m) ; projecteur, face : à 1 m
    float depthRange; // orthographique : mètres couverts par z dans [0, 1]
    float source;     // orthographique : tangente du rayon apparent de la source ; projecteur, face : rayon (m)
    bool extend;      // orthographique : ombre prolongée au-delà de la profondeur couverte (ombre dédiée)
};

bool orosmoSoftShadows()
{
    return orosmoShadows.soft.x > 0.0;
}

OrosmoPcssView orosmoOrthoPcssView(mat4 matrix, vec4 rect, vec4 params, bool extend)
{
    return OrosmoPcssView(OROSMO_PCSS_ORTHO, matrix, vec3(0.0), 0, 1.0, rect, 0.0, 1.0, params.x, 1.0 / params.y, orosmoShadows.softSun.x, extend);
}

vec3 orosmoPcssProject(OrosmoPcssView v, vec3 p)
{
    if (v.kind == OROSMO_PCSS_ORTHO)
    {
        return (v.matrix * vec4(p, 1.0)).xyz;
    }
    if (v.kind == OROSMO_PCSS_SPOT)
    {
        const vec4 clip = v.matrix * vec4(p, 1.0);
        return vec3(clip.xy / clip.w, clip.w);
    }
    const vec3 q = p - v.origin;
    const float depth = dot(q, kOrosmoCubeForward[v.face]);
    const vec2 ndc = vec2(dot(q, kOrosmoCubeRight[v.face]), dot(q, kOrosmoCubeUp[v.face])) / (depth * v.tanHalf);
    return vec3(mix(v.rect.x, v.rect.z, 0.5 + 0.5 * ndc.x), mix(v.rect.y, v.rect.w, 0.5 - 0.5 * ndc.y), depth);
}

// Profondeur linéaire -> profondeur comparée dans l'atlas (projecteur et face : même formule que le PCF).
float orosmoPcssRef(OrosmoPcssView v, float depth)
{
    if (v.kind == OROSMO_PCSS_ORTHO)
    {
        return v.extend ? min(depth, 0.99999) : depth;
    }
    const float d = max(depth, v.nearPlane);
    return v.farPlane * (d - v.nearPlane) / (d * (v.farPlane - v.nearPlane));
}

// Profondeur lue dans l'atlas -> profondeur linéaire (inverse de orosmoPcssRef ; pcssPerspectiveLinearDepth). Orthographique :
// déjà linéaire, dans l'unité de la vue (depthRange mètres).
float orosmoPcssLinear(OrosmoPcssView v, float stored)
{
    if (v.kind == OROSMO_PCSS_ORTHO)
    {
        return stored;
    }
    return v.nearPlane * v.farPlane / (v.farPlane - stored * (v.farPlane - v.nearPlane));
}

// Côté d'un texel au récepteur (m).
float orosmoPcssWorldTexel(OrosmoPcssView v, float depth)
{
    return v.kind == OROSMO_PCSS_ORTHO ? v.texel : v.texel * depth;
}

// Pénombre (texels) d'un bloqueur à la profondeur linéaire `blocker` pour un récepteur à `depth` (pcssOrthoPenumbra,
// pcssPerspectivePenumbra) ; 0 si le bloqueur n'est pas devant le récepteur.
float orosmoPcssPenumbra(OrosmoPcssView v, float depth, float blocker)
{
    if (v.kind == OROSMO_PCSS_ORTHO)
    {
        return v.source * max(depth - blocker, 0.0) * v.depthRange / v.texel;
    }
    return v.source * max(depth - blocker, 0.0) / (max(blocker, 1e-6) * v.texel * depth);
}

// Pénombre d'un bloqueur à la profondeur la plus proche de la lumière que la vue contient (début de la vue, plan proche).
float orosmoPcssMaxPenumbra(OrosmoPcssView v, float depth)
{
    return orosmoPcssPenumbra(v, depth, v.kind == OROSMO_PCSS_ORTHO ? 0.0 : v.nearPlane);
}

// Bruit par pixel (« interleaved gradient noise ») : angle du disque d'échantillons.
float orosmoPcssNoise(vec2 pixel)
{
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

// Disque de Vogel (vogelDiskSample, C++) parcouru dans l'ordre : `spoke` part de (cos, sin) de l'angle du pixel et tourne de l'angle
// d'or (2,39996323 rad) à chaque échantillon, sans cos ni sin dans les boucles (G1306).
float orosmoVogelRadius(int index, float inverseCount)
{
    return sqrt((float(index) + 0.5) * inverseCount);
}

vec2 orosmoVogelTurn(vec2 spoke)
{
    return vec2(-0.73736888 * spoke.x - 0.67549029 * spoke.y, 0.67549029 * spoke.x - 0.73736888 * spoke.y);
}

// Visibilité PCSS au point `p` (repère des shaders, déjà décalé le long de la normale `n`) de profondeur linéaire `depth` (biais
// compris). Noyau de rayon la pénombre de la profondeur moyenne des bloqueurs, borné à [minRadius, maxRadius] texels ; sans pénombre possible (source
// nulle, récepteur collé à la lumière) : le PCF ordinaire.
float orosmoPcss(OrosmoPcssView v, vec3 p, vec3 n, float depth, float minRadius, float maxRadius)
{
    const float texel = orosmoShadows.atlas.x;
    const vec3 base = orosmoPcssProject(v, p);
    const vec2 uv = base.xy;
    const float wMax = min(maxRadius, orosmoPcssMaxPenumbra(v, depth));
    if (!(v.source > 0.0) || !(wMax > minRadius))
    {
        return shadowPcf(orosmoShadowAtlas, vec3(uv, orosmoPcssRef(v, depth)), vec2(texel), int(orosmoShadows.filtering.x));
    }
    const vec2 lo = v.rect.xy + vec2(0.5 * texel);
    const vec2 hi = v.rect.zw - vec2(0.5 * texel);
    // Plan du récepteur : variation de la profondeur linéaire par unité d'uv (différences finies le long de deux tangentes longues
    // d'un texel) ; chaque échantillon est comparé à la profondeur du plan sous lui, pas à celle du centre (sinon : acné sur les pentes
    // dès que le noyau dépasse le biais de pente). Bornée à une pente de 10, comme shadowSlopeBias.
    const vec3 t1 = normalize(cross(n, abs(n.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    const vec3 t2 = cross(n, t1);
    const float step = orosmoPcssWorldTexel(v, depth);
    const vec3 a = orosmoPcssProject(v, p + t1 * step) - base;
    const vec3 b = orosmoPcssProject(v, p + t2 * step) - base;
    const float det = a.x * b.y - a.y * b.x;
    vec2 gradient = vec2(0.0);
    if (abs(det) > 1e-20)
    {
        gradient = vec2(a.z * b.y - a.y * b.z, a.x * b.z - a.z * b.x) / det;
    }
    const float maxSlope = 10.0 * (v.kind == OROSMO_PCSS_ORTHO ? v.texel / v.depthRange : step) / texel;
    const float slope = length(gradient);
    if (slope > maxSlope)
    {
        gradient *= maxSlope / slope;
    }
    const float angle = orosmoShadows.soft.w > 0.0 ? 6.28318531 * orosmoPcssNoise(OROSMO_SHADOW_PIXEL) : 0.0;
    const vec2 firstSpoke = vec2(cos(angle), sin(angle));
    const int searchCount = int(orosmoShadows.soft.y);
    // Bloqueurs (M10 L4b) : échantillons de la zone (rayon wMax) dont la profondeur lue est plus proche de la lumière que le plan du
    // récepteur sous eux ; leur profondeur linéaire moyenne donne la pénombre. Aucun : éclairé, sans filtre. L'échantillon 0 est le
    // point lui-même (un petit bloqueur juste au-dessus n'échappe pas à une zone large et peu échantillonnée), puis le disque.
    float blockerSum = 0.0;
    float blockers = 0.0;
    vec2 spoke = firstSpoke;
    const float searchInverse = 1.0 / float(searchCount);
    for (int i = 0; i <= searchCount; ++i)
    {
        vec2 o = vec2(0.0);
        if (i > 0)
        {
            o = spoke * (orosmoVogelRadius(i - 1, searchInverse) * wMax * texel);
            spoke = orosmoVogelTurn(spoke);
        }
        const float stored = textureLod(orosmoShadowDepth, clamp(uv + o, lo, hi), 0.0).r;
        if (stored < orosmoPcssRef(v, depth + dot(gradient, o)))
        {
            blockerSum += orosmoPcssLinear(v, stored);
            blockers += 1.0;
        }
    }
    if (blockers <= 0.0)
    {
        return 1.0;
    }
    const float radius = clamp(orosmoPcssPenumbra(v, depth, blockerSum / blockers), minRadius, wMax);
    const int count = int(orosmoShadows.soft.x);
    float lit = 0.0;
    spoke = firstSpoke;
    const float inverseCount = 1.0 / float(count);
    for (int i = 0; i < count; ++i)
    {
        const vec2 o = spoke * (orosmoVogelRadius(i, inverseCount) * radius * texel);
        spoke = orosmoVogelTurn(spoke);
        lit += textureLod(orosmoShadowAtlas, vec3(clamp(uv + o, lo, hi), orosmoPcssRef(v, depth + dot(gradient, o))), 0.0);
    }
    return lit / float(count);
}

// Visibilité dans une tuile orthographique (cascade ou ombre dédiée) ; 1 hors de la tuile. `extend` : l'ombre se prolonge au-delà de
// la profondeur couverte (ombre dédiée, cadrée sur l'objet seul).
float orosmoOrthoTile(mat4 matrix, vec4 rect, vec4 params, vec3 position, vec3 n, float nDotL, float margin, bool extend)
{
    const vec3 p = position + n * (orosmoShadows.filtering.w * params.x);
    vec3 coord = (matrix * vec4(p, 1.0)).xyz;
    if (!orosmoInsideTile(coord.xy, rect, margin) || coord.z < 0.0 || (!extend && coord.z > 1.0))
    {
        return 1.0;
    }
    coord.z -= shadowSlopeBias(nDotL, orosmoShadows.filtering.y, orosmoShadows.filtering.z) * params.x * params.y;
    if (orosmoSoftShadows())
    {
        return orosmoPcss(orosmoOrthoPcssView(matrix, rect, params, extend), p, n, coord.z, orosmoShadows.filtering.x, orosmoShadows.soft.z);
    }
    if (extend)
    {
        coord.z = min(coord.z, 0.99999); // au-delà de la vue : derrière tout ce qu'elle contient, devant le fond effacé (1)
    }
    return shadowPcf(orosmoShadowAtlas, coord, vec2(orosmoShadows.atlas.x), int(orosmoShadows.filtering.x));
}

// Visibilité d'une ombre omnidirectionnelle (rang `p`) : la face qui contient le point (décalé le long de la normale), projetée
// comme la vue dessinée (orosmo::renderer::pointFaceNdc), profondeur recalculée depuis la distance le long de son axe comme un projecteur.
float orosmoPointShadow(int p, vec3 position, vec3 n, vec3 eye, float margin, int radius)
{
    const vec3 origin = orosmoShadows.pointPosition[p].xyz;
    const vec4 params = orosmoShadows.pointParams[p];
    const float fade = orosmoFade(length(origin - eye), orosmoShadows.pointPosition[p].w, params.w);
    const vec3 fromLight = position - origin;
    const float depth = dot(fromLight, kOrosmoCubeForward[orosmoCubeFace(fromLight)]);
    if (fade <= 0.0 || depth <= params.y || depth >= params.z) // hors de la portée des vues : avant tout biais
    {
        return 1.0;
    }
    const float texelWorld = orosmoShadows.pointFaceParams[p * 6 + orosmoCubeFace(fromLight)].y * depth;
    const float nDotL = saturate(dot(n, normalize(-fromLight)));
    const vec3 q = fromLight + n * (orosmoShadows.filtering.w * texelWorld);
    const int face = orosmoCubeFace(q);
    const vec4 faceParams = orosmoShadows.pointFaceParams[p * 6 + face];
    const float faceDepth = dot(q, kOrosmoCubeForward[face]);
    if (faceParams.z == 0.0 || faceDepth <= 0.0) // face pas encore dessinée (ou hors du cône d'un projecteur large)
    {
        return 1.0;
    }
    const vec2 ndc = vec2(dot(q, kOrosmoCubeRight[face]), dot(q, kOrosmoCubeUp[face])) / (faceDepth * faceParams.x);
    const vec4 rect = orosmoShadows.pointFaceRect[p * 6 + face];
    const vec2 uv = vec2(mix(rect.x, rect.z, 0.5 + 0.5 * ndc.x), mix(rect.y, rect.w, 0.5 - 0.5 * ndc.y)); // v = 0 en haut
    if (!orosmoInsideTile(uv, rect, margin))
    {
        return 1.0;
    }
    const float faceTexel = faceParams.y * faceDepth;
    const float d = max(faceDepth - shadowSlopeBias(nDotL, orosmoShadows.filtering.y, orosmoShadows.filtering.z) * faceTexel, params.y);
    if (orosmoSoftShadows())
    {
        // M10 L4 : le noyau reste dans la bande de garde de la face (pointShadowGuardOf, pointShadowKernelBound) : aucune lecture
        // dans la tuile voisine de l'atlas, aucune fuite aux arêtes du cube.
        const float guard = 0.5 * (rect.z - rect.x) * orosmoShadows.atlas.y * (1.0 - 1.0 / faceParams.x);
        const float bound = min(orosmoShadows.soft.z, max(guard - 1.5, 0.0));
        const OrosmoPcssView view = OrosmoPcssView(OROSMO_PCSS_FACE, mat4(1.0), origin, face, faceParams.x, rect, params.y, params.z,
                                                   faceParams.y, 1.0, faceParams.w, false);
        return mix(1.0, orosmoPcss(view, origin + q, n, d, min(orosmoShadows.filtering.x, bound), bound), fade);
    }
    const float ref = params.z * (d - params.y) / (d * (params.z - params.y));
    return mix(1.0, shadowPcf(orosmoShadowAtlas, vec3(uv, ref), vec2(orosmoShadows.atlas.x), radius), fade);
}

// M10 L8 (G620) : ombres dédiées de la lumière locale `lightIndex` (projecteur, ponctuelle), à la position `origin` : perspectives
// depuis la lumière cadrées sur un objet (params : texel à 1 m, proche, lointain, lumière). Au-delà de l'objet (vers le lointain),
// l'ombre se prolonge comme celle de la directionnelle ; `fade` : celui de la lumière.
float orosmoLocalDedicated(int lightIndex, vec3 position, vec3 n, vec3 origin, float margin, int radius, float fade)
{
    float visibility = 1.0;
    const int first = int(orosmoShadows.atlas.w);
    const int last = first + int(orosmoShadows.points.y);
    for (int d = first; d < last; ++d)
    {
        const OrosmoShadowTile t = orosmoShadows.dedicated[d];
        const float depth = int(t.params.w) == lightIndex ? (t.matrix * vec4(position, 1.0)).w : 0.0; // w : profondeur le long de l'axe
        if (depth <= t.params.y || depth >= t.params.z)
        {
            continue;
        }
        const float texelWorld = t.params.x * depth;
        const float nDotL = saturate(dot(n, normalize(origin - position)));
        const vec4 clip = t.matrix * vec4(position + n * (orosmoShadows.filtering.w * texelWorld), 1.0);
        if (clip.w <= 0.0 || !orosmoInsideTile(clip.xy / clip.w, t.rect, margin))
        {
            continue;
        }
        const float slope = shadowSlopeBias(nDotL, orosmoShadows.filtering.y, orosmoShadows.filtering.z);
        const float dm = max(clip.w - slope * texelWorld, t.params.y);
        const float ref = min(t.params.z * (dm - t.params.y) / (dm * (t.params.z - t.params.y)), 0.99999);
        visibility = min(visibility, shadowPcf(orosmoShadowAtlas, vec3(clip.xy / clip.w, ref), vec2(orosmoShadows.atlas.x), radius));
    }
    return mix(1.0, visibility, fade);
}

// ── M10 bis L11 (REN-08) : fondu entre cascades ───────────────────────────────────────────────────────────────────────
// Distance (uv) du point au bord de la tuile, marge du PCF retirée : 0 sur la limite où la cascade cesse d'être choisie.
float orosmoTileEdge(vec2 uv, vec4 rect, float margin)
{
    return min(min(uv.x - rect.x, rect.z - uv.x), min(uv.y - rect.y, rect.w - uv.y)) - margin;
}

// Visibilité de la cascade `c` (PCF ou PCSS) ; -1 si elle n'est pas dessinée ou ne contient pas le point. `edge` : orosmoTileEdge.
float orosmoCascade(int c, vec3 position, vec3 n, float nDotL, float margin, out float edge)
{
    edge = 0.0;
    const vec4 params = orosmoShadows.cascadeParams[c];
    if (params.z == 0.0)
    {
        return -1.0;
    }
    const vec3 p = position + n * (orosmoShadows.filtering.w * params.x);
    vec3 coord = (orosmoShadows.cascadeMatrix[c] * vec4(p, 1.0)).xyz;
    if (!orosmoInsideTile(coord.xy, orosmoShadows.cascadeRect[c], margin) || coord.z < 0.0 || coord.z > 1.0)
    {
        return -1.0;
    }
    edge = orosmoTileEdge(coord.xy, orosmoShadows.cascadeRect[c], margin);
    coord.z -= shadowSlopeBias(nDotL, orosmoShadows.filtering.y, orosmoShadows.filtering.z) * params.x * params.y;
    return orosmoSoftShadows() ? orosmoPcss(orosmoOrthoPcssView(orosmoShadows.cascadeMatrix[c], orosmoShadows.cascadeRect[c], params, false), p, n,
                                            coord.z, orosmoShadows.filtering.x, orosmoShadows.soft.z)
                               : shadowPcf(orosmoShadowAtlas, coord, vec2(orosmoShadows.atlas.x), int(orosmoShadows.filtering.x));
}

// Même chose pour l'image des casters mobiles de la cascade `c` (deux résolutions).
float orosmoMovingCascade(int c, vec3 position, vec3 n, float nDotL, float margin, out float edge)
{
    edge = 0.0;
    const OrosmoShadowTile moving = orosmoShadows.cascadeMoving[c];
    if (moving.params.z == 0.0)
    {
        return -1.0;
    }
    const vec3 coord = (moving.matrix * vec4(position + n * (orosmoShadows.filtering.w * moving.params.x), 1.0)).xyz;
    if (!orosmoInsideTile(coord.xy, moving.rect, margin) || coord.z < 0.0 || coord.z > 1.0)
    {
        return -1.0;
    }
    edge = orosmoTileEdge(coord.xy, moving.rect, margin);
    return orosmoOrthoTile(moving.matrix, moving.rect, moving.params, position, n, nDotL, margin, false);
}

// Poids de la cascade choisie dans la zone de fondu de largeur `zone` (1 : hors de la zone ; 0 : sur la limite).
float orosmoBlendWeight(float edge, float zone)
{
    return smoothstep(0.0, 1.0, edge / zone);
}

// ── M10 bis L11 (REN-08) : ombres de contact (screen-space contact shadows) ─────────────────────────────────────────────────
// Marche de `contact.y` pas sur `contact.x` m vers la lumière dans la profondeur de la scène de l'image précédente (reprojection
// exacte pour la caméra ; un objet mobile y est vu une image en retard, G1147) : un pas est caché si la scène y est devant lui de moins
// de `contact.z` m (au-delà : objet mince devant, la lumière passe derrière). Départ décalé par pixel (bruit lissé par le TAA).
#ifdef OROSMO_CONTACT_SHADOWS
float orosmoContactDistance(float depth)
{
    const vec4 d = orosmoShadows.contactDepth;
    return d.z > 0.0 ? (d.y - depth) / d.x : d.y / (depth + d.x);
}

float orosmoContactShadow(vec3 position, vec3 n, vec3 toLight)
{
    const vec4 c = orosmoShadows.contact;
    if (c.w == 0.0 || dot(n, toLight) <= 0.0)
    {
        return 1.0;
    }
    const int steps = int(c.y);
    const float stepLength = c.x / c.y;
    const float start = orosmoPcssNoise(OROSMO_SHADOW_PIXEL);
    // Taille d'un pixel à la distance du point (contactDepth.w : 2 / (P[1][1] × hauteur) ; × distance en perspective) : le rayon part
    // à deux pixels de la surface le long de la normale et ne compte un objet que s'il passe derrière de plus de deux pixels (pas
    // d'ombre de la surface sur elle-même, ni de marches sur une face rasante).
    const vec4 surface = orosmoShadows.contactMatrix * vec4(position, 1.0);
    const float perspective = orosmoShadows.contactDepth.z > 0.0 ? 0.0 : 1.0;
    const float pixel = orosmoShadows.contactDepth.w * mix(1.0, max(surface.w, 0.0), perspective);
    // Le clip est linéaire en la position : premier pas projeté une fois, puis un incrément par pas (pas de matrice dans la boucle).
    const vec4 first = orosmoShadows.contactMatrix * vec4(position + n * (2.0 * pixel) + toLight * (stepLength * start), 1.0);
    const vec4 increment = orosmoShadows.contactMatrix * vec4(toLight * stepLength, 0.0);
    const ivec2 size = textureSize(orosmoContactDepth, 0);
    // Quatre pas par tour : les quatre lectures partent ensemble (latence masquée), puis un seul test. Un pas hors de l'image, derrière
    // la caméra ou au-delà de `steps` compte pour « rien touché » (rayon et scène à 0).
    for (int i = 0; i < steps; i += 4)
    {
        vec4 ray = vec4(0.0);
        vec4 scene = vec4(0.0);
        for (int k = 0; k < 4; ++k)
        {
            const vec4 clip = first + increment * float(i + k);
            const vec3 ndc = clip.xyz / max(clip.w, 1e-6);
            const vec2 uv = vec2(0.5 + 0.5 * ndc.x, 0.5 - 0.5 * ndc.y); // y = +1 en haut de l'image (A26)
            const ivec2 texel = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
            const float stored = texelFetch(orosmoContactDepth, texel, 0).r;
            if (i + k < steps && clip.w > 0.0 && all(greaterThanEqual(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0))))
            {
                ray[k] = orosmoContactDistance(ndc.z);
                scene[k] = orosmoContactDistance(stored);
            }
        }
        const vec4 delta = ray - scene;
        const vec4 bias = 2.0 * orosmoShadows.contactDepth.w * mix(vec4(1.0), ray, perspective);
        if (dot(vec4(greaterThan(delta, bias)) * vec4(lessThan(delta, vec4(c.z))), vec4(1.0)) > 0.0)
        {
            return 0.0;
        }
    }
    return 1.0;
}
#endif

// ── REN-35 (M10 bis, G1043) : vue de debug « cascades » ────────────────────────────────────────────────────────────────
// Allumée par la macro OROSMO_CASCADE_DEBUG (SceneRenderer::shaderDefines, vue DebugView::kCascades). `orosmoDebugCascade` reçoit
// l'index (0 = la plus fine) de la première cascade qui contient le point à l'appel suivant de orosmoLightShadow pour la lumière
// directionnelle (l'image des casters mobiles sert de repli) ; -1 : aucune (hors des cascades, au-delà du fondu, autre lumière).
// mesh.frag teinte alors le pixel par-dessus l'image normale (mélange 50 %).
#ifdef OROSMO_CASCADE_DEBUG
int orosmoDebugCascade = -1;

// Couleur fixe de la cascade `c` (0 = la plus fine), comme le mode « Shadow Cascades » d'Unity : rouge, vert, bleu, jaune ;
// au-delà de quatre cascades (OROSMO_SHADOW_CASCADES : quatre au plus), cycle.
vec3 orosmoCascadeDebugColor(int c)
{
    const vec3 colors[4] = vec3[4](vec3(1.0, 0.1, 0.1), vec3(0.1, 1.0, 0.1), vec3(0.15, 0.3, 1.0), vec3(1.0, 1.0, 0.1));
    return colors[c & 3];
}
#endif

// Visibilité (1 = éclairé) de la lumière `lightIndex` (index dans le tampon des lumières) au point `position`, de normale `n`
// (normalisée) ; `toLight` : vers la lumière (directionnelle) ; `eye` : position de la caméra (repère des shaders).
float orosmoLightShadow(int lightIndex, vec3 position, vec3 n, vec3 toLight, vec3 eye)
{
    if ((shadowFlags & 1u) != 0u) // ne reçoit pas : aucune image d'ombre (cascades, deux résolutions, dédiées, projecteurs)
    {
        return 1.0;
    }
    const int radius = int(orosmoShadows.filtering.x);
    const float margin = (float(radius) + 1.0) * orosmoShadows.atlas.x;
    const vec2 texel = vec2(orosmoShadows.atlas.x);
    const float distanceToEye = length(position - eye);
    if (lightIndex == int(orosmoShadows.directional.x))
    {
#ifdef OROSMO_CASCADE_DEBUG
        orosmoDebugCascade = -1; // un nouvel appel : la cascade d'avant ne compte plus
#endif
        const float fade = orosmoFade(distanceToEye, orosmoShadows.directional.z, orosmoShadows.directional.w);
        if (fade <= 0.0)
        {
#ifdef OROSMO_CONTACT_SHADOWS
            return orosmoContactShadow(position, n, toLight); // M10 bis L11 : aussi au-delà de la portée des cascades
#else
            return 1.0;
#endif
        }
        const float nDotL = saturate(dot(n, toLight));
        const int count = int(orosmoShadows.directional.y);
        float visibility = 1.0;
        // Première cascade (la plus fine) qui contient le point, PCF compris ; une cascade pas encore dessinée est sautée. M10 bis L11 :
        // dans la zone de fondu au bord de sa tuile, mélange avec la cascade suivante qui contient le point (éclairé s'il n'y en a pas).
        for (int c = 0; c < count; ++c)
        {
            float edge;
            const float v = orosmoCascade(c, position, n, nDotL, margin, edge);
            if (v < 0.0)
            {
                continue;
            }
            visibility = v;
#ifdef OROSMO_CASCADE_DEBUG
            orosmoDebugCascade = c; // la première cascade qui contient le point (celle qui l'ombre)
#endif
            const float zone = orosmoShadows.cascadeParams[c].w;
            if (zone > 0.0 && edge < zone)
            {
                float next = 1.0;
                for (int d = c + 1; d < count; ++d)
                {
                    float unused;
                    const float w = orosmoCascade(d, position, n, nDotL, margin, unused);
                    if (w >= 0.0)
                    {
                        next = w;
                        break;
                    }
                }
                visibility = mix(next, v, orosmoBlendWeight(edge, zone));
            }
            break;
        }
        // Deux résolutions : à l'ombre si l'une des deux images le dit. L'image des casters mobiles a son propre cadrage : la
        // première cascade qui contient le point dans la sienne (même fondu).
        for (int c = 0; c < count; ++c)
        {
            float edge;
            float v = orosmoMovingCascade(c, position, n, nDotL, margin, edge);
            if (v < 0.0)
            {
                continue;
            }
            const float zone = orosmoShadows.cascadeMoving[c].params.w;
            if (zone > 0.0 && edge < zone)
            {
                float next = 1.0;
                for (int d = c + 1; d < count; ++d)
                {
                    float unused;
                    const float w = orosmoMovingCascade(d, position, n, nDotL, margin, unused);
                    if (w >= 0.0)
                    {
                        next = w;
                        break;
                    }
                }
                v = mix(next, v, orosmoBlendWeight(edge, zone));
            }
#ifdef OROSMO_CASCADE_DEBUG
            if (orosmoDebugCascade < 0)
            {
                orosmoDebugCascade = c; // hors des cascades dessinées, mais dans celle des casters mobiles
            }
#endif
            visibility = min(visibility, v);
            break;
        }
        const int dedicated = int(orosmoShadows.atlas.w);
        for (int d = 0; d < dedicated; ++d)
        {
            visibility = min(visibility, orosmoOrthoTile(orosmoShadows.dedicated[d].matrix, orosmoShadows.dedicated[d].rect,
                                                         orosmoShadows.dedicated[d].params, position, n, nDotL, margin, true));
        }
        const float shadowed = mix(1.0, visibility, fade);
#ifdef OROSMO_CONTACT_SHADOWS
        // Marche seulement là où un peu de lumière passe encore (à l'ombre complète, elle ne changerait rien).
        return shadowed > 0.0 ? min(shadowed, orosmoContactShadow(position, n, toLight)) : 0.0;
#else
        return shadowed;
#endif
    }
    const int spots = int(orosmoShadows.atlas.z);
    for (int s = 0; s < spots; ++s)
    {
        if (int(orosmoShadows.spotParams[s].x) != lightIndex)
        {
            continue;
        }
        const vec4 params = orosmoShadows.spotParams[s];
        const vec3 origin = orosmoShadows.spotPosition[s].xyz;
        const vec3 axis = orosmoShadows.spotDirection[s].xyz;
        const float fade = orosmoFade(length(origin - eye), orosmoShadows.spotPosition[s].w, orosmoShadows.spotDirection[s].w);
        const float depth = dot(position - origin, axis);
        if (fade <= 0.0 || depth <= params.y || depth >= params.z) // hors de la portée de la vue : avant tout biais
        {
            return 1.0;
        }
        // M10 L8 (G620) : l'ombre dédiée a sa propre marge ; un point hors de la tuile ordinaire (ou de sa marge) n'a pas d'ombre
        // ordinaire (1) mais garde l'ombre dédiée. La portée (`params.y` / `params.z`, plus haut) vaut pour les deux.
        const float dedicated = orosmoLocalDedicated(lightIndex, position, n, origin, margin, radius, fade);
        const float texelWorld = params.w * depth;
        const float nDotL = saturate(dot(n, normalize(origin - position)));
        const vec3 p = position + n * (orosmoShadows.filtering.w * texelWorld);
        const vec4 clip = orosmoShadows.spotMatrix[s] * vec4(p, 1.0);
        if (clip.w <= 0.0)
        {
            return dedicated;
        }
        const vec2 uv = clip.xy / clip.w;
        if (!orosmoInsideTile(uv, orosmoShadows.spotRect[s], margin))
        {
            return dedicated;
        }
        // Profondeur du récepteur recalculée depuis la distance (linéaire), biais en mètres, puis remise en profondeur [0, 1].
        const float d = max(dot(p - origin, axis) - shadowSlopeBias(nDotL, orosmoShadows.filtering.y, orosmoShadows.filtering.z) * texelWorld,
                            params.y);
        const float ref = params.z * (d - params.y) / (d * (params.z - params.y));
        const float source = orosmoShadows.spotSource[s / 4][s % 4];
        float visibility = orosmoSoftShadows() ? orosmoPcss(OrosmoPcssView(OROSMO_PCSS_SPOT, orosmoShadows.spotMatrix[s], origin, 0, 1.0,
                                                                           orosmoShadows.spotRect[s], params.y, params.z, params.w, 1.0,
                                                                           source, false),
                                                            p, n, d, orosmoShadows.filtering.x, orosmoShadows.soft.z)
                                               : shadowPcf(orosmoShadowAtlas, vec3(uv, ref), texel, radius);
        const OrosmoShadowTile moving = orosmoShadows.spotMoving[s];
        // Deux résolutions : image des casters mobiles, comparée dans SA pose (sous budget, les deux images peuvent dater
        // d'instants différents) : le w de son clip est la profondeur le long de son axe.
        const float movingDepth = moving.params.w != 0.0 ? (moving.matrix * vec4(position, 1.0)).w : 0.0;
        if (movingDepth > moving.params.y && movingDepth < moving.params.z)
        {
            const float movingTexel = moving.params.x * movingDepth;
            const vec3 q = position + n * (orosmoShadows.filtering.w * movingTexel);
            const vec4 movingClip = moving.matrix * vec4(q, 1.0);
            if (movingClip.w > 0.0 && orosmoInsideTile(movingClip.xy / movingClip.w, moving.rect, margin))
            {
                const float dm = max(movingClip.w - shadowSlopeBias(nDotL, orosmoShadows.filtering.y, orosmoShadows.filtering.z) * movingTexel,
                                     moving.params.y);
                const float movingRef = moving.params.z * (dm - moving.params.y) / (dm * (moving.params.z - moving.params.y));
                visibility = min(visibility, orosmoSoftShadows()
                                                 ? orosmoPcss(OrosmoPcssView(OROSMO_PCSS_SPOT, moving.matrix, origin, 0, 1.0, moving.rect,
                                                                             moving.params.y, moving.params.z, moving.params.x, 1.0, source, false),
                                                              q, n, dm, orosmoShadows.filtering.x, orosmoShadows.soft.z)
                                                 : shadowPcf(orosmoShadowAtlas, vec3(movingClip.xy / movingClip.w, movingRef), texel, radius));
            }
        }
        return min(mix(1.0, visibility, fade), dedicated);
    }
    const int points = int(orosmoShadows.points.x);
    for (int p = 0; p < points; ++p)
    {
        if (int(orosmoShadows.pointParams[p].x) == lightIndex)
        {
            const vec3 origin = orosmoShadows.pointPosition[p].xyz;
            const vec4 params = orosmoShadows.pointParams[p];
            const float fade = orosmoFade(length(origin - eye), orosmoShadows.pointPosition[p].w, params.w);
            // Portée de l'ombre (`spotNear` / `spotRange`, profondeur le long de l'axe de la face, comme orosmoPointShadow) : pour
            // les deux contributions (l'image dédiée peut aller au-delà pour contenir toute la sphère de l'objet).
            const vec3 fromLight = position - origin;
            const float depth = dot(fromLight, kOrosmoCubeForward[orosmoCubeFace(fromLight)]);
            if (fade <= 0.0 || depth <= params.y || depth >= params.z)
            {
                return 1.0;
            }
            return min(orosmoPointShadow(p, position, n, eye, margin, radius),
                       orosmoLocalDedicated(lightIndex, position, n, origin, margin, radius, fade));
        }
    }
    return 1.0;
}

#endif
