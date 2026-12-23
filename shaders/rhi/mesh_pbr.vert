#version 450
// Maillage PBR (REN-10) : position (0), normale (1), uv (2), tangente (3, w = signe de la bitangente), couleur (4).
// Groupe 0 : image ; groupe 2 : objet (ModelBlock de mesh.cpp, 224 octets). À associer à mesh_pbr.frag.

#ifdef OROSMO_AOV_MOTION
#include "frame_data.glsl"
#endif

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in vec4 aTangent;
layout(location = 4) in vec4 aColor;

layout(set = 0, binding = 0, std140) uniform CamBlock
{
    vec3 position;
    mat4 matrix;
} camera;

#ifdef OROSMO_DRAW_TABLE
// G1462 : dessins regroupés (SceneRenderer::mergeDraws) : le même bloc, dans la table de l'image ; chaque dessin ou instance donne sa
// ligne (256 octets).
struct ModelData
{
    mat4 model;
    mat4 normalMatrix;
    mat4 prevModel;
    uvec4 info;
    vec4 lightmapScaleOffset;
    vec4 unused0;
    vec4 unused1;
};
layout(set = 2, binding = 0, std430) readonly buffer ModelTable { ModelData rows[]; } modelTable;
layout(location = 12) in uint drawRow;
#else
layout(set = 2, binding = 0, std140) uniform ModelBlock
{
    mat4 model;
    mat4 normalMatrix;
    mat4 prevModel;
    uvec4 info; // x : identifiant d'objet ; y : réglages d'ombre (bit 0 : ne reçoit pas, Mesh::setReceivesShadows)
    vec4 lightmapScaleOffset; // M10 L7c-6 : UV de la page de lightmap = UV2 × xy + zw (Mesh::setLightmap)
} model;
#endif

layout(location = 0) out vec3 normal;
layout(location = 1) out vec3 crntPos;
layout(location = 2) out vec2 uv;
#ifdef OROSMO_AOV_MOTION
layout(location = 4) out vec4 currentClip;
layout(location = 5) out vec4 previousClip;
#endif
#ifdef OROSMO_AOV_OBJECT_ID
layout(location = 6) flat out uint objectId;
#endif
layout(location = 7) out vec4 tangent;
layout(location = 8) out vec4 vertexColor;
// API-24 : réglages d'ombre de l'objet lus par shadow_receiver.glsl (bit 0 : ne reçoit pas d'ombre) ; toujours écrit, que le
// fragment shader soit récepteur ou non.
layout(location = 9) flat out uint shadowFlags;
// API-40 : lueur du dessin (Mesh::setGlow, `info.z` et `info.w` : demi-flottants) lue par shadow_flags.glsl : rgb ajouté à la
// couleur, a > 0 : remplace l'émission du matériau PBR. Toujours écrite.
layout(location = 10) flat out vec4 drawGlow;

#ifdef OROSMO_PBR_TRANSMISSION
// M10 bis L9 : échelle du modèle (longueur des colonnes de la matrice) : l'épaisseur du volume est donnée dans l'espace du maillage.
layout(location = 3) flat out vec3 modelScale;
#endif

#ifdef OROSMO_LIGHTMAP
// M10 L7c-1 : UV2 des lightmaps (TEXCOORD_1), second flux de sommets (liaison 2, Mesh::kLightmapUvLocation), passée au fragment
// shader ; sans OROSMO_LIGHTMAP, rien ne change. M10 L7c-6 : placée dans la page de l'objet (`lightmapScaleOffset`), sauf pour la
// vue de debug des UV2 (OROSMO_DEBUG_VIEW), qui montre l'UV2 du maillage.
layout(location = 11) in vec2 aLightmapUv;
layout(location = 11) out vec2 lightmapUv;
#endif

void main()
{
#ifdef OROSMO_DRAW_TABLE
    const ModelData model = modelTable.rows[drawRow];
#endif
    crntPos = vec3(model.model * vec4(aPos, 1.0f));
    normal = mat3(model.normalMatrix) * aNormal;
    // La tangente suit la surface (matrice du modèle, pas l'inverse transposée). Un miroir (déterminant négatif) retourne
    // cross(N, T) : le signe de la bitangente est inversé pour qu'elle garde son sens (glTF : B = cross(N, T) × w).
    mat3 linear = mat3(model.model);
    tangent = vec4(linear * aTangent.xyz, determinant(linear) < 0.0 ? -aTangent.w : aTangent.w);
    uv = aUv;
    vertexColor = aColor;
    shadowFlags = model.info.y;
    drawGlow = vec4(unpackHalf2x16(model.info.z), unpackHalf2x16(model.info.w));
    gl_Position = camera.matrix * vec4(crntPos, 1.0f);
#ifdef OROSMO_PBR_TRANSMISSION
    modelScale = vec3(length(model.model[0].xyz), length(model.model[1].xyz), length(model.model[2].xyz));
#endif
#ifdef OROSMO_LIGHTMAP
#ifdef OROSMO_DEBUG_VIEW
    lightmapUv = aLightmapUv;
#else
    lightmapUv = aLightmapUv * model.lightmapScaleOffset.xy + model.lightmapScaleOffset.zw;
#endif
#endif
#ifdef OROSMO_AOV_MOTION
    currentClip = gl_Position;
    previousClip = frame.prevViewProj * (model.prevModel * vec4(aPos, 1.0f));
#endif
#ifdef OROSMO_AOV_OBJECT_ID
    objectId = model.info.x;
#endif
}
