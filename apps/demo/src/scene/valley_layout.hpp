// --scene valley | valley-dusk (M15, Fig. 2 et 3 de la vitrine) : paysage low poly généré par le code, sans fichier. Une vallée,
// sa rivière, un village aux toits de terre cuite, des champs, des arbres d'automne, des rochers, des lanternes et deux lignes de
// crêtes au loin ; les couleurs viennent de la charte « Argile » du site (converties en linéaire).
//
// Ce fichier est la partie sans GPU (testée par tests/demo/valley_layout_tests.cpp) : géométrie et réglages de lumière. Chemin
// déterministe (règle 9) : seulement + - * / sqrt et comparaisons, hasard tiré de la graine (core::Random et un hachage entier),
// aucune fonction transcendante ni horloge (tools/check_deterministic_math.py, `make check`). La même graine donne les mêmes
// octets sur toutes les plateformes : l'empreinte de la graine par défaut est figée par le test.
//
// Le moteur n'a ni ciel ni brouillard (REN-24, REN-25, G744) : le ciel est une coupole sans éclairage aux couleurs des sommets, les
// crêtes lointaines ont leur éclairage et leur brume calculés ici, et la brume des objets éclairés est peinte dans leurs couleurs,
// depuis la position de la caméra de départ.
#pragma once

#include <orosmo/renderer/mesh_builder.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace demo
{

enum class ValleyMood : std::uint8_t
{
    kDay,  // --scene valley : plein jour, soleil rasant à gauche, longues ombres (Fig. 3)
    kDusk, // --scene valley-dusk : soleil couché derrière les crêtes, fenêtres et lanternes allumées (Fig. 2)
};

// Lumières et couleurs d'une ambiance (linéaires ; le ciel et le soleil sont en HDR, au-delà de 1).
struct ValleyLighting
{
    glm::vec3 toSun{0.0f, 1.0f, 0.0f}; // unitaire, vers le soleil
    glm::vec3 sunColor{1.0f};
    float sunIntensity = 1.0f;
    glm::vec3 ambientColor{1.0f};
    float ambientStrength = 0.3f;
    glm::vec3 skyFillColor{1.0f}; // lumière directionnelle venue d'en haut, sans ombre : les faces tournées vers le ciel ressortent
    float skyFillIntensity = 0.0f;
    glm::vec3 skyZenith{0.0f};
    glm::vec3 skyHorizon{0.0f};
    glm::vec3 sunGlow{0.0f};  // halo autour du soleil, ajouté au ciel
    glm::vec3 sunDisc{0.0f};  // disque du soleil (HDR : fait fleurir le bloom)
    glm::vec3 haze{0.0f};     // couleur de la brume (albédo des objets éclairés au loin)
    float hazeStart = 60.0f;  // m depuis la caméra de départ
    float hazeEnd = 300.0f;
    float hazeMax = 0.6f;
    glm::vec3 waterGlow{0.0f}; // émission de la rivière : reflet du ciel imité (le moteur n'a pas de réflexions, G745)
    glm::vec3 glow{0.0f};      // émission des fenêtres allumées et des lanternes (0 de jour)
    glm::vec3 lanternColor{0.0f};
    float lanternIntensity = 0.0f; // 0 : aucune lumière ponctuelle
    float lanternRange = 8.0f;
};

struct ValleyGeometry
{
    orosmo::renderer::MeshBuilder ground;   // relief, champs, berges (mat, projette et reçoit les ombres)
    orosmo::renderer::MeshBuilder props;    // arbres, rochers, maisons, poteaux (mat, projette et reçoit)
    orosmo::renderer::MeshBuilder water;    // rivière (lisse : reflets du soleil)
    orosmo::renderer::MeshBuilder glow;     // fenêtres allumées et têtes des lanternes (émissives au crépuscule)
    orosmo::renderer::MeshBuilder backdrop; // coupole du ciel, soleil, crêtes lointaines (sans éclairage, couleurs calculées)
    std::vector<glm::vec3> lanterns;        // centre des têtes de lanternes (lumières ponctuelles au crépuscule)
    std::uint32_t trees = 0;
    std::uint32_t houses = 0;
};

inline constexpr std::uint64_t kValleySeed = 7;

ValleyLighting valleyLighting(ValleyMood mood);
// Caméra de départ (et origine de la brume peinte).
glm::vec3 valleyCameraPosition();
glm::vec3 valleyCameraTarget();
inline constexpr float kValleyFovDegrees = 46.0f;

// Hauteur du relief (m) en (x, z), avant le découpage en facettes.
float valleyHeight(float x, float z, std::uint64_t seed = kValleySeed);
ValleyGeometry buildValley(ValleyMood mood, std::uint64_t seed = kValleySeed);
// Empreinte FNV-1a (core::Fnv1a) de toutes les positions, normales, couleurs et index, et des lanternes.
std::uint64_t valleyFingerprint(const ValleyGeometry &geometry);

} // namespace demo
