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

// Sommets de la surface (repère des shaders) ; rend leur nombre. Même ordre que areaLightPolygon (C++).
int areaLightPolygon(LightStruct l, vec3 center, out vec3 points[OROSMO_AREA_LIGHT_MAX_VERTICES])
{
    vec3 t = l.axis;
    vec3 b = cross(t, l.direction);
    if (l.type == 5)
    {
        vec3 w = t * l.halfWidth;
        vec3 h = b * l.halfHeight;
        points[0] = center - w - h;
        points[1] = center + w - h;
        points[2] = center + w + h;
        points[3] = center - w + h;
        return 4;
    }
    float r = l.halfWidth * kDiskPolygonScale;
    for (int k = 0; k < OROSMO_AREA_LIGHT_MAX_VERTICES; ++k)
    {
        float angle = kTwoPi * float(k) / float(OROSMO_AREA_LIGHT_MAX_VERTICES);
        points[k] = center + r * (cos(angle) * t + sin(angle) * b);
    }
    return OROSMO_AREA_LIGHT_MAX_VERTICES;
}

// Arête (v1, v2) unitaires : θ / sin θ × (v1 × v2).z.
float ltcEdge(vec3 v1, vec3 v2)
{
    float x = clamp(dot(v1, v2), -0.9999, 0.9999);
    float theta = acos(x);
    return cross(v1, v2).z * theta / sin(theta);
}

// Intégrale normalisée du cosinus sur le polygone (relatif au point, transformé par `toCosine`), coupé à l'horizon z = 0
// (Sutherland-Hodgman en flux). Vue de dos : 0, ou la valeur absolue si `twoSided`.
float ltcIntegrate(vec3 points[OROSMO_AREA_LIGHT_MAX_VERTICES], int count, vec3 p, mat3 toCosine, bool twoSided)
{
    float sum = 0.0;
    bool started = false;
    vec3 first = vec3(0.0);
    vec3 previous = vec3(0.0);
    vec3 a = toCosine * (points[0] - p);
    for (int i = 0; i < count; ++i)
    {
        vec3 b = toCosine * (points[(i + 1) % count] - p);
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
            float len = length(q);
            vec3 v = len > 1e-12 ? q / len : vec3(0.0);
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
    float integral = sum / kTwoPi;
    return twoSided ? abs(integral) : max(integral, 0.0);
}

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
    vec3 points[OROSMO_AREA_LIGHT_MAX_VERTICES];
    int count = areaLightPolygon(l, center, points);
    bool twoSided = l.twoSided > 0.5;
    mat3 frame = areaLocalFrame(n, v);
    formFactor = ltcIntegrate(points, count, p, frame, twoSided);
    mat3 inverse = ltcInverse(roughness, dot(n, v), magnitude);
    specular = ltcIntegrate(points, count, p, inverse * frame, twoSided);
}

// Facteur de forme seul (diffus).
float areaLightFormFactor(LightStruct l, vec3 center, vec3 p, vec3 n)
{
    vec3 points[OROSMO_AREA_LIGHT_MAX_VERTICES];
    int count = areaLightPolygon(l, center, points);
    return ltcIntegrate(points, count, p, areaLocalFrame(n, vec3(1.0, 0.0, 0.0)), l.twoSided > 0.5);
}

#endif
