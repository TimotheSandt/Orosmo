// M10 bis L12 (REN-15) : cascades de sondes qui suivent la caméra, par défilement (« scrolling », comme les volumes défilants de
// DDGI, les « cascades » de SDFGI de Godot ou les « clipmaps » de Lumen d'Unreal). Code CPU seul, sans GPU
// (tests/renderer/gi_grids_tests.cpp) ; `GiFeature` en tire les sondes à recapturer.
//
// Une cascade est une grille de `probesPerAxis`³ sondes à `spacing` m l'une de l'autre, posées sur les nœuds d'une grille du monde
// (sonde d'indice entier c à c × spacing) et centrées sur la caméra. Quand la caméra passe d'une cellule à l'autre, la cascade se
// décale d'une cellule : les sondes qui restent dans la boîte gardent leur place en mémoire et leurs données (rangement torique :
// la sonde du nœud c est rangée à c modulo probesPerAxis sur chaque axe), seules les tranches qui entrent sont à recapturer.
// Cascade k : espacement spacing × scale^k (la plus fine d'abord).
//
// Décisions de l'auteur (A139, 2026-12-11) : 4 cascades au plus, désactivées par défaut (Q14) ; coupées quand les grilles ne sont
// plus capturées (données cuites chargées, `GiSettings::dynamicUpdates` faux), sauf `keepWithBakedData` (Q16).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/probe_volume.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace orosmo::renderer
{

inline constexpr std::uint32_t kMinCascadeProbesPerAxis = 4;
inline constexpr std::uint32_t kMaxCascadeProbesPerAxis = 16;

struct GiCascadeSettings
{
    std::uint32_t count = 0;          // cascades (0 : aucune, le défaut ; au plus kMaxGiCascades)
    float spacing = 0.5f;             // espacement de la cascade la plus fine (m)
    float scale = 2.0f;               // rapport d'espacement d'une cascade à la suivante (> 1)
    std::uint32_t probesPerAxis = 8;  // sondes par axe de chaque cascade (kMinCascadeProbesPerAxis à kMaxCascadeProbesPerAxis)
    bool keepWithBakedData = false;   // vrai : gardées quand les grilles ne sont plus capturées (données cuites, Q16)

    bool operator==(const GiCascadeSettings &) const = default;
};

// kInvalidArgument : plus de kMaxGiCascades cascades, espacement ou rapport non fini, espacement <= 0, rapport <= 1, sondes par
// axe hors bornes.
core::Result<> validateCascades(const GiCascadeSettings &settings);

// Placement d'une cascade autour de la caméra (rangement torique).
class GiCascadeGrid
{
  public:
    GiCascadeGrid() = default;
    GiCascadeGrid(float spacing, std::uint32_t probesPerAxis) noexcept : spacing_(spacing), counts_(probesPerAxis) {}

    float spacing() const noexcept { return spacing_; }
    std::uint32_t probesPerAxis() const noexcept { return counts_; }
    std::uint32_t probeCount() const noexcept { return counts_ * counts_ * counts_; }
    bool placed() const noexcept { return placed_; }
    // Nœud du monde de la sonde logique (0, 0, 0) (coin bas de la boîte).
    glm::ivec3 origin() const noexcept { return origin_; }
    // Décalage torique : la sonde logique c est rangée à (c + scroll) modulo probesPerAxis.
    glm::ivec3 scroll() const noexcept;
    // Nœud de la sonde logique (0, 0, 0) pour une caméra en `camera` (monde) : la caméra au milieu de la boîte, à une demi-cellule
    // près.
    glm::ivec3 originFor(const glm::dvec3 &camera) const noexcept;

    // Recentre la cascade sur `camera` ; `entered` reçoit les indices de rangement des sondes nouvelles (à recapturer), triés :
    // toutes au premier placement ou après un saut d'au moins une boîte, une tranche par axe et par cellule parcourue sinon, aucune
    // si la caméra reste dans la même cellule. Rend vrai si la cascade a bougé.
    bool recenter(const glm::dvec3 &camera, std::vector<std::uint32_t> &entered);
    // Oublie le placement (le prochain `recenter` reprend tout).
    void unplace() noexcept { placed_ = false; }

    // Index de rangement de la sonde logique `logical` (0 à probesPerAxis − 1 par axe), et inverse.
    std::uint32_t storageIndex(const glm::ivec3 &logical) const noexcept;
    glm::ivec3 logicalCoords(std::uint32_t storage) const noexcept;
    // Position (monde) de la sonde rangée à `storage`.
    glm::dvec3 probePosition(std::uint32_t storage) const noexcept;
    // Coin bas de la boîte (monde) : position de la sonde logique (0, 0, 0).
    glm::dvec3 boxMin() const noexcept { return glm::dvec3(origin_) * static_cast<double>(spacing_); }

  private:
    float spacing_ = 1.0f;
    std::uint32_t counts_ = 0;
    glm::ivec3 origin_{0};
    bool placed_ = false;
};

} // namespace orosmo::renderer
