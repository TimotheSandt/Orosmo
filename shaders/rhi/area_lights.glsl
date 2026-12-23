// REN-42 (M10 L2) : lumières de surface rectangle (type 5) et disque (type 6) par Linearly Transformed Cosines (Heitz et al. 2016), et
// pavé (type 7, G1361 : les six rectangles d'un objet lumineux). De près, les arêtes du polygone (areaLightNear) ; de loin, un développement
// au second ordre (areaLightFar, G1363).
// Références CPU : include/orosmo/renderer/area_light.hpp (mêmes formules, même ordre des sommets, même table), comparées au GPU par
// tests/renderer/area_light_tests.cpp. À inclure après math.glsl, lights.glsl et light_block.glsl (table `lights.ltcTable`).
//
// Unités : une surface blanche mate reçoit intensité × facteur de forme (diffus) ; spéculaire GGX = intégrale LTC × (F0 (norme -
// fresnel) + fresnel) × intensité. La fenêtre de portée part de la sphère englobante (distance au centre - demi-diagonale).
#ifndef OROSMO_AREA_LIGHTS_GLSL
#define OROSMO_AREA_LIGHTS_GLSL

#define OROSMO_AREA_LIGHT_MAX_VERTICES 16 // kAreaLightMaxVertices = kDiskLightSides
const float kDiskPolygonScale = 1.0130015; // rayon circonscrit du polygone de même aire que le disque

// Lumières de surface dans leur propre boucle (OROSMO_AREA_LIGHTS_APART), avant l'éclairage global et les ombres : leur calcul ne partage
// alors pas les registres avec eux, et le pilote ne range plus rien en mémoire (G1311, G1364). Celles qui ont une ombre (G1400 ; aucune : définition OROSMO_AREA_LIGHTS_UNSHADOWED, ShadowFeature, ou programme sans ombres) :
// - ombres de toutes les lumières déjà calculées par orosmoHalfShadowPrepare (OROSMO_SHADOW_HALF_ALL) : même boucle, juste après elle
//   (OROSMO_AREA_SHADOWS_READY) ;
// - sinon : dans la boucle commune (OROSMO_AREA_LIGHTS_COMMON), où il n'y a qu'une copie de orosmoLightShadow (G1155).
// Aucune lumière de surface dans la scène (OROSMO_NO_AREA_LIGHTS, SceneRenderer::keepAreaLights, G1420) : ni l'une ni l'autre.
#if defined(OROSMO_NO_AREA_LIGHTS)
#elif !defined(OROSMO_CASCADE_DEBUG)
#define OROSMO_AREA_LIGHTS_APART 1
#if defined(OROSMO_SHADOWS) && !defined(OROSMO_AREA_LIGHTS_UNSHADOWED)
#if defined(OROSMO_SHADOW_HALF_ALL) && defined(OROSMO_HALF_LIGHTING)
#define OROSMO_AREA_SHADOWS_READY 1
#else
#define OROSMO_AREA_LIGHTS_COMMON 1
#endif
#endif
#else
#define OROSMO_AREA_LIGHTS_COMMON 1
#endif

// Bornes des deux boucles : la commune va de `lights.first` à OROSMO_LIGHTS_END exclu, la boucle à part de là à la fin de la chaîne.
// En forward+ (G1423), la liste du cluster est rangée comme la chaîne : la boucle commune s'arrête à la première entrée qui a un bit de
// OROSMO_CLUSTER_APART, la boucle à part part de la fin et s'arrête à la première qui n'en a pas.
#if defined(OROSMO_NO_AREA_LIGHTS)
#define OROSMO_LIGHTS_END lights.firstArea
#define OROSMO_CLUSTER_APART kClusterAreaBit
#elif !defined(OROSMO_AREA_LIGHTS_APART)
#define OROSMO_LIGHTS_END lights.size
#define OROSMO_CLUSTER_APART 0u
#elif defined(OROSMO_AREA_LIGHTS_COMMON)
#define OROSMO_LIGHTS_END lights.firstUnshadowedArea
#define OROSMO_CLUSTER_APART kClusterUnshadowedBit
#else
#define OROSMO_LIGHTS_END lights.firstArea
#define OROSMO_CLUSTER_APART kClusterAreaBit
#endif

bool isAreaLight(int type) { return type >= 5 && type <= 7; }

// Fenêtre de portée (1 au contact, 0 à partir de la portée) : `center` dans le repère des shaders.
float areaLightWindow(LightStruct l, vec3 center, vec3 p)
{
    float d = max(length(center - p) - l.boundingRadius, 0.0);
    if (d >= l.range)
    {
        return 0.0;
    }
    float x = d / l.range;
    float x2 = x * x;
    float w = 1.0 - x2 * x2;
    return w * w;
}

// Surface dans un repère de calcul : centre (relatif au point) et demi-axes. Les sommets sont centre + x T + y B, faits au fil de la
// boucle (même ordre que areaLightPolygon, C++) : pas de tableau indexé par une variable, que les pilotes rangent en mémoire (G1306).
struct AreaLightFrame
{
    vec3 center;
    vec3 t;
    vec3 b;
};

// Sommet ramené sur la sphère ; confondu avec le point éclairé : 0, son arête ne compte pas.
vec3 ltcDirection(vec3 q)
{
    float len = length(q);
    return len > 1e-12 ? q / len : vec3(0.0);
}

// Arête (v1, v2) unitaires : θ / (2 π sin θ) × (v1 × v2).z. Ajustement rationnel de θ / sin θ (Hill et Heitz 2016, « Real-Time
// Area Lighting: a Journey from Research to Production ») : ni acos ni sinus.
float ltcEdge(vec3 v1, vec3 v2)
{
    float x = dot(v1, v2);
    float y = abs(x);
    float v = (0.8543985 + (0.4965155 + 0.0145206 * y) * y) / (3.4175940 + (4.1616724 + y) * y);
    float k = x > 0.0 ? v : 0.5 * inversesqrt(max(1.0 - x * x, 1e-7)) - v;
    return (v1.x * v2.y - v1.y * v2.x) * k;
}

// Intégrale normalisée du cosinus sur la surface (repère où le cosinus est autour de +z), coupée à l'horizon z = 0
// (Sutherland-Hodgman en flux). Vue de dos : 0, ou la valeur absolue si `twoSided`.
float ltcIntegrate(AreaLightFrame f, bool rectangle, bool twoSided)
{
    // Étendue en z : toute la surface sous l'horizon : 0 ; toute au-dessus : pas de découpe.
    float extent = rectangle ? abs(f.t.z) + abs(f.b.z) : length(vec2(f.t.z, f.b.z));
    if (f.center.z + extent <= 0.0)
    {
        return 0.0;
    }
    bool clipped = f.center.z - extent < 0.0;
    int count = rectangle ? 4 : OROSMO_AREA_LIGHT_MAX_VERTICES;
    // Rectangle : (-1, -1), (1, -1), (1, 1), (-1, 1) ; disque : cercle à partir de (1, 0). Dans les deux cas, le suivant est le
    // précédent tourné d'un pas.
    vec2 corner = rectangle ? vec2(-1.0, -1.0) : vec2(1.0, 0.0);
    vec2 turn = rectangle ? vec2(0.0, 1.0) : vec2(0.92387953, 0.38268343); // cos, sin de 2 π / 4 et 2 π / 16
    float sum = 0.0;
    bool started = false;
    vec3 first = vec3(0.0);
    vec3 previous = vec3(0.0);
    vec3 a = f.center + corner.x * f.t + corner.y * f.b;
    if (!clipped)
    {
        first = ltcDirection(a);
        previous = first;
        for (int i = 1; i < count; ++i)
        {
            corner = vec2(corner.x * turn.x - corner.y * turn.y, corner.x * turn.y + corner.y * turn.x);
            vec3 v = ltcDirection(f.center + corner.x * f.t + corner.y * f.b);
            sum += ltcEdge(previous, v);
            previous = v;
        }
        sum += ltcEdge(previous, first);
        return twoSided ? abs(sum) : max(sum, 0.0);
    }
    for (int i = 0; i < count; ++i)
    {
        corner = vec2(corner.x * turn.x - corner.y * turn.y, corner.x * turn.y + corner.y * turn.x);
        vec3 b = f.center + corner.x * f.t + corner.y * f.b;
        for (int e = 0; e < 2; ++e)
        {
            vec3 q;
            if (e == 0)
            {
                if (a.z < 0.0)
                {
                    continue;
                }
                q = a;
            }
            else
            {
                if ((a.z >= 0.0) == (b.z >= 0.0))
                {
                    continue;
                }
                q = a + (b - a) * (a.z / (a.z - b.z));
            }
            vec3 v = ltcDirection(q);
            if (started)
            {
                sum += ltcEdge(previous, v);
            }
            else
            {
                first = v;
                started = true;
            }
            previous = v;
        }
        a = b;
    }
    if (started)
    {
        sum += ltcEdge(previous, first);
    }
    return twoSided ? abs(sum) : max(sum, 0.0);
}

// Point derrière une lumière à une seule face : elle ne l'éclaire pas (l'intégrale serait 0).
bool areaLightFacesAway(LightStruct l, vec3 center, vec3 p) { return l.twoSided <= 0.5 && dot(center - p, l.direction) >= 0.0; }

// Repère local (t1 vers `towards` projeté, t2, n) : matrice qui y amène un vecteur.
mat3 areaLocalFrame(vec3 n, vec3 towards)
{
    vec3 t1 = towards - n * dot(towards, n);
    if (dot(t1, t1) < 1e-8)
    {
        t1 = abs(n.z) < 0.999 ? cross(n, vec3(0.0, 0.0, 1.0)) : cross(n, vec3(1.0, 0.0, 0.0));
    }
    t1 = normalize(t1);
    vec3 t2 = cross(n, t1);
    return transpose(mat3(t1, t2, n));
}

// Table LTC lue bilinéairement (même lecture que ltcCoefficients, C++) : inverse et (norme, Fresnel).
mat3 ltcInverse(float roughness, float cosTheta, out vec2 magnitude)
{
    const float last = float(OROSMO_LTC_TABLE_SIZE - 1);
    float fu = saturate(roughness) * last;
    float fv = sqrt(1.0 - saturate(cosTheta)) * last;
    float a0 = min(floor(fu), last - 1.0);
    float t0 = min(floor(fv), last - 1.0);
    float du = fu - a0;
    float dv = fv - t0;
    int i00 = (int(t0) * OROSMO_LTC_TABLE_SIZE + int(a0)) * 2;
    int i10 = i00 + 2;                              // rugosité suivante
    int i01 = i00 + 2 * OROSMO_LTC_TABLE_SIZE;      // vue suivante
    int i11 = i01 + 2;
    vec4 m = mix(mix(lights.ltcTable[i00], lights.ltcTable[i10], du), mix(lights.ltcTable[i01], lights.ltcTable[i11], du), dv);
    vec4 n = mix(mix(lights.ltcTable[i00 + 1], lights.ltcTable[i10 + 1], du), mix(lights.ltcTable[i01 + 1], lights.ltcTable[i11 + 1], du), dv);
    magnitude = n.xy;
    return mat3(vec3(m.x, 0.0, m.y), vec3(0.0, 1.0, 0.0), vec3(m.z, 0.0, m.w));
}

// Surface dans le repère local `toLocal` (une rotation) : centre relatif au point, demi-axes, et pour un pavé le demi-axe `depth` de sa
// première paire de faces.
AreaLightFrame areaLightLocalFrame(LightStruct l, vec3 center, vec3 p, mat3 toLocal, out vec3 depth)
{
    vec3 normal = toLocal * l.direction;
    vec3 axis = toLocal * l.axis;
    vec2 extent = l.type == 6 ? vec2(l.halfWidth * kDiskPolygonScale) : vec2(l.halfWidth, l.halfHeight);
    depth = normal * l.halfDepth;
    return AreaLightFrame(toLocal * (center - p), axis * extent.x, cross(axis, normal) * extent.y);
}

// Un pavé éclaire d'un peu devant sa surface, comme les rectangles d'un objet lumineux (glow_light.hpp) : l'objet ne s'éclaire pas
// lui-même.
float areaBoxOffset(LightStruct l) { return 1.0e-3 * (1.0 + max(l.halfDepth, max(l.halfWidth, l.halfHeight))); } // kGlowLightOffset

// Pavé : face de l'axe `depth` tournée vers le point (origine du repère) ; faux si le point n'est devant aucune des deux.
bool areaBoxFace(vec3 center, vec3 depth, float offset, out vec3 face)
{
    float along = dot(center, depth);
    float size = length(depth);
    face = center - depth * (sign(along) * (1.0 + offset / size));
    return abs(along) > size * (size + offset);
}

// ── De loin (G1363) ──
// Surface vue de loin : l'intégrale du cosinus est développée au second ordre autour de son centre, sans sommet, racine ni boucle sur des
// arêtes. Pour un centre q (du point vers la surface), des demi-axes T et B, s = |q|², k = 1/6 (rectangle) ou 1/8 (disque) :
//   aire / π × |q · N| / s² × (q.z + k / s × (24 q.z ((q · T)² + (q · B)²) / s - 8 (T.z q · T + B.z q · B) - 4 q.z (|T|² + |B|²)))
// Tout y est produit scalaire : ni repère local ni matrice pour les demi-axes. Un pavé est la somme de ses faces, un rectangle allongé celle
// de `parts` morceaux. Au-delà de kAreaFarRatio fois |T|² + |B|² (le double si la surface traverse l'horizon), l'écart avec l'intégrale
// exacte reste sous 4e-4 (facteur de forme : 1e-4) ; en deçà : ltcIntegrate.
const float kAreaFarRatio = 10.0;
const float kAreaFarLobeRatio = 4.0;     // lobe large, pondéré par 1/17 (OROSMO_LOBE_POINT)
const float kAreaFarFineLobeRatio = 8.0; // lobe d'un matériau PBR (OROSMO_LOBE_FINE)
#define OROSMO_LOBE_NONE 0  // diffus seul
#define OROSMO_LOBE_POINT 1 // spéculaire pris au centre de chaque morceau : assez pour le spéculaire faible de mesh.frag
#define OROSMO_LOBE_FINE 2  // spéculaire au second ordre, comme le diffus

// Composantes d'un vecteur le long de la vue projetée (x) et de la normale (y : le z du repère local), avant et après la matrice LTC. La
// troisième ne change pas : elle se déduit des produits scalaires.
struct AreaSpan
{
    vec2 local;
    vec2 lobe;
};

// Ce qui ne dépend que du pixel (normale, vue, lobe) : fait une fois avant la boucle des lumières.
struct AreaView
{
    vec3 n;
    vec3 v;
    float nDotV;
    float inverseSin;
    vec4 m; // m00, m20, m02, m22 de l'inverse LTC
};

AreaView areaView(vec3 n, vec3 v, mat3 inverse)
{
    float nDotV = dot(n, v);
    return AreaView(n, v, nDotV, inversesqrt(max(1.0 - nDotV * nDotV, 1e-7)), vec4(inverse[0].xz, inverse[2].xz));
}

AreaSpan areaSpan(vec3 w, AreaView view)
{
    float z = dot(w, view.n);
    float x = (dot(w, view.v) - view.nDotV * z) * view.inverseSin;
    return AreaSpan(vec2(x, z), vec2(view.m.x * x + view.m.z * z, view.m.y * x + view.m.w * z));
}

// Produit scalaire `d` de deux vecteurs, après la matrice LTC.
float areaLobeDot(float d, AreaSpan a, AreaSpan b) { return d - dot(a.local, b.local) + dot(a.lobe, b.lobe); }

float areaSecondOrder(float z, float s, float k, float qT, float qB, float tz, float bz, float extent2)
{
    float i = 1.0 / s;
    float bend = z * (24.0 * i * (qT * qT + qB * qB) - 4.0 * extent2) - 8.0 * (tz * qT + bz * qB);
    float h = z + k * i * bend;
    // Surface qui traverse l'horizon : seule la partie au-dessus éclaire. Moyenne de max(z, 0) sur des hauteurs réparties également sur
    // ± w, w de même variance que celles de la surface (exact quand un demi-axe est couché).
    float w = sqrt(6.0 * k * (tz * tz + bz * bz));
    return (abs(h) < w ? (h + w) * (h + w) / (4.0 * w) : max(h, 0.0)) * i * i;
}

// Un morceau : centre `q` (|q|² = s), demi-axes `t` et `b` (|t|² = tt, |b|² = bb), qT = q · t, qB = q · b. Ajoute à `sum` (diffus, lobe),
// à multiplier par aire × |q · N| / π ; faux s'il est trop près.
bool areaPatch(AreaSpan q, float s, AreaSpan t, AreaSpan b, float qT, float qB, float tt, float bb, float k, int lobe, float weight,
               inout vec2 sum)
{
    float extent2 = tt + bb;
    bool far = s > kAreaFarRatio * extent2 && (abs(q.local.y) >= abs(t.local.y) + abs(b.local.y) || s > 2.0 * kAreaFarRatio * extent2);
    sum.x += weight * areaSecondOrder(q.local.y, s, k, qT, qB, t.local.y, b.local.y, extent2);
    if (lobe == OROSMO_LOBE_POINT)
    {
        float s2 = areaLobeDot(s, q, q);
        far = far && s2 > kAreaFarLobeRatio * extent2; // la matrice de ce lobe n'agrandit rien
        sum.y += weight * max(q.lobe.y, 0.0) / (s2 * s2);
    }
    else if (lobe == OROSMO_LOBE_FINE)
    {
        float s2 = areaLobeDot(s, q, q);
        float lobeExtent2 = areaLobeDot(tt, t, t) + areaLobeDot(bb, b, b);
        far = far && s2 > kAreaFarFineLobeRatio * lobeExtent2 &&
              (abs(q.lobe.y) >= abs(t.lobe.y) + abs(b.lobe.y) || s2 > 2.0 * kAreaFarFineLobeRatio * lobeExtent2);
        sum.y += weight * areaSecondOrder(q.lobe.y, s2, k, areaLobeDot(qT, q, t), areaLobeDot(qB, q, b), t.lobe.y, b.lobe.y, lobeExtent2);
    }
    return far;
}

AreaSpan areaSpanAdd(AreaSpan a, AreaSpan b, float factor) { return AreaSpan(a.local + factor * b.local, a.lobe + factor * b.lobe); }

// (diffus, intégrale du lobe) de la lumière au point dont `q` va vers le centre ; faux si elle est trop près : `integrals` ne vaut rien.
bool areaLightFar(LightStruct l, vec3 q, AreaView view, int lobe, out vec2 integrals)
{
    const vec3 tangent = l.axis * l.halfWidth;
    const vec3 bitangent = cross(l.axis, l.direction) * l.halfHeight;
    AreaSpan c = areaSpan(q, view);
    AreaSpan t = areaSpan(tangent, view);
    AreaSpan b = areaSpan(bitangent, view);
    float s = dot(q, q);
    float qT = dot(q, tangent);
    float qB = dot(q, bitangent);
    float along = dot(q, l.direction);
    float tt = l.halfWidth * l.halfWidth;
    float bb = l.halfHeight * l.halfHeight;
    bool far = true;
    integrals = vec2(0.0);
    if (l.type == 7)
    {
        // Pavé : une face par axe, celle qui regarde le point ; les demi-axes tournent d'une paire de faces à la suivante.
        AreaSpan a = areaSpan(l.direction * l.halfDepth, view);
        float qA = along * l.halfDepth;
        float aa = l.halfDepth * l.halfDepth;
        vec3 size = vec3(l.halfDepth, l.halfWidth, l.halfHeight);
        const float offset = areaBoxOffset(l);
        for (int side = 0; side < 3; ++side)
        {
            float reach = size.x + offset;
            float toFace = abs(qA) / size.x - reach; // distance du point au plan de la face
            if (toFace > 0.0)
            {
                float shift = -sign(qA) * reach / size.x;
                far = areaPatch(areaSpanAdd(c, a, shift), s + shift * (2.0 * qA + shift * aa), t, b, qT, qB, tt, bb, 1.0 / 6.0, lobe,
                                size.y * size.z * toFace, integrals) && far;
            }
            AreaSpan turned = a;
            a = t;
            t = b;
            b = turned;
            vec3 dots = vec3(qA, qT, qB);
            qA = dots.y;
            qT = dots.z;
            qB = dots.x;
            dots = vec3(aa, tt, bb);
            aa = dots.y;
            tt = dots.z;
            bb = dots.x;
            size = size.yzx;
        }
        integrals *= 1.27323954; // 4 / π
    }
    else
    {
        const bool rectangle = l.type == 5;
        const float parts = rectangle ? l.parts : 1.0;
        const float width = 1.0 / parts;
        AreaSpan part = AreaSpan(t.local * width, t.lobe * width);
        for (float k = 0.5; k < parts; k += 1.0)
        {
            float u = 2.0 * k * width - 1.0;
            far = areaPatch(areaSpanAdd(c, t, u), s + u * (2.0 * qT + u * tt), part, b, (qT + u * tt) * width, qB, tt * width * width, bb,
                            rectangle ? 1.0 / 6.0 : 0.125, lobe, 1.0, integrals) && far;
        }
        integrals *= (rectangle ? 1.27323954 * width : 1.0) * l.halfWidth * l.halfHeight * abs(along);
    }
    integrals.y *= abs(view.m.x * view.m.w - view.m.y * view.m.z); // déterminant
    return far;
}

// ltcInverse à la rugosité 0,58 (lobe GGX de la largeur du Phong cos^16 de mesh.frag), en polynômes de x = √(1 - cos θ) : ni huit lectures
// de la table par lumière, ni les registres qu'elles prennent. Écart avec la table : 0,006 au plus par coefficient (G1362).
mat3 ltcInversePhong16(float cosTheta)
{
    float x = sqrt(1.0 - saturate(cosTheta));
    vec3 m = ((vec3(0.629367, -0.697256, 1.680060) * x + vec3(-0.021692, 1.305992, -3.660692)) * x + vec3(-1.360598, -0.057998, 1.301543)) * x;
    m = (m + vec3(0.015500, -0.726328, 1.121989)) * x + vec3(0.996021, 0.001380, 0.005401); // m00, m20, m02
    float m22 = ((0.787428 * x - 1.220581) * x + 0.027442) * x + 0.625446;
    return mat3(vec3(m.x, 0.0, m.y), vec3(0.0, 1.0, 0.0), vec3(m.z, 0.0, m22));
}

// Facteur de forme lambertien (diffus) et intégrale du lobe spéculaire par les arêtes du polygone, exacts. Pavé : somme de ses faces
// tournées vers le point (une à trois).
void areaLightNear(LightStruct l, vec3 center, vec3 p, vec3 n, vec3 v, mat3 inverse, out float formFactor, out float specular)
{
    vec3 depth;
    AreaLightFrame f = areaLightLocalFrame(l, center, p, areaLocalFrame(n, v), depth);
    bool box = l.type == 7;
    bool rectangle = l.type != 6;
    bool twoSided = l.twoSided > 0.5;
    formFactor = 0.0;
    specular = 0.0;
    const int sides = box ? 3 : 1;
    for (int side = 0; side < sides; ++side)
    {
        AreaLightFrame face = f;
        if (!box || areaBoxFace(f.center, depth, areaBoxOffset(l), face.center))
        {
            formFactor += ltcIntegrate(face, rectangle, twoSided);
            specular += ltcIntegrate(AreaLightFrame(inverse * face.center, inverse * face.t, inverse * face.b), rectangle, twoSided);
        }
        const vec3 turned = depth; // paire de faces suivante
        depth = f.t;
        f.t = f.b;
        f.b = turned;
    }
}

// Les mêmes, par le calcul de loin quand il suffit (n, v unitaires ; p, center dans le repère des shaders ; le point est devant la
// lumière : areaLightFacesAway). `lobe` : OROSMO_LOBE_POINT ou OROSMO_LOBE_FINE.
void areaLightLobes(LightStruct l, vec3 center, vec3 p, AreaView view, int lobe, out float formFactor, out float specular)
{
    vec2 integrals;
    if (areaLightFar(l, center - p, view, lobe, integrals))
    {
        formFactor = integrals.x;
        specular = integrals.y;
    }
    else
    {
        const mat3 inverse = mat3(vec3(view.m.x, 0.0, view.m.y), vec3(0.0, 1.0, 0.0), vec3(view.m.z, 0.0, view.m.w));
        areaLightNear(l, center, p, view.n, view.v, inverse, formFactor, specular);
    }
}

// Apport d'une lumière de surface à mesh.frag (et à sa tuile, area_half.comp), sans son ombre : diffus exact (facteur de forme) +
// spéculaire de Phong 0,5 cos^16 intégré sur la surface, approché par le lobe GGX de même largeur (rugosité 0,58) : 1 / 17 de l'intégrale
// LTC normalisée. `offset` : des coordonnées monde au repère des shaders ; `view` : areaPhongView.
vec3 areaPhongRadiance(LightStruct l, vec3 offset, vec3 p, AreaView view)
{
    vec3 center = l.position - offset;
    float window = areaLightWindow(l, center, p);
    if (window <= 0.0 || areaLightFacesAway(l, center, p))
    {
        return vec3(0.0);
    }
    float formFactor;
    float specular;
    areaLightLobes(l, center, p, view, OROSMO_LOBE_POINT, formFactor, specular);
    return l.color * l.strength * window * (formFactor + specular / 17.0);
}

AreaView areaPhongView(vec3 n, vec3 v) { return areaView(n, v, ltcInversePhong16(dot(n, v))); }

// Les mêmes pour le lobe GGX de rugosité `roughness` ; `magnitude` : norme et Fresnel de la table.
void areaLightIntegrals(LightStruct l, vec3 center, vec3 p, vec3 n, vec3 v, float roughness, out float formFactor, out float specular,
                        out vec2 magnitude)
{
    mat3 inverse = ltcInverse(roughness, dot(n, v), magnitude);
    formFactor = 0.0;
    specular = 0.0;
    if (!areaLightFacesAway(l, center, p))
    {
        areaLightLobes(l, center, p, areaView(n, v, inverse), OROSMO_LOBE_FINE, formFactor, specular);
    }
}

// Facteur de forme seul (diffus).
float areaLightFormFactor(LightStruct l, vec3 center, vec3 p, vec3 n)
{
    if (areaLightFacesAway(l, center, p))
    {
        return 0.0;
    }
    vec2 integrals;
    if (areaLightFar(l, center - p, areaView(n, n, mat3(1.0)), OROSMO_LOBE_NONE, integrals))
    {
        return integrals.x;
    }
    vec3 depth;
    AreaLightFrame f = areaLightLocalFrame(l, center, p, areaLocalFrame(n, vec3(1.0, 0.0, 0.0)), depth);
    bool box = l.type == 7;
    float sum = 0.0;
    const int sides = box ? 3 : 1;
    for (int side = 0; side < sides; ++side)
    {
        AreaLightFrame face = f;
        if (!box || areaBoxFace(f.center, depth, areaBoxOffset(l), face.center))
        {
            sum += ltcIntegrate(face, l.type != 6, l.twoSided > 0.5);
        }
        const vec3 turned = depth;
        depth = f.t;
        f.t = f.b;
        f.b = turned;
    }
    return sum;
}

#endif
