// REN-21 : sorties auxiliaires (AOV) d'un fragment shader de maillage. Les macros OROSMO_AOV_<NOM> (= emplacement de sortie) viennent
// de `orosmo::renderer::aovShaderDefines(set)` donné à loadGraphics ; sans elles ce fichier ne déclare rien (le shader est celui
// d'avant M5). Usage : #include "aov.glsl", puis `writeAovs(...)` à la fin de main().
#ifndef OROSMO_AOV_GLSL
#define OROSMO_AOV_GLSL

#ifdef OROSMO_AOV_MOTION
layout(location = OROSMO_AOV_MOTION) out vec2 aovMotion;
#endif
#ifdef OROSMO_AOV_NORMALS
layout(location = OROSMO_AOV_NORMALS) out vec2 aovNormals;
#endif
#ifdef OROSMO_AOV_MATERIAL
layout(location = OROSMO_AOV_MATERIAL) out vec2 aovMaterial;
#endif
#ifdef OROSMO_AOV_OBJECT_ID
layout(location = OROSMO_AOV_OBJECT_ID) out uint aovObjectId;
#endif
#ifdef OROSMO_AOV_LINEAR_DEPTH
layout(location = OROSMO_AOV_LINEAR_DEPTH) out float aovLinearDepth;
#endif
#ifdef OROSMO_AOV_EMISSION
layout(location = OROSMO_AOV_EMISSION) out vec4 aovEmission;
#endif
#ifdef OROSMO_AOV_ALBEDO
layout(location = OROSMO_AOV_ALBEDO) out vec4 aovAlbedo;
#endif
#ifdef OROSMO_AOV_REFLECTANCE
layout(location = OROSMO_AOV_REFLECTANCE) out vec4 aovReflectance;

// G1410 : reflet de face F0 (0,04 pour un diélectrique, la couleur de base pour un métal) et rugosité. Racine carrée : 0,04 tombe
// juste sur 51 / 255, et un F0 sombre garde plus de niveaux. `baseColor` : la couleur de base, sans l'éclairage.
vec4 aovReflectanceOf(vec3 baseColor, float metallic, float roughness)
{
    return vec4(sqrt(mix(vec3(0.04), clamp(baseColor, 0.0, 1.0), metallic)), roughness);
}
#endif

// motion : (NDC courant - NDC précédent) / 2, jitter retiré ; `jitter` = FrameData.jitter (xy courant, zw précédent).
vec2 aovMotionVector(vec4 currentClip, vec4 previousClip, vec4 jitter)
{
    const vec2 current = currentClip.xy / currentClip.w - jitter.xy;
    const vec2 previous = previousClip.xy / previousClip.w - jitter.zw;
    return (current - previous) * 0.5;
}

#endif
