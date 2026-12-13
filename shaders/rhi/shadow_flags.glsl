// API-24 : réglages d'ombre du dessin, écrits par tout vertex shader de maillage éclairé (mesh.vert, mesh_textured.vert,
// mesh_instanced.vert, mesh_pbr.vert, mesh_pbr_crowd.vert : `layout(location = 9) flat out uint shadowFlags`). Bit 0 : le dessin
// ne reçoit pas d'ombre (Mesh::setReceivesShadows, ou GpuInstance::normal[1].w). M10 L3 : bit 1, rugosité (bits 8 à 15) et métal (bits 16 à 23)
// du dessin (Mesh::setSurface), lus par mesh.frag pour l'AOV matériau. API-40 : et la lueur du dessin (`drawGlow`). Inclus par shadow_receiver.glsl, et par les
// fragment shaders associés à ces vertex shaders même sans ombres : la couche de validation Vulkan signale une sortie non lue.
#ifndef OROSMO_SHADOW_FLAGS_GLSL
#define OROSMO_SHADOW_FLAGS_GLSL

layout(location = 9) flat in uint shadowFlags;
// API-40 : lueur du dessin, écrite par les mêmes vertex shaders (Mesh::setGlow ; nulle pour les instances et les foules) : rgb
// émission linéaire ; a > 0 : elle remplace l'émission du matériau (mesh_pbr.frag). Lue par mesh.frag et mesh_pbr.frag.
layout(location = 10) flat in vec4 drawGlow;

#endif
