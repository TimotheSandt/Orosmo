#version 450
// API-42 : plan subdivisé déplacé par une image du GPU (oro::Scene::heightPlane). Aucun sommet en mémoire : la grille de n x n
// sommets vient de gl_VertexIndex ((n - 1)² x 6 sommets, deux triangles par case). La hauteur est lue texel par texel (canal r),
// la normale par différences centrées. Groupe 0 : image de la scène (caméra) ; groupe 1 : hauteurs (0) et couleurs (1).
layout(set = 0, binding = 0, std140) uniform CamBlock
{
    vec3 position;
    mat4 matrix;
} camera;

layout(set = 1, binding = 0) uniform sampler2D heights;
layout(set = 1, binding = 1) uniform sampler2D colors;

// Même bloc dans les deux étapes (simple_compute.cpp, HeightPush : 112 octets).
layout(push_constant) uniform Push
{
    mat4 model;  // relatif à l'origine de la caméra (REN-02)
    vec4 size;   // x, hauteur d'une valeur 1, z, sommets par côté
    vec4 color;
    ivec4 flags; // x : couleurs lues dans `colors`
} pc;

layout(location = 0) out vec3 normal;
layout(location = 1) out vec3 crntPos;
layout(location = 2) out vec3 color;

float heightAt(ivec2 texel, ivec2 last)
{
    return texelFetch(heights, clamp(texel, ivec2(0), last), 0).r;
}

void main()
{
    const int n = int(pc.size.w);
    const int quad = gl_VertexIndex / 6;
    const int corner = gl_VertexIndex % 6;
    const ivec2 offsets[6] = ivec2[6](ivec2(0, 0), ivec2(0, 1), ivec2(1, 0), ivec2(1, 0), ivec2(0, 1), ivec2(1, 1));
    const ivec2 cell = ivec2(quad % (n - 1), quad / (n - 1)) + offsets[corner];
    const vec2 uv = vec2(cell) / float(n - 1);

    const ivec2 texels = textureSize(heights, 0);
    const ivec2 last = texels - ivec2(1);
    const ivec2 texel = ivec2(round(uv * vec2(last)));
    const float h = heightAt(texel, last);

    // Pente : différences centrées entre texels voisins, à l'échelle du plan.
    const vec2 step = pc.size.xz / vec2(max(last, ivec2(1)));
    const float dx = (heightAt(texel + ivec2(1, 0), last) - heightAt(texel - ivec2(1, 0), last)) * pc.size.y / (2.0 * step.x);
    const float dz = (heightAt(texel + ivec2(0, 1), last) - heightAt(texel - ivec2(0, 1), last)) * pc.size.y / (2.0 * step.y);
    const vec3 localNormal = normalize(vec3(-dx, 1.0, -dz));

    const vec3 local = vec3((uv.x - 0.5) * pc.size.x, h * pc.size.y, (uv.y - 0.5) * pc.size.z);
    crntPos = vec3(pc.model * vec4(local, 1.0));
    normal = normalize(transpose(inverse(mat3(pc.model))) * localNormal);
    color = pc.color.rgb;
    if (pc.flags.x != 0)
    {
        color *= textureLod(colors, uv, 0.0).rgb;
    }
    gl_Position = camera.matrix * vec4(crntPos, 1.0);
}
