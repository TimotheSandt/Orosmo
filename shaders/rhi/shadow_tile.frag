#version 450
// REN-08 : tuile d'atlas. Sans OROSMO_SHADOW_COPY : effacement (profondeur 1 = rien). Avec : recopie du cache de la géométrie fixe
// (même disposition que l'atlas : même texel). Le RHI n'a pas de copie de texture à texture : la copie passe par gl_FragDepth.
// M10 bis L11 (G156) : la source est le pixel décalé de `offset` (cascade en cache dont la vue a bougé dans sa cellule) ; hors du
// rectangle `rect` de la tuile source, rien (1 : les bandes entrantes sont dessinées ensuite) ; la profondeur est décalée de
// `depth.x` (même profondeur couverte, plan proche déplacé), le vide (1) reste vide. Décalage et ajout nuls : copie exacte. Copie
// CPU : orosmo::renderer::cascadeCacheCopyDepth. Sert aussi à recopier la profondeur de la scène (ombres de contact).
#ifdef OROSMO_SHADOW_COPY
layout(set = 0, binding = 0) uniform sampler2D shadowCache;
layout(push_constant) uniform Push
{
    ivec4 rect;   // x0, y0, x1, y1 (pixels de la texture source, x1 et y1 exclus)
    ivec4 offset; // xy : source = pixel + offset
    vec4 depth;   // x : profondeur ajoutée
} pc;
#endif

void main()
{
#ifdef OROSMO_SHADOW_COPY
    const ivec2 source = ivec2(gl_FragCoord.xy) + pc.offset.xy;
    if (any(lessThan(source, pc.rect.xy)) || any(greaterThanEqual(source, pc.rect.zw)))
    {
        gl_FragDepth = 1.0;
        return;
    }
    const float stored = texelFetch(shadowCache, source, 0).r;
    gl_FragDepth = stored >= 1.0 ? 1.0 : clamp(stored + pc.depth.x, 0.0, 1.0);
#else
    gl_FragDepth = 1.0;
#endif
}
