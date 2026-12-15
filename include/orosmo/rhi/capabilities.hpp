// RHI-04, RHI-18 : capacités du périphérique. Le moteur les lit ; il ne suppose jamais une fonction optionnelle (règle 11).
#pragma once

#include "orosmo/rhi/types.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace orosmo::rhi
{

struct Capabilities
{
    Backend backend = Backend::kOpenGL;
    std::string deviceName;    // GL_RENDERER, nom du GPU Vulkan...
    std::string driverVersion; // GL_VERSION...

    // Limites
    std::uint32_t maxTextureSize = 0;
    std::uint32_t max3DTextureSize = 0;
    std::uint32_t maxColorAttachments = 0;
    std::array<std::uint32_t, 3> maxComputeWorkGroupSize{0, 0, 0};
    std::array<std::uint32_t, 3> maxComputeWorkGroupCount{0, 0, 0};
    std::uint32_t maxComputeInvocations = 0; // par groupe
    std::uint64_t minUniformAlignment = 256; // décalage dynamique minimal d'un tampon uniforme
    std::uint64_t minStorageAlignment = 16;
    std::uint64_t maxUniformBufferSize = 0;
    std::uint32_t maxPushConstantSize = 128; // émulé par un petit tampon sur OpenGL
    // Emplacements de tampons de stockage (OpenGL 4.3 : au moins 8). Un groupe/binding dont l'emplacement plat
    // (groupe * 8 + binding) dépasse cette limite est refusé par `setBindGroup`.
    std::uint32_t maxStorageBufferBindings = 0;
    // M10 bis L8 (A139 Q4) : textures échantillonnées qu'un étage de shader peut lire (l'étage fragment pour les matériaux).
    // OpenGL : GL_MAX_TEXTURE_IMAGE_UNITS (au moins 16 en 4.3) ; Vulkan (et Metal par MoltenVK) : le plus petit de
    // maxPerStageDescriptorSampledImages et maxPerStageDescriptorSamplers (une texture liée est une paire image et échantillonneur).
    // Lue par `PbrShaderCache` pour retirer d'une variante les cartes en trop ; 0 : inconnue.
    std::uint32_t maxSampledTexturesPerStage = 0;

    // Fonctions courantes
    bool compute = false;
    bool indirectDraw = false;
    bool multiDrawIndirect = false;
    // `firstInstance` non nul dans les commandes indirectes (Vulkan : drawIndirectFirstInstance ; OpenGL 4.3 : toujours). Sans elle,
    // une commande indirecte doit avoir firstInstance = 0.
    bool drawIndirectFirstInstance = false;
    bool timestampQueries = false;
    bool anisotropy = false;
    bool bc7Textures = false;  // Format::kBC7* échantillonnables (OpenGL : BPTC, cœur 4.2 ; Vulkan : textureCompressionBC)
    bool astcTextures = false; // Format::kASTC4x4* (OpenGL : GL_KHR_texture_compression_astc_ldr ; Vulkan : textureCompressionASTC_LDR)
    bool wireframe = false;
    bool spirvShaders = false;  // ShaderLanguage::kSpirv accepté
    bool shaderFloat64 = false; // `double` dans les shaders (OpenGL 4.0+, Vulkan shaderFloat64)
    // REN-40 (M10 bis L5) : mélange et masque d'écriture différents par cible de couleur d'un même pipeline
    // (`ColorTargetState::blend`, `writeMask`). Vulkan : `independentBlend` de VkPhysicalDeviceFeatures ; OpenGL : toujours vrai
    // (glBlendFuncSeparatei, glColorMaski : cœur depuis 4.0) ; Metal (MoltenVK) : celui que rapporte MoltenVK, vrai sur tout GPU
    // Apple. Sans elle, un pipeline dont les cibles n'ont pas toutes le même mélange est refusé (kUnsupported).
    bool independentBlend = false;
    // M10 bis L15 : budgets des tas de mémoire lus auprès du pilote (`MemoryStats::heaps`). Vulkan : `VK_EXT_memory_budget`, activée
    // quand le pilote la propose ; OpenGL : toujours faux (aucune extension portable : GL_NVX_gpu_memory_info et GL_ATI_meminfo ne
    // sont pas lus, G1203).
    bool memoryBudget = false;

    // EXT-03 (M10 bis L1) : ray queries matérielles (GLSL GL_EXT_ray_query, compute et fragment) et structures d'accélération
    // (BLAS, TLAS). Vrais seulement sur Vulkan, avec `DeviceDesc::enableRayQuery` et les extensions présentes ; toujours faux sur
    // OpenGL et Metal. Les limites valent 0 sans la capacité.
    bool rayQuery = false;
    bool accelerationStructure = false;
    std::uint32_t maxAccelerationStructureInstances = 0;  // instances d'une TLAS
    std::uint64_t maxAccelerationStructurePrimitives = 0; // triangles d'une BLAS
    std::uint64_t maxAccelerationStructureGeometries = 0; // géométries d'une BLAS

    // Capacités optionnelles réservées (RHI-18) : `false` tant que non implémentées. `bufferDeviceAddress` reste faux même quand
    // Vulkan l'active pour les structures d'accélération : le RHI n'expose pas d'adresse de tampon.
    bool bindless = false;
    bool meshShader = false;
    bool bufferDeviceAddress = false;
    bool sparseResources = false;
};

} // namespace orosmo::rhi
