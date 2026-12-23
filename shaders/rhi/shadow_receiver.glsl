// REN-06 à REN-08 : lecture des ombres par un matériau (récepteur). À inclure par un fragment shader qui définit
// OROSMO_SHADOWS (mesh.frag le fait). Le groupe 1 du matériau porte l'atlas (binding 6, échantillonneur de comparaison), le bloc
// des ombres (binding 7) et le même atlas lu sans comparaison (binding 8, M10 L4b : profondeur des bloqueurs du PCSS) :
// ShadowFeature::receiverGroup(), ou ShadowFeature::appendReceiverBindings dans le groupe du matériau.
// Disposition std140 identique à orosmo::renderer::ShadowReceiverData (shadow_feature.hpp, vérifiée par static_assert).
// Positions dans le repère des shaders (monde, ou relatif à la caméra en rendu relatif : les matrices en tiennent compte).
#ifndef OROSMO_SHADOW_RECEIVER_GLSL
#define OROSMO_SHADOW_RECEIVER_GLSL

#include "../include/orosmo/shadow.glsl"

#define OROSMO_SHADOW_LIGHTS 13 // la directionnelle, 8 projecteurs, 4 omnidirectionnelles
#define OROSMO_SHADOW_FACES 24   // six par omnidirectionnelle
#define OROSMO_SHADOW_VIEWS 152
#define OROSMO_SHADOW_DISK_SEARCH 16
#define OROSMO_SHADOW_DISK 48

// G1316 : toutes les vues d'ombre (cascade, casters mobiles, projecteur, ombre dédiée) ont la même forme, écrite par packShadowReceiver ;
// une face de cube n'a que sa tuile (`faces`). Le récepteur les parcourt dans UNE boucle et n'a qu'UN filtre : le compilateur recopie une
// fonction à chaque appel. La boucle avance du même pas pour tous les pixels : une vue est lue une fois par groupe de pixels ; seule la
// face d'un cube dépend du pixel.
struct OrosmoShadowView
{
    vec4 u;      // produit avec (position, 1) : u × w dans l'atlas ; w vaut 1 en orthographique, la distance le long de l'axe en perspective
    vec4 v;      // v × w
    vec4 depth;  // orthographique : profondeur de l'atlas ; perspective : distance le long de l'axe (m)
    vec4 tile;   // xy : centre (uv), z : demi-côté (uv), w : pénombre (texels par unité de profondeur de l'atlas ; 0 : PCF)
    vec4 params; // x : texel (m ; à 1 m en perspective ; 0 : vue pas dessinée), y : largeur du fondu (uv, cascades), z, w : profondeur de
                 // l'atlas = z - w / distance (perspective) ; w : 1 / profondeur couverte (orthographique)
};
struct OrosmoShadowLight
{
    vec4 position; // repère des shaders ; w : première vue (omnidirectionnelle : première des six `faces`)
    vec4 axis;     // xyz : directionnelle : axe des ombres dédiées ; projecteur : direction ; omnidirectionnelle : rayon de la source (m), texel
                   // des faces à 1 m, 0 ; w : vues ordinaires (cascades puis casters mobiles ; projecteur puis mobiles ; une face)
    vec4 range;    // x, y : fondu selon la distance à la caméra (m), z, w : plans proche et lointain (m)
    vec4 dedicated; // x : première ombre dédiée, y : leur nombre, z : vues du premier groupe (cascades), w : 1 si omnidirectionnelle (six faces)
    vec4 bound;     // volume qui contient toutes ses ombres dédiées ; directionnelle : centre, rayon² autour de l'axe `axis` ; sinon, depuis
                    // la lumière : axe d'un cône, cos² du demi-angle (négatif : pas de borne)
};

layout(set = 1, binding = 6) uniform sampler2DShadow orosmoShadowAtlas;
// M10 L4b : le même atlas, échantillonneur au plus proche sans comparaison (liaison haute, rhi::flatBinding) : profondeur lue.
layout(set = 1, binding = 8) uniform sampler2D orosmoShadowDepth;

layout(set = 1, binding = 7, std140) uniform OrosmoShadowBlock
{
    vec4 filtering;  // x : rayon PCF, y : biais constant, z : biais de pente, w : décalage normal (texels)
    vec4 atlas;      // x : 1 / taille, y : taille, z : lumières ombrées (rangs de `lights`, directionnelle comprise)
    vec4 soft;       // M10 L4 (PCSS) : x : échantillons du filtre (0 : éteinte), y : de la recherche, z : rayon maximal (texels), w : 1 si tourné
    vec4 owners[4];  // index de la lumière de chaque rang (-1 : aucune), la directionnelle au rang 0
    mat4 contactMatrix; // M10 bis L11 : repère des shaders -> clip de l'image précédente (profondeur relue des ombres de contact)
    vec4 contact;       // x : longueur (m), y : pas, z : épaisseur (m), w : 1 : profondeur relue valide, 2 : masque de cette image, 0 : aucune
    vec4 contactDepth;  // x : A = P[2][2], y : B = P[3][2] de l'image précédente, z : 1 si orthographique
    vec4 faces[OROSMO_SHADOW_FACES]; // centre (uv), demi-côté (uv ; 0 : pas dessinée), texel à 1 m (m)
    vec4 disk[OROSMO_SHADOW_DISK]; // disque de Vogel de rayon 1, deux échantillons par vec4 : 32 de la recherche, puis 64 du filtre
    OrosmoShadowLight lights[OROSMO_SHADOW_LIGHTS];
    OrosmoShadowView views[OROSMO_SHADOW_VIEWS];
} orosmoShadows;

// API-24 : réglages d'ombre de l'objet (shadow_flags.glsl) ; bit 0 : l'objet ne reçoit pas d'ombre. Un bit par dessin, pas de
// variante de pipeline.
#include "shadow_flags.glsl"
// Pixel qui choisit la rotation du disque de la pénombre : celui du fragment, ou celui que donne un shader de calcul (shadow_half.comp).
#ifndef OROSMO_SHADOW_PIXEL
#define OROSMO_SHADOW_PIXEL gl_FragCoord.xy
#endif

// Ombres de contact (OROSMO_CONTACT_SHADOWS, que ShadowFeature::shaderDefines donne quand elles sont allumées), trois lectures :
// - G1450, OROSMO_CONTACT_MASK et éclairage à demi-résolution (OROSMO_HALF_BOUND : sa texture est liée) : déjà calculées avant la scène
//   (shadow_contact.comp), un bit par pixel de la pré-passe (kContactMaskBinding du groupe 0) ;
// - même image, dessin mélangé ou transmissif (absent de la pré-passe) : marche dans la profondeur linéaire du repère (half_lighting.glsl) ;
// - sinon (M10 bis L11) : marche dans la profondeur (reverse-Z) de la scène de l'image précédente, recopiée par ShadowFeature
//   (kContactDepthBinding du groupe 0).
#ifdef OROSMO_CONTACT_SHADOWS
#if defined(OROSMO_CONTACT_MASK) && defined(OROSMO_HALF_BOUND)
#if defined(OROSMO_TRANSPARENT) || defined(OROSMO_PBR_ALPHA_BLEND) || defined(OROSMO_PBR_TRANSMISSION)
#define OROSMO_CONTACT_GUIDE 1
#ifndef OROSMO_HALF_LIGHTING_GLSL // le verre n'inclut pas half_lighting.glsl (G1413)
layout(set = 0, binding = 13) uniform sampler2D orosmoHalfLighting;
#endif
#include "frame_data.glsl"
#else
#define OROSMO_CONTACT_BITS 1
layout(set = 0, binding = 14) uniform usampler2D orosmoContactMask;
#endif
#else
layout(set = 0, binding = 15) uniform sampler2D orosmoContactDepth;
#endif
#endif

float orosmoFade(float distanceToEye, float fadeStart, float fadeEnd)
{
    return saturate((fadeEnd - distanceToEye) / max(fadeEnd - fadeStart, 1e-4));
}

// REN-09 : faces d'un cube (+X, -X, +Y, -Y, +Z, -Z), même table que orosmo::renderer::pointFaceBasis ; face d'une direction :
// axe dominant, à égalité x puis y puis z (pointShadowFace).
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

// Bruit par pixel (« interleaved gradient noise ») : angle du disque d'échantillons.
float orosmoPcssNoise(vec2 pixel)
{
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

// ── M10 bis L11 (REN-08) : ombres de contact (screen-space contact shadows) ─────────────────────────────────────────────────
// Marche de `contact.y` pas sur `contact.x` m vers la lumière dans la profondeur de la scène de l'image précédente (reprojection
// exacte pour la caméra ; un objet mobile y est vu une image en retard, G1147) : un pas est caché si la scène y est devant lui de moins
// de `contact.z` m (au-delà : objet mince devant, la lumière passe derrière). Départ décalé par pixel (bruit lissé par le TAA).
#ifdef OROSMO_CONTACT_BITS
float orosmoContactShadow(vec3 position, vec3 n, vec3 toLight)
{
    if (orosmoShadows.contact.w < 2.0)
    {
        return 1.0; // programme d'avant : cette image n'a pas de masque
    }
    const uvec2 pixel = uvec2(gl_FragCoord.xy);
    const uint bits = texelFetch(orosmoContactMask, ivec2(pixel >> 1u), 0).r;
    return ((bits >> ((pixel.x & 1u) + 2u * (pixel.y & 1u))) & 1u) != 0u ? 0.0 : 1.0;
}
#elif defined(OROSMO_CONTACT_SHADOWS)
float orosmoContactDistance(float depth)
{
    const vec4 d = orosmoShadows.contactDepth;
    return d.z > 0.0 ? (d.y - depth) / d.x : d.y / (depth + d.x);
}

float orosmoContactShadow(vec3 position, vec3 n, vec3 toLight)
{
    const vec4 c = orosmoShadows.contact;
#ifdef OROSMO_CONTACT_GUIDE
    const float wanted = 2.0;
#else
    const float wanted = 1.0;
#endif
    if (c.w != wanted || dot(n, toLight) <= 0.0)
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
#ifdef OROSMO_CONTACT_GUIDE
    const ivec2 size = ivec2(frame.viewport.xy + 1.0) / 2; // la tuile du repère est la première (halfTileSize)
#else
    const ivec2 size = textureSize(orosmoContactDepth, 0);
#endif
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
#ifdef OROSMO_CONTACT_GUIDE
            const float linear = texelFetch(orosmoHalfLighting, texel, 0).z; // 0 : rien
            const float stored = linear > 0.0 ? linear : 1.0e30;
#else
            const float stored = orosmoContactDistance(texelFetch(orosmoContactDepth, texel, 0).r);
#endif
            if (i + k < steps && clip.w > 0.0 && all(greaterThanEqual(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0))))
            {
                ray[k] = orosmoContactDistance(ndc.z);
                scene[k] = stored;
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
// au-delà de quatre cascades (kMaxShadowCascades), cycle.
vec3 orosmoCascadeDebugColor(int c)
{
    const vec3 colors[4] = vec3[4](vec3(1.0, 0.1, 0.1), vec3(0.1, 1.0, 0.1), vec3(0.15, 0.3, 1.0), vec3(1.0, 1.0, 0.1));
    return colors[c & 3];
}
#endif

// Coordonnées (droite, haut, avant) de `v` dans la face `face` (pointFaceBasis).
vec3 orosmoFaceSpace(int face, vec3 v)
{
    const float side = (face & 1) == 0 ? 1.0 : -1.0;
    const vec3 w = face < 2 ? v.zyx : face < 4 ? v.xzy : vec3(-v.x, v.yz);
    return vec3(side * w.x, w.y, side * w.z);
}

// Comparaison bilinéaire en `at`, borné à la tuile (`bounds` : xy, zw) : 1 si éclairé.
float orosmoShadowTap(vec2 at, vec4 bounds, float ref)
{
    return textureLod(orosmoShadowAtlas, vec3(clamp(at, bounds.xy, bounds.zw), ref), 0.0);
}

// Visibilité (1 = éclairé) de la lumière de rang `slot` du bloc.
float orosmoSlotShadow(int slot, vec3 position, vec3 n, vec3 toLight, vec3 eye)
{
    const OrosmoShadowLight light = orosmoShadows.lights[slot];
    const bool sun = slot == 0;
    const vec3 fromLight = position - light.position.xyz;
    const float fade = orosmoFade(length(sun ? position - eye : light.position.xyz - eye), light.range.x, light.range.y);
    const int ordinary = int(light.axis.w);
    const bool cube = light.dedicated.w != 0.0;
    float visibility = 1.0;
    bool reach = fade > 0.0;
    bool inBound;             // le point peut être dans une ombre dédiée de cette lumière
    float axisDistance = 0.0; // lumière locale : profondeur du point le long de l'axe de la vue
    if (sun)
    {
        const vec3 d = position - light.bound.xyz;
        const float along = dot(d, light.axis.xyz);
        inBound = dot(d, d) - along * along <= light.bound.w;
    }
    else
    {
        // Portée des vues (profondeur le long de l'axe), pour toutes les contributions, avant tout biais.
        const vec3 a = abs(fromLight);
        axisDistance = cube ? max(a.x, max(a.y, a.z)) : dot(fromLight, light.axis.xyz);
        reach = reach && axisDistance > light.range.z && axisDistance < light.range.w;
        const float along = dot(fromLight, light.bound.xyz);
        inBound = light.bound.w < 0.0 || (along > 0.0 && along * along >= light.bound.w * dot(fromLight, fromLight));
    }
    if (reach)
    {
        const float texel = orosmoShadows.atlas.x;
        const float radius = orosmoShadows.filtering.x;
        const float slope = shadowSlopeBias(saturate(dot(n, sun ? toLight : normalize(-fromLight))), orosmoShadows.filtering.y, orosmoShadows.filtering.z);
        const float angle = orosmoShadows.soft.w > 0.0 ? 6.28318531 * orosmoPcssNoise(OROSMO_SHADOW_PIXEL) : 0.0;
        const vec2 spin = vec2(cos(angle), sin(angle));
        const int cascades = int(light.dedicated.z);
        const int steps = ordinary + (inBound ? int(light.dedicated.y) : 0);
        float group = 1.0;     // groupe en cours : une cascade et la suivante (fondu), les casters mobiles, une ombre dédiée
        float remaining = 1.0; // part du groupe encore à lire
        for (int step = 0; step < steps; ++step)
        {
            const bool blended = step < ordinary;
            if (step == cascades || !blended)
            {
                visibility = min(visibility, group);
                group = 1.0;
                remaining = 1.0;
                if (visibility <= 0.0)
                {
                    break;
                }
            }
            if (remaining <= 0.0)
            {
                continue;
            }
            // Projection du point (décalé le long de la normale) : écart au centre de la tuile (uv), profondeur de l'atlas (biais compris ou
            // non), normale dans le repère de la vue (`lean` : le long de u et v, `facing` : de l'axe).
            vec4 tile;
            vec4 params;
            vec2 away;
            vec2 lean;
            float facing;
            float axial;      // profondeur de l'atlas (soleil) ou distance le long de l'axe (m)
            float worldTexel; // côté d'un texel au point (m)
            float inverseW = 1.0;
            if (cube && blended)
            {
                const vec3 q = fromLight + n * (orosmoShadows.filtering.w * light.axis.y * axisDistance);
                const int face = orosmoCubeFace(q);
                const vec4 stored = orosmoShadows.faces[int(light.position.w) + face];
                const vec3 at = orosmoFaceSpace(face, q);
                const vec3 turned = orosmoFaceSpace(face, n);
                const float a = light.range.w / (light.range.w - light.range.z);
                params = vec4(stored.w, 0.0, a, light.range.z * a);
                tile = vec4(stored.xyz, light.axis.x / (stored.w * params.w));
                axial = at.z;
                worldTexel = stored.w * at.z;
                inverseW = 1.0 / at.z;
                away = vec2(at.x, -at.y) * (inverseW * texel / stored.w);
                lean = vec2(turned.x, -turned.y);
                facing = turned.z;
            }
            else
            {
                const OrosmoShadowView view = orosmoShadows.views[step + int(blended ? light.position.w : light.dedicated.x - light.axis.w)];
                tile = view.tile;
                params = view.params;
                worldTexel = params.x;
                if (!sun)
                {
                    worldTexel *= dot(view.depth.xyz, position) + view.depth.w;
                }
                const vec3 p = position + n * (orosmoShadows.filtering.w * worldTexel);
                away = vec2(dot(view.u.xyz, p) + view.u.w, dot(view.v.xyz, p) + view.v.w);
                axial = dot(view.depth.xyz, p) + view.depth.w;
                lean = vec2(dot(n, view.u.xyz), dot(n, view.v.xyz)) * (params.x * orosmoShadows.atlas.y);
                facing = dot(n, view.depth.xyz);
                if (!sun)
                {
                    inverseW = 1.0 / axial;
                    lean -= tile.xy * (facing * params.x * orosmoShadows.atlas.y);
                }
                away = away * inverseW - tile.xy;
            }
            const float bias = slope * worldTexel; // m
            const float ref = sun ? axial : params.z - params.w * inverseW;
            const float biased = sun ? axial - bias * params.w : max(params.z - params.w / (axial - bias), 0.0);
            // Distance (uv) au bord de la tuile, marge du PCF retirée : négative dehors (et pour une vue pas dessinée, toute à zéro).
            const float edge = tile.z - (radius + 1.0) * texel - max(abs(away.x), abs(away.y));
            if (!(edge >= 0.0) || !(ref >= 0.0) || (ref > 1.0 && !(sun && !blended)) || axial < 0.0)
            {
                continue;
            }
            const float cap = blended ? 2.0 : 0.99999; // une ombre dédiée se prolonge au-delà de ce que sa vue contient
            const vec4 bounds = vec4(tile.xy - tile.z + 0.5 * texel, tile.xy + tile.z - 0.5 * texel);
            const vec2 uv = tile.xy + away;
            float maxRadius = orosmoShadows.soft.z;
            if (cube)
            {
                // Bande de garde de la face (pointShadowGuardOf, pointShadowKernelBound) : jamais dans la tuile voisine.
                maxRadius = min(maxRadius, max(tile.z * orosmoShadows.atlas.y - 1.0 / params.x - 1.5, 0.0));
            }
            const float minRadius = min(radius, maxRadius);
            const float widest = min(maxRadius, tile.w * biased); // pénombre d'un bloqueur au début de la vue
            float lit = 1.0;
            if (widest > minRadius)
            {
                // Plan du récepteur : variation de la profondeur de l'atlas par unité d'uv (exacte : la profondeur de l'atlas est affine
                // en uv sur un plan). Chaque échantillon est comparé au plan sous lui, pente bornée à 10.
                const float metersPerUv = params.x * orosmoShadows.atlas.y;
                float gain = params.w * inverseW;
                const float steepest = 10.0 * params.x * gain * orosmoShadows.atlas.y;
                if (sun)
                {
                    gain *= gain;
                }
                else
                {
                    facing += dot(away, lean) * metersPerUv;
                }
                lean *= metersPerUv * gain;
                const vec2 gradient = lean * ((facing > 0.0 ? -1.0 : 1.0) / max(max(abs(facing), length(lean) / steepest), 1e-20));

                // Bloqueurs (M10 L4b) : le point lui-même, puis un disque de rayon `widest`.
                float stored = textureLod(orosmoShadowDepth, uv, 0.0).r;
                const bool under = stored < min(biased, cap);
                float blockerSum = under ? stored : 0.0;
                float blockers = under ? 1.0 : 0.0;
                vec4 turn = vec4(spin.x, -spin.y, spin.y, spin.x) * (widest * texel);
                const int searches = int(orosmoShadows.soft.y) / 2;
                for (int i = 0; i < searches; ++i)
                {
                    const vec4 d = orosmoShadows.disk[i];
                    const vec4 o = d.xxzz * turn.xzxz + d.yyww * turn.ywyw;
                    const vec4 at = clamp(uv.xyxy + o, bounds.xyxy, bounds.zwzw);
                    const vec2 found = vec2(textureLod(orosmoShadowDepth, at.xy, 0.0).r, textureLod(orosmoShadowDepth, at.zw, 0.0).r);
                    const vec2 plane = min(biased + vec2(dot(gradient, o.xy), dot(gradient, o.zw)), cap);
                    const vec2 hit = vec2(lessThan(found, plane));
                    blockerSum += dot(found, hit);
                    blockers += hit.x + hit.y;
                }
                if (blockers > 0.0)
                {
                    turn *= clamp(tile.w * (biased - blockerSum / blockers), minRadius, widest) / widest;
                    lit = 0.0;
                    const int filters = int(orosmoShadows.soft.x) / 2;
                    for (int i = 0; i < filters; ++i)
                    {
                        const vec4 d = orosmoShadows.disk[OROSMO_SHADOW_DISK_SEARCH + i];
                        const vec4 o = d.xxzz * turn.xzxz + d.yyww * turn.ywyw;
                        const vec2 plane = min(biased + vec2(dot(gradient, o.xy), dot(gradient, o.zw)), cap);
                        lit += orosmoShadowTap(uv + o.xy, bounds, plane.x) + orosmoShadowTap(uv + o.zw, bounds, plane.y);
                    }
                    lit /= orosmoShadows.soft.x;
                }
            }
            else
            {
                // PCF (2r + 1)² : mêmes poids que la grille d'échantillons bilinéaires espacés d'un texel, en (r + 1)² lectures : le long
                // d'un axe, 1 - f, 1, ..., 1, f sur 2r + 2 texels, pris deux par deux par le filtre du matériel.
                const vec2 at = uv * orosmoShadows.atlas.y - 0.5;
                const vec2 f = fract(at);
                const vec2 base = floor(at) + 0.5 - radius;
                lit = 0.0;
                for (float y = 0.0; y <= radius; y += 1.0)
                {
                    for (float x = 0.0; x <= radius; x += 1.0)
                    {
                        // Couple de texels k : poids 2, moins f pour le premier texel de l'axe, moins 1 - f pour le dernier.
                        const vec2 k = vec2(x, y);
                        const vec2 high = vec2(equal(k, vec2(radius))) * (1.0 - f);
                        const vec2 weight = 2.0 - vec2(equal(k, vec2(0.0))) * f - high;
                        const vec2 place = base + 2.0 * k + (1.0 - high) / weight;
                        lit += weight.x * weight.y * textureLod(orosmoShadowAtlas, vec3(place * texel, min(biased, cap)), 0.0);
                    }
                }
                lit /= (2.0 * radius + 1.0) * (2.0 * radius + 1.0);
            }
#ifdef OROSMO_CASCADE_DEBUG
            if (sun && blended && orosmoDebugCascade < 0)
            {
                orosmoDebugCascade = step < cascades ? step : step - cascades;
            }
#endif
            const float zone = params.y;
            const float weight = remaining < 1.0 ? remaining : zone > 0.0 ? smoothstep(0.0, 1.0, edge / zone) : 1.0;
            group += weight * (lit - 1.0);
            remaining -= weight;
        }
        visibility = mix(1.0, min(visibility, group), fade);
    }
#ifdef OROSMO_CONTACT_SHADOWS
    // Marche seulement là où un peu de lumière passe encore (à l'ombre complète, elle ne changerait rien) ; aussi au-delà de la portée
    // des cascades.
    if (sun)
    {
        return visibility > 0.0 ? min(visibility, orosmoContactShadow(position, n, toLight)) : 0.0;
    }
#endif
    return visibility;
}

// Rang dans le bloc de la lumière `lightIndex` ; -1 : sans ombre.
int orosmoShadowSlot(int lightIndex)
{
    for (int k = 0; k < 4; ++k)
    {
        const bvec4 same = equal(orosmoShadows.owners[k], vec4(float(lightIndex)));
        if (any(same))
        {
            return 4 * k + (same.x ? 0 : same.y ? 1 : same.z ? 2 : 3);
        }
    }
    return -1;
}

// Visibilité (1 = éclairé) de la lumière `lightIndex` (index dans le tampon des lumières) au point `position`, de normale `n`
// (normalisée) ; `toLight` : vers la lumière (directionnelle) ; `eye` : position de la caméra (repère des shaders).
float orosmoLightShadow(int lightIndex, vec3 position, vec3 n, vec3 toLight, vec3 eye)
{
#ifdef OROSMO_CASCADE_DEBUG
    if (lightIndex == int(orosmoShadows.owners[0].x))
    {
        orosmoDebugCascade = -1; // un nouvel appel : la cascade d'avant ne compte plus
    }
#endif
    if ((shadowFlags & 1u) != 0u) // ne reçoit pas : aucune image d'ombre (cascades, deux résolutions, dédiées, projecteurs)
    {
        return 1.0;
    }
    const int slot = orosmoShadowSlot(lightIndex);
    return slot >= 0 ? orosmoSlotShadow(slot, position, n, toLight, eye) : 1.0;
}

#endif
