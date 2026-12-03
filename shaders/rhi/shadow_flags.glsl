// API-24 : réglages d'ombre du dessin, écrits par tout vertex shader de maillage éclairé (mesh.vert, mesh_textured.vert,
// mesh_instanced.vert, mesh_pbr.vert, mesh_pbr_crowd.vert : `layout(location = 9) flat out uint shadowFlags`). Bit 0 : le dessin
// ne reçoit pas d'ombre (Mesh::setReceivesShadows, ou GpuInstance::normal[1].w). Inclus par shadow_receiver.glsl, et par les
// fragment shaders associés à ces vertex shaders même sans ombres : la couche de validation Vulkan signale une sortie non lue.
#ifndef OROSMO_SHADOW_FLAGS_GLSL
#define OROSMO_SHADOW_FLAGS_GLSL

layout(location = 9) flat in uint shadowFlags;

#endif
