// M10 bis L9 (REN-12c, REN-38) : transmission et volume en espace écran (KHR_materials_transmission, KHR_materials_volume,
// KHR_materials_ior). Référence CPU des formules de shaders/include/orosmo/transmission.glsl (mêmes noms, mêmes résultats à
// l'arrondi du flottant près ; un test les compare sur le GPU). Le rendu lui-même : `SceneRenderer` copie la couleur de la scène
// opaque (avec mips) après la passe « scene », puis dessine les matériaux kTransmission dans la passe « transmission » ;
// `mesh_pbr.frag` (variante OROSMO_PBR_TRANSMISSION) y lit la copie au point de sortie du rayon réfracté.
//
// Formules (Khronos glTF Sample Viewer, Filament) :
//   rayon     = normalize(refract(-v, n, 1 / ior)) × épaisseur × échelle du modèle (épaisseur 0 : paroi fine, pas de décalage) ;
//   uv        = projection du point de sortie (position + rayon) dans la copie ;
//   niveau    = log2(largeur de la copie) × rugosité × clamp(2 ior − 2, 0, 1) ;
//   atténuée  = lumière × attenuationColor^(|rayon| / attenuationDistance) (Beer-Lambert ; distance 0 = infinie) ;
//   transmise = transmission × (1 − métal) × (1 − réflectance de l'environnement) × atténuée × couleur de base, la part diffuse de
//               la base étant multipliée par (1 − transmission).
#pragma once

#include <glm/glm.hpp>

#include <cstdint>

namespace orosmo::renderer
{

// Liaison du groupe 0 qui porte la copie de la scène opaque (avec mips) pendant la passe « transmission » (SceneRenderer).
inline constexpr std::uint32_t kTransmissionColorBinding = 12;

// Rugosité vue à travers la surface (Sample Viewer, `applyIorToRoughness`).
float transmissionRoughness(float roughness, float ior) noexcept;
// Niveau de mip de la copie (largeur en texels du niveau 0).
float transmissionLod(float roughness, float ior, float width) noexcept;
// Trajet dans le volume (monde ou espace relatif à la caméra, comme `n` et `v`) ; `modelScale` : longueur des trois colonnes de la
// matrice du modèle.
glm::vec3 transmissionRay(const glm::vec3 &n, const glm::vec3 &v, float thickness, float ior, const glm::vec3 &modelScale) noexcept;
// Coordonnées dans la copie d'un point en espace de découpage (repère du RHI : ligne 0 en haut).
glm::vec2 transmissionUv(const glm::vec4 &clip) noexcept;
// Beer-Lambert ; `attenuationDistance` <= 0 : pas d'atténuation.
glm::vec3 volumeAttenuation(const glm::vec3 &radiance, float distance, const glm::vec3 &attenuationColor,
                            float attenuationDistance) noexcept;
// Réflectance moyenne de l'environnement (approximation de Karis) : part non transmise.
glm::vec3 transmissionEnvBrdf(const glm::vec3 &f0, float roughness, float nDotV) noexcept;

} // namespace orosmo::renderer
