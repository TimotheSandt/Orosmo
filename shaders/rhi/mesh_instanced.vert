#version 450
// Maillage éclairé instancié (REN-28, GLSL 450). Groupe 0 : image (caméra, lumières). Les matrices viennent du tampon d'instances
// (pas d'instance), disposition GpuInstance de include/orosmo/renderer/instance_batch.hpp : emplacements 8 à 15. À associer à
// mesh.frag compilé avec OROSMO_INSTANCED (tramage du LOD, REN-31).
// M10 bis L10 (G169) : mêmes AOV qu'un maillage (mesh.vert). Avec OROSMO_AOV_MOTION ou OROSMO_AOV_OBJECT_ID, l'historique de
// l'instance (GpuInstanceHistory : modèle de l'image précédente, identifiant) est lu dans le tampon du groupe 2, à l'indice
// `iNormal2.w` (rang écrit par InstanceRenderer ou emplacement écrit par gpu_cull.comp). OROSMO_NO_INSTANCE_HISTORY (périphérique
// sans assez d'emplacements de stockage) : instance immobile, identifiant 0.
#if (defined(OROSMO_AOV_MOTION) || defined(OROSMO_AOV_OBJECT_ID)) && !defined(OROSMO_NO_INSTANCE_HISTORY)
#define OROSMO_INSTANCE_HISTORY 1
#endif
#ifdef OROSMO_AOV_MOTION
#include "frame_data.glsl"
#endif

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec3 aColor;

layout(location = 8) in vec4 iModel0;
layout(location = 9) in vec4 iModel1;
layout(location = 10) in vec4 iModel2;
layout(location = 11) in vec4 iModel3;
layout(location = 12) in vec4 iNormal0; // w : seuil de tramage du LOD
layout(location = 13) in vec4 iNormal1; // w : 1 si l'instance ne reçoit pas d'ombre (API-24, GpuInstance)
layout(location = 14) in vec4 iNormal2;
layout(location = 15) in vec4 iColor;

layout(set = 0, binding = 0, std140) uniform CamBlock
{
    vec3 position;
    mat4 matrix;
} camera;

#ifdef OROSMO_INSTANCE_HISTORY
struct InstanceHistory // GpuInstanceHistory (instance_batch.hpp)
{
    mat4 previousModel; // relatif à l'origine de l'image précédente, comme `prevModel` de mesh.vert
    uvec4 info;         // x : identifiant d'objet
};
layout(set = 2, binding = 0, std430) readonly buffer InstanceHistories { InstanceHistory histories[]; };
#endif

layout(location = 0) out vec3 normal;
layout(location = 1) out vec3 crntPos;
layout(location = 2) out vec3 color;
layout(location = 3) flat out float dither;
#ifdef OROSMO_AOV_MOTION
layout(location = 4) out vec4 currentClip;
layout(location = 5) out vec4 previousClip;
#endif
#ifdef OROSMO_AOV_OBJECT_ID
layout(location = 6) flat out uint objectId;
#endif
// API-24 : réglages d'ombre de l'objet lus par shadow_receiver.glsl (bit 0 : ne reçoit pas d'ombre) ; toujours écrit, que le
// fragment shader soit récepteur ou non.
layout(location = 9) flat out uint shadowFlags;
// API-40 : lueur du dessin lue par shadow_flags.glsl ; aucune ici (toujours écrite, nulle).
layout(location = 10) flat out vec4 drawGlow;

void main()
{
    const mat4 model = mat4(iModel0, iModel1, iModel2, iModel3);
    crntPos = vec3(model * vec4(aPos, 1.0f));
    normal = mat3(iNormal0.xyz, iNormal1.xyz, iNormal2.xyz) * aNormal;
    color = aColor * iColor.rgb;
    dither = iNormal0.w;
    shadowFlags = iNormal1.w != 0.0 ? 1u : 0u;
    drawGlow = vec4(0.0);

    gl_Position = camera.matrix * vec4(crntPos, 1.0f);
#ifdef OROSMO_INSTANCE_HISTORY
    const uint historyIndex = uint(iNormal2.w);
#endif
#ifdef OROSMO_AOV_MOTION
    currentClip = gl_Position;
#ifdef OROSMO_INSTANCE_HISTORY
    previousClip = frame.prevViewProj * (histories[historyIndex].previousModel * vec4(aPos, 1.0f));
#else
    previousClip = frame.prevViewProj * vec4(crntPos, 1.0f); // immobile : seul le mouvement de la caméra
#endif
#endif
#ifdef OROSMO_AOV_OBJECT_ID
#ifdef OROSMO_INSTANCE_HISTORY
    objectId = histories[historyIndex].info.x;
#else
    objectId = 0u;
#endif
#endif
}
