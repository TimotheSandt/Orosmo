#version 450
// A box per visible column, without vertex buffer: 36 vertices made from their number. The outputs are those that the shader of the
// engine's meshes reads (mesh.frag): the columns get its lights, its global illumination and its auxiliary outputs.
#include "frame_data.glsl"

layout(location = 0) in vec4 column; // xyz: foot, relative to the origin of the rendering, w: height

layout(set = 0, binding = 0, std140) uniform CamBlock
{
    vec3 position;
    mat4 matrix;
} camera;

layout(location = 0) out vec3 normal;
layout(location = 1) out vec3 crntPos;
layout(location = 2) out vec3 color;
#ifdef OROSMO_AOV_MOTION
layout(location = 4) out vec4 currentClip;
layout(location = 5) out vec4 previousClip;
#endif
#ifdef OROSMO_AOV_OBJECT_ID
layout(location = 6) flat out uint objectId;
#endif
layout(location = 9) flat out uint shadowFlags;
layout(location = 10) flat out vec4 drawGlow;

const int kCorners[6] = int[6](0, 1, 2, 2, 1, 3);

void main()
{
    const int face = gl_VertexIndex / 6;
    const int axis = face / 2;
    const int corner = kCorners[gl_VertexIndex % 6];
    const float side = (face & 1) == 0 ? 1.0 : -1.0;
    vec3 n = vec3(0.0);
    n[axis] = side;
    vec3 p = n;
    p[(axis + 1) % 3] = (corner & 1) != 0 ? side : -side;
    p[(axis + 2) % 3] = (corner >> 1) != 0 ? 1.0 : -1.0;

    crntPos = column.xyz + 0.5 * vec3(p.x, column.w * (p.y + 1.0), p.z);
    normal = n;
    color = mix(vec3(0.16, 0.30, 0.10), vec3(0.62, 0.58, 0.52), clamp(column.w / 16.0, 0.0, 1.0));
    shadowFlags = 0u;
    drawGlow = vec4(0.0);
    gl_Position = camera.matrix * vec4(crntPos, 1.0);
#ifdef OROSMO_AOV_MOTION
    currentClip = gl_Position;
    previousClip = frame.prevViewProj * vec4(crntPos, 1.0); // the columns do not move: only the camera does
#endif
#ifdef OROSMO_AOV_OBJECT_ID
    objectId = 0u;
#endif
}
