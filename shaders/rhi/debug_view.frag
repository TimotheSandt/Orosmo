#version 450
// REN-35 : remplace mesh.frag pour les modes d'affichage de debug (avec mesh.vert). OROSMO_DEBUG_VIEW : 1 albédo, 2 surdessin, 3 filaire.
// OROSMO_TEXTURED (avec mesh_textured.vert) : la couleur de base est lue dans la texture du groupe 1, binding 0, comme mesh.frag.
layout(location = 0) in vec3 normal;
layout(location = 1) in vec3 crntPos;
#ifdef OROSMO_TEXTURED
layout(location = 2) in vec2 uv;
layout(set = 1, binding = 0) uniform sampler2D albedo;
#else
layout(location = 2) in vec3 color;
#endif

// API-24 : réglages d'ombre du dessin, écrits par tout vertex shader de maillage éclairé (bit 0 : ne reçoit pas) ; déclarés
// ici sans usage pour que chaque sortie du vertex shader soit lue (couche de validation Vulkan).
layout(location = 9) flat in uint shadowFlags;

layout(location = 0) out vec4 FragColor;

layout(push_constant) uniform Push
{
    int wireframe; // convention des programmes de maillage : 1 = passage des arêtes
} pc;

void main()
{
#if OROSMO_DEBUG_VIEW == 1
#ifdef OROSMO_TEXTURED
    FragColor = vec4(texture(albedo, uv).rgb, 1.0);
#else
    FragColor = vec4(color, 1.0);
#endif
#elif OROSMO_DEBUG_VIEW == 2
    FragColor = vec4(vec3(1.0 / 8.0), 1.0 / 8.0); // additionné : un huitième par couche
#else
    FragColor = pc.wireframe == 1 ? vec4(1.0) : vec4(0.07, 0.07, 0.09, 1.0);
#endif
}
