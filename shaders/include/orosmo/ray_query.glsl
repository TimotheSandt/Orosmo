// EXT-03 (M10 bis L7) : tracé de rayons commun au matériel et au logiciel. Une seule interface GLSL, deux implémentations
// choisies à la compilation du shader par la définition que donne `RayTracingScene::shaderDefines()` :
//   - OROSMO_RT_HARDWARE : ray queries matérielles (GL_EXT_ray_query, Vulkan avec `Capabilities::rayQuery`), TLAS du RHI ;
//   - OROSMO_RT_SOFTWARE : parcours d'une BVH à deux niveaux rangée dans des storage buffers (compute ou fragment, OpenGL 4.3
//     compris), pile bornée de ORO_RT_STACK_SIZE entrées par niveau.
// Même résultat (t, instance, géométrie, primitive, barycentriques) aux arrondis près : tests/renderer/ray_tracing_tests.cpp.
//
// À inclure JUSTE APRÈS `#version 450` (la version matérielle pose `#extension GL_EXT_ray_query`, qui doit précéder tout code).
// Liaisons : ORO_RT_SET (0 par défaut), et 4 liaisons consécutives à partir de ORO_RT_BINDING (0 par défaut) ; le matériel en
// utilise 4, le logiciel 3. `RayTracingScene::appendBindings(entries, ORO_RT_BINDING)` les remplit dans le même ordre.
//
//   bool rtTraceClosest(vec3 origin, float tMin, vec3 direction, float tMax, uint cullMask, out RtHit hit);
//   bool rtTraceAny(vec3 origin, float tMin, vec3 direction, float tMax, uint cullMask);   // occlusion (ombre, AO)
//   void rtHitTriangle(RtHit hit, out vec3 p0, out vec3 p1, out vec3 p2);                  // sommets en espace monde
//   vec3 rtHitNormal(RtHit hit);                                                            // normale géométrique (monde)
//   vec3 rtHitPosition(vec3 origin, vec3 direction, RtHit hit);                             // origin + t * direction
//
// Rayon : t compté en longueurs de `direction` (unitaire ou non) ; un triangle est vu pour tMin <= t <= tMax (0 <= tMin <= tMax).
// Une instance est vue si (son masque & cullMask) != 0 (8 bits, comme Vulkan). Triangles vus des deux côtés, tous opaques.
// Barycentriques : point = (1 - u - v) p0 + u p1 + v p2 (convention de Vulkan). `primitive` : index du triangle DANS sa géométrie.
#ifndef OROSMO_RAY_QUERY_GLSL
#define OROSMO_RAY_QUERY_GLSL

#if defined(OROSMO_RT_HARDWARE)
#extension GL_EXT_ray_query : require
#endif

#if !defined(OROSMO_RT_HARDWARE) && !defined(OROSMO_RT_SOFTWARE)
#error "ray_query.glsl : définir OROSMO_RT_HARDWARE ou OROSMO_RT_SOFTWARE (RayTracingScene::shaderDefines)"
#endif

#ifndef ORO_RT_SET
#define ORO_RT_SET 0
#endif
#ifndef ORO_RT_BINDING
#define ORO_RT_BINDING 0
#endif
#ifndef ORO_RT_STACK_SIZE
#define ORO_RT_STACK_SIZE 64 // profondeur maximale d'une BVH : kBvhMaxDepth (60) + 2
#endif

// Mêmes dispositions que BvhNode, BvhPackedTriangle et RayTracingGpuInstance (C++, static_assert sur les tailles).
struct RtNode
{
    vec3 lo;
    uint first;
    vec3 hi;
    uint count;
};
struct RtTriangle
{
    vec3 v0;
    uint primitive;
    vec3 e1;
    uint geometry;
    vec3 e2;
    uint mask;
};
struct RtInstance
{
    vec4 objectToWorld[3]; // lignes d'une matrice 3 × 4
    vec4 worldToObject[3];
    uint blasRoot;     // logiciel : racine de la BVH du maillage dans rtNodes
    uint instanceId;   // identifiant libre de l'instance (24 bits)
    uint mask;         // 8 bits
    uint geometryBase; // première géométrie du maillage dans rtGeometryFirst
};

struct RtHit
{
    float t;
    uint instanceIndex; // position dans le tampon des instances (interne : change à chaque commit)
    uint instanceId;    // RayTracingInstanceDesc::instanceId
    uint geometry;      // géométrie dans le maillage
    uint primitive;     // triangle dans la géométrie
    vec2 barycentrics;  // (u, v)
    uint triangle;      // index dans rtTriangles (interne)
};

// Logiciel : triangles dans l'ordre des feuilles. Matériel : dans l'ordre des primitives, géométrie après géométrie.
layout(std430, set = ORO_RT_SET, binding = ORO_RT_BINDING + 1) readonly buffer OrosmoRtTriangles
{
    RtTriangle rtTriangles[];
};
// x : racine de la TLAS logicielle dans rtNodes, y : nombre d'instances, z : nœuds, w : triangles.
layout(std430, set = ORO_RT_SET, binding = ORO_RT_BINDING + 2) readonly buffer OrosmoRtInstances
{
    uvec4 rtHeader;
    RtInstance rtInstances[];
};

RtHit rtNoHit()
{
    return RtHit(-1.0, 0u, 0u, 0u, 0u, vec2(0.0), 0u);
}

vec3 rtTransformRows(vec4 rows[3], vec4 p)
{
    return vec3(dot(rows[0], p), dot(rows[1], p), dot(rows[2], p));
}

#if defined(OROSMO_RT_HARDWARE)

layout(set = ORO_RT_SET, binding = ORO_RT_BINDING + 0) uniform accelerationStructureEXT rtScene;
// Premier triangle (dans rtTriangles) de chaque géométrie de chaque maillage.
layout(std430, set = ORO_RT_SET, binding = ORO_RT_BINDING + 3) readonly buffer OrosmoRtGeometries
{
    uint rtGeometryFirst[];
};

bool rtTraceClosest(vec3 origin, float tMin, vec3 direction, float tMax, uint cullMask, out RtHit hit)
{
    hit = rtNoHit();
    rayQueryEXT q;
    rayQueryInitializeEXT(q, rtScene, gl_RayFlagsOpaqueEXT, cullMask & 0xFFu, origin, tMin, direction, tMax);
    while (rayQueryProceedEXT(q))
    {
    }
    if (rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionTriangleEXT)
    {
        return false;
    }
    hit.t = rayQueryGetIntersectionTEXT(q, true);
    hit.instanceIndex = uint(rayQueryGetIntersectionInstanceIdEXT(q, true));
    hit.instanceId = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(q, true));
    hit.geometry = uint(rayQueryGetIntersectionGeometryIndexEXT(q, true));
    hit.primitive = uint(rayQueryGetIntersectionPrimitiveIndexEXT(q, true));
    hit.barycentrics = rayQueryGetIntersectionBarycentricsEXT(q, true);
    hit.triangle = rtGeometryFirst[rtInstances[hit.instanceIndex].geometryBase + hit.geometry] + hit.primitive;
    return true;
}

bool rtTraceAny(vec3 origin, float tMin, vec3 direction, float tMax, uint cullMask)
{
    rayQueryEXT q;
    rayQueryInitializeEXT(q, rtScene, gl_RayFlagsOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT, cullMask & 0xFFu, origin, tMin,
                          direction, tMax);
    while (rayQueryProceedEXT(q))
    {
    }
    return rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

#else // OROSMO_RT_SOFTWARE

// Nœuds des BVH des maillages (niveau bas), puis ceux de la TLAS (niveau haut) à partir de rtHeader.x.
layout(std430, set = ORO_RT_SET, binding = ORO_RT_BINDING + 0) readonly buffer OrosmoRtNodes
{
    RtNode rtNodes[];
};

#define ORO_RT_INF uintBitsToFloat(0x7F800000u)
// Sortie de boîte agrandie de 2 γ₃ (Ize 2013) : 1 + 3 ulp, comme kRobustFar de triangle_bvh.cpp.
#define ORO_RT_ROBUST_FAR uintBitsToFloat(0x3F800003u)

// Inverse de la direction, composantes nulles remplacées par ±1e-20 (aucun 0 × ∞), comme safeInverse (triangle_bvh.cpp).
vec3 rtSafeInverse(vec3 d)
{
    const vec3 tiny = mix(vec3(1e-20), vec3(-1e-20), lessThan(d, vec3(0.0)));
    return vec3(1.0) / mix(d, tiny, lessThan(abs(d), vec3(1e-20)));
}

// Entrée dans la boîte (>= tMin), ou +∞ si le rayon la manque avant tMax.
float rtBoxEntry(RtNode node, vec3 origin, vec3 inverse, float tMin, float tMax)
{
    const vec3 t0 = (node.lo - origin) * inverse;
    const vec3 t1 = (node.hi - origin) * inverse;
    const vec3 nearT = min(t0, t1);
    const vec3 farT = max(t0, t1);
    const float enter = max(max(nearT.x, nearT.y), max(nearT.z, tMin));
    const float leave = min(min(farT.x, farT.y), min(farT.z, tMax)) * ORO_RT_ROBUST_FAR;
    return enter <= leave ? enter : ORO_RT_INF;
}

// Möller-Trumbore double face (même test que triangle_bvh.cpp), pour tMin <= t <= tMax.
bool rtIntersectTriangle(RtTriangle tri, vec3 origin, vec3 direction, float tMin, float tMax, out float t, out vec2 uv)
{
    t = 0.0;
    uv = vec2(0.0);
    const vec3 p = cross(direction, tri.e2);
    const float det = dot(tri.e1, p);
    if (det == 0.0 || isinf(det) || isnan(det))
    {
        return false;
    }
    const float inv = 1.0 / det;
    const vec3 s = origin - tri.v0;
    const float u = dot(s, p) * inv;
    if (!(u >= 0.0 && u <= 1.0))
    {
        return false;
    }
    const vec3 q = cross(s, tri.e1);
    const float v = dot(direction, q) * inv;
    if (!(v >= 0.0 && u + v <= 1.0))
    {
        return false;
    }
    t = dot(tri.e2, q) * inv;
    uv = vec2(u, v);
    return t >= tMin && t <= tMax;
}

// Niveau bas : parcours de la BVH d'un maillage, rayon dans le repère du maillage (même t qu'en espace monde).
void rtClosestInMesh(uint instanceIndex, RtInstance inst, vec3 origin, vec3 direction, float tMin, inout float best, inout bool found,
                     inout RtHit hit)
{
    const vec3 inverse = rtSafeInverse(direction);
    uint stack[ORO_RT_STACK_SIZE];
    float enters[ORO_RT_STACK_SIZE];
    uint top = 0u;
    const float rootEnter = rtBoxEntry(rtNodes[inst.blasRoot], origin, inverse, tMin, best);
    if (rootEnter != ORO_RT_INF)
    {
        stack[0] = inst.blasRoot;
        enters[0] = rootEnter;
        top = 1u;
    }
    while (top > 0u)
    {
        --top;
        if (found && enters[top] > best)
        {
            continue;
        }
        const RtNode node = rtNodes[stack[top]];
        if (node.count > 0u)
        {
            for (uint k = node.first; k < node.first + node.count; ++k)
            {
                const RtTriangle tri = rtTriangles[k];
                float t;
                vec2 uv;
                if (rtIntersectTriangle(tri, origin, direction, tMin, best, t, uv) && (!found || t < best))
                {
                    best = t;
                    found = true;
                    hit = RtHit(t, instanceIndex, inst.instanceId, tri.geometry, tri.primitive, uv, k);
                }
            }
            continue;
        }
        float a = rtBoxEntry(rtNodes[node.first], origin, inverse, tMin, best);
        float b = rtBoxEntry(rtNodes[node.first + 1u], origin, inverse, tMin, best);
        uint nearChild = node.first;
        uint farChild = node.first + 1u;
        if (b < a)
        {
            const float swapT = a;
            a = b;
            b = swapT;
            nearChild = node.first + 1u;
            farChild = node.first;
        }
        // Le plus proche en haut de la pile.
        if (b != ORO_RT_INF && top < uint(ORO_RT_STACK_SIZE))
        {
            stack[top] = farChild;
            enters[top] = b;
            ++top;
        }
        if (a != ORO_RT_INF && top < uint(ORO_RT_STACK_SIZE))
        {
            stack[top] = nearChild;
            enters[top] = a;
            ++top;
        }
    }
}

bool rtAnyInMesh(RtInstance inst, vec3 origin, vec3 direction, float tMin, float tMax)
{
    const vec3 inverse = rtSafeInverse(direction);
    uint stack[ORO_RT_STACK_SIZE];
    uint top = 0u;
    if (rtBoxEntry(rtNodes[inst.blasRoot], origin, inverse, tMin, tMax) != ORO_RT_INF)
    {
        stack[0] = inst.blasRoot;
        top = 1u;
    }
    while (top > 0u)
    {
        --top;
        const RtNode node = rtNodes[stack[top]];
        if (node.count > 0u)
        {
            for (uint k = node.first; k < node.first + node.count; ++k)
            {
                float t;
                vec2 uv;
                if (rtIntersectTriangle(rtTriangles[k], origin, direction, tMin, tMax, t, uv))
                {
                    return true;
                }
            }
            continue;
        }
        const float a = rtBoxEntry(rtNodes[node.first], origin, inverse, tMin, tMax);
        const float b = rtBoxEntry(rtNodes[node.first + 1u], origin, inverse, tMin, tMax);
        const uint nearChild = b < a ? node.first + 1u : node.first;
        const uint farChild = b < a ? node.first : node.first + 1u;
        if (max(a, b) != ORO_RT_INF && top < uint(ORO_RT_STACK_SIZE))
        {
            stack[top++] = farChild;
        }
        if (min(a, b) != ORO_RT_INF && top < uint(ORO_RT_STACK_SIZE))
        {
            stack[top++] = nearChild;
        }
    }
    return false;
}

bool rtTraceClosest(vec3 origin, float tMin, vec3 direction, float tMax, uint cullMask, out RtHit hit)
{
    hit = rtNoHit();
    if (rtHeader.y == 0u)
    {
        return false;
    }
    float best = tMax;
    bool found = false;
    const vec3 inverse = rtSafeInverse(direction);
    uint stack[ORO_RT_STACK_SIZE];
    float enters[ORO_RT_STACK_SIZE];
    uint top = 0u;
    const float rootEnter = rtBoxEntry(rtNodes[rtHeader.x], origin, inverse, tMin, best);
    if (rootEnter != ORO_RT_INF)
    {
        stack[0] = rtHeader.x;
        enters[0] = rootEnter;
        top = 1u;
    }
    while (top > 0u)
    {
        --top;
        if (found && enters[top] > best)
        {
            continue;
        }
        const RtNode node = rtNodes[stack[top]];
        if (node.count > 0u)
        {
            for (uint k = node.first; k < node.first + node.count; ++k)
            {
                const RtInstance inst = rtInstances[k];
                if ((inst.mask & cullMask) == 0u)
                {
                    continue;
                }
                rtClosestInMesh(k, inst, rtTransformRows(inst.worldToObject, vec4(origin, 1.0)),
                                rtTransformRows(inst.worldToObject, vec4(direction, 0.0)), tMin, best, found, hit);
            }
            continue;
        }
        float a = rtBoxEntry(rtNodes[node.first], origin, inverse, tMin, best);
        float b = rtBoxEntry(rtNodes[node.first + 1u], origin, inverse, tMin, best);
        uint nearChild = node.first;
        uint farChild = node.first + 1u;
        if (b < a)
        {
            const float swapT = a;
            a = b;
            b = swapT;
            nearChild = node.first + 1u;
            farChild = node.first;
        }
        if (b != ORO_RT_INF && top < uint(ORO_RT_STACK_SIZE))
        {
            stack[top] = farChild;
            enters[top] = b;
            ++top;
        }
        if (a != ORO_RT_INF && top < uint(ORO_RT_STACK_SIZE))
        {
            stack[top] = nearChild;
            enters[top] = a;
            ++top;
        }
    }
    return found;
}

bool rtTraceAny(vec3 origin, float tMin, vec3 direction, float tMax, uint cullMask)
{
    if (rtHeader.y == 0u)
    {
        return false;
    }
    const vec3 inverse = rtSafeInverse(direction);
    uint stack[ORO_RT_STACK_SIZE];
    uint top = 0u;
    if (rtBoxEntry(rtNodes[rtHeader.x], origin, inverse, tMin, tMax) != ORO_RT_INF)
    {
        stack[0] = rtHeader.x;
        top = 1u;
    }
    while (top > 0u)
    {
        --top;
        const RtNode node = rtNodes[stack[top]];
        if (node.count > 0u)
        {
            for (uint k = node.first; k < node.first + node.count; ++k)
            {
                const RtInstance inst = rtInstances[k];
                if ((inst.mask & cullMask) != 0u &&
                    rtAnyInMesh(inst, rtTransformRows(inst.worldToObject, vec4(origin, 1.0)),
                                rtTransformRows(inst.worldToObject, vec4(direction, 0.0)), tMin, tMax))
                {
                    return true;
                }
            }
            continue;
        }
        const float a = rtBoxEntry(rtNodes[node.first], origin, inverse, tMin, tMax);
        const float b = rtBoxEntry(rtNodes[node.first + 1u], origin, inverse, tMin, tMax);
        const uint nearChild = b < a ? node.first + 1u : node.first;
        const uint farChild = b < a ? node.first : node.first + 1u;
        if (max(a, b) != ORO_RT_INF && top < uint(ORO_RT_STACK_SIZE))
        {
            stack[top++] = farChild;
        }
        if (min(a, b) != ORO_RT_INF && top < uint(ORO_RT_STACK_SIZE))
        {
            stack[top++] = nearChild;
        }
    }
    return false;
}

#endif // OROSMO_RT_HARDWARE / OROSMO_RT_SOFTWARE

// ── Aides communes : sommets et normale du triangle touché, en espace monde ─────────────────────────────────────────────
void rtHitTriangle(RtHit hit, out vec3 p0, out vec3 p1, out vec3 p2)
{
    const RtTriangle tri = rtTriangles[hit.triangle];
    const RtInstance inst = rtInstances[hit.instanceIndex];
    p0 = rtTransformRows(inst.objectToWorld, vec4(tri.v0, 1.0));
    p1 = p0 + rtTransformRows(inst.objectToWorld, vec4(tri.e1, 0.0));
    p2 = p0 + rtTransformRows(inst.objectToWorld, vec4(tri.e2, 0.0));
}

// Normale géométrique unitaire (sens donné par l'ordre des sommets : (p1 - p0) × (p2 - p0)).
vec3 rtHitNormal(RtHit hit)
{
    vec3 p0;
    vec3 p1;
    vec3 p2;
    rtHitTriangle(hit, p0, p1, p2);
    return normalize(cross(p1 - p0, p2 - p0));
}

vec3 rtHitPosition(vec3 origin, vec3 direction, RtHit hit)
{
    return origin + hit.t * direction;
}

#endif // OROSMO_RAY_QUERY_GLSL
