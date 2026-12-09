#version 450
// M10 L6 (REN-15) : ciel d'une face de capture (GiFeature) : un triangle qui couvre la face (le viewport la découpe dans l'atlas).
// La position NDC passe au fragment shader : la direction du texel s'en déduit sans gl_FragCoord.
layout(location = 0) out vec2 ndc;

void main()
{
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0;
    ndc = p;
    gl_Position = vec4(p, 0.0, 1.0);
}
