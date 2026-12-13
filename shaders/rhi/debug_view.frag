#version 450
// REN-35 : remplace mesh.frag pour les modes d'affichage de debug (avec mesh.vert). OROSMO_DEBUG_VIEW : 1 albédo, 2 surdessin, 3 filaire,
// 4 UV2 des lightmaps (M10 L7c-1 : avec OROSMO_LIGHTMAP, l'UV2 de l'emplacement 11 ; sans, le gris violet « pas d'UV2 »).
// OROSMO_TEXTURED (avec mesh_textured.vert) : la couleur de base est lue dans la texture du groupe 1, binding 0, comme mesh.frag.
// M10 bis L10 (G170) : OROSMO_INSTANCED (avec mesh_instanced.vert) : objets instanciés, avec le tramage du LOD de mesh.frag.
layout(location = 0) in vec3 normal;
layout(location = 1) in vec3 crntPos;
#ifdef OROSMO_TEXTURED
layout(location = 2) in vec2 uv;
layout(set = 1, binding = 0) uniform sampler2D albedo;
#else
layout(location = 2) in vec3 color;
#endif

#ifdef OROSMO_INSTANCED
layout(location = 3) flat in float dither;
#endif

#if OROSMO_DEBUG_VIEW == 4 && defined(OROSMO_LIGHTMAP)
layout(location = 11) in vec2 lightmapUv;
#endif

#include "shadow_flags.glsl" // API-24 : entrée lue même sans ombres (validation Vulkan)

layout(location = 0) out vec4 FragColor;

layout(push_constant) uniform Push
{
    int wireframe; // convention des programmes de maillage : 1 = passage des arêtes
} pc;

void main()
{
#ifdef OROSMO_INSTANCED
    if (dither != 0.0)
    {
        const float bayer[16] = float[16](0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0);
        const ivec2 p = ivec2(gl_FragCoord.xy) & 3;
        const float n = bayer[p.y * 4 + p.x] / 16.0;
        if ((dither > 0.0 && n < dither) || (dither < 0.0 && n >= -dither))
        {
            discard;
        }
    }
#endif
#if OROSMO_DEBUG_VIEW == 1
#ifdef OROSMO_TEXTURED
    FragColor = vec4(texture(albedo, uv).rgb, 1.0);
#else
    FragColor = vec4(color, 1.0);
#endif
#elif OROSMO_DEBUG_VIEW == 2
    FragColor = vec4(vec3(1.0 / 8.0), 1.0 / 8.0); // additionné : un huitième par couche
#elif OROSMO_DEBUG_VIEW == 4
#ifdef OROSMO_LIGHTMAP
    // Rouge = u, vert = v ; damier de 8 x 8 cases pour voir l'étirement et l'orientation des charts.
    vec2 cell = floor(clamp(lightmapUv, 0.0, 0.999999) * 8.0);
    float checker = mod(cell.x + cell.y, 2.0) == 0.0 ? 1.0 : 0.75;
    FragColor = vec4(vec3(lightmapUv, 0.15) * checker, 1.0);
#else
    FragColor = vec4(0.25, 0.1, 0.25, 1.0);
#endif
#else
    FragColor = pc.wireframe == 1 ? vec4(1.0) : vec4(0.07, 0.07, 0.09, 1.0);
#endif
}
