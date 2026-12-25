#version 450
// M10 L6 (REN-15) : capture d'une face de sonde (GiFeature). Rejoue la géométrie de l'image (SceneGeometryDraw) avec la vue de la
// face (push constants) ; le modèle vient de la tranche du dessin (groupe 2, ModelBlock de mesh.cpp). Variantes selon les
// sommets du maillage : OROSMO_GI_CAPTURE_UV (uv à l'emplacement 2, maillage texturé ou PBR) sinon couleur RGB à 2 ;
// OROSMO_GI_CAPTURE_TANGENT (tangente à 3, déclarée), OROSMO_GI_CAPTURE_COLOR4 (couleur RGBA à 4, maillage PBR). OROSMO_DRAW_TABLE
// (G1481) : le bloc du modèle est lu dans la table de l'image, comme les dessins regroupés de la scène (mesh.vert).

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
#ifdef OROSMO_GI_CAPTURE_UV
layout(location = 2) in vec2 aUv;
#else
layout(location = 2) in vec3 aColor;
#endif
#ifdef OROSMO_GI_CAPTURE_TANGENT
layout(location = 3) in vec4 aTangent; // déclarée seulement : toute entrée du maillage est lue (validation Vulkan)
#endif
#ifdef OROSMO_GI_CAPTURE_COLOR4
layout(location = 4) in vec4 aColor4;
#endif

layout(push_constant) uniform Push
{
    mat4 viewProj; // repère des shaders -> clip de la face
    vec4 probe;    // xyz : position de la sonde (repère des shaders) ; w : face
} pc;

#ifdef OROSMO_DRAW_TABLE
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
    uvec4 info; // y : réglages d'ombre ; z, w : lueur (API-40)
} model;
#endif

layout(location = 0) out vec3 normal;
layout(location = 1) out vec3 crntPos;
layout(location = 2) out vec4 color;
layout(location = 3) out vec2 uv;
layout(location = 9) flat out uint shadowFlags;
layout(location = 10) flat out vec4 drawGlow;

void main()
{
#ifdef OROSMO_DRAW_TABLE
    const ModelData model = modelTable.rows[drawRow];
#endif
    crntPos = vec3(model.model * vec4(aPos, 1.0));
    normal = mat3(model.normalMatrix) * aNormal;
#ifdef OROSMO_GI_CAPTURE_UV
    uv = aUv;
    color = vec4(1.0);
#else
    uv = vec2(0.0);
    color = vec4(aColor, 1.0);
#endif
#ifdef OROSMO_GI_CAPTURE_COLOR4
    color *= aColor4;
#endif
    shadowFlags = model.info.y;
    drawGlow = vec4(unpackHalf2x16(model.info.z), unpackHalf2x16(model.info.w));
    gl_Position = pc.viewProj * vec4(crntPos, 1.0);
}
