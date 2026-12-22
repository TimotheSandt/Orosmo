// REN-42 (M10 L2) : lumières de surface rectangle (type 5) et disque (type 6) par Linearly Transformed Cosines (Heitz et al. 2016).
// Références CPU : include/orosmo/renderer/area_light.hpp (mêmes formules, même ordre des sommets, même table), comparées au GPU par
// tests/renderer/area_light_tests.cpp. À inclure après math.glsl, lights.glsl et light_block.glsl (table `lights.ltcTable`).
//
// Unités : une surface blanche mate reçoit intensité × facteur de forme (diffus) ; spéculaire GGX = intégrale LTC × (F0 (norme -
// fresnel) + fresnel) × intensité. La fenêtre de portée part de la sphère englobante (distance au centre - demi-diagonale).
#ifndef OROSMO_AREA_LIGHTS_GLSL
#define OROSMO_AREA_LIGHTS_GLSL

#define OROSMO_AREA_LIGHT_MAX_VERTICES 16 // kAreaLightMaxVertices = kDiskLightSides
const float kDiskPolygonScale = 1.0130015; // rayon circonscrit du polygone de même aire que le disque

bool isAreaLight(int type) { return type == 5 || type == 6; }

float areaLightBoundingRadius(LightStruct l) { return length(vec2(l.halfWidth, l.halfHeight)); }

// Fenêtre de portée (1 au contact, 0 à partir de la portée) : `center` dans le repère des shaders.
float areaLightWindow(LightStruct l, vec3 center, vec3 p)
{
    float range = lightRange(l.color, l.strength, l.a, l.b);
    float d = max(length(p - center) - areaLightBoundingRadius(l), 0.0);
    if (d >= range)
    {
        return 0.0;
    }
    float x = d / range;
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

AreaLightFrame areaLightFrame(LightStruct l, vec3 center, vec3 p, mat3 toCosine)
{
    vec3 b = cross(l.axis, l.direction);
    vec2 extent = l.type == 5 ? vec2(l.halfWidth, l.halfHeight) : vec2(l.halfWidth * kDiskPolygonScale);
    return AreaLightFrame(toCosine * (center - p), toCosine * (l.axis * extent.x), toCosine * (b * extent.y));
}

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

// Surface au-dessus de l'horizon et assez loin (|centre|² > kLtcFarRatio × (|T|² + |B|²)) : sept points d'une règle de degré 5 au
// lieu des arêtes du polygone, sans racine ni branche (G1308). Écart avec l'intégrale exacte : 2e-5 au plus pour un facteur de
// forme de 0 à 1 ; en relatif, 0,4 % au plus, pour une lampe rasante qui n'apporte presque rien.
const float kLtcFarRatio = 8.0;

float ltcFarPoint(vec3 q)
{
    float d2 = dot(q, q);
    return q.z / (d2 * d2);
}

float ltcFar(AreaLightFrame f, bool rectangle)
{
    float sum;
    if (rectangle)
    {
        // Radon : centre (2/7), (0, ± √(14/15)) (5/63), (± √(3/5), ± √(1/3)) (5/36) ; aire 4 |T × B|.
        vec3 b1 = 0.96609178 * f.b;
        vec3 t2 = 0.77459667 * f.t;
        vec3 b2 = 0.57735027 * f.b;
        sum = 0.28571429 * ltcFarPoint(f.center) + 0.07936508 * (ltcFarPoint(f.center + b1) + ltcFarPoint(f.center - b1)) +
              0.13888889 * (ltcFarPoint(f.center + t2 + b2) + ltcFarPoint(f.center + t2 - b2) + ltcFarPoint(f.center - t2 + b2) +
                            ltcFarPoint(f.center - t2 - b2));
        sum *= 1.27323954; // 4 / π
    }
    else
    {
        // Disque de même aire que le polygone : centre (1/4), hexagone de rayon √(2/3) (1/8 par sommet).
        vec3 t = (0.81649658 / kDiskPolygonScale) * f.t;
        vec3 t1 = 0.5 * t;
        vec3 b1 = (0.70710678 / kDiskPolygonScale) * f.b;
        sum = 0.25 * ltcFarPoint(f.center) + 0.125 * (ltcFarPoint(f.center + t) + ltcFarPoint(f.center - t) +
                                                      ltcFarPoint(f.center + t1 + b1) + ltcFarPoint(f.center + t1 - b1) +
                                                      ltcFarPoint(f.center - t1 + b1) + ltcFarPoint(f.center - t1 - b1));
        sum *= 1.0 / (kDiskPolygonScale * kDiskPolygonScale);
    }
    return sum * dot(f.center, cross(f.t, f.b));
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
    // Un bord qui dépasse à peine sous l'horizon (lampe posée sur la surface éclairée) compte pour le carré de ce qui dépasse :
    // négligé jusqu'à un centième de l'étendue.
    float reach = dot(f.t, f.t) + dot(f.b, f.b);
    if (f.center.z >= 0.99 * extent && dot(f.center, f.center) > kLtcFarRatio * reach)
    {
        float far = ltcFar(f, rectangle);
        return twoSided ? abs(far) : max(far, 0.0);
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
bool areaLightFacesAway(LightStruct l, vec3 center, vec3 p) { return l.twoSided <= 0.5 && dot(p - center, l.direction) <= 0.0; }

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

// Facteur de forme lambertien (diffus) et intégrale LTC du lobe GGX de rugosité `roughness` (n, v unitaires ; p, center dans le
// repère des shaders).
void areaLightIntegrals(LightStruct l, vec3 center, vec3 p, vec3 n, vec3 v, float roughness, out float formFactor, out float specular,
                        out vec2 magnitude)
{
    bool rectangle = l.type == 5;
    bool twoSided = l.twoSided > 0.5;
    AreaLightFrame local = areaLightFrame(l, center, p, areaLocalFrame(n, v));
    formFactor = ltcIntegrate(local, rectangle, twoSided);
    mat3 inverse = ltcInverse(roughness, dot(n, v), magnitude);
    specular = ltcIntegrate(AreaLightFrame(inverse * local.center, inverse * local.t, inverse * local.b), rectangle, twoSided);
}

// Facteur de forme seul (diffus).
float areaLightFormFactor(LightStruct l, vec3 center, vec3 p, vec3 n)
{
    if (areaLightFacesAway(l, center, p))
    {
        return 0.0;
    }
    return ltcIntegrate(areaLightFrame(l, center, p, areaLocalFrame(n, vec3(1.0, 0.0, 0.0))), l.type == 5, l.twoSided > 0.5);
}

#endif
